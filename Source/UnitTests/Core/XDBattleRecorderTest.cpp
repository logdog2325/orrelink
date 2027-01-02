// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// The battle records, from a made up battle in emulated memory; no game data is used.

#include <algorithm>
#include <array>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "Common/CommonPaths.h"
#include "Common/CommonTypes.h"
#include "Common/Config/Config.h"
#include "Common/FileSearch.h"
#include "Common/FileUtil.h"
#include "Core/ConfigManager.h"
#include "Core/HW/Memmap.h"
#include "Core/HW/XDBattleRecorder.h"
#include "Core/System.h"
#include "UICommon/UICommon.h"

namespace
{
constexpr u32 TURN = 0x804A1740, PHASE = 0x804A1742, ATTACKER = 0x804AF524, TARGET = 0x804AF528;
constexpr std::array<u32, 4> SLOTS{0x804A3324, 0x804A3BB8, 0x804AA214, 0x804AAAA8};
constexpr int TACKLE = 33, PROTECT = 182, GROWL = 45, FLY = 19;

class XDBattleRecorderTest : public testing::Test
{
protected:
  void SetUp() override
  {
    m_old_user = File::GetUserPath(D_USER_IDX);
    m_user = File::CreateTempDir();
    ASSERT_FALSE(m_user.empty());
    UICommon::SetUserDirectory(m_user);
    Config::Init();
    SConfig::Init();
    m_system.GetMemory().Init();
    SConfig::GetInstance().SetRunningGameMetadata("GXXE01");
  }

  void TearDown() override
  {
    XDBattleRecorder::Finish();
    XDBattleRecorder::SetWatched(std::nullopt);
    Put16(PHASE, 0);
    Field();
    SConfig::GetInstance().ResetRunningGameMetadata();
    m_system.GetMemory().Shutdown();
    SConfig::Shutdown();
    Config::Shutdown();
    File::SetUserPath(D_USER_IDX, m_old_user);
    File::DeleteDirRecursively(m_user);
  }

  void Put16(u32 at, int value)
  {
    m_system.GetMemory().Write_U16(static_cast<u16>(value), at & 0x01FFFFFF);
  }
  void Put32(u32 at, u32 value) { m_system.GetMemory().Write_U32(value, at & 0x01FFFFFF); }
  void Field() { XDBattleRecorder::OnField(m_system); }

  static u32 Data(int slot) { return 0x80500004 + static_cast<u32>(slot) * 0x1000; }
  void Hp(int slot, int hp)
  {
    Put16(Data(slot) + 4, hp);
    Field();
  }
  void Mon(int slot, char name, int hp)
  {
    Put32(SLOTS[slot] + 4, Data(slot) - 4);
    Put16(Data(slot), 1 + name - 'A');
    Put16(Data(slot) + 4, hp);
    m_system.GetMemory().Write_U8(50, (Data(slot) + 0x11) & 0x01FFFFFF);
    Put16(Data(slot) + 0x4E, name);
    for (u32 i = 0; i < 4; ++i)
    {
      Put16(Data(slot) + 0x80 + i * 4, TACKLE + static_cast<int>(i));
      m_system.GetMemory().Write_U8(30, (Data(slot) + 0x82 + i * 4) & 0x01FFFFFF);
    }
  }
  // Two against two: A and B against C and D, turn 1.
  void Start()
  {
    for (int slot = 0; slot < 4; ++slot)
      Mon(slot, static_cast<char>('A' + slot), 100);
    Put16(PHASE, 7);
    Turn(1);
    Put32(ATTACKER, SLOTS[0]);
    Field();
  }
  void Turn(int turn)
  {
    Put16(TURN, turn);
    Field();
  }
  void Use(int slot, int move, int target)
  {
    Put32(ATTACKER, SLOTS[slot]);
    Put32(TARGET, SLOTS[target]);
    Put16(SLOTS[slot] + 0x648 + 4, move);
    const u32 pp = (Data(slot) + 0x82) & 0x01FFFFFF;
    m_system.GetMemory().Write_U8(m_system.GetMemory().Read_U8(pp) - 1, pp);
    Field();
  }
  // The question that tells how many a side brought.
  static void Brought(int device, int count)
  {
    std::vector<std::array<u8, 4>> words(static_cast<size_t>(1 + 9 + 85 * count + 6 * 4));
    words[0] = {0, 0, 0, 0x66};
    words[1] = {0xFF, 0xFF, 0xFF, 1};
    for (int i = 0; i < count; ++i)
    {
      u8& byte = words[1][static_cast<size_t>(i / 2)];
      byte = static_cast<u8>(i % 2 ? (byte & 0x0F) | i << 4 : (byte & 0xF0) | i);
      words[static_cast<size_t>(1 + 9 + 85 * i + 2)] = {static_cast<u8>(i + 1), 0, 2, 0};
    }
    words[2][3] = 4;
    for (const std::array<u8, 4>& word : words)
      XDBattleRecorder::OnLinkWrite(device, word.data());
  }
  static void Watch()
  {
    XDBattleRecorder::SetWatched(XDBattleRecorder::Watched{"Orre Colosseum", {"One", "Two"}});
  }

