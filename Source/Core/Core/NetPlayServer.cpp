// Copyright 2010 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "Core/NetPlayServer.h"

#ifdef __ANDROID__
#include <sys/resource.h>
#endif

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <memory>
#include <mutex>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_set>
#include <utility>
#include <vector>

#include <fmt/format.h>
#include <fmt/ranges.h>

#include "Common/CommonPaths.h"
#include "Common/ENet.h"
#include "Common/FileUtil.h"
#include "Common/Hash.h"
#include "Common/Logging/Log.h"
#include "Common/MsgHandler.h"
#include "Common/Random.h"
#include "Common/SFMLHelper.h"
#include "Common/StringUtil.h"
#include "Common/UPnP.h"
#include "Common/Version.h"

#include "Core/AchievementManager.h"
#include "Core/ActionReplay.h"
#include "Core/Boot/Boot.h"
#include "Core/Config/GraphicsSettings.h"
#include "Core/Config/MainSettings.h"
#include "Core/Config/NetplaySettings.h"
#include "Core/Config/SYSCONFSettings.h"
#include "Core/Config/SessionSettings.h"
#include "Core/ConfigLoaders/GameConfigLoader.h"
#include "Core/ConfigManager.h"
#include "Core/Core.h"
#include "Core/GeckoCode.h"
#include "Core/GeckoCodeConfig.h"
#include "Core/HLE/HLE_XD.h"
#include "Core/HW/EXI/EXI.h"
#include "Core/HW/EXI/EXI_Device.h"
#ifdef HAS_LIBMGBA
#include "Core/HW/GBACore.h"
#include "Core/HW/GBADetectLog.h"
#endif
#include "Core/HW/GCMemcard/GCMemcard.h"
#include "Core/HW/GCMemcard/GCMemcardDirectory.h"
#include "Core/HW/Sram.h"
#include "Core/HW/WiiSave.h"
#include "Core/HW/WiiSaveStructs.h"
#include "Core/HW/WiimoteEmu/DesiredWiimoteState.h"
#include "Core/IOS/ES/ES.h"
#include "Core/IOS/FS/FileSystem.h"
#include "Core/IOS/IOS.h"
#include "Core/IOS/Uids.h"
#include "Core/NetPlayClient.h"  //for NetPlayUI
#include "Core/NetPlayCommon.h"
#include "Core/NetPlayPackets.h"
#include "Core/PatchEngine.h"
#include "Core/PowerPC/PowerPC.h"
#include "Core/SyncIdentifier.h"
#include "Core/System.h"

#include "DiscIO/Enums.h"
#include "DiscIO/RiivolutionPatcher.h"

#include "InputCommon/GCPadStatus.h"
#include "InputCommon/InputConfig.h"

#include "UICommon/GameFile.h"

#if !defined(_WIN32)
#include <sys/socket.h>
#ifdef __HAIKU__
#define _BSD_SOURCE
#include <bsd/ifaddrs.h>
#elif !defined ANDROID
#include <ifaddrs.h>
#endif
#include <arpa/inet.h>
#else
#include <iphlpapi.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#endif

