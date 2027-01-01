// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// The practice opponent in single battles: its choices in made-up positions, and the OU sample
// teams. No game data is used.

#include <algorithm>
#include <array>
#include <cstdint>
#include <initializer_list>
#include <random>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "Common/FileUtil.h"
#include "Core/XDPractice/PracticeSingles.h"
#include "UICommon/XDNetplay/FormatRules.h"
#include "UICommon/XDNetplay/Gen3Data.h"
#include "UICommon/XDNetplay/MonFactory.h"
#include "UICommon/XDNetplay/PracticeBattle.h"
#include "UICommon/XDNetplay/SampleTeams.h"
#include "UICommon/XDNetplay/ShowdownParser.h"

using namespace XDNetplay;
using namespace XDNetplay::Bot::Singles;
namespace Statuses = XDNetplay::Bot;
using Kind = Action::Kind;

#ifndef XDNETPLAY_SYS_DIR
#define XDNETPLAY_SYS_DIR "../../Data/Sys/XDNetplay/"
#endif

namespace
{
// Enough to play on, and quick.
constexpr int FEW = 150;

// By their numbers in the National Dex and in the games.
constexpr int GENGAR = 94, STARMIE = 121, GYARADOS = 130, SNORLAX = 143, ZAPDOS = 145,
              SKARMORY = 227, BLISSEY = 242, TYRANITAR = 248, CELEBI = 251, SWAMPERT = 260,
              METAGROSS = 376, MAGNETON = 82, SALAMENCE = 373, SUICUNE = 245, JOLTEON = 135,
              CHARIZARD = 6, ALAKAZAM = 65, VAPOREON = 134, PORYGON = 137, LANTURN = 171,
              LUDICOLO = 272, ABSOL = 359;
constexpr int SURF = 57, ICE_BEAM = 58, DRILL_PECK = 65, SEISMIC_TOSS = 69, THUNDERBOLT = 85,
              THUNDER_WAVE = 86, EARTHQUAKE = 89, TOXIC = 92, RECOVER = 105, SOFT_BOILED = 135,
              EXPLOSION = 153, ROCK_SLIDE = 157, PROTECT = 182, SPIKES = 191, BATON_PASS = 226,
              RAPID_SPIN = 229, HIDDEN_POWER = 237, CRUNCH = 242, SHADOW_BALL = 247,
              FOCUS_PUNCH = 264, METEOR_MASH = 309, ROAR = 46, BODY_SLAM = 34,
              TACKLE = 33, FLAMETHROWER = 53, PSYCHIC = 94, SPLASH = 150, TRI_ATTACK = 161,
              RETURN = 216, PURSUIT = 228, RAIN_DANCE = 240, TAUNT = 269, HYPER_VOICE = 304;
constexpr int CHERI_BERRY = 133, PECHA_BERRY = 135, RAWST_BERRY = 136, ASPEAR_BERRY = 137;
constexpr int ICE = 14;

Mon Own(int species, std::initializer_list<int> moves, float share = 1)
{
  Mon mon;
  mon.species = species;
  mon.max_hp = 340;
  mon.hp = share * mon.max_hp;
  mon.stats = {250, 240, 250, 240, 230};
  mon.item = Item::Leftovers;
  size_t place = 0;
  for (const int move : moves)
    mon.moves[place++] = {.id = move, .type = move == HIDDEN_POWER ? ICE : -1};
  mon.been_out = true;
  return mon;
}

// Of the other side only what it has shown.
Mon Foe(int species, std::initializer_list<int> shown = {}, float share = 1)
{
  Mon mon;
  mon.species = species;
  mon.hp = share * 100;
  mon.max_hp = 100;
  size_t place = 0;
  for (const int move : shown)
    mon.moves[place++].id = move;
  mon.been_out = true;
  return mon;
}

State Facing(const std::vector<Mon>& own, const std::vector<Mon>& foes)
{
  State state;
  std::copy(own.begin(), own.end(), state.sides[0].mons.begin());
  std::copy(foes.begin(), foes.end(), state.sides[1].mons.begin());
  state.sides[0].active = state.sides[1].active = 0;
  state.sides[0].stay.turns_in = state.sides[1].stay.turns_in = 3;
  state.turn = 10;
  return state;
}

int MoveOf(const State& state, const Action& action)
{
  const Side& own = state.sides[0];
  return action.kind == Kind::Move ? own.mons[own.active].moves[action.move].id : 0;
}

// How often out of `tries` the bot uses a move.
int Count(const State& state, int move, int tries = 12)
{
  int count = 0;
  for (int seed = 1; seed <= tries; ++seed)
    count += MoveOf(state, ChooseMove(state, std::uint32_t(seed))) == move;
  return count;
}

int Bench(const Side& side)
{
  int count = 0;
  for (int i = 0; i < 6; ++i)
    count += i != side.active && side.mons[i].species != 0 && side.mons[i].hp > 0;
  return count;
}

void ExpectLegal(const State& state, const Action& action, bool replacing)
{
  const Side& own = state.sides[0];
  const bool over = std::none_of(state.sides[1].mons.begin(), state.sides[1].mons.end(),
                                 [](const Mon& mon) { return mon.species && mon.hp > 0; }) &&
                    state.sides[1].unseen == 0;
  if (replacing && Bench(own) > 0 && !over)
    EXPECT_EQ(action.kind, Kind::Switch);
  switch (action.kind)
  {
  case Kind::Move:
  {
    ASSERT_FALSE(replacing);
    ASSERT_TRUE(action.move >= 0 && action.move < 4);
    const MoveSlot& slot = own.mons[own.active].moves[action.move];
    EXPECT_NE(slot.id, 0);
    // A move in its second turn goes on whatever the game says about the slots.
    if (!own.stay.charging)
    {
      EXPECT_TRUE(slot.usable);
      EXPECT_NE(slot.pp, 0);
    }
    break;
  }
  case Kind::Switch:
    ASSERT_TRUE(action.to >= 0 && action.to < 6);
    EXPECT_NE(action.to, own.active);
    EXPECT_NE(own.mons[action.to].species, 0);
    EXPECT_GT(own.mons[action.to].hp, 0);
    if (!replacing && own.active >= 0 && own.mons[own.active].hp > 0)
      EXPECT_FALSE(own.stay.cannot_leave);
    break;
  case Kind::Struggle:
    EXPECT_FALSE(replacing);
    break;
  case Kind::Pass:
    EXPECT_TRUE(replacing || over || own.active < 0 || own.mons[own.active].hp <= 0);
    break;
  }
}

// Anything that fits the types, much of it impossible in a battle.
State Strange(std::mt19937* random)
{
  const auto below = [&](int count) { return int((*random)() % std::uint32_t(count)); };
  const auto chance = [&](int percent) { return below(100) < percent; };
  State state;
  state.weather = Statuses::Weather(below(5));
  state.weather_turns = below(6);
  state.turn = 1 + below(300);
  state.sleep_clause = chance(80);
  state.foe_to_move = chance(50);
  state.turn_over = chance(30);
  for (Side& side : state.sides)
  {
    const bool own = &side == &state.sides[0];
    const int size = 1 + below(6);
    for (int i = 0; i < size; ++i)
    {
      Mon& mon = side.mons[size_t(i)];
      mon.species = 1 + below(386);
      mon.max_hp = own ? float(100 + below(400)) : 100;
      mon.hp = chance(25) ? 0 : std::max(1.0f, mon.max_hp * float(1 + below(100)) / 100);
      mon.status = Statuses::Status(below(7));
      mon.sleep_turns = below(5);
      mon.resting = chance(30);
      mon.ability = chance(50) ? below(77) : 0;
      mon.item = Item(below(int(Item::BrightPowder) + 1));
      mon.item_type = below(17);
      if (own)
        mon.stats = {50 + below(400), 50 + below(400), 50 + below(400), 50 + below(400),
                     20 + below(400)};
      for (MoveSlot& slot : mon.moves)
      {
        if (chance(20))
          continue;
        slot.id = 1 + below(354);
        slot.type = chance(50) ? below(17) : -1;
        slot.pp = chance(25) ? 0 : below(40);
        slot.usable = slot.pp > 0 && chance(85);
        slot.shown = chance(50);
        slot.not_types = (*random)() & 0x1FFFF;
      }
      mon.been_out = chance(50);
      mon.speed_at_least = chance(20) ? below(500) : 0;
      mon.speed_at_most = chance(20) ? below(500) : 0;
      mon.no_choice_band = chance(50);
      mon.no_leftovers = chance(50);
    }
    side.active = chance(95) ? below(size) : -1;
    side.unseen = own ? 0 : below(7 - size);
    side.spikes = below(4);
    side.reflect = below(6);
    side.light_screen = below(6);
    side.safeguard = below(6);
    side.wish = below(3);
    side.future = below(4);
    side.switched_last = chance(30);
    Stay& stay = side.stay;
    for (int& boost : stay.boosts)
      boost = chance(70) ? 0 : below(13) - 6;
    stay.turns_in = 1 + below(20);
    stay.substitute = chance(20) ? 0.01f * float(1 + below(25)) : 0;
    for (bool* const flag : {&stay.confused, &stay.seeded, &stay.cursed, &stay.attracted,
                             &stay.flash_fire, &stay.held, &stay.cannot_leave, &stay.recharging,
                             &stay.loafing, &stay.new_item})
    {
      *flag = chance(10);
    }
    stay.drowsy = chance(10) ? 1 + below(2) : 0;
    stay.guards = below(4);
    stay.taunted = chance(10) ? 1 + below(2) : 0;
    stay.perish = chance(10) ? 1 + below(3) : 0;
    stay.toxic_turns = below(16);
    if (side.active < 0)
      continue;
    const auto& moves = side.mons[size_t(side.active)].moves;
    const auto some = [&](int percent) { return chance(percent) ? moves[below(4)].id : 0; };
    stay.last_move = some(70);
    stay.charging = some(5);
    stay.encored = some(8);
    stay.disabled = some(8);
  }
  for (Past& past : state.past)
  {
    past = {below(387), below(387), below(355), below(387)};
    if (chance(50) && state.sides[0].active >= 0 && state.sides[1].active >= 0)
    {
      past.own = state.sides[0].mons[size_t(state.sides[0].active)].species;
      past.foe = state.sides[1].mons[size_t(state.sides[1].active)].species;
    }
  }
  return state;
}
}  // namespace

