// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <string>
#include <vector>

// "Watch a battle" of the launchers: XD offline with the practice bot on both GBAs. Each has a save
// of its own in <User>/XDNetplay/Practice/, so none of the player's saves is used. The teams,
// trainers, music and location are the MAIN_XD_WATCH_* settings; the format is the launcher's. XD's
// own menus are left to the player, with the GameCube controller on port 1.
namespace XDNetplay::WatchBattle
{
// The trainers of GBA 1 and GBA 2. Never the same: the log and the game tell them apart by these.
constexpr std::array<const char*, 2> NAMES{"CHOBOT", "CHOBOT2"};
constexpr std::array<int, 2> DEFAULT_MODELS{0x36, 0x2A};  // Chobin, Robo Groudon

// Sets the next boot up as a watched battle. Call it right before BattleCustomizer::PrepareForStart,
// with no game running and no room open. false with *error for the player when it cannot be done;
// nothing is armed then. PracticeBattle::Cancel() takes it back, as does the end of the game.
bool Prepare(std::string* error);

// Whether a watched battle is running: only then is there an "End battle".
bool IsRunning();
// The names of the two teams, a random one's too, from Prepare() to the end of the battle; else
// none. Host thread.
std::vector<std::string> TeamNames();
// "End battle": stops the game, and with that writes the log. Does nothing and returns false unless
// IsRunning(). Host thread.
bool End();
}  // namespace XDNetplay::WatchBattle
