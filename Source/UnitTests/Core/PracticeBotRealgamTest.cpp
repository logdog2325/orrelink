// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// The practice opponent in Realgam, and the rules its restricted legendaries need. XD's memory is
// made up here; no game data is used.

#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "Common/FileUtil.h"
#include "Core/XDPractice/PracticeBot.h"
#include "Core/XDPractice/PracticeSession.h"
#include "UICommon/XDNetplay/FormatRules.h"
#include "UICommon/XDNetplay/Gen3Data.h"
#include "UICommon/XDNetplay/MonFactory.h"
#include "UICommon/XDNetplay/PracticeBattle.h"
#include "UICommon/XDNetplay/SampleTeams.h"
#include "UICommon/XDNetplay/ShowdownParser.h"

using namespace XDNetplay;
using namespace XDNetplay::Bot;

#ifndef XDNETPLAY_SYS_DIR
#define XDNETPLAY_SYS_DIR "../../Data/Sys/XDNetplay/"
#endif

namespace
{
// By National Dex number.
constexpr int VAPOREON = 134, SNORLAX = 143, HERACROSS = 214, HOUNDOOM = 229, BLISSEY = 242,
              SHEDINJA = 292, CASTFORM = 351, KYOGRE = 382, GROUDON = 383, RAYQUAZA = 384,
              JIRACHI = 385;
// As the GBA games number them.
constexpr int GBA_KYOGRE = 404, GBA_GROUDON = 405, GBA_SALAMENCE = 397;
constexpr int SURF = 57, THUNDER = 87, RAIN_DANCE = 240, ICE_BEAM = 58, PROTECT = 182,
              TACKLE = 33, PSYCHIC = 94, SOFT_BOILED = 135, REVERSAL = 179, FAKE_OUT = 252,
              BRICK_BREAK = 280, WEATHER_BALL = 311, DOOM_DESIRE = 353;
constexpr int DRIZZLE = 2, WATER_ABSORB = 11, FLASH_FIRE = 18, WONDER_GUARD = 25,
              SERENE_GRACE = 32, DROUGHT = 70, AIR_LOCK = 76;

// Enough of XD's memory for Session::Field().
struct FakeXd
{
  std::map<std::uint32_t, std::uint8_t> bytes;
  static constexpr std::array<std::uint32_t, 4> POSITIONS{0x804A3324, 0x804A3BB8, 0x804AA214,
                                                          0x804AAAA8};

  FakeXd()
  {
    Put16(0x804A1740, 1);
    Put16(0x804A1742, 1);
  }
  void Put16(std::uint32_t at, int value)
  {
    bytes[at] = std::uint8_t(value >> 8);
    bytes[at + 1] = std::uint8_t(value);
  }
  void Put32(std::uint32_t at, std::uint32_t value)
  {
    Put16(at, int(value >> 16));
    Put16(at + 2, int(value & 0xFFFF));
  }
  void Mon(int position, int species, const std::array<int, 4>& moves)
  {
    const std::uint32_t pokemon = 0x80500000 + std::uint32_t(position) * 0x1000;
    Put32(POSITIONS[position] + 4, pokemon);
    Put16(pokemon + 4, species);
    Put16(pokemon + 8, 300);
    bytes[pokemon + 4 + 0x11] = 100;
    for (std::uint32_t i = 0; i < 4; ++i)
    {
      Put16(pokemon + 4 + 0x80 + i * 4, moves[i]);
      bytes[pokemon + 4 + 0x82 + i * 4] = 16;
    }
    for (std::uint32_t i = 0; i < 7; ++i)
      bytes[POSITIONS[position] + 0x7B0 + i] = 6;
  }
  ReadByte Reader() const
  {
    return [this](std::uint32_t at) {
      const auto it = bytes.find(at);
      return it == bytes.end() ? std::uint8_t(0) : it->second;
    };
  }
};

TeamMon OwnKyogre(int speed)
{
  TeamMon mon;
  mon.species = GBA_KYOGRE;
  mon.ability = DRIZZLE;
  mon.max_hp = 341;
  mon.stats = {220, 220, 399, 320, speed};
  mon.moves = {SURF, THUNDER, ICE_BEAM, PROTECT};
  mon.ivs = {31, 31, 31, 31, 31, 31};
  return mon;
}

// XD's question to GBA 2 for its first position, as it goes over the link.
State StateWhenAsked(Session* session, const std::vector<TeamMon>& team, const FakeXd& xd)
{
  std::vector<std::uint8_t> block((9 + 85 * 4 + 6 * 4) * 4, 0);
  const auto half = [&](size_t at, int value) {
    block[at] = std::uint8_t(value);
    block[at + 1] = std::uint8_t(value >> 8);
  };
  block[0] = 0x10;
  block[1] = 0x32;
  block[2] = 0xFF;
  block[3] = 1;
  half(16, team[0].species);
  for (size_t i = 0; i < 4; ++i)
  {
    const size_t at = (9 + 85 * i) * 4;
    half(at, team[i].max_hp);
    for (size_t m = 0; m < 4; ++m)
    {
      half(at + 8 + 2 * m, team[i].moves[m]);
      block[at + 16 + m] = 16;
    }
  }
  std::array<std::uint8_t, 4> word{0, 0, 0, 0x66};
  session->Word(word.data(), xd.Reader());
  for (size_t i = 0; i < block.size(); i += 4)
  {
    std::copy_n(block.begin() + i, 4, word.begin());
    session->Word(word.data(), xd.Reader());
  }
  EXPECT_TRUE(session->IsAsked());
  return session->GetState();
}

std::vector<TeamMon> KyogreTeam(int speed)
{
  std::vector<TeamMon> team;
  for (const int species : {GBA_KYOGRE, 143, 94, 145, 400, 285})
  {
    team.push_back(OwnKyogre(speed));
    team.back().species = species;
    if (species != GBA_KYOGRE)
      team.back().ability = 0;
  }
  return team;
}

Mon Full(int species, int ability, const std::array<int, 4>& moves)
{
  Mon mon;
  mon.species = species;
  mon.ability = ability;
  for (size_t i = 0; i < 4; ++i)
    mon.moves[i] = {moves[i], 0, moves[i] != 0};
  FillUnknown(&mon, 100, Format::Realgam);
  mon.hp = mon.max_hp;
  return mon;
}

// With these moves and no others.
Mon Only(int species, int ability, const std::array<int, 4>& moves)
{
  Mon mon = Full(species, ability, moves);
  for (size_t i = 0; i < 4; ++i)
    mon.moves[i] = {moves[i], 0, moves[i] != 0};
  return mon;
}

bool Knows(const Mon& mon, int move)
{
  return std::ranges::any_of(mon.moves, [&](const MoveSlot& slot) { return slot.id == move; });
}
}  // namespace

