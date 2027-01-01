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

#include "Common/FileUtil.h"
#include "Core/XDPractice/PracticeBot.h"
#include "Core/XDPractice/PracticeSession.h"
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
  block[0] = 0x01;
  block[1] = 0x23;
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
  for (std::uint32_t run = 0; run < 40; ++run)
  {
    SCOPED_TRACE(run);
    std::mt19937 random(run);
    const std::uint32_t lose = run % 4;  // of 10 presses
    Session session(Team(), {}, 7);
    const ReadByte read = [](std::uint32_t) { return std::uint8_t(0); };
    const Word4 wish{0, 0, 0, 0x77}, count{4, 4, 0, 2};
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
          if (picked.size() == 4)
            cursor = 6;
        }
        if (key == Key::A || key == Key::B)
          menu = false;
      }
      else if (key == Key::Down)
      {
        cursor = (cursor + 1) % 7;
      }
      else if (key == Key::A)
      {
        if (cursor == 6)
          done = picked.size() == 4;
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
