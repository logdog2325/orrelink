// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <optional>
#include <string>
#include <vector>

#include "Common/CommonTypes.h"
#include "Core/XDPractice/PracticeSession.h"

namespace XDNetplay
{
class Gen3Data;
struct Gen3Mon;

// "Practice battle" of the launchers: XD offline against the practice bot on GBA 2. The bot has a
// save file of its own (<User>/XDNetplay/Practice/), so neither of the player's saves is touched.
// Its name, trainer and team are the MAIN_XD_PRACTICE_* settings; by default a random sample team.
namespace PracticeBattle
{
constexpr const char* DEFAULT_NAME = "CHOBOT";
constexpr int DEFAULT_MODEL = 0x2A;  // Robo Groudon

// Sets the next boot up as a practice battle: picks the bot's team, writes its save and dresses
// its trainer. Call it right before BattleCustomizer::PrepareForStart, with no game running. false
// with *error for the player when it cannot be done; nothing is armed then.
bool Prepare(std::string* error);
// Any other boot: the bot stays out of it. The end of a practice battle does this by itself.
void Cancel();

// For tests.
Bot::TeamMon ToTeamMon(const Gen3Mon& mon, const Gen3Data& data);
}  // namespace PracticeBattle
}  // namespace XDNetplay
