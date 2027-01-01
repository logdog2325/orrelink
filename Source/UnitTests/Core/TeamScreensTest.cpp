// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// The data behind the team screens: bundled sample teams, pictures from an Emerald ROM and the
// team summary. The ROM here is made up; no game data is used.

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <set>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "Common/FileUtil.h"
#include "UICommon/XDNetplay/BattleCustomizer.h"
#include "UICommon/XDNetplay/FormatRules.h"
#include "UICommon/XDNetplay/Gen3Data.h"
#include "UICommon/XDNetplay/Gen3Sprites.h"
#include "UICommon/XDNetplay/SampleTeams.h"
#include "UICommon/XDNetplay/TeamView.h"
#include "UICommon/XDNetplay/TrainerFaces.h"

using namespace XDNetplay;

#ifndef XDNETPLAY_SYS_DIR
#define XDNETPLAY_SYS_DIR "../../Data/Sys/XDNetplay/"
#endif

namespace
{
Gen3Data LoadData()
{
  std::string json;
  EXPECT_TRUE(File::ReadFileToString(XDNETPLAY_SYS_DIR "gen3data.json", json));
  auto data = Gen3Data::FromJson(json);
  EXPECT_TRUE(data.has_value());
  return std::move(*data);
}

constexpr u32 BASE = 0x08000000;
constexpr int SPECIES = 5;

void Put32(std::vector<u8>& rom, u32 at, u32 value)
{
  for (int i = 0; i < 4; ++i)
    rom[at + i] = static_cast<u8>(value >> (8 * i));
}

// Literal-only LZ77 apart from one long run written as copies.
std::vector<u8> Pack(const std::vector<u8>& raw)
{
  std::vector<u8> out{0x10, static_cast<u8>(raw.size()), static_cast<u8>(raw.size() >> 8),
                      static_cast<u8>(raw.size() >> 16)};
  size_t at = 0;
  while (at < raw.size())
  {
    const size_t flag = out.size();
    out.push_back(0);
    for (int bit = 7; bit >= 0 && at < raw.size(); --bit)
    {
      size_t run = 0;
      while (at > 0 && at + run < raw.size() && run < 18 && raw[at + run] == raw[at - 1])
        ++run;
      if (run >= 3)
      {
        out[flag] |= 1 << bit;
        out.push_back(static_cast<u8>((run - 3) << 4));
        out.push_back(0);
        at += run;
      }
      else
      {
        out.push_back(raw[at++]);
      }
    }
  }
  return out;
}

struct FakeRom
{
  std::vector<u8> bytes = std::vector<u8>(0x10000);

  FakeRom()
  {
    std::memcpy(&bytes[0xAC], "BPEE", 4);
    Put32(bytes, 0x128, BASE + 0x1000);
    Put32(bytes, 0x130, BASE + 0x2000);
    Put32(bytes, 0x138, BASE + 0x3000);
    Put32(bytes, 0x13C, BASE + 0x4000);
    Put32(bytes, 0x140, BASE + 0x5000);

    std::vector<u8> palette(32);
    palette[2] = 0x1F;  // colour 1: red
    palette[4] = 0xE0;  // colour 2: green
    palette[5] = 0x03;

    // Front picture: pixel (0, 0) is colour 1 and pixel (9, 40) is colour 2.
    std::vector<u8> tiles(4096);
    tiles[0] = 0x01;
    tiles[((40 / 8) * 8 + 1) * 32 + 0] = 0x20;
    Store(0x6000, Pack(tiles));
    Store(0x8000, Pack(palette));
    Put32(bytes, 0x1000 + SPECIES * 8, BASE + 0x6000);
    Put32(bytes, 0x2000 + SPECIES * 8, BASE + 0x8000);

    // Icon: pixel (31, 31) is colour 1 of palette 2.
    bytes[0x9000 + 511] = 0x10;
    Put32(bytes, 0x3000 + SPECIES * 4, BASE + 0x9000);
    bytes[0x4000 + SPECIES] = 2;
    Put32(bytes, 0x5000 + 2 * 8, BASE + 0xA000);
    Store(0xA000, palette);
  }