TEST(PracticeSingles, LegalInStrangePositions)
{
  std::mt19937 random(11);
  for (std::uint32_t seed = 1; seed <= 6000; ++seed)
  {
    SCOPED_TRACE(seed);
    const State state = Strange(&random);
    ExpectLegal(state, ChooseMove(state, seed, FEW), false);
    const bool pass = seed % 4 == 0;
    ExpectLegal(state, ChooseReplacement(state, seed, pass, FEW), true);
    if (testing::Test::HasFailure())
      return;
  }
}

TEST(PracticeSingles, LegalWithTheFullSearch)
{
  std::mt19937 random(12);
  for (std::uint32_t seed = 1; seed <= 100; ++seed)
  {
    SCOPED_TRACE(seed);
    const State state = Strange(&random);
    ExpectLegal(state, ChooseMove(state, seed), false);
  }
}

TEST(PracticeSingles, SameSeedSameChoice)
{
  std::mt19937 random(13);
  for (std::uint32_t seed = 1; seed <= 200; ++seed)
  {
    const State state = Strange(&random);
    const Action a = ChooseMove(state, seed, FEW), b = ChooseMove(state, seed, FEW);
    EXPECT_EQ(a.kind, b.kind);
    EXPECT_EQ(a.move, b.move);
    EXPECT_EQ(a.to, b.to);
  }
}

