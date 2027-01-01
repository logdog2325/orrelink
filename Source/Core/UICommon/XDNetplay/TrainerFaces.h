// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <optional>
#include <string>
#include <vector>

#include "Common/CommonTypes.h"
#include "UICommon/XDNetplay/Gen3Sprites.h"

namespace XDNetplay
{
// Trainer pictures read from the player's own Pokemon XD disc, the ones its team preview shows.
// OrreLink ships none of them. Every read is bounds-checked; anything that does not look right
// gives no picture.
class TrainerFaces
{
public:
  static constexpr int WIDTH = 200;
  static constexpr int HEIGHT = 150;

  // Reads the archive of pictures; std::nullopt when this is not a disc that has it.
  static std::optional<TrainerFaces> OpenDisc(const std::string& path);
  static std::optional<TrainerFaces> FromArchive(std::vector<u8> archive);

  // `model_id` is a BattleCustomizer::ModelTable() id. Only the models ModelHasPortrait() knows
  // have a picture.
  std::optional<Gen3Sprites::Image> Face(int model_id) const;

private:
  explicit TrainerFaces(std::vector<u8> archive) : m_archive(std::move(archive)) {}

  std::vector<u8> m_archive;
};
}  // namespace XDNetplay