  void Store(u32 at, const std::vector<u8>& data) { std::ranges::copy(data, &bytes[at]); }

  std::optional<Gen3Sprites> Open() const
  {
    return Gen3Sprites::Open([this](u32 offset, u8* out, size_t size) {
      if (u64{offset} + size > bytes.size())
        return false;
      std::copy_n(&bytes[offset], size, out);
      return true;
    });
  }
};
}  // namespace

TEST(TeamScreens, SpritesDecode)
{
  const FakeRom rom;
  const auto sprites = rom.Open();
  ASSERT_TRUE(sprites);
  const auto front = sprites->FrontPicture(SPECIES);
  ASSERT_TRUE(front);
  ASSERT_EQ(front->argb.size(), 64u * 64u);
  EXPECT_EQ(front->argb[0], 0xFFFF0000u);
  EXPECT_EQ(front->argb[40 * 64 + 9], 0xFF00FF00u);
  EXPECT_EQ(std::ranges::count(front->argb, 0u), 64 * 64 - 2);
  EXPECT_EQ(front->bottom, 41);

  const auto icon = sprites->Icon(SPECIES);
  ASSERT_TRUE(icon);
  ASSERT_EQ(icon->argb.size(), 32u * 32u);
  EXPECT_EQ(icon->argb.back(), 0xFFFF0000u);
  EXPECT_EQ(icon->bottom, 32);
}

TEST(TeamScreens, SpritesRefuseBadData)
{
  const FakeRom good;
  const auto sprites = good.Open();
  ASSERT_TRUE(sprites);
  for (const int species : {-1, 0, 1, 411, 412, 100000})
  {
    EXPECT_FALSE(sprites->FrontPicture(species));
    EXPECT_FALSE(sprites->Icon(species));
  }

  FakeRom other_game;
  other_game.bytes[0xAE] = 'R';
  EXPECT_FALSE(other_game.Open());

  FakeRom bad_table;
  Put32(bad_table.bytes, 0x128, 0x12345678);
  EXPECT_FALSE(bad_table.Open());

  FakeRom not_packed;
  not_packed.bytes[0x6000] = 0x11;
  EXPECT_FALSE(not_packed.Open()->FrontPicture(SPECIES));

  FakeRom copies_from_nowhere;
  copies_from_nowhere.bytes[0x6004] = 0x80;
  copies_from_nowhere.bytes[0x6005] = 0x0F;
  copies_from_nowhere.bytes[0x6006] = 0xFF;
  EXPECT_FALSE(copies_from_nowhere.Open()->FrontPicture(SPECIES));

  FakeRom cut_short;
  cut_short.bytes.resize(0x6010);
  EXPECT_FALSE(cut_short.Open()->FrontPicture(SPECIES));

  FakeRom bad_palette;
  bad_palette.bytes[0x4000 + SPECIES] = 6;
  EXPECT_FALSE(bad_palette.Open()->Icon(SPECIES));
}

// With ORRELINK_TEST_ROM set to an Emerald ROM, every species must give both pictures.
TEST(TeamScreens, SpritesOfARealRom)
{
  const char* const path = std::getenv("ORRELINK_TEST_ROM");
  if (!path)
    GTEST_SKIP();
  const auto sprites = Gen3Sprites::OpenFile(path);
  ASSERT_TRUE(sprites);
  const Gen3Data data = LoadData();
  for (const auto& [name, species] : data.GetSpecies())
  {
    const auto front = sprites->FrontPicture(species.id);
    const auto icon = sprites->Icon(species.id);
    ASSERT_TRUE(front && icon) << name;
    EXPECT_GT(front->bottom, 16) << name;
    EXPECT_GT(icon->bottom, 8) << name;
  }
}

