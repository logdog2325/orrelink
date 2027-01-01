// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

#include "Core/XDPractice/PracticeBot.h"

// Connects the practice bot to a running Pokemon XD (GXXE01) battle. The bot's GBA is a real one
// with the bot's team in its save, and Tap() says what to press on it. XD asks that GBA for the team
// and for each choice over the link; this follows the battle, and swaps the GBA's answer for the
// bot's own.
//
// Plain C++ like PracticeBot.h: the emulator hands in XD's memory and the link words.
//   every field          Field()
//   every word XD writes Word(); when it returns true a question is complete: call Think(), on any
//                        thread, before the answer below is read
//   every word XD reads  Answer(); replaces the four bytes when they answer that question
//   every time the GBA
//   asks for its buttons Tap(), once it runs the program XD sent it (before that, press nothing)
// Field(), Word(), Answer() and Tap() belong to one thread. Think() may overlap Field() only.
namespace XDNetplay::Bot
{
// Reads one byte of XD's memory (0x80000000 and up).
using ReadByte = std::function<std::uint8_t(std::uint32_t address)>;

// A Pokemon of the bot's own team, in the order of its save. Species, items, moves and abilities
// are numbered as the GBA games number them.
struct TeamMon
{
  int species = 0;
  int item = 0;
  int ability = 0;
  int max_hp = 1;
  std::array<int, 5> stats{};  // Attack, Defense, Sp. Atk, Sp. Def, Speed
  std::array<int, 4> moves{};
  std::array<int, 6> ivs{};  // HP, Attack, Defense, Speed, Sp. Atk, Sp. Def
};

int DexNumber(int species);
// Whether a word a GBA sent is a choice: [move slot or party index, target, 1 = fight or 2 = switch,
// 0]. The same GBA also reports held buttons (0xAA first) and acknowledges questions.
bool IsChoice(const std::uint8_t* word);
// Whether a word is the GBA's pick of `count` Pokemon to bring: a half-byte each, the low one first.
bool IsPick(const std::uint8_t* word, int count);

// What the bot presses on its GBA.
enum class Key : std::uint8_t
{
  None,
  A,
  B,
  Up,
  Down,
  Left,
  Right,
};
// The bot's view of one of its own, at full health.
Mon OwnMon(const TeamMon& mon);

class Session
{
public:
  // `foes`: the species of the other side's team as far as they are known, GBA numbers.
  Session(std::vector<TeamMon> team, std::vector<int> foes, std::uint32_t seed);

  void Field(const ReadByte& read);
  bool Word(const std::uint8_t* word, const ReadByte& read);
  void Think();
  bool Answer(std::uint8_t* word);
  // Whether XD waits for the bot.
  bool IsAsked() const { return m_asked || m_picking > 0; }
  Key Tap(std::uint64_t milliseconds);

  // Party indexes in the order the bot would bring them, all of the team.
  std::vector<int> ChooseOrder(std::uint32_t seed) const;

  // For logs and tests.
  const State& GetState() const { return m_question.state; }
  int GetAnswered() const { return m_answered; }
  int GetLeftToGba() const { return m_left_to_gba; }

private:
  // A Pokemon of the other side, as far as it has shown itself.
  struct Seen
  {
    int species = 0;
    int level = 100;
    int max_hp = 1;
    float hp = 1;
    Status status = Healthy;
    std::vector<int> moves;
  };
  // What is known about the Pokemon on one of the four positions since it came in.
  struct Position
  {
    std::uint32_t pokemon = 0;
    int species = 0;
    int pp = 0;
    int first_turn = -1;  // the first turn it could act in
    int last_move = 0;
    int protect_turn = -1;
    int recharge_turn = -1;
    int perish_turn = -1;
    int taunt_until = -1, confused_until = -1, held_until = -1;
    int encore_until = -1, encore_move = 0;
    int disable_until = -1, disable_move = 0;
    bool tormented = false;
    bool seeded = false;
    bool substitute = false;
    bool cannot_leave = false;
  };
  struct SideEffects
  {
    int reflect_until = -1, light_screen_until = -1, safeguard_until = -1;
  };
  struct LastMove
  {
    int actor = -1;
    int target = -1;
    int move = 0;
    int turn = 0;
    int target_hp = 0;
    std::uint32_t target_pokemon = 0;
    bool missed = false;
  };
  struct Question
  {
    State state;
    std::array<bool, 2> needed{};
    bool switching = false;
    bool open = false;
    int slot = 0;
    int turn = 0;
    bool doubles = true;
    std::uint32_t seed = 0;
  };

  void Enter(int position, std::uint32_t pokemon, int species, const ReadByte& read);
  void Settle();
  bool Ask(const ReadByte& read);

  std::vector<TeamMon> m_team;
  std::vector<int> m_foes;
  std::uint32_t m_seed;
  int m_turn = 0;
  int m_answered = 0;
  int m_left_to_gba = 0;

  std::vector<std::uint8_t> m_block;
  bool m_in_block = false;
  std::vector<std::uint8_t> m_last_question;

  std::array<Position, 4> m_positions;
  std::array<SideEffects, 2> m_sides;
  std::vector<Seen> m_seen;
  std::vector<Status> m_status;  // of the bot's team
  LastMove m_last;
  Weather m_weather = Weather::None;
  int m_weather_until = -1;  // 0 = it stays

  Question m_question;
  // The plan for both of the bot's positions, and the turn it was made for.
  std::optional<Actions> m_plan;
  int m_plan_turn = -1;
  bool m_plan_switching = false;
  // XD's wish for a team: how many Pokemon, 0 = none open.
  bool m_pick_next = false;
  int m_picking = 0;
  int m_picked = 0;   // on the GBA so far
  int m_reports = 0;  // that the GBA sent about it
  int m_picks_made = 0;
  // For Tap(): whether XD waits for a choice, and when what it waits for last changed.
  bool m_asked = false;
  int m_waits = 0;
  int m_tapped_wait = -1;
  std::uint64_t m_tap_since = 0;
  int m_sent_switch = -1;  // party index the first position switches to this turn
};
}  // namespace XDNetplay::Bot
