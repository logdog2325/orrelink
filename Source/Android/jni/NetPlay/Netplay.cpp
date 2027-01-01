// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <jni.h>

#include "Common/CommonTypes.h"
#include "Common/Config/Config.h"
#include "Common/FileUtil.h"
#include "Common/TraversalClient.h"
#include "Core/AchievementManager.h"
#include "Core/Boot/Boot.h"
#include "Core/Config/MainSettings.h"
#include "Core/Config/NetplaySettings.h"
#include "Core/Core.h"
#include "Core/NetPlayClient.h"
#include "Core/NetPlayProto.h"
#include "Core/NetPlayCommon.h"
#include "Core/NetPlayServer.h"
#include "Core/System.h"
#ifdef HAS_LIBMGBA
#include "Core/HW/GBACore.h"
#endif
#include "UICommon/GameFile.h"
#include "UICommon/XDNetplay/BattleCustomizer.h"
#include "UICommon/XDNetplay/DisposableSave.h"
#include "UICommon/XDNetplay/FormatRules.h"
#include "UICommon/XDNetplay/Gen3Save.h"
#include "UICommon/XDNetplay/MultiStart.h"
#include "UICommon/XDNetplay/PartyBundle.h"
#include "UICommon/XDNetplay/PracticeBattle.h"
#include "UICommon/XDNetplay/TeamInjector.h"

#include "jni/AndroidCommon/AndroidCommon.h"
#include "jni/AndroidCommon/IDCache.h"
#include "jni/NetPlay/NetPlayUICallbacks.h"

static NetPlay::NetPlayUICallbacks* GetUICallbacksPointer(JNIEnv* env, jobject obj)
{
  return reinterpret_cast<NetPlay::NetPlayUICallbacks*>(
      env->GetLongField(obj, IDCache::GetNetPlayUICallbacksPointer()));
}

static NetPlay::NetPlayClient* GetClientPointer(JNIEnv* env, jobject obj)
{
  return reinterpret_cast<NetPlay::NetPlayClient*>(
      env->GetLongField(obj, IDCache::GetNetPlayClientPointer()));
}

static NetPlay::NetPlayServer* GetServerPointer(JNIEnv* env, jobject obj)
{
  return reinterpret_cast<NetPlay::NetPlayServer*>(
      env->GetLongField(obj, IDCache::GetNetPlayServerPointer()));
}

// XD Netplay, host side. Start reads the host's GBA saves and the Battle Style
// block and sends them to the other player. The room's Submit Team and
// Music & Location actions rewrite exactly those, from another thread. This
// mutex makes the two exclusive: a write that is already under way finishes
// before Start reads anything, and once Start has begun the write is refused
// (NetPlayServer::IsStartingOrRunning). Without it the two players could boot
// with different saves, which desyncs the battle.
static std::mutex s_host_write_mutex;

// Whether the host's room is on Pokemon XD (GXXE01), from nativeChangeGame.
// The format checks only apply to XD rooms, as on desktop (IsXdGameId); the
// room screen only offers Change Format there.
static std::atomic<bool> s_host_game_is_xd{false};

static constexpr const char* HOST_WRITE_BUSY = "A battle is starting. Try again after it ends.";
static constexpr const char* HOST_WRITE_NO_ROOM = "The room has closed. Nothing was changed.";

// Call with s_host_write_mutex held. Returns why a host write must not happen
// right now, or nullptr when it may. Kotlin zeroes the client pointer before
// it releases the client, and releasing the client is what puts the host's own
// save back (OnRoomClosed), so a missing client means the room is closing.
static const char* HostWriteRefusal(JNIEnv* env, jobject obj)
{
  auto* server = GetServerPointer(env, obj);
  if (!server || !GetClientPointer(env, obj))
    return HOST_WRITE_NO_ROOM;
  if (server->IsStartingOrRunning())
    return HOST_WRITE_BUSY;
  return nullptr;
}

// The save file this player's OWN GBA slot (port 2, device 1) will play with:
// the same ROM resolution as SaveImport/TeamInjector (this socket's ROM,
// falling back to the other socket's -- a launcher-made setup points both at
// one dump), then the same GetSavePath netplay's SyncSaveData reads. Empty
// when the setup is not complete enough to have one.
static std::string OwnGbaSavePath()
{
#ifdef HAS_LIBMGBA
  std::string rom = Config::Get(Config::MAIN_GBA_ROM_PATHS[1]);
  if (rom.empty() || !File::Exists(rom))
    rom = Config::Get(Config::MAIN_GBA_ROM_PATHS[2]);
  if (rom.empty() || !File::Exists(rom))
    return {};
  return HW::GBA::Core::GetSavePath(rom, 1);
#else
  return {};
#endif
}