TEST(PracticeSingles, NothingToChoose)
{
  // No Pokemon at all.
  EXPECT_EQ(ChooseMove({}, 1).kind, Kind::Pass);
  EXPECT_EQ(ChooseReplacement({}, 1).kind, Kind::Pass);
  EXPECT_EQ(ChooseLead({}, 1), -1);

  // No PP left and nobody to change to: Struggle.
  State state = Facing({Own(SNORLAX, {BODY_SLAM, EARTHQUAKE})}, {Foe(SKARMORY)});
  for (MoveSlot& slot : state.sides[0].mons[0].moves)
    slot.pp = 0;
  EXPECT_EQ(ChooseMove(state, 1).kind, Kind::Struggle);
  // Nobody to come in.
  EXPECT_EQ(ChooseReplacement(state, 1).kind, Kind::Pass);

  // Held, with one move the game allows.
  state = Facing({Own(SKARMORY, {DRILL_PECK, SPIKES, TOXIC, ROAR}), Own(BLISSEY, {SOFT_BOILED})},
                 {Foe(MAGNETON)});
  state.sides[0].stay.cannot_leave = true;
  for (const int k : {0, 1, 3})
    state.sides[0].mons[0].moves[size_t(k)].usable = false;
  const Action action = ChooseMove(state, 1);
  EXPECT_EQ(action.kind, Kind::Move);
  EXPECT_EQ(action.move, 2);

  // Both have fainted at once.
  state = Facing({Own(SNORLAX, {BODY_SLAM}, 0), Own(ZAPDOS, {THUNDERBOLT}, 0),
                  Own(SWAMPERT, {EARTHQUAKE})},
                 {Foe(GENGAR, {}, 0), Foe(STARMIE)});
  EXPECT_EQ(ChooseReplacement(state, 1).to, 2);
}

