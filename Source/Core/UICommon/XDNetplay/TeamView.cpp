// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "UICommon/XDNetplay/TeamView.h"

#include <utility>

#include "Common/StringUtil.h"

#include "UICommon/XDNetplay/FormatRules.h"
#include "UICommon/XDNetplay/ShowdownParser.h"

namespace XDNetplay
{
namespace
{
constexpr int SHEDINJA_NAT_DEX = 292;

// Showdown order (hp, atk, def, spa, spd, spe) to the games' (hp, atk, def, speed, spatk, spdef).
constexpr std::array<int, 6> GAME_ORDER{0, 1, 2, 4, 5, 3};

std::array<int, 6> Stats(const ShowdownSet& set, const Gen3Data::Species& species,
                         const Gen3Data::Nature* nature)
{
  std::array<int, 6> stats{};
  for (size_t i = 0; i < stats.size(); ++i)
  {
    const int game = GAME_ORDER[i];
    const int core = (2 * species.base_stats[game] + set.ivs[i] + set.evs[i] / 4) * set.level / 100;
    if (i == 0)
    {
      stats[i] = species.nat_dex == SHEDINJA_NAT_DEX ? 1 : core + set.level + 10;
      continue;
    }
    int percent = 100;
    if (nature && nature->plus != nature->minus)
    {
      if (nature->plus == game - 1)
        percent = 110;
      else if (nature->minus == game - 1)
        percent = 90;
    }
    stats[i] = (core + 5) * percent / 100;
  }
  return stats;
}

// A nature's stat number (0 = atk, 1 = def, 2 = speed, 3 = spatk, 4 = spdef) as a stats index.
int StatIndex(int nature_stat)
{
  constexpr std::array<int, 5> INDEX{1, 2, 5, 3, 4};
  return nature_stat >= 0 && nature_stat < 5 ? INDEX[nature_stat] : -1;
}

// "PSYCHIC" as the data has it, "Psychic" as the screens show it.
std::string TypeLabel(std::string name)
{
  for (size_t i = 1; i < name.size(); ++i)
    name[i] = Common::ToLower(name[i]);
  return name;
}
}  // namespace

TeamView MakeTeamView(const std::string& showdown_text, int format, const Gen3Data& data)
{
  TeamView view;
  const std::vector<ShowdownSet> sets = ShowdownParser::ParseTeam(showdown_text);
  for (const ShowdownSet& set : sets)
  {
    TeamMonView mon;
    mon.name = set.species;
    mon.nickname = set.nickname.value_or("");
    mon.item = set.item.value_or("");
    mon.ability = set.ability.value_or("");
    mon.nature = set.nature.value_or("");
    mon.level = set.level;
    mon.moves = set.moves;
    const Gen3Data::Nature* const nature = data.FindNature(mon.nature);
    if (nature && nature->plus != nature->minus)
    {
      mon.nature_plus = StatIndex(nature->plus);
      mon.nature_minus = StatIndex(nature->minus);
    }
    if (const Gen3Data::Species* const species = data.FindSpecies(set.species))
    {
      mon.species = species->id;
      for (const int type : species->types)
      {
        const auto it = data.GetTypeNames().find(type);
        if (it == data.GetTypeNames().end())
          continue;
        std::string type_name = TypeLabel(it->second);
        if (mon.types.empty() || mon.types.front() != type_name)
          mon.types.push_back(std::move(type_name));
      }
      mon.stats = Stats(set, *species, nature);
    }
    view.mons.push_back(std::move(mon));
  }

  view.has_rules = FormatRules::HasTeamRules(format);
  if (view.has_rules && !sets.empty())
  {
    FormatRules::Verdict verdict = FormatRules::ValidateSets(format, sets, data);
    view.ok = verdict.ok;
    view.reason = std::move(verdict.reason);
  }
  return view;
}
}  // namespace XDNetplay