  // All records with this ending.
  std::vector<std::string> Records(const std::string& ending) const
  {
    std::vector<std::string> out;
    for (const std::string& path : Common::DoFileSearch(
             File::GetUserPath(D_GBAUSER_IDX) + "Battle Records", ending))
    {
      if (ending == ".txt" && path.ends_with("_options.txt"))
        continue;
      File::ReadFileToString(path, out.emplace_back());
    }
    return out;
  }
  std::string Record() const
  {
    const std::vector<std::string> records = Records(".txt");
    EXPECT_EQ(records.size(), 1u);
    return records.empty() ? std::string{} : records[0];
  }
  static bool Has(const std::string& text, const std::string& part)
  {
    return text.find(part) != std::string::npos;
  }

  Core::System& m_system = Core::System::GetInstance();
  std::string m_user;
  std::string m_old_user;
};
}  // namespace

// XD lets seconds pass between the last faint and the end of the battle.
TEST_F(XDBattleRecorderTest, StoppedAfterTheLastFaint)
{
  for (const bool watched : {false, true})
  {
    SCOPED_TRACE(watched);
    if (watched)
      Watch();
    Brought(1, 2);
    Brought(2, 2);
    Start();
    Hp(2, 0);
    Hp(3, 0);
    XDBattleRecorder::Finish();
    const std::string text = Record();
    EXPECT_TRUE(Has(text, "GBA 1 wins.")) << text;
    EXPECT_FALSE(Has(text, "Ended early")) << text;
    ASSERT_EQ(Records(".html").size(), 1u);
    EXPECT_TRUE(Has(Records(".html")[0], "|win|GBA 1"));
    File::DeleteDirRecursively(File::GetUserPath(D_GBAUSER_IDX) + "Battle Records");
    Put16(PHASE, 0);
    Field();
  }
}

// Nobody on the field, but two more on the bench.
TEST_F(XDBattleRecorderTest, StoppedWithOthersOnTheBench)
{
  Brought(1, 4);
  Brought(2, 4);
  Start();
  Hp(2, 0);
  Hp(3, 0);
  XDBattleRecorder::Finish();
  const std::string text = Record();
  EXPECT_TRUE(Has(text, "Ended early on turn 1.")) << text;
  EXPECT_FALSE(Has(text, "wins")) << text;
}

// A watched battle is on disk from its second turn on, always in the same files.
TEST_F(XDBattleRecorderTest, SavesAWatchedBattleAsItGoes)
{
  Watch();
  Brought(1, 2);
  Brought(2, 2);
  Start();
  XDBattleRecorder::AddOptions("first choice\n");
  Hp(2, 60);
  Turn(2);
  EXPECT_TRUE(Has(Record(), "Not finished. Last saved at the start of turn 2."));
  ASSERT_EQ(Records("_options.txt").size(), 1u);
  EXPECT_TRUE(Has(Records("_options.txt")[0], "first choice"));
  XDBattleRecorder::AddOptions("second choice\n");
  Hp(2, 0);
  Hp(3, 0);
  Put16(PHASE, 0);
  Field();
  const std::string text = Record();
  EXPECT_TRUE(Has(text, "GBA 1 wins.")) << text;
  EXPECT_FALSE(Has(text, "Not finished")) << text;
  ASSERT_EQ(Records("_options.txt").size(), 1u);
  EXPECT_TRUE(Has(Records("_options.txt")[0], "first choice\nsecond choice"));
  EXPECT_TRUE(Records(".xxx").empty());
}

