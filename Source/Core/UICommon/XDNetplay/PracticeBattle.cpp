// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "UICommon/XDNetplay/PracticeBattle.h"

#include <algorithm>
#include <numeric>
#include <random>
#include <utility>

#include <fmt/format.h>

#include "Common/FileUtil.h"
#include "Common/IOFile.h"
#include "Core/Config/MainSettings.h"
#include "Core/Core.h"
#include "Core/System.h"
#include "UICommon/XDNetplay/BattleCustomizer.h"
#include "UICommon/XDNetplay/FormatRules.h"
#include "UICommon/XDNetplay/Gen3Data.h"
#include "UICommon/XDNetplay/Gen3Mon.h"
#include "UICommon/XDNetplay/Gen3Save.h"
#include "UICommon/XDNetplay/MonFactory.h"
#include "UICommon/XDNetplay/SampleTeams.h"
#include "UICommon/XDNetplay/ShowdownParser.h"
#include "UICommon/XDNetplay/TeamInjector.h"

#ifdef HAS_LIBMGBA
#include "Core/HW/GBACore.h"
#include "Core/HW/GBADetectLog.h"
#include "Core/XDPractice/PracticeMode.h"
#endif

namespace XDNetplay::PracticeBattle
{
Bot::TeamMon ToTeamMon(const Gen3Mon& mon, const Gen3Data& data)
{
  Bot::TeamMon out;
  out.species = static_cast<int>(mon.species);
  out.item = static_cast<int>(mon.held_item);
  out.max_hp = static_cast<int>(mon.max_hp);
  out.stats = {static_cast<int>(mon.attack), static_cast<int>(mon.defense),
               static_cast<int>(mon.sp_attack), static_cast<int>(mon.sp_defense),
               static_cast<int>(mon.speed)};
  for (size_t i = 0; i < out.moves.size(); ++i)
    out.moves[i] = static_cast<int>(mon.moves[i]);
  const std::array<u32, 6> ivs = mon.GetIvs();
  for (size_t i = 0; i < out.ivs.size(); ++i)
    out.ivs[i] = static_cast<int>(ivs[i]);
  for (const auto& [key, species] : data.GetSpecies())
  {
    if (species.id != out.species)
      continue;
    out.ability = species.abilities[mon.GetAbilitySlot()];
    if (out.ability == 0)
      out.ability = species.abilities[0];
    break;
  }
  return out;
}

Bot::Format BotFormat(int format_key_value)
{
  switch (format_key_value)
  {
  case FormatRules::FORMAT_DOUBLES_OU:
    return Bot::Format::DoublesOu;
  case FormatRules::FORMAT_OU:
    return Bot::Format::Ou;
  case FormatRules::FORMAT_REALGAM:
  case FormatRules::FORMAT_REALGAM_CLASSIC:
  // Most of the games behind the Realgam numbers were Orre Unlimited.
  case FormatRules::FORMAT_ORRE_UNLIMITED:
  case FormatRules::FORMAT_HOENN_UNLIMITED:
    return Bot::Format::Realgam;
  default:
    return Bot::Format::OrreColosseum;
  }
}

std::vector<int> PartyOrder(const std::vector<Bot::TeamMon>& team, int format_key_value, u32 seed)
{
  const Bot::Format format = BotFormat(format_key_value);
  if (format == Bot::Format::DoublesOu)
    return Bot::Session(team, {}, seed, format).ChooseOrder(seed);
  std::vector<int> order(team.size());
  std::iota(order.begin(), order.end(), 0);
  return order;
}

std::optional<std::string> FindWantedTeam(const std::string& name, int format_key_value)
{
  if (name.empty())
    return std::nullopt;
  if (const SampleTeam* const sample = FindSampleTeam(name, format_key_value))
    return sample->text;
  return LoadSavedTeam(name);
}

#ifdef HAS_LIBMGBA
namespace
{
std::optional<EmeraldSave> ReadSave(const std::string& path)
{
  std::string bytes;
  if (!File::ReadFileToString(path, bytes))
    return std::nullopt;
  return EmeraldSave::Create(std::vector<u8>(bytes.begin(), bytes.end()));
}

// The save GBA 1 would play with outside a practice battle.
std::string PlayerSavePath()
{
  return HW::GBA::Core::GetSavePath(Config::Get(Config::MAIN_GBA_ROM_PATHS[1]), 1);
}

// The species the player brings, as the team preview shows them.
std::vector<int> PlayerSpecies()
{
  const auto save = ReadSave(PlayerSavePath());
  std::vector<int> out;
  if (!save || EmeraldSave::DetectGame(*save) == Gen3Game::FireRedLeafGreen)
    return out;
  if (const auto party = save->ReadParty())
  {
    for (const Gen3Mon& mon : *party)
      out.push_back(static_cast<int>(mon.species));
  }
  return out;
}

struct Candidate
{
  std::string name;
  std::string text;
};

// The team that is wanted, or all sample teams of the format in random order, `taken` last.
std::vector<Candidate> Candidates(const std::string& wanted, const std::string& taken, int format,
                                  std::mt19937& random)
{
  if (auto text = FindWantedTeam(wanted, format))
    return {{wanted, std::move(*text)}};
  std::vector<Candidate> out;
  for (const SampleTeam& sample : GetSampleTeams(format))
    out.push_back({sample.name, sample.text});
  // A format whose own list is missing still gets an opponent.
  if (out.empty())
  {
    for (const SampleTeam& sample : GetSampleTeams(FormatRules::FORMAT_ORRE_COLOSSEUM))
      out.push_back({sample.name, sample.text});
  }
  std::ranges::shuffle(out, random);
  std::ranges::stable_partition(out, [&](const Candidate& team) { return team.name != taken; });
  return out;
}

std::string PracticeFolder()
{
  return File::GetUserPath(D_USER_IDX) + "XDNetplay/Practice/";
}
}  // namespace

std::optional<BotPlayer> MakeBotPlayer(const std::string& wanted, const std::string& taken,
                                       const std::string& trainer_name,
                                       const std::string& template_file, const std::string& file,
                                       u32 seed, std::string* error)
{
  const auto fail = [error](std::string message) {
    if (error)
      *error = std::move(message);
    return std::nullopt;
  };
  std::string problem;
  const auto data = Gen3Data::LoadBundled(&problem);
  if (!data)
    return fail(fmt::format("Game data unavailable ({}).", problem));
  auto save = ReadSave(File::GetSysDirectory() + "XDNetplay/" + template_file);
  if (!save)
    return fail("The bot's save could not be made.");
  if (!save->SetTrainerName(trainer_name, &problem))
    return fail(fmt::format("The bot's name could not be set ({}).", problem));

  std::mt19937 random(seed);
  const int format = Config::Get(Config::MAIN_XD_FORMAT);
  const std::vector<Candidate> candidates = Candidates(wanted, taken, format, random);
  const Candidate* chosen = nullptr;
  std::vector<Gen3Mon> party;
  // First a team that the format allows, else any that can be built.
  for (const bool strict : {true, false})
  {
    for (const Candidate& candidate : candidates)
    {
      const std::vector<ShowdownSet> sets = ShowdownParser::ParseTeam(candidate.text);
      if (strict && FormatRules::HasTeamRules(format) &&
          !FormatRules::ValidateSets(format, sets, *data).ok)
      {
        continue;
      }
      party.clear();
      for (const ShowdownSet& set : sets)
      {
        if (party.size() == EmeraldSave::PARTY_MAX)
          break;
        if (auto mon = MonFactory::Build(set, *data, save->GetTrainerName(), save->GetTrainerId()))
          party.push_back(std::move(*mon));
      }
      if (party.empty())
        continue;
      chosen = &candidate;
      break;
    }
    if (chosen)
      break;
  }
  if (!chosen)
    return fail("No team for the bot could be read.");
  if (FormatRules::FormatFixedLevel(format) == 100)
    MonFactory::RaisePartyToLevel100(party, *data);

  std::vector<Bot::TeamMon> team;
  for (const Gen3Mon& mon : party)
    team.push_back(ToTeamMon(mon, *data));
  // In Doubles OU the bot's leads go to the front of its party.
  const std::vector<int> order = PartyOrder(team, format, random());
  if (order.size() == party.size())
  {
    std::vector<Gen3Mon> ordered_party;
    std::vector<Bot::TeamMon> ordered_team;
    for (const int index : order)
    {
      ordered_party.push_back(std::move(party[static_cast<size_t>(index)]));
      ordered_team.push_back(std::move(team[static_cast<size_t>(index)]));
    }
    party = std::move(ordered_party);
    team = std::move(ordered_team);
  }
  if (!save->WriteParty(party))
    return fail("The bot's team could not be written.");

  const std::string path = PracticeFolder() + file;
  File::CreateFullPath(path);
  const std::vector<u8>& bytes = save->ToBytes();
  File::IOFile out(path, "wb");
  if (!out || !out.WriteBytes(bytes.data(), bytes.size()) || !out.Flush())
    return fail("The bot's save could not be written.");
  return BotPlayer{chosen->name, std::move(team), path};
}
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
    return fail("A game is running. Start a practice battle after it ends.");
  Cancel();

