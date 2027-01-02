// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "UICommon/XDNetplay/WatchBattle.h"

#include <optional>
#include <random>
#include <utility>
#include <vector>

#include <fmt/format.h>

#include "Core/Config/MainSettings.h"
#include "Core/Core.h"
#include "Core/System.h"
#include "UICommon/XDNetplay/BattleCustomizer.h"
#include "UICommon/XDNetplay/FormatRules.h"
#include "UICommon/XDNetplay/PracticeBattle.h"

#ifdef HAS_LIBMGBA
#include "Core/HW/GBADetectLog.h"
#include "Core/NetPlayProto.h"
#include "Core/XDPractice/PracticeMode.h"
#endif

namespace XDNetplay::WatchBattle
{
#ifdef HAS_LIBMGBA
namespace
{
std::vector<std::string> s_team_names;

// What the bot across the field may know: the six of the team preview, or only their number where
// nothing is shown.
std::vector<int> ShownSpecies(const std::vector<Bot::TeamMon>& team, Bot::Format format)
{
  std::vector<int> out;
  for (const Bot::TeamMon& mon : team)
    out.push_back(Bot::AllSixBattle(format) ? 0 : mon.species);
  return out;
}
}  // namespace
#endif

bool Prepare(std::string* error)
{
  const auto fail = [error](std::string message) {
    if (error)
      *error = std::move(message);
    return false;
  };
#ifndef HAS_LIBMGBA
  return fail("This build has no GBA support.");
#else
  if (!Core::IsUninitialized(Core::System::GetInstance()))
    return fail("A game is running. Watch a battle after it ends.");
  if (BattleCustomizer::IsNetplaySessionActive())
    return fail("A netplay room is open. Close it to watch a battle.");
  PracticeBattle::Cancel();

  // The bots play one against one, and none of Multi's rules are set for that.
  const int format_id = Config::Get(Config::MAIN_XD_FORMAT);
  if (format_id == FormatRules::FORMAT_MULTI)
    return fail("Multi cannot be watched. Pick another format in Battle settings.");
  const Bot::Format format = PracticeBattle::BotFormat(format_id);
  const std::array<std::string, 2> wanted{Config::Get(Config::MAIN_XD_WATCH_TEAM_1),
                                          Config::Get(Config::MAIN_XD_WATCH_TEAM_2)};
  constexpr std::array<const char*, 2> TEMPLATES{"EMERALD-2.sav", "EMERALD-3.sav"};
  constexpr std::array<const char*, 2> FILES{"watch1.sav", "watch2.sav"};
  std::random_device random;
  std::array<PracticeBattle::BotPlayer, 2> bots;
  for (size_t i = 0; i < bots.size(); ++i)
  {
    // A random team is not the other side's.
    auto bot = PracticeBattle::MakeBotPlayer(wanted[i], i == 0 ? wanted[1] : bots[0].team_name,
                                             NAMES[i], TEMPLATES[i], FILES[i], random(), error);
    if (!bot)
      return false;
    bots[i] = std::move(*bot);
  }

  BattleCustomizer::Selection look;
  look.host_model = Config::Get(Config::MAIN_XD_WATCH_MODEL_1);
  look.guest_model_fallback = Config::Get(Config::MAIN_XD_WATCH_MODEL_2);
  look.music = Config::Get(Config::MAIN_XD_WATCH_MUSIC);
  look.venue = Config::Get(Config::MAIN_XD_WATCH_VENUE);
  BattleCustomizer::SetGuestModel(std::nullopt);
  BattleCustomizer::SetStartSelection(look);

  std::array<XDPracticeMode::Player, 2> players;
  for (size_t i = 0; i < bots.size(); ++i)
  {
    players[i].foes = ShownSpecies(bots[1 - i].team, format);
    players[i].save_path = bots[i].save_path;
    players[i].seed = random();
    players[i].name = NAMES[i];
    players[i].team_name = bots[i].team_name;
  }
  for (size_t i = 0; i < bots.size(); ++i)
    players[i].team = std::move(bots[i].team);
  GBADetectLog::NoteBoot(fmt::format(
      "watched battle team1=\"{}\" team2=\"{}\" model1={:#x} model2={:#x} music={} venue={}",
      players[0].team_name, players[1].team_name, look.host_model, look.guest_model_fallback,
      look.music, look.venue));
  s_team_names = {players[0].team_name, players[1].team_name};
  XDPracticeMode::ArmWatched(std::move(players), format,
                             std::string(FormatRules::FormatDisplayName(format_id)));
  return true;
#endif
}

bool IsRunning()
{
#ifdef HAS_LIBMGBA
  return XDPracticeMode::IsWatched() && !NetPlay::IsNetPlayRunning() &&
         !Core::IsUninitialized(Core::System::GetInstance());
#else
  return false;
#endif
}

std::vector<std::string> TeamNames()
{
#ifdef HAS_LIBMGBA
  if (XDPracticeMode::IsWatched())
    return s_team_names;
#endif
  return {};
}

bool End()
{
  if (!IsRunning())
    return false;
  Core::Stop(Core::System::GetInstance());
  return true;
}
}  // namespace XDNetplay::WatchBattle