// Any other battle is written once, at its end.
TEST_F(XDBattleRecorderTest, KeepsTheScoreOfAWatchedBattle)
{
  // Species, names and moves as Mon() and Brought() make them: three a side, two of them brought.
  const auto team = [](char first) {
    std::vector<XDBattleRecorder::TeamMember> out;
    for (int i = 0; i < 3; ++i)
    {
      const char name = static_cast<char>(first + (i < 2 ? i : 10));
      out.push_back({static_cast<u16>(1 + name - 'A'),
                     50,
                     120,
                     0,
                     {static_cast<u16>(i + 1), 2, 0, 0},
                     std::string(1, name)});
    }
    return out;
  };
  XDBattleRecorder::SetTeams(team('A'), team('C'));
  Watch();
  EXPECT_FALSE(XDBattleRecorder::GetScore());
  Start();
  auto score = XDBattleRecorder::GetScore();
  ASSERT_TRUE(score);
  EXPECT_EQ((*score)[0].members.size(), 3u);
  EXPECT_EQ((*score)[0].left, 3);

  Brought(1, 2);
  Brought(2, 2);
  m_system.GetMemory().Write_U8(5, (Data(1) + 0x16) & 0x01FFFFFF);
  Hp(1, 40);
  Hp(2, 0);
  score = XDBattleRecorder::GetScore();
  ASSERT_TRUE(score);
  const auto& [near, far] = *score;
  ASSERT_EQ(near.members.size(), 2u);
  ASSERT_EQ(far.members.size(), 2u);
  EXPECT_EQ(near.left, 2);
  EXPECT_EQ(far.left, 1);
  EXPECT_EQ(near.members[1].name, "B");
  EXPECT_EQ(near.members[1].hp, 40);
  EXPECT_EQ(near.members[1].max_hp, 120);
  EXPECT_EQ(near.members[1].status, "par");
  EXPECT_TRUE(near.members[1].out);
  EXPECT_EQ(far.members[0].hp, 0);
  EXPECT_FALSE(far.members[0].out);

  // Heal Bell reaches the bench: B goes out paralysed, A comes in for it and is the one to ring.
  Mon(1, 'K', 100);
  Field();
  EXPECT_EQ((*XDBattleRecorder::GetScore())[0].members[1].status, "par");
  Use(0, 215, 0);
  EXPECT_EQ((*XDBattleRecorder::GetScore())[0].members[1].status, "");

  // A transformed Pokemon stays itself, also as a teammate's species.
  Put16(Data(3), 3);
  Hp(3, 80);
  score = XDBattleRecorder::GetScore();
  EXPECT_EQ((*score)[1].members[0].hp, 0);
  EXPECT_EQ((*score)[1].members[1].hp, 80);
  Put16(Data(3), 200);
  Hp(3, 70);
  score = XDBattleRecorder::GetScore();
  EXPECT_EQ((*score)[1].members[1].name, "D");
  EXPECT_EQ((*score)[1].members[1].hp, 70);

  // The last score stays on show after the battle, and goes with the watching.
  Put16(PHASE, 0);
  Field();
  EXPECT_TRUE(XDBattleRecorder::GetScore());
  XDBattleRecorder::SetWatched(std::nullopt);
  EXPECT_FALSE(XDBattleRecorder::GetScore());
  XDBattleRecorder::ClearTeams();
}

// Team members can share all four moves.
TEST_F(XDBattleRecorderTest, ScoresOnlyTheOneBroughtOfTwoAlike)
{
  const std::vector<XDBattleRecorder::TeamMember> team{{1, 50, 100, 0, {1, 2, 0, 0}, "A"},
                                                       {2, 50, 100, 0, {2, 2, 0, 0}, "B"},
                                                       {9, 50, 100, 0, {1, 2, 0, 0}, "I"}};
  XDBattleRecorder::SetTeams(team, team);
  Watch();
  Start();
  Brought(1, 2);
  Field();
  const auto score = XDBattleRecorder::GetScore();
  ASSERT_TRUE(score);
  ASSERT_EQ((*score)[0].members.size(), 2u);
  EXPECT_EQ((*score)[0].left, 2);
  EXPECT_EQ((*score)[0].members[1].name, "B");
  XDBattleRecorder::ClearTeams();
}

TEST_F(XDBattleRecorderTest, NoScoreForOtherBattles)
{
  Start();
  Hp(0, 50);
  EXPECT_FALSE(XDBattleRecorder::GetScore());
}

TEST_F(XDBattleRecorderTest, WritesOtherBattlesAtTheEnd)
{
  Start();
  Hp(2, 60);
  Turn(2);
  EXPECT_TRUE(Records(".txt").empty());
  Put16(PHASE, 0);
  Field();
  EXPECT_TRUE(Has(Record(), "Battle over."));
}

TEST_F(XDBattleRecorderTest, SaysWhenAnAttackDidNothing)
{
  Start();
  Use(3, PROTECT, 3);
  Use(0, TACKLE, 3);
  Use(1, TACKLE, 2);
  Hp(2, 60);
  Use(2, TACKLE, 0);
  Turn(2);
  Use(0, GROWL, 2);
  Use(1, FLY, 2);
  Turn(3);
  XDBattleRecorder::Finish();
  const std::string text = Record();
  EXPECT_TRUE(Has(text, "on GBA 2's D\n    GBA 2's D protected itself\n  GBA 1's B")) << text;
  EXPECT_TRUE(Has(text, "on GBA 2's C\n    GBA 2's C 100 -> 60\n")) << text;
  EXPECT_TRUE(Has(text, "on GBA 1's A\n    No damage to GBA 1's A\nTurn 2")) << text;
  const size_t second = text.find("Turn 2");
  EXPECT_EQ(text.find("No damage", second), std::string::npos) << text;
}