// The game says it may leave, so the Magneton cannot be one that holds it.
TEST(PracticeSingles, LeavesWhenTheGameAllowsIt)
{
  State state = Facing({Own(SKARMORY, {DRILL_PECK, SPIKES, TOXIC, ROAR}, 0.5f),
                        Own(SWAMPERT, {EARTHQUAKE, SURF, ICE_BEAM, PROTECT})},
                       {Foe(MAGNETON, {THUNDERBOLT})});
  int left = 0;
  for (std::uint32_t seed = 1; seed <= 10; ++seed)
    left += ChooseMove(state, seed).kind == Kind::Switch;
  EXPECT_GE(left, 8);
  state.sides[0].stay.cannot_leave = true;
  for (std::uint32_t seed = 1; seed <= 10; ++seed)
    EXPECT_EQ(ChooseMove(state, seed).kind, Kind::Move);
}

TEST(PracticeSingles, TakesTheKnockout)
{
  const State state = Facing({Own(SWAMPERT, {SURF, EARTHQUAKE, TOXIC, PROTECT})},
                             {Foe(TYRANITAR, {ROCK_SLIDE}, 0.2f)});
  EXPECT_EQ(Count(state, TOXIC) + Count(state, PROTECT), 0);
}

TEST(PracticeSingles, KnowsItsHiddenPower)
{
  // Ice hits Salamence four times as hard.
  const State state = Facing({Own(ZAPDOS, {THUNDERBOLT, HIDDEN_POWER, TOXIC, PROTECT})},
                             {Foe(SALAMENCE)});
  EXPECT_GE(Count(state, HIDDEN_POWER), 10);
}

TEST(PracticeSingles, MindsTypes)
{
  // Nothing of the ground hits Skarmory.
  EXPECT_EQ(Count(Facing({Own(METAGROSS, {EARTHQUAKE, METEOR_MASH, ROCK_SLIDE, EXPLOSION})},
                         {Foe(SKARMORY)}),
                  EARTHQUAKE),
            0);
  // No Explosion at a Ghost that is the last one left.
  EXPECT_EQ(Count(Facing({Own(SNORLAX, {SHADOW_BALL, EXPLOSION, BODY_SLAM, EARTHQUAKE})},
                         {Foe(GENGAR)}),
                  EXPLOSION),
            0);
  EXPECT_EQ(Count(Facing({Own(ZAPDOS, {THUNDERBOLT, THUNDER_WAVE, DRILL_PECK, TOXIC})},
                         {Foe(SWAMPERT)}),
                  THUNDER_WAVE),
            0);
}

TEST(PracticeSingles, NoStatusTwice)
{
  State state = Facing({Own(BLISSEY, {SEISMIC_TOSS, TOXIC, SOFT_BOILED, ICE_BEAM})},
                       {Foe(SUICUNE), Foe(SWAMPERT)});
  state.sides[1].mons[0].status = Statuses::Toxic;
  // Now and then it is meant for the one that may come in.
  EXPECT_LE(Count(state, TOXIC), 3);
  state.sides[1].mons[1] = {};
  EXPECT_EQ(Count(state, TOXIC), 0);
}

