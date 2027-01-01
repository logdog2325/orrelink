// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <cstdint>

// The offline practice opponent for Orre Colosseum battles: looks one turn ahead over what both
// sides may do and plays a mix of its best lines. Plain C++ without other parts of OrreLink, so
// that every platform can run it. It is only given what a player could know.
namespace XDNetplay::Bot
{
enum class Item : std::uint8_t
{
  None,
  ChoiceBand,
  Leftovers,
  CuresAll,  // Lum Berry
  CuresOne,
  ThickClub,
  TypeBoost,  // item_type
  WhiteHerb,
};
enum class Weather : std::uint8_t
{
  None,
  Rain,
  Sun,
  Sand,
  Hail,
};
enum Status : std::uint8_t
{
  Healthy,
  Burn,
  Paralysis,
  Sleep,
  Poison,
  Toxic,
  Freeze,
};

struct MoveSlot
{
  int id = 0;
  int type = 0;  // of Hidden Power; other moves have their own
  bool usable = false;
};

struct Mon
{
  int species = 0;  // National Dex number; 0 = no such Pokemon
  float hp = 0;
  float max_hp = 1;
  Status status = Healthy;
  int ability = 0;
  Item item = Item::None;
  int item_type = 0;
  std::array<int, 5> stats{};   // Attack, Defense, Sp. Atk, Sp. Def, Speed
  std::array<int, 7> boosts{};  // the same order, then accuracy and evasion
  std::array<MoveSlot, 4> moves{};
  bool substitute = false;
  bool confused = false;
  bool protected_last = false;
  bool just_in = false;
  bool recharging = false;
  bool seeded = false;
  bool trapped = false;
  int perish = 0;  // turns left, 0 = not singing

  // Filled in while looking ahead: the chance of still standing.
  float alive = 1;
};

struct Side
{
  std::array<Mon, 6> mons{};
  std::array<int, 2> active{-1, -1};
  int unseen = 0;  // Pokemon still to come that are not in `mons`
  bool reflect = false;
  bool light_screen = false;
  bool safeguard = false;
};

struct State
{
  std::array<Side, 2> sides;  // the bot's own side first
  Weather weather = Weather::None;
};

struct Action
{
  enum class Kind : std::uint8_t
  {
    Pass,
    Move,
    Switch,
  };
  Kind kind = Kind::Pass;
  int move = 0;    // index into the Pokemon's moves
  int target = 0;  // 0 and 1 = the foe in that slot, 2 = the partner
  int to = 0;      // index into the side's Pokemon
};
using Actions = std::array<Action, 2>;

// Fills in stats, typical moves and an ability for a foe of which only the species is known. Moves
// that are already there stay. max_hp is left alone when it is set.
void FillUnknown(Mon* mon, int level);

// Whether a player picks a target for this move, and whether it is an attack.
bool TakesTarget(int move_id);
bool IsAttack(int move_id);

Actions ChooseMoves(const State& state, std::uint32_t seed);
// For each active slot whether it has to be filled.
Actions ChooseSwitches(const State& state, std::array<bool, 2> needed, std::uint32_t seed);
// The four to bring, the first two as leads.
std::array<int, 4> ChooseTeam(const State& state, std::uint32_t seed);
}  // namespace XDNetplay::Bot
