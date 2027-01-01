// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include "Core/XDPractice/PracticeBot.h"
#include "Core/XDPractice/PracticeSingles.h"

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
// Field(), Word(), Answer() and Tap() belong to one thread. Think() may overlap Tap(), and Field()
// unless EndsBattle() says so.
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
// Whether a word a GBA sent is a choice: [move slot or party index, target, 1 = fight, 2 = switch
// or 3 = give up, 0]. The same GBA also reports held buttons (0xAA first) and acknowledges
// questions.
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
  Start,
};

// A question for a choice as XD sends it, before anything is made of it.
struct Asked
{
  // One of the bot's own. Their order is the one of the battle, whose numbers a switch names.
  struct Member
  {
    int place = 0;  // in the save
    int hp = 0;
    int item = 0;  // as the GBA games number them
    std::array<int, 4> moves{};
    std::array<int, 4> pp{};
  };
  enum class Place : std::uint8_t
  {
    Bench,
    Fainted,
    InBattle,
    ComingIn,  // the partner has just been told to switch to it
  };
  // What stands on a position: GBA 1's, then GBA 2's, but for the one asked about.
  struct Position
  {
    int species = 0;
    int max_hp = 0;
  };

  bool doubles = false;
  int slot = 0;            // which of its two positions is asked, 0 in singles
  bool replacing = false;  // somebody has to come in
  int species = 0;         // of the one that is asked about, GBA number
  std::vector<Member> party;
  std::array<Place, 6> places{};
  // Why a move of the one that is asked about cannot be chosen: 0 = it can, 5 = Choice Band,
  // 6 = no PP or no move.
  std::array<int, 4> blocked{};
  bool only_struggle = false;
  // Why it cannot leave: 0 = it can, 1 = a move, 2 = Shadow Tag, 3 = Magnet Pull, 4 = Arena Trap.
  int trap = 0;
  std::vector<Position> positions;
};
// The length in bytes of the question that starts with these, or 0 when it is none. Needs 8 bytes.
size_t QuestionSize(std::span<const std::uint8_t> block);
std::optional<Asked> ReadQuestion(std::span<const std::uint8_t> block);
// The bot's view of one of its own, at full health.
Mon OwnMon(const TeamMon& mon);

// What the bot weighed for an answer, for a log. The bot's own side is the first of `state`.
struct Thought
{
  State state;
  int turn = 0;
  bool replacing = false;
  std::vector<Line> lines;  // the best first
  Actions chosen;
};

class Session
{
public:
  // `foes`: the species of the other side's team as far as they are known, GBA numbers.
  // `gba`: which of the two in the battle the bot plays, 1 or 2.
  Session(std::vector<TeamMon> team, std::vector<int> foes, std::uint32_t seed,
          Format format = Format::OrreColosseum, int gba = 2);

  void Field(const ReadByte& read);
  // Whether the next Field() forgets the battle, and with it what Think() may be writing.
  bool EndsBattle(const ReadByte& read) const;
  bool Word(const std::uint8_t* word, const ReadByte& read);
  void Think();
  bool Answer(std::uint8_t* word);
  // Whether XD waits for the bot.
  bool IsAsked() const { return m_asked || m_picking > 0; }
  Key Tap(std::uint64_t milliseconds);

  // Keeps what Think() weighed until it is taken. Not while it thinks.
  void KeepThoughts() { m_keeps_thoughts = true; }
  std::optional<Thought> TakeThought() { return std::exchange(m_thought, std::nullopt); }

  // Party indexes in the order the bot would bring them, all of the team. In Doubles OU XD never
  // asks: the team is then written to the save in this order, the leads first.
  std::vector<int> ChooseOrder(std::uint32_t seed, bool singles = false) const;

  // For logs and tests.
  const State& GetState() const { return m_question.state; }
  // What the engine of single battles was given.
  const Singles::State& GetSingles() const { return m_question.singles; }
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
  // What a player could have written down about a Pokemon over the battle, for single battles.
  struct Known
  {
    int species = 0;
    bool been_out = false;
    std::vector<int> moves;  // used
    std::vector<int> spent;  // PP each of them has cost
    Status status = Healthy;
    bool left_ill = false;  // went back with a status
    int sleep_turns = 0;
    bool resting = false;
    int ability = 0;          // once shown
    std::optional<int> item;  // once shown, 0 = none; by the games' number
    bool no_choice_band = false;
    bool no_leftovers = false;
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

