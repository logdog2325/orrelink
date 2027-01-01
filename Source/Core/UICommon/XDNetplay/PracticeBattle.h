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
// save file of its own and GBA 1 plays on a copy of the player's, both in
// <User>/XDNetplay/Practice/, so none of the player's saves is touched.
// Its name, trainer and team are the MAIN_XD_PRACTICE_* settings; by default a random sample team
// of the format that is set.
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
// Whether a practice or watched battle is set up or running.
bool IsArmed();

// The rules the bot plays a format by: Doubles OU and OU their own, every other value Orre
// Colosseum's.
Bot::Format BotFormat(int format_key_value);
// The party indexes in the order the bot's save gets them. In Doubles OU all six battle and the
// first two of the party lead, so this is the bot's choice of leads; where XD asks whom to bring
// the order of the team stays, and the bot answers over the link.
std::vector<int> PartyOrder(const std::vector<Bot::TeamMon>& team, int format_key_value, u32 seed);

#ifdef HAS_LIBMGBA
// A bot that is about to play, and its save, which is written anew for each battle.
struct BotPlayer
{
  std::string team_name;
  std::vector<Bot::TeamMon> team;  // in the order of the save
  std::string save_path;
};
// Builds the team `wanted` (FindWantedTeam), or a random sample team of the format that is not
// `taken`, and writes it to <User>/XDNetplay/Practice/`file`, a copy of the bundled save
// `template_file`. Nothing with *error for the player when that fails.
std::optional<BotPlayer> MakeBotPlayer(const std::string& wanted, const std::string& taken,
                                       const std::string& trainer_name,
                                       const std::string& template_file, const std::string& file,
                                       u32 seed, std::string* error);
#endif

// For tests.
Bot::TeamMon ToTeamMon(const Gen3Mon& mon, const Gen3Data& data);
// The Showdown text behind the team the player set for the bot: a sample team of the format, else
// one of the player's saved teams. Nothing means a random sample team, as the launchers show it.
std::optional<std::string> FindWantedTeam(const std::string& name, int format_key_value);
}  // namespace PracticeBattle
}  // namespace XDNetplay