TEST(PracticeBotRealgam, HasItsOwnNumbers)
{
  EXPECT_EQ(PracticeBattle::BotFormat(FormatRules::FORMAT_REALGAM), Format::Realgam);
  EXPECT_EQ(PracticeBattle::BotFormat(FormatRules::FORMAT_REALGAM_CLASSIC), Format::Realgam);
  EXPECT_EQ(PracticeBattle::BotFormat(FormatRules::FORMAT_ORRE_COLOSSEUM), Format::OrreColosseum);
  // Four of six, as in Orre Colosseum.
  EXPECT_FALSE(AllSixBattle(Format::Realgam));
}

// What the restricted ones are taken to have when nothing but the species is known.
TEST(PracticeBotRealgam, KnowsTheRestrictedOnes)
{
  for (const auto& [species, ability] : std::map<int, int>{{150, 46},
                                                           {151, 28},
                                                           {249, 46},
                                                           {250, 46},
                                                           {251, 30},
                                                           {KYOGRE, DRIZZLE},
                                                           {GROUDON, DROUGHT},
                                                           {RAYQUAZA, AIR_LOCK},
                                                           {385, 32},
                                                           {386, 46}})
  {
    SCOPED_TRACE(species);
    const Mon mon = Full(species, 0, {});
    EXPECT_EQ(mon.ability, ability);
    for (const MoveSlot& slot : mon.moves)
      EXPECT_NE(slot.id, 0);
    EXPECT_GT(mon.stats[4], 0);
  }
  // What it has shown stays, and is not there twice.
  const Mon kyogre = Full(KYOGRE, 0, {SURF, 0, 0, 0});
  EXPECT_TRUE(Knows(kyogre, SURF));
  EXPECT_TRUE(Knows(kyogre, THUNDER));
  std::set<int> moves;
  for (const MoveSlot& slot : kyogre.moves)
    moves.insert(slot.id);
  EXPECT_EQ(moves.size(), 4u);
}

