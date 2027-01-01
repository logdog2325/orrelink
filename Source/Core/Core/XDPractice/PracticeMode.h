// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <string>
#include <vector>

#include "Common/CommonTypes.h"
#include "Core/XDPractice/PracticeSession.h"

namespace Core
{
class System;
}

// A practice battle: XD runs offline and the practice bot plays GBA 2 (SI channel 2). Only on
// between Arm() and Disarm(), and never while netplay runs. Everything else in the emulator asks
// IsActive() through the hooks below, which do nothing otherwise.
namespace XDPracticeMode
{
// The GBA that the bot plays.
constexpr int BOT_DEVICE = 2;

// For the boot that follows: the bot's team, in the order of the save it plays with, the species
// the player has with them (GBA numbers), and the bot's save.
void Arm(std::vector<XDNetplay::Bot::TeamMon> team, std::vector<int> foes, std::string save_path,
         u32 seed);
void Disarm();
bool IsArmed();
// Whether this SI channel is the bot's.
bool IsBot(int device);
// The save the bot's GBA plays with.
std::string GetSavePath();

// Once per field, on the CPU thread.
void OnField(Core::System& system);
// A word XD writes to the bot's GBA, and the word XD is about to read from it.
void OnLinkWrite(Core::System& system, const u8* word);
void OnLinkRead(Core::System& system, u8* word);
// The buttons the bot holds (a GCPadStatus button mask).
u16 GetButtons(Core::System& system, bool link_ready);
}  // namespace XDPracticeMode