TEST(TeamScreens, SampleTeams)
{
  const Gen3Data data = LoadData();
  const auto teams = LoadSampleTeams(XDNETPLAY_SYS_DIR "SampleTeams/");
  EXPECT_EQ(teams.size(), 25u);
  std::set<std::string> names;
  for (const SampleTeam& team : teams)
  {
    SCOPED_TRACE(team.name);
    EXPECT_TRUE(names.insert(team.name).second);
    EXPECT_FALSE(team.author.empty());
    EXPECT_TRUE(team.source.starts_with("https://pokepast.es/"));
    const TeamView view = MakeTeamView(team.text, FormatRules::FORMAT_ORRE_COLOSSEUM, data);
    EXPECT_TRUE(view.has_rules);
    EXPECT_TRUE(view.ok) << view.reason;
    EXPECT_EQ(view.mons.size(), 6u);
    for (const TeamMonView& mon : view.mons)
    {
      SCOPED_TRACE(mon.name);
      EXPECT_NE(mon.species, 0);
      EXPECT_FALSE(mon.types.empty());
      EXPECT_FALSE(mon.item.empty());
      EXPECT_TRUE(data.ItemId(mon.item)) << mon.item;
      EXPECT_TRUE(data.AbilityId(mon.ability)) << mon.ability;
      EXPECT_TRUE(data.FindNature(mon.nature)) << mon.nature;
      EXPECT_EQ(mon.moves.size(), 4u);
      for (const std::string& move : mon.moves)
        EXPECT_TRUE(data.MoveId(move) || move.starts_with("Hidden Power")) << move;
    }
  }
  EXPECT_TRUE(LoadSampleTeams(XDNETPLAY_SYS_DIR "nothing here/").empty());
}

TEST(TeamScreens, TeamSummary)
{
  const Gen3Data data = LoadData();
  const TeamView view = MakeTeamView("Rocky (Metagross) @ Quick Claw\n"
                                     "Ability: Clear Body\n"
                                     "EVs: 180 HP / 252 Atk / 76 Spe\n"
                                     "Adamant Nature\n"
                                     "- Meteor Mash\n"
                                     "- Protect\n"
                                     "\n"
                                     "Notamon\n"
                                     "- Tackle\n",
                                     FormatRules::FORMAT_FREE, data);
  EXPECT_FALSE(view.has_rules);
  ASSERT_EQ(view.mons.size(), 2u);
  const TeamMonView& mon = view.mons[0];
  EXPECT_EQ(mon.name, "Metagross");
  EXPECT_EQ(mon.nickname, "Rocky");
  EXPECT_EQ(mon.types, (std::vector<std::string>{"Steel", "Psychic"}));
  EXPECT_EQ(mon.stats, (std::array<int, 6>{346, 405, 296, 203, 216, 195}));
  EXPECT_EQ(mon.nature_plus, 1);
  EXPECT_EQ(mon.nature_minus, 3);
  EXPECT_EQ(view.mons[1].species, 0);
  EXPECT_TRUE(MakeTeamView("", FormatRules::FORMAT_ORRE_COLOSSEUM, data).mons.empty());
}

TEST(TeamScreens, TrainerFacesRejectBrokenArchives)
{
  EXPECT_FALSE(TrainerFaces::FromArchive({}).has_value());
  EXPECT_FALSE(TrainerFaces::FromArchive(std::vector<u8>(0x100)).has_value());
  // A directory that points outside the file.
  std::vector<u8> archive(0x100, 0xFF);
  std::memcpy(archive.data(), "FSYS", 4);
  const auto faces = TrainerFaces::FromArchive(archive);
  ASSERT_TRUE(faces.has_value());
  EXPECT_FALSE(faces->Face(1).has_value());
}

// With a real disc at hand: every model said to have a portrait has one, and no other.
TEST(TeamScreens, TrainerFacesOfRealDisc)
{
  const char* const path = std::getenv("ORRELINK_TEST_DISC");
  if (!path)
    GTEST_SKIP();
  const auto faces = TrainerFaces::OpenDisc(path);
  ASSERT_TRUE(faces.has_value());
  for (const auto& option : BattleCustomizer::ModelTable())
    EXPECT_EQ(faces->Face(option.id).has_value(), BattleCustomizer::ModelHasPortrait(option.id));
}
