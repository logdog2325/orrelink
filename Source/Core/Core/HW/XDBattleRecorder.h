// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <optional>
#include <string>
#include <vector>

#include "Common/CommonTypes.h"

namespace Core
{
class System;
}

// Pokemon XD battle recorder. Once per field it reads XD's battle state and notes what changed:
// moves, HP, faints, switches, status and stat stages. Each finished battle becomes
// GBA/Battle Records/battle_<stamp>_<n>.html (a Showdown-format replay) and .txt (a readable log).
// It only reads emulated memory, so it cannot affect netplay.
namespace XDBattleRecorder
{
struct TeamMember
{
  u16 species = 0;
  u8 level = 0;
  u16 max_hp = 0;
  u16 item = 0;
  std::array<u16, 4> moves{};
  std::string name;
};

// A 1v1 start's two parties, from the GBA saves it boots (side 0 is GBA 1). Each battle record
// lists them at the top, so the whole team is on record even if some never leave the bench.
void SetTeams(std::vector<TeamMember> side1, std::vector<TeamMember> side2);
void ClearTeams();

// A battle that is only watched, a bot on each side: its records say so, with the format and both
// teams' names. They are also saved at each new turn, should the game never get to end it.
struct Watched
{
  std::string format;
  std::array<std::string, 2> team_names;
};
// Until it is taken back with nullopt.
void SetWatched(std::optional<Watched> watched);
// What a bot weighed for an answer in the battle that runs: goes into
// battle_<stamp>_<n>_options.txt next to its record. Only while a battle is watched.
void AddOptions(const std::string& text);

// The score of a watched battle, for a screen next to the game's.
struct ScoreMember
{
  u16 species = 0;
  std::string name;
  int hp = 0;
  int max_hp = 0;
  std::string status;  // "psn", "tox", "par", "brn", "frz", "slp" or none
  bool out = false;    // on the field
};
struct ScoreSide
{
  int left = 0;  // that have not fainted
  // In the team's order; only those brought to the battle, once that is known.
  std::vector<ScoreMember> members;
};
// Both sides of the battle that runs, or of the last one until the next starts. nullopt before the
// first, and when no battle is watched. Any thread.
std::optional<std::array<ScoreSide, 2>> GetScore();

void OnField(Core::System& system);
// A word XD writes to the GBA on SI channel `device`. At each choice XD sends that GBA a block
// listing its side's Pokemon in battle, which says which of the six were brought.
void OnLinkWrite(int device, const u8* word);
// The game is stopping: a battle still open is written as far as it got.
void Finish();
}  // namespace XDBattleRecorder
