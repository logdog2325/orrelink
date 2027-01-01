// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <string>
#include <vector>

#include "UICommon/XDNetplay/Gen3Data.h"

namespace XDNetplay
{
// What the team screens show about a team, the same on every platform. For display only: the
// gates that allow or refuse a team in a battle stay in FormatRules and TeamInjector.
struct TeamMonView
{
  int species = 0;  // internal id, 0 when the name is not known
  std::string name;
  std::string nickname;  // empty when there is none
  std::vector<std::string> types;
  std::string item;
  std::string ability;
  std::string nature;
  int nature_plus = -1;  // index into `stats`, -1 for a neutral nature
  int nature_minus = -1;
  int level = 100;
  std::vector<std::string> moves;
  std::array<int, 6> stats{};  // hp, atk, def, spa, spd, spe
};

struct TeamView
{
  std::vector<TeamMonView> mons;
  bool has_rules = false;  // the format checks teams at all
  bool ok = true;
  std::string reason;  // why not, when !ok
};

TeamView MakeTeamView(const std::string& showdown_text, int format, const Gen3Data& data);
}  // namespace XDNetplay
