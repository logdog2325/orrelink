// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <string>
#include <vector>

#include "Common/CommonTypes.h"
#include "Core/XDPractice/PracticeSession.h"

namespace Core
{
class System;
}

// A practice battle: XD runs offline and the practice bot plays GBA 2 (SI channel 2). In a watched
// battle it plays both GBAs. Only on between Arm() or ArmWatched() and Disarm(), and never while
// netplay runs. Everything else in the emulator asks IsActive() or IsBot() through the hooks below,
// which do nothing otherwise.
namespace XDPracticeMode
{
// The GBA that the bot plays, and the player's.
constexpr int BOT_DEVICE = 2;
constexpr int PLAYER_DEVICE = 1;

// For the boot that follows: the bot's team, in the order of the save it plays with, the species
// the player has with them (GBA numbers), the bot's save, the rules the bot plays by, and the save
// of the player's GBA, a copy.
void Arm(std::vector<XDNetplay::Bot::TeamMon> team, std::vector<int> foes, std::string save_path,
         u32 seed, XDNetplay::Bot::Format format = XDNetplay::Bot::Format::OrreColosseum,
         std::string player_save_path = {});
// One of the two bots of a watched battle. Neither is told more of the other than a player sees.
struct Player
{
  std::vector<XDNetplay::Bot::TeamMon> team;
  std::vector<int> foes;
  std::string save_path;
  u32 seed = 0;
  std::string name;  // these two are for the log only
  std::string team_name;
};
// For the boot that follows: GBA 1's player, then GBA 2's. `format_name` is for the log.
void ArmWatched(std::array<Player, 2> players, XDNetplay::Bot::Format format,
                std::string format_name);
void Disarm();
bool IsArmed();
// Whether this is a watched battle, from ArmWatched() to Disarm().
bool IsWatched();
// Whether the GBAs belong to a practice or watched battle: armed, and no netplay.
bool IsActive();
// Whether this SI channel is a bot's.
bool IsBot(int device);
// The save a GBA plays with while IsActive(). None ("") for one that takes no part: the player's
// own files stay out of a practice battle.
std::string GetSavePath(int device);

// Once per field, on the CPU thread.
void OnField(Core::System& system);
// A word XD writes to a bot's GBA, and the word XD is about to read from it.
void OnLinkWrite(Core::System& system, int device, const u8* word);
void OnLinkRead(Core::System& system, int device, u8* word);
// The buttons the bot on this channel holds (a GCPadStatus button mask).
u16 GetButtons(Core::System& system, int device, bool link_ready);

// What a bot weighed for one answer, as text for the log: its best few lines with their scores.
// `taken` = whether XD got the bot's answer and not the GBA's own.
std::string DescribeThought(const XDNetplay::Bot::Thought& thought, const std::string& name,
                            bool taken);
}  // namespace XDPracticeMode