extern "C" {

JNIEXPORT void JNICALL
Java_org_dolphinemu_dolphinemu_features_netplay_NetplaySession_nativeSendMessage(JNIEnv* env,
                                                                                 jobject obj,
                                                                                 jstring jmessage)
{
  if (auto* client = GetClientPointer(env, obj))
    client->SendChatMessage(GetJString(env, jmessage));
}

JNIEXPORT void JNICALL
Java_org_dolphinemu_dolphinemu_features_netplay_NetplaySession_nativeSubmitTeam(JNIEnv* env,
                                                                                jobject obj,
                                                                                jstring jteam,
                                                                                jstring jname,
                                                                                jint jmodel,
                                                                                jboolean jraise)
{
  // XD Netplay: hand this player's Showdown team -- plus the in-game trainer
  // name they want to play under and their cosmetic trainer-model pick -- to
  // the host, which writes the team into the GBA save it syncs at start and
  // folds the model into the "$OrreLink Battle Style" AR block. All three
  // travel in ONE TeamData string; the payload grammar lives in
  // UICommon/XDNetplay/TeamInjector.h. An empty name means "keep the host
  // save's existing name"; model <= 0 means "no preference" (no Model: header
  // at all -- the host's Guest-model fallback dropdown wins).
  if (auto* client = GetClientPointer(env, obj))
  {
    client->SendTeamSubmission(XDNetplay::BuildTeamSubmissionPayload(
        GetJString(env, jteam), GetJString(env, jname),
        jmodel > 0 ? std::optional<int>(jmodel) : std::nullopt, jraise == JNI_TRUE));
  }
}

JNIEXPORT jstring JNICALL
Java_org_dolphinemu_dolphinemu_features_netplay_NetplaySession_nativeHostTrainerName(JNIEnv* env,
                                                                                     jobject)
{
  return ToJString(env, XDNetplay::HostTrainerName());
}

JNIEXPORT jstring JNICALL
Java_org_dolphinemu_dolphinemu_features_netplay_NetplaySession_nativeSetHostTrainerName(
    JNIEnv* env, jobject obj, jstring jname)
{
  // Rewrites the GBA port 2 save, so it follows the same rules as the host's
  // Submit Team: never while a battle is starting or running, never once the
  // room is closing.
  std::lock_guard lk(s_host_write_mutex);
  if (const char* refusal = HostWriteRefusal(env, obj))
    return ToJString(env, refusal);

  std::string status;
  XDNetplay::RenameHostTrainer(GetJString(env, jname), &status);
  return ToJString(env, status);
}

JNIEXPORT jobjectArray JNICALL
Java_org_dolphinemu_dolphinemu_features_netplay_NetplaySession_nativeSubmitHostTeam(
    JNIEnv* env, jobject obj, jstring jteam, jstring jname, jint jmodel, jboolean jraise)
{
  // XD Netplay, HOST side of "Submit Team": the host's own team lives in the
  // GBA port 2 save, so nothing travels over netplay here. The write goes
  // straight into that save through shared core (TeamInjector.h), which
  // refuses while a game runs and applies the host's own format gate first.
  //
  // jmodel is the HOST trainer model (0 = game default); a negative value
  // means "leave the model alone". An id that is not in the model table is
  // stored as 0, never clamped, the same rule BattleStyleBridge follows.
  //
  // A blank team with a name is a rename only. A blank team and a blank name
  // is a model change only.
  //
  // Returns two strings: "1" or "0" (did the team or name write succeed), then
  // the one-line status. The flag only colours the result line in the room.
  const std::string team = GetJString(env, jteam);
  const std::string name = GetJString(env, jname);
  const auto is_blank = [](const std::string& text) {
    return text.find_first_not_of(" \t\r\n") == std::string::npos;
  };

  const auto reply = [env](bool success, const std::string& line) {
    const std::array<std::string, 2> result{success ? "1" : "0", line};
    return SpanToJStringArray(env, std::span<const std::string>(result));
  };

  // Held for the whole write, so Start cannot read a half-written save.
  std::lock_guard lk(s_host_write_mutex);

  // A pokepast.es fetch can outlive the room. With the room gone the port 2
  // save may be the host's own imported save again, which is not ours to touch.
  if (const char* refusal = HostWriteRefusal(env, obj))
    return reply(false, refusal);

  // The model is its own setting, independent of the team, the same as on
  // desktop: a refused team does not take the model pick down with it. The
  // status line says so either way.
  bool model_updated = false;
  if (jmodel >= 0)
  {
    const int model = XDNetplay::BattleCustomizer::IsValidModelId(jmodel) ? jmodel : 0;
    Config::SetBaseOrCurrent(Config::MAIN_XD_STYLE_HOST_MODEL, model);
    Config::Save();
    // Rebuild the "$OrreLink Battle Style" block now, so the host model picked
    // here is already in the block the room syncs at Start.
    XDNetplay::BattleCustomizer::RegenerateFromConfig(nullptr);
    model_updated = true;
  }

  bool ok = true;
  std::string status;
  if (!is_blank(team))
  {
    ok = XDNetplay::SubmitHostTeam(team, name, &status, jraise == JNI_TRUE);
    if (!ok)
      status = "Team not applied: " + status;
  }
  else if (!is_blank(name))
  {
    ok = XDNetplay::RenameHostTrainer(name, &status);
    if (!ok)
      status = "Name not changed: " + status;
  }

  if (model_updated)
  {
    if (!status.empty() && status.back() != '.')
      status += '.';
    status += status.empty() ? "Trainer model updated." : " Trainer model updated.";
  }
  else if (status.empty())
  {
    status = "Nothing to change.";
  }

  return reply(ok, status);
}

JNIEXPORT jobjectArray JNICALL
Java_org_dolphinemu_dolphinemu_features_netplay_NetplaySession_nativeSetMusicAndLocation(
    JNIEnv* env, jobject obj, jint jmusic, jint jvenue)
{
  // XD Netplay, host side: the room's "Music & Location" dialog and the in-game menu's entry of
  // the same name. Both picks are ordinary MAIN_XD_STYLE_* keys (0 = game default), the same ones
  // the launcher's dropdowns write. An id that is not in its table is stored as 0, never clamped.
  //
  // Between games the Battle Style block is rebuilt right away, so what the room syncs at Start
  // matches what the host sees. While a game runs the change goes live instead (NetPlayClient::
  // RequestLiveStyle): both machines install it at the same emulated moment, and the INI is left
  // alone, because nothing may change what this machine would boot while a game started from it
  // is still running. The saved keys carry the picks into the next Start.
  //
  // Returns two strings: "1" or "0", then the one-line result.
  const auto reply = [env](bool ok, const std::string& line) {
    const std::array<std::string, 2> result{ok ? "1" : "0", line};
    return SpanToJStringArray(env, std::span<const std::string>(result));
  };

  std::lock_guard lk(s_host_write_mutex);

  auto* server = GetServerPointer(env, obj);
  auto* client = GetClientPointer(env, obj);
  if (!server || !client)
    return reply(false, HOST_WRITE_NO_ROOM);
  // Pending first: StartGame raises running before it clears pending.
  if (server->IsStartPending())
    return reply(false, "A battle is starting. Try again after it has loaded.");

  const int music = XDNetplay::BattleCustomizer::IsValidMusicId(jmusic) ? jmusic : 0;
  const int venue = XDNetplay::BattleCustomizer::IsValidVenueId(jvenue) ? jvenue : 0;

  if (server->IsGameRunning())
  {
    XDNetplay::BattleCustomizer::LiveStyle live =
        XDNetplay::BattleCustomizer::MakeLiveStyle(music, venue);
    std::string reason;
    if (!client->RequestLiveStyle(std::move(live.ops), &reason))
      return reply(false, "Music and location not changed: " + reason);
    // Only now: a refused set must not become what the next one builds on.
    XDNetplay::BattleCustomizer::CommitLiveStyle(live);
    Config::SetBaseOrCurrent(Config::MAIN_XD_STYLE_MUSIC, music);
    Config::SetBaseOrCurrent(Config::MAIN_XD_STYLE_VENUE, venue);
    Config::Save();
    return reply(true, live.location_waits_for_next_start ?
                           "Music changed. Applies from the next battle. Game default location "
                           "applies from the next Start." :
                           "Music and location changed. They apply from the next battle, for "
                           "both players.");
  }

  Config::SetBaseOrCurrent(Config::MAIN_XD_STYLE_MUSIC, music);
  Config::SetBaseOrCurrent(Config::MAIN_XD_STYLE_VENUE, venue);
  Config::Save();
  XDNetplay::BattleCustomizer::RegenerateFromConfig(nullptr);
  return reply(true, "Music and location set. They apply at the next Start.");
}

JNIEXPORT jstring JNICALL
Java_org_dolphinemu_dolphinemu_features_netplay_NetplaySession_nativeHostFormatNote(JNIEnv* env,
                                                                                    jobject obj)
{
  // XD Netplay, host, once the room screen is up: the ADVISORY format check
  // (mirrors the desktop MainWindow::NetPlayHost note). "" when the host's own
  // team and spare team pass the room's format or the room is not on XD, else
  // one line for the host.
  // Reads the GBA saves, so call off the main thread. The lock keeps the
  // server alive (nativeReleaseServer) and a host write out while it reads.
  std::lock_guard lk(s_host_write_mutex);
  auto* server = GetServerPointer(env, obj);
  if (!server || !s_host_game_is_xd)
    return ToJString(env, "");
  const int format = server->GetXdRoomFormat();
  // A Multi room has no spare team in play: only the host's own team is judged.
  const XDNetplay::RoomTeamCheck check = XDNetplay::CheckRoomTeams(
      format, /*judge_slot=*/format != XDNetplay::FormatRules::FORMAT_MULTI);
  const XDNetplay::FormatChangeNotes notes =
      XDNetplay::DescribeFormatChange(format, check, /*slot_is_guest=*/false, "");
  return ToJString(env, notes.host_lines.empty() ? std::string{} : notes.host_lines.front());
}

JNIEXPORT jobjectArray JNICALL
Java_org_dolphinemu_dolphinemu_features_netplay_NetplaySession_nativeSetRoomFormat(JNIEnv* env,
                                                                                   jobject obj,
                                                                                   jint jformat)
{
  // XD Netplay, host side: the room's "Change Format" dialog. The format is
  // read at Start (the rules pin in the Battle Style block, the team checks),
  // so it follows the host-write rule: never while a battle starts or runs.
  //
  // Returns "1" or "0" (did the format change or already match), the one-line
  // result, then zero or more team notes for the host (shown red).
  const auto reply = [env](bool ok, const std::vector<std::string>& lines) {
    std::vector<std::string> result{ok ? "1" : "0"};
    result.insert(result.end(), lines.begin(), lines.end());
    return SpanToJStringArray(env, std::span<const std::string>(result));
  };

  std::lock_guard lk(s_host_write_mutex);
  if (const char* refusal = HostWriteRefusal(env, obj))
    return reply(false, {refusal});
  auto* server = GetServerPointer(env, obj);

  const int format = jformat;
  const std::vector<int> formats =
      XDNetplay::FormatRules::SelectableFormats(Config::Get(Config::MAIN_XD_MULTI_ENABLED));
  if (std::find(formats.begin(), formats.end(), format) == formats.end())
    return reply(false, {"That format is not available."});
  const std::string name = XDNetplay::FormatRules::FormatDisplayName(format);
  if (format == server->GetXdRoomFormat())
    return reply(true, {"Format: " + name + "."});

  // Outside every netplay lock: Config::Set runs its callbacks right here,
  // including a JNI call into Kotlin. From this write on, a guest's submission
  // is checked against the new format.
  Config::SetBaseOrCurrent(Config::MAIN_XD_FORMAT, format);
  XDNetplay::RoomTeamCheck check;
  // A watching host's own team and the GBA 2 slot play no part: GBA 1's and GBA 2's staged teams
  // are judged at Start. (A switch to Multi ends the watching, and judges the host's team.)
  const bool watching =
      server->IsXdHostWatching() && format != XDNetplay::FormatRules::FORMAT_MULTI;
  const NetPlay::XdFormatChange change = server->SetXdFormat(
      format,
      [&check, format, watching](const NetPlay::XdSlotView& slot) {
        if (watching)
          return;
        // A departed player's team is reset before any Start reads it: not judged. Multi judges
        // only the host's team here: the seats' teams are staged per player and judged at Start.
        check = XDNetplay::CheckRoomTeams(format,
                                          slot.state != NetPlay::XdSlotState::Orphan &&
                                              format != XDNetplay::FormatRules::FORMAT_MULTI);
      },
      "Format: " + name + ".");
  if (change.busy)
  {
    Config::SetBaseOrCurrent(Config::MAIN_XD_FORMAT, server->GetXdRoomFormat());
    return reply(false, {HOST_WRITE_BUSY});
  }

  const XDNetplay::FormatChangeNotes notes = XDNetplay::DescribeFormatChange(
      format, check, change.slot.state == NetPlay::XdSlotState::Guest, change.slot.owner_name);
  if (!notes.guest_note.empty())
    server->SendXdNote(change.slot.owner_pid, notes.guest_note);
  Config::Save();

  std::vector<std::string> lines{"Format: " + name + "."};
  lines.insert(lines.end(), notes.host_lines.begin(), notes.host_lines.end());
  return reply(true, lines);
}

JNIEXPORT jstring JNICALL
Java_org_dolphinemu_dolphinemu_features_netplay_NetplaySession_nativeSubmitSaveBundle(
    JNIEnv* env, jobject obj, jint jmodel, jboolean jraise)
{
  // XD Netplay "Use my save": submit the party FROM THIS PLAYER'S OWN SAVE --
  // real mon bytes, real trainer identity -- instead of a Showdown paste.
  // Reads the local port-2 save (their imported or team-editor slot), extracts
  // the fixed-size party bundle (UICommon/XDNetplay/PartyBundle.h documents
  // the layout and why the trainer identity must travel with the party), and
  // sends it as a "SaveBundle:" TeamData payload. No Name header is ever sent
  // for a bundle -- the save's real trainer name wins (renaming would split
  // the trainer from the mons' OT copies and make the party disobedient) --
  // but the cosmetic model pick stays meaningful and rides exactly as for a
  // Showdown submission (<= 0 means "no preference"). The host validates the
  // bundle strictly before writing anything.
  //
  // Returns "" on success or a user-displayable reason on failure (the Kotlin
  // side shows it as a local chat line; nothing was sent in that case).
  auto* client = GetClientPointer(env, obj);
  if (!client)
    return ToJString(env, "not connected to a room");

  const std::string save_path = OwnGbaSavePath();
  if (save_path.empty())
    return ToJString(env, "no GBA ROM is configured, so there is no save to read");
  if (!File::Exists(save_path))
  {
    return ToJString(env,
                     "your GBA slot has no save yet -- open the Team Editor or import a save first");
  }

  std::string error;
  const auto save = XDNetplay::LoadSaveFile(save_path, &error);
  if (!save)
    return ToJString(env, error);

  const auto bundle = XDNetplay::PartyBundle::Extract(*save, &error);
  if (!bundle)
    return ToJString(env, error);

  client->SendTeamSubmission(XDNetplay::BuildBundleSubmissionPayload(
      *bundle, jmodel > 0 ? std::optional<int>(jmodel) : std::nullopt, jraise == JNI_TRUE));
  return ToJString(env, "");
}

JNIEXPORT void JNICALL
Java_org_dolphinemu_dolphinemu_features_netplay_NetplaySession_nativeSetHostInputAuthority(
    JNIEnv* env, jobject obj, jboolean enable)
{
  if (auto* server = GetServerPointer(env, obj))
    server->SetHostInputAuthority(static_cast<bool>(enable));
}

JNIEXPORT void JNICALL
Java_org_dolphinemu_dolphinemu_features_netplay_NetplaySession_nativeAdjustClientPadBufferSize(
    JNIEnv* env, jobject obj, jint buffer)
{
  if (auto* client = GetClientPointer(env, obj))
    client->AdjustPadBufferSize(static_cast<u32>(buffer));
}

JNIEXPORT void JNICALL
Java_org_dolphinemu_dolphinemu_features_netplay_NetplaySession_nativeAdjustServerPadBufferSize(
    JNIEnv* env, jobject obj, jint buffer)
{
  // This is the host's own buffer control in the room UI, i.e. a manual edit:
  // it takes the automatic sizer out of the loop so the typed value sticks.
  if (auto* server = GetServerPointer(env, obj))
    server->SetPadBufferSizeManual(static_cast<u32>(buffer));
}

JNIEXPORT void JNICALL
Java_org_dolphinemu_dolphinemu_features_netplay_NetplaySession_nativeSetAutoPadBuffer(
    JNIEnv* env, jobject obj, jboolean enable)
{
  if (auto* server = GetServerPointer(env, obj))
    server->SetAutoPadBufferEnabled(static_cast<bool>(enable));
}

JNIEXPORT jlong JNICALL
Java_org_dolphinemu_dolphinemu_features_netplay_NetplaySession_nativeCreateUICallbacks(
    JNIEnv* env, jobject obj, jobjectArray jgame_files)
{
  std::vector<std::shared_ptr<const UICommon::GameFile>> games;
  const jsize count = env->GetArrayLength(jgame_files);
  games.reserve(count);
  for (jsize i = 0; i < count; i++)
  {
    jobject jgame_file = env->GetObjectArrayElement(jgame_files, i);
    auto* game_ptr = reinterpret_cast<std::shared_ptr<const UICommon::GameFile>*>(
        env->GetLongField(jgame_file, IDCache::GetGameFilePointer()));
    if (game_ptr)
      games.push_back(*game_ptr);
    env->DeleteLocalRef(jgame_file);
  }

  return reinterpret_cast<jlong>(new NetPlay::NetPlayUICallbacks(obj, std::move(games)));
}

JNIEXPORT jlong JNICALL
Java_org_dolphinemu_dolphinemu_features_netplay_NetplaySession_nativeJoin(JNIEnv* env, jobject obj)
{
  auto* ui = GetUICallbacksPointer(env, obj);

  const std::string traversal_host = Config::Get(Config::NETPLAY_TRAVERSAL_SERVER);
  const u16 traversal_port = Config::Get(Config::NETPLAY_TRAVERSAL_PORT);
  const std::string nickname = Config::Get(Config::NETPLAY_NICKNAME);

  std::string host_ip;
  u16 host_port;
  bool is_traversal;

  // When hosting, join our own server on localhost
  if (auto* server = GetServerPointer(env, obj))
  {
    host_ip = "127.0.0.1";
    host_port = server->GetPort();
    is_traversal = false;
  }
  else
  {
    // EXTERNAL join only (a host's self-join of its local server lands in the
    // branch above): boundary heal before connecting, for a killed earlier
    // session's leftovers -- an opponent's team in a socket save, a previous
    // host's saves in the NetPlayTemp copies. On the host path this call
    // would be a disaster, not a no-op: nativeHost has ALREADY swapped
    // imported saves for disposables and stashed them as .netplayorig, and
    // the heal would put the full imports right back into the synced path.
    // (nativeHost's BeginSession also arms the session-active guard, but the
    // branch split keeps this correct on its own.)
    XDNetplay::DisposableSave::HealLeftoverSession();

    const std::string traversal_choice = Config::Get(Config::NETPLAY_TRAVERSAL_CHOICE);
    is_traversal = traversal_choice == "traversal";
    host_ip = is_traversal ? Config::Get(Config::NETPLAY_HOST_CODE) :
                             Config::Get(Config::NETPLAY_ADDRESS);
    host_port = Config::Get(Config::NETPLAY_CONNECT_PORT);
  }

  auto client = std::make_unique<NetPlay::NetPlayClient>(
      host_ip, host_port, ui, nickname,
      NetPlay::NetTraversalConfig{is_traversal, traversal_host, traversal_port});

  if (!client->IsConnected())
    return 0;

  // The room is open from here for a JOINER: mark the netplay session active
  // so boundary heals (launcher, team editor) stand down for its duration --
  // the desktop counterpart is NetPlayDialog::show, which covers both roles.
  // A self-joining host already did this at the end of nativeHost; the
  // OnRoomClosed callback's EndSession is the matching clear for both.
  if (!XDNetplay::BattleCustomizer::IsNetplaySessionActive())
    XDNetplay::BattleCustomizer::BeginSession();

  return reinterpret_cast<jlong>(client.release());
}

JNIEXPORT jlong JNICALL
Java_org_dolphinemu_dolphinemu_features_netplay_NetplaySession_nativeHost(JNIEnv* env, jobject obj)
{
  auto* ui = GetUICallbacksPointer(env, obj);

  const std::string traversal_choice = Config::Get(Config::NETPLAY_TRAVERSAL_CHOICE);
  const bool is_traversal = traversal_choice == "traversal";
  const bool use_upnp = Config::Get(Config::NETPLAY_USE_UPNP);
  const std::string traversal_host = Config::Get(Config::NETPLAY_TRAVERSAL_SERVER);
  const u16 traversal_port = Config::Get(Config::NETPLAY_TRAVERSAL_PORT);
  const u16 traversal_port_alt = Config::Get(Config::NETPLAY_TRAVERSAL_PORT_ALT);

  const u16 host_port = is_traversal ? Config::Get(Config::NETPLAY_LISTEN_PORT) :
                                       Config::Get(Config::NETPLAY_HOST_PORT);

  // The FORMAT check no longer gates hosting: the room always opens, the host
  // sees an advisory line once it is up (nativeHostFormatNote), and Start is
  // where legality is enforced (nativeStartGame).

  // Disposable host saves (mirrors the desktop MainWindow::NetPlayHost hook):
  // if a GBA port holds a user-imported save, swap in a rebuilt save carrying
  // only its party and trainer identity BEFORE the server exists -- netplay
  // syncs the host's GBA socket saves to every client, and a guest can join
  // (and submit a team into port 3) the moment the room is up, so this must
  // precede both. The original returns when the room closes
  // (NetPlayUICallbacks::OnRoomClosed). Refusal -- e.g. a FireRed/LeafGreen
  // import no disposable can be built from -- aborts hosting loudly through
  // the existing connection-error surface rather than silently syncing the
  // complete save file.
  if (std::string swap_error; !XDNetplay::DisposableSave::PrepareForHosting(&swap_error))
  {
    if (ui)
      ui->OnConnectionError("Cannot host: " + swap_error);
    return 0;
  }

  auto server = std::make_unique<NetPlay::NetPlayServer>(
      host_port, use_upnp, ui,
      NetPlay::NetTraversalConfig{is_traversal, traversal_host, traversal_port,
                                  traversal_port_alt});

  if (!server->is_connected)
    return 0;

  const std::string network_mode = Config::Get(Config::NETPLAY_NETWORK_MODE);
  const bool host_input_authority = network_mode == "hostinputauthority" || network_mode == "golf";
  server->SetHostInputAuthority(host_input_authority);
  server->AdjustPadBufferSize(Config::Get(Config::NETPLAY_BUFFER_SIZE));

  // Session-boundary scrub for the cosmetic battle-style feature (mirrors the
  // desktop EnsureGbaConfig hook): remove any "$OrreLink Battle Style" block a
  // crashed session left orphaned in the local GXXE01.ini, and start with a
  // clean guest-model stash for the room this server is about to run.
  XDNetplay::BattleCustomizer::BeginSession();
  s_host_game_is_xd = false;

  return reinterpret_cast<jlong>(server.release());
}

JNIEXPORT void JNICALL
Java_org_dolphinemu_dolphinemu_features_netplay_NetplaySession_nativeChangeGame(JNIEnv* env,
                                                                                jobject obj,
                                                                                jobject jgame_file)
{
  auto* server = GetServerPointer(env, obj);
  if (!server)
    return;

  const auto& game_file = *reinterpret_cast<std::shared_ptr<const UICommon::GameFile>*>(
      env->GetLongField(jgame_file, IDCache::GetGameFilePointer()));

  s_host_game_is_xd = game_file->GetGameID().starts_with("GXXE01");
  server->ChangeGame(game_file->GetSyncIdentifier(), game_file->GetLongName());
}

JNIEXPORT jboolean JNICALL
Java_org_dolphinemu_dolphinemu_features_netplay_NetplaySession_nativeDoAllPlayersHaveGame(
    JNIEnv* env, jobject obj)
{
  if (auto* client = GetClientPointer(env, obj))
    return static_cast<jboolean>(client->DoAllPlayersHaveGame());
  return JNI_TRUE;
}

JNIEXPORT jobjectArray JNICALL
Java_org_dolphinemu_dolphinemu_features_netplay_NetplaySession_nativeStartGame(JNIEnv* env,
                                                                               jobject obj)
{
  // Returns two strings: "1" or "0" (did the start request go out), then a
  // one-line reason when it did not ("" otherwise).
  const auto reply = [env](bool ok, const std::string& line) {
    const std::array<std::string, 2> result{ok ? "1" : "0", line};
    return SpanToJStringArray(env, std::span<const std::string>(result));
  };

  // Waits for a Submit Team or Music & Location write that is still going, and
  // keeps new ones out until RequestStartGame has raised its start flag.
  std::lock_guard lk(s_host_write_mutex);

  auto* server = GetServerPointer(env, obj);
  if (!server)
    return reply(false, HOST_WRITE_NO_ROOM);

  // Picks the opponent and keeps a joiner's TeamData and new joins out until
  // RequestStartGame has returned. Lock order: s_host_write_mutex, then the
  // server's seat mutex.
  NetPlay::NetPlayServer::XdStartFreeze freeze(*server);
  const NetPlay::XdStartClaim& claim = freeze.Claim();
  if (claim.starting)
    return reply(false, HOST_WRITE_BUSY);
  // A 1v1 room whose host watches: two joiners on GBA 1 and GBA 2, staged teams, boot copies
  // (UICommon/XDNetplay/MultiStart.h); the host keeps XD's menus. Still under s_host_write_mutex.
  if (claim.host_watching)
  {
    const XDNetplay::MultiStartOutcome outcome = XDNetplay::PrepareWatchStart(*server, claim);
    for (const auto& [pid, note] : outcome.notes)
      server->SendXdNote(pid, note);
    if (!outcome.refusal.empty())
      return reply(false, outcome.refusal);
    const bool started = server->RequestStartGame();
    if (!started)
      XDNetplay::AbortMultiStart();
    return reply(started, "");
  }
  // A Multi room: four seats, staged teams, boot copies (UICommon/XDNetplay/MultiStart.h), still
  // under s_host_write_mutex. The claim already cleared anything a 1v1 start sets.
  if (claim.multi)
  {
    const XDNetplay::MultiStartOutcome outcome = XDNetplay::PrepareMultiStart(*server, claim);
    for (const auto& [pid, note] : outcome.notes)
      server->SendXdNote(pid, note);
    if (!outcome.refusal.empty())
      return reply(false, outcome.refusal);
    server->SendChatMessage(XDNetplay::MultiStartChatLine());
    const bool started = server->RequestStartGame();
    if (!started)
      XDNetplay::AbortMultiStart();
    return reply(started, "");
  }
  if (claim.opponent == 0)
    return reply(false, "Can't start: no opponent yet.");
  if (claim.slot_busy)
    return reply(false, "Can't start: the last battle is still closing.");
  // The previous game's GBA cores write their saves back as they shut down, which can land after
  // this Start has read and sent them: wait until emulation is fully down (mirrors desktop).
  if (!Core::IsUninitialized(Core::System::GetInstance()))
    return reply(false, "Can't start: the last battle is still closing.");
  // Hardcore mode filters this machine's Action Replay codes, not the synced copy the other
  // player runs, so the two would play different rules.
  if (AchievementManager::GetInstance().IsHardcoreModeActive())
    return reply(false, "Can't start: RetroAchievements hardcore mode is on.");

  // The room's format is what every player was shown; keep the key on it
  // before PrepareForStart reads it (mirrors the desktop OnStart).
  const int room_format = server->GetXdRoomFormat();
  if (Config::Get(Config::MAIN_XD_FORMAT) != room_format)
    Config::SetBaseOrCurrent(Config::MAIN_XD_FORMAT, room_format);
  // The format's legality gate, XD rooms only. The freeze keeps TeamData out,
  // so the slot judged here is the one the start sends. Free/OU: one int
  // compare.
  if (s_host_game_is_xd)
  {
    if (const std::string not_ready = server->XdNotReadyRefusal(); !not_ready.empty())
      return reply(false, not_ready);
    std::string guest_note;
    const std::string refusal = XDNetplay::StartFormatRefusal(
        room_format, XDNetplay::CheckRoomTeams(room_format, /*judge_slot=*/true),
        claim.slot_is_guest, claim.slot_owner_name, &guest_note);
    if (!refusal.empty())
    {
      if (!guest_note.empty())
        server->SendXdNote(claim.opponent, guest_note);
      return reply(false, refusal);
    }
  }

  // Assign the XD GBA-vs-GBA ports before starting. Dolphin's netplay config
  // loader rebuilds every SI channel and every GBA ROM path at boot purely from
  // the session's pad_map + gba_config (NetPlayConfigLoader.cpp:136-208),
  // ignoring each machine's local SIDevice/GBA settings. The Android UI never
  // populated those (grep of Source/Android for SetPadMapping/SetGBAConfig is
  // empty), so without this every channel collapsed to SIDEVICE_NONE and the
  // GBA ROM paths were blanked -- the "config wipe" that made hosted battles
  // fail while solo boot worked. Mirror the desktop "Assign Ports" wiring
  // (NetPlayDialog.cpp:340-341) for our fixed two-player layout:
  //   port 1 (idx0) = host GC controller -> pad_map[0] = host pid, gba off
  //   port 2 (idx1) = host GBA           -> pad_map[1] = host pid, gba on
  //   port 3 (idx2) = opponent's GBA     -> pad_map[2] = opponent pid, gba on
  //   port 4 (idx3) = unused             -> pad_map[3] = 0
  // A slot becomes a GBA iff gba_config[i].enabled && pad_map[i] > 0
  // (NetPlayConfigLoader.cpp:144-147); a mapped-but-not-GBA slot owned by the
  // local player becomes its GC controller, and one owned by a remote player a
  // remote controller. The host is always pid 1 (its loopback client connects
  // first, Client::IsHost() == pid==1). The opponent is whoever the server
  // seated (GetXdOpponentLocked), not a fixed pid: pids are reused, and
  // watchers stay unmapped, as plain spectators. This runs on every start,
  // which also re-applies the mapping after a disconnect/reconnect (which
  // wipes it, and refills the slot as a plain controller, not a GBA).
  constexpr NetPlay::PlayerId HOST_PID = 1;

  NetPlay::PadMappingArray pad_map{};
  pad_map[0] = HOST_PID;
  pad_map[1] = HOST_PID;
  pad_map[2] = claim.opponent;
  pad_map[3] = 0;

  NetPlay::GBAConfigArray gba_config{};
  gba_config[1].enabled = true;
  gba_config[2].enabled = true;

  // Sync the host's two GBA team saves to the guest so both sides emulate
  // identical teams (SyncSaves, default true), and give each player only their
  // own GBA window instead of both (HideRemoteGBAs, default false). Set both
  // explicitly so a stale user config can't break the session.
  Config::SetBaseOrCurrent(Config::NETPLAY_SAVEDATA_LOAD, true);
  Config::SetBaseOrCurrent(Config::NETPLAY_HIDE_REMOTE_GBAS, true);

  // Cheats are off by default. Sync the enabled-code list from host to guest so
  // the HOST'S choice governs both sides: if the host enabled the $XD OU Fixes
  // code (OU format) it carries to the guest; if the host left cheats off, both
  // run clean. Never force cheats on here -- a host/guest mismatch is exactly
  // what desyncs turn 1, so the host is the single source of truth.
  Config::SetBaseOrCurrent(Config::NETPLAY_SYNC_CODES, true);

  // SetGBAConfig(update_rom=true) reads MAIN_GBA_ROM_PATHS[1]/[2] (pointed at
  // the shared Emerald dump by the launcher) to fill each enabled slot's
  // hash/title, which the guest hash-matches against its identical local copy.
  // Order relative to SetPadMapping does not matter (each broadcasts its own
  // packet), but both must precede RequestStartGame.
  server->SetPadMapping(pad_map);
  server->SetGBAConfig(gba_config, /*update_rom=*/true);

  // Rebuild the "$OrreLink Battle Style" cosmetic AR block from the host's
  // launcher selections plus the guest's submitted model, and force cheats on
  // when (and only when) the block is non-empty so it actually loads and
  // ships (mirrors the desktop ApplyStartForcing hook). Must precede
  // RequestStartGame: that is what snapshots MAIN_ENABLE_CHEATS
  // (SetupNetSettings) and re-reads the local GXXE01.ini off disk (SyncCodes).
  // A netplay battle is never a practice battle. Before PrepareForStart reads the saves.
  XDNetplay::PracticeBattle::Cancel();
  XDNetplay::BattleCustomizer::PrepareForStart();
  XDNetplay::BattleCustomizer::BeginLiveStyleForStart();

  return reply(server->RequestStartGame(), "");
}

JNIEXPORT void JNICALL
Java_org_dolphinemu_dolphinemu_features_netplay_NetplaySession_nativeSetWatchOnly(
    JNIEnv* env, jobject obj, jboolean watching)
{
  // XD Netplay: only watch (or play again). Applies from the next Start. The host may watch a 1v1
  // room: two joiners then play GBA 1 and GBA 2.
  if (auto* client = GetClientPointer(env, obj))
    client->SendXdWatch(watching == JNI_TRUE);
}

JNIEXPORT void JNICALL
Java_org_dolphinemu_dolphinemu_features_netplay_NetplaySession_nativeSendReady(JNIEnv* env,
                                                                                jobject obj)
{
  // XD Netplay: this joiner is ready for the next battle (the host's Start waits for it).
  if (auto* client = GetClientPointer(env, obj))
    client->SendXdReady();
}

JNIEXPORT jint JNICALL Java_org_dolphinemu_dolphinemu_features_netplay_NetplaySession_nativeGetPort(
    JNIEnv* env, jobject obj)
{
  if (auto* server = GetServerPointer(env, obj))
    return static_cast<jint>(server->GetPort());
  return 0;
}

JNIEXPORT jstring JNICALL
Java_org_dolphinemu_dolphinemu_features_netplay_NetplaySession_nativeGetExternalIpAddress(
    JNIEnv* env, jobject)
{
  std::string ip = NetPlay::GetExternalIPAddress();
  if (ip.empty())
    return nullptr;
  return ToJString(env, ip);
}

JNIEXPORT void JNICALL
Java_org_dolphinemu_dolphinemu_features_netplay_NetplaySession_nativeReconnectTraversal(JNIEnv*,
                                                                                        jobject)
{
  if (Common::g_TraversalClient)
    Common::g_TraversalClient->ReconnectToServer();
}

JNIEXPORT void JNICALL
Java_org_dolphinemu_dolphinemu_features_netplay_NetplaySession_nativeReleaseUICallbacks(
    JNIEnv*, jobject, jlong pointer)
{
  delete reinterpret_cast<NetPlay::NetPlayUICallbacks*>(pointer);
}

JNIEXPORT void JNICALL
Java_org_dolphinemu_dolphinemu_features_netplay_NetplaySession_nativeReleaseBootSessionData(
    JNIEnv*, jobject, jlong pointer)
{
  delete reinterpret_cast<BootSessionData*>(pointer);
}

JNIEXPORT void JNICALL
Java_org_dolphinemu_dolphinemu_features_netplay_NetplaySession_nativeReleaseClient(JNIEnv*, jobject,
                                                                                   jlong pointer)
{
  // Releasing the client puts the host's own save back (OnRoomClosed). Waiting
  // here lets a host write that is already under way finish first; any later
  // one sees the zeroed client pointer and is refused.
  std::lock_guard lk(s_host_write_mutex);
  delete reinterpret_cast<NetPlay::NetPlayClient*>(pointer);
}

JNIEXPORT void JNICALL
Java_org_dolphinemu_dolphinemu_features_netplay_NetplaySession_nativeReleaseServer(JNIEnv*, jobject,
                                                                                   jlong pointer)
{
  // Never free the server under a host write or a Start that still uses it.
  std::lock_guard lk(s_host_write_mutex);
  delete reinterpret_cast<NetPlay::NetPlayServer*>(pointer);
}

}  // extern "C"
