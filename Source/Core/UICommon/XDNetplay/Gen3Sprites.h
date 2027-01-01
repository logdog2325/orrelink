// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "Common/CommonTypes.h"

namespace XDNetplay
{
// Pokemon pictures read from the player's own Emerald ROM. OrreLink ships none of them. Every
// read is bounds-checked; anything that does not look right gives no picture, and the screens
// then show names only.
class Gen3Sprites
{
public:
  struct Image
  {
    int width = 0;
    int height = 0;
    std::vector<u32> argb;  // 0xAARRGGBB, rows from the top; the background is transparent
    int bottom = 0;         // rows down to and including the lowest visible one
  };

  // Copies `size` bytes at `offset` of the ROM, or returns false.
  using Reader = std::function<bool(u32 offset, u8* out, size_t size)>;

  // std::nullopt when this is not an Emerald ROM with the expected tables.
  static std::optional<Gen3Sprites> Open(Reader reader);
  static std::optional<Gen3Sprites> OpenFile(const std::string& path);

  // `species` is the games' internal id (Gen3Data::Species::id).
  std::optional<Image> FrontPicture(int species) const;  // 64x64
  std::optional<Image> Icon(int species) const;          // 32x32

private:
  explicit Gen3Sprites(Reader reader) : m_read(std::move(reader)) {}

  std::optional<u32> ReadPointer(u32 offset) const;
  std::optional<std::vector<u8>> ReadCompressed(u32 offset, size_t needed) const;

  Reader m_read;
  u32 m_front_pictures = 0;
  u32 m_palettes = 0;
  u32 m_icons = 0;
  u32 m_icon_palette_ids = 0;
  u32 m_icon_palettes = 0;
};
}  // namespace XDNetplay