    // For single battles.
    int hp = 0;
    std::array<int, 4> move_pp{};
    int item = -1;             // what it really holds; not for the other side's eyes
    int weather = 0;           // XD's, when it came in
    int used = 0;              // move, with this item
    bool new_item = false;     // got through Trick
    bool hurt = false;         // all through this turn
    bool acted = false;        // had its move, or came in, since the last question for a turn
    bool fell_at_end = false;  // of a turn, and not by a move
    bool came_at_end = false;  // of a turn, for one that fell so
    bool passing = false;      // asked who Baton Pass brings in
    int attack_stage = 6;      // as XD counts
    // XD points at whose item or ability has just shown, and leaves it so for a while.
    bool item_told = true, ability_told = true;
  };
  struct SideEffects
  {
    int reflect_until = -1, light_screen_until = -1, safeguard_until = -1;
    int switched_turn = -1;  // a Pokemon was changed by choice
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
    Asked asked;
    std::vector<int> members;  // of asked.party: the index in the team
    State state;
    Singles::State singles;  // filled in single battles only
    bool passing = false;    // Baton Pass: the one that is asked about still stands
    std::array<bool, 2> needed{};
    bool open = false;
    int turn = 0;
    std::uint32_t seed = 0;
  };

  bool IsOwn(int position) const { return position / 2 == m_side; }
  void Enter(int position, std::uint32_t pokemon, int species, const ReadByte& read);
  void Settle();
  float SpeedOfLead(int position, int species) const;
  // For single battles: takes down what the Pokemon on a position shows.
  void Follow(int position, const ReadByte& read);
  Known& KnownOf(int side, int species);
  void AskSingles(const ReadByte& read);
  void Remember(const std::uint8_t* word);
  void StartBlock();
  bool Ask(const ReadByte& read);
  std::vector<int> FindMembers(const Asked& asked) const;
  Key TapPick(std::uint64_t waited) const;
  Key TapReplacement(size_t step) const;
  // The first move the GBA lets the bot use for the question, or -1.
  int FirstUsableMove() const;
  bool Replace(std::uint8_t* word) const;
  void GiveLegal(std::uint8_t* word) const;
  // The engine of single battles is called in these two places only.
  Action ChooseSingle(const Question& question, std::vector<Line>* weighed) const;
  std::vector<int> OrderSingle(std::uint32_t seed) const;

  std::vector<TeamMon> m_team;
  std::vector<int> m_foes;
  std::uint32_t m_seed;
  Format m_format;
  int m_side;  // 0 = GBA 1, 1 = GBA 2; XD numbers positions and targets in this order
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
  std::array<std::vector<Known>, 2> m_known;  // by XD's sides
  std::array<Singles::Past, 16> m_past{};     // the bot's own choices, by turn
  LastMove m_last;
  Weather m_weather = Weather::None;
  int m_weather_until = -1;  // the turn it ends
  float m_lead_speed = 0;    // of the lead that brought it

  Question m_question;
  // The plan for both of the bot's positions, and the turn it was made for.
  std::optional<Actions> m_plan;
  int m_plan_turn = -1;
  bool m_plan_switching = false;
  bool m_keeps_thoughts = false;
  std::optional<Thought> m_thought;
  // XD's wish for a team: how many Pokemon it gets, 0 = none open, and how many may be entered.
  bool m_pick_next = false;
  int m_picking = 0;
  int m_pick_least = 0, m_pick_most = 0;
  bool m_pick_singles = false;
  int m_picked = 0;   // on the GBA so far
  int m_reports = 0;  // that the GBA sent about it
  bool m_taken_back = false;  // the last of them
  int m_picks_made = 0;
  // For Tap(): whether XD waits for a choice, and when what it waits for last changed.
  bool m_asked = false;
  int m_waits = 0;
  int m_tapped_wait = -1;
  std::uint64_t m_tap_since = 0;
};
}  // namespace XDNetplay::Bot