// Drizzle does not end, whoever dances for rain in it.
TEST(PracticeBotRealgam, RainDanceDoesNotShortenDrizzle)
{
  const std::vector<TeamMon> team = KyogreTeam(200);
  FakeXd xd;
  xd.Mon(0, GBA_SALAMENCE, {RAIN_DANCE, 89, 0, 0});
  xd.Mon(1, 285, {89, 0, 0, 0});
  xd.Mon(2, GBA_KYOGRE, team[0].moves);
  xd.Mon(3, 143, team[1].moves);
  Session session(team, {}, 1, Format::Realgam);
  session.Field(xd.Reader());
  EXPECT_EQ(StateWhenAsked(&session, team, xd).weather, Weather::Rain);
  // The attacker, its move, and one PP less.
  xd.Put32(0x804AF524, FakeXd::POSITIONS[0]);
  xd.Put16(FakeXd::POSITIONS[0] + 0x648 + 4, RAIN_DANCE);
  xd.bytes[0x80500000 + 4 + 0x82] = 15;
  session.Field(xd.Reader());
  for (int turn = 2; turn < 12; ++turn)
  {
    xd.Put16(0x804A1740, turn);
    session.Field(xd.Reader());
  }
  EXPECT_EQ(StateWhenAsked(&session, team, xd).weather, Weather::Rain);
}

// Of two that open the battle the slower one's weather stays, wherever they stand.
TEST(PracticeBotRealgam, TheSlowerLeadsWeatherStays)
{
  for (const int speed : {100, 400})
  {
    SCOPED_TRACE(speed);
    const std::vector<TeamMon> team = KyogreTeam(speed);
    FakeXd xd;
    xd.Mon(0, GBA_GROUDON, {89, 0, 0, 0});
    xd.Mon(1, 285, {89, 0, 0, 0});
    xd.Mon(2, GBA_KYOGRE, team[0].moves);
    xd.Mon(3, 143, team[1].moves);
    Session session(team, {}, 1, Format::Realgam);
    session.Field(xd.Reader());
    const Weather stays = speed == 100 ? Weather::Rain : Weather::Sun;
    EXPECT_EQ(StateWhenAsked(&session, team, xd).weather, stays);
  }
}

// In the sun Surf and Thunder are poor and Ice Beam is not, unless Air Lock is there.
TEST(PracticeBotRealgam, AirLockLiftsTheWeather)
{
  int surf[2] = {};
  for (const bool air_lock : {false, true})
  {
    for (std::uint32_t seed = 0; seed < 20; ++seed)
    {
      State state;
      state.format = Format::Realgam;
      state.weather = Weather::Sun;
      state.sides[0].mons[0] = Full(KYOGRE, DRIZZLE, {SURF, ICE_BEAM, 0, 0});
      state.sides[0].mons[1] = Full(RAYQUAZA, air_lock ? AIR_LOCK : 1, {PROTECT, 89, 0, 0});
      for (size_t i = 0; i < 2; ++i)
      {
        Mon& own = state.sides[0].mons[i];
        own.moves[2] = own.moves[3] = {};
      }
      state.sides[1].mons[0] = Full(SNORLAX, 17, {});
      state.sides[1].mons[1] = Full(BLISSEY, 30, {});
      state.sides[0].active = state.sides[1].active = {0, 1};
      const Actions actions = ChooseMoves(state, seed);
      surf[air_lock] += actions[0].kind == Action::Kind::Move && actions[0].move == 0;
    }
  }
  EXPECT_LT(surf[0], surf[1]);
}

// How often of 20 the first Pokemon takes its first move.
int TakesFirst(State state)
{
  int count = 0;
  for (std::uint32_t seed = 0; seed < 20; ++seed)
  {
    const Actions actions = ChooseMoves(state, seed);
    count += actions[0].kind == Action::Kind::Move && actions[0].move == 0;
  }
  return count;
}
// Next to a partner that does nothing much, against two of the same kind.
State Facing(const Mon& own, int foe, int foe_ability, Weather weather, bool weak = false)
{
  State state;
  state.format = Format::Realgam;
  state.weather = weather;
  state.sides[0].mons = {own, Only(BLISSEY, 30, {SOFT_BOILED, 0, 0, 0})};
  for (size_t i = 0; i < 2; ++i)
  {
    Mon& other = state.sides[1].mons[i];
    other = Full(foe, foe_ability, {});
    if (weak)
      other.hp = 1;
  }
  state.sides[0].active = state.sides[1].active = {0, 1};
  return state;
}

// In rain it is a Water attack, in the sun a Fire one, also for who takes in such attacks. Any
// hit would do here.
TEST(PracticeBotRealgam, WeatherBallIsAbsorbed)
{
  const Mon castform = Only(CASTFORM, 59, {WEATHER_BALL, TACKLE, 0, 0});
  EXPECT_LT(TakesFirst(Facing(castform, VAPOREON, WATER_ABSORB, Weather::Rain, true)), 3);
  EXPECT_LT(TakesFirst(Facing(castform, HOUNDOOM, FLASH_FIRE, Weather::Sun, true)), 3);
  EXPECT_GT(TakesFirst(Facing(castform, VAPOREON, WATER_ABSORB, Weather::Sand, true)), 6);
  EXPECT_GT(TakesFirst(Facing(castform, HOUNDOOM, FLASH_FIRE, Weather::Rain, true)), 6);
}