namespace NetPlay
{
// XD Netplay -- automatic pad buffer sizing. Tuning constants live here so the
// whole policy is readable in one place; the decision loop that uses them is
// NetPlayServer::UpdateAutoPadBuffer, further down.
//
// WHY THE HOST OWNS THIS: NetPlayServer::AdjustPadBufferSize is the only writer
// of the session's buffer and it broadcasts MessageID::PadBuffer to every
// client, so anything decided here is synced by construction. Never compute it
// per-client -- two clients picking different numbers is the bug this avoids.
//
// THE FORMULA
//   target = ceil(ping_ms / 16.67) + AUTOBUF_SAFETY_FRAMES, clamped
//
// 16.67 ms is one frame at 59.94 Hz. In fixed-delay netplay a client holds its
// own pad for `buffer` frames before feeding it to the CPU, and puts those same
// states on the wire in the process, so the buffer buys the network
// buffer * 16.67 ms to land a remote pad before anybody stalls.
//
// It is the full ROUND trip that has to fit, not half of it: both sides stall
// on each other through the host relay, and Player::ping is already an RTT
// (host -> client -> host, from the 1 Hz Ping/Pong pair in ThreadFunc/OnData).
// Measured on the transatlantic sessions this fork exists for, a ~200 ms link
// needed ~12 frames, and 200 / 16.67 = 12.0. A half-RTT model would have said 6
// and stuttered continuously -- which is what the fixed default of 5 did.
// Raising a real 200 ms session from 5 to 10 cut the average per-frame stall
// from 7.4 ms to 2.3 ms.
namespace
{
// XD Netplay state check (OnStateDigest). Tags waiting for a player's report, and the players'
// agreed reports kept for spectators: 64 tags is about two minutes.
constexpr size_t STATE_PENDING_MAX = 64;
constexpr size_t STATE_AGREED_MAX = 64;
[[maybe_unused]] constexpr u32 STATE_DETAIL_MAX_LINES = 5;
// A player's "left the game window" line at most this often.
constexpr u64 XD_NOTICE_LEFT_REPEAT_MS = 20000;
// An XD state difference is announced only when this many judged tags of one GBA port in a row
// differ: a real split persists (the RNG seed never re-converges), a one-off does not. An inputs
// difference is announced at once: that hash only depends on the pad entries.
constexpr u32 STATE_XD_CONFIRM = 2;
// The same when the reports of a window are from different fields: the machines pass XD's frames
// out of phase. None of the 582 windows of two real battles had that, so a run of them is a split.
// Longer, because late link traffic alone could move a single one.
constexpr u32 STATE_XD_CONFIRM_FIELD = 4;
[[maybe_unused]] constexpr u32 STATE_TRANSIENT_MAX_LINES = 20;

// Which parts of two reports differ: 1 = the inputs consumed, 2 = XD's battle state, which cannot
// be the same when the reports are from different fields.
u8 StateReportDiff(const NetPlayServer::StateReport& a, const NetPlayServer::StateReport& b)
{
  return static_cast<u8>((a.inputs != b.inputs ? 1 : 0) | (a.xd != b.xd || a.tag != b.tag ? 2 : 0));
}

u32 StateXdConfirm(bool same_field)
{
  return same_field ? STATE_XD_CONFIRM : STATE_XD_CONFIRM_FIELD;
}

// ceil(ping_ms / 16.667) in integer math: 1/16.667 == 3/50.
constexpr u32 AUTOBUF_FRAME_NUM = 3;
constexpr u32 AUTOBUF_FRAME_DEN = 50;
// Headroom for jitter and for the frame a packet just missed. Two frames is
// ~33 ms, about the peak-to-mean jitter seen on the real 200-300 ms links.
constexpr u32 AUTOBUF_SAFETY_FRAMES = 2;
// 3 frames = 50 ms, below which the buffer is not the bottleneck; 20 frames =
// 333 ms, past which the added input delay is worse than the stutter it cures.
constexpr u32 AUTOBUF_MIN_FRAMES = 3;
constexpr u32 AUTOBUF_MAX_FRAMES = 20;
// A Multi room's cap (250 ms): its worst route is guest to guest through the host.
constexpr u32 AUTOBUF_MAX_FRAMES_MULTI = 30;
// Multi: what the relay through the host adds to a guest-to-guest route.
constexpr u32 AUTOBUF_MULTI_RELAY_MS = 4;
// Hysteresis, in 1 Hz samples. Raising is quick (a too-small buffer is felt on
// every single frame); lowering is deliberately 10x lazier and steps down one
// frame at a time, because a too-large buffer only costs a little input delay.
constexpr u32 AUTOBUF_RAISE_SAMPLES = 3;   // ~3 s of agreement before raising
constexpr u32 AUTOBUF_LOWER_SAMPLES = 30;  // ~30 s of agreement before lowering
// Dead band: never lower unless the measurement says there are at least this
// many frames of slack, so the resting size is need..need+2 rather than exactly
// need. Without it a ping sitting on a frame boundary would toggle the buffer
// forever; widening it from 2 to 3 cut simulated changes on a spiky 1-hour
// trace by a third (0.85 -> 0.63 per minute) for one frame of extra delay.
constexpr u32 AUTOBUF_LOWER_SLACK = 3;
// Floor on the time between two automatic changes, whatever the streaks say.
constexpr u64 AUTOBUF_COOLDOWN_MS = 5000;
// Quiet windows. Chunked save/code sync saturates the link, and pings taken
// during or just after a boot are meaningless; a join/part is a smaller
// disturbance but still worth one clean sample.
constexpr u64 AUTOBUF_SETTLE_GAME_MS = 10000;
constexpr u64 AUTOBUF_SETTLE_ROSTER_MS = 2000;
// Slack (v1.7.5), from the players' PadHealth reports while a game runs. Ping alone walked a real
// session from 15 to 10 (an XD buffer entry is 8.3 ms, not a frame) without one wait along the
// way: waits only show once the slack is gone. A lockstep pair splits its slack by phase, and one
// hitch longer than MaxFallback can move all of it to one side for good; that side then waits on
// every remote pop while ping, and so the ping rule, sees nothing wrong.
// - Lower veto: a lower sample counts only if every player's queues for the pads other machines
//   own held at least AUTOBUF_KEEP_DEPTH entries before every pop of the last second, so at least
//   two remain after the step.
// - Cushion: AUTOBUF_CUSHION_SAMPLES seconds in a row in which a player waited on at least half
//   of those pops with the queue empty raise the buffer by AUTOBUF_CUSHION_STEP, never past
//   need + AUTOBUF_CUSHION_CAP or AUTOBUF_MAX_FRAMES. Every client re-anchors its throttle when a
//   raise lands (OnPadBuffer), so a machine behind its pacing deadline keeps the new slack.
// Either only changes how many entries the owners keep in flight, never which entries are used.
constexpr u32 AUTOBUF_KEEP_DEPTH = 3;
constexpr u32 AUTOBUF_CUSHION_SAMPLES = 3;
constexpr u32 AUTOBUF_CUSHION_STEP = 4;
constexpr u32 AUTOBUF_CUSHION_CAP = 12;

u32 AutoBufferFramesForPing(u32 ping_ms)
{
  const u32 frames = (ping_ms * AUTOBUF_FRAME_NUM + AUTOBUF_FRAME_DEN - 1) / AUTOBUF_FRAME_DEN;
  return frames + AUTOBUF_SAFETY_FRAMES;
}

u32 AutoBufferTargetForPing(u32 ping_ms, u32 max_frames)
{
  return std::clamp(AutoBufferFramesForPing(ping_ms), AUTOBUF_MIN_FRAMES, max_frames);
}

// A guest's ping as MultiRoutePing takes it: 0 only while its first pong is still out (unknown,
// not fast); a measured 0 ms (a LAN guest) counts as 1.
u32 MultiGuestPing(bool has_ping, u32 ping)
{
  return has_ping ? std::max<u32>(ping, 1) : 0;
}

// Multi: the worst guest-to-guest route, from the pings of the guests that play (host to each,
// through MultiGuestPing): the two largest summed, plus the relay; one guest alone is just its own
// ping. 0 while any of them is unknown.
u32 MultiRoutePing(std::vector<u32> guest_pings)
{
  if (guest_pings.empty() || std::ranges::find(guest_pings, 0u) != guest_pings.end())
    return 0;
  std::ranges::sort(guest_pings, std::greater<>());
  if (guest_pings.size() == 1)
    return guest_pings[0];
  return guest_pings[0] + guest_pings[1] + AUTOBUF_MULTI_RELAY_MS;
}

// Before the boot only (StartGame); mid-battle it goes as XdNoticeKind::DelayAtLimit.
constexpr const char* MULTI_DELAY_LIMIT_LINE =
    "Input delay is at its limit for this room. Expect slowdown.";
}  // namespace

namespace
{
// Tells every guest that the room is gone; without this they wait for their own timeout. Waits for
// their answers for half a second at most.
void DisconnectPeers(ENetHost* host)
{
  for (size_t i = 0; i < host->peerCount; ++i)
    enet_peer_disconnect(&host->peers[i], 0);  // does nothing for one that is already leaving
  enet_host_flush(host);

  const auto all_gone = [host] {
    return std::all_of(host->peers, host->peers + host->peerCount, [](const ENetPeer& peer) {
      return peer.state == ENET_PEER_STATE_DISCONNECTED;
    });
  };
  const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
  while (!all_gone() && std::chrono::steady_clock::now() < end)
  {
    ENetEvent event;
    const int result = enet_host_service(host, &event, 10);
    // ENet stops at the first peer whose send fails; the others get their turn in the next round.
    if (result < 0)
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    if (result > 0 && event.type == ENET_EVENT_TYPE_RECEIVE)
      enet_packet_destroy(event.packet);
  }
}
}  // namespace

NetPlayServer::~NetPlayServer()
{
  // A guest's submitted team lives in the host's socket-3 save; hand that save
  // back to its owner now the room is gone, so the next solo boot (or the next
  // guest who submits nothing) uses the host's own team again -- and take the
  // .bak/.tmp copies of it with it, so nobody can read their opponent's spread
  // after the fact.
  //
  // Note this can land while emulation is still shutting down (NetPlayQuit
  // resets the client, which stops the game asynchronously, then resets the
  // server). OnRoomClosed defers the work until the GBA cores have flushed;
  // doing it inline here would be undone by the mGBA core's own save writeback.
  if (m_dialog)
    m_dialog->OnRoomClosed();

  if (is_connected)
  {
    m_do_loop = false;
    Common::ENet::WakeupThread(m_server);  // it may sleep for a second otherwise
    m_chunked_data_event.Set();
    m_chunked_data_complete_event.Set();
    if (m_chunked_data_thread.joinable())
      m_chunked_data_thread.join();
    m_thread.join();
    DisconnectPeers(m_server);
    enet_host_destroy(m_server);

    if (Common::g_MainNetHost.get() == m_server)
    {
      Common::g_MainNetHost.release();
    }

    if (m_traversal_client)
    {
      Common::g_TraversalClient->m_Client = nullptr;
      Common::ReleaseTraversalClient();
    }
  }

#ifdef USE_UPNP
  Common::UPnP::StopPortmapping();
#endif
}

// called from ---GUI--- thread
NetPlayServer::NetPlayServer(const u16 port, const bool forward_port, NetPlayUI* dialog,
                             const NetTraversalConfig& traversal_config)
    : m_dialog(dialog)
{
  // The room opens on the host's launcher pick. Values past a u8 behave as Free anyway
  // (FormatRules treats every unknown id as Free), so they travel as Free.
  {
    const int format = Config::Get(Config::MAIN_XD_FORMAT);
    m_xd_room_format = format >= 0 && format <= 0xFF ? format : 0;
  }

  //--use server time
  if (enet_initialize() != 0)
  {
    PanicAlertFmtT("Enet Didn't Initialize");
  }

  m_pad_map.fill(0);
  m_gba_config.fill({});
  m_wiimote_map.fill(0);

  if (traversal_config.use_traversal)
  {
    if (!Common::EnsureTraversalClient(traversal_config.traversal_host,
                                       traversal_config.traversal_port,
                                       traversal_config.traversal_port_alt, port))
    {
      return;
    }

    Common::g_TraversalClient->m_Client = this;
    m_traversal_client = Common::g_TraversalClient.get();

    m_server = Common::g_MainNetHost.get();

    if (Common::g_TraversalClient->HasFailed())
      Common::g_TraversalClient->ReconnectToServer();
  }
  else
  {
    ENetAddress serverAddr;
    serverAddr.host = ENET_HOST_ANY;
    serverAddr.port = port;
    m_server = enet_host_create(&serverAddr, 10, CHANNEL_COUNT, 0, 0);
    if (m_server != nullptr)
    {
      m_server->mtu = std::min(m_server->mtu, NetPlay::MAX_ENET_MTU);
      m_server->intercept = Common::ENet::InterceptCallback;

      // Inside the null check: SetupIndex publishes GetPort(), which dereferences m_server, so
      // with lobby publishing enabled a failed bind (port already in use) was a crash instead of
      // the "is_connected stays false" failure the caller handles.
      SetupIndex();
    }
  }
  if (m_server != nullptr)
  {
    is_connected = true;
    m_do_loop = true;
    m_thread = std::thread(&NetPlayServer::ThreadFunc, this);
    m_target_buffer_size = 5;
    // Opt-out automatic buffer sizing (UpdateAutoPadBuffer). Snapshot the
    // config here; the host UI flips it live through SetAutoPadBufferEnabled.
    m_auto_buffer_enabled.store(Config::Get(Config::NETPLAY_AUTO_BUFFER));
    m_auto_buffer_was_enabled = m_auto_buffer_enabled.load();
    m_chunked_data_thread = std::thread(&NetPlayServer::ChunkedDataThreadFunc, this);

#ifdef USE_UPNP
    if (forward_port && !traversal_config.use_traversal)
      Common::UPnP::TryPortmapping(port);
#endif
  }
}

static PlayerId* PeerPlayerId(ENetPeer* peer)
{
  return static_cast<PlayerId*>(peer->data);
}

static void ClearPeerPlayerId(ENetPeer* peer)
{
  if (peer->data)
  {
    delete PeerPlayerId(peer);
    peer->data = nullptr;
  }
}

template <typename T>
static bool IsValidPadIndex(const T& map_array, PadIndex index)
{
  return index >= 0 && static_cast<size_t>(index) < map_array.size();
}

void NetPlayServer::SetupIndex()
{
  if (!Config::Get(Config::NETPLAY_USE_INDEX) || Config::Get(Config::NETPLAY_INDEX_NAME).empty() ||
      Config::Get(Config::NETPLAY_INDEX_REGION).empty())
  {
    return;
  }

  NetPlaySession session;

  session.name = Config::Get(Config::NETPLAY_INDEX_NAME);
  session.region = Config::Get(Config::NETPLAY_INDEX_REGION);
  session.has_password = !Config::Get(Config::NETPLAY_INDEX_PASSWORD).empty();
  session.method = m_traversal_client ? "traversal" : "direct";
  session.game_id = m_selected_game_name.empty() ? "UNKNOWN" : m_selected_game_name;
  session.player_count = PlayingCount();
  session.in_game = m_is_running;
  session.port = GetPort();

  if (m_traversal_client)
  {
    if (!m_traversal_client->IsConnected())
      return;

    session.server_id = std::string(Common::g_TraversalClient->GetHostID().data(), 8);
  }
  else
  {
    session.server_id = GetExternalIPAddress();
    if (session.server_id.empty())
      return;
  }

  session.EncryptID(Config::Get(Config::NETPLAY_INDEX_PASSWORD));

  bool success = m_index.Add(session);
  if (m_dialog != nullptr)
    m_dialog->OnIndexAdded(success, success ? "" : m_index.GetLastError());

  m_index.SetErrorCallback([this] {
    if (m_dialog != nullptr)
      m_dialog->OnIndexRefreshFailed(m_index.GetLastError());
  });
}

// called from ---NETPLAY--- thread
void NetPlayServer::ThreadFunc()
{
#ifdef __ANDROID__
  // Keep this thread responsive under Android scheduling (URGENT_DISPLAY class).
  setpriority(PRIO_PROCESS, 0, -8);
#endif

  INFO_LOG_FMT(NETPLAY, "NetPlayServer starting.");

  while (m_do_loop)
  {
    // update pings every so many seconds
    if ((m_ping_timer.ElapsedMs() > 1000) || m_update_pings)
    {
      // only used as an identifier, not time value, so truncation is fine
      m_ping_key = static_cast<u32>(Common::Timer::NowMs());

      sf::Packet spac;
      spac << MessageID::Ping;
      spac << m_ping_key;

      m_ping_timer.Start();
      SendToClients(spac);

      m_index.SetPlayerCount(PlayingCount());
      m_index.SetGame(m_selected_game_name);
      m_index.SetInGame(m_is_running);

      m_update_pings = false;

      // Same 1 Hz tick that refreshes Player::ping is the sampling clock for
      // the automatic buffer. Uses the pings measured on the PREVIOUS tick,
      // which is exactly what we want -- fresh ones are still in flight.
      UpdateAutoPadBuffer();
    }

    ENetEvent netEvent;
    int net;
    if (m_traversal_client)
      m_traversal_client->HandleResends();
    net = enet_host_service(m_server, &netEvent, 1000);
    while (!m_async_queue.Empty())
    {
      INFO_LOG_FMT(NETPLAY, "Processing async queue event.");
      {
        std::lock_guard lkp(m_crit.players);
        INFO_LOG_FMT(NETPLAY, "Locked player mutex.");
        auto& e = m_async_queue.Front();
        if (e.target_mode == TargetMode::Only)
        {
          if (const auto it = m_players.find(e.target_pid); it != m_players.end())
            Send(it->second.socket, e.packet, e.channel_id);
        }
        else
        {
          SendToClients(e.packet, e.target_pid, e.channel_id);
        }
      }
      INFO_LOG_FMT(NETPLAY, "Processing async queue event done.");
      m_async_queue.Pop();
    }
    // XD seats: a fill is due after a format change, and after a start or a game ends (a Multi
    // room holds its seats while either is on).
    {
      const bool busy = IsStartingOrRunning() || m_xd_frozen;
      if (m_xd_was_busy && !busy)
        m_xd_seats_dirty = true;
      m_xd_was_busy = busy;
      if (!(busy && IsXdMultiRoom()) && m_xd_seats_dirty.exchange(false))
      {
        {
          std::lock_guard lkp(m_crit.players);
          FillXdSeatsLocked();
        }
        SendXdSeats();
      }
    }
    if (net > 0)
    {
      switch (netEvent.type)
      {
      case ENET_EVENT_TYPE_CONNECT:
      {
        // Actual client initialization is deferred to the receive event, so here
        // we'll just log the new connection.
        INFO_LOG_FMT(NETPLAY, "Peer connected from: {:x}:{}", netEvent.peer->address.host,
                     netEvent.peer->address.port);
      }
      break;
      case ENET_EVENT_TYPE_RECEIVE:
      {
        INFO_LOG_FMT(NETPLAY, "enet_host_service: receive event");

        sf::Packet rpac;
        rpac.append(netEvent.packet->data, netEvent.packet->dataLength);

        if (!netEvent.peer->data)
        {
          // uninitialized client, we'll assume this is their initialization packet
          ConnectionError error;
          {
            INFO_LOG_FMT(NETPLAY, "Initializing peer {:x}:{}", netEvent.peer->address.host,
                         netEvent.peer->address.port);
            std::lock_guard lkg(m_crit.game);
            error = OnConnect(netEvent.peer, rpac);
          }

          if (error != ConnectionError::NoError)
          {
            INFO_LOG_FMT(NETPLAY, "Error {} initializing peer {:x}:{}", u8(error),
                         netEvent.peer->address.host, netEvent.peer->address.port);

            sf::Packet spac;
            spac << error;
            // don't need to lock, this client isn't in the client map
            Send(netEvent.peer, spac);

            ClearPeerPlayerId(netEvent.peer);
            enet_peer_disconnect_later(netEvent.peer, 0);
          }
        }
        else
        {
          auto it = m_players.find(*PeerPlayerId(netEvent.peer));
          Client& client = it->second;
          if (OnData(rpac, client) != 0)
          {
            INFO_LOG_FMT(NETPLAY, "Invalid packet from client {}, disconnecting.", client.pid);

            // if a bad packet is received, disconnect the client
            std::lock_guard lkg(m_crit.game);
            OnDisconnect(client);

            ClearPeerPlayerId(netEvent.peer);
          }
          else
          {
            INFO_LOG_FMT(NETPLAY, "successfully handled packet from client {}", client.pid);
          }
        }
        enet_packet_destroy(netEvent.packet);
      }
      break;
      case ENET_EVENT_TYPE_DISCONNECT:
      {
        INFO_LOG_FMT(NETPLAY, "enet_host_service: disconnect event");

        std::lock_guard lkg(m_crit.game);
        if (!netEvent.peer->data)
        {
          ERROR_LOG_FMT(NETPLAY, "enet_host_service: no peer data");
          break;
        }
        const auto player_id = *PeerPlayerId(netEvent.peer);
        auto it = m_players.find(player_id);
        if (it != m_players.end())
        {
          Client& client = it->second;
          INFO_LOG_FMT(NETPLAY, "Disconnecting client {}.", client.pid);
          OnDisconnect(client);

          ClearPeerPlayerId(netEvent.peer);
        }
        else
        {
          ERROR_LOG_FMT(NETPLAY, "Invalid player {} to disconnect.", player_id);
        }
      }
      break;
      default:
        // not a valid switch case due to not technically being part of the enum
        if (static_cast<int>(netEvent.type) == Common::ENet::SKIPPABLE_EVENT)
          INFO_LOG_FMT(NETPLAY, "enet_host_service: skippable packet event");
        else
          ERROR_LOG_FMT(NETPLAY, "enet_host_service: unknown event type: {}", int(netEvent.type));
        break;
      }
    }
    else if (net == 0)
    {
      INFO_LOG_FMT(NETPLAY, "enet_host_service: no event occurred");
    }
    else
    {
      ERROR_LOG_FMT(NETPLAY, "enet_host_service error: {}", net);
    }
  }

  INFO_LOG_FMT(NETPLAY, "NetPlayServer shutting down.");

  // close listening socket and client sockets
  for (const auto& player_entry : std::views::values(m_players))
  {
    ClearPeerPlayerId(player_entry.socket);
    enet_peer_disconnect(player_entry.socket, 0);
  }
  m_players.clear();
}

static void SendSyncIdentifier(sf::Packet& spac, const SyncIdentifier& sync_identifier)
{
  // We cast here due to a potential long vs long long mismatch
  spac << static_cast<u64>(sync_identifier.dol_elf_size);

  spac << sync_identifier.game_id;
  spac << sync_identifier.revision;
  spac << sync_identifier.disc_number;
  spac << sync_identifier.is_datel;

  for (const u8& x : sync_identifier.sync_hash)
    spac << x;
}

// called from ---NETPLAY--- thread
ConnectionError NetPlayServer::OnConnect(ENetPeer* incoming_connection, sf::Packet& received_packet)
{
  const ConnectRequest request = ReadConnectRequest(received_packet);
  if (request.compat_id != COMPAT_ID)
  {
    INFO_LOG_FMT(NETPLAY, "Refused a joiner: compatibility id {:.40}, this build has {}.",
                 request.compat_id, COMPAT_ID);
    return ConnectionError::VersionMismatch;
  }

  // m_xd_frozen: an XD Start has claimed the seats and is writing the pad map, and a joiner
  // assigned a pad slot now (AssignNewUserAPad) could land in it before m_start_pending rises.
  // A join already past this check holds m_crit.game, which ClaimXdStart waits out.
  if (m_is_running || m_start_pending || m_xd_frozen)
    return ConnectionError::GameRunning;

  if (m_players.size() >= 255)
    return ConnectionError::ServerFull;

  Client new_player{};
  new_player.pid = GiveFirstAvailableIDTo(incoming_connection);
  new_player.socket = incoming_connection;

  new_player.revision = request.revision;
  new_player.name = request.player_name;
  new_player.arch = request.arch;  // absent -> stays "" -> treated as "other"

  if (StringUTF8CodePointCount(new_player.name) > MAX_NAME_LENGTH)
    return ConnectionError::NameTooLong;

  // Builds with the same COMPAT_ID may differ, so the log says which ones met.
  const std::string build_line =
      fmt::format("player-build pid={} arch={:.16} orrelink={:.16} git={:.40}", new_player.pid,
                  request.arch, request.app_version, request.git_revision);
  INFO_LOG_FMT(NETPLAY, "{}", build_line);
#ifdef HAS_LIBMGBA
  GBADetectLog::LogPostSession(build_line);
#endif

  // A fresh serial and the back of the line for the XD opponent seat, rejoiners included, so a
  // reused pid never inherits a seat or a submitted team.
  new_player.xd_serial = new_player.xd_queue = ++m_xd_counter;

  // Update time in milliseconds of no acknowledgment of
  // sent packets before a connection is deemed disconnected
  enet_peer_timeout(incoming_connection, 0, PEER_TIMEOUT.count(), PEER_TIMEOUT.count());

  // force a ping on first netplay loop
  m_update_pings = true;

  AssignNewUserAPad(new_player);

  // tell other players a new player joined
  SendResponseToAllPlayers(MessageID::PlayerJoin, new_player.pid, new_player.name,
                           new_player.revision);

  // tell new client they connected and their ID
  SendResponseToPlayer(new_player, MessageID::ConnectionSuccessful, new_player.pid);

  // tell new client the selected game
  if (!m_selected_game_name.empty())
  {
    sf::Packet send_packet;
    send_packet << MessageID::ChangeGame;
    SendSyncIdentifier(send_packet, m_selected_game_identifier);
    send_packet << m_selected_game_name;
    Send(new_player.socket, send_packet);
  }

  if (!m_host_input_authority)
    SendResponseToPlayer(new_player, MessageID::PadBuffer, m_target_buffer_size);

  SendResponseToPlayer(new_player, MessageID::HostInputAuthority, m_host_input_authority);

  for (const auto& existing_player : std::views::values(m_players))
  {
    SendResponseToPlayer(new_player, MessageID::PlayerJoin, existing_player.pid,
                         existing_player.name, existing_player.revision);

    SendResponseToPlayer(new_player, MessageID::GameStatus, existing_player.pid,
                         static_cast<u8>(existing_player.game_status));
  }

  if (Config::Get(Config::NETPLAY_ENABLE_QOS))
    new_player.qos_session = Common::QoSSession(new_player.socket);

  ENetPeer* const joined_socket = new_player.socket;
  {
    std::lock_guard lkp(m_crit.players);
    // add new player to list of players
    m_players.emplace(*PeerPlayerId(new_player.socket), std::move(new_player));
    FillXdSeatsLocked();
    // sync pad mappings with everyone
    UpdatePadMapping();
    UpdateGBAConfig();
    UpdateWiimoteMapping();
  }

  // After the emplace: the joiner gets it behind its PlayerJoin and GameStatus burst.
  SendXdSeats();
  // The room's format, late joiners included. A change queued after this read reaches them too:
  // SetXdFormat's broadcast goes out on this thread after this join has finished.
  {
    sf::Packet spac;
    spac << MessageID::XdFormat;
    spac << static_cast<u8>(m_xd_room_format.load());
    Send(joined_socket, spac);
  }

  // The new player has not answered a ping yet, and the handshake traffic just
  // skewed everyone else's. Let the automatic buffer take one clean sample
  // before it believes anything (netplay thread owns these fields).
  m_auto_buffer_raise_streak = 0;
  m_auto_buffer_lower_streak = 0;
  m_auto_buffer_cushion_streak = 0;
  m_auto_buffer_quiet_until_ms = Common::Timer::NowMs() + AUTOBUF_SETTLE_ROSTER_MS;

  return ConnectionError::NoError;
}

// called from ---NETPLAY--- thread
unsigned int NetPlayServer::OnDisconnect(const Client& player)
{
  const PlayerId pid = player.pid;

#ifdef HAS_LIBMGBA
  {
    // LogPostSession writes through the live sink while a session is open and
    // appends to the last log otherwise, with no window between the two.
    GBADetectLog::LogPostSession(
        fmt::format("player-left pid={} running={}", pid, m_is_running ? 1 : 0));
  }
#endif

  // Roster change: same reasoning as in OnConnect.
  m_auto_buffer_raise_streak = 0;
  m_auto_buffer_lower_streak = 0;
  m_auto_buffer_cushion_streak = 0;
  m_auto_buffer_quiet_until_ms = Common::Timer::NowMs() + AUTOBUF_SETTLE_ROSTER_MS;

  // XD Netplay notices and state check: a pid can be reused by the next joiner.
  m_xd_away.erase(pid);
  m_xd_last_left_ms.erase(pid);
  m_sd_spectators_warned.erase(pid);
  m_sd_spec_streak.erase(pid);
  m_sd_last_slot.erase(pid);
  for (auto& pending : m_sd_pending)
  {
    for (auto& reports : std::views::values(pending))
      reports.erase(pid);
  }
  m_pad_health.erase(pid);

  if (m_is_running)
  {
    for (PlayerId& mapping : m_pad_map)
    {
      if (mapping == pid && pid != 1)
      {
        std::lock_guard lkg(m_crit.game);
        m_is_running = false;

        sf::Packet spac;
        spac << MessageID::DisableGame;
        // this thread doesn't need players lock
        SendToClients(spac);
        break;
      }
    }

    for (PlayerId& mapping : m_wiimote_map)
    {
      if (m_is_running && mapping == pid && pid != 1)
      {
        std::lock_guard lkg(m_crit.game);
        m_is_running = false;

        sf::Packet spac;
        spac << MessageID::DisableGame;
        // this thread doesn't need players lock
        SendToClients(spac);
        break;
      }
    }
  }

  if (m_start_pending)
  {
    ChunkedDataAbort();
    m_dialog->OnGameStartAborted();
    m_start_pending = false;
  }

  sf::Packet spac;
  spac << MessageID::PlayerLeave;
  spac << pid;

  enet_peer_disconnect(player.socket, 0);

  std::lock_guard lkp(m_crit.players);
  auto it = m_players.find(player.pid);
  if (it != m_players.end())
    m_players.erase(it);

  // alert other players of disconnect
  SendToClients(spac);
  // The seat may pass to the next player in line (in a Multi room, once no start or game is on).
  // The slot owner is left alone: staleness is by serial and is resolved at the next submission
  // or Start.
  FillXdSeatsLocked();
  SendXdSeats();

  for (size_t i = 0; i < m_pad_map.size(); ++i)
  {
    if (m_pad_map[i] == pid)
    {
      m_pad_map[i] = 0;
      m_gba_config[i].enabled = false;
      UpdatePadMapping();
      UpdateGBAConfig();
    }
  }

  for (PlayerId& mapping : m_wiimote_map)
  {
    if (mapping == pid)
    {
      mapping = 0;
      UpdateWiimoteMapping();
    }
  }

  return 0;
}

// called from ---GUI--- thread
PadMappingArray NetPlayServer::GetPadMapping() const
{
  return m_pad_map;
}

GBAConfigArray NetPlayServer::GetGBAConfig() const
{
  return m_gba_config;
}

PadMappingArray NetPlayServer::GetWiimoteMapping() const
{
  return m_wiimote_map;
}

// called from ---GUI--- thread
void NetPlayServer::SetPadMapping(const PadMappingArray& mappings)
{
  m_pad_map = mappings;
  UpdatePadMapping();
}

// called from ---GUI--- thread
void NetPlayServer::SetGBAConfig(const GBAConfigArray& mappings, bool update_rom)
{
#ifdef HAS_LIBMGBA
  m_gba_config = mappings;
  if (update_rom)
  {
    for (size_t i = 0; i < m_gba_config.size(); ++i)
    {
      auto& config = m_gba_config[i];
      if (!config.enabled)
        continue;
      std::string rom_path = Config::Get(Config::MAIN_GBA_ROM_PATHS[i]);
      config.has_rom = HW::GBA::Core::GetRomInfo(rom_path.c_str(), config.hash, config.title);
    }
  }
#endif
  UpdateGBAConfig();
}

// called from ---GUI--- thread
void NetPlayServer::SetWiimoteMapping(const PadMappingArray& mappings)
{
  m_wiimote_map = mappings;
  UpdateWiimoteMapping();
}

// called from ---GUI--- thread and ---NETPLAY--- thread
void NetPlayServer::UpdatePadMapping()
{
  sf::Packet spac;
  spac << MessageID::PadMapping;
  for (PlayerId mapping : m_pad_map)
  {
    spac << mapping;
  }
  SendToClients(spac);
}

// called from ---GUI--- thread and ---NETPLAY--- thread
void NetPlayServer::UpdateGBAConfig()
{
  sf::Packet spac;
  spac << MessageID::GBAConfig;
  for (const auto& config : m_gba_config)
  {
    spac << config.enabled << config.has_rom << config.title;
    for (auto& data : config.hash)
      spac << data;
  }
  SendToClients(spac);
}

// called from ---NETPLAY--- thread
void NetPlayServer::UpdateWiimoteMapping()
{
  sf::Packet spac;
  spac << MessageID::WiimoteMapping;
  for (PlayerId mapping : m_wiimote_map)
  {
    spac << mapping;
  }
  SendToClients(spac);
}

// called from ---GUI--- thread and ---NETPLAY--- thread
void NetPlayServer::AdjustPadBufferSize(unsigned int size)
{
  std::lock_guard lkg(m_crit.game);

  m_target_buffer_size = size;

  // not needed on clients with host input authority
  if (!m_host_input_authority)
  {
    // tell clients to change buffer size
    sf::Packet spac;
    spac << MessageID::PadBuffer;
    spac << m_target_buffer_size;

    SendAsyncToClients(std::move(spac));
  }
}

// Automatic pad buffer sizing. Formula, rationale and every tuning constant are
// documented on the AUTOBUF_* block at the top of this file.
//
// called from ---NETPLAY--- thread only (the 1 Hz ping tick in ThreadFunc).
// m_players and every m_auto_buffer_* field except the atomic flag are owned by
// this thread, so nothing here locks.
void NetPlayServer::UpdateAutoPadBuffer()
{
  const bool enabled = m_auto_buffer_enabled.load();
  const u64 now_ms = Common::Timer::NowMs();
  // Consumed every tick, whatever returns early below, so a decision never reads old reports.
  const PadHealthTick health = TakePadHealthTick();

  // Re-enabled from the UI: start from a clean slate and take one settled
  // sample before touching anything.
  if (enabled && !m_auto_buffer_was_enabled)
  {
    m_auto_buffer_raise_streak = 0;
    m_auto_buffer_lower_streak = 0;
    m_auto_buffer_cushion_streak = 0;
    m_auto_buffer_quiet_until_ms = now_ms + AUTOBUF_SETTLE_ROSTER_MS;
  }
  m_auto_buffer_was_enabled = enabled;
  if (!enabled)
    return;

  // Host input authority has no single host-owned buffer to size: each client
  // sets its own (NETPLAY_CLIENT_BUFFER_SIZE) and AdjustPadBufferSize does not
  // even broadcast. Leave those modes alone.
  if (m_host_input_authority)
    return;

  // Boot/stop is a huge ping disturbance in both directions.
  if (m_is_running != m_auto_buffer_was_running)
  {
    m_auto_buffer_was_running = m_is_running;
    m_auto_buffer_raise_streak = 0;
    m_auto_buffer_lower_streak = 0;
    m_auto_buffer_cushion_streak = 0;
    m_auto_buffer_quiet_until_ms = now_ms + AUTOBUF_SETTLE_GAME_MS;
    return;
  }

  // A start is in flight: SyncSaveData/SyncCodes are pushing megabytes and the
  // pings they produce are pure noise. Hold, and re-settle once it lands.
  if (m_start_pending)
  {
    m_auto_buffer_raise_streak = 0;
    m_auto_buffer_lower_streak = 0;
    m_auto_buffer_cushion_streak = 0;
    m_auto_buffer_quiet_until_ms = now_ms + AUTOBUF_SETTLE_GAME_MS;
    return;
  }

  if (now_ms < m_auto_buffer_quiet_until_ms)
    return;

  // Nobody to be late from. (The host's own loopback client always reports ~0.)
  if (m_players.size() < 2)
  {
    m_auto_buffer_raise_streak = 0;
    m_auto_buffer_lower_streak = 0;
    m_auto_buffer_cushion_streak = 0;
    return;
  }

  // Only players whose pads other clients actually block on should drive the
  // buffer; a spectator's bad link stalls nobody but itself. If no mapping
  // exists yet (early lobby), fall back to everyone.
  // A Multi room: every machine waits on every other, and the worst route runs guest to guest
  // through the host, so the need is sized from the two slowest guests' pings summed
  // (MultiRoutePing). In its lobby the players are the host and the seat holders (the lobby pad
  // map is 1v1-shaped); in a game the pad map decides, as below. The same seat rule sizes a lobby
  // whose pad map a Multi game left behind ({host, s2, s3, s4} until the next Start maps again),
  // so a room that goes back to 1v1 is sized for the host and its Seat 3, not the old seats.
  // A 1v1 room whose host watches is routed the same way: GBA 1's and GBA 2's inputs both run
  // through the host to the other joiner (in a game: this start's claim; in the lobby: the flag).
  const bool multi = IsXdMultiRoom() ||
                     (m_is_running ? m_xd_watch_start.load() : XdHostWatchingLocked());
  const bool lobby_by_seat = !m_is_running && (multi || m_xd_multi_wire);
  const u32 max_frames = multi ? AUTOBUF_MAX_FRAMES_MULTI : AUTOBUF_MAX_FRAMES;
  u32 max_ping = 0;
  bool any_mapped = false;
  std::vector<u32> guest_pings;
  for (const auto& [pid, client] : m_players)
  {
    // In the lobby a watcher can still hold a pad slot from AssignNewUserAPad, and nobody waits
    // on it. In a game the pad map decides: a seated player who ticked Watch only during the
    // save sync still plays this battle.
    const bool plays = lobby_by_seat ?
                           (client.IsHost() || client.xd_seat != 0) :
                           PlayerHasControllerMapped(pid) && !(client.xd_watching && !m_is_running);
    if (!plays)
      continue;
    any_mapped = true;
    max_ping = std::max(max_ping, client.ping);
    if (!client.IsHost())
      guest_pings.push_back(MultiGuestPing(client.has_ping, client.ping));
  }
  if (!any_mapped)
  {
    for (const auto& client : std::views::values(m_players))
    {
      max_ping = std::max(max_ping, client.ping);
      if (!client.IsHost())
        guest_pings.push_back(MultiGuestPing(client.has_ping, client.ping));
    }
  }
  if (multi)
    max_ping = MultiRoutePing(std::move(guest_pings));

  // No pong has come back yet -- 0 is "unknown", not "instant".
  if (max_ping == 0)
    return;

  const u32 need = AutoBufferTargetForPing(max_ping, max_frames);
  const u32 current = m_target_buffer_size;
  const char* const multi_field = multi ? " multi=1" : "";

  // Multi: the worst route needs more than the cap. Said once per game, in the room chat only:
  // this is mid-battle, so it goes as a notice each client writes with AppendChatQuiet (a plain
  // chat line would also be drawn over the game).
  if (multi && m_is_running && AutoBufferFramesForPing(max_ping) > max_frames &&
      !m_auto_buffer_limit_warned.exchange(true))
  {
    SendXdNoticeToAll(XdNoticeKind::DelayAtLimit, 0, 0);
  }

  // Players report PadHealth only while a game runs; in the lobby ping alone decides, as before.
  const bool use_health = m_is_running;
  if (use_health)
  {
    if (health.starving)
      ++m_auto_buffer_cushion_streak;
    else if (health.all_reported)
      m_auto_buffer_cushion_streak = 0;
  }

  u32 next = current;
  const char* why = nullptr;
  std::string why_detail;
  if (use_health && m_auto_buffer_cushion_streak >= AUTOBUF_CUSHION_SAMPLES &&
      now_ms - m_auto_buffer_last_change_ms >= AUTOBUF_COOLDOWN_MS)
  {
    const u32 cap = std::min(std::max(need + AUTOBUF_CUSHION_CAP, current), max_frames);
    const u32 cushion = std::min(current + AUTOBUF_CUSHION_STEP, cap);
    if (cushion > current)
    {
      next = cushion;
      why = "cushion";
      why_detail = " " + health.detail;
    }
  }

  if (why == nullptr)
  {
    if (need > current)
    {
      m_auto_buffer_lower_streak = 0;
      ++m_auto_buffer_raise_streak;
    }
    else if (need + AUTOBUF_LOWER_SLACK <= current)
    {
      m_auto_buffer_raise_streak = 0;
      if (use_health && health.low)
      {
        // Ping says there is slack, but a player's queues say there is none on their side, and a
        // lower takes an entry from both sides at once.
        m_auto_buffer_lower_streak = 0;
        if (!m_auto_buffer_veto_logged)
        {
          m_auto_buffer_veto_logged = true;
          const std::string detail =
              fmt::format("buf {} kept ping={}ms need={} why=lower-veto {}{}", current, max_ping,
                          need, health.detail, multi_field);
          NOTICE_LOG_FMT(NETPLAY, "AutoBuffer {}", detail);
#ifdef HAS_LIBMGBA
          GBADetectLog::LogEvent(0, 0, "autobuf", detail);
#endif
        }
        return;
      }
      // A player whose report has not come in yet: no vote either way this second.
      if (use_health && !health.all_reported)
        return;
      ++m_auto_buffer_lower_streak;
    }
    else
    {
      // Inside the dead band: the current size is right. Forget both streaks so
      // a change always needs its full run of *consecutive* samples.
      m_auto_buffer_raise_streak = 0;
      m_auto_buffer_lower_streak = 0;
      return;
    }

    if (now_ms - m_auto_buffer_last_change_ms < AUTOBUF_COOLDOWN_MS)
      return;

    if (m_auto_buffer_raise_streak >= AUTOBUF_RAISE_SAMPLES)
    {
      // Jump straight to what the link needs: starvation hurts every frame until
      // it is fixed, so there is nothing to gain by creeping upward.
      next = need;
      why = "raise";
    }
    else if (m_auto_buffer_lower_streak >= AUTOBUF_LOWER_SAMPLES)
    {
      // Give back one frame at a time. Shedding delay is never urgent, and a slow
      // walk down re-measures at each step instead of overshooting into stutter.
      // (The dead band already makes a lower vote impossible at the floor; the
      // guard is here so the unsigned subtraction can never wrap regardless.)
      next = current > AUTOBUF_MIN_FRAMES ? current - 1 : current;
      why = "lower";
    }
  }

  if (why == nullptr || next == current)
    return;

  m_auto_buffer_raise_streak = 0;
  m_auto_buffer_lower_streak = 0;
  m_auto_buffer_cushion_streak = 0;
  m_auto_buffer_veto_logged = false;
  m_auto_buffer_last_change_ms = now_ms;

  const std::string detail =
      fmt::format("buf {}->{} ping={}ms need={} why={}{} players={} running={}{}", current, next,
                  max_ping, need, why, why_detail, m_players.size(), m_is_running ? 1 : 0,
                  multi_field);
  NOTICE_LOG_FMT(NETPLAY, "AutoBuffer {}", detail);
#ifdef HAS_LIBMGBA
  // Same session log and same sock=0 channel as the NetLat lines, so a user's
  // shared log shows the buffer decision right next to the stall it answered.
  // tick=0: this is the netplay thread, which must not read CoreTiming
  // (CoreTimingManager::GetTicks is documented CPU-thread-only).
  GBADetectLog::LogEvent(0, 0, "autobuf", detail);
#endif

  AdjustPadBufferSize(next);
}

// ---NETPLAY--- thread, once per UpdateAutoPadBuffer tick: fold the players' PadHealth reports
// since the last tick and start the next window. Players are those with a pad in the running game.
NetPlayServer::PadHealthTick NetPlayServer::TakePadHealthTick()
{
  PadHealthTick tick;
  for (const auto& [pid, client] : m_players)
  {
    if (!m_is_running || client.current_game != m_current_game || !PlayerHasControllerMapped(pid))
      continue;
    PadHealthState& state = m_pad_health[pid];
    if (!state.reported)
    {
      tick.all_reported = false;
      continue;
    }
    if (state.low || state.starving)
    {
      tick.low = tick.low || state.low;
      tick.starving = tick.starving || state.starving;
      if (tick.detail.empty())
        tick.detail = state.detail;
    }
  }
  for (auto& state : std::views::values(m_pad_health))
    state = PadHealthState{};
  return tick;
}

void NetPlayServer::SetPadBufferSizeManual(unsigned int size)
{
  // Manual wins, permanently: the host asked for a number, so the sizer stops
  // rather than overwriting it on the next tick. The host UI mirrors this by
  // clearing its "Auto" checkbox, so the reason is visible, not mysterious.
  SetAutoPadBufferEnabled(false);
  AdjustPadBufferSize(size);
}

// called from ---GUI--- thread
void NetPlayServer::SetAutoPadBufferEnabled(const bool enabled)
{
  if (m_auto_buffer_enabled.exchange(enabled) == enabled)
    return;

  Config::SetBaseOrCurrent(Config::NETPLAY_AUTO_BUFFER, enabled);
  INFO_LOG_FMT(NETPLAY, "Automatic pad buffer {}.", enabled ? "enabled" : "disabled");
  // The netplay thread picks the change up on its next tick and resets its own
  // hysteresis state there; nothing else to do from here.
}

void NetPlayServer::SetHostInputAuthority(const bool enable)
{
  std::lock_guard lkg(m_crit.game);

  m_host_input_authority = enable;

  // tell clients about the new value
  sf::Packet spac;
  spac << MessageID::HostInputAuthority;
  spac << m_host_input_authority;

  SendAsyncToClients(std::move(spac));

  // resend pad buffer to clients when disabled
  if (!m_host_input_authority)
    AdjustPadBufferSize(m_target_buffer_size);
}

void NetPlayServer::SendAsync(sf::Packet&& packet, const PlayerId pid, const u8 channel_id)
{
  {
    std::lock_guard lkq(m_crit.async_queue_write);
    m_async_queue.Push(AsyncQueueEntry{std::move(packet), pid, TargetMode::Only, channel_id});
  }
  Common::ENet::WakeupThread(m_server);
}

void NetPlayServer::SendAsyncToClients(sf::Packet&& packet, const PlayerId skip_pid,
                                       const u8 channel_id)
{
  {
    std::lock_guard lkq(m_crit.async_queue_write);
    m_async_queue.Push(
        AsyncQueueEntry{std::move(packet), skip_pid, TargetMode::AllExcept, channel_id});
  }
  Common::ENet::WakeupThread(m_server);
}

void NetPlayServer::SendChunked(sf::Packet&& packet, const PlayerId pid, const std::string& title)
{
  {
    std::lock_guard lkq(m_crit.chunked_data_queue_write);
    m_chunked_data_queue.Push(
        ChunkedDataQueueEntry{std::move(packet), pid, TargetMode::Only, title});
  }
  m_chunked_data_event.Set();
}

void NetPlayServer::SendChunkedToClients(sf::Packet&& packet, const PlayerId skip_pid,
                                         const std::string& title)
{
  {
    std::lock_guard lkq(m_crit.chunked_data_queue_write);
    m_chunked_data_queue.Push(
        ChunkedDataQueueEntry{std::move(packet), skip_pid, TargetMode::AllExcept, title});
  }
  m_chunked_data_event.Set();
}

// called from ---NETPLAY--- thread
unsigned int NetPlayServer::OnData(sf::Packet& packet, Client& player)
{
  MessageID mid;
  packet >> mid;

  INFO_LOG_FMT(NETPLAY, "Got client message: {:x} from client {}", static_cast<u8>(mid),
               player.pid);

  // don't need lock because this is the only thread that modifies the players
  // only need locks for writes to m_players in this thread

  switch (mid)
  {
  case MessageID::ChatMessage:
  {
    std::string msg;
    packet >> msg;

    // send msg to other clients
    sf::Packet spac;
    spac << MessageID::ChatMessage;
    spac << player.pid;
    spac << msg;

    SendToClients(spac, player.pid);
  }
  break;

  case MessageID::TeamData:
  {
    std::string text;
    packet >> text;

    // Untrusted remote input: cap it before it reaches the parser. A real
    // six-Pokemon Showdown export is well under 2 KB.
    constexpr size_t MAX_TEAM_TEXT = 16 * 1024;
    std::string result;   // for the room: "<name> submitted a team: <result>"
    std::string refusal;  // for the sender only
    // The team itself was refused. The reason can name a Pokemon of it, so only the sender and
    // the host, whose machine checked it, get to read it.
    bool team_refused = false;
    bool seats_changed = false;
    bool staged;
    {
      std::lock_guard lkp(m_crit.players);
      staged = IsXdMultiRoom() || XdHostWatchingLocked();
    }
    if (staged)
    {
      // Multi, or a 1v1 room whose host watches: the team goes to this player's own stage file
      // (keyed by connection serial), which the host copies into their seat's boot save at Start.
      // The GBA 2 slot is never touched.
      std::lock_guard lk(m_xd_seat_mutex);
      u8 seat;
      u32 serial;
      {
        std::lock_guard lkp(m_crit.players);
        seat = player.xd_seat;
        serial = player.xd_serial;
      }
      if (seat < 2)
      {
        refusal = "Only seated players can submit a team.";
      }
      else if (text.size() > MAX_TEAM_TEXT)
      {
        result = "team rejected (too large)";
      }
      else if (m_xd_frozen || m_is_running || m_start_pending)
      {
        // The boot saves are written at Start from the stages; a stage written now would miss
        // this battle, and saying it landed would be a lie.
        result = "not applied - a battle is already running. Back out, then submit "
                 "before the host starts the next one.";
      }
      else if (m_dialog)
      {
        const XdTeamResult submitted = m_dialog->OnTeamSubmission(
            player.name, text, XdTeamTarget{.device = seat - 1, .stage_serial = serial});
        result = submitted.line;
        team_refused = !submitted.applied;
        if (submitted.applied)
        {
          std::lock_guard lkp(m_crit.players);
          player.xd_stage = true;
          seats_changed = true;
        }
      }
    }
    else
    {
      // Excludes a Start's claim of the seat and the saves (ClaimXdStart). Held across the write,
      // so a Start that arrives now waits for it and then boots with it.
      std::lock_guard lk(m_xd_seat_mutex);
      PlayerId opponent;
      bool stale;
      {
        std::lock_guard lkp(m_crit.players);
        opponent = GetXdOpponentLocked();
        stale = XdSlotStaleLocked(opponent);
      }
      if (player.pid != opponent)
      {
        // A watcher, someone waiting for the seat, or a sheet sent just before a seat change.
        // Nothing is written and the room is not told.
        refusal = "Only the opponent can submit a team.";
      }
      else if (text.size() > MAX_TEAM_TEXT)
      {
        result = "team rejected (too large)";
      }
      else if (m_xd_frozen || m_is_running || m_start_pending)
      {
        // Saves were read and synced when this battle started, and the host's
        // save file is now owned by the live mGBA core (which rewrites it from
        // its in-memory copy at shutdown), so a write here would be silently
        // discarded. Reject honestly instead of claiming a queue we don't have.
        //
        // m_start_pending closes the launch window too: RequestStartGame has
        // already read the save AND the enabled-codes INIs (SyncSaveData /
        // SyncCodes) but the game is not yet marked running while the chunks
        // upload. A submission landing there would rewrite files the host boots
        // from AFTER the guest's copies were taken -- the two machines would
        // hold a different party and a different cosmetic AR block, the one way
        // this message could ever cause a desync. m_xd_frozen covers the start
        // before m_start_pending rises.
        result = "not applied - a battle is already running. Back out, then submit "
                 "before the host starts the next one.";
      }
      else if (!Core::IsUninitialized(Core::System::GetInstance()) ||
               (stale && !ResetXdSlotLocked(/*announce=*/false)))
      {
        // m_is_running drops at StopGame, before the host's GBA core has flushed its save. A
        // write now would be overwritten by that flush.
        result = "not applied - the last battle is still closing. Send it again; if this keeps "
                 "happening, the host restarts OrreLink.";
      }
      else
      {
        // The write completes synchronously here, before the chat ack below and
        // therefore before any Start can read the file.
        XdTeamResult submitted;
        if (m_dialog)
          submitted = m_dialog->OnTeamSubmission(player.name, text, XdTeamTarget{});
        result = submitted.line;
        team_refused = !submitted.applied;
        // Recorded even when the injection failed: after the reset above the slot holds only the
        // host's data or this sender's, and OnTeamSubmission already stashed this sender's model.
        m_xd_slot_owner = player.xd_serial;
        m_xd_slot_owner_name = player.name;
        // A refused team leaves an accepted one of the same player in place.
        if (submitted.applied)
          m_xd_slot_team_in = true;
        seats_changed = true;
      }
    }

    if (seats_changed)
      SendXdSeats();
    if (!refusal.empty())
      SendResponseToPlayer(player, MessageID::ChatMessage, PlayerId{0}, refusal);
    // Every client shows this line, the host's own included, so the host UI is not told directly.
    if (!result.empty() && !team_refused)
      SendChatMessage(fmt::format("{} submitted a team: {}", player.name, result));
    if (!result.empty() && team_refused)
    {
      std::lock_guard lkp(m_crit.players);
      for (const Client& client : std::views::values(m_players))
      {
        const bool knows = client.pid == player.pid || client.IsHost();
        SendResponseToPlayer(client, MessageID::ChatMessage, PlayerId{0},
                             fmt::format("{} submitted a team: {}", player.name,
                                         knows ? result : std::string("team refused")));
      }
    }
  }
  break;

  case MessageID::XdWatch:
  {
    bool watching = false;
    packet >> watching;
    // The host may watch a 1v1 room (two joiners play GBA 1 and GBA 2); in Multi it is Seat 1.
    if (player.xd_watching == watching || (player.IsHost() && watching && IsXdMultiRoom()))
      break;
    // The host switching between playing and watching changes where teams live (the GBA 2 slot
    // for a 1v1 opponent, a stage per seat when the host watches): every team in so far is out,
    // so an older team can never play. The slot is reset before its next use.
    bool teams_reset = false;
    std::unique_lock<std::mutex> seat_lock;
    if (player.IsHost())
    {
      seat_lock = std::unique_lock<std::mutex>(m_xd_seat_mutex);
      if (m_xd_slot_owner != 0)
      {
        m_xd_slot_owner = XD_SLOT_OWNER_ORPHANED;
        m_xd_slot_team_in = false;
        teams_reset = true;
      }
      std::lock_guard lkp(m_crit.players);
      for (auto& client : std::views::values(m_players))
      {
        teams_reset |= client.xd_stage;
        client.xd_stage = false;
      }
    }
    {
      std::lock_guard lkp(m_crit.players);
      player.xd_watching = watching;
      // Back of the line: switching back to playing never takes the seat from anyone. The host
      // has no place in line: it never holds a joiner's seat.
      if (!watching && !player.IsHost())
        player.xd_queue = ++m_xd_counter;
      // Watching gives the seat up (in a Multi room only once no start or game is on).
      FillXdSeatsLocked();
    }
    seat_lock = {};
    // Stored now, used at the next Start or TeamData. The running game's pad map is untouched.
    SendXdSeats();
    if (teams_reset)
      SendChatMessage("The host changed who plays. Submit your team again.");
  }
  break;

  case MessageID::XdReady:
  {
    bool added;
    {
      std::lock_guard lk(m_xd_ready_mutex);
      added = m_xd_ready.insert(player.pid).second;
    }
    if (added)
      SendChatMessage(player.name + " is ready.");
  }
  break;

  case MessageID::ChunkedDataProgress:
  {
    u32 cid;
    packet >> cid;
    u64 progress = Common::PacketReadU64(packet);

    m_dialog->SetChunkedProgress(player.pid, progress);
  }
  break;

  case MessageID::ChunkedDataComplete:
  {
    u32 cid;
    packet >> cid;

    if (const auto it = m_chunked_data_complete_count.find(cid);
        it != m_chunked_data_complete_count.end())
    {
      it->second++;
      m_chunked_data_complete_event.Set();
    }
  }
  break;

  case MessageID::PadData:
  {
    // if this is pad data from the last game still being received, ignore it
    if (player.current_game != m_current_game)
      break;

    sf::Packet spac;
    spac << (m_host_input_authority ? MessageID::PadHostData : MessageID::PadData);

    while (!packet.endOfPacket())
    {
      PadIndex map;
      packet >> map;

      // If the data is not from the correct player,
      // then disconnect them.
      if (!IsValidPadIndex(m_pad_map, map) || m_pad_map.at(map) != player.pid)
      {
        return 1;
      }

      GCPadStatus pad;
      packet >> pad.button;
      spac << map << pad.button;
      if (!PadTravelsAsGba(m_gba_config, m_xd_multi_wire, static_cast<size_t>(map)))
      {
        packet >> pad.analogA >> pad.analogB >> pad.stickX >> pad.stickY >> pad.substickX >>
            pad.substickY >> pad.triggerLeft >> pad.triggerRight >> pad.isConnected;

        spac << pad.analogA << pad.analogB << pad.stickX << pad.stickY << pad.substickX
             << pad.substickY << pad.triggerLeft << pad.triggerRight << pad.isConnected;
      }
    }

    if (m_host_input_authority)
    {
      // Prevent crash before game stop if the golfer disconnects
      if (m_current_golfer != 0)
      {
        if (const auto it = m_players.find(m_current_golfer); it != m_players.end())
          Send(it->second.socket, spac);
      }
    }
    else
    {
      SendToClients(spac, player.pid);
    }
  }
  break;

  case MessageID::PadHostData:
  {
    // Kick player if they're not the golfer.
    if (m_current_golfer != 0 && player.pid != m_current_golfer)
      return 1;

    sf::Packet spac;
    spac << MessageID::PadData;

    while (!packet.endOfPacket())
    {
      PadIndex map;
      packet >> map;

      if (!IsValidPadIndex(m_pad_map, map))
        return 1;

      GCPadStatus pad;
      packet >> pad.button;
      spac << map << pad.button;
      if (!PadTravelsAsGba(m_gba_config, m_xd_multi_wire, static_cast<size_t>(map)))
      {
        packet >> pad.analogA >> pad.analogB >> pad.stickX >> pad.stickY >> pad.substickX >>
            pad.substickY >> pad.triggerLeft >> pad.triggerRight >> pad.isConnected;

        spac << pad.analogA << pad.analogB << pad.stickX << pad.stickY << pad.substickX
             << pad.substickY << pad.triggerLeft << pad.triggerRight << pad.isConnected;
      }
    }

    SendToClients(spac, player.pid);
  }
  break;

  case MessageID::WiimoteData:
  {
    // if this is Wiimote data from the last game still being received, ignore it
    if (player.current_game != m_current_game)
      break;

    sf::Packet spac;
    spac << MessageID::WiimoteData;

    while (!packet.endOfPacket())
    {
      PadIndex map;
      packet >> map;

      // If the data is not from the correct player,
      // then disconnect them.
      if (!IsValidPadIndex(m_wiimote_map, map) || m_wiimote_map.at(map) != player.pid)
      {
        return 1;
      }

      WiimoteEmu::SerializedWiimoteState pad;
      packet >> pad.length;
      if (pad.length > pad.data.size())
        return 1;
      for (size_t i = 0; i < pad.length; ++i)
        packet >> pad.data[i];

      spac << map;
      spac << pad.length;
      for (size_t i = 0; i < pad.length; ++i)
        spac << pad.data[i];
    }

    SendToClients(spac, player.pid);
  }
  break;

  case MessageID::GolfRequest:
  {
    PlayerId pid;
    packet >> pid;

    // Check if player ID is valid and sender isn't a spectator
    if (!m_players.contains(pid) || !PlayerHasControllerMapped(player.pid))
      break;

    if (m_host_input_authority && m_settings.golf_mode && m_pending_golfer == 0 &&
        m_current_golfer != pid && PlayerHasControllerMapped(pid))
    {
      m_pending_golfer = pid;

      sf::Packet spac;
      spac << MessageID::GolfPrepare;
      Send(m_players[pid].socket, spac);
    }
  }
  break;

  case MessageID::GolfRelease:
  {
    if (m_pending_golfer == 0)
      break;

    sf::Packet spac;
    spac << MessageID::GolfSwitch;
    spac << m_pending_golfer;
    SendToClients(spac);
  }
  break;

  case MessageID::GolfAcquire:
  {
    if (m_pending_golfer == 0)
      break;

    m_current_golfer = m_pending_golfer;
    m_pending_golfer = 0;
  }
  break;

  case MessageID::GolfPrepare:
  {
    if (m_pending_golfer == 0)
      break;

    m_current_golfer = 0;

    sf::Packet spac;
    spac << MessageID::GolfSwitch;
    spac << PlayerId{0};
    SendToClients(spac);
  }
  break;

  case MessageID::Pong:
  {
    // truncation (> ~49 days elapsed) should never happen here
    const u32 ping = static_cast<u32>(m_ping_timer.ElapsedMs());
    u32 ping_key = 0;
    packet >> ping_key;

    if (m_ping_key == ping_key)
    {
      player.ping = ping;
      player.has_ping = true;
    }

    sf::Packet spac;
    spac << MessageID::PlayerPingData;
    spac << player.pid;
    spac << player.ping;

    SendToClients(spac);
  }
  break;

  case MessageID::StartGame:
  {
    packet >> player.current_game;
  }
  break;

  case MessageID::StopGame:
  {
    if (!m_is_running)
      break;

    m_is_running = false;

    // tell clients to stop game
    sf::Packet spac;
    spac << MessageID::StopGame;

    std::lock_guard lkp(m_crit.players);
    SendToClients(spac);
  }
  break;

  case MessageID::GameStatus:
  {
    SyncIdentifierComparison status;
    packet >> status;

    m_players[player.pid].game_status = status;

    // send msg to other clients
    sf::Packet spac;
    spac << MessageID::GameStatus;
    spac << player.pid;
    spac << status;

    SendToClients(spac);
  }
  break;

  case MessageID::ClientCapabilities:
  {
    packet >> m_players[player.pid].has_ipl_dump;
    packet >> m_players[player.pid].has_hardware_fma;
  }
  break;

  case MessageID::PowerButton:
  {
    sf::Packet spac;
    spac << MessageID::PowerButton;
    SendToClients(spac, player.pid);
  }
  break;

  case MessageID::LiveStyle:
  {
    // XD Netplay live battle style, from the host's own client only, and only for the game that
    // is running (the same gate as PadData). Relayed here, synchronously, like PadData, so it
    // reaches every other player ahead of the host's pad entry that it names: both come from the
    // same peer on the same ordered channel and leave in the order they arrived.
    if (!player.IsHost() || !m_is_running || player.current_game != m_current_game)
      break;

    u32 apply_at = 0;
    u32 count = 0;
    packet >> apply_at >> count;
    if (count > 64)
      break;

    sf::Packet spac;
    spac << MessageID::LiveStyle << apply_at << count;
    for (u32 i = 0; i < count; ++i)
    {
      u32 addr_word = 0;
      u32 value = 0;
      packet >> addr_word >> value;
      spac << addr_word << value;
    }
    SendToClients(spac, player.pid);
  }
  break;

  case MessageID::XdNotice:
  {
    u8 kind = 0;
    u8 arg = 0;
    packet >> kind >> arg;
    OnXdNoticeFrom(player, kind, arg);
  }
  break;

  case MessageID::StateDigest:
  {
    u8 kind = 0;
    u32 tag = 0;
    u32 value = 0;
    StateReport report;
    packet >> kind >> tag >> value >> report.seed >> report.crc_a >> report.crc_b >> report.crc_c;
    // A report from the previous game still in flight is ignored, as PadData is.
    if (!m_is_running || player.current_game != m_current_game || kind >= STATE_KINDS)
      break;
    report.tag = tag;
    if (kind == 0)
      report.inputs = value;
    else
      report.xd = value;
    OnStateDigest(player.pid, kind, report);
  }
  break;

  case MessageID::PadHealth:
  {
    u16 max_wait_ms = 0;
    u16 starve = 0;
    u16 pops = 0;
    u16 min_depth = 0xFFFF;
    packet >> max_wait_ms >> starve >> pops >> min_depth;
    if (!m_is_running || player.current_game != m_current_game ||
        !PlayerHasControllerMapped(player.pid))
    {
      break;
    }
    // Folded until the next autobuf tick. A second with no pop of a remote pad (min_depth
    // 0xFFFF, pops 0) says nothing about slack either way.
    PadHealthState& state = m_pad_health[player.pid];
    const bool low = pops > 0 && min_depth < AUTOBUF_KEEP_DEPTH;
    const bool starving =
        pops > 0 && min_depth == 0 && static_cast<u32>(starve) * 2 >= static_cast<u32>(pops);
    state.reported = true;
    if ((low || starving) && (state.detail.empty() || starving))
    {
      state.detail = fmt::format("pid={} depth={} starve={}/{} max={}ms", player.pid, min_depth,
                                 starve, pops, max_wait_ms);
    }
    state.low = state.low || low;
    state.starving = state.starving || starving;
  }
  break;

  case MessageID::TimeBase:
  {
    u64 timebase = Common::PacketReadU64(packet);
    u32 frame;
    packet >> frame;

    if (m_desync_detected)
      break;

    std::vector<std::pair<PlayerId, u64>>& timebases = m_timebase_by_frame[frame];
    timebases.emplace_back(player.pid, timebase);
    if (timebases.size() >= m_players.size())
    {
      // we have all records for this frame

      // OrreLink v1.5.11: with the XD clock on, JIT64 vs JITARM64 raw time bases differ by a
      // few ticks by design (block-boundary skew); only a real divergence (>=1e5 ticks within
      // seconds in the field logs) counts.
      const auto mm =
          std::ranges::minmax_element(timebases, {}, &std::pair<PlayerId, u64>::second);
      const u64 spread = mm.max->second - mm.min->second;
      const u64 tolerance = m_settings.xd_deterministic_clock ? 4096 : 0;
      if (spread > tolerance)
      {
        int pid_to_blame = 0;
        for (auto pair : timebases)
        {
          if (std::ranges::all_of(timebases, [&](std::pair<PlayerId, u64> other) {
                return other.first == pair.first || other.second != pair.second;
              }))
          {
            // we are the only outlier
            pid_to_blame = pair.first;
            break;
          }
        }

        sf::Packet spac;
        spac << MessageID::DesyncDetected;
        spac << pid_to_blame;
        spac << frame;
        SendToClients(spac);

        m_desync_detected = true;

        // The host's own session log gets the raw numbers: how far apart the time bases were
        // and which pid stood alone. The client-side "desync" line carries the frame too.
#ifdef HAS_LIBMGBA
        {
          std::string bases;
          for (const auto& [pid, base] : timebases)
            bases += fmt::format(" pid{}={:#x}", pid, base);
          GBADetectLog::LogPostSession(fmt::format(
              "desync-detected frame={} spread={} tolerance={} blamed_pid={}{}", frame, spread,
              tolerance, pid_to_blame, bases));
        }
#endif
      }
      m_timebase_by_frame.erase(frame);
    }
  }
  break;

  case MessageID::GameDigestProgress:
  {
    int progress;
    packet >> progress;

    sf::Packet spac;
    spac << MessageID::GameDigestProgress;
    spac << player.pid;
    spac << progress;

    SendToClients(spac);
  }
  break;

  case MessageID::GameDigestResult:
  {
    std::string result;
    packet >> result;

    sf::Packet spac;
    spac << MessageID::GameDigestResult;
    spac << player.pid;
    spac << result;

    SendToClients(spac);
  }
  break;

  case MessageID::GameDigestError:
  {
    std::string error;
    packet >> error;

    sf::Packet spac;
    spac << MessageID::GameDigestError;
    spac << player.pid;
    spac << error;

    SendToClients(spac);
  }
  break;

  case MessageID::SyncSaveData:
  {
    SyncSaveDataID sub_id;
    packet >> sub_id;

    INFO_LOG_FMT(NETPLAY, "Got client SyncSaveData message: {:x} from client {}", u8(sub_id),
                 player.pid);

    switch (sub_id)
    {
    case SyncSaveDataID::Success:
    {
      if (m_start_pending)
      {
        m_save_data_synced_players++;
        if (m_save_data_synced_players >= m_players.size() - 1)
        {
          INFO_LOG_FMT(NETPLAY, "SyncSaveData: All players synchronized. ({} >= {})",
                       m_save_data_synced_players, m_players.size() - 1);
          m_dialog->AppendChat(Common::GetStringT("All players' saves synchronized."));

          // Saves are synced, check if codes are as well and attempt to start the game
          m_saves_synced = true;
          CheckSyncAndStartGame();
        }
        else
        {
          INFO_LOG_FMT(NETPLAY, "SyncSaveData: Not all players synchronized. ({} < {})",
                       m_save_data_synced_players, m_players.size() - 1);
        }
      }
      else
      {
        INFO_LOG_FMT(NETPLAY, "SyncSaveData: Start not pending.");
      }
    }
    break;

    case SyncSaveDataID::Failure:
    {
      m_dialog->AppendChat(Common::FmtFormatT("{0} failed to synchronize.", player.name));
      m_dialog->OnGameStartAborted();
      ChunkedDataAbort();
      m_start_pending = false;
    }
    break;

    default:
      PanicAlertFmtT(
          "Unknown SYNC_SAVE_DATA message with id:{0} received from player:{1} Kicking player!",
          static_cast<u8>(sub_id), player.pid);
      return 1;
    }
  }
  break;

  case MessageID::SyncCodes:
  {
    // Receive Status of Code Sync
    SyncCodeID sub_id;
    packet >> sub_id;

    INFO_LOG_FMT(NETPLAY, "Got client SyncCodes message: {:x} from client {}", u8(sub_id),
                 player.pid);

    // Check If Code Sync was successful or not
    switch (sub_id)
    {
    case SyncCodeID::Success:
    {
      if (m_start_pending)
      {
        if (++m_codes_synced_players >= m_players.size() - 1)
        {
          INFO_LOG_FMT(NETPLAY, "SyncCodes: All players synchronized. ({} >= {})",
                       m_codes_synced_players, m_players.size() - 1);

          m_dialog->AppendChat(Common::GetStringT("All players' codes synchronized."));

          // Codes are synced, check if saves are as well and attempt to start the game
          m_codes_synced = true;
          CheckSyncAndStartGame();
        }
        else
        {
          INFO_LOG_FMT(NETPLAY, "SyncCodes: Not all players synchronized. ({} < {})",
                       m_codes_synced_players, m_players.size() - 1);
        }
      }
      else
      {
        INFO_LOG_FMT(NETPLAY, "SyncCodes: Start not pending.");
      }
    }
    break;

    case SyncCodeID::Failure:
    {
      m_dialog->AppendChat(Common::FmtFormatT("{0} failed to synchronize codes.", player.name));
      m_dialog->OnGameStartAborted();
      m_start_pending = false;
    }
    break;

    default:
      PanicAlertFmtT(
          "Unknown SYNC_GECKO_CODES message with id:{0} received from player:{1} Kicking player!",
          static_cast<u8>(sub_id), player.pid);
      return 1;
    }
  }
  break;

  case MessageID::PatchCheck:
    OnPatchCheckReply(player, packet);
    break;

  default:
    PanicAlertFmtT("Unknown message with id:{0} received from player:{1} Kicking player!",
                   static_cast<u8>(mid), player.pid);
    // unknown message, kick the client
    return 1;
  }

  return 0;
}

void NetPlayServer::OnTraversalStateChanged()
{
  const Common::TraversalClient::State state = m_traversal_client->GetState();

  if (Common::g_TraversalClient->GetHostID()[0] != '\0')
    SetupIndex();

  if (!m_dialog)
    return;

  if (state == Common::TraversalClient::State::Failure)
    m_dialog->OnTraversalError(m_traversal_client->GetFailureReason());

  m_dialog->OnTraversalStateChanged(state);
}

void NetPlayServer::OnTtlDetermined(u8 ttl)
{
  m_dialog->OnTtlDetermined(ttl);
}

// called from ---GUI--- thread
void NetPlayServer::SendChatMessage(const std::string& msg)
{
  sf::Packet spac;
  spac << MessageID::ChatMessage;
  spac << PlayerId{0};  // server ID always 0
  spac << msg;

  SendAsyncToClients(std::move(spac));
}

// called from ---GUI--- thread
bool NetPlayServer::ChangeGame(const SyncIdentifier& sync_identifier,
                               const std::string& netplay_name)
{
  std::lock_guard lkg(m_crit.game);

  INFO_LOG_FMT(NETPLAY, "Changing game to {} ({:02x}).", netplay_name,
               fmt::join(sync_identifier.sync_hash, ""));

  m_selected_game_identifier = sync_identifier;
  m_selected_game_name = netplay_name;

  // send changed game to clients
  sf::Packet spac;
  spac << MessageID::ChangeGame;
  SendSyncIdentifier(spac, m_selected_game_identifier);
  spac << m_selected_game_name;

  SendAsyncToClients(std::move(spac));

  return true;
}

// called from ---GUI--- thread
bool NetPlayServer::ComputeGameDigest(const SyncIdentifier& sync_identifier)
{
  sf::Packet spac;
  spac << MessageID::ComputeGameDigest;
  SendSyncIdentifier(spac, sync_identifier);

  SendAsyncToClients(std::move(spac));

  return true;
}

// called from ---GUI--- thread
bool NetPlayServer::AbortGameDigest()
{
  sf::Packet spac;
  spac << MessageID::GameDigestAbort;

  SendAsyncToClients(std::move(spac));
  return true;
}

// EXPERIMENT (NETPLAY_EXPERIMENTAL_MIXED_DUAL_CORE, off by default). With the deterministic GPU
// thread the CPU thread raises the finish and token interrupts itself, so their timing does not
// depend on the host GPU. Bounding box and performance query reads wait for the GPU thread
// (FifoManager::SyncGPU). EFB reads and EFB/XFB copies to RAM do not: the game could see them
// before or after the GPU thread got there, so any of them keeps the room on single core. The game
// INI layers are loaded here.
static bool KeepDualCoreInMixedRoom(std::string* why_not)
{
  if (!Config::Get(Config::NETPLAY_EXPERIMENTAL_MIXED_DUAL_CORE))
    return false;
  if (Config::Get(Config::GFX_HACK_EFB_ACCESS_ENABLE))
    *why_not = "EFB access from the CPU is on";
  else if (!Config::Get(Config::GFX_HACK_SKIP_EFB_COPY_TO_RAM))
    *why_not = "EFB copies go to RAM";
  else if (!Config::Get(Config::GFX_HACK_SKIP_XFB_COPY_TO_RAM))
    *why_not = "XFB copies go to RAM";
  return why_not->empty();
}

// called from ---GUI--- thread
bool NetPlayServer::SetupNetSettings()
{
  const auto game = m_dialog->FindGameFile(m_selected_game_identifier);
  if (game == nullptr)
  {
    ERROR_LOG_FMT(NETPLAY, "Game {:02x} not found in game list.",
                  fmt::join(m_selected_game_identifier.sync_hash, ""));
    PanicAlertFmtT("Selected game doesn't exist in game list!");
    return false;
  }

  INFO_LOG_FMT(NETPLAY, "Loading game settings for {:02x}.",
               fmt::join(m_selected_game_identifier.sync_hash, ""));

  NetPlay::NetSettings settings;

  // Load GameINI so we can sync the settings from it
  Config::AddLayer(
      ConfigLoaders::GenerateGlobalGameConfigLoader(game->GetGameID(), game->GetRevision()));
  Config::AddLayer(
      ConfigLoaders::GenerateLocalGameConfigLoader(game->GetGameID(), game->GetRevision()));

  // Copy all relevant settings
  settings.cpu_thread = Config::Get(Config::MAIN_CPU_THREAD);
  settings.cpu_core = Config::Get(Config::MAIN_CPU_CORE);
  // OrreLink cross-architecture determinism. The enum above is only portable between
  // machines of the same architecture: an x86_64 build cannot construct JITARM64 and two
  // recompilers split blocks differently, so a time-base read sees a tick that differs by a
  // few dozen cycles (the v1.5.9 macOS-vs-Windows desync). v1.5.11: mixed rooms keep their
  // recompilers and XD's OSGetTick/OSGetTime are served by HLE_XD from game state plus a
  // per-session salt (clock=1 below). ForceCommonCoreOnMixedArch is the opt-in "safest"
  // fallback (Cached Interpreter, clock off). Same-arch rooms are never touched.
  settings.xd_deterministic_clock = false;
  settings.xd_clock_salt = 0;
  settings.xd_rng_seed = 0;
  // XD multi battles: the claim of this start (ClaimXdStart) decides, on every XD Start.
  settings.xd_multi_p1 = m_xd_multi_start;
  // Every machine, the host's included, boots the GBAs from the copies the host wrote from the
  // seats' staged teams: a Multi start, or a 1v1 start whose host watches.
  settings.xd_boot_copies = m_xd_multi_start || m_xd_watch_start;
  {
    const bool mixed = RoomMixesCpuArchitectures();
    const bool safest = Config::Get(Config::NETPLAY_FORCE_COMMON_CORE_ON_MIXED_ARCH);
    const bool is_xd = game->GetGameID() == "GXXE01";
    const std::string archs = DescribeRoomArchitectures();
    bool keep_dual_core = false;
    std::string line;
    if (mixed && safest && settings.cpu_core != PowerPC::CPUCore::Interpreter)
    {
      settings.cpu_core = PowerPC::CPUCore::CachedInterpreter;
      line = fmt::format("Mixed CPU architectures ({}): 'safest' override is on, all players use "
                         "the Cached Interpreter this battle (slower than JIT).",
                         archs);
    }
    else if (mixed && is_xd)
    {
      settings.xd_deterministic_clock = true;
      settings.xd_clock_salt = Common::Random::GenerateValue<u32>();
      settings.xd_rng_seed = Common::Random::GenerateValue<u32>();
      std::string why_not;
      keep_dual_core =
          !settings.xd_multi_p1 && settings.cpu_thread && KeepDualCoreInMixedRoom(&why_not);
      if (!why_not.empty())
        SendChatMessage(fmt::format("Dual core experiment is off this battle: {}.", why_not));
      line = fmt::format("Mixed CPU architectures ({}): recompilers stay on; OrreLink serves XD's "
                         "clock this battle so both sides compute identical results (main menu "
                         "skipped, dual core {}).",
                         archs, keep_dual_core ? "ON as an experiment" : "off");
    }
    else if (mixed)
    {
      line = fmt::format("Mixed CPU architectures ({}) on a game without the XD clock: a desync "
                         "is possible. The host can set ForceCommonCoreOnMixedArch = True.",
                         archs);
    }
    // v1.5.12: the field clock's game-visible values depend on GPU completion landing in the
    // same VI field on every client -- deterministic in single core only. cpu_thread is
    // host-synced (NetPlayConfigLoader), so pinning it here covers every client.
    if (settings.xd_deterministic_clock && !keep_dual_core)
      settings.cpu_thread = false;
    // A Multi battle runs single core in every room: the port-1 device switches at a pad pop
    // and the GBA links are timed against the emulated CPU, so no GPU thread may shift either.
    if (settings.xd_multi_p1)
      settings.cpu_thread = false;
    // The relays read only this (NETPLAY thread), set before StartGame is sent.
    m_xd_multi_wire = settings.xd_multi_p1;
    if (!line.empty())
      SendChatMessage(line);  // pid 0 notice; the host's own loopback client shows it too
#ifdef HAS_LIBMGBA
    GBADetectLog::NoteBoot(fmt::format(
        "netplay corepolicy archs=\"{}\" mixed={} override={} cpu_core={} cpu_thread={} clock={} "
        "salt={:08x} "
        "seed={:08x} multi={}",
        archs, mixed ? 1 : 0, safest ? 1 : 0, static_cast<int>(settings.cpu_core),
        settings.cpu_thread ? 1 : 0,
        settings.xd_deterministic_clock ? 1 : 0, settings.xd_clock_salt, settings.xd_rng_seed,
        settings.xd_multi_p1 ? 1 : 0));
#endif
  }
  settings.enable_cheats = Config::AreCheatsEnabled();
  settings.enable_hardcore = AchievementManager::GetInstance().IsHardcoreModeActive();
  settings.selected_language = Config::Get(Config::MAIN_GC_LANGUAGE);
  settings.override_region_settings = Config::Get(Config::MAIN_OVERRIDE_REGION_SETTINGS);
  settings.dsp_hle = Config::Get(Config::MAIN_DSP_HLE);
  settings.dsp_enable_jit = Config::Get(Config::MAIN_DSP_JIT);
  settings.ram_override_enable = Config::Get(Config::MAIN_RAM_OVERRIDE_ENABLE);
  settings.mem1_size = Config::Get(Config::MAIN_MEM1_SIZE);
  settings.mem2_size = Config::Get(Config::MAIN_MEM2_SIZE);
  settings.fallback_region = Config::Get(Config::MAIN_FALLBACK_REGION);
  settings.allow_sd_writes = Config::Get(Config::MAIN_ALLOW_SD_WRITES);
  settings.oc_enable = Config::Get(Config::MAIN_OVERCLOCK_ENABLE);
  settings.oc_factor = Config::Get(Config::MAIN_OVERCLOCK);
  settings.vi_oc_enable = Config::Get(Config::MAIN_VI_OVERCLOCK_ENABLE);
  settings.vi_oc_factor = Config::Get(Config::MAIN_VI_OVERCLOCK);

  for (ExpansionInterface::Slot slot : ExpansionInterface::SLOTS)
  {
    ExpansionInterface::EXIDeviceType device;
    if (slot == ExpansionInterface::Slot::SP1)
    {
      // There's no way the BBA is going to sync, disable it
      device = ExpansionInterface::EXIDeviceType::None;
    }
    else
    {
      device = Config::Get(Config::GetInfoForEXIDevice(slot));
    }
    settings.exi_device[slot] = device;
  }

  settings.memcard_size_override = Config::Get(Config::MAIN_MEMORY_CARD_SIZE);

  for (size_t i = 0; i < Config::SYSCONF_SETTINGS.size(); ++i)
  {
    std::visit(
        [&](auto* info) {
          static_assert(sizeof(info->GetDefaultValue()) <= sizeof(u32));
          settings.sysconf_settings[i] = static_cast<u32>(Config::Get(*info));
        },
        Config::SYSCONF_SETTINGS[i].config_info);
  }

  settings.efb_access_enable = Config::Get(Config::GFX_HACK_EFB_ACCESS_ENABLE);
  settings.bbox_enable = Config::Get(Config::GFX_HACK_BBOX_ENABLE);
  settings.force_progressive = Config::Get(Config::GFX_HACK_FORCE_PROGRESSIVE);
  settings.efb_to_texture_enable = Config::Get(Config::GFX_HACK_SKIP_EFB_COPY_TO_RAM);
  settings.xfb_to_texture_enable = Config::Get(Config::GFX_HACK_SKIP_XFB_COPY_TO_RAM);
  settings.disable_copy_to_vram = Config::Get(Config::GFX_HACK_DISABLE_COPY_TO_VRAM);
  settings.immediate_xfb_enable = Config::Get(Config::GFX_HACK_IMMEDIATE_XFB);
  settings.efb_emulate_format_changes = Config::Get(Config::GFX_HACK_EFB_EMULATE_FORMAT_CHANGES);
  settings.safe_texture_cache_color_samples =
      Config::Get(Config::GFX_SAFE_TEXTURE_CACHE_COLOR_SAMPLES);
  settings.perf_queries_enable = Config::Get(Config::GFX_PERF_QUERIES_ENABLE);
  settings.float_exceptions = Config::Get(Config::MAIN_FLOAT_EXCEPTIONS);
  settings.divide_by_zero_exceptions = Config::Get(Config::MAIN_DIVIDE_BY_ZERO_EXCEPTIONS);
  settings.fprf = Config::Get(Config::MAIN_FPRF);
  settings.accurate_nans = Config::Get(Config::MAIN_ACCURATE_NANS);
  // Forced, not synced: true is Dolphin's default and makes both JITs and the
  // interpreter agree on single-precision fused ops. It was silently false on
  // every netplay client until v1.5.10 because the field was never serialized
  // (see StartGame / OnStartGame).
  settings.accurate_fmadds = true;
  // OrreLink v1.5.11: x86-64 and ARM64 produce default NaNs of opposite sign; with the
  // recompilers kept on in mixed rooms, pin accurate NaNs so a NaN's bits match on both sides.
  if (RoomMixesCpuArchitectures())
    settings.accurate_nans = true;
  settings.disable_icache = Config::Get(Config::MAIN_DISABLE_ICACHE);
  settings.sync_on_skip_idle = Config::Get(Config::MAIN_SYNC_ON_SKIP_IDLE);
  settings.sync_gpu = Config::Get(Config::MAIN_SYNC_GPU);
  settings.sync_gpu_max_distance = Config::Get(Config::MAIN_SYNC_GPU_MAX_DISTANCE);
  settings.sync_gpu_min_distance = Config::Get(Config::MAIN_SYNC_GPU_MIN_DISTANCE);
  settings.sync_gpu_overclock = Config::Get(Config::MAIN_SYNC_GPU_OVERCLOCK);
  settings.jit_follow_branch = Config::Get(Config::MAIN_JIT_FOLLOW_BRANCH);
  settings.fast_disc_speed = Config::Get(Config::MAIN_FAST_DISC_SPEED);
  settings.mmu = Config::Get(Config::MAIN_MMU);
  settings.fastmem = Config::Get(Config::MAIN_FASTMEM);
  settings.skip_ipl = Config::Get(Config::MAIN_SKIP_IPL) || !DoAllPlayersHaveIPLDump();
  // OrreLink v1.5.11: the HLE_XD hooks are installed from HLE::Reload at OnTitleDirectlyBooted,
  // which for an IPL (main menu) boot runs before main.dol is in RAM and is never re-run. The
  // deterministic clock therefore requires the apploader (skip-IPL) boot path.
  if (settings.xd_deterministic_clock)
    settings.skip_ipl = true;
  settings.load_ipl_dump = Config::Get(Config::SESSION_LOAD_IPL_DUMP) && DoAllPlayersHaveIPLDump();
  settings.vertex_rounding = Config::Get(Config::GFX_HACK_VERTEX_ROUNDING);
  settings.internal_resolution = Config::Get(Config::GFX_EFB_SCALE);
  settings.efb_scaled_copy = Config::Get(Config::GFX_HACK_COPY_EFB_SCALED);
  settings.fast_depth_calc = Config::Get(Config::GFX_FAST_DEPTH_CALC);
  settings.enable_pixel_lighting = Config::Get(Config::GFX_ENABLE_PIXEL_LIGHTING);
  settings.widescreen_hack = Config::Get(Config::GFX_WIDESCREEN_HACK);
  settings.force_texture_filtering = Config::Get(Config::GFX_ENHANCE_FORCE_TEXTURE_FILTERING);
  settings.max_anisotropy = Config::Get(Config::GFX_ENHANCE_MAX_ANISOTROPY);
  settings.force_true_color = Config::Get(Config::GFX_ENHANCE_FORCE_TRUE_COLOR);
  settings.disable_copy_filter = Config::Get(Config::GFX_ENHANCE_DISABLE_COPY_FILTER);
  settings.disable_fog = Config::Get(Config::GFX_DISABLE_FOG);
  settings.arbitrary_mipmap_detection = Config::Get(Config::GFX_ENHANCE_ARBITRARY_MIPMAP_DETECTION);
  settings.arbitrary_mipmap_detection_threshold =
      Config::Get(Config::GFX_ENHANCE_ARBITRARY_MIPMAP_DETECTION_THRESHOLD);
  settings.enable_gpu_texture_decoding = Config::Get(Config::GFX_ENABLE_GPU_TEXTURE_DECODING);
  settings.defer_efb_copies = Config::Get(Config::GFX_HACK_DEFER_EFB_COPIES);
  settings.efb_access_tile_size = Config::Get(Config::GFX_HACK_EFB_ACCESS_TILE_SIZE);
  settings.efb_access_defer_invalidation = Config::Get(Config::GFX_HACK_EFB_DEFER_INVALIDATION);

  settings.savedata_load = Config::Get(Config::NETPLAY_SAVEDATA_LOAD);
  settings.savedata_write = settings.savedata_load && Config::Get(Config::NETPLAY_SAVEDATA_WRITE);
  settings.savedata_sync_all_wii =
      settings.savedata_load && Config::Get(Config::NETPLAY_SAVEDATA_SYNC_ALL_WII);

  settings.strict_settings_sync = Config::Get(Config::NETPLAY_STRICT_SETTINGS_SYNC);
  settings.sync_codes = Config::Get(Config::NETPLAY_SYNC_CODES);
  settings.golf_mode = Config::Get(Config::NETPLAY_NETWORK_MODE) == "golf";
  std::string slow_players;
  settings.use_fma = ChooseFMA(&slow_players);
  if (!slow_players.empty())
  {
    SendChatMessage(
        fmt::format("No FMA support on {}: this battle may run slowly there.", slow_players));
  }
  settings.hide_remote_gbas = Config::Get(Config::NETPLAY_HIDE_REMOTE_GBAS);

  // Unload GameINI to restore things to normal
  Config::RemoveLayer(Config::LayerType::GlobalGame);
  Config::RemoveLayer(Config::LayerType::LocalGame);

  m_settings = settings;

  return true;
}

bool NetPlayServer::DoAllPlayersHaveIPLDump() const
{
  return std::ranges::all_of(m_players, [](const auto& p) { return p.second.has_ipl_dump; });
}

// Everyone in the room runs the game, watchers included, so everyone counts. A PowerPC console
// always fuses, and the x86 recompiler calls std::fma when the processor cannot, which gives the
// same results slowly. So a console in the room turns fusing on for all; slow_players then names
// those who pay for it.
bool NetPlayServer::ChooseFMA(std::string* slow_players)
{
  std::lock_guard lkp(m_crit.players);
  bool any_ppc = false;
  std::vector<std::string> without;
  for (const auto& p : std::views::values(m_players))
  {
    any_ppc |= p.arch == "ppc";
    if (!p.has_hardware_fma)
      without.push_back(p.name);
  }
  if (any_ppc)
    *slow_players = fmt::format("{}", fmt::join(without, ", "));
  return any_ppc || without.empty();
}

// The room's distinct CPU-architecture classes in join order. The host is pid 1
// and is included: it connects through OnConnect like everyone else.
std::string NetPlayServer::DescribeRoomArchitectures()
{
  std::lock_guard lkp(m_crit.players);
  std::vector<std::string> seen;
  for (const auto& p : std::views::values(m_players))
  {
    const std::string a = p.arch.empty() ? "other" : p.arch;
    if (std::ranges::find(seen, a) == seen.end())
      seen.push_back(a);
  }
  return fmt::format("{}", fmt::join(seen, " + "));
}

bool NetPlayServer::RoomMixesCpuArchitectures()
{
  std::lock_guard lkp(m_crit.players);
  std::optional<std::string> first;
  for (const auto& p : std::views::values(m_players))
  {
    const std::string a = p.arch.empty() ? "other" : p.arch;
    if (!first)
      first = a;
    else if (*first != a)
      return true;
  }
  return false;
}

struct SaveSyncInfo
{
  u8 save_count = 0;
  std::shared_ptr<const UICommon::GameFile> game;
  bool has_wii_save = false;
  std::unique_ptr<IOS::HLE::FS::FileSystem> configured_fs;
  std::optional<std::vector<u8>> mii_data;
  std::vector<std::pair<u64, WiiSave::StoragePointer>> wii_saves;
  std::optional<DiscIO::Riivolution::SavegameRedirect> redirected_save;
};

// called from ---GUI--- thread
bool NetPlayServer::RequestStartGame()
{
  INFO_LOG_FMT(NETPLAY, "Start Game requested.");

  // Not an XD Start (those hold the freeze): no opponent or seat to check for, and no Multi.
  if (!m_xd_frozen)
  {
    m_xd_start_opponent = 0;
    for (auto& seat : m_xd_start_seats)
      seat = 0;
    m_xd_multi_start = false;
    m_xd_watch_start = false;
  }

  if (!SetupNetSettings())
    return false;

  bool start_now = true;

  // Lowered before anything is sent and answered last, so no early save or code reply can start the
  // game ahead of it.
  const bool check_patches = m_players.size() > 1;
  m_patches_checked = !check_patches;

  if (m_settings.savedata_load)
  {
    auto save_sync_info = CollectSaveSyncInfo();
    if (!save_sync_info)
    {
      PanicAlertFmtT("Error collecting save data!");
      m_start_pending = false;
      return false;
    }

    if (save_sync_info->has_wii_save)
    {
      // Set titles for host-side loading in WiiRoot
      std::vector<u64> titles;
      for (const auto& title_id : std::views::keys(save_sync_info->wii_saves))
        titles.push_back(title_id);
      m_dialog->SetHostWiiSyncData(
          std::move(titles),
          save_sync_info->redirected_save ? save_sync_info->redirected_save->m_target_path : "");
    }

    if (m_players.size() > 1)
    {
      start_now = false;
      m_start_pending = true;
      if (!SyncSaveData(*save_sync_info))
      {
        PanicAlertFmtT("Error synchronizing save data!");
        m_start_pending = false;
        return false;
      }
    }
  }

  // Check To Send Codes to Clients
  if (m_settings.sync_codes && m_players.size() > 1)
  {
    start_now = false;
    m_start_pending = true;
    if (!SyncCodes())
    {
      PanicAlertFmtT("Error synchronizing cheat codes!");
      m_start_pending = false;
      return false;
    }
  }

  if (check_patches)
  {
    start_now = false;
    m_start_pending = true;
    StartPatchCheck();
  }

  if (start_now)
  {
    // Held across the check and the start, so an opponent leaving now is either caught here or
    // finds the game running and disables it.
    std::lock_guard lkg(m_crit.game);
    if (XdStartPlayerLeft())
      return false;
    return StartGame();
  }

  INFO_LOG_FMT(NETPLAY, "Waiting for data sync with clients.");
  return true;
}

// called from multiple threads
bool NetPlayServer::StartGame()
{
  INFO_LOG_FMT(NETPLAY, "Starting game.");

  m_timebase_by_frame.clear();
  m_desync_detected = false;
  std::lock_guard lkg(m_crit.game);
  // only used as an identifier, not time value, so truncation is fine
  m_current_game = static_cast<u32>(Common::Timer::NowMs());

  // A Multi start, or a 1v1 start whose host watches, with the automatic buffer on: begin at what
  // the room's worst route (joiner to host to joiner) needs rather than waiting for the sizer's
  // first raise, which comes only after the settle window.
  m_auto_buffer_limit_warned = false;
  if (m_settings.xd_boot_copies && !m_host_input_authority && m_auto_buffer_enabled.load())
  {
    std::vector<u32> guest_pings;
    {
      std::lock_guard lkp(m_crit.players);
      for (const auto& [pid, client] : m_players)
      {
        if (!client.IsHost() && PlayerHasControllerMapped(pid))
          guest_pings.push_back(MultiGuestPing(client.has_ping, client.ping));
      }
    }
    const u32 ping_eff = MultiRoutePing(guest_pings);
    if (ping_eff != 0)
    {
      const u32 need = AutoBufferTargetForPing(ping_eff, AUTOBUF_MAX_FRAMES_MULTI);
      const std::string detail = fmt::format(
          "buf {}->{} ping={}ms need={} why=routed-start multi={}", m_target_buffer_size,
          std::max(need, m_target_buffer_size), ping_eff, need, m_settings.xd_multi_p1 ? 1 : 0);
      NOTICE_LOG_FMT(NETPLAY, "AutoBuffer {}", detail);
#ifdef HAS_LIBMGBA
      GBADetectLog::LogEvent(0, 0, "autobuf", detail);
#endif
      if (need > m_target_buffer_size)
        m_target_buffer_size = need;
      if (AutoBufferFramesForPing(ping_eff) > AUTOBUF_MAX_FRAMES_MULTI)
      {
        m_auto_buffer_limit_warned = true;
        SendChatMessage(MULTI_DELAY_LIMIT_LINE);
      }
    }
  }

  // no change, just update with clients
  if (!m_host_input_authority)
    AdjustPadBufferSize(m_target_buffer_size);

  m_current_golfer = 1;
  m_pending_golfer = 0;

  const u64 initial_rtc = GetInitialNetPlayRTC();

  const std::string region = Config::GetDirectoryForRegion(
      Config::ToGameCubeRegion(m_dialog->FindGameFile(m_selected_game_identifier)->GetRegion()));

  // load host's GC SRAM
  SConfig::GetInstance().m_strSRAM = File::GetUserPath(F_GCSRAM_IDX);
  InitSRAM(&m_settings.sram, SConfig::GetInstance().m_strSRAM);

  // tell clients to start game
  m_settings.save_data_region = region;
  sf::Packet spac;
  WriteStartGame(spac, StartGameInfo{m_current_game, initial_rtc}, m_settings);

  SendAsyncToClients(std::move(spac));

  // Running goes up before pending comes down: see IsStartingOrRunning().
  m_is_running = true;
  m_start_pending = false;
  {
    // Every battle asks again.
    std::lock_guard lk(m_xd_ready_mutex);
    m_xd_ready.clear();
  }

  return true;
}

void NetPlayServer::AbortGameStart()
{
  if (m_start_pending)
  {
    INFO_LOG_FMT(NETPLAY, "Aborting game start.");
    m_dialog->OnGameStartAborted();
    ChunkedDataAbort();
    m_start_pending = false;
  }
  else
  {
    INFO_LOG_FMT(NETPLAY, "Aborting game start but no game start pending.");
  }
}

// called from ---GUI--- thread
std::optional<SaveSyncInfo> NetPlayServer::CollectSaveSyncInfo()
{
  INFO_LOG_FMT(NETPLAY, "Collecting saves.");

  SaveSyncInfo sync_info;

  sync_info.save_count = 0;
  for (ExpansionInterface::Slot slot : ExpansionInterface::MEMCARD_SLOTS)
  {
    if (m_settings.exi_device[slot] == ExpansionInterface::EXIDeviceType::MemoryCard)
    {
      INFO_LOG_FMT(NETPLAY, "Adding memory card (raw) in slot {}.", slot);
      ++sync_info.save_count;
    }
    else if (Config::Get(Config::GetInfoForEXIDevice(slot)) ==
             ExpansionInterface::EXIDeviceType::MemoryCardFolder)
    {
      INFO_LOG_FMT(NETPLAY, "Adding memory card (folder) in slot {}.", slot);
      ++sync_info.save_count;
    }
  }

  sync_info.game = m_dialog->FindGameFile(m_selected_game_identifier);
  if (sync_info.game == nullptr)
  {
    PanicAlertFmtT("Selected game doesn't exist in game list!");
    return std::nullopt;
  }

  sync_info.has_wii_save = false;
  if (m_settings.savedata_load && (sync_info.game->GetPlatform() == DiscIO::Platform::WiiDisc ||
                                   sync_info.game->GetPlatform() == DiscIO::Platform::WiiWAD ||
                                   sync_info.game->GetPlatform() == DiscIO::Platform::ELFOrDOL))
  {
    INFO_LOG_FMT(NETPLAY, "Adding Wii saves.");

    sync_info.has_wii_save = true;
    ++sync_info.save_count;

    sync_info.configured_fs = IOS::HLE::FS::MakeFileSystem(IOS::HLE::FS::Location::Configured);
    if (m_settings.savedata_sync_all_wii)
    {
      IOS::HLE::Kernel ios;
      for (const u64 title : ios.GetESCore().GetInstalledTitles())
      {
        auto save = WiiSave::MakeNandStorage(sync_info.configured_fs.get(), title);
        if (save && save->ReadHeader().has_value() && save->ReadBkHeader().has_value() &&
            save->ReadFiles().has_value())
        {
          sync_info.wii_saves.emplace_back(title, std::move(save));
        }
        else
        {
          INFO_LOG_FMT(NETPLAY, "Skipping Wii save of title {:016x}.", title);
        }
      }
    }
    else if (sync_info.game->GetPlatform() == DiscIO::Platform::WiiDisc ||
             sync_info.game->GetPlatform() == DiscIO::Platform::WiiWAD)
    {
      auto save =
          WiiSave::MakeNandStorage(sync_info.configured_fs.get(), sync_info.game->GetTitleID());
      sync_info.wii_saves.emplace_back(sync_info.game->GetTitleID(), std::move(save));
    }

    {
      auto file = sync_info.configured_fs->OpenFile(
          IOS::PID_KERNEL, IOS::PID_KERNEL, Common::GetMiiDatabasePath(), IOS::HLE::FS::Mode::Read);
      if (file)
      {
        std::vector<u8> file_data(file->GetStatus()->size);
        if (!file->Read(file_data.data(), file_data.size()))
          return std::nullopt;
        sync_info.mii_data = std::move(file_data);
      }
    }

    if (sync_info.game->GetBlobType() == DiscIO::BlobType::MOD_DESCRIPTOR)
    {
      auto boot_params = BootParameters::GenerateFromFile(sync_info.game->GetFilePath());
      if (boot_params)
      {
        sync_info.redirected_save =
            DiscIO::Riivolution::ExtractSavegameRedirect(boot_params->riivolution_patches);
      }
    }
  }

  for (size_t i = 0; i < m_gba_config.size(); ++i)
  {
    const auto& config = m_gba_config[i];
    if (config.enabled && config.has_rom)
    {
      INFO_LOG_FMT(NETPLAY, "Adding GBA save in slot {}.", i);
      ++sync_info.save_count;
    }
  }

  return sync_info;
}

// called from ---GUI--- thread
bool NetPlayServer::SyncSaveData(const SaveSyncInfo& sync_info)
{
  INFO_LOG_FMT(NETPLAY, "Sending {} savegame chunks to clients.", sync_info.save_count);

  // We're about to sync saves, so set m_saves_synced to false (waits to start game)
  m_saves_synced = false;

  m_save_data_synced_players = 0;

  {
    sf::Packet pac;
    pac << MessageID::SyncSaveData;
    pac << SyncSaveDataID::Notify;
    pac << sync_info.save_count;

    // send this on the chunked data channel to ensure it's sequenced properly
    SendAsyncToClients(std::move(pac), 0, CHUNKED_DATA_CHANNEL);
  }

  if (sync_info.save_count == 0)
    return true;

  const auto game_region = sync_info.game->GetRegion();
  const auto gamecube_region = Config::ToGameCubeRegion(game_region);
  const std::string region = Config::GetDirectoryForRegion(gamecube_region);

  for (ExpansionInterface::Slot slot : ExpansionInterface::MEMCARD_SLOTS)
  {
    const bool is_slot_a = slot == ExpansionInterface::Slot::A;

    if (m_settings.exi_device[slot] == ExpansionInterface::EXIDeviceType::MemoryCard)
    {
      const int size_override = m_settings.memcard_size_override;
      const u16 card_size_mbits =
          size_override >= 0 && size_override <= 4 ?
              static_cast<u16>(Memcard::MBIT_SIZE_MEMORY_CARD_59 << size_override) :
              Memcard::MBIT_SIZE_MEMORY_CARD_2043;
      const std::string path = Config::GetMemcardPath(slot, game_region, card_size_mbits);

      sf::Packet pac;
      pac << MessageID::SyncSaveData;
      pac << SyncSaveDataID::RawData;
      pac << is_slot_a << region << size_override;

      if (File::Exists(path))
      {
        INFO_LOG_FMT(NETPLAY, "Sending data of raw memcard {} in slot {}.", path,
                     is_slot_a ? 'A' : 'B');
        if (!CompressFileIntoPacket(path, pac))
          return false;
      }
      else
      {
        // No file, so we'll say the size is 0
        INFO_LOG_FMT(NETPLAY, "Sending empty marker for raw memcard {} in slot {}.", path,
                     is_slot_a ? 'A' : 'B');
        pac << u64{0};
      }

      SendChunkedToClients(std::move(pac), 1,
                           fmt::format("Memory Card {} Synchronization", is_slot_a ? 'A' : 'B'));
    }
    else if (Config::Get(Config::GetInfoForEXIDevice(slot)) ==
             ExpansionInterface::EXIDeviceType::MemoryCardFolder)
    {
      const std::string path = Config::GetGCIFolderPath(slot, gamecube_region);

      sf::Packet pac;
      pac << MessageID::SyncSaveData;
      pac << SyncSaveDataID::GCIData;
      pac << is_slot_a;

      if (File::IsDirectory(path))
      {
        std::vector<std::string> files =
            GCMemcardDirectory::GetFileNamesForGameID(path + DIR_SEP, sync_info.game->GetGameID());

        INFO_LOG_FMT(NETPLAY, "Sending data of GCI memcard {} in slot {} ({} files).", path,
                     is_slot_a ? 'A' : 'B', files.size());

        pac << static_cast<u8>(files.size());

        for (const std::string& file : files)
        {
          const std::string filename = file.substr(file.find_last_of('/') + 1);
          INFO_LOG_FMT(NETPLAY, "Sending GCI {}.", filename);
          pac << filename;
          if (!CompressFileIntoPacket(file, pac))
            return false;
        }
      }
      else
      {
        INFO_LOG_FMT(NETPLAY, "Sending empty marker for GCI memcard {} in slot {}.", path,
                     is_slot_a ? 'A' : 'B');

        pac << static_cast<u8>(0);
      }

      SendChunkedToClients(std::move(pac), 1,
                           fmt::format("GCI Folder {} Synchronization", is_slot_a ? 'A' : 'B'));
    }
  }

  if (sync_info.has_wii_save)
  {
    sf::Packet pac;
    pac << MessageID::SyncSaveData;
    pac << SyncSaveDataID::WiiData;

    // Shove the Mii data into the start the packet
    if (sync_info.mii_data)
    {
      INFO_LOG_FMT(NETPLAY, "Sending Mii data.");
      pac << true;
      if (!CompressBufferIntoPacket(*sync_info.mii_data, pac))
        return false;
    }
    else
    {
      INFO_LOG_FMT(NETPLAY, "Not sending Mii data.");
      pac << false;  // no mii data
    }

    // Carry on with the save files
    INFO_LOG_FMT(NETPLAY, "Sending {} Wii saves.", sync_info.wii_saves.size());
    pac << static_cast<u32>(sync_info.wii_saves.size());

    for (const auto& [title_id, storage] : sync_info.wii_saves)
    {
      pac << u64{title_id};

      if (storage->SaveExists())
      {
        const std::optional<WiiSave::Header> header = storage->ReadHeader();
        const std::optional<WiiSave::BkHeader> bk_header = storage->ReadBkHeader();
        const std::optional<std::vector<WiiSave::Storage::SaveFile>> files = storage->ReadFiles();
        if (!header || !bk_header || !files)
        {
          INFO_LOG_FMT(NETPLAY, "Wii save of title {:016x} is corrupted.", title_id);
          return false;
        }

        INFO_LOG_FMT(NETPLAY, "Sending Wii save of title {:016x}.", title_id);
        pac << true;  // save exists

        // Header
        pac << u64{header->tid};
        pac << header->banner_size << header->permissions << header->unk1;
        for (u8 byte : header->md5)
          pac << byte;
        pac << header->unk2;
        for (size_t i = 0; i < std::min<size_t>(header->banner_size, sizeof(header->banner)); i++)
          pac << header->banner[i];

        // BkHeader
        pac << bk_header->size << bk_header->magic << bk_header->ngid << bk_header->number_of_files
            << bk_header->size_of_files << bk_header->unk1 << bk_header->unk2
            << bk_header->total_size;
        for (u8 byte : bk_header->unk3)
          pac << byte;
        pac << u64{bk_header->tid};
        for (u8 byte : bk_header->mac_address)
          pac << byte;

        // Files
        for (const WiiSave::Storage::SaveFile& file : *files)
        {
          INFO_LOG_FMT(NETPLAY, "Sending Wii save data of type {} at {}",
                       static_cast<u8>(file.type), file.path);

          pac << file.mode << file.attributes << file.type << file.path;

          if (file.type == WiiSave::Storage::SaveFile::Type::File)
          {
            const std::optional<std::vector<u8>>& data = *file.data;
            if (!data || !CompressBufferIntoPacket(*data, pac))
              return false;
          }
        }
      }
      else
      {
        INFO_LOG_FMT(NETPLAY, "No data for Wii save of title {:016x}.", title_id);
        pac << false;  // save does not exist
      }
    }

    if (sync_info.redirected_save)
    {
      INFO_LOG_FMT(NETPLAY, "Sending redirected save at {}.",
                   sync_info.redirected_save->m_target_path);
      pac << true;
      if (!CompressFolderIntoPacket(sync_info.redirected_save->m_target_path, pac))
        return false;
    }
    else
    {
      INFO_LOG_FMT(NETPLAY, "Not sending redirected save.");
      pac << false;  // no redirected save
    }

    SendChunkedToClients(std::move(pac), 1, "Wii Save Synchronization");
  }

  for (size_t i = 0; i < m_gba_config.size(); ++i)
  {
    if (m_gba_config[i].enabled && m_gba_config[i].has_rom)
    {
      sf::Packet pac;
      pac << MessageID::SyncSaveData;
      pac << SyncSaveDataID::GBAData;
      pac << static_cast<u8>(i);

      std::string path;
#ifdef HAS_LIBMGBA
      // A Multi start, or a 1v1 start whose host watches, sends the boot copies the host's own
      // cores boot from (TeamInjector's WriteMultiBootSaves / WriteWatchBootSaves); the host's
      // real saves are never read here.
      path = m_settings.xd_boot_copies ?
                 NetPlay::GetGBANetplayTempPath(static_cast<int>(i)) :
                 HW::GBA::Core::GetSavePath(Config::Get(Config::MAIN_GBA_ROM_PATHS[i]),
                                            static_cast<int>(i));
#endif
      if (File::Exists(path))
      {
        INFO_LOG_FMT(NETPLAY, "Sending data of GBA save at {} for slot {}.", path, i);
        if (!CompressFileIntoPacket(path, pac))
          return false;
      }
      else
      {
        // No file, so we'll say the size is 0
        INFO_LOG_FMT(NETPLAY, "Sending empty marker for GBA save at {} for slot {}.", path, i);
        pac << u64{0};
      }

      SendChunkedToClients(std::move(pac), 1,
                           fmt::format("GBA{} Save File Synchronization", i + 1));
    }
  }

  return true;
}

bool NetPlayServer::SyncCodes()
{
  INFO_LOG_FMT(NETPLAY, "Sending codes to clients.");

  // Sync Codes is ticked, so set m_codes_synced to false
  m_codes_synced = false;

  // Get Game Path
  const auto game = m_dialog->FindGameFile(m_selected_game_identifier);
  if (game == nullptr)
  {
    PanicAlertFmtT("Selected game doesn't exist in game list!");
    return false;
  }

  // Find all INI files
  const std::string_view game_id = game->GetGameID();
  const auto revision = game->GetRevision();
  Common::IniFile globalIni;
  for (const std::string& filename : ConfigLoaders::GetGameIniFilenames(game_id, revision))
    globalIni.Load(File::GetSysDirectory() + GAMESETTINGS_DIR DIR_SEP + filename, true);
  Common::IniFile localIni;
  for (const std::string& filename : ConfigLoaders::GetGameIniFilenames(game_id, revision))
    localIni.Load(File::GetUserPath(D_GAMESETTINGS_IDX) + filename, true);

  // Initialize Number of Synced Players
  m_codes_synced_players = 0;

  // Notify Clients of Incoming Code Sync
  {
    sf::Packet pac;
    pac << MessageID::SyncCodes;
    pac << SyncCodeID::Notify;
    SendAsyncToClients(std::move(pac));
  }
  // Sync Gecko Codes
  {
    std::vector<Gecko::GeckoCode> codes = Gecko::LoadCodes(globalIni, localIni);

#ifdef USE_RETRO_ACHIEVEMENTS
    AchievementManager::GetInstance().FilterApprovedGeckoCodes(codes, game_id, revision);
#endif  // USE_RETRO_ACHIEVEMENTS

    // Create a Gecko Code Vector with just the active codes
    std::vector<Gecko::GeckoCode> active_codes = Gecko::SetAndReturnActiveCodes(codes);

    // Determine Codelist Size
    u16 codelines = 0;
    for (const Gecko::GeckoCode& active_code : active_codes)
    {
      INFO_LOG_FMT(NETPLAY, "Indexing {}", active_code.name);
      for (const Gecko::GeckoCode::Code& code : active_code.codes)
      {
        INFO_LOG_FMT(NETPLAY, "{:08x} {:08x}", code.address, code.data);
        codelines++;
      }
    }

    // Output codelines to send
    INFO_LOG_FMT(NETPLAY, "Sending {} Gecko codelines", codelines);

    // Send initial packet. Notify of the sync operation and total number of lines being sent.
    {
      sf::Packet pac;
      pac << MessageID::SyncCodes;
      pac << SyncCodeID::NotifyGecko;
      pac << codelines;
      SendAsyncToClients(std::move(pac));
    }

    // Send entire codeset in the second packet
    {
      sf::Packet pac;
      pac << MessageID::SyncCodes;
      pac << SyncCodeID::GeckoData;
      // Iterate through the active code vector and send each codeline
      for (const Gecko::GeckoCode& active_code : active_codes)
      {
        INFO_LOG_FMT(NETPLAY, "Sending {}", active_code.name);
        for (const Gecko::GeckoCode::Code& code : active_code.codes)
        {
          INFO_LOG_FMT(NETPLAY, "{:08x} {:08x}", code.address, code.data);
          pac << code.address;
          pac << code.data;
        }
      }
      SendAsyncToClients(std::move(pac));
    }
  }

  // Sync AR Codes
  {
    std::vector<ActionReplay::ARCode> codes = ActionReplay::LoadCodes(globalIni, localIni);
#ifdef USE_RETRO_ACHIEVEMENTS
    AchievementManager::GetInstance().FilterApprovedARCodes(codes, game_id, revision);
#endif  // USE_RETRO_ACHIEVEMENTS
    // Create an AR Code Vector with just the active codes
    std::vector<ActionReplay::ARCode> active_codes = ActionReplay::ApplyAndReturnCodes(codes);
#ifdef HAS_LIBMGBA
    {
      std::string blob;
      size_t lines = 0;
      for (const ActionReplay::ARCode& active_code : active_codes)
      {
        for (const ActionReplay::AREntry& op : active_code.ops)
        {
          blob += fmt::format("{:08X} {:08X}\n", op.cmd_addr, op.value);
          ++lines;
        }
      }
      GBADetectLog::NoteBoot(
          fmt::format("ar synced-send lines={} crc32={:08x}", lines, Common::ComputeCRC32(blob)));
    }
#endif

    // Determine Codelist Size
    u16 codelines = 0;
    for (const ActionReplay::ARCode& active_code : active_codes)
    {
      INFO_LOG_FMT(NETPLAY, "Indexing {}", active_code.name);
      for (const ActionReplay::AREntry& op : active_code.ops)
      {
        INFO_LOG_FMT(NETPLAY, "{:08x} {:08x}", op.cmd_addr, op.value);
        codelines++;
      }
    }

    // Output codelines to send
    INFO_LOG_FMT(NETPLAY, "Sending {} AR codelines", codelines);

    // Send initial packet. Notify of the sync operation and total number of lines being sent.
    {
      sf::Packet pac;
      pac << MessageID::SyncCodes;
      pac << SyncCodeID::NotifyAR;
      pac << codelines;
      SendAsyncToClients(std::move(pac));
    }

    // Send entire codeset in the second packet
    {
      sf::Packet pac;
      pac << MessageID::SyncCodes;
      pac << SyncCodeID::ARData;
      // Iterate through the active code vector and send each codeline
      for (const ActionReplay::ARCode& active_code : active_codes)
      {
        INFO_LOG_FMT(NETPLAY, "Sending {}", active_code.name);
        for (const ActionReplay::AREntry& op : active_code.ops)
        {
          INFO_LOG_FMT(NETPLAY, "{:08x} {:08x}", op.cmd_addr, op.value);
          pac << op.cmd_addr;
          pac << op.value;
        }
      }
      SendAsyncToClients(std::move(pac));
    }
  }

  return true;
}

// called from ---GUI--- thread. OnFrame patches write game memory every frame and come from each
// machine's own INIs, so every joiner reports what it would run before the game starts.
void NetPlayServer::StartPatchCheck()
{
  m_patch_fingerprint = PatchEngine::FingerprintGamePatches(m_selected_game_identifier.game_id,
                                                            m_selected_game_identifier.revision);
  const u32 token = ++m_patch_check_token;
  sf::Packet spac;
  spac << MessageID::PatchCheck;
  spac << token;
  SendAsyncToClients(std::move(spac));
}

// called from ---NETPLAY--- thread
void NetPlayServer::OnPatchCheckReply(const Client& player, sf::Packet& packet)
{
  u32 token = 0;
  u32 crc32 = 0;
  u32 patches = 0;
  packet >> token >> crc32 >> patches;
  // The host's own reply, or one for a start that was called off.
  if (player.IsHost() || !m_start_pending || m_patches_checked || token != m_patch_check_token)
    return;
  if (m_patch_replies_token != token)
  {
    m_patch_replies_token = token;
    m_patch_replies.clear();
  }
  if (!m_patch_replies.insert(player.pid).second)
    return;

  if (crc32 != m_patch_fingerprint.crc32 || patches != m_patch_fingerprint.patches)
  {
    // A watcher's difference can only spoil their own view.
    const bool plays = PlayerHasControllerMapped(player.pid);
    SendChatMessage(fmt::format(
        "{}{}'s game patches differ from the host's ({} on, host has {}). Set the same ones under "
        "the game's Properties, Patches.{}",
        plays ? "Can't start: " : "", player.name, patches, m_patch_fingerprint.patches,
        plays ? "" : " Their view may go out of sync."));
    if (plays)
    {
      AbortGameStart();
      return;
    }
  }

  if (m_patch_replies.size() >= m_players.size() - 1)
  {
    m_patches_checked = true;
    CheckSyncAndStartGame();
  }
}

void NetPlayServer::CheckSyncAndStartGame()
{
  if (m_saves_synced && m_codes_synced && m_patches_checked)
  {
    INFO_LOG_FMT(NETPLAY, "Synchronized, starting game.");
    // A leave after m_start_pending rose was already aborted in OnDisconnect.
    if (XdStartPlayerLeft())
    {
      AbortGameStart();
      return;
    }
    StartGame();
  }
  else
  {
    INFO_LOG_FMT(NETPLAY, "Not synchronized.");
  }
}

u64 NetPlayServer::GetInitialNetPlayRTC() const
{
  if (Config::Get(Config::MAIN_CUSTOM_RTC_ENABLE))
    return Config::Get(Config::MAIN_CUSTOM_RTC_VALUE);

  return Common::Timer::GetLocalTimeSinceJan1970();
}

// called from multiple threads
void NetPlayServer::SendToClients(const sf::Packet& packet, const PlayerId skip_pid,
                                  const u8 channel_id)
{
  for (auto& p : std::views::values(m_players))
  {
    if (p.pid && p.pid != skip_pid)
    {
      Send(p.socket, packet, channel_id);
    }
  }
}

void NetPlayServer::Send(ENetPeer* socket, const sf::Packet& packet, const u8 channel_id)
{
  Common::ENet::SendPacket(socket, packet, channel_id);
}

void NetPlayServer::KickPlayer(PlayerId player)
{
  for (auto& current_player : std::views::values(m_players))
  {
    if (current_player.pid == player)
    {
      enet_peer_disconnect(current_player.socket, 0);
      return;
    }
  }
}

bool NetPlayServer::PlayerHasControllerMapped(const PlayerId pid) const
{
  const auto mapping_matches_player_id = [pid](const PlayerId& mapping) { return mapping == pid; };

  return std::ranges::any_of(m_pad_map, mapping_matches_player_id) ||
         std::ranges::any_of(m_wiimote_map, mapping_matches_player_id);
}

int NetPlayServer::PlayingCount()
{
  std::lock_guard lkp(m_crit.players);
  return static_cast<int>(std::ranges::count_if(
      std::views::values(m_players), [](const Client& client) { return !client.xd_watching; }));
}

// Who plays GBA 2 (SI port 3) in a 1v1 room: the holder of that seat, which FillXdSeatsLocked
// gives the joiner not watching who has been in line the longest (so this is the same player the
// queue rule always picked). Multi rooms have no single opponent: 0. Caller holds
// m_crit.players, or is the NETPLAY thread (the only writer of m_players and the xd_* fields).
PlayerId NetPlayServer::GetXdOpponentLocked() const
{
  return IsXdMultiRoom() ? 0 : XdSeatHolderLocked(3);
}

std::vector<u8> NetPlayServer::XdSeatPorts() const
{
  if (IsXdMultiRoom())
    return {2, 3, 4};
  if (XdHostWatchingLocked())
    return {2, 3};
  return {3};
}

bool NetPlayServer::XdHostWatchingLocked() const
{
  if (IsXdMultiRoom())
    return false;
  const auto it = m_players.find(1);
  return it != m_players.end() && it->second.xd_watching;
}

bool NetPlayServer::IsXdHostWatching()
{
  std::lock_guard lkp(m_crit.players);
  return XdHostWatchingLocked();
}

PlayerId NetPlayServer::XdSeatHolderLocked(u8 port) const
{
  for (const Client& client : std::views::values(m_players))
  {
    if (client.xd_seat == port)
      return client.pid;
  }
  return 0;
}

void NetPlayServer::FillXdSeatsLocked()
{
  // The host is Seat 1 in a Multi room: a Watch only it ticked in 1v1 does not carry over.
  if (IsXdMultiRoom())
  {
    if (const auto host = m_players.find(1); host != m_players.end())
      host->second.xd_watching = false;
  }

  // A streamed Multi battle never shows a seat change: players who left are gone from m_players
  // (and so from their seat) already; everything else waits for the end of the start or game.
  if (IsXdMultiRoom() && (IsStartingOrRunning() || m_xd_frozen))
  {
    m_xd_seats_dirty = true;
    return;
  }

  const std::vector<u8> ports = XdSeatPorts();
  for (auto& client : std::views::values(m_players))
  {
    if (client.IsHost())
    {
      client.xd_seat = 0;
      continue;
    }
    if (client.xd_seat != 0 &&
        (client.xd_watching || std::ranges::find(ports, client.xd_seat) == ports.end()))
    {
      client.xd_seat = 0;
    }
  }
  for (const u8 port : ports)
  {
    if (XdSeatHolderLocked(port) != 0)
      continue;
    Client* best = nullptr;
    for (auto& client : std::views::values(m_players))
    {
      if (!client.IsHost() && !client.xd_watching && client.xd_seat == 0 &&
          (!best || client.xd_queue < best->xd_queue))
      {
        best = &client;
      }
    }
    if (best == nullptr)
      break;
    best->xd_seat = port;
  }
}

std::vector<u32> NetPlayServer::XdRoomSerials()
{
  std::lock_guard lkp(m_crit.players);
  std::vector<u32> serials;
  for (const Client& client : std::views::values(m_players))
    serials.push_back(client.xd_serial);
  return serials;
}

bool NetPlayServer::XdMultiNeedsNormalCore()
{
  return RoomMixesCpuArchitectures() &&
         Config::Get(Config::NETPLAY_FORCE_COMMON_CORE_ON_MIXED_ARCH);
}

// True when the GBA 2 slot holds a team that is not the seated opponent's. A departed owner's
// serial belongs to nobody, so their team reads as stale as soon as anyone else is seated.
// Caller holds m_xd_seat_mutex and m_crit.players.
bool NetPlayServer::XdSlotStaleLocked(PlayerId opponent) const
{
  if (m_xd_slot_owner == 0 || opponent == 0)
    return false;
  const auto it = m_players.find(opponent);
  return it == m_players.end() || it->second.xd_serial != m_xd_slot_owner;
}

// Puts the GBA 2 slot back to the host's spare team and forgets the guest's model pick. False,
// with nothing changed, while emulation is not fully down. Caller holds m_xd_seat_mutex and no
// m_crit lock.
bool NetPlayServer::ResetXdSlotLocked(bool announce)
{
  if (!m_dialog || !m_dialog->OnXdGuestSlotReset())
    return false;
  if (announce)
    SendChatMessage(fmt::format("{}'s submitted team was cleared.", m_xd_slot_owner_name));
  m_xd_slot_owner = 0;
  m_xd_slot_team_in = false;
  m_xd_slot_owner_name.clear();
  return true;
}

// Display only: every room UI turns this into Host / Opponent / Seat n / Waiting / Watching. The
// pad map is still decided once, by the host, at Start. Layout: NetPlayProto.h, XdSeats.
void NetPlayServer::SendXdSeats()
{
  sf::Packet spac;
  spac << MessageID::XdSeats;

  std::lock_guard lkp(m_crit.players);
  const bool multi = IsXdMultiRoom();
  const bool host_watching = XdHostWatchingLocked();
  // Staged teams (one per seat holder): Multi and a 1v1 room whose host watches.
  const bool staged = multi || host_watching;
  const std::vector<u8> ports = XdSeatPorts();
  std::array<PlayerId, 3> seats{};
  u8 team_bits = 0;
  for (u8 i = 0; i < 3; ++i)
  {
    const u8 port = i + 2;
    if (std::ranges::find(ports, port) == ports.end())
      continue;
    seats[i] = XdSeatHolderLocked(port);
    if (seats[i] == 0)
      continue;
    const Client& holder = m_players.at(seats[i]);
    const bool team_in = staged ? holder.xd_stage :
                                  (m_xd_slot_team_in && holder.xd_serial == m_xd_slot_owner);
    if (team_in)
      team_bits |= static_cast<u8>(1u << i);
  }
  std::vector<PlayerId> watchers;
  for (const Client& client : std::views::values(m_players))
  {
    if (client.xd_watching)
      watchers.push_back(client.pid);
  }
  // 0 = 1v1, 1 = Multi, 2 = 1v1 with the host watching.
  spac << static_cast<u8>(multi ? 1 : host_watching ? 2 : 0);
  for (const PlayerId pid : seats)
    spac << pid;
  spac << team_bits;
  spac << static_cast<u8>(watchers.size());
  for (const PlayerId pid : watchers)
    spac << pid;

  SendToClients(spac);
}

// called from ---GUI--- thread
std::string NetPlayServer::XdNotReadyRefusal()
{
  std::set<PlayerId> ready;
  {
    std::lock_guard lk(m_xd_ready_mutex);
    ready = m_xd_ready;
  }
  std::string names;
  std::lock_guard lkp(m_crit.players);
  for (const Client& client : std::views::values(m_players))
  {
    if (client.IsHost() || client.xd_seat < 2 || client.xd_watching || ready.contains(client.pid))
      continue;
    names += (names.empty() ? "" : ", ") + client.name;
  }
  return names.empty() ? std::string{} : "Waiting for " + names + " to press Ready.";
}

XdStartClaim NetPlayServer::ClaimXdStart()
{
  // Read before any netplay lock (config stays outside them all). Tester switch, see
  // MainSettings.h.
  const bool fill_seats =
      Config::Get(Config::MAIN_XD_MULTI_ENABLED) && Config::Get(Config::MAIN_XD_MULTI_FILL_SEATS);

  // Waits out a TeamData write in progress (milliseconds).
  std::lock_guard lk(m_xd_seat_mutex);

  XdStartClaim claim;
  // A start still syncing saves, or a battle running: a second Start must not re-read the seat,
  // reset the slot or rewrite the pad map under the saves that one already sent.
  if (IsStartingOrRunning())
  {
    claim.starting = true;
    return claim;
  }

  // TeamData and joins are refused from here until ReleaseXdStart.
  m_xd_frozen = true;
  // OnConnect reads the flag under m_crit.game. Taking it once here lets a join that read the
  // flag before it rose finish (pad slot and all) before the seat and the pad map are claimed.
  {
    std::lock_guard lkg(m_crit.game);
  }

  // Every XD claim says what kind of start it is, so a 1v1 claim clears a previous Multi one.
  claim.multi = IsXdMultiRoom();
  m_xd_multi_start = claim.multi;
  {
    std::lock_guard lkp(m_crit.players);
    claim.host_watching = !claim.multi && XdHostWatchingLocked();
  }
  m_xd_watch_start = claim.host_watching;
  if (claim.host_watching)
  {
    // GBA 1 and GBA 2 are joiners' seats, staged like Multi's; the GBA 2 slot is not used.
    std::lock_guard lkp(m_crit.players);
    for (size_t i = 0; i < claim.seats.size(); ++i)
    {
      const PlayerId pid = i < 2 ? XdSeatHolderLocked(static_cast<u8>(i + 2)) : 0;
      m_xd_start_seats[i] = pid;
      if (pid == 0)
        continue;
      const Client& holder = m_players.at(pid);
      claim.seats[i] = {holder.pid, holder.xd_serial, holder.name, holder.xd_stage};
    }
    m_xd_start_opponent = 0;
    return claim;
  }
  if (claim.multi)
  {
    std::lock_guard lkp(m_crit.players);
    for (size_t i = 0; i < claim.seats.size(); ++i)
    {
      const PlayerId pid = XdSeatHolderLocked(static_cast<u8>(i + 2));
      m_xd_start_seats[i] = pid;
      if (pid == 0)
        continue;
      const Client& holder = m_players.at(pid);
      claim.seats[i] = {holder.pid, holder.xd_serial, holder.name, holder.xd_stage};
    }
    // Tester switch: two machines play all four seats. Only the claim changes; the lobby seats
    // and m_xd_start_seats (the leave check) keep the real holders.
    if (fill_seats)
    {
      const auto host = m_players.find(1);
      const XdStartClaim::Seat host_seat = {
          1, 0, host != m_players.end() ? host->second.name : std::string{}, true};
      const auto seated = std::ranges::count_if(
          claim.seats, [](const XdStartClaim::Seat& seat) { return seat.pid != 0; });
      if (seated == 1)
      {
        // One guest, on whichever seat the join order gave it: the host plays Seat 2 and the
        // guest plays Seats 3 and 4.
        const XdStartClaim::Seat guest = *std::ranges::find_if(
            claim.seats, [](const XdStartClaim::Seat& seat) { return seat.pid != 0; });
        claim.seats = {host_seat, guest, guest};
      }
      else
      {
        // Only empty seats are filled: Seat 2 by the host, Seat 3 or 4 by the other opponent.
        if (claim.seats[0].pid == 0)
          claim.seats[0] = host_seat;
        if (claim.seats[2].pid == 0 && claim.seats[1].pid != 0)
          claim.seats[2] = claim.seats[1];
        else if (claim.seats[1].pid == 0 && claim.seats[2].pid != 0)
          claim.seats[1] = claim.seats[2];
      }
    }
    // Multi never touches the GBA 2 slot (device 2): its teams are staged per player.
    m_xd_start_opponent = 0;
    return claim;
  }
  for (auto& seat : m_xd_start_seats)
    seat = 0;

  bool stale;
  {
    std::lock_guard lkp(m_crit.players);
    claim.opponent = GetXdOpponentLocked();
    stale = XdSlotStaleLocked(claim.opponent);
  }
  // The announce goes out async, so it reaches everyone before StartGame and before any core runs.
  if (claim.opponent != 0 && stale && !ResetXdSlotLocked(/*announce=*/true))
    claim.slot_busy = true;
  // Not stale (or just reset): a nonzero owner is the seated opponent. Until a team of theirs is
  // accepted the slot still holds the host's spare one.
  claim.slot_is_guest = m_xd_slot_owner != 0 && m_xd_slot_team_in;
  claim.slot_owner_name = m_xd_slot_owner_name;
  // Leaves are not frozen: the start checks this pid is still here before it begins.
  m_xd_start_opponent = claim.opponent;
  return claim;
}

// A player an XD Start was claimed for (the 1v1 opponent, or a Multi seat) has left since the
// claim, which OnDisconnect cannot abort before m_start_pending is up. Caller holds m_crit.game or
// is the NETPLAY thread, so this is atomic with OnDisconnect (which runs under m_crit.game) up to
// the start.
bool NetPlayServer::XdStartPlayerLeft()
{
  const PlayerId opponent = m_xd_start_opponent;
  if (opponent != 0 && !m_players.contains(opponent))
  {
    m_dialog->AppendChat("Can't start: the opponent left.");
    return true;
  }
  for (const auto& seat : m_xd_start_seats)
  {
    const PlayerId pid = seat;
    if (pid != 0 && !m_players.contains(pid))
    {
      m_dialog->AppendChat("Can't start: a player left.");
      return true;
    }
  }
  return false;
}

// called from ---GUI--- thread (on Android the thread holding s_host_write_mutex)
XdFormatChange NetPlayServer::SetXdFormat(int format,
                                          const std::function<void(const XdSlotView&)>& judge,
                                          const std::string& announce)
{
  XdFormatChange change;
  // Waits out a TeamData write in progress, and keeps the next one out until the slot is judged.
  std::lock_guard lk(m_xd_seat_mutex);
  // Unreachable from the room UIs (they check first, on the thread that starts games), kept so a
  // start's saves and codes can never change under it.
  if (m_xd_frozen || IsStartingOrRunning())
  {
    change.busy = true;
    return change;
  }

  m_xd_room_format = format >= 0 && format <= 0xFF ? format : 0;
  // The seats follow the format (1v1 seats port 3 only, Multi ports 2-4): the NETPLAY thread
  // refills them and sends them, behind the format below.
  m_xd_seats_dirty = true;

  {
    std::lock_guard lkp(m_crit.players);
    const PlayerId opponent = GetXdOpponentLocked();
    // A player whose team was refused owns the slot, but it still holds the host's spare team. The
    // orphan mark is not such a player: that slot holds a team from before.
    if (m_xd_slot_owner == 0 ||
        (!m_xd_slot_team_in && m_xd_slot_owner != XD_SLOT_OWNER_ORPHANED))
    {
      change.slot.state = XdSlotState::Spare;
    }
    else if (opponent != 0 && !XdSlotStaleLocked(opponent))
    {
      change.slot.state = XdSlotState::Guest;
      change.slot.owner_pid = opponent;
      change.slot.owner_name = m_xd_slot_owner_name;
    }
    else
    {
      change.slot.state = XdSlotState::Orphan;
    }
  }
  // No m_crit lock held: judge reads the GBA saves (XDNetplay's own code), which the seat mutex
  // allows and m_crit.players does not.
  if (judge)
    judge(change.slot);

  sf::Packet spac;
  spac << MessageID::XdFormat;
  spac << static_cast<u8>(m_xd_room_format.load());
  SendAsyncToClients(std::move(spac));  // wakes the NETPLAY thread, which then fills the seats
  if (!announce.empty())
    SendChatMessage(announce);
  return change;
}

// ---NETPLAY--- thread. XD Netplay state check: every machine in the game reports each tag of each
// kind (0: the pad entries consumed, tagged by the marker pad's pop count; 1-4: XD's state at a
// GBA port's WRITE, tagged by that port's WRITE count; see NetPlayClient). The players' reports
// are compared once all of them are in; a spectator's is compared with the players' agreed
// report, since a spectator only replays the players' inputs later.
//
// Who is told what:
// - Players disagree: the battle itself has split. Every machine logs 'statesync mismatch' and
//   shows one room chat line ("Out of sync since ..."), once per game. The game is not stopped.
//   An inputs difference is announced at once. An XD state difference is announced when
//   StateXdConfirm judged slots of that port differ in a row; a single one is only logged here
//   ('statesync xd-transient'), since a real split never closes again by itself.
// - Only a spectator disagrees with the players: the players' battle is fine; only that
//   spectator's copy went wrong (a spectator runs full cores of its own). Every machine logs it,
//   but only that spectator gets a chat line, once per game. Spectators never decide what the
//   players are told.
// Comparing never stops: the host log keeps the first few differing tags with every value, so
// the order in which the parts diverged can be read afterwards.
void NetPlayServer::OnStateDigest(PlayerId pid, u8 kind, const StateReport& report)
{
  const u32 slot = kind == 0 ? report.tag : HLE_XD::StateTagSlot(report.tag);
  if (m_sd_game != m_current_game)
  {
    m_sd_game = m_current_game;
    for (auto& pending : m_sd_pending)
      pending.clear();
    for (auto& agreed : m_sd_agreed)
      agreed.clear();
    m_sd_judged.fill(0);
    m_sd_xd_streak.fill(0);
    m_sd_players_warned = false;
    m_sd_detail_lines = 0;
    m_sd_transient_lines = 0;
    m_sd_incomplete_logged = false;
    m_sd_spectators_warned.clear();
    m_sd_spec_streak.clear();
    m_sd_last_slot.clear();
  }

  // Reports of one machine arrive in order, so a step back is XD's clock starting again after an
  // in-game reset: what is kept for this port belongs to the time before it. Every machine's own
  // step back does this once, which costs a few comparisons and mixes nothing.
  u32& last_slot = m_sd_last_slot[pid][kind];
  if (slot < last_slot)
  {
    m_sd_pending[kind].clear();
    m_sd_agreed[kind].clear();
    m_sd_judged[kind] = 0;
    m_sd_xd_streak[kind] = 0;
    for (auto& streaks : std::views::values(m_sd_spec_streak))
      streaks[kind] = 0;
  }
  last_slot = slot;

  std::vector<PlayerId> players;
  for (const auto& [id, client] : m_players)
  {
    if (client.current_game == m_current_game && PlayerHasControllerMapped(id))
      players.push_back(id);
  }
  const bool plays = std::ranges::find(players, pid) != players.end();

  auto& pending = m_sd_pending[kind];
  auto& agreed = m_sd_agreed[kind];
  if (!plays)
  {
    if (const auto it = agreed.find(slot); it != agreed.end())
    {
      CheckSpectatorReport(pid, kind, report, it->second);
      return;
    }
    // Already judged without an agreed report to keep (the players differed there, or it aged
    // out): nothing to compare with. Otherwise the players have not all reported it yet (a late
    // player): wait with them.
    if (slot <= m_sd_judged[kind] && !pending.contains(slot))
      return;
  }

  auto& reports = pending[slot];
  reports[pid] = report;

  const bool complete = !players.empty() && std::ranges::all_of(players, [&reports](PlayerId id) {
    return reports.contains(id);
  });
  if (!complete)
  {
    // Bounded: a slot a player never reports (the game ended under it) is dropped eventually.
    while (pending.size() > STATE_PENDING_MAX)
    {
      if (!m_sd_incomplete_logged)
      {
        m_sd_incomplete_logged = true;
#ifdef HAS_LIBMGBA
        GBADetectLog::LogPostSession(
            fmt::format("statesync incomplete kind={} slot={} reports={}", kind,
                        pending.begin()->first & ~HLE_XD::StateSampler::TAG_FIELD,
                        pending.begin()->second.size()));
#endif
      }
      pending.erase(pending.begin());
    }
    return;
  }

  m_sd_judged[kind] = std::max(m_sd_judged[kind], slot);
  const StateReport& reference = reports.at(players.front());
  const u32 tag = reference.tag;
  u8 comps = 0;
  bool same_field = true;
  for (const PlayerId id : players)
  {
    comps |= StateReportDiff(reference, reports.at(id));
    same_field = same_field && reports.at(id).tag == tag;
  }

  if (comps != 0)
  {
    const bool confirmed = kind == 0 || ++m_sd_xd_streak[kind] >= StateXdConfirm(same_field);
#ifdef HAS_LIBMGBA
    if (confirmed ? m_sd_detail_lines < STATE_DETAIL_MAX_LINES :
                    m_sd_transient_lines < STATE_TRANSIENT_MAX_LINES)
    {
      ++(confirmed ? m_sd_detail_lines : m_sd_transient_lines);
      std::string values;
      for (const auto& [id, r] : reports)
      {
        values += fmt::format(
            " | pid={} at={} in={:08x} xd={:08x} seed={:08x} crcA={:08x} crcB={:08x} "
            "crcC={:08x}",
            id, HLE_XD::StateTagName(r.tag), r.inputs, r.xd, r.seed, r.crc_a, r.crc_b, r.crc_c);
      }
      GBADetectLog::LogPostSession(fmt::format("statesync {} kind={} tag={} comp={}{}",
                                               confirmed ? "mismatch-detail" : "xd-transient", kind,
                                               HLE_XD::StateTagName(tag), comps, values));
    }
#endif
    if (confirmed && !m_sd_players_warned)
    {
      m_sd_players_warned = true;
      SendStateMismatch(kind, tag, 0, 0, comps);
    }
  }
  else
  {
    m_sd_xd_streak[kind] = 0;
    agreed[slot] = reference;
    while (agreed.size() > STATE_AGREED_MAX)
      agreed.erase(agreed.begin());
    // Spectators that reported this slot before the last player did.
    for (const auto& [id, r] : reports)
    {
      if (std::ranges::find(players, id) == players.end())
        CheckSpectatorReport(id, kind, r, reference);
    }
  }
  pending.erase(slot);
}

void NetPlayServer::CheckSpectatorReport(PlayerId pid, u8 kind, const StateReport& report,
                                         const StateReport& agreed)
{
  const u8 comps = StateReportDiff(agreed, report);
  u32& streak = m_sd_spec_streak[pid][kind];
  if (comps == 0)
  {
    streak = 0;
    return;
  }
  // The same confirmation as the players' XD state.
  if (kind != 0 && ++streak < StateXdConfirm(report.tag == agreed.tag))
    return;
  if (m_sd_spectators_warned.contains(pid))
    return;
  m_sd_spectators_warned.insert(pid);
#ifdef HAS_LIBMGBA
  GBADetectLog::LogPostSession(
      fmt::format("statesync mismatch-detail kind={} tag={} comp={} spectator={} in={:08x}/{:08x} "
                  "xd={:08x}/{:08x}",
                  kind, HLE_XD::StateTagName(report.tag), comps, pid, report.inputs, agreed.inputs,
                  report.xd, agreed.xd));
#endif
  SendStateMismatch(kind, report.tag, 1, pid, comps);
}

void NetPlayServer::SendStateMismatch(u8 kind, u32 tag, u8 scope, PlayerId spectator, u8 comps)
{
  sf::Packet spac;
  spac << MessageID::StateMismatch << kind << tag << scope << spectator << comps;
  std::lock_guard lkp(m_crit.players);
  SendToClients(spac);
}

void NetPlayServer::SendXdNoticeToAll(XdNoticeKind kind, PlayerId who, u8 arg)
{
  sf::Packet spac;
  spac << MessageID::XdNotice << static_cast<u8>(kind) << who << arg;
  std::lock_guard lkp(m_crit.players);
  SendToClients(spac);
}

// ---NETPLAY--- thread. A player's notice, checked against this server's own view before it is
// relayed: only for the running game, "left" and "back" only from a player with a pad, "back"
// only after a relayed "left", and "left" at most every XD_NOTICE_LEFT_REPEAT_MS.
void NetPlayServer::OnXdNoticeFrom(const Client& player, u8 kind, u8 arg)
{
  const PlayerId pid = player.pid;
  const bool in_game = m_is_running && player.current_game == m_current_game;
  const u64 now = Common::Timer::NowMs();

  switch (static_cast<XdNoticeKind>(kind))
  {
  case XdNoticeKind::LeftWindow:
  {
    if (!in_game || !PlayerHasControllerMapped(pid))
      return;
    if (const auto it = m_xd_away.find(pid); it != m_xd_away.end() && it->second == m_current_game)
      return;
    if (const auto it = m_xd_last_left_ms.find(pid);
        it != m_xd_last_left_ms.end() && now - it->second < XD_NOTICE_LEFT_REPEAT_MS)
    {
      return;
    }
    m_xd_away[pid] = m_current_game;
    m_xd_last_left_ms[pid] = now;
    SendXdNoticeToAll(XdNoticeKind::LeftWindow, pid, 0);
    break;
  }
  case XdNoticeKind::BackInWindow:
  {
    const auto it = m_xd_away.find(pid);
    if (it == m_xd_away.end())
      return;
    const bool same_game = it->second == m_current_game;
    m_xd_away.erase(it);
    if (!in_game || !same_game)
      return;
    SendXdNoticeToAll(XdNoticeKind::BackInWindow, pid, 0);
    break;
  }
  case XdNoticeKind::GbaStartFailed:
  {
    if (!in_game || arg > 3)
      return;
    const bool plays = PlayerHasControllerMapped(pid);
#ifdef HAS_LIBMGBA
    GBADetectLog::LogPostSession(
        fmt::format("gba-start-failed pid={} port={} plays={}", pid, arg, plays ? 1 : 0));
#endif
    SendXdNoticeToAll(plays ? XdNoticeKind::GbaStartFailed : XdNoticeKind::GbaStartFailedWatcher,
                      pid, arg);
    sf::Packet spac;
    spac << MessageID::StopGame;
    if (plays)
    {
      // The battle cannot go on: that machine's XD sees no GBA where every other one sees one.
      // Same as a StopGame from a player.
      m_is_running = false;
      std::lock_guard lkp(m_crit.players);
      SendToClients(spac);
    }
    else
    {
      // A spectator's copy is its own: stop only that one.
      std::lock_guard lkp(m_crit.players);
      Send(player.socket, spac);
    }
    break;
  }
  case XdNoticeKind::MultiSides:
  {
    // Only the port-1 owner's machine reports, once per battle; arg must name every port once,
    // with port 1 in slot 0 (XD's three combinations all keep it there).
    if (!in_game || !m_xd_multi_wire || pid != m_pad_map[0])
      return;
    u8 seen = 0;
    for (int slot = 0; slot < 4; ++slot)
      seen |= static_cast<u8>(1u << ((arg >> (2 * slot)) & 3));
    if (seen != 0x0F || (arg & 3) != 0)
      return;
#ifdef HAS_LIBMGBA
    GBADetectLog::LogPostSession(fmt::format("multi-sides pid={} arg={:02x}", pid, arg));
#endif
    SendXdNoticeToAll(XdNoticeKind::MultiSides, 0, arg);
    break;
  }
  default:
    break;
  }
}

// called from ---GUI--- thread
void NetPlayServer::SendXdNote(PlayerId pid, const std::string& msg)
{
  sf::Packet spac;
  spac << MessageID::ChatMessage;
  spac << PlayerId{0};  // server ID always 0
  spac << msg;
  SendAsync(std::move(spac), pid);
}

// called from ---GUI--- thread, after RequestStartGame has returned. A start that went through
// already raised m_start_pending or m_is_running, which keep refusing; a failed one reopens the
// room.
void NetPlayServer::ReleaseXdStart()
{
  {
    std::lock_guard lk(m_xd_seat_mutex);
    m_xd_frozen = false;
  }
  // A seat fill a Multi claim held back runs now, unless the start went ahead (then it waits for
  // the game's end).
  if (m_xd_seats_dirty)
    Common::ENet::WakeupThread(m_server);
}

void NetPlayServer::AssignNewUserAPad(const Client& player)
{
  for (PlayerId& mapping : m_pad_map)
  {
    // 0 means unmapped
    if (mapping == 0)
    {
      mapping = player.pid;
      break;
    }
  }
}

PlayerId NetPlayServer::GiveFirstAvailableIDTo(ENetPeer* player)
{
  PlayerId pid = 1;
  for (auto i = m_players.begin(); i != m_players.end(); ++i)
  {
    if (i->second.pid == pid)
    {
      pid++;
      i = m_players.begin();
    }
  }
  player->data = new PlayerId(pid);
  return pid;
}

template <typename... Data>
void NetPlayServer::SendResponseToPlayer(const Client& player, const MessageID message_id,
                                         Data&&... data_to_send)
{
  sf::Packet response;
  response << message_id;
  // this is a C++17 fold expression used to call the << operator for all of the data
  (response << ... << std::forward<Data>(data_to_send));

  Send(player.socket, response);
}

template <typename... Data>
void NetPlayServer::SendResponseToAllPlayers(const MessageID message_id, Data&&... data_to_send)
{
  sf::Packet response;
  response << message_id;
  // this is a C++17 fold expression used to call the << operator for all of the data
  (response << ... << std::forward<Data>(data_to_send));

  SendToClients(response);
}

u16 NetPlayServer::GetPort() const
{
  return m_server->address.port;
}

// called from ---GUI--- thread
std::unordered_set<std::string> NetPlayServer::GetInterfaceSet() const
{
  std::unordered_set<std::string> result;
  for (const auto& list_entry : GetInterfaceListInternal())
    result.emplace(list_entry.first);
  return result;
}

// called from ---GUI--- thread
std::string NetPlayServer::GetInterfaceHost(const std::string& inter) const
{
  char buf[16]{};
  fmt::format_to_n(buf, sizeof(buf) - 1, ":{}", GetPort());

  auto lst = GetInterfaceListInternal();
  for (const auto& list_entry : lst)
  {
    if (list_entry.first == inter)
    {
      return list_entry.second + buf;
    }
  }
  return "?";
}

// called from ---GUI--- thread
std::vector<std::pair<std::string, std::string>> NetPlayServer::GetInterfaceListInternal() const
{
  std::vector<std::pair<std::string, std::string>> result;
#if defined(_WIN32)
  ULONG buffer_size = 0;
  GetAdaptersAddresses(AF_INET, 0, nullptr, nullptr, &buffer_size);

  std::vector<char> buffer(buffer_size);
  auto* const adapters = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data());
  const ULONG adapters_result = GetAdaptersAddresses(AF_INET, 0, nullptr, adapters, &buffer_size);
  if (adapters_result == NO_ERROR)
  {
    for (auto* adapter = adapters; adapter != nullptr; adapter = adapter->Next)
    {
      if (adapter->IfType == IF_TYPE_SOFTWARE_LOOPBACK)
        continue;

      auto* const unicast = adapter->FirstUnicastAddress;
      if (!unicast)
        continue;

      char addr_str[INET_ADDRSTRLEN] = {};
      inet_ntop(AF_INET, &reinterpret_cast<sockaddr_in*>(unicast->Address.lpSockaddr)->sin_addr,
                addr_str, sizeof(addr_str));
      result.emplace_back(WStringToUTF8(adapter->FriendlyName), addr_str);
    }
  }
  else
  {
    WARN_LOG_FMT(NETPLAY, "GetAdaptersAddresses: {}", adapters_result);
  }
#elif defined(ANDROID)
// Android has no getifaddrs for some stupid reason.  If this
// functionality ends up actually being used on Android, fix this.
#else
  ifaddrs* ifp = nullptr;
  char buf[512];
  if (getifaddrs(&ifp) != -1)
  {
    for (ifaddrs* curifp = ifp; curifp; curifp = curifp->ifa_next)
    {
      sockaddr* sa = curifp->ifa_addr;

      if (sa == nullptr)
        continue;
      if (sa->sa_family != AF_INET)
        continue;
      sockaddr_in* sai = (struct sockaddr_in*)sa;
      if (ntohl(((struct sockaddr_in*)sa)->sin_addr.s_addr) == 0x7f000001)
        continue;
      const char* ip = inet_ntop(sa->sa_family, &sai->sin_addr, buf, sizeof(buf));
      if (ip == nullptr)
        continue;
      result.emplace_back(std::make_pair(curifp->ifa_name, ip));
    }
    freeifaddrs(ifp);
  }
#endif
  if (result.empty())
    result.emplace_back(std::make_pair("!local!", "127.0.0.1"));
  return result;
}

