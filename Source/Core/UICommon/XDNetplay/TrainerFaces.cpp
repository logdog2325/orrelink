// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "UICommon/XDNetplay/TrainerFaces.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <memory>
#include <string_view>
#include <utility>

#include "DiscIO/DiscExtractor.h"
#include "DiscIO/Filesystem.h"
#include "DiscIO/Volume.h"

namespace XDNetplay
{
namespace
{
constexpr std::string_view ARCHIVE = "chara_big.fsys";
constexpr u32 MAX_ARCHIVE = 0x400000;
constexpr u32 MAX_ENTRIES = 1000;

// The game's own table (28 records in toolbattle_menu) by file name.
constexpr std::pair<int, std::string_view> FACES[] = {
    {0x01, "rinto_0101"},       {0x04, "gba_emr_f_0101"}, {0x05, "gba_emr_m_0101"},
    {0x06, "gba_fl_f_0101"},    {0x07, "gba_fl_m_0101"},  {0x08, "gba_rs_f_0101"},
    {0x09, "gba_rs_m_0101"},    {0x16, "sailor2_0101"},   {0x19, "baba1_0101"},
    {0x1B, "caster_a_0101"},    {0x24, "hunter_m_0101"},  {0x25, "ippan_f_0101"},
    {0x26, "ippan_m_0101"},     {0x27, "jiji1_0101"},     {0x28, "jiji2_0101"},
    {0x2C, "niku_f_0101"},      {0x2D, "niku_m_0101"},    {0x2F, "ojisan1_0101"},
    {0x30, "research2_m_0101"}, {0x31, "rider_m_0101"},   {0x32, "sailor1_0101"},
    {0x37, "thief_f_0101"},     {0x38, "thief_f_1101"},   {0x39, "thief_m_0101"},
    {0x3B, "trainer_f_0101"},   {0x3C, "trainer_m_0101"}, {0x3F, "worker_0101"},
};

// A picture: a header with the size and the palette's place, 8-bit pixels in tiles of 8x4, then
// 256 RGB5A3 colours.
constexpr u32 PIXELS = 0x80;
constexpr u32 TILED_HEIGHT = (TrainerFaces::HEIGHT + 3) / 4 * 4;
constexpr u32 PALETTE = PIXELS + TrainerFaces::WIDTH * TILED_HEIGHT;
constexpr u32 PICTURE_SIZE = PALETTE + 256 * 2;

bool Fits(const std::vector<u8>& data, size_t offset, size_t size)
{
  return offset <= data.size() && size <= data.size() - offset;
}

u32 Be16(const u8* p)
{
  return u32{p[0]} << 8 | p[1];
}

std::optional<u32> Be32(const std::vector<u8>& data, size_t offset)
{
  if (!Fits(data, offset, 4))
    return std::nullopt;
  return Be16(&data[offset]) << 16 | Be16(&data[offset + 2]);
}

std::optional<std::vector<u8>> Unpack(const std::vector<u8>& data, size_t offset, size_t size)
{
  if (!Fits(data, offset, size) || size < 16 || std::memcmp(&data[offset], "LZSS", 4) != 0)
    return std::nullopt;
  if (Be32(data, offset + 4) != PICTURE_SIZE)
    return std::nullopt;

  const size_t end = offset + size;
  size_t at = offset + 16;
  std::vector<u8> out;
  out.reserve(PICTURE_SIZE);
  std::array<u8, 0x1000> window{};
  size_t head = 0xFEE;
  const auto put = [&](u8 value) {
    out.push_back(value);
    window[head] = value;
    head = (head + 1) % window.size();
  };
  while (out.size() < PICTURE_SIZE)
  {
    if (at >= end)
      return std::nullopt;
    const u8 flags = data[at++];
    for (int bit = 0; bit < 8 && out.size() < PICTURE_SIZE; ++bit)
    {
      if ((flags >> bit) & 1)
      {
        if (at >= end)
          return std::nullopt;
        put(data[at++]);
        continue;
      }
      if (end - at < 2)
        return std::nullopt;
      const size_t from = data[at] | (data[at + 1] & 0xF0) << 4;
      const int count = (data[at + 1] & 0xF) + 3;
      at += 2;
      for (int i = 0; i < count && out.size() < PICTURE_SIZE; ++i)
        put(window[(from + i) % window.size()]);
    }
  }
  return out;
}

u32 ToArgb(u32 color)
{
  const auto scale = [&](int shift, u32 mask) { return ((color >> shift) & mask) * 255 / mask; };
  if (color & 0x8000)
    return 0xFF000000 | scale(10, 31) << 16 | scale(5, 31) << 8 | scale(0, 31);
  return scale(12, 7) << 24 | scale(8, 15) << 16 | scale(4, 15) << 8 | scale(0, 15);
}
}  // namespace

std::optional<TrainerFaces> TrainerFaces::OpenDisc(const std::string& path)
{
  const std::unique_ptr<DiscIO::Volume> volume = DiscIO::CreateVolume(path);
  if (!volume)
    return std::nullopt;
  const DiscIO::Partition partition = volume->GetGamePartition();
  const DiscIO::FileSystem* const files = volume->GetFileSystem(partition);
  if (!files)
    return std::nullopt;
  const std::unique_ptr<DiscIO::FileInfo> info = files->FindFileInfo(ARCHIVE);
  if (!info || info->IsDirectory() || info->GetSize() > MAX_ARCHIVE)
    return std::nullopt;
  std::vector<u8> archive(info->GetSize());
  if (DiscIO::ReadFile(*volume, partition, info.get(), archive.data(), archive.size()) !=
      archive.size())
  {
    return std::nullopt;
  }
  return FromArchive(std::move(archive));
}

std::optional<TrainerFaces> TrainerFaces::FromArchive(std::vector<u8> archive)
{
  if (!Fits(archive, 0, 0x60) || std::memcmp(archive.data(), "FSYS", 4) != 0)
    return std::nullopt;
  return TrainerFaces(std::move(archive));
}

std::optional<Gen3Sprites::Image> TrainerFaces::Face(int model_id) const
{
  const auto* const face =
      std::ranges::find(FACES, model_id, [](const auto& f) { return f.first; });
  if (face == std::end(FACES))
    return std::nullopt;
  const std::string name = "charaface_big_l_" + std::string(face->second);

  const u32 count = std::min(Be32(m_archive, 0xC).value_or(0), MAX_ENTRIES);
  const u32 table = Be32(m_archive, 0x40).value_or(0);
  for (u32 i = 0; i < count; ++i)
  {
    const auto entry = Be32(m_archive, size_t{table} + i * 4);
    if (!entry || !Fits(m_archive, *entry, 0x28))
      return std::nullopt;
    const size_t name_at = *Be32(m_archive, size_t{*entry} + 0x24);
    if (!Fits(m_archive, name_at, name.size() + 1) ||
        std::memcmp(&m_archive[name_at], name.c_str(), name.size() + 1) != 0)
    {
      continue;
    }

    const auto picture = Unpack(m_archive, *Be32(m_archive, size_t{*entry} + 4),
                                *Be32(m_archive, size_t{*entry} + 0x14));
    if (!picture || Be16(picture->data()) != WIDTH || Be16(picture->data() + 2) != HEIGHT ||
        Be32(*picture, 0x48) != PALETTE)
    {
      return std::nullopt;
    }
    Gen3Sprites::Image image;
    image.width = WIDTH;
    image.height = HEIGHT;
    image.bottom = HEIGHT;
    image.argb.resize(size_t{WIDTH} * HEIGHT);
    for (u32 y = 0; y < HEIGHT; ++y)
    {
      for (u32 x = 0; x < WIDTH; ++x)
      {
        const u32 at = PIXELS + y / 4 * 4 * WIDTH + x / 8 * 32 + y % 4 * 8 + x % 8;
        image.argb[y * WIDTH + x] = ToArgb(Be16(&(*picture)[PALETTE + (*picture)[at] * 2]));
      }
    }
    return image;
  }
  return std::nullopt;
}
}  // namespace XDNetplay