TEST(PracticeSingles, NoFourthLayer)
{
  State state = Facing({Own(SKARMORY, {SPIKES, DRILL_PECK, ROAR, TOXIC})},
                       {Foe(CELEBI), Foe(SWAMPERT), Foe(TYRANITAR)});
  state.sides[1].spikes = 3;
  EXPECT_EQ(Count(state, SPIKES), 0);
}

TEST(PracticeSingles, Recovers)
{
  const State state = Facing({Own(BLISSEY, {SEISMIC_TOSS, SOFT_BOILED, ICE_BEAM, TOXIC}, 0.25f)},
                             {Foe(ZAPDOS, {THUNDERBOLT}), Foe(CELEBI)});
  EXPECT_GE(Count(state, SOFT_BOILED), 10);
}

// Blissey has thrown Seismic Toss every turn: Focus Punch would be lost again.
TEST(PracticeSingles, NoFocusPunchIntoAnAttack)
{
  State state = Facing({Own(TYRANITAR, {ROCK_SLIDE, EARTHQUAKE, CRUNCH, FOCUS_PUNCH})},
                       {Foe(BLISSEY, {SEISMIC_TOSS})});
  state.sides[0].mons[0].status = Statuses::Paralysis;
  state.sides[1].stay.last_move = SEISMIC_TOSS;
  EXPECT_LE(Count(state, FOCUS_PUNCH), 3);
}

// Spikes come down again after every Rapid Spin; in the end an attack is better.
TEST(PracticeSingles, GivesUpARepeatedMove)
{
  State state = Facing({Own(STARMIE, {RAPID_SPIN, THUNDERBOLT, SURF, RECOVER}),
                        Own(SWAMPERT, {EARTHQUAKE}), Own(SNORLAX, {BODY_SLAM})},
                       {Foe(SKARMORY, {SPIKES, PROTECT}), Foe(BLISSEY), Foe(TYRANITAR)});
  state.sides[0].spikes = 1;
  for (Past& past : state.past)
    past = {STARMIE, SKARMORY, RAPID_SPIN, 0};
  EXPECT_LE(Count(state, RAPID_SPIN), 3);
}

// But an attack that wins is right however often it came before.
TEST(PracticeSingles, RepeatsWhatWins)
{
  State state = Facing({Own(VAPOREON, {SURF, TOXIC, PROTECT})},
                       {Foe(CHARIZARD, {FLAMETHROWER}, 0.25f)});
  for (size_t uses = 1; uses <= state.past.size(); ++uses)
  {
    state.past[uses - 1] = {VAPOREON, CHARIZARD, SURF, 0};
    EXPECT_EQ(Count(state, SURF, 6), 6) << uses;
  }
}

// Lanturn has Volt Absorb or Illuminate. One guess must not take the attack away.
TEST(PracticeSingles, WeighsAllGuessesOfAnAbility)
{
  const State state = Facing({Own(ZAPDOS, {THUNDERBOLT, RAPID_SPIN, PROTECT})},
                             {Foe(LANTURN, {SURF}, 0.5f)});
  EXPECT_EQ(Count(state, THUNDERBOLT, 24), 24);
}

// Pursuit knocks out the one that leaves, and the one chosen with the change comes in.
TEST(PracticeSingles, ChangesPastPursuit)
{
  const State state = Facing({Own(GENGAR, {SPLASH}, 0.05f),
                              Own(METAGROSS, {EARTHQUAKE, ROCK_SLIDE, ICE_BEAM}, 0.7f),
                              Own(SKARMORY, {SPIKES, SPLASH})},
                             {Foe(TYRANITAR, {PURSUIT, TOXIC, TAUNT, ROAR}, 0.5f)});
  int useless = 0;
  for (std::uint32_t seed = 1; seed <= 24; ++seed)
  {
    const Action action = ChooseMove(state, seed);
    useless += action.kind == Kind::Switch && action.to == 2;
  }
  EXPECT_LE(useless, 2);
}

