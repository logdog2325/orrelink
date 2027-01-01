// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "Core/XDPractice/PracticeBot.h"

// The offline practice opponent for single battles of six against six (OU). It guesses what the
// other player has not shown yet, plays the battle on in its head many times, and picks among its
// good moves the one a person would take. Plain C++ like PracticeBot. It is only given what a
// player could know: whatever the other side has not shown is left at its default.
namespace XDNetplay::Bot::Singles
{
enum class Item : std::uint8_t
{
  Unknown,  // not shown
  None,     // shown to have none, or used up
  Other,    // one that makes no difference here
  ChoiceBand,
  Leftovers,
  LumBerry,
  CuresSleep,
  CuresOther,  // one status that is not sleep: item_type, Poison for Toxic too
  SalacBerry,
  LiechiBerry,
  PetayaBerry,
  GanlonBerry,
  ApicotBerry,
  StarfBerry,
  SitrusBerry,
  WhiteHerb,
  TypeBoost,  // item_type
  ThickClub,
  SoulDew,
  LightBall,
  ShellBell,
  FocusBand,
  QuickClaw,
  BrightPowder,
};

struct MoveSlot
{
  int id = 0;
  int type = -1;       // of Hidden Power, -1 = not known; other moves have their own
  int pp = -1;         // left; -1 = all
  bool usable = true;  // the bot's own active Pokemon: whether the game lets it be chosen now
  bool shown = true;   // used in this battle
  // Hidden Power of the other side: types (1 << type) that do not fit how its hits did.
  std::uint32_t not_types = 0;
};

struct Mon
{
  int species = 0;  // National Dex number; 0 = no such Pokemon, or not seen yet
  float hp = 0;
  float max_hp = 1;  // for the other side any scale will do: only the share counts
  Status status = Healthy;
  int sleep_turns = 0;   // turns already lost to this sleep
  bool resting = false;  // put itself to sleep
  int ability = 0;       // 0 = not known
  Item item = Item::Unknown;
  int item_type = 0;
  std::array<int, 5> stats{};  // Attack, Defense, Sp. Atk, Sp. Def, Speed; 0 = not known
  std::array<MoveSlot, 4> moves{};
  bool been_out = false;
  // What the order of moves told about the Speed of a Pokemon of the other side, without boosts
  // and paralysis; 0 = nothing.
  int speed_at_least = 0;
  int speed_at_most = 0;
  bool no_choice_band = false;  // used two different moves without leaving
  bool no_leftovers = false;    // was hurt at the end of a turn and did not heal
};

// What lasts only as long as the Pokemon stays in.
struct Stay
{
  std::array<int, 7> boosts{};  // in the order of the stats, then accuracy and evasion
  int turns_in = 1;             // 1 = it came in during the turn before, or the battle begins
  float substitute = 0;         // what is left of it, as a share of the Pokemon's full HP
  bool confused = false;
  bool seeded = false;
  bool cursed = false;      // by a Ghost
  bool attracted = false;
  bool flash_fire = false;
  bool held = false;          // Mean Look and the like
  bool cannot_leave = false;  // the bot's own side: the game says so, whatever the reason
  bool recharging = false;
  bool loafing = false;  // Truant takes the next turn
  int drowsy = 0;        // turns until Yawn works
  int charging = 0;      // move in its second turn
  int last_move = 0;
  int guards = 0;         // Protect, Detect or Endure this many times in a row
  int encored = 0;        // move
  int disabled = 0;       // move
  int taunted = 0;        // turns left
  int perish = 0;         // turns left
  int toxic_turns = 0;    // times it has hurt during this stay
  bool new_item = false;  // got its item through Trick and has not used a move since
};

struct Side
{
  std::array<Mon, 6> mons{};
  int active = -1;
  Stay stay;
  int unseen = 0;   // Pokemon still standing that are not in `mons`
  int spikes = 0;   // layers that hurt this side
  int reflect = 0;  // turns left
  int light_screen = 0;
  int safeguard = 0;
  int wish = 0;  // 1 = heals at the end of this turn, 2 = of the next
  int future = 0;  // turns until a Doom Desire or Future Sight hits this side, 1 = this turn
  bool switched_last = false;  // changed Pokemon by choice in the turn before
};

// One of the bot's own choices earlier in the battle. Without these it may repeat itself for ever.
struct Past
{
  int own = 0;  // species that was in on each side
  int foe = 0;
  int move = 0;  // what it did: the number of a move, or
  int to = 0;    // the species it changed to
};

struct State
{
  std::array<Side, 2> sides;  // the bot's own side first
  Weather weather = Weather::None;
  int weather_turns = 0;  // 0 = until something changes it
  int turn = 1;
  bool sleep_clause = true;
  // For ChooseReplacement. After Baton Pass: the other side has not had its move yet.
  bool foe_to_move = false;
  // After a faint: the end of the turn has been played, so this was weather, poison or the like.
  bool turn_over = false;
  std::array<Past, 16> past{};  // the latest choices for a turn, in any order
};

struct Action
{
  enum class Kind : std::uint8_t
  {
    Pass,
    Move,
    Switch,
    Struggle,  // nothing else can be done
  };
  Kind kind = Kind::Pass;
  int move = 0;  // index into the Pokemon's moves
  int to = 0;    // index into the side's Pokemon
};
// One of the things the bot could do and weighed, for a log.
struct Line
{
  Action action;
  float score = 0;   // about how often it won from there, 0 to 1
  float people = 0;  // how likely a person would be to take it
};

// How many times the battle is played on for one choice. Time and memory go up with it, strength
// only a little: a slow machine can do with a third.
constexpr int ROUNDS = 16000;

// PP of a move with three PP Ups.
int MaxPP(int move_id);
// The item of a party by the games' item number.
void SetItem(Mon* mon, int game_item);

// A move or a switch for the turn. The same seed gives the same choice. `rounds`: 0 = ROUNDS.
// `weighed`, when it is given, gets what was chosen from, unless there was only one thing to do; it
// changes nothing else.
Action ChooseMove(const State& state, std::uint32_t seed, int rounds = 0,
                  std::vector<Line>* weighed = nullptr);
// Who comes in after a faint or Baton Pass; Pass when nobody can.
Action ChooseReplacement(const State& state, std::uint32_t seed, bool baton_pass = false,
                         int rounds = 0, std::vector<Line>* weighed = nullptr);
// The party in the order to bring it, the lead first. Only the own side is looked at.
std::array<int, 6> ChooseOrder(const State& state, std::uint32_t seed);
// Only the lead: its place in the own side, -1 when that is empty.
int ChooseLead(const State& state, std::uint32_t seed);
}  // namespace XDNetplay::Bot::Singles
