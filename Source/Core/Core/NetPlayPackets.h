// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// The connect and StartGame messages, apart from the client and server classes so that both sides
// share one field list and the bytes can be tested (Source/UnitTests/Core/NetPlayCompatTest.cpp).
// Changing any of this means raising NetPlay::COMPAT_ID.

#pragma once

#include <string>

#include "Common/CommonTypes.h"
#include "Core/NetPlayProto.h"

struct GCPadStatus;
namespace sf
{
class Packet;
}

namespace NetPlay
{
// Client -> server, the first message on a connection. It has no message id.
struct ConnectRequest
{
  std::string compat_id;  // COMPAT_ID; releases up to 1.8.4 send their git hash here
  std::string revision;   // the Revision column of the room
  std::string player_name;
  std::string arch;  // LocalCpuArch()
  // For the host's log only, never compared.
  std::string app_version;  // XDNetplay::VERSION
  std::string git_revision;
};
// What this build sends.
ConnectRequest LocalConnectRequest(const std::string& player_name);
void WriteConnectRequest(sf::Packet& packet, const ConnectRequest& request);
// Fields an older build does not send are left empty.
ConnectRequest ReadConnectRequest(sf::Packet& packet);

// Server -> clients: MessageID::StartGame, StartGameInfo's fields and the NetSettings that travel,
// in the order listed in NetPlayPackets.cpp.
struct StartGameInfo
{
  u32 current_game = 0;
  u64 initial_rtc = 0;
};
void WriteStartGame(sf::Packet& packet, const StartGameInfo& info, const NetSettings& settings);
// The message id has been read already. NetSettings that do not travel here are left alone.
void ReadStartGame(sf::Packet& packet, StartGameInfo& info, NetSettings& settings);

// The CPU core this machine runs when the host names host_core. A core this build does not have
// becomes its own recompiler with the XD clock on, and otherwise the Cached Interpreter, the one
// core every platform has.
PowerPC::CPUCore LocalCoreFor(PowerPC::CPUCore host_core, bool xd_clock);

// The inputs hash of the state check: folds one popped pad entry into h (0 starts a new hash).
u32 MixPadEntry(u32 h, int pad_nb, const GCPadStatus& pad, bool gba);
}  // namespace NetPlay