// A Salac Berry is eaten at the end of the turn: behind Protect it comes in time.
TEST(PracticeSingles, WaitsForItsBerry)
{
  State state = Facing({Own(ABSOL, {PROTECT, RETURN, EARTHQUAKE}, 0.24f)},
                       {Foe(ALAKAZAM, {PSYCHIC}, 0.3f)});
  Mon& own = state.sides[0].mons[0];
  own.item = Item::SalacBerry;
  own.stats[4] = 220;
  state.sides[0].stay.turns_in = 1;
  state.sides[1].mons[0].speed_at_least = 250;
  state.sides[1].mons[0].speed_at_most = 300;
  EXPECT_GE(Count(state, PROTECT, 24), 12);
}

// Rain Dance fails while it rains.
TEST(PracticeSingles, NoRainInTheRain)
{
  State state = Facing({Own(LUDICOLO, {RAIN_DANCE, TACKLE}, 0.6f)},
                       {Foe(CHARIZARD, {FLAMETHROWER})});
  state.weather = Statuses::Weather::Rain;
  state.weather_turns = 1;
  EXPECT_LE(Count(state, RAIN_DANCE), 2);
}

TEST(PracticeSingles, KnowsBerriesThatCureOneStatus)
{
  Mon mon;
  for (const auto& [item, status] :
       {std::pair{CHERI_BERRY, Statuses::Paralysis}, std::pair{PECHA_BERRY, Statuses::Poison},
        std::pair{RAWST_BERRY, Statuses::Burn}, std::pair{ASPEAR_BERRY, Statuses::Freeze}})
  {
    SetItem(&mon, item);
    EXPECT_EQ(mon.item, Item::CuresOther);
    EXPECT_EQ(mon.item_type, int(status));
  }
  State state = Facing({Own(ZAPDOS, {THUNDER_WAVE, DRILL_PECK, TOXIC, THUNDERBOLT})},
                       {Foe(JOLTEON), Foe(SNORLAX)});
  EXPECT_GE(Count(state, THUNDER_WAVE, 24), 6);
  SetItem(&state.sides[1].mons[0], CHERI_BERRY);
  EXPECT_EQ(Count(state, THUNDER_WAVE, 24), 0);
}

// Hyper Voice is a little stronger, but Tri Attack may burn, paralyse or freeze.
TEST(PracticeSingles, KnowsTriAttack)
{
  const State state = Facing({Own(PORYGON, {TRI_ATTACK, HYPER_VOICE, RECOVER})}, {Foe(SNORLAX)});
  EXPECT_GE(Count(state, TRI_ATTACK), 9);
}

// Whoever takes the Baton Pass takes the Earthquake too, when the other side still has its move.
TEST(PracticeSingles, PassesToOneThatTakesTheHit)
{
  State state =
      Facing({Own(JOLTEON, {BATON_PASS, THUNDERBOLT}), Own(METAGROSS, {METEOR_MASH}, 0.3f),
              Own(GYARADOS, {EARTHQUAKE})},
             {Foe(SWAMPERT, {EARTHQUAKE}), Foe(BLISSEY)});
  state.foe_to_move = true;
  state.sides[1].stay.last_move = EARTHQUAKE;
  int floats = 0;
  for (std::uint32_t seed = 1; seed <= 10; ++seed)
  {
    const Action action = ChooseReplacement(state, seed, true);
    ExpectLegal(state, action, true);
    floats += action.to == 2;
  }
  EXPECT_GE(floats, 9);
}