// called from ---Chunked Data--- thread
void NetPlayServer::ChunkedDataThreadFunc()
{
  INFO_LOG_FMT(NETPLAY, "Starting Chunked Data Thread.");

  while (m_do_loop)
  {
    m_chunked_data_event.Wait();

    if (m_abort_chunked_data)
    {
      // thread-safe clear
      while (!m_chunked_data_queue.Empty())
        m_chunked_data_queue.Pop();

      m_abort_chunked_data = false;
    }

    while (!m_chunked_data_queue.Empty())
    {
      if (!m_do_loop)
        return;
      if (m_abort_chunked_data)
        break;
      auto& e = m_chunked_data_queue.Front();
      const u32 id = m_next_chunked_data_id++;

      m_chunked_data_complete_count[id] = 0;
      size_t player_count;
      {
        std::vector<int> players;
        if (e.target_mode == TargetMode::Only)
        {
          players.push_back(e.target_pid);
        }
        else
        {
          for (auto& pl : std::views::values(m_players))
          {
            if (pl.pid != e.target_pid)
              players.push_back(pl.pid);
          }
        }
        player_count = players.size();

        INFO_LOG_FMT(NETPLAY, "Informing players {} of data chunk {} start.",
                     fmt::join(players, ", "), id);

        sf::Packet pac;
        pac << MessageID::ChunkedDataStart;
        pac << id << e.title << u64{e.packet.getDataSize()};

        ChunkedDataSend(std::move(pac), e.target_pid, e.target_mode);

        if (e.target_mode == TargetMode::AllExcept && e.target_pid == 1)
          m_dialog->ShowChunkedProgressDialog(e.title, e.packet.getDataSize(), players);
      }

      const bool enable_limit = Config::Get(Config::NETPLAY_ENABLE_CHUNKED_UPLOAD_LIMIT);
      const float bytes_per_second =
          (std::max(Config::Get(Config::NETPLAY_CHUNKED_UPLOAD_LIMIT), 1u) / 8.0f) * 1024.0f;
      const std::chrono::duration<double> send_interval(CHUNKED_DATA_UNIT_SIZE / bytes_per_second);
      bool skip_wait = false;
      size_t index = 0;
      do
      {
        if (!m_do_loop)
          return;
        if (m_abort_chunked_data)
        {
          INFO_LOG_FMT(NETPLAY, "Informing players of data chunk {} abort.", id);

          sf::Packet pac;
          pac << MessageID::ChunkedDataAbort;
          pac << id;
          ChunkedDataSend(std::move(pac), e.target_pid, e.target_mode);
          break;
        }
        if (e.target_mode == TargetMode::Only)
        {
          if (!m_players.contains(e.target_pid))
          {
            skip_wait = true;
            break;
          }
        }

        auto start = std::chrono::steady_clock::now();

        sf::Packet pac;
        pac << MessageID::ChunkedDataPayload;
        pac << id;
        size_t len = std::min(CHUNKED_DATA_UNIT_SIZE, e.packet.getDataSize() - index);
        pac.append(static_cast<const u8*>(e.packet.getData()) + index, len);

        INFO_LOG_FMT(NETPLAY, "Sending data chunk of {} ({} bytes at {}/{}).", id, len, index,
                     e.packet.getDataSize());

        ChunkedDataSend(std::move(pac), e.target_pid, e.target_mode);
        index += CHUNKED_DATA_UNIT_SIZE;

        if (enable_limit)
        {
          std::chrono::duration<double> delta = std::chrono::steady_clock::now() - start;
          std::this_thread::sleep_for(send_interval - delta);
        }
      } while (index < e.packet.getDataSize());

      if (!m_abort_chunked_data)
      {
        INFO_LOG_FMT(NETPLAY, "Informing players of data chunk {} end.", id);

        sf::Packet pac;
        pac << MessageID::ChunkedDataEnd;
        pac << id;
        ChunkedDataSend(std::move(pac), e.target_pid, e.target_mode);
      }

      while (m_chunked_data_complete_count[id] < player_count && m_do_loop &&
             !m_abort_chunked_data && !skip_wait)
        m_chunked_data_complete_event.Wait();
      m_chunked_data_complete_count.erase(id);
      m_dialog->HideChunkedProgressDialog();

      m_chunked_data_queue.Pop();
    }
  }

  INFO_LOG_FMT(NETPLAY, "Stopping Chunked Data Thread.");
}

// called from ---Chunked Data--- thread
void NetPlayServer::ChunkedDataSend(sf::Packet&& packet, const PlayerId pid,
                                    const TargetMode target_mode)
{
  if (target_mode == TargetMode::Only)
  {
    SendAsync(std::move(packet), pid, CHUNKED_DATA_CHANNEL);
  }
  else
  {
    SendAsyncToClients(std::move(packet), pid, CHUNKED_DATA_CHANNEL);
  }
}

void NetPlayServer::ChunkedDataAbort()
{
  m_abort_chunked_data = true;
  m_chunked_data_event.Set();
  m_chunked_data_complete_event.Set();
}
}  // namespace NetPlay
