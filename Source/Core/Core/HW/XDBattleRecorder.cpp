// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "Core/HW/XDBattleRecorder.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <ctime>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <fmt/format.h>

#include "Common/CommonPaths.h"
#include "Common/FileUtil.h"
#include "Core/ConfigManager.h"
#include "Core/HW/GBAMoveNames.h"
#include "Core/HW/Memmap.h"
#include "Core/System.h"
#include "Core/XDPractice/PracticeBot.h"

namespace XDBattleRecorder
{
namespace
{
// XD (GXXE01) addresses and offsets. Battle floor: the current attacker, target and switch-in.
constexpr u32 FLOOR = 0x804A1730;
constexpr u32 FLOOR_TURN = FLOOR + 0x10;   // u16, the current turn
constexpr u32 FLOOR_PHASE = FLOOR + 0x12;  // u16, 0 outside a battle
constexpr u32 FLOOR_ATTACKER = FLOOR + 0xDDF4;
constexpr u32 FLOOR_TARGET = FLOOR + 0xDDF8;
constexpr u32 FLOOR_SWITCH = FLOOR + 0xDE00;
// The four battle positions: GBA 1's two, then GBA 2's. The second of each is unused in singles.
constexpr std::array<u32, 4> SLOTS{0x804A3324, 0x804A3BB8, 0x804AA214, 0x804AAAA8};
constexpr std::array<const char*, 4> SLOT_NAMES{"p1a", "p1b", "p2a", "p2b"};
// Trainer names (UTF-16, from each player's save): by side, then the side's second trainer in Multi.
constexpr u32 TRAINER_NAME = 0x804A17AC;
constexpr u32 TRAINER_NAME_SIDE_STEP = 0x6EF0;
constexpr u32 TRAINER_NAME_MULTI_STEP = 0x3744;
constexpr u32 SLOT_POKEMON = 4;      // -> battle Pokemon; its Pokemon data starts 4 bytes in
constexpr u32 SLOT_MOVE = 0x648;     // the move in progress
constexpr u32 SLOT_STAGES = 0x7B0;   // atk, def, spa, spd, spe, accuracy, evasion; 6 is neutral
constexpr u32 MOVE_ID = 4;           // u16
constexpr u32 MOVE_RESULT = 0x69;    // 0x45 once it missed or was blocked
constexpr u32 MOVE_CRIT = 0x98;      // 2 on a critical hit
constexpr u32 MON_SPECIES = 0;       // u16
constexpr u32 MON_HP = 4;            // u16
constexpr u32 MON_LEVEL = 0x11;
constexpr u32 MON_STATUS = 0x16;
constexpr u32 MON_NAME = 0x4E;       // UTF-16, 10 characters
constexpr u32 MON_MOVES = 0x80;      // u16, every 4 bytes for the four moves
constexpr u32 MON_PP = 0x82;         // u8, every 4 bytes for the four moves

constexpr u8 RESULT_MISSED = 0x45;
constexpr u16 MOVE_PROTECT = 182, MOVE_DETECT = 197;
constexpr u16 MOVE_HEAL_BELL = 215, MOVE_AROMATHERAPY = 312;
// Held items (Gen 3 item IDs) the record names when they act.
constexpr u16 ITEM_SITRUS_BERRY = 142;
constexpr u16 ITEM_WHITE_HERB = 180;
constexpr u16 ITEM_LEFTOVERS = 200;
// Pinch berries (a stat up at a quarter HP or less), by stage: atk, def, spa, spd, spe.
constexpr std::array<std::pair<u16, const char*>, 5> PINCH_BERRIES{{{168, "Liechi Berry"},
                                                                  {169, "Ganlon Berry"},
                                                                  {171, "Petaya Berry"},
                                                                  {172, "Apicot Berry"},
                                                                  {170, "Salac Berry"}}};
// The GBA link block XD sends at each choice, after a start word: 9 words, 85 for each of the
// side's Pokemon in battle (in its current order; HP, then at byte 8 the four move IDs) and 6 for
// each position. The first three bytes hold a half-byte per Pokemon, F for none, and byte 7 the
// number of positions: 4, or 2 in singles. Four Pokemon in doubles make 373 words.
constexpr size_t LINK_HEADER_WORDS = 9, LINK_MON_WORDS = 85, LINK_POSITION_WORDS = 6;
constexpr std::array<const char*, 7> STAGE_NAMES{"atk", "def",     "spa",    "spd",
                                                 "spe", "accuracy", "evasion"};
constexpr std::array<const char*, 7> STAGE_TEXT{"Attack",  "Defense",  "Sp. Atk", "Sp. Def",
                                                "Speed",   "accuracy", "evasion"};

struct SlotState
{
  u32 pokemon = 0;
  u16 species = 0;
  int hp = 0;
  u8 level = 0;
  u8 status = 0;
  int pp = 0;
  std::array<u16, 4> moves{};  // sorted
  std::array<u8, 7> stages{};
  std::string name;
};

// The attack in progress, until it is known whether its target lost HP.
struct Attack
{
  int target = 0;
  std::string who;
  std::string text_who;
  bool blocked = false;  // the target used Protect or Detect this turn
  size_t log_at = 0;     // where a line about it goes
  size_t text_at = 0;
};

struct Battle
{
  std::array<SlotState, 4> slots;
  std::array<std::string, 2> players;
  bool multi = false;
  std::array<size_t, 2> fainted{};
  std::optional<Attack> attack;
  std::string file;  // its records, without what follows the number
  int saved_turn = 0;
  std::array<std::vector<TeamMember>, 2> teams;
  std::set<std::pair<int, size_t>> items_used;  // side, team index
  std::array<std::map<std::array<u16, 4>, std::string>, 2> seen_moves;  // sorted moves -> name
  std::map<std::pair<u32, u16>, int> max_hp;  // by battle Pokemon and species: HP when first seen
  std::vector<std::string> log;
  std::vector<std::string> text;
  std::array<u16, 4> move_this_turn{};
  // Stat stages are kept per battle position, and XD clears the previous Pokemon's a moment after a
  // switch. Until then the position shows them: they are not the new Pokemon's own.
  std::array<std::optional<std::array<u8, 7>>, 4> stale_stages;
  std::array<int, 4> stale_fields{};
  int turn = 0;
  int acting = -1;
  bool crit_shown = false;
  bool result_shown = false;
  // For GetScore(): each team as last seen, and which of it the four positions hold.
  std::array<std::vector<ScoreMember>, 2> score;
  std::array<int, 4> score_member{-1, -1, -1, -1};
};

std::optional<Battle> s_battle;
std::mutex s_teams_mutex;
std::array<std::vector<TeamMember>, 2> s_teams;
// From the GBA link: each side's Pokemon in battle, by their moves, and whether it is a single
// battle. Guarded by s_teams_mutex.
std::array<std::vector<std::array<u16, 4>>, 2> s_brought;
// The places those have in the team.
std::array<std::vector<size_t>, 2> s_brought_places;
bool s_singles = false;
// Guarded by s_teams_mutex too.
std::optional<Watched> s_watched;
std::string s_options;
std::optional<std::array<ScoreSide, 2>> s_score;
std::array<std::optional<std::vector<u8>>, 4> s_link_block;
std::string s_session_stamp;
int s_battle_count = 0;

u32 Read32(const Memory::MemoryManager& mem, u32 address)
{
  return mem.Read_U32(address & 0x01FFFFFF);
}
u16 Read16(const Memory::MemoryManager& mem, u32 address)
{
  return mem.Read_U16(address & 0x01FFFFFF);
}
u8 Read8(const Memory::MemoryManager& mem, u32 address)
{
  return mem.Read_U8(address & 0x01FFFFFF);
}

bool IsRamPointer(u32 address)
{
  return address >= 0x80000000 && address < 0x81800000;
}

std::optional<int> SlotOf(u32 pointer)
{
  for (size_t i = 0; i < SLOTS.size(); ++i)
  {
    if (SLOTS[i] == pointer)
      return static_cast<int>(i);
  }
  return std::nullopt;
}

std::string ReadText(const Memory::MemoryManager& mem, u32 address)
{
  std::string text;
  for (u32 i = 0; i < 10; ++i)
  {
    const u16 c = Read16(mem, address + i * 2);
    if (c == 0)
      break;
    // These go into pipe-separated log lines inside a web page.
    const bool plain = c >= 0x20 && c < 0x7F && c != '|' && c != '<' && c != '>' && c != '&';
    text.push_back(plain ? static_cast<char>(c) : '?');
  }
  return text;
}

std::string ReadPlayer(const Memory::MemoryManager& mem, int side)
{
  const u32 first = TRAINER_NAME + side * TRAINER_NAME_SIDE_STEP;
  std::string name = ReadText(mem, first);
  const std::string second = ReadText(mem, first + TRAINER_NAME_MULTI_STEP);
  if (!second.empty())
    name += name.empty() ? second : " & " + second;
  return name.empty() ? fmt::format("GBA {}", side + 1) : name;
}

SlotState ReadSlot(const Memory::MemoryManager& mem, int index)
{
  SlotState state;
  const u32 slot = SLOTS[index];
  state.pokemon = Read32(mem, slot + SLOT_POKEMON);
  if (!IsRamPointer(state.pokemon))
  {
    state.pokemon = 0;
    return state;
  }
  const u32 mon = state.pokemon + 4;
  state.species = Read16(mem, mon + MON_SPECIES);
  state.hp = Read16(mem, mon + MON_HP);
  state.level = Read8(mem, mon + MON_LEVEL);
  state.status = Read8(mem, mon + MON_STATUS);
  for (u32 i = 0; i < 4; ++i)
  {
    state.pp += Read8(mem, mon + MON_PP + i * 4);
    state.moves[i] = Read16(mem, mon + MON_MOVES + i * 4);
  }
  std::ranges::sort(state.moves);
  for (u32 i = 0; i < state.stages.size(); ++i)
    state.stages[i] = Read8(mem, slot + SLOT_STAGES + i);
  state.name = ReadText(mem, mon + MON_NAME);
  if (state.species == 0 || state.level == 0)
    state.pokemon = 0;
  return state;
}

// Attacks that do nothing on the turn they are chosen, or that turn's end.
bool HitsLater(u16 move)
{
  // Razor Wind, Fly, Solar Beam, Dig, Bide, Skull Bash, Sky Attack, Future Sight, Dive, Bounce,
  // Doom Desire
  constexpr std::array<u16, 11> MOVES{13, 19, 76, 91, 117, 130, 143, 248, 291, 340, 353};
  return std::ranges::find(MOVES, move) != MOVES.end();
}

// XD's own word for a miss is rarely there, so an attack that took no HP gets a line here.
void SettleAttack(Battle& battle)
{
  const std::optional<Attack> attack = std::exchange(battle.attack, std::nullopt);
  if (!attack || battle.result_shown)
    return;
  battle.log.insert(battle.log.begin() + attack->log_at,
                    attack->blocked ?
                        fmt::format("|-activate|{}|Protect", attack->who) :
                        fmt::format("|-message|No damage to {}.", attack->text_who));
  battle.text.insert(battle.text.begin() + attack->text_at,
                     attack->blocked ? fmt::format("    {} protected itself", attack->text_who) :
                                       fmt::format("    No damage to {}", attack->text_who));
}

std::string SpeciesKey(u16 species)
{
  return species < std::size(GBADetectLog::GEN3_SPECIES_IDS) ?
             std::string(GBADetectLog::GEN3_SPECIES_IDS[species]) :
             fmt::format("pokemon{}", species);
}

std::string MoveName(u16 id)
{
  return id < std::size(GBADetectLog::GEN3_MOVE_NAMES) && id != 0 ?
             std::string(GBADetectLog::GEN3_MOVE_NAMES[id]) :
             fmt::format("Move {}", id);
}

std::string Who(const Battle& battle, int slot)
{
  return fmt::format("{}: {}", SLOT_NAMES[slot], battle.slots[slot].name);
}

std::string TextWho(const Battle& battle, int slot)
{
  return fmt::format("{}'s {}", battle.players[slot / 2], battle.slots[slot].name);
}

const char* StatusId(u8 status)
{
  switch (status)
  {
  case 3:
    return "psn";
  case 4:
    return "tox";
  case 5:
    return "par";
  case 6:
    return "brn";
  case 7:
    return "frz";
  case 8:
    return "slp";
  default:
    return nullptr;
  }
}

// The slot's Pokemon in its player's team: by species, the nickname deciding between two of the
// same species. -1 when the team is not known.
int MemberIndex(const Battle& battle, int slot)
{
  const SlotState& state = battle.slots[slot];
  const std::vector<TeamMember>& team = battle.teams[slot / 2];
  int by_species = -1;
  for (size_t i = 0; i < team.size(); ++i)
  {
    if (team[i].species != state.species)
      continue;
    if (team[i].name == state.name)
      return static_cast<int>(i);
    if (by_species < 0)
      by_species = static_cast<int>(i);
  }
  return by_species;
}

// The slot's held item, if it still has it.
u16 HeldItem(const Battle& battle, int slot)
{
  const int index = MemberIndex(battle, slot);
  if (index < 0 || battle.items_used.contains({slot / 2, static_cast<size_t>(index)}))
    return 0;
  return battle.teams[slot / 2][index].item;
}

void UseItem(Battle& battle, int slot)
{
  const int index = MemberIndex(battle, slot);
  if (index >= 0)
    battle.items_used.insert({slot / 2, static_cast<size_t>(index)});
}

std::optional<int> PartyMaxHp(const Battle& battle, int slot)
{
  // By species, the nickname deciding between two of the same species.
  const SlotState& state = battle.slots[slot];
  std::optional<int> by_species;
  for (const TeamMember& member : battle.teams[slot / 2])
  {
    if (member.species != state.species || member.max_hp < state.hp)
      continue;
    if (member.name == state.name)
      return member.max_hp;
    if (!by_species)
      by_species = member.max_hp;
  }
  return by_species;
}

void AddSwitch(Battle& battle, int slot)
{
  const SlotState& state = battle.slots[slot];
  battle.seen_moves[slot / 2][state.moves] = state.name;
  const int first_seen = PartyMaxHp(battle, slot).value_or(state.hp);
  const int max = battle.max_hp.try_emplace({state.pokemon, state.species}, first_seen).first->second;
  battle.log.push_back(fmt::format("|switch|{}|{}, L{}|{}/{}", Who(battle, slot),
                                   SpeciesKey(state.species), state.level, state.hp, max));
  battle.text.push_back(fmt::format("{} comes in ({}/{})", TextWho(battle, slot), state.hp, max));
}

void Step(const Memory::MemoryManager& mem, Battle& battle)
{
  const u32 attacker = Read32(mem, FLOOR_ATTACKER);
  const u32 target = Read32(mem, FLOOR_TARGET);

  const int turn = Read16(mem, FLOOR_TURN);
  if (turn != battle.turn && turn != 0)
  {
    SettleAttack(battle);
    battle.turn = turn;
    battle.move_this_turn = {};
    battle.log.push_back("|");
    battle.log.push_back(fmt::format("|turn|{}", turn));
    battle.text.push_back(fmt::format("Turn {}", turn));
  }

  for (int i = 0; i < 4; ++i)
  {
    const SlotState now = ReadSlot(mem, i);
    SlotState& was = battle.slots[i];
    if (now.pokemon == 0)
      continue;

    // A switch, or a fainted Pokemon's replacement: XD may reuse the slot's battle Pokemon.
    if (now.pokemon != was.pokemon || now.species != was.species || now.name != was.name)
    {
      was = now;
      battle.stale_stages[i] = now.stages;
      battle.stale_fields[i] = 0;
      AddSwitch(battle, i);
      continue;
    }

    // Move used: its PP went down (flinched, asleep or fainted Pokemon spend none).
    if (now.pp < was.pp && attacker == SLOTS[i])
    {
      const u16 move = Read16(mem, SLOTS[i] + SLOT_MOVE + MOVE_ID);
      const std::optional<int> aim = SlotOf(target);
      SettleAttack(battle);
      // They cure those on the bench too, which are not read.
      if (move == MOVE_HEAL_BELL || move == MOVE_AROMATHERAPY)
      {
        for (ScoreMember& member : battle.score[i / 2])
          member.status.clear();
      }
      battle.log.push_back("|");
      battle.log.push_back(fmt::format("|move|{}|{}|{}", Who(battle, i), MoveName(move),
                                       aim ? Who(battle, *aim) : std::string{}));
      battle.text.push_back(fmt::format("  {}: {}{}", TextWho(battle, i), MoveName(move),
                                        aim ? " on " + TextWho(battle, *aim) : std::string{}));
      if (aim && *aim != i && battle.slots[*aim].hp > 0 && XDNetplay::Bot::IsAttack(move) &&
          !HitsLater(move))
      {
        const u16 other = battle.move_this_turn[*aim];
        battle.attack = Attack{*aim, Who(battle, *aim), TextWho(battle, *aim),
                               other == MOVE_PROTECT || other == MOVE_DETECT, battle.log.size(),
                               battle.text.size()};
      }
      battle.move_this_turn[i] = move;
      battle.acting = i;
      battle.crit_shown = false;
      battle.result_shown = false;
    }
    was.pp = now.pp;

    if (now.hp != was.hp)
    {
      const int max = battle.max_hp.try_emplace({now.pokemon, now.species}, was.hp).first->second;
      const std::string who = Who(battle, i);
      std::string from;  // what healed it, when that is known
      if (now.hp < was.hp)
      {
        if (battle.attack && battle.attack->target == i)
          battle.attack.reset();
        if (battle.acting >= 0 && !battle.crit_shown && target == SLOTS[i] &&
            Read8(mem, SLOTS[battle.acting] + SLOT_MOVE + MOVE_CRIT) == 2)
        {
          battle.log.push_back(fmt::format("|-crit|{}", who));
          battle.text.push_back("    A critical hit!");
          battle.crit_shown = true;
        }
        battle.log.push_back(now.hp == 0 ? fmt::format("|-damage|{}|0 fnt", who) :
                                           fmt::format("|-damage|{}|{}/{}", who, now.hp, max));
      }
      else
      {
        const int gained = now.hp - was.hp;
        const u16 item = HeldItem(battle, i);
        if (item == ITEM_LEFTOVERS && gained == std::max(1, max / 16))
        {
          from = "Leftovers";
        }
        else if (item == ITEM_SITRUS_BERRY && gained == std::min(30, max - was.hp))
        {
          from = "Sitrus Berry";
          battle.log.push_back(fmt::format("|-enditem|{}|Sitrus Berry|[eat]", who));
          UseItem(battle, i);
        }
        battle.log.push_back(from.empty() ?
                                 fmt::format("|-heal|{}|{}/{}", who, now.hp, max) :
                                 fmt::format("|-heal|{}|{}/{}|[from] item: {}", who, now.hp,
                                             max, from));
      }
      battle.text.push_back(fmt::format("    {} {} -> {}{}", TextWho(battle, i), was.hp, now.hp,
                                        from.empty() ? "" : " (" + from + ")"));
      if (now.hp == 0)
      {
        ++battle.fainted[i / 2];
        battle.log.push_back(fmt::format("|faint|{}", who));
        battle.text.push_back(fmt::format("    {} fainted", TextWho(battle, i)));
      }
      was.hp = now.hp;
    }

    if (now.status != was.status)
    {
      const std::string who = Who(battle, i);
      if (const char* id = StatusId(now.status))
      {
        battle.log.push_back(fmt::format("|-status|{}|{}", who, id));
        battle.text.push_back(fmt::format("    {} is now {}", TextWho(battle, i), id));
      }
      else if (const char* old_id = StatusId(was.status); old_id && now.hp > 0)
      {
        battle.log.push_back(fmt::format("|-curestatus|{}|{}", who, old_id));
        battle.text.push_back(fmt::format("    {} is cured of {}", TextWho(battle, i), old_id));
      }
      was.status = now.status;
    }

    // The previous Pokemon's stages being cleared from the position.
    if (std::optional<std::array<u8, 7>>& stale = battle.stale_stages[i])
    {
      for (size_t s = 0; s < now.stages.size(); ++s)
      {
        if ((*stale)[s] != 6 && was.stages[s] == (*stale)[s] && now.stages[s] == 6)
        {
          was.stages[s] = 6;
          (*stale)[s] = 6;
        }
      }
      if (++battle.stale_fields[i] > 300 ||
          std::ranges::all_of(*stale, [](u8 stage) { return stage == 6; }))
      {
        stale.reset();
      }
    }

    // White Herb: every lowered stat back to neutral at once.
    if (HeldItem(battle, i) == ITEM_WHITE_HERB)
    {
      bool restored = false;
      bool all_neutral = true;
      for (size_t s = 0; s < now.stages.size(); ++s)
      {
        restored = restored || (was.stages[s] < 6 && now.stages[s] == 6);
        all_neutral = all_neutral && (was.stages[s] >= 6 || now.stages[s] == 6);
      }
      if (restored && all_neutral)
      {
        const std::string who = Who(battle, i);
        battle.log.push_back(fmt::format("|-enditem|{}|White Herb", who));
        battle.log.push_back(fmt::format("|-clearnegativeboost|{}|[silent]", who));
        battle.text.push_back(fmt::format("    {} restored its stats with its White Herb",
                                          TextWho(battle, i)));
        UseItem(battle, i);
        for (size_t s = 0; s < now.stages.size(); ++s)
        {
          if (was.stages[s] < 6)
            was.stages[s] = 6;
        }
      }
    }

    for (size_t s = 0; s < now.stages.size(); ++s)
    {
      const int change = now.stages[s] - was.stages[s];
      if (change == 0)
        continue;
      const char* berry = nullptr;
      if (change == 1 && s < PINCH_BERRIES.size() && HeldItem(battle, i) == PINCH_BERRIES[s].first)
      {
        const auto max = battle.max_hp.find({now.pokemon, now.species});
        if (max != battle.max_hp.end() && now.hp > 0 && now.hp <= max->second / 4)
          berry = PINCH_BERRIES[s].second;
      }
      if (berry)
      {
        battle.log.push_back(fmt::format("|-enditem|{}|{}|[eat]", Who(battle, i), berry));
        UseItem(battle, i);
      }
      battle.log.push_back(fmt::format("|{}|{}|{}|{}{}", change > 0 ? "-boost" : "-unboost",
                                       Who(battle, i), STAGE_NAMES[s], std::abs(change),
                                       berry ? fmt::format("|[from] item: {}", berry) : ""));
      battle.text.push_back(fmt::format("    {} {} {:+}{}", TextWho(battle, i), STAGE_TEXT[s],
                                        change, berry ? fmt::format(" ({})", berry) : ""));
    }
    was.stages = now.stages;
  }

  // Missed or blocked. A Protect or Detect by the target this turn says which.
  if (battle.acting >= 0 && !battle.result_shown &&
      Read8(mem, SLOTS[battle.acting] + SLOT_MOVE + MOVE_RESULT) == RESULT_MISSED)
  {
    battle.result_shown = true;
    const std::optional<int> aim = SlotOf(target);
    if (aim && *aim != battle.acting)
    {
      const u16 move = battle.move_this_turn[*aim];
      if (move == MOVE_PROTECT || move == MOVE_DETECT)
      {
        battle.log.push_back(fmt::format("|-activate|{}|Protect", Who(battle, *aim)));
        battle.text.push_back(fmt::format("    {} protected itself", TextWho(battle, *aim)));
      }
      else
      {
        battle.log.push_back(fmt::format("|-miss|{}|{}", Who(battle, battle.acting),
                                         Who(battle, *aim)));
        battle.text.push_back("    It missed or failed");
      }
    }
  }
}

std::array<u16, 4> Sorted(std::array<u16, 4> moves)
{
  std::ranges::sort(moves);
  return moves;
}

// Brings GetScore()'s answer up to date. Call with s_teams_mutex held.
void UpdateScore(Battle& battle)
{
  for (int i = 0; i < 4; ++i)
  {
    const SlotState& state = battle.slots[i];
    if (state.pokemon == 0)
      continue;
    std::vector<ScoreMember>& team = battle.score[i / 2];
    // A transformed Pokemon has another species, maybe a teammate's, but is still the one that
    // came in.
    const std::vector<TeamMember>& members = battle.teams[i / 2];
    const int held = battle.score_member[i];
    const int found = MemberIndex(battle, i);
    const bool still_held = held >= 0 && members[held].name == state.name;
    if (found >= 0 && !(still_held && members[found].name != state.name))
      battle.score_member[i] = found;
    const int index = battle.score_member[i];
    if (index < 0 || index >= static_cast<int>(team.size()))
      continue;
    const char* const status = StatusId(state.status);
    team[index].hp = state.hp;
    team[index].max_hp = std::max(team[index].max_hp, state.hp);
    team[index].status = status && state.hp > 0 ? status : "";
  }

  std::array<ScoreSide, 2> score;
  for (size_t side = 0; side < 2; ++side)
  {
    const std::vector<size_t>& places = s_brought_places[side];
    const std::vector<TeamMember>& team = battle.teams[side];
    // All of the team, should the two lists not fit together.
    bool known = !places.empty();
    for (size_t i = 0; i < places.size() && known; ++i)
    {
      known =
          places[i] < team.size() && Sorted(s_brought[side][i]) == Sorted(team[places[i]].moves);
    }
    for (size_t i = 0; i < battle.score[side].size(); ++i)
    {
      if (known && std::ranges::find(places, i) == places.end())
        continue;
      ScoreMember& member = score[side].members.emplace_back(battle.score[side][i]);
      for (size_t slot = side * 2; slot < side * 2 + 2; ++slot)
      {
        member.out = member.out || (battle.slots[slot].pokemon != 0 && member.hp > 0 &&
                                    battle.score_member[slot] == static_cast<int>(i));
      }
      score[side].left += member.hp > 0;
    }
  }
  s_score = std::move(score);
}

std::string Stamp()
{
  const std::time_t now = std::time(nullptr);
  std::array<char, 32> buffer{};
  std::strftime(buffer.data(), buffer.size(), "%Y%m%d_%H%M%S", std::localtime(&now));
  return buffer.data();
}

// Names a player typed, safe in a pipe-separated log inside a web page.
std::string PlainText(std::string text)
{
  for (char& c : text)
  {
    if (static_cast<unsigned char>(c) < 0x20 || c == '|' || c == '<' || c == '>' || c == '&')
      c = '?';
  }
  return text;
}

// Replaces a file in one step, so that no half of it is ever left.
void WriteRecord(const std::string& path, const std::string& content)
{
  const std::string temporary = File::GetTempFilenameForAtomicWrite(path);
  if (!File::WriteStringToFile(temporary, content) || !File::Rename(temporary, path))
    File::Delete(temporary, File::IfAbsentBehavior::NoConsoleWarning);
}

enum class Stage
{
  Running,   // saved as far as it is, in case the game never gets to end it
  CutShort,  // the game was stopped
  Over,
};

// Takes a copy: what is added for a battle that still runs must not stay.
void WriteBattle(Battle battle, Stage stage, std::string* file)
{
  if (battle.text.size() <= 1)
    return;

  std::optional<Watched> watched;
  std::string options;
  std::array<std::vector<std::array<u16, 4>>, 2> brought;
  bool singles = false;
  {
    std::lock_guard lock(s_teams_mutex);
    watched = s_watched;
    options = s_options;
    if (stage != Stage::Running)
      s_options.clear();
    brought = s_brought;
    singles = s_singles;
  }

  // Sides that lost all they brought. XD lets seconds pass between that and the battle's end. In
  // Multi the link tells of one trainer a side only.
  std::array<bool, 2> lost{};
  for (size_t side = 0; side < 2 && !battle.multi; ++side)
    lost[side] = !brought[side].empty() && battle.fainted[side] >= brought[side].size();
  const bool decided = lost[0] || lost[1];
  std::array<bool, 2> alive{};
  for (size_t i = 0; i < battle.slots.size(); ++i)
    alive[i / 2] = alive[i / 2] || (battle.slots[i].pokemon != 0 && battle.slots[i].hp > 0);
  if (lost[0] != lost[1])
    alive = {lost[1], lost[0]};
  // Only the Pokemon on the field are known otherwise, so a side with one on the bench can look
  // beaten.
  if (stage != Stage::Over && !decided)
  {
    const std::string line =
        stage == Stage::Running ?
            fmt::format("Not finished. Last saved at the start of turn {}.", battle.turn) :
            fmt::format("Ended early on turn {}.", battle.turn);
    battle.log.push_back("|");
    battle.log.push_back("|message|" + line);
    battle.text.push_back(line);
  }
  else if (alive[0] != alive[1])
  {
    battle.log.push_back("|");
    const std::string& winner = battle.players[alive[0] ? 0 : 1];
    battle.log.push_back(fmt::format("|win|{}", winner));
    battle.text.push_back(fmt::format("{} wins.", winner));
  }
  else
  {
    battle.text.push_back("Battle over.");
  }

  const std::string title = fmt::format("{} vs. {}", battle.players[0], battle.players[1]);
  std::string log = fmt::format("|gametype|{}\n|player|p1|{}||\n|player|p2|{}||\n|gen|3\n"
                                "|tier|[Gen 3] OrreLink\n",
                                singles ? "singles" : "doubles", battle.players[0],
                                battle.players[1]);
  std::string team_text;
  if (!battle.teams[0].empty() || !battle.teams[1].empty())
  {
    log += "|clearpoke\n";
    for (int side = 0; side < 2; ++side)
    {
      std::string names;
      for (const TeamMember& member : battle.teams[side])
      {
        log += fmt::format("|poke|p{}|{}, L{}|\n", side + 1, SpeciesKey(member.species),
                           member.level);
        names += fmt::format("{}{}", names.empty() ? "" : ", ", member.name);
      }
      team_text += fmt::format("{}'s team: {}\n", battle.players[side],
                               names.empty() ? "unknown" : names);
    }
    log += "|teampreview\n";
  }
  log += "|start\n";
  std::string watched_text;
  if (watched)
  {
    watched_text = fmt::format("Watched battle, {}\n", PlainText(watched->format));
    log += "|message|" + watched_text;
    for (int side = 0; side < 2; ++side)
    {
      const std::string line =
          fmt::format("{} plays {}\n", battle.players[side], PlainText(watched->team_names[side]));
      log += "|message|" + line;
      watched_text += line;
    }
    watched_text += '\n';
  }
  for (int side = 0; side < 2; ++side)
  {
    std::string names;
    for (std::array<u16, 4> moves : brought[side])
    {
      std::ranges::sort(moves);
      std::string name = "?";
      if (const auto seen = battle.seen_moves[side].find(moves);
          seen != battle.seen_moves[side].end())
      {
        name = seen->second;
      }
      for (const TeamMember& member : battle.teams[side])
      {
        std::array<u16, 4> member_moves = member.moves;
        std::ranges::sort(member_moves);
        if (member_moves == moves)
          name = member.name;
      }
      names += fmt::format("{}{}", names.empty() ? "" : ", ", name);
    }
    if (names.empty() || std::ranges::all_of(names, [](char c) { return c == '?' || c == ',' || c == ' '; }))
      continue;
    const std::string line = fmt::format("{} brought: {}", battle.players[side], names);
    log += fmt::format("|message|{}\n", line);
    team_text += line + '\n';
  }
  for (const std::string& line : battle.log)
    log += line + '\n';
  std::string text = fmt::format("OrreLink battle record: {}\n\n{}{}{}", title, watched_text,
                                 team_text, team_text.empty() ? "" : "\n");
  for (const std::string& line : battle.text)
    text += line + '\n';

  if (file->empty())
  {
    if (s_session_stamp.empty())
      s_session_stamp = Stamp();
    *file = fmt::format("{}Battle Records/battle_{}_{}", File::GetUserPath(D_GBAUSER_IDX),
                        s_session_stamp, ++s_battle_count);
  }
  const std::string& base = *file;
  File::CreateFullPath(base);
  WriteRecord(base + ".txt", text);
  if (!options.empty())
  {
    WriteRecord(base + "_options.txt",
                "What each side weighed: " + title + "\n\n" + watched_text +
                    "The five best lines of each choice. > = chosen, then the bot's score (higher "
                    "is better)\nand how likely a person would be to play it.\n\n" +
                    options);
  }
  const std::string page =
      "<!DOCTYPE html>\n<meta charset=\"utf-8\" />\n<!-- version 1 -->\n"
      "<title>OrreLink replay: " +
      title +
      "</title>\n"
      "<div class=\"wrapper replay-wrapper\" style=\"max-width:1180px;margin:0 auto\">\n"
      "<input type=\"hidden\" name=\"replayid\" value=\"orrelink\" />\n"
      "<div class=\"battle\"></div><div class=\"battle-log\"></div>"
      "<div class=\"replay-controls\"></div><div class=\"replay-controls-2\"></div>\n"
      "<script type=\"text/plain\" class=\"battle-log-data\">\n" +
      log +
      "</script>\n</div>\n"
      "<script src=\"https://play.pokemonshowdown.com/js/replay-embed.js\"></script>\n";
  WriteRecord(base + ".html", page);
}
}  // namespace

void SetTeams(std::vector<TeamMember> side1, std::vector<TeamMember> side2)
{
  std::lock_guard lock(s_teams_mutex);
  s_teams = {std::move(side1), std::move(side2)};
}

void ClearTeams()
{
  std::lock_guard lock(s_teams_mutex);
  s_teams = {};
}

void SetWatched(std::optional<Watched> watched)
{
  std::lock_guard lock(s_teams_mutex);
  s_watched = std::move(watched);
  s_options.clear();
  s_score.reset();
}

std::optional<std::array<ScoreSide, 2>> GetScore()
{
  std::lock_guard lock(s_teams_mutex);
  return s_score;
}

void AddOptions(const std::string& text)
{
  std::lock_guard lock(s_teams_mutex);
  if (s_watched)
    s_options += text;
}

void OnField(Core::System& system)
{
  if (SConfig::GetInstance().GetGameID() != "GXXE01")
    return;
  Memory::MemoryManager& mem = system.GetMemory();
  if (mem.GetRAM() == nullptr)
    return;

  const bool in_battle = Read16(mem, FLOOR_PHASE) != 0;
  if (!in_battle)
  {
    if (s_battle)
      WriteBattle(*s_battle, Stage::Over, &s_battle->file);
    s_battle.reset();
    std::lock_guard lock(s_teams_mutex);
    s_options.clear();
    s_brought = {};
    s_brought_places = {};
    s_singles = false;
    return;
  }

  if (!s_battle)
  {
    // Wait for the first action: the field is not set up before it.
    if (!SlotOf(Read32(mem, FLOOR_ATTACKER)) && !SlotOf(Read32(mem, FLOOR_SWITCH)))
      return;
    s_battle.emplace();
    s_battle->players = {ReadPlayer(mem, 0), ReadPlayer(mem, 1)};
    s_battle->multi = !ReadText(mem, TRAINER_NAME + TRAINER_NAME_MULTI_STEP).empty();
    {
      std::lock_guard lock(s_teams_mutex);
      s_battle->teams = s_teams;
    }
    for (size_t side = 0; side < 2; ++side)
    {
      for (const TeamMember& member : s_battle->teams[side])
      {
        s_battle->score[side].push_back(
            {member.species, member.name, member.max_hp, member.max_hp, "", false});
      }
    }
    for (int i = 0; i < 4; ++i)
    {
      s_battle->slots[i] = ReadSlot(mem, i);
      if (s_battle->slots[i].pokemon != 0)
        AddSwitch(*s_battle, i);
    }
  }
  Step(mem, *s_battle);

  bool watched = false;
  {
    std::lock_guard lock(s_teams_mutex);
    watched = s_watched.has_value();
    if (watched)
      UpdateScore(*s_battle);
  }

  // The game may never get to end a watched battle, as when the system stops the app.
  if (s_battle->turn == s_battle->saved_turn)
    return;
  s_battle->saved_turn = s_battle->turn;
  if (watched)
    WriteBattle(*s_battle, Stage::Running, &s_battle->file);
}

void OnLinkWrite(int device, const u8* word)
{
  if (device < 1 || device > 2)
    return;
  const std::array<u8, 4> w{word[0], word[1], word[2], word[3]};
  // Keep-alives between blocks.
  if (w == std::array<u8, 4>{0x47, 0x58, 0x58, 0x45} || w == std::array<u8, 4>{0, 0, 0, 0xAA} ||
      w == std::array<u8, 4>{0, 0, 0, 0x11})
  {
    return;
  }
  std::lock_guard lock(s_teams_mutex);
  std::optional<std::vector<u8>>& block = s_link_block[device];
  if (w == std::array<u8, 4>{0, 0, 0, 0x66})
  {
    block.emplace();
    return;
  }
  if (!block)
    return;
  block->insert(block->end(), w.begin(), w.end());
  if (block->size() < 8)
    return;
  size_t party = 0;
  for (size_t i = 0; i < 6; ++i)
    party += (((*block)[i / 2] >> (i % 2 * 4)) & 0xF) != 0xF;
  const bool singles = (*block)[7] == 2;
  if (block->size() < 4 * (LINK_HEADER_WORDS + LINK_MON_WORDS * party +
                           LINK_POSITION_WORDS * (singles ? size_t(2) : size_t(4))))
  {
    return;
  }
  s_singles = singles;
  std::vector<std::array<u16, 4>>& brought = s_brought[device - 1];
  if (brought.empty())
  {
    for (size_t i = 0; i < party; ++i)
    {
      const size_t at = (LINK_HEADER_WORDS + LINK_MON_WORDS * i) * 4 + 8;
      std::array<u16, 4> moves{};
      for (size_t m = 0; m < 4; ++m)
        moves[m] = static_cast<u16>((*block)[at + 2 * m] | ((*block)[at + 2 * m + 1] << 8));
      if (moves != std::array<u16, 4>{})
      {
        brought.push_back(moves);
        s_brought_places[device - 1].push_back(((*block)[i / 2] >> (i % 2 * 4)) & 0xF);
      }
    }
  }
  block.reset();
}

void Finish()
{
  if (s_battle)
    WriteBattle(*s_battle, Stage::CutShort, &s_battle->file);
  s_battle.reset();
  s_session_stamp.clear();
  s_battle_count = 0;
}
}  // namespace XDBattleRecorder
