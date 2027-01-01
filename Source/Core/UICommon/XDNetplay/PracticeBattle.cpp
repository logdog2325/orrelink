// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "UICommon/XDNetplay/PracticeBattle.h"

#include <algorithm>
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

// The species the player brings, as the team preview shows them.
std::vector<int> PlayerSpecies()
{
  const std::string rom = Config::Get(Config::MAIN_GBA_ROM_PATHS[1]);
  const auto save = ReadSave(HW::GBA::Core::GetSavePath(rom, 1));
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

// The team the player asked for, or all sample teams in random order.
std::vector<Candidate> Candidates(std::mt19937& random)
{
  const std::string wanted = Config::Get(Config::MAIN_XD_PRACTICE_TEAM);
  if (!wanted.empty())
  {
    if (const SampleTeam* const sample = FindSampleTeam(wanted))
      return {{sample->name, sample->text}};
    if (auto saved = LoadSavedTeam(wanted))
      return {{wanted, std::move(*saved)}};
  }
  std::vector<Candidate> out;
  for (const SampleTeam& sample : GetSampleTeams())
    out.push_back({sample.name, sample.text});
  std::ranges::shuffle(out, random);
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
    return fail("A game is running. Start a practice battle after it ends.");
  Cancel();

  std::string problem;
  const auto data = Gen3Data::LoadBundled(&problem);
  if (!data)
    return fail(fmt::format("Game data unavailable ({}).", problem));
  auto save = ReadSave(File::GetSysDirectory() + "XDNetplay/EMERALD-3.sav");
  if (!save)
    return fail("The bot's save could not be made.");

  const std::string name =
      EmeraldSave::SanitizeTrainerName(Config::Get(Config::MAIN_XD_PRACTICE_NAME));
  if (!save->SetTrainerName(name.empty() ? DEFAULT_NAME : name, &problem))
    return fail(fmt::format("The bot's name could not be set ({}).", problem));

  std::mt19937 random(std::random_device{}());
  const int format = Config::Get(Config::MAIN_XD_FORMAT);
  const std::vector<Candidate> candidates = Candidates(random);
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
  if (!save->WriteParty(party))
    return fail("The bot's team could not be written.");

  const std::string path = File::GetUserPath(D_USER_IDX) + "XDNetplay/Practice/bot.sav";
  File::CreateFullPath(path);
  {
    const std::vector<u8>& bytes = save->ToBytes();
    File::IOFile file(path, "wb");
    if (!file || !file.WriteBytes(bytes.data(), bytes.size()) || !file.Flush())
      return fail("The bot's save could not be written.");
  }

  XDPracticeMode::Arm(std::move(team), PlayerSpecies(), path, random());
  const int model = Config::Get(Config::MAIN_XD_PRACTICE_MODEL);
  BattleCustomizer::SetGuestModel(model > 0 ? std::optional<int>(model) : std::nullopt);
  GBADetectLog::NoteBoot(fmt::format("practice battle team=\"{}\" name={} model={:#x}",
                                     chosen->name, save->GetTrainerName(), model));
  return true;
#endif
}

void Cancel()
{
#ifdef HAS_LIBMGBA
  if (XDPracticeMode::IsArmed())
    BattleCustomizer::SetGuestModel(std::nullopt);
  XDPracticeMode::Disarm();
#endif
}
}  // namespace XDNetplay::PracticeBattle
