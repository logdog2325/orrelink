// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "UICommon/XDNetplay/Gen3Sprites.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <memory>
#include <mutex>
#include <span>
#include <utility>

#include "Common/IOFile.h"

namespace XDNetplay
{
namespace
{
// The games' own header lists where these tables are, so the offsets hold for every language.
constexpr u32 GAME_CODE_OFFSET = 0xAC;
constexpr u32 FRONT_PICTURES = 0x128;
constexpr u32 PALETTES = 0x130;
constexpr u32 ICONS = 0x138;
constexpr u32 ICON_PALETTE_IDS = 0x13C;
constexpr u32 ICON_PALETTES = 0x140;

constexpr u32 ROM_BASE = 0x08000000;
constexpr u32 ROM_LIMIT = 0x02000000;
constexpr int SPECIES_LIMIT = 412;  // internal ids 1..411
constexpr u8 ICON_PALETTE_COUNT = 6;

constexpr size_t TILE_SIZE = 32;
constexpr size_t PALETTE_SIZE = 32;
constexpr size_t MAX_UNPACKED = 0x10000;

u32 Le32(const u8* p)
{
  return u32{p[0]} | u32{p[1]} << 8 | u32{p[2]} << 16 | u32{p[3]} << 24;
}

u32 Expand(u32 five_bits)
{
  return five_bits * 255 / 31;
}

Gen3Sprites::Image Decode(std::span<const u8> tiles, std::span<const u8> palette, int size)
{
  Gen3Sprites::Image image;
  image.width = size;
  image.height = size;
  image.argb.resize(static_cast<size_t>(size) * size);
  for (int y = 0; y < size; ++y)
  {
    for (int x = 0; x < size; ++x)
    {
      const size_t tile = static_cast<size_t>(y / 8) * (size / 8) + x / 8;
      const u8 pair = tiles[tile * TILE_SIZE + (y % 8) * 4 + (x % 8) / 2];
      const u32 index = (x & 1) ? pair >> 4 : pair & 0xF;
      if (index == 0)
        continue;
      const u32 colour = u32{palette[index * 2]} | u32{palette[index * 2 + 1]} << 8;
      image.argb[static_cast<size_t>(y) * size + x] = 0xFF000000 | Expand(colour & 31) << 16 |
                                                      Expand(colour >> 5 & 31) << 8 |
                                                      Expand(colour >> 10 & 31);
      image.bottom = y + 1;
    }
  }
  return image;
}
}  // namespace

std::optional<Gen3Sprites> Gen3Sprites::Open(Reader reader)
{
  std::array<u8, 3> code{};
  if (!reader || !reader(GAME_CODE_OFFSET, code.data(), code.size()) ||
      std::memcmp(code.data(), "BPE", code.size()) != 0)
  {
    return std::nullopt;
  }

  Gen3Sprites sprites(std::move(reader));
  const auto table = [&sprites](u32 offset, u32* out) {
    const std::optional<u32> address = sprites.ReadPointer(offset);
    *out = address.value_or(0);
    return address.has_value();
  };
  if (!table(FRONT_PICTURES, &sprites.m_front_pictures) || !table(PALETTES, &sprites.m_palettes) ||
      !table(ICONS, &sprites.m_icons) || !table(ICON_PALETTE_IDS, &sprites.m_icon_palette_ids) ||
      !table(ICON_PALETTES, &sprites.m_icon_palettes))
  {
    return std::nullopt;
  }
  return sprites;
}

std::optional<Gen3Sprites> Gen3Sprites::OpenFile(const std::string& path)
{
  if (path.empty())
    return std::nullopt;
  struct Source
  {
    std::mutex mutex;
    File::IOFile file;
  };
  auto source = std::make_shared<Source>();
  source->file.Open(path, "rb");
  if (!source->file)
    return std::nullopt;
  const u64 file_size = source->file.GetSize();
  return Open([source, file_size](u32 offset, u8* out, size_t size) {
    std::lock_guard lock(source->mutex);
    return u64{offset} + size <= file_size && source->file.Seek(offset, File::SeekOrigin::Begin) &&
           source->file.ReadBytes(out, size);
  });
}

std::optional<u32> Gen3Sprites::ReadPointer(u32 offset) const
{
  std::array<u8, 4> raw{};
  if (!m_read(offset, raw.data(), raw.size()))
    return std::nullopt;
  const u32 address = Le32(raw.data());
  if (address <= ROM_BASE || address >= ROM_BASE + ROM_LIMIT)
    return std::nullopt;
  return address - ROM_BASE;
}

// The GBA BIOS's LZ77 format: 0x10, a 24-bit size, then flag bytes, each for eight items that
// are a plain byte or a copy of earlier output.
std::optional<std::vector<u8>> Gen3Sprites::ReadCompressed(u32 offset, size_t needed) const
{
  std::array<u8, 4> header{};
  if (!m_read(offset, header.data(), header.size()) || header[0] != 0x10)
    return std::nullopt;
  const size_t size = Le32(header.data()) >> 8;
  if (size < needed || size > MAX_UNPACKED)
    return std::nullopt;
  offset += static_cast<u32>(header.size());

  std::array<u8, 256> buffer;
  size_t buffered = 0;
  size_t used = 0;
  const auto next = [&](u8* out) {
    if (used == buffered)
    {
      // The end of the ROM may be closer than a full buffer.
      buffered = buffer.size();
      while (buffered != 0 && !m_read(offset, buffer.data(), buffered))
        buffered /= 2;
      offset += static_cast<u32>(buffered);
      used = 0;
      if (buffered == 0)
        return false;
    }
    *out = buffer[used++];
    return true;
  };

  std::vector<u8> out;
  out.reserve(needed);
  while (out.size() < needed)
  {
    u8 flags = 0;
    if (!next(&flags))
      return std::nullopt;
    for (int bit = 7; bit >= 0 && out.size() < needed; --bit)
    {
      u8 first = 0;
      if (!next(&first))
        return std::nullopt;
      if ((flags >> bit & 1) == 0)
      {
        out.push_back(first);
        continue;
      }
      u8 second = 0;
      if (!next(&second))
        return std::nullopt;
      const size_t distance = (size_t{first & 0xFu} << 8 | second) + 1;
      if (distance > out.size())
        return std::nullopt;
      for (int count = (first >> 4) + 3; count > 0 && out.size() < needed; --count)
        out.push_back(out[out.size() - distance]);
    }
  }
  return out;
}

std::optional<Gen3Sprites::Image> Gen3Sprites::FrontPicture(int species) const
{
  if (species <= 0 || species >= SPECIES_LIMIT)
    return std::nullopt;
  constexpr int SIZE = 64;
  const std::optional<u32> picture = ReadPointer(m_front_pictures + species * 8);
  const std::optional<u32> palette = ReadPointer(m_palettes + species * 8);
  if (!picture || !palette)
    return std::nullopt;
  const auto tiles = ReadCompressed(*picture, SIZE * SIZE / 2);
  const auto colours = ReadCompressed(*palette, PALETTE_SIZE);
  if (!tiles || !colours)
    return std::nullopt;
  return Decode(*tiles, *colours, SIZE);
}

std::optional<Gen3Sprites::Image> Gen3Sprites::Icon(int species) const
{
  if (species <= 0 || species >= SPECIES_LIMIT)
    return std::nullopt;
  constexpr int SIZE = 32;
  const std::optional<u32> icon = ReadPointer(m_icons + species * 4);
  u8 palette_id = 0;
  if (!icon || !m_read(m_icon_palette_ids + species, &palette_id, 1) ||
      palette_id >= ICON_PALETTE_COUNT)
  {
    return std::nullopt;
  }
  const std::optional<u32> palette = ReadPointer(m_icon_palettes + palette_id * 8);
  std::array<u8, SIZE * SIZE / 2> tiles{};
  std::array<u8, PALETTE_SIZE> colours{};
  if (!palette || !m_read(*icon, tiles.data(), tiles.size()) ||
      !m_read(*palette, colours.data(), colours.size()))
  {
    return std::nullopt;
  }
  return Decode(tiles, colours, SIZE);
}
}  // namespace XDNetplay
