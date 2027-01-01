// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// The practice opponent: the bot's choices, and the link words of Pokemon XD it answers. XD's
// memory is made up here; no game data is used.

#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <random>
#include <set>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "Common/Config/Config.h"
#include "Common/FileUtil.h"
#include "Core/Config/MainSettings.h"
#include "Core/XDPractice/PracticeBot.h"
#include "Core/XDPractice/PracticeMode.h"
#include "Core/XDPractice/PracticeSession.h"
#include "UICommon/XDNetplay/FormatRules.h"
#include "UICommon/XDNetplay/Gen3Data.h"
#include "UICommon/XDNetplay/MonFactory.h"
#include "UICommon/XDNetplay/PracticeBattle.h"
#include "UICommon/XDNetplay/SampleTeams.h"
#include "UICommon/XDNetplay/ShowdownParser.h"
#include "UICommon/XDNetplay/WatchBattle.h"

using namespace XDNetplay;
using namespace XDNetplay::Bot;

#ifndef XDNETPLAY_SYS_DIR
#define XDNETPLAY_SYS_DIR "../../Data/Sys/XDNetplay/"
#endif

namespace
{
using Word4 = std::array<std::uint8_t, 4>;

// Four of GBA 2's Pokemon against four of GBA 1's, numbered as the GBA games number them.
constexpr int METAGROSS = 400, ZAPDOS = 145, SWAMPERT = 285, GENGAR = 94, SNORLAX = 143,
              SALAMENCE = 397;

std::vector<TeamMon> Team()
{
  const auto mon = [](int species, int ability, int hp, std::array<int, 4> moves) {
    TeamMon out;
    out.species = species;
    out.ability = ability;
    out.max_hp = hp;
    out.stats = {250, 220, 250, 220, 230};
    out.moves = moves;
    out.ivs = {31, 31, 31, 31, 31, 31};
    return out;
  };
  return {mon(METAGROSS, 29, 360, {309, 89, 153, 182}), mon(ZAPDOS, 46, 320, {85, 237, 182, 86}),
          mon(SWAMPERT, 67, 400, {89, 58, 182, 57}),    mon(GENGAR, 26, 260, {247, 85, 95, 182}),
          mon(SNORLAX, 17, 520, {34, 89, 120, 182}),    mon(SALAMENCE, 22, 330, {332, 89, 157, 182})};
}

// Enough of XD's memory for Field() and Word().
struct FakeXd
{
  std::map<std::uint32_t, std::uint8_t> bytes;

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
  void Mon(int position, int species, int hp, const std::array<int, 4>& moves)
  {
    constexpr std::array<std::uint32_t, 4> POSITIONS{0x804A3324, 0x804A3BB8, 0x804AA214,
                                                     0x804AAAA8};
    const std::uint32_t pokemon = 0x80500000 + std::uint32_t(position) * 0x1000;
    Put32(POSITIONS[position] + 4, pokemon);
    Put16(pokemon + 4, species);
    Put16(pokemon + 8, hp);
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

// The battle of the tests: turn 1, doubles, the first two of `brought` are out.
FakeXd Battle(const std::vector<TeamMon>& team, const std::array<int, 4>& brought)
{
  FakeXd xd;
  xd.Put16(0x804A1740, 1);
  xd.Put16(0x804A1742, 1);
  xd.Mon(0, SALAMENCE, 330, {332, 89, 157, 182});
  xd.Mon(1, SWAMPERT, 400, {89, 58, 182, 57});
  for (int i = 0; i < 2; ++i)
    xd.Mon(2 + i, team[brought[i]].species, team[brought[i]].max_hp, team[brought[i]].moves);
  return xd;
}

// XD's question for one of the bot's two positions, as it goes over the link.
std::vector<Word4> Question(const std::vector<TeamMon>& team, const std::array<int, 4>& brought,
                            const std::array<int, 4>& hp, int slot, bool switching)
{
  std::vector<std::uint8_t> block((9 + 85 * 4 + 6 * 4) * 4, 0);
  const auto half = [&](size_t at, int value) {
    block[at] = std::uint8_t(value);
    block[at + 1] = std::uint8_t(value >> 8);
  };
  block[0] = std::uint8_t(brought[0] | brought[1] << 4);
  block[1] = std::uint8_t(brought[2] | brought[3] << 4);
  block[2] = 0xFF;
  block[3] = std::uint8_t((slot + 1) | (switching ? 0x80 : 0));
  half(16, team[brought[slot]].species);
  for (size_t i = 0; i < 4; ++i)
  {
    const size_t at = (9 + 85 * i) * 4;
    half(at, hp[i]);
    for (size_t m = 0; m < 4; ++m)
    {
      half(at + 8 + 2 * m, team[brought[i]].moves[m]);
      block[at + 16 + m] = 16;
    }
  }
  std::vector<Word4> words{{0, 0, 0, 0x66}};
  for (size_t i = 0; i < block.size(); i += 4)
    words.push_back({block[i], block[i + 1], block[i + 2], block[i + 3]});
  return words;
}

// The same for a battle of all six, which are out in the order of the team.
std::vector<Word4> QuestionOfSix(const std::vector<TeamMon>& team, const std::array<int, 6>& hp,
                                 int slot, bool switching)
{
  std::vector<std::uint8_t> block((9 + 85 * 6 + 6 * 4) * 4, 0);
  const auto half = [&](size_t at, int value) {
    block[at] = std::uint8_t(value);
    block[at + 1] = std::uint8_t(value >> 8);
  };
  block[0] = 0x10;
  block[1] = 0x32;
  block[2] = 0x54;
  block[3] = std::uint8_t((slot + 1) | (switching ? 0x80 : 0));
  half(16, team[slot].species);
  for (size_t i = 0; i < 6; ++i)
  {
    const size_t at = (9 + 85 * i) * 4;
    half(at, hp[i]);
    for (size_t m = 0; m < 4; ++m)
    {
      half(at + 8 + 2 * m, team[i].moves[m]);
      block[at + 16 + m] = 16;
    }
  }
  std::vector<Word4> words{{0, 0, 0, 0x66}};
  for (size_t i = 0; i < block.size(); i += 4)
    words.push_back({block[i], block[i + 1], block[i + 2], block[i + 3]});
  return words;
}

// A question of a single battle with the `hp.size()` first of the team, as they stand.
std::vector<Word4> SinglesQuestion(const std::vector<TeamMon>& team, const std::vector<int>& hp,
                                   bool switching, const std::array<std::uint8_t, 4>& word8 = {})
{
  std::vector<std::uint8_t> block((9 + 85 * hp.size() + 6 * 2) * 4, 0);
  const auto half = [&](size_t at, int value) {
    block[at] = std::uint8_t(value);
    block[at + 1] = std::uint8_t(value >> 8);
  };
  for (size_t i = 0; i < 6; ++i)
    block[i / 2] |= std::uint8_t((i < hp.size() ? i : 0xF) << (i % 2 * 4));
  block[3] = switching ? 0x80 : 0;
  for (size_t i = 0; i < hp.size(); ++i)
    block[4 + i / 2] |= std::uint8_t((hp[i] == 0 ? 1 : i == 0 ? 2 : 0) << (i % 2 * 4));
  block[7] = 2;
  half(16, team[0].species);
  std::copy(word8.begin(), word8.end(), block.begin() + 32);
  for (size_t i = 0; i < hp.size(); ++i)
  {
    const size_t at = (9 + 85 * i) * 4;
    half(at, hp[i]);
    for (size_t m = 0; m < 4; ++m)
    {
      half(at + 8 + 2 * m, team[i].moves[m]);
      block[at + 16 + m] = 16;
    }
  }
  std::vector<Word4> words{{0, 0, 0, 0x66}};
  for (size_t i = 0; i < block.size(); i += 4)
    words.push_back({block[i], block[i + 1], block[i + 2], block[i + 3]});
  return words;
}

// Sends a question; true when the session has understood all of it, at its last word.
bool Send(Session* session, const std::vector<Word4>& words, const ReadByte& read)
{
  for (size_t i = 0; i < words.size(); ++i)
  {
    if (session->Word(words[i].data(), read))
      return i + 1 == words.size();
  }
  return false;
}

State MidBattle(std::uint32_t seed)
{
  const std::vector<TeamMon> team = Team();
  State state;
  constexpr int FOES[] = {248, 242, 121, 145, 260, 376};
  for (size_t i = 0; i < 4; ++i)
  {
    state.sides[0].mons[i] = OwnMon(team[(seed + i) % 6]);
    Mon& foe = state.sides[1].mons[i];
    foe.species = FOES[(seed / 3 + i) % 6];
    foe.max_hp = 300;
    foe.hp = float(300 - int(seed * 37 % 250));
    FillUnknown(&foe, 100);
  }
  state.sides[0].active = state.sides[1].active = {0, 1};
  return state;
}

// A Doubles OU battle: all six of the bot's, some of them hurt or fallen, and of the other side
// the two in front and whoever has shown itself before. The rest of that team is unseen.
State SixBattle(std::uint32_t seed)
{
  const std::vector<TeamMon> team = Team();
  State state;
  state.format = Format::DoublesOu;
  constexpr int FOES[] = {248, 242, 121, 145, 260, 376};
  const size_t seen = 2 + seed % 5;
  for (size_t i = 0; i < 6; ++i)
  {
    Mon& own = state.sides[0].mons[i];
    own = OwnMon(team[(seed + i) % 6]);
    own.hp = i >= 2 && (seed + i) % 4 == 0 ? 0 : own.max_hp * float(1 + (seed * 7 + i) % 4) / 4;
    if (i >= seen)
      continue;
    Mon& foe = state.sides[1].mons[i];
    foe.species = FOES[(seed / 3 + i) % 6];
    foe.max_hp = 300;
    foe.hp = float(300 - int((seed * 37 + i * 61) % 250));
    FillUnknown(&foe, 100, Format::DoublesOu);
  }
  state.sides[1].unseen = int(6 - seen);
  state.sides[0].active = state.sides[1].active = {0, 1};
  return state;
}

int Standing(const State& state, int from)
{
  int count = 0;
  for (int i = from; i < 6; ++i)
    count += state.sides[0].mons[i].hp > 0;
  return count;
}

void ExpectLegal(const State& state, const Actions& actions)
{
  const Side& own = state.sides[0];
  for (int slot = 0; slot < 2; ++slot)
  {
    const Action& action = actions[slot];
    if (action.kind == Action::Kind::Move)
    {
      ASSERT_TRUE(action.move >= 0 && action.move < 4);
      EXPECT_TRUE(own.mons[own.active[slot]].moves[action.move].usable);
      EXPECT_TRUE(action.target >= 0 && action.target <= 2);
    }
    if (action.kind == Action::Kind::Switch)
    {
      ASSERT_TRUE(action.to >= 0 && action.to < 6);
      EXPECT_GT(own.mons[action.to].hp, 0);
      EXPECT_NE(action.to, own.active[0]);
      EXPECT_NE(action.to, own.active[1]);
    }
  }
  if (actions[0].kind == Action::Kind::Switch && actions[1].kind == Action::Kind::Switch)
    EXPECT_NE(actions[0].to, actions[1].to);
}
}  // namespace

TEST(PracticeBot, DexNumbers)
{
  EXPECT_EQ(DexNumber(0), 0);
  EXPECT_EQ(DexNumber(ZAPDOS), 145);
  EXPECT_EQ(DexNumber(251), 251);
  EXPECT_EQ(DexNumber(260), 0);  // unused numbers
  EXPECT_EQ(DexNumber(277), 252);
  EXPECT_EQ(DexNumber(SWAMPERT), 260);
  EXPECT_EQ(DexNumber(METAGROSS), 376);
  EXPECT_EQ(DexNumber(5000), 0);
}

TEST(PracticeBot, LinkWords)
{
  const auto choice = [](Word4 word) { return IsChoice(word.data()); };
  EXPECT_TRUE(choice({0, 0, 1, 0}));
  EXPECT_TRUE(choice({3, 0xF7, 1, 0}));
  EXPECT_TRUE(choice({2, 0, 2, 0}));
  EXPECT_FALSE(choice({0, 0, 0, 0}));
  EXPECT_FALSE(choice({0xAA, 0, 1, 0}));
  EXPECT_FALSE(choice({0, 0, 0, 1}));

  const auto pick = [](Word4 word, int count) { return IsPick(word.data(), count); };
  EXPECT_TRUE(pick({0x20, 0x43, 0xFF, 0}, 4));
  EXPECT_TRUE(pick({0x10, 0xFF, 0xFF, 0}, 2));
  EXPECT_TRUE(pick({0x10, 0x32, 0x54, 0}, 6));
  EXPECT_FALSE(pick({0x20, 0x43, 0xFF, 0}, 3));
  EXPECT_FALSE(pick({0x20, 0x42, 0xFF, 0}, 4));  // the same one twice
  EXPECT_FALSE(pick({0x60, 0x43, 0xFF, 0}, 4));
  EXPECT_FALSE(pick({0, 0, 0, 1}, 1));
}

TEST(PracticeBot, ChoicesAreLegal)
{
  for (std::uint32_t seed = 1; seed <= 40; ++seed)
  {
    SCOPED_TRACE(seed);
    State state = MidBattle(seed);
    ExpectLegal(state, ChooseMoves(state, seed));

    // One has fallen: only its slot is filled, from the bench.
    state.sides[0].mons[0].hp = 0;
    state.sides[0].active[0] = -1;
    const Actions fill = ChooseSwitches(state, {true, false}, seed);
    EXPECT_EQ(fill[0].kind, Action::Kind::Switch);
    EXPECT_NE(fill[1].kind, Action::Kind::Switch);
    ExpectLegal(state, fill);
  }
}

TEST(PracticeBot, SameSeedSameChoice)
{
  const State state = MidBattle(5);
  const Actions a = ChooseMoves(state, 99), b = ChooseMoves(state, 99);
  for (int i = 0; i < 2; ++i)
  {
    EXPECT_EQ(a[i].kind, b[i].kind);
    EXPECT_EQ(a[i].move, b[i].move);
    EXPECT_EQ(a[i].target, b[i].target);
    EXPECT_EQ(a[i].to, b[i].to);
  }
}

TEST(PracticeBot, NothingUsable)
{
  State state = MidBattle(3);
  for (Mon& mon : state.sides[0].mons)
  {
    for (MoveSlot& move : mon.moves)
      move.usable = false;
    mon.trapped = true;
  }
  // Only Struggle is left, which needs no choice: the session leaves that to the GBA.
  for (const Action& action : ChooseMoves(state, 1))
    EXPECT_NE(action.kind, Action::Kind::Switch);
}

TEST(PracticeBot, TakesTheKnockout)
{
  // A weakened Salamence next to an untouched Blissey: Ice Beam on the Salamence.
  State state = MidBattle(1);
  for (Mon& mon : state.sides[0].mons)
    mon = {};
  state.sides[0].mons[0] = OwnMon(Team()[2]);
  state.sides[0].active = {0, -1};
  for (Mon& mon : state.sides[1].mons)
    mon = {};
  for (const auto& [slot, species, hp] : {std::array{0, 242, 650}, std::array{1, 373, 60}})
  {
    Mon& foe = state.sides[1].mons[slot];
    foe.species = species;
    foe.max_hp = foe.hp = float(hp);
    FillUnknown(&foe, 100);
  }
  int hits = 0;
  for (std::uint32_t seed = 0; seed < 20; ++seed)
  {
    const Action action = ChooseMoves(state, seed)[0];
    hits += action.kind == Action::Kind::Move && action.move == 1 && action.target == 1;
  }
  EXPECT_GE(hits, 12);
}

// What the bot answered to these positions before it learnt a second format: its choice of
// moves, whom it sends in for a fallen Pokemon, and the four it brings.
TEST(PracticeBot, OrreColosseumIsUnchanged)
{
  constexpr int SEEDS = 24;
  constexpr int BEFORE[SEEDS][13] = {
      {1, 0, 0, 0, 1, 0, 0, 0, 3, 2, 3, 0, 5},
      {1, 0, 0, 0, 1, 1, 0, 0, 2, 3, 5, 0, 4},
      {2, 0, 0, 3, 1, 0, 0, 0, 3, 0, 3, 2, 4},
      {1, 1, 0, 0, 1, 3, 0, 0, 2, 3, 4, 0, 1},
      {2, 0, 0, 3, 1, 1, 0, 0, 3, 3, 4, 0, 5},
      {1, 1, 0, 0, 1, 2, 0, 0, 2, 3, 4, 0, 2},
      {1, 2, 0, 0, 1, 0, 0, 0, 3, 1, 4, 0, 2},
      {1, 1, 1, 0, 2, 0, 0, 2, 2, 0, 1, 2, 4},
      {1, 0, 0, 0, 1, 0, 0, 0, 3, 2, 4, 0, 1},
      {1, 0, 0, 0, 1, 3, 0, 0, 3, 3, 4, 0, 5},
      {1, 2, 0, 0, 2, 0, 0, 3, 3, 3, 4, 0, 2},
      {2, 0, 0, 3, 1, 0, 1, 0, 2, 1, 4, 0, 3},
      {1, 2, 0, 0, 2, 0, 0, 2, 2, 2, 4, 3, 5},
      {1, 0, 0, 0, 1, 0, 1, 0, 2, 0, 5, 1, 4},
      {1, 3, 0, 0, 1, 1, 0, 0, 2, 0, 1, 3, 4},
      {1, 1, 0, 0, 1, 1, 0, 0, 2, 0, 1, 2, 4},
      {1, 3, 0, 0, 1, 1, 0, 0, 3, 0, 1, 2, 4},
      {1, 1, 0, 0, 1, 0, 0, 0, 2, 2, 3, 0, 4},
      {1, 0, 1, 0, 1, 0, 0, 0, 3, 0, 4, 2, 3},
      {1, 0, 0, 0, 1, 1, 1, 0, 3, 3, 4, 0, 1},
      {2, 0, 0, 3, 1, 0, 0, 0, 3, 3, 4, 0, 1},
      {1, 0, 1, 0, 2, 0, 0, 2, 2, 0, 3, 1, 2},
      {1, 3, 0, 0, 1, 2, 0, 0, 3, 2, 4, 0, 5},
      {1, 2, 0, 0, 1, 2, 0, 0, 2, 2, 4, 3, 5},
  };
  EXPECT_EQ(State{}.format, Format::OrreColosseum);
  const std::vector<TeamMon> team = Team();
  State six;
  constexpr int FOES[] = {248, 242, 121, 145, 260, 376};
  for (size_t i = 0; i < 6; ++i)
  {
    six.sides[0].mons[i] = OwnMon(team[i]);
    six.sides[1].mons[i].species = FOES[i];
    FillUnknown(&six.sides[1].mons[i], 100);
  }
  // Small differences between processors may tip a choice that was close; a changed bot tips many.
  int same_moves = 0, same_switch = 0, same_team = 0;
  for (std::uint32_t seed = 1; seed <= SEEDS; ++seed)
  {
    const int* const before = BEFORE[seed - 1];
    State state = MidBattle(seed);
    const Actions moves = ChooseMoves(state, seed);
    bool same = true;
    for (int i = 0; i < 2; ++i)
    {
      same &= int(moves[i].kind) == before[4 * i] && moves[i].move == before[4 * i + 1] &&
              moves[i].target == before[4 * i + 2] && moves[i].to == before[4 * i + 3];
    }
    same_moves += same;
    state.sides[0].mons[0].hp = 0;
    state.sides[0].active[0] = -1;
    same_switch += ChooseSwitches(state, {true, false}, seed)[0].to == before[8];
    const std::array<int, 4> brought = ChooseTeam(six, seed);
    same_team += std::equal(brought.begin(), brought.end(), before + 9);
  }
  EXPECT_GE(same_moves, SEEDS - 2);
  EXPECT_GE(same_switch, SEEDS - 2);
  EXPECT_GE(same_team, SEEDS - 2);
}

TEST(PracticeBot, DoublesOuChoicesAreLegal)
{
  for (std::uint32_t seed = 1; seed <= 40; ++seed)
  {
    SCOPED_TRACE(seed);
    State state = SixBattle(seed);
    ExpectLegal(state, ChooseMoves(state, seed));

    // One has fallen, with up to four in the back to take its place.
    state.sides[0].mons[0].hp = 0;
    state.sides[0].active[0] = -1;
    const Actions fill = ChooseSwitches(state, {true, false}, seed);
    EXPECT_EQ(fill[0].kind == Action::Kind::Switch, Standing(state, 2) > 0);
    EXPECT_NE(fill[1].kind, Action::Kind::Switch);
    ExpectLegal(state, fill);

    // Both have fallen: two different ones come in, as far as there are any.
    state.sides[0].mons[1].hp = 0;
    state.sides[0].active[1] = -1;
    const Actions both = ChooseSwitches(state, {true, true}, seed);
    const int coming =
        (both[0].kind == Action::Kind::Switch) + (both[1].kind == Action::Kind::Switch);
    EXPECT_EQ(coming, std::min(2, Standing(state, 2)));
    ExpectLegal(state, both);
  }
}

TEST(PracticeBot, DoublesOuLeadsComeFirst)
{
  const std::vector<TeamMon> team = Team();
  std::vector<int> as_it_is(team.size());
  for (size_t i = 0; i < as_it_is.size(); ++i)
    as_it_is[i] = int(i);
  // Where XD asks whom to bring, the party stays as it is.
  EXPECT_EQ(PracticeBattle::PartyOrder(team, FormatRules::FORMAT_ORRE_COLOSSEUM, 3), as_it_is);
  EXPECT_EQ(PracticeBattle::BotFormat(FormatRules::FORMAT_ORRE_COLOSSEUM), Format::OrreColosseum);
  EXPECT_EQ(PracticeBattle::BotFormat(FormatRules::FORMAT_DOUBLES_OU), Format::DoublesOu);
  EXPECT_TRUE(AllSixBattle(Format::DoublesOu));
  EXPECT_FALSE(AllSixBattle(Format::OrreColosseum));

  std::map<std::set<int>, int> leads;
  constexpr int RUNS = 300;
  for (std::uint32_t seed = 0; seed < RUNS; ++seed)
  {
    const std::vector<int> order =
        PracticeBattle::PartyOrder(team, FormatRules::FORMAT_DOUBLES_OU, seed);
    ASSERT_EQ(order.size(), team.size());
    EXPECT_EQ(std::set<int>(order.begin(), order.end()).size(), team.size());
    ++leads[{order[0], order[1]}];
    // The four in the back keep the order of the team.
    EXPECT_TRUE(std::is_sorted(order.begin() + 2, order.end()));
  }
  // Not the same two every time, and not any two either: some pairs are what people lead with.
  EXPECT_GT(leads.size(), 1u);
  int most = 0;
  for (const auto& [pair, count] : leads)
    most = std::max(most, count);
  EXPECT_GE(most, RUNS / 10);

  // A short team is put in order as well.
  const std::vector<TeamMon> three(team.begin(), team.begin() + 3);
  const std::vector<int> short_order =
      PracticeBattle::PartyOrder(three, FormatRules::FORMAT_DOUBLES_OU, 1);
  EXPECT_EQ(std::set<int>(short_order.begin(), short_order.end()), (std::set<int>{0, 1, 2}));
}

// All six battle in the order of the party, so XD asks for moves right away.
TEST(PracticeBot, DoublesOuNeedsNoPick)
{
  const std::vector<TeamMon> team = Team();
  const std::array<int, 6> hp{360, 320, 400, 260, 520, 330};
  const FakeXd xd = Battle(team, {0, 1, 2, 3});
  Session session(team, {}, 11, Format::DoublesOu);
  EXPECT_FALSE(session.IsAsked());
  session.Field(xd.Reader());
  for (int slot = 0; slot < 2; ++slot)
  {
    ASSERT_TRUE(Send(&session, QuestionOfSix(team, hp, slot, false), xd.Reader()));
    EXPECT_TRUE(session.IsAsked());
    session.Think();

    const State& state = session.GetState();
    EXPECT_EQ(state.format, Format::DoublesOu);
    EXPECT_EQ(state.sides[0].active, (std::array<int, 2>{0, 1}));
    for (size_t i = 0; i < 6; ++i)
      EXPECT_EQ(state.sides[0].mons[i].species, DexNumber(team[i].species));
    EXPECT_EQ(state.sides[1].mons[0].species, 373);
    EXPECT_EQ(state.sides[1].mons[1].species, 260);
    EXPECT_EQ(state.sides[1].unseen, 4);

    Word4 word{0, 0, 1, 0};
    EXPECT_TRUE(session.Answer(word.data()));
    EXPECT_TRUE(IsChoice(word.data()));
    if (word[2] == 2)
      EXPECT_TRUE(word[0] >= 2 && word[0] < 6);
    EXPECT_FALSE(session.IsAsked());
  }
  EXPECT_EQ(session.GetAnswered(), 2);
}

TEST(PracticeBot, BringsFourDifferentOnes)
{
  const std::vector<TeamMon> team = Team();
  for (const std::vector<int>& foes :
       {std::vector<int>{}, std::vector<int>{METAGROSS, ZAPDOS, SWAMPERT, GENGAR, SNORLAX, 248}})
  {
    const Session session(team, foes, 1);
    for (std::uint32_t seed = 0; seed < 20; ++seed)
    {
      const std::vector<int> order = session.ChooseOrder(seed);
      ASSERT_EQ(order.size(), team.size());
      EXPECT_EQ(std::set<int>(order.begin(), order.end()).size(), team.size());
    }
  }
}

TEST(PracticeBot, PicksItsTeamOverTheLink)
{
  Session session(Team(), {METAGROSS, ZAPDOS, SWAMPERT, GENGAR, SNORLAX, 248}, 7);
  const ReadByte read = [](std::uint32_t) { return std::uint8_t(0); };
  std::set<std::vector<std::uint8_t>> picks;
  for (int rematch = 0; rematch < 6; ++rematch)
  {
    EXPECT_FALSE(session.IsAsked());
    const Word4 wish{0, 0, 0, 0x77}, count{4, 4, 0, 2};
    EXPECT_FALSE(session.Word(wish.data(), read));
    EXPECT_FALSE(session.Word(count.data(), read));
    EXPECT_TRUE(session.IsAsked());

    // The GBA reports the picks one by one; those words go through as they are.
    for (int i = 0; i < 4; ++i)
    {
      Word4 report{0, 0, 0, 1};
      EXPECT_FALSE(session.Answer(report.data()));
      EXPECT_EQ(report, (Word4{0, 0, 0, 1}));
    }
    Word4 pick{0x10, 0x32, 0xFF, 0};
    EXPECT_TRUE(session.Answer(pick.data()));
    EXPECT_TRUE(IsPick(pick.data(), 4));
    EXPECT_FALSE(session.IsAsked());
    picks.insert({pick.begin(), pick.end()});
  }
  EXPECT_GT(picks.size(), 1u);  // not the same four every time
}

// Plays the GBA's pick screen with what Tap() presses: each press but the lost ones counts.
TEST(PracticeBot, TapsThroughThePickScreen)
{
  for (std::uint32_t run = 0; run < 80; ++run)
  {
    SCOPED_TRACE(run);
    std::mt19937 random(run);
    // All of four, or one to six.
    const bool free = run >= 40;
    const size_t least = free ? 1 : 4, most = free ? 6 : 4;
    const std::uint32_t lose = run % 4;  // of 10 presses
    Session session(Team(), {}, 7);
    const ReadByte read = [](std::uint32_t) { return std::uint8_t(0); };
    const Word4 wish{0, 0, 0, 0x77};
    const Word4 count{std::uint8_t(most), std::uint8_t(least), 0, 2};
    session.Word(wish.data(), read);
    session.Word(count.data(), read);

    int cursor = 0;
    bool menu = false, done = false;
    std::vector<int> picked;
    Key last = Key::None;
    const auto report = [&](std::uint8_t value) {
      Word4 word{0, 0, 0, value};
      session.Answer(word.data());
    };
    for (std::uint64_t now = 0; now < 300000 && !done; now += 50)
    {
      const Key key = session.Tap(now);
      const bool pressed = key != Key::None && key != last;
      last = key;
      if (!pressed || random() % 10 < lose)
        continue;
      if (menu)
      {
        if (key == Key::A)
        {
          const auto it = std::ranges::find(picked, cursor);
          const bool add = it == picked.end();
          if (add)
            picked.push_back(cursor);
          else
            picked.erase(it);
          report(add ? 0x01 : 0xFF);
          if (picked.size() == most)
            cursor = 6;
        }
        if (key == Key::A || key == Key::B)
          menu = false;
      }
      else if (key == Key::Down)
      {
        cursor = (cursor + 1) % 7;
      }
      else if (key == Key::Start)
      {
        cursor = 6;
      }
      else if (key == Key::A)
      {
        if (cursor == 6)
          done = picked.size() >= least;
        else
          menu = true;
      }
      else if (key == Key::B && !picked.empty())
      {
        picked.pop_back();
        report(0xFF);
      }
    }
    EXPECT_TRUE(done);
  }
}

TEST(PracticeBot, AnswersBothPositions)
{
  const std::vector<TeamMon> team = Team();
  const std::array<int, 4> brought{1, 0, 2, 3}, hp{320, 360, 400, 260};
  const FakeXd xd = Battle(team, brought);
  Session session(team, {SALAMENCE, SWAMPERT}, 11);
  session.Field(xd.Reader());

  std::array<Word4, 2> sent;
  for (int slot = 0; slot < 2; ++slot)
  {
    ASSERT_TRUE(Send(&session, Question(team, brought, hp, slot, false), xd.Reader()));
    EXPECT_TRUE(session.IsAsked());
    session.Think();

    const State& state = session.GetState();
    EXPECT_EQ(state.sides[0].active, (std::array<int, 2>{0, 1}));
    EXPECT_EQ(state.sides[0].mons[0].species, 145);
    EXPECT_EQ(state.sides[0].mons[1].species, 376);
    EXPECT_EQ(state.sides[1].mons[0].species, 373);
    EXPECT_EQ(state.sides[1].mons[1].species, 260);
    EXPECT_EQ(state.sides[1].unseen, 2);

    // Held buttons are not an answer.
    Word4 keys{0xAA, 0, 0, 1};
    EXPECT_FALSE(session.Answer(keys.data()));
    sent[slot] = {0, 0, 1, 0};
    EXPECT_TRUE(session.Answer(sent[slot].data()));
    EXPECT_TRUE(IsChoice(sent[slot].data()));
    EXPECT_FALSE(session.IsAsked());
  }
  EXPECT_EQ(session.GetAnswered(), 2);
  if (sent[0][2] == 2 && sent[1][2] == 2)
    EXPECT_NE(sent[0][0], sent[1][0]);
}

TEST(PracticeBot, FillsAFallenPlace)
{
  const std::vector<TeamMon> team = Team();
  const std::array<int, 4> brought{1, 0, 2, 3}, hp{0, 360, 400, 260};
  FakeXd xd = Battle(team, brought);
  xd.Mon(2, team[1].species, 0, team[1].moves);
  Session session(team, {}, 11);
  session.Field(xd.Reader());
  ASSERT_TRUE(Send(&session, Question(team, brought, hp, 0, true), xd.Reader()));
  session.Think();
  Word4 word{2, 0, 2, 0};
  EXPECT_TRUE(session.Answer(word.data()));
  EXPECT_TRUE(word[0] == 2 || word[0] == 3);
  EXPECT_EQ(word[2], 2);
}

TEST(PracticeBot, RepeatedQuestionIsLeftToTheGba)
{
  // XD asks again when it did not take the answer.
  const std::vector<TeamMon> team = Team();
  const std::array<int, 4> brought{1, 0, 2, 3}, hp{320, 360, 400, 260};
  const FakeXd xd = Battle(team, brought);
  Session session(team, {}, 11);
  session.Field(xd.Reader());
  const std::vector<Word4> question = Question(team, brought, hp, 0, false);
  ASSERT_TRUE(Send(&session, question, xd.Reader()));
  session.Think();
  Word4 word{0, 0, 1, 0};
  EXPECT_TRUE(session.Answer(word.data()));
  EXPECT_FALSE(Send(&session, question, xd.Reader()));
  word = {1, 1, 1, 0};
  EXPECT_FALSE(session.Answer(word.data()));
  EXPECT_EQ(word, (Word4{1, 1, 1, 0}));
}

TEST(PracticeBot, StrangeQuestionsAreLeftToTheGba)
{
  const std::vector<TeamMon> team = Team();
  const std::array<int, 4> brought{1, 0, 2, 3}, hp{320, 360, 400, 260};
  const FakeXd xd = Battle(team, brought);
  Session session(team, {}, 11);
  session.Field(xd.Reader());
  // Moves that are on none of its Pokemon, as after Transform.
  std::vector<TeamMon> other = team;
  other[1].moves = {1, 2, 3, 4};
  EXPECT_FALSE(Send(&session, Question(other, brought, hp, 0, false), xd.Reader()));
  // Cut short by the next one.
  std::vector<Word4> cut = Question(team, brought, hp, 0, false);
  cut.resize(50);
  EXPECT_FALSE(Send(&session, cut, xd.Reader()));
  EXPECT_TRUE(Send(&session, Question(team, brought, hp, 0, false), xd.Reader()));
}

TEST(PracticeBot, PlaysEverySampleTeam)
{
  std::string json;
  ASSERT_TRUE(File::ReadFileToString(XDNETPLAY_SYS_DIR "gen3data.json", json));
  const auto data = Gen3Data::FromJson(json);
  ASSERT_TRUE(data.has_value());
  const std::vector<SampleTeam> samples = LoadSampleTeams(XDNETPLAY_SYS_DIR "SampleTeams/");
  ASSERT_FALSE(samples.empty());
  for (const SampleTeam& sample : samples)
  {
    SCOPED_TRACE(sample.name);
    std::vector<TeamMon> team;
    for (const ShowdownSet& set : ShowdownParser::ParseTeam(sample.text))
    {
      const auto mon = MonFactory::Build(set, *data, "CHOBOT", 1);
      ASSERT_TRUE(mon.has_value());
      team.push_back(PracticeBattle::ToTeamMon(*mon, *data));
    }
    ASSERT_EQ(team.size(), 6u);
    for (const TeamMon& mon : team)
    {
      EXPECT_NE(DexNumber(mon.species), 0);
      EXPECT_GE(mon.max_hp, DexNumber(mon.species) == 292 ? 1 : 2);  // Shedinja has 1
      EXPECT_GT(mon.stats[4], 0);
      EXPECT_NE(mon.moves[0], 0);
    }
    EXPECT_EQ(Session(team, {}, 1).ChooseOrder(1).size(), 6u);
  }
}

TEST(PracticeBot, PlaysEveryDoublesOuSampleTeam)
{
  std::string json;
  ASSERT_TRUE(File::ReadFileToString(XDNETPLAY_SYS_DIR "gen3data.json", json));
  const auto data = Gen3Data::FromJson(json);
  ASSERT_TRUE(data.has_value());
  const std::vector<SampleTeam> samples = LoadSampleTeams(
      XDNETPLAY_SYS_DIR "SampleTeams/DoublesOU/", FormatRules::FORMAT_DOUBLES_OU);
  for (const SampleTeam& sample : samples)
  {
    SCOPED_TRACE(sample.name);
    std::vector<TeamMon> team;
    State state;
    state.format = Format::DoublesOu;
    for (const ShowdownSet& set : ShowdownParser::ParseTeam(sample.text))
    {
      const auto mon = MonFactory::Build(set, *data, "CHOBOT", 1);
      ASSERT_TRUE(mon.has_value());
      team.push_back(PracticeBattle::ToTeamMon(*mon, *data));
    }
    ASSERT_EQ(team.size(), 6u);
    const std::vector<int> order =
        PracticeBattle::PartyOrder(team, FormatRules::FORMAT_DOUBLES_OU, 1);
    ASSERT_EQ(std::set<int>(order.begin(), order.end()).size(), 6u);
    // The first turn against its own leads, of which it knows the species alone.
    for (size_t i = 0; i < 6; ++i)
      state.sides[0].mons[i] = OwnMon(team[size_t(order[i])]);
    for (size_t i = 0; i < 2; ++i)
    {
      state.sides[1].mons[i].species = state.sides[0].mons[i].species;
      FillUnknown(&state.sides[1].mons[i], 100, Format::DoublesOu);
    }
    state.sides[1].unseen = 4;
    state.sides[0].active = state.sides[1].active = {0, 1};
    ExpectLegal(state, ChooseMoves(state, 1));
  }
}

// Nobody in front has a move left and one place is free on the bench: the two cannot both leave
// for it, which leaves no pair of choices at all.
TEST(PracticeBot, BothCanOnlyLeaveForTheSamePlace)
{
  for (const Format format : {Format::OrreColosseum, Format::DoublesOu})
  {
    for (const int stuck : {0, 1})
    {
      for (std::uint32_t seed = 1; seed <= 20; ++seed)
      {
        SCOPED_TRACE(seed);
        State state = MidBattle(seed);
        state.format = format;
        Side& side = state.sides[stuck];
        bool bench = false;
        for (int i = 0; i < 6; ++i)
        {
          Mon& mon = side.mons[i];
          if (i == side.active[0] || i == side.active[1])
          {
            ASSERT_GT(mon.hp, 0);
            mon.trapped = false;
            for (MoveSlot& move : mon.moves)
              move.usable = false;
          }
          else if (mon.hp > 0 && mon.species && !bench)
          {
            bench = true;
          }
          else
          {
            mon.hp = 0;
          }
        }
        ASSERT_TRUE(bench);
        const Actions choice = ChooseMoves(state, seed);
        // Its own side stuck: nothing to say, so the session leaves the answer to the GBA.
        if (stuck == 0)
        {
          EXPECT_FALSE(choice[0].kind == Action::Kind::Switch &&
                       choice[1].kind == Action::Kind::Switch);
        }
        else
        {
          ExpectLegal(state, choice);
        }
      }
    }
  }
}

// Two with the same moves, as some sample teams have them: the place in the save tells them apart,
// and where that does not fit the species of the one that is asked about.
TEST(PracticeBot, TellsTwoWithTheSameMovesApart)
{
  std::vector<TeamMon> team = Team();
  team[1].moves = team[3].moves = team[0].moves;
  team[3].item = 200;
  const std::array<int, 4> brought{3, 0, 1, 2}, hp{200, 350, 310, 400};
  const FakeXd xd = Battle(team, brought);
  for (const bool places_fit : {true, false})
  {
    SCOPED_TRACE(places_fit);
    Session session(team, {}, 11);
    session.Field(xd.Reader());
    for (int slot = 0; slot < 2; ++slot)
    {
      std::vector<Word4> question = Question(team, brought, hp, slot, false);
      question[1 + 9][0 + 0] = std::uint8_t(hp[0]);
      question[1 + 9 + 1] = {200, 0, 0, 0};  // its item
      if (!places_fit)
        question[1][0] = 0x22, question[1][1] = 0x22;
      ASSERT_TRUE(Send(&session, question, xd.Reader()));
      session.Think();
      const auto& mons = session.GetState().sides[0].mons;
      EXPECT_EQ(mons[slot].species, DexNumber(team[brought[slot]].species));
      if (places_fit)
      {
        for (size_t i = 0; i < 4; ++i)
          EXPECT_EQ(mons[i].species, DexNumber(team[brought[i]].species));
      }
      std::set<int> species;
      for (size_t i = 0; i < 4; ++i)
        species.insert(mons[i].species);
      EXPECT_EQ(species.size(), 4u);
      Word4 word{0, 0, 1, 0};
      EXPECT_TRUE(session.Answer(word.data()));
      EXPECT_TRUE(IsChoice(word.data()));
    }
    EXPECT_EQ(session.GetAnswered(), 2);
  }
}

// The same with bundled teams that have such pairs, whoever of four is out.
TEST(PracticeBot, KnowsItsOwnInBundledTeams)
{
  std::string json;
  ASSERT_TRUE(File::ReadFileToString(XDNETPLAY_SYS_DIR "gen3data.json", json));
  const auto data = Gen3Data::FromJson(json);
  ASSERT_TRUE(data.has_value());
  const auto check = [&](const char* file, int pairs_expected) {
    SCOPED_TRACE(file);
    std::string text;
    ASSERT_TRUE(File::ReadFileToString(std::string(XDNETPLAY_SYS_DIR "SampleTeams/") + file, text));
    std::vector<TeamMon> team;
    for (const ShowdownSet& set : ShowdownParser::ParseTeam(text))
    {
      const auto mon = MonFactory::Build(set, *data, "BOT", 1);
      ASSERT_TRUE(mon.has_value());
      team.push_back(PracticeBattle::ToTeamMon(*mon, *data));
    }
    ASSERT_EQ(team.size(), 6u);
    int pairs = 0;
    for (int a = 0; a < 6; ++a)
    {
      for (int b = 0; b < 6; ++b)
      {
        if (a == b)
          continue;
        pairs += a < b && team[a].moves == team[b].moves;
        std::array<int, 4> brought{a, b, 0, 0};
        size_t count = 2;
        for (int i = 0; i < 6 && count < 4; ++i)
        {
          if (i != a && i != b)
            brought[count++] = i;
        }
        std::array<int, 4> hp{};
        for (size_t i = 0; i < 4; ++i)
          hp[i] = team[brought[i]].max_hp;
        const FakeXd xd = Battle(team, brought);
        Session session(team, {}, 11);
        session.Field(xd.Reader());
        for (int slot = 0; slot < 2; ++slot)
        {
          ASSERT_TRUE(Send(&session, Question(team, brought, hp, slot, false), xd.Reader()));
          const State& state = session.GetState();
          EXPECT_EQ(state.sides[0].active, (std::array<int, 2>{0, 1}));
          for (size_t i = 0; i < 4; ++i)
            EXPECT_EQ(state.sides[0].mons[i].species, DexNumber(team[brought[i]].species));
          session.Think();
          Word4 word{0, 0, 1, 0};
          EXPECT_TRUE(session.Answer(word.data()));
        }
        EXPECT_EQ(session.GetAnswered(), 2);
      }
    }
    EXPECT_EQ(pairs, pairs_expected);
  };
  check("DoublesOU/Gorebyss Rain.txt", 1);
  check("Phenac/Meditite Rain.txt", 3);
  check("Pyrite/Clamperl Marshtomp.txt", 1);
}

// How many of the other side are still to come: its own number where all six battle.
TEST(PracticeBot, CountsTheFoesStillToCome)
{
  const std::vector<TeamMon> team = Team();
  const std::array<int, 6> hp{360, 320, 400, 260, 520, 330};
  const FakeXd xd = Battle(team, {0, 1, 2, 3});
  const auto unseen = [&](std::vector<int> foes) {
    Session session(team, std::move(foes), 11, Format::DoublesOu);
    session.Field(xd.Reader());
    EXPECT_TRUE(Send(&session, QuestionOfSix(team, hp, 0, false), xd.Reader()));
    return session.GetState().sides[1].unseen;
  };
  EXPECT_EQ(unseen({}), 4);
  EXPECT_EQ(unseen({SALAMENCE, SWAMPERT, ZAPDOS}), 1);
  EXPECT_EQ(unseen({SALAMENCE, SWAMPERT}), 0);
  // Where four are brought it stays with the bot's four.
  const std::array<int, 4> brought{0, 1, 2, 3}, four{360, 320, 400, 260};
  Session session(team, {SALAMENCE, SWAMPERT, ZAPDOS, GENGAR, SNORLAX, METAGROSS}, 11);
  session.Field(xd.Reader());
  ASSERT_TRUE(Send(&session, Question(team, brought, four, 0, false), xd.Reader()));
  EXPECT_EQ(session.GetState().sides[1].unseen, 2);
}

// The end of a battle forgets a question that nobody answered.
TEST(PracticeBot, ForgetsTheQuestionOfAnOldBattle)
{
  const std::vector<TeamMon> team = Team();
  const std::array<int, 4> brought{1, 0, 2, 3}, hp{320, 360, 400, 260};
  FakeXd xd = Battle(team, brought);
  Session session(team, {}, 11);
  EXPECT_FALSE(session.EndsBattle(xd.Reader()));
  session.Field(xd.Reader());
  ASSERT_TRUE(Send(&session, Question(team, brought, hp, 0, false), xd.Reader()));
  EXPECT_TRUE(session.IsAsked());
  EXPECT_FALSE(session.EndsBattle(xd.Reader()));
  xd.Put16(0x804A1742, 0);
  EXPECT_TRUE(session.EndsBattle(xd.Reader()));
  session.Field(xd.Reader());
  EXPECT_FALSE(session.EndsBattle(xd.Reader()));
  EXPECT_FALSE(session.IsAsked());
  for (std::uint64_t now = 0; now < 20000; now += 50)
  {
    const Key key = session.Tap(now);
    EXPECT_TRUE(key == Key::None || key == Key::A);
  }
}

// A battle that ends while a question is on its way: the rest of it never comes, and the next word
// is the rematch's.
TEST(PracticeBot, ForgetsHalfAQuestionOfAnOldBattle)
{
  const std::vector<TeamMon> team = Team();
  const std::array<int, 4> brought{1, 0, 2, 3}, hp{320, 360, 400, 260};
  FakeXd xd = Battle(team, brought);
  Session session(team, {}, 11);
  session.Field(xd.Reader());
  std::vector<Word4> question = Question(team, brought, hp, 0, false);
  question.resize(200);
  EXPECT_FALSE(Send(&session, question, xd.Reader()));
  xd.Put16(0x804A1742, 0);
  session.Field(xd.Reader());
  const Word4 wish{0, 0, 0, 0x77}, count{4, 4, 0, 2};
  session.Word(wish.data(), xd.Reader());
  session.Word(count.data(), xd.Reader());
  EXPECT_TRUE(session.IsAsked());
  Word4 pick{0x10, 0x32, 0xFF, 0};
  EXPECT_TRUE(session.Answer(pick.data()));
  EXPECT_TRUE(IsPick(pick.data(), 4));
}

// The words XD sends between questions are contents within one.
TEST(PracticeBot, TakesEveryWordOfAQuestion)
{
  const std::vector<TeamMon> team = Team();
  const std::array<int, 4> brought{1, 0, 2, 3}, hp{320, 360, 400, 260};
  const FakeXd xd = Battle(team, brought);
  for (const Word4 word : {Word4{0, 0, 0, 0x11}, Word4{0, 0, 0, 0xAA}, Word4{0, 0, 0, 0x66},
                           Word4{0, 0, 0, 0x77}, Word4{0x47, 0x58, 0x58, 0x45}})
  {
    SCOPED_TRACE(int(word[3]));
    Session session(team, {}, 11);
    session.Field(xd.Reader());
    std::vector<Word4> question = Question(team, brought, hp, 0, false);
    question[1 + 9 + 85 * 2 + 1] = word;  // the third one's item and what follows it
    question[1 + 9 + 85 * 3 + 20] = word;
    ASSERT_TRUE(Send(&session, question, xd.Reader()));
    session.Think();
    Word4 answer{0, 0, 1, 0};
    EXPECT_TRUE(session.Answer(answer.data()));
  }

  // One that was cut off gives way to the next.
  for (const size_t length : {1, 2, 3, 150})
  {
    SCOPED_TRACE(length);
    Session session(team, {}, 11);
    session.Field(xd.Reader());
    std::vector<Word4> cut = Question(team, brought, hp, 0, false);
    cut.resize(length);
    EXPECT_FALSE(Send(&session, cut, xd.Reader()));
    EXPECT_TRUE(Send(&session, Question(team, brought, hp, 0, false), xd.Reader()));
  }
}

// The first position's Pokemon left for the bench, then the second one's fell: the one that left
// stands where its replacement was and may come back in. Only XD's word that somebody is on the way
// in rules a place out.
TEST(PracticeBot, WhoeverLeftMayComeBack)
{
  const std::vector<TeamMon> team = Team();
  for (const bool coming_in : {false, true})
  {
    for (std::uint32_t seed = 1; seed <= 20; ++seed)
    {
      SCOPED_TRACE(seed);
      FakeXd xd = Battle(team, {1, 0, 2, 3});
      Session session(team, {}, seed);
      session.Field(xd.Reader());
      // Only the third can come in.
      ASSERT_TRUE(Send(&session, Question(team, {1, 0, 2, 3}, {320, 360, 400, 0}, 0, false),
                       xd.Reader()));
      Word4 leaves{2, 0, 2, 0};
      session.Answer(leaves.data());  // no plan: the GBA's own choice stands
      ASSERT_EQ(leaves, (Word4{2, 0, 2, 0}));

      xd.Mon(2, team[2].species, 400, team[2].moves);
      xd.Mon(3, team[0].species, 0, team[0].moves);
      session.Field(xd.Reader());
      std::vector<Word4> question =
          Question(team, {2, 0, 1, 3}, {400, 0, 320, 0}, 1, true);
      question[2] = {0x22, std::uint8_t(coming_in ? 0x13 : 0x10), 0, 4};
      ASSERT_TRUE(Send(&session, question, xd.Reader()));
      session.Think();
      Word4 word{0, 0, 3, 0};  // the GBA gave up
      EXPECT_EQ(session.Answer(word.data()), !coming_in);
      if (!coming_in)
      {
        EXPECT_EQ(word, (Word4{2, 0, 2, 0}));
      }
    }
  }
}

// One to six may be brought: whatever the GBA enters, the bot brings all.
TEST(PracticeBot, BringsAllSixToASingleBattle)
{
  const ReadByte read = [](std::uint32_t) { return std::uint8_t(0); };
  for (const Word4 pick : {Word4{0xF0, 0xFF, 0xFF, 0}, Word4{0x21, 0x43, 0xF5, 0},
                           Word4{0x10, 0x32, 0x54, 0}})
  {
    Session session(Team(), {}, 7, Format::Ou);
    const Word4 wish{0, 0, 0, 0x77}, count{6, 1, 0, 1};
    session.Word(wish.data(), read);
    session.Word(count.data(), read);
    EXPECT_TRUE(session.IsAsked());
    Word4 word = pick;
    EXPECT_TRUE(session.Answer(word.data()));
    EXPECT_TRUE(IsPick(word.data(), 6));
    EXPECT_FALSE(session.IsAsked());
  }
  // Of a team of three, three.
  const std::vector<TeamMon> team = Team();
  Session session({team.begin(), team.begin() + 3}, {}, 7, Format::Ou);
  const Word4 wish{0, 0, 0, 0x77}, count{3, 1, 0, 1};
  session.Word(wish.data(), read);
  session.Word(count.data(), read);
  Word4 word{0xF2, 0xFF, 0xFF, 0};
  EXPECT_TRUE(session.Answer(word.data()));
  EXPECT_TRUE(IsPick(word.data(), 3));
}

TEST(PracticeBot, ReadsASinglesQuestion)
{
  const std::vector<TeamMon> team = Team();
  std::vector<std::uint8_t> block;
  for (const Word4& word : SinglesQuestion(team, {360, 0, 400, 260, 520, 330}, false,
                                           {0x50, 0x65, 0x00, 0x01}))
  {
    block.insert(block.end(), word.begin(), word.end());
  }
  block.erase(block.begin(), block.begin() + 4);
  EXPECT_EQ(QuestionSize(block), 531u * 4);
  const auto asked = ReadQuestion(block);
  ASSERT_TRUE(asked.has_value());
  EXPECT_FALSE(asked->doubles);
  EXPECT_FALSE(asked->replacing);
  EXPECT_EQ(asked->slot, 0);
  EXPECT_EQ(asked->species, METAGROSS);
  EXPECT_EQ(asked->party.size(), 6u);
  EXPECT_EQ(asked->party[2].moves, team[2].moves);
  EXPECT_EQ(asked->positions.size(), 2u);
  EXPECT_EQ(asked->places[0], Asked::Place::InBattle);
  EXPECT_EQ(asked->places[1], Asked::Place::Fainted);
  EXPECT_EQ(asked->places[2], Asked::Place::Bench);
  EXPECT_EQ(asked->blocked, (std::array<int, 4>{0, 5, 5, 6}));
  EXPECT_TRUE(asked->trapped);
  EXPECT_FALSE(asked->only_struggle);
  block.pop_back();
  EXPECT_FALSE(ReadQuestion(block).has_value());
}

TEST(PracticeBot, AnswersInASingleBattle)
{
  const std::vector<TeamMon> team = Team();
  FakeXd xd = Battle(team, {0, 1, 2, 3});
  for (const std::uint32_t at : {0x804A3BB8u, 0x804AAAA8u})
    xd.Put32(at + 4, 0);
  const auto ask = [&](const std::vector<int>& hp, bool switching, const Word4& word8, Word4 word) {
    Session session(team, {SALAMENCE, SWAMPERT, ZAPDOS}, 11, Format::Ou);
    session.Field(xd.Reader());
    EXPECT_TRUE(Send(&session, SinglesQuestion(team, hp, switching, word8), xd.Reader()));
    session.Think();
    EXPECT_EQ(session.GetState().sides[1].unseen, 2);
    session.Answer(word.data());
    return word;
  };
  // Held by a Choice Band and trapped: that move is all there is.
  EXPECT_EQ(ask({360, 320, 400, 260, 520, 330}, false, {0x05, 0x55, 0, 1}, {1, 0xF7, 1, 0}),
            (Word4{1, 0xF7, 1, 0}));
  // Nothing but Struggle: the GBA's own word.
  EXPECT_EQ(ask({360, 320, 400, 260, 520, 330}, false, {0x66, 0x66, 1, 1}, {0, 0xFF, 1, 0}),
            (Word4{0, 0xFF, 1, 0}));
  // One is left to come in.
  EXPECT_EQ(ask({0, 0, 0, 0, 520, 0}, true, {}, {4, 0, 2, 0}), (Word4{4, 0, 2, 0}));
  // The GBA gave up; the bot does not.
  EXPECT_EQ(ask({360, 320, 400, 260, 520, 330}, false, {0x66, 0x66, 1, 1}, {0, 0, 3, 0}),
            (Word4{0, 0xFF, 1, 0}));
  EXPECT_EQ(ask({0, 0, 0, 0, 520, 0}, true, {}, {0, 0, 3, 0}), (Word4{4, 0, 2, 0}));
}

// People's leads count in full only for six that people had.
TEST(PracticeBot, DoublesOuLeadsOfAnUnknownSixVary)
{
  const auto most = [](const std::array<int, 6>& species) {
    State state;
    state.format = Format::DoublesOu;
    for (size_t i = 0; i < 6; ++i)
    {
      state.sides[0].mons[i].species = species[i];
      FillUnknown(&state.sides[0].mons[i], 100, Format::DoublesOu);
    }
    std::map<std::set<int>, int> leads;
    for (std::uint32_t seed = 0; seed < 400; ++seed)
    {
      const auto order = ChooseOrder(state, seed);
      ++leads[{order[0], order[1]}];
    }
    int out = 0;
    for (const auto& [pair, count] : leads)
      out = std::max(out, count);
    return out;
  };
  // Many had the first six; nobody had them with Ludicolo for Swampert.
  const int known = most({105, 128, 130, 145, 260, 376});
  const int unknown = most({105, 128, 130, 145, 272, 376});
  EXPECT_GT(known, 200);
  EXPECT_LT(unknown, 160);
}

// Another format's sample team of that name does not count, as in the launchers.
TEST(PracticeBot, FindsTheTeamThatWasSet)
{
  // The tests have no Sys folder of their own on macOS unless they run from a bundle.
  if (GetSampleTeams(FormatRules::FORMAT_DOUBLES_OU).empty())
    GTEST_SKIP() << "No bundled sample teams";
  EXPECT_FALSE(PracticeBattle::FindWantedTeam("", FormatRules::FORMAT_DOUBLES_OU).has_value());
  for (const int format : SampleTeamFormats())
  {
    for (const SampleTeam& sample : GetSampleTeams(format))
    {
      for (const int wanted : SampleTeamFormats())
      {
        const auto text = PracticeBattle::FindWantedTeam(sample.name, wanted);
        EXPECT_EQ(text.has_value(), wanted == format) << sample.name << ' ' << wanted;
      }
    }
  }
}

#ifdef HAS_LIBMGBA
// Every GBA of a practice battle stays off the player's own saves.
TEST(PracticeBot, PracticeHasItsOwnSaves)
{
  EXPECT_FALSE(XDPracticeMode::IsActive());
  XDPracticeMode::Arm(Team(), {}, "bot.sav", 1, Format::OrreColosseum, "player.sav");
  EXPECT_TRUE(XDPracticeMode::IsActive());
  EXPECT_EQ(XDPracticeMode::GetSavePath(0), "");
  EXPECT_EQ(XDPracticeMode::GetSavePath(1), "player.sav");
  EXPECT_EQ(XDPracticeMode::GetSavePath(2), "bot.sav");
  EXPECT_EQ(XDPracticeMode::GetSavePath(3), "");
  XDPracticeMode::Disarm();
  EXPECT_FALSE(XDPracticeMode::IsActive());
  EXPECT_EQ(XDPracticeMode::GetSavePath(1), "");
}
#endif

// The GBA's list for a replacement: it opens on the first a while after the question, and a fainted
// one only brings up a message.
TEST(PracticeBot, TapsThroughAReplacement)
{
  const std::vector<TeamMon> team = Team();
  FakeXd xd = Battle(team, {0, 1, 2, 3});
  for (const std::uint32_t at : {0x804A3BB8u, 0x804AAAA8u})
    xd.Put32(at + 4, 0);
  for (std::uint32_t run = 0; run < 200; ++run)
  {
    SCOPED_TRACE(run);
    std::mt19937 random(run);
    const bool loses = run % 2 == 1;
    std::vector<int> hp(1 + run % 6 + (run % 6 == 0), 0);
    hp[1 + random() % (hp.size() - 1)] = 300;
    Session session(team, {SALAMENCE}, 11, Format::Ou);
    session.Field(xd.Reader());
    ASSERT_TRUE(Send(&session, SinglesQuestion(team, hp, true), xd.Reader()));
    session.Think();

    // 6 is EXIT. What is open over the list: the menu or the message.
    size_t cursor = 0;
    bool menu = false, message = false, sent = false;
    Key last = Key::None;
    std::uint64_t now = 0;
    for (; now < 120000 && !sent; now += 50)
    {
      const Key key = session.Tap(now);
      const bool pressed = key != Key::None && key != last;
      last = key;
      if (!pressed || now < 2200 || (loses && random() % 5 == 0))
        continue;
      if (message)
      {
        message = false;
      }
      else if (menu)
      {
        menu = false;
        if (key == Key::A)
          (hp[cursor] > 0 ? sent : message) = true;
      }
      else if (key == Key::Down)
      {
        cursor = cursor == 6 ? 0 : cursor + 1 == hp.size() ? 6 : cursor + 1;
      }
      else if (key == Key::A && cursor != 6)
      {
        menu = true;
      }
    }
    EXPECT_TRUE(sent);
    if (!loses)
      EXPECT_LT(now, 8000u);
  }
}

// The same battle from the other GBA: the bot sits on XD's first two positions, and its targets are
// the last two.
TEST(PracticeBot, PlaysGba1AsWell)
{
  const std::vector<TeamMon> team = Team();
  const std::array<int, 4> brought{1, 0, 2, 3}, hp{320, 360, 400, 260};
  const FakeXd xd = Battle(team, brought);
  FakeXd mirrored;
  mirrored.Put16(0x804A1740, 1);
  mirrored.Put16(0x804A1742, 1);
  for (int i = 0; i < 2; ++i)
    mirrored.Mon(i, team[brought[i]].species, team[brought[i]].max_hp, team[brought[i]].moves);
  mirrored.Mon(2, SALAMENCE, 330, {332, 89, 157, 182});
  mirrored.Mon(3, SWAMPERT, 400, {89, 58, 182, 57});

  int aimed = 0;
  for (std::uint32_t seed = 0; seed < 40; ++seed)
  {
    SCOPED_TRACE(seed);
    Session second(team, {SALAMENCE, SWAMPERT}, seed, Format::OrreColosseum, 2);
    Session first(team, {SALAMENCE, SWAMPERT}, seed, Format::OrreColosseum, 1);
    second.Field(xd.Reader());
    first.Field(mirrored.Reader());
    for (int slot = 0; slot < 2; ++slot)
    {
      const auto question = Question(team, brought, hp, slot, false);
      ASSERT_TRUE(Send(&second, question, xd.Reader()));
      ASSERT_TRUE(Send(&first, question, mirrored.Reader()));
      second.Think();
      first.Think();
      const State& state = first.GetState();
      EXPECT_EQ(state.sides[0].mons[0].species, 145);
      EXPECT_EQ(state.sides[1].mons[0].species, 373);
      EXPECT_EQ(state.sides[1].mons[1].species, 260);
      Word4 from_second{0, 0, 1, 0}, from_first{0, 0, 1, 0};
      EXPECT_TRUE(second.Answer(from_second.data()));
      EXPECT_TRUE(first.Answer(from_first.data()));
      EXPECT_EQ(from_first[0], from_second[0]);
      EXPECT_EQ(from_first[2], from_second[2]);
      // Its target is one of GBA 1's two for the one and one of GBA 2's for the other.
      if (from_second[2] == 1 && from_second[1] < 2)
      {
        EXPECT_EQ(from_first[1], from_second[1] + 2);
        ++aimed;
      }
      else
      {
        EXPECT_EQ(from_first[1], from_second[1]);
      }
    }
  }
  EXPECT_GT(aimed, 0);
}

// XD waits for START on GBA 1 alone.
TEST(PracticeBot, OnlyGba1PressesStart)
{
  for (const int gba : {1, 2})
  {
    Session session(Team(), {}, 3, Format::OrreColosseum, gba);
    int starts = 0, confirms = 0;
    for (std::uint64_t now = 0; now < 30000; now += 50)
    {
      const Key key = session.Tap(now);
      starts += key == Key::Start;
      confirms += key == Key::A;
    }
    EXPECT_EQ(starts > 0, gba == 1);
    EXPECT_GT(confirms, 0);
  }
}

// The GBA's menus when the first move is refused, as with a Choice Band: B in the first menu sends
// XD back to the other position, which asks it all over again, so Tap() must not end up there.
TEST(PracticeBot, TapsAroundARefusedMove)
{
  const std::vector<TeamMon> team = Team();
  const std::array<int, 4> brought{0, 1, 2, 3}, hp{360, 320, 400, 260};
  const FakeXd xd = Battle(team, brought);
  for (std::uint32_t run = 0; run < 240; ++run)
  {
    SCOPED_TRACE(run);
    std::mt19937 random(run);
    const int usable = 1 + run % 3;
    const bool loses = run % 2 == 1;
    Session session(team, {}, run, Format::OrreColosseum, 1 + run / 2 % 2);
    session.Field(xd.Reader());
    std::vector<Word4> question = Question(team, brought, hp, 1, false);
    for (int i = 0; i < 4; ++i)
    {
      if (i != usable)
        question[9][i / 2] |= std::uint8_t(4 << (i % 2 * 4));
    }
    ASSERT_TRUE(Send(&session, question, xd.Reader()));

    enum class Menu
    {
      Main,
      Moves,
      Refused,
      Target,
    } menu = Menu::Main;
    std::array<int, 2> cursor{};  // of the main menu and of the moves, two by two
    int sent = -1, backs = 0;
    Key last = Key::None;
    std::uint64_t now = 0;
    for (; now < 120000 && sent < 0; now += 50)
    {
      const Key key = session.Tap(now);
      const bool pressed = key != Key::None && key != last;
      last = key;
      if (!pressed || now < 1500 || (loses && random() % 8 == 0))
        continue;
      if (menu == Menu::Refused)
      {
        if (key == Key::A || key == Key::B)
          menu = Menu::Moves;
        continue;
      }
      if (menu == Menu::Target)
      {
        if (key == Key::A)
          sent = cursor[1];
        else if (key == Key::B)
          menu = Menu::Moves;
        continue;
      }
      int& at = cursor[menu == Menu::Moves];
      if (key == Key::Up || key == Key::Down)
        at = (at & 1) | (key == Key::Down ? 2 : 0);
      else if (key == Key::Left || key == Key::Right)
        at = (at & 2) | (key == Key::Right ? 1 : 0);
      else if (key == Key::B && menu == Menu::Moves)
        menu = Menu::Main;
      else if (key == Key::B)
        ++backs;
      else if (key == Key::A && menu == Menu::Moves)
        menu = at == usable ? Menu::Target : Menu::Refused;
      else if (key == Key::A && at == 0)
        menu = Menu::Moves;
      else if (key == Key::A)
        sent = 9;  // another entry of the main menu, in whose place the bot's choice goes as well
    }
    EXPECT_GE(sent, 0);
    EXPECT_LT(now, 30000u);
    if (!loses)
    {
      EXPECT_EQ(sent, usable);
      EXPECT_EQ(backs, 0);
    }
  }
}

// What the bot weighed is kept for the log without changing what it does.
TEST(PracticeBot, KeepsWhatItWeighed)
{
  const std::vector<TeamMon> team = Team();
  const std::array<int, 4> brought{1, 0, 2, 3}, hp{320, 360, 400, 260};
  const FakeXd xd = Battle(team, brought);
  for (std::uint32_t seed = 0; seed < 20; ++seed)
  {
    SCOPED_TRACE(seed);
    Session plain(team, {SALAMENCE}, seed), keeping(team, {SALAMENCE}, seed);
    keeping.KeepThoughts();
    std::array<Word4, 2> words{Word4{0, 0, 1, 0}, Word4{0, 0, 1, 0}};
    std::array<Session*, 2> sessions{&plain, &keeping};
    for (size_t i = 0; i < 2; ++i)
    {
      sessions[i]->Field(xd.Reader());
      ASSERT_TRUE(Send(sessions[i], Question(team, brought, hp, 0, false), xd.Reader()));
      sessions[i]->Think();
      EXPECT_TRUE(sessions[i]->Answer(words[i].data()));
    }
    EXPECT_EQ(words[0], words[1]);
    EXPECT_FALSE(plain.TakeThought().has_value());
    const auto thought = keeping.TakeThought();
    ASSERT_TRUE(thought.has_value());
    EXPECT_FALSE(keeping.TakeThought().has_value());
    EXPECT_EQ(thought->turn, 1);
    EXPECT_FALSE(thought->replacing);
    ASSERT_GT(thought->lines.size(), 1u);
    EXPECT_TRUE(std::ranges::is_sorted(thought->lines, std::ranges::greater{}, &Line::score));
#ifdef HAS_LIBMGBA
    const std::string text = XDPracticeMode::DescribeThought(*thought, "CHOBOT", true);
    EXPECT_NE(text.find("Turn 1, CHOBOT: Zapdos 100%, Metagross 100% against Salamence 100%, "),
              std::string::npos)
        << text;
    // Exactly one line is marked as played.
    EXPECT_NE(text.find("  > "), std::string::npos) << text;
    EXPECT_EQ(text.find("  > "), text.rfind("  > ")) << text;
    EXPECT_EQ(text.find("instead"), std::string::npos);
    EXPECT_NE(XDPracticeMode::DescribeThought(*thought, "CHOBOT", false).find("instead"),
              std::string::npos);
    // Without the lines it still names the one that was played.
    Thought bare = *thought;
    bare.lines.clear();
    EXPECT_NE(XDPracticeMode::DescribeThought(bare, "CHOBOT", true).find("  >  "),
              std::string::npos);
#endif
  }
}

#ifdef HAS_LIBMGBA
// Only a watched battle has a bot on GBA 1.
TEST(PracticeBot, WatchedBattleHasTwoBots)
{
  const auto arm = [] {
    std::array<XDPracticeMode::Player, 2> players;
    for (size_t i = 0; i < 2; ++i)
    {
      players[i].team = Team();
      players[i].save_path = i == 0 ? "first.sav" : "second.sav";
      players[i].name = i == 0 ? "CHOBOT" : "CHOBOT2";
    }
    XDPracticeMode::ArmWatched(std::move(players), Format::OrreColosseum, "Orre Colosseum");
  };
  const auto bots = [] {
    return std::array<bool, 4>{XDPracticeMode::IsBot(0), XDPracticeMode::IsBot(1),
                               XDPracticeMode::IsBot(2), XDPracticeMode::IsBot(3)};
  };
  EXPECT_FALSE(XDPracticeMode::IsWatched());
  arm();
  EXPECT_TRUE(XDPracticeMode::IsActive());
  EXPECT_TRUE(XDPracticeMode::IsWatched());
  EXPECT_EQ(bots(), (std::array<bool, 4>{false, true, true, false}));
  EXPECT_EQ(XDPracticeMode::GetSavePath(1), "first.sav");
  EXPECT_EQ(XDPracticeMode::GetSavePath(2), "second.sav");

  // A practice battle after it is one again.
  XDPracticeMode::Arm(Team(), {}, "bot.sav", 1, Format::OrreColosseum, "player.sav");
  EXPECT_FALSE(XDPracticeMode::IsWatched());
  EXPECT_EQ(bots(), (std::array<bool, 4>{false, false, true, false}));
  arm();
  XDPracticeMode::Disarm();
  EXPECT_FALSE(XDPracticeMode::IsWatched());
  EXPECT_EQ(bots(), (std::array<bool, 4>{}));
  EXPECT_EQ(XDPracticeMode::GetSavePath(1), "");
}

// "End battle" is for a watched battle that runs.
TEST(PracticeBot, EndsOnlyAWatchedBattle)
{
  EXPECT_FALSE(WatchBattle::IsRunning());
  EXPECT_FALSE(WatchBattle::End());
  XDPracticeMode::Arm(Team(), {}, "bot.sav", 1, Format::OrreColosseum, "player.sav");
  EXPECT_FALSE(WatchBattle::End());
  XDPracticeMode::ArmWatched({}, Format::OrreColosseum, "Orre Colosseum");
  EXPECT_FALSE(WatchBattle::IsRunning());  // no game yet
  EXPECT_FALSE(WatchBattle::End());
  XDPracticeMode::Disarm();
}

// Nothing of Multi fits a battle of one against one.
TEST(PracticeBot, MultiIsNotWatched)
{
  Config::Init();
  Config::SetCurrent(Config::MAIN_XD_FORMAT, int(FormatRules::FORMAT_MULTI));
  std::string error;
  EXPECT_FALSE(WatchBattle::Prepare(&error));
  EXPECT_NE(error.find("Multi"), std::string::npos) << error;
  EXPECT_FALSE(XDPracticeMode::IsArmed());
  Config::Shutdown();
}
#endif