  const std::string wanted_name =
      EmeraldSave::SanitizeTrainerName(Config::Get(Config::MAIN_XD_PRACTICE_NAME));
  const std::string name = wanted_name.empty() ? DEFAULT_NAME : wanted_name;
  std::random_device random;
  auto bot = MakeBotPlayer(Config::Get(Config::MAIN_XD_PRACTICE_TEAM), {}, name, "EMERALD-3.sav",
                           "bot.sav", random(), error);
  if (!bot)
    return false;

  // GBA 1 plays on a copy: nothing that happens in practice reaches the player's save.
  const std::string player_path = PracticeFolder() + "player.sav";
  const std::string original = PlayerSavePath();
  if (File::Exists(player_path) && !File::Delete(player_path))
    return fail("The last practice save could not be removed.");
  if (File::Exists(original) && !File::CopyRegularFile(original, player_path))
    return fail("Your save could not be copied.");

  XDPracticeMode::Arm(std::move(bot->team), PlayerSpecies(), bot->save_path, random(),
                      BotFormat(Config::Get(Config::MAIN_XD_FORMAT)), player_path);
  const int model = Config::Get(Config::MAIN_XD_PRACTICE_MODEL);
  BattleCustomizer::SetGuestModel(model > 0 ? std::optional<int>(model) : std::nullopt);
  GBADetectLog::NoteBoot(fmt::format("practice battle team=\"{}\" name={} model={:#x}",
                                     bot->team_name, name, model));
  return true;
#endif
}

bool IsArmed()
{
#ifdef HAS_LIBMGBA
  return XDPracticeMode::IsActive();
#else
  return false;
#endif
}

void Cancel()
{
#ifdef HAS_LIBMGBA
  if (XDPracticeMode::IsArmed())
    BattleCustomizer::SetGuestModel(std::nullopt);
  XDPracticeMode::Disarm();
  BattleCustomizer::SetStartSelection(std::nullopt);
#endif
}
}  // namespace XDNetplay::PracticeBattle