// Without a type it goes through Wonder Guard, which Psychic does not.
TEST(PracticeBotRealgam, DoomDesireHitsShedinja)
{
  const Mon jirachi = Only(JIRACHI, SERENE_GRACE, {DOOM_DESIRE, PSYCHIC, 0, 0});
  EXPECT_GT(TakesFirst(Facing(jirachi, SHEDINJA, WONDER_GUARD, Weather::None)), 17);
}

// Their power is not in the table, but they are attacks, and strong ones of a weak Pokemon.
TEST(PracticeBotRealgam, ReversalIsAnAttack)
{
  Mon heracross = Only(HERACROSS, 68, {REVERSAL, BRICK_BREAK, 0, 0});
  EXPECT_LT(TakesFirst(Facing(heracross, SNORLAX, 17, Weather::None)), 5);
  heracross.hp = 1;
  EXPECT_GT(TakesFirst(Facing(heracross, SNORLAX, 17, Weather::None)), 10);
}

// A flinch that is certain stays certain. No Pokemon has both, so the Pokemon is made up.
TEST(PracticeBotRealgam, SereneGraceDoesNotPassCertainty)
{
  float scores[2] = {};
  for (const int ability : {0, 1})
  {
    State state;
    state.format = Format::Realgam;
    for (size_t i = 0; i < 2; ++i)
    {
      state.sides[0].mons[i] = Only(BLISSEY, ability ? SERENE_GRACE : 30, {FAKE_OUT, 0, 0, 0});
      state.sides[0].mons[i].just_in = true;
      state.sides[1].mons[i] = Only(SNORLAX, 17, {TACKLE, 0, 0, 0});
    }
    state.sides[0].active = state.sides[1].active = {0, 1};
    std::vector<Line> lines;
    ChooseMoves(state, 1, &lines);
    for (const Line& line : lines)
    {
      if (line.actions[0].kind == Action::Kind::Move && line.actions[0].target == 0 &&
          line.actions[1].kind == Action::Kind::Move && line.actions[1].target == 0)
      {
        scores[ability] = line.score;
      }
    }
  }
  EXPECT_NE(scores[0], 0);
  EXPECT_FLOAT_EQ(scores[0], scores[1]);
}

TEST(PracticeBotRealgam, PlaysEverySampleTeam)
{
  std::string json;
  ASSERT_TRUE(File::ReadFileToString(XDNETPLAY_SYS_DIR "gen3data.json", json));
  const auto data = Gen3Data::FromJson(json);
  ASSERT_TRUE(data.has_value());
  const std::vector<SampleTeam> samples =
      LoadSampleTeams(XDNETPLAY_SYS_DIR "SampleTeams/Realgam/", FormatRules::FORMAT_REALGAM);
  ASSERT_FALSE(samples.empty());
  for (const SampleTeam& sample : samples)
  {
    SCOPED_TRACE(sample.name);
    std::vector<TeamMon> team;
    State state;
    state.format = Format::Realgam;
    for (const ShowdownSet& set : ShowdownParser::ParseTeam(sample.text))
    {
      const auto mon = MonFactory::Build(set, *data, "CHOBOT", 1);
      ASSERT_TRUE(mon.has_value());
      team.push_back(PracticeBattle::ToTeamMon(*mon, *data));
    }
    ASSERT_EQ(team.size(), 6u);
    std::vector<int> foes;
    for (const TeamMon& mon : team)
      foes.push_back(mon.species);
    const std::vector<int> order = Session(team, foes, 1, Format::Realgam).ChooseOrder(1);
    ASSERT_EQ(std::set<int>(order.begin(), order.end()).size(), 6u);
    for (size_t i = 0; i < 4; ++i)
      state.sides[0].mons[i] = OwnMon(team[size_t(order[i])]);
    for (size_t i = 0; i < 2; ++i)
    {
      state.sides[1].mons[i].species = state.sides[0].mons[i].species;
      FillUnknown(&state.sides[1].mons[i], 100, Format::Realgam);
    }
    state.sides[1].unseen = 2;
    state.sides[0].active = state.sides[1].active = {0, 1};
    const Actions actions = ChooseMoves(state, 1);
    for (size_t slot = 0; slot < 2; ++slot)
    {
      const Mon& own = state.sides[0].mons[slot];
      if (actions[slot].kind == Action::Kind::Move)
        EXPECT_TRUE(own.moves[size_t(actions[slot].move)].usable);
      else if (actions[slot].kind == Action::Kind::Switch)
        EXPECT_TRUE(actions[slot].to == 2 || actions[slot].to == 3);
      else
        ADD_FAILURE() << "no choice";
    }
  }
}