// Two teams against each other with made-up results, from the first turn until one side is down:
// every question on the way gets an answer that can be given.
TEST(PracticeSingles, PlaysEverySampleTeam)
{
  std::string json;
  ASSERT_TRUE(File::ReadFileToString(XDNETPLAY_SYS_DIR "gen3data.json", json));
  const auto data = Gen3Data::FromJson(json);
  ASSERT_TRUE(data.has_value());
  const std::vector<SampleTeam> samples =
      LoadSampleTeams(XDNETPLAY_SYS_DIR "SampleTeams/OU/", FormatRules::FORMAT_OU);
  ASSERT_FALSE(samples.empty());
  std::vector<std::array<Mon, 6>> teams;
  for (const SampleTeam& sample : samples)
  {
    SCOPED_TRACE(sample.name);
    const auto sets = ShowdownParser::ParseTeam(sample.text);
    ASSERT_EQ(sets.size(), 6u);
    State state;
    for (size_t i = 0; i < 6; ++i)
    {
      const auto built = MonFactory::Build(sets[i], *data, "CHOBOT", 1);
      ASSERT_TRUE(built.has_value());
      const Bot::TeamMon from = PracticeBattle::ToTeamMon(*built, *data);
      Mon& mon = state.sides[0].mons[i];
      mon.species = Bot::DexNumber(from.species);
      mon.hp = mon.max_hp = float(from.max_hp);
      mon.ability = from.ability;
      SetItem(&mon, from.item);
      mon.stats = from.stats;
      const Bot::Mon known = Bot::OwnMon(from);
      for (size_t k = 0; k < 4; ++k)
        mon.moves[k] = {.id = from.moves[k], .type = known.moves[k].type, .shown = false};
      EXPECT_NE(mon.species, 0);
    }
    const std::array<int, 6> order = ChooseOrder(state, 1);
    EXPECT_EQ(std::set<int>(order.begin(), order.end()).size(), 6u);
    EXPECT_EQ(ChooseLead(state, 1), order[0]);
    std::array<Mon, 6> team;
    for (size_t i = 0; i < 6; ++i)
      team[i] = state.sides[0].mons[size_t(order[i])];
    teams.push_back(team);
  }

  std::mt19937 random(14);
  for (size_t t = 0; t < teams.size(); ++t)
  {
    SCOPED_TRACE(samples[t].name);
    std::array<std::array<Mon, 6>, 2> mons{teams[t], teams[(t + 1) % teams.size()]};
    std::array<int, 2> active{0, 0};
    const auto standing = [&](int side) {
      return std::any_of(mons[side].begin(), mons[side].end(),
                         [](const Mon& mon) { return mon.hp > 0; });
    };
    // What one side knows.
    const auto view = [&](int side, int turn) {
      State state;
      state.turn = turn;
      state.sides[0].mons = mons[side];
      state.sides[0].active = active[side];
      Side& foe = state.sides[1];
      for (int i = 0; i < 6; ++i)
      {
        const Mon& from = mons[1 - side][i];
        foe.unseen += !from.been_out;
        if (!from.been_out)
          continue;
        Mon& mon = foe.mons[i];
        mon.species = from.species;
        mon.max_hp = 100;
        mon.hp = from.hp <= 0 ? 0 : std::max(1.0f, 100 * from.hp / from.max_hp);
        mon.been_out = true;
        size_t place = 0;
        for (const MoveSlot& slot : from.moves)
        {
          if (slot.shown)
            mon.moves[place++].id = slot.id;
        }
      }
      foe.active = active[1 - side];
      return state;
    };
    int turn = 1;
    for (; turn < 300 && standing(0) && standing(1); ++turn)
    {
      for (int side = 0; side < 2; ++side)
        mons[side][active[side]].been_out = true;
      std::array<Action, 2> actions;
      for (int side = 0; side < 2; ++side)
      {
        const State state = view(side, turn);
        actions[side] = ChooseMove(state, random(), FEW);
        ExpectLegal(state, actions[side], false);
        if (HasFailure())
          return;
      }
      for (int side = 0; side < 2; ++side)
      {
        if (actions[side].kind == Kind::Switch)
          active[side] = actions[side].to;
        mons[side][active[side]].been_out = true;
      }
      for (int side = 0; side < 2; ++side)
      {
        Mon& user = mons[side][active[side]];
        Mon& target = mons[1 - side][active[1 - side]];
        if (actions[side].kind != Kind::Move || user.hp <= 0)
          continue;
        MoveSlot& slot = user.moves[actions[side].move];
        slot.shown = true;
        slot.pp = (slot.pp < 0 ? MaxPP(slot.id) : slot.pp) - 1;
        slot.usable = slot.pp > 0;
        target.hp = std::max(0.0f, target.hp - target.max_hp * float(random() % 60) / 100);
      }
      for (int side = 0; side < 2; ++side)
      {
        if (!standing(0) || !standing(1) || mons[side][active[side]].hp > 0)
          continue;
        const State state = view(side, turn);
        const Action action = ChooseReplacement(state, random(), false, FEW);
        ExpectLegal(state, action, true);
        if (HasFailure())
          return;
        active[side] = action.to;
      }
    }
    EXPECT_LT(turn, 300);
  }
}
