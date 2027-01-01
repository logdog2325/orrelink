// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "Core/XDPractice/PracticeSession.h"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <tuple>
#include <utility>

namespace XDNetplay::Bot
{
namespace
{
#include "Core/XDPractice/PracticeSpecies.inc"

// XD's battle state; the same places XDBattleRecorder reads.
constexpr std::uint32_t FLOOR_TURN = 0x804A1740;
constexpr std::uint32_t FLOOR_PHASE = 0x804A1742;
constexpr std::uint32_t FLOOR_ATTACKER = 0x804AF524;
constexpr std::uint32_t FLOOR_TARGET = 0x804AF528;
// GBA 1's two positions, then GBA 2's.
constexpr std::array<std::uint32_t, 4> POSITIONS{0x804A3324, 0x804A3BB8, 0x804AA214, 0x804AAAA8};
constexpr std::uint32_t POSITION_MOVE = 0x648, POSITION_STAGES = 0x7B0;
constexpr std::uint32_t MOVE_ID = 4, MOVE_RESULT = 0x69;
constexpr std::uint8_t RESULT_MISSED = 0x45;
constexpr std::uint32_t MON_HP = 4, MON_LEVEL = 0x11, MON_STATUS = 0x16, MON_MOVES = 0x80,
                        MON_PP = 0x82;

// The question XD sends over the link, in words: a header, the side's Pokemon in battle, and what
// stands on each position.
constexpr size_t HEADER_WORDS = 9, MON_WORDS = 85, POSITION_WORDS = 6;
constexpr int FOREVER = 1 << 20;
constexpr std::uint8_t FIGHT = 1, SWITCH = 2, GIVE_UP = 3;
constexpr std::uint8_t NO_TARGET = 0xF7, STRUGGLE_TARGET = 0xFF;

enum MoveId
{
  LeechSeed = 73,
  LightScreen = 113,
  Reflect = 115,
  Disable = 50,
  Substitute = 164,
  Protect = 182,
  Detect = 197,
  Endure = 203,
  PerishSong = 195,
  Sandstorm = 201,
  HealBell = 215,
  Safeguard = 219,
  Encore = 227,
  RainDance = 240,
  SunnyDay = 241,
  Hail = 258,
  Torment = 259,
  Taunt = 269,
  Ingrain = 275,
  BrickBreak = 280,
  Aromatherapy = 312,
};
constexpr int STRUGGLE = 165;
// A press and the time until the next one, in milliseconds.
constexpr std::uint64_t TAP_STEP = 600, TAP_HELD = 150;
constexpr int NATURAL_CURE = 30, LEVITATE = 26;

template <size_t N>
bool OneOf(int id, const int (&list)[N])
{
  return std::ranges::find(list, id) != std::end(list);
}

std::uint16_t Read16(const ReadByte& read, std::uint32_t address)
{
  return std::uint16_t(read(address) << 8 | read(address + 1));
}
std::uint32_t Read32(const ReadByte& read, std::uint32_t address)
{
  return std::uint32_t(Read16(read, address)) << 16 | Read16(read, address + 2);
}

// One of the two half-bytes of a byte, the low one for even numbers.
int Half(std::uint8_t byte, int index)
{
  return (index % 2 ? byte >> 4 : byte) & 0xF;
}

int PositionOf(std::uint32_t pointer)
{
  const auto it = std::ranges::find(POSITIONS, pointer);
  return it == POSITIONS.end() ? -1 : int(it - POSITIONS.begin());
}

Status StatusOf(std::uint8_t value)
{
  constexpr std::array<Status, 9> FROM_XD{Healthy, Healthy,   Healthy, Poison, Toxic,
                                          Paralysis, Burn, Freeze,  Sleep};
  return value < FROM_XD.size() ? FROM_XD[value] : Healthy;
}

// Held items by the games' item numbers. Types as the bot numbers them.
std::pair<Item, int> ItemOf(int id)
{
  switch (id)
  {
  case 133:  // Cheri Berry
  case 134:  // Chesto Berry
  case 135:  // Pecha Berry
  case 136:  // Rawst Berry
  case 137:  // Aspear Berry
  case 140:  // Persim Berry
    return {Item::CuresOne, 0};
  case 141:
    return {Item::CuresAll, 0};
  case 180:
    return {Item::WhiteHerb, 0};
  case 186:
    return {Item::ChoiceBand, 0};
  case 200:
    return {Item::Leftovers, 0};
  case 224:
    return {Item::ThickClub, 0};
  default:
    break;
  }
  constexpr std::pair<int, int> BOOSTERS[] = {
      {217, 0}, {207, 1},  {210, 2},  {211, 3},  {203, 4},  {204, 5},  {188, 6},  {213, 7},
      {199, 8}, {215, 9},  {209, 10}, {220, 10}, {205, 11}, {208, 12}, {214, 13}, {212, 14},
      {216, 15}, {206, 16}};
  for (const auto& [item, type] : BOOSTERS)
  {
    if (item == id)
      return {Item::TypeBoost, type};
  }
  return {Item::None, 0};
}

int HiddenPowerType(const std::array<int, 6>& ivs)
{
  int bits = 0;
  for (int i = 0; i < 6; ++i)
    bits |= (ivs[i] & 1) << i;
  return 1 + bits * 15 / 63;
}

MoveSlot SlotFor(int move, const TeamMon& mon)
{
  constexpr int HIDDEN_POWER = 237;
  return {move, move == HIDDEN_POWER ? HiddenPowerType(mon.ivs) : 0, move != 0};
}

// Weather that comes with a Pokemon (National Dex).
Weather WeatherOf(int dex)
{
  switch (dex)
  {
  case 248:
    return Weather::Sand;
  case 382:
    return Weather::Rain;
  case 383:
    return Weather::Sun;
  default:
    return Weather::None;
  }
}
}  // namespace

int DexNumber(int species)
{
  if (species <= 0)
    return 0;
  if (species <= 251)
    return species;
  const int index = species - 277;
  return index >= 0 && index < int(HOENN_DEX.size()) ? HOENN_DEX[index] : 0;
}

bool IsChoice(const std::uint8_t* word)
{
  return word[0] < 6 && (word[1] < 4 || word[1] == 0xF7 || word[1] == 0xFF) &&
         word[2] >= 1 && word[2] <= GIVE_UP && word[3] == 0;
}

bool IsPick(const std::uint8_t* word, int count)
{
  if (count < 1 || count > 6 || word[3] != 0)
    return false;
  unsigned seen = 0;
  for (int i = 0; i < 6; ++i)
  {
    const int pick = Half(word[i / 2], i);
    if (i >= count ? pick != 0xF : (pick >= 6 || (seen & (1u << pick)) != 0))
      return false;
    seen |= 1u << pick;
  }
  return true;
}

size_t QuestionSize(std::span<const std::uint8_t> block)
{
  // The first word lists the side's Pokemon in battle, one half-byte each, then flags: which of two
  // positions is asked (0 in singles), and 0x80 for a replacement.
  if (block.size() < 8 || (block[3] & 0x7C) != 0 || (block[3] & 3) == 3)
    return 0;
  size_t party = 0;
  for (int i = 0; i < 6; ++i)
    party += Half(block[i / 2], i) != 0xF;
  const size_t positions = (block[3] & 3) != 0 ? 4 : 2;
  return party == 0 ? 0 : 4 * (HEADER_WORDS + MON_WORDS * party + POSITION_WORDS * positions);
}

// Whether this can be a question's first word: everybody in it once, without gaps.
static bool StartsQuestion(const std::uint8_t* word)
{
  if ((word[3] & 0x7C) != 0 || (word[3] & 3) == 3 || Half(word[0], 0) == 0xF)
    return false;
  int seen = 0;
  for (int i = 0; i < 6; ++i)
  {
    const int place = Half(word[i / 2], i);
    if (place == 0xF)
      seen |= 1 << 6;
    else if (place > 5 || (seen & (1 << place | 1 << 6)) != 0)
      return false;
    else
      seen |= 1 << place;
  }
  return true;
}

std::optional<Asked> ReadQuestion(std::span<const std::uint8_t> block)
{
  const size_t size = QuestionSize(block);
  if (size == 0 || block.size() < size)
    return std::nullopt;
  const auto half = [&](size_t at) { return block[at] | block[at + 1] << 8; };
  Asked out;
  out.doubles = (block[3] & 3) != 0;
  out.slot = out.doubles ? (block[3] & 3) - 1 : 0;
  out.replacing = (block[3] & 0x80) != 0;
  out.species = half(16);
  for (int i = 0; i < 6; ++i)
  {
    const int place = Half(block[i / 2], i);
    if (place != 0xF)
      out.party.emplace_back().place = place;
    out.places[i] = Asked::Place(Half(block[4 + i / 2], i) & 3);
  }
  if (size_t(out.slot) >= out.party.size())
    return std::nullopt;
  for (int i = 0; i < 4; ++i)
    out.blocked[i] = Half(block[32 + i / 2], i) & 7;
  out.only_struggle = (block[34] & 1) != 0;
  out.trapped = (block[35] & 1) != 0;
  for (size_t i = 0; i < out.party.size(); ++i)
  {
    const size_t at = (HEADER_WORDS + MON_WORDS * i) * 4;
    Asked::Member& member = out.party[i];
    member.hp = half(at);
    member.item = half(at + 4);
    for (size_t m = 0; m < 4; ++m)
    {
      member.moves[m] = half(at + 8 + 2 * m);
      member.pp[m] = block[at + 16 + m];
    }
  }
  for (size_t at = (HEADER_WORDS + MON_WORDS * out.party.size()) * 4; at < size;
       at += POSITION_WORDS * 4)
  {
    out.positions.push_back({half(at + 16), half(at + 20)});
  }
  return out;
}

Mon OwnMon(const TeamMon& mon)
{
  Mon out;
  out.species = DexNumber(mon.species);
  out.hp = out.max_hp = float(std::max(1, mon.max_hp));
  out.ability = mon.ability == 77 ? 76 : mon.ability;  // Air Lock, which the bot has as 76
  std::tie(out.item, out.item_type) = ItemOf(mon.item);
  out.stats = mon.stats;
  for (size_t i = 0; i < 4; ++i)
    out.moves[i] = SlotFor(mon.moves[i], mon);
  return out;
}

Session::Session(std::vector<TeamMon> team, std::vector<int> foes, std::uint32_t seed,
                 Format format, int gba)
    : m_team(std::move(team)), m_foes(std::move(foes)), m_seed(seed), m_format(format),
      m_side(gba == 1 ? 0 : 1), m_status(m_team.size(), Healthy)
{
}

std::vector<int> Session::ChooseOrder(std::uint32_t seed, bool singles) const
{
  if (singles && AllSixBattle(m_format))
    return OrderSingle(seed);
  std::vector<int> order;
  const auto add = [&](int index) {
    if (index >= 0 && index < int(m_team.size()) &&
        std::find(order.begin(), order.end(), index) == order.end())
    {
      order.push_back(index);
    }
  };
  if (AllSixBattle(m_format))
  {
    // Nothing of the other team is shown before such a battle, so nothing of it is used.
    State state;
    state.format = m_format;
    for (size_t i = 0; i < m_team.size() && i < 6; ++i)
      state.sides[0].mons[i] = OwnMon(m_team[i]);
    for (const int pick : Bot::ChooseOrder(state, seed))
      add(pick);
  }
  else if (m_team.size() >= 4)
  {
    State state;
    for (size_t i = 0; i < m_team.size() && i < 6; ++i)
      state.sides[0].mons[i] = OwnMon(m_team[i]);
    for (size_t i = 0; i < m_foes.size() && i < 6; ++i)
    {
      Mon& foe = state.sides[1].mons[i];
      foe.species = DexNumber(m_foes[i]);
      FillUnknown(&foe, 100);
    }
    for (const int pick : ChooseTeam(state, seed))
      add(pick);
  }
  for (int i = 0; i < int(m_team.size()); ++i)
    add(i);
  return order;
}

// The GBA shows a list of the team: A opens a small menu, A again enters the Pokemon there, and the
// GBA reports it. START goes to OK. The bot's own order goes in place of whatever was entered, so
// the fewest that XD takes will do.
Key Session::TapPick(std::uint64_t waited) const
{
  auto step = size_t(waited / TAP_STEP);
  if (m_picked >= m_pick_least)
  {
    constexpr std::array<Key, 12> DONE{Key::Start, Key::A,    Key::None, Key::Start,
                                       Key::A,     Key::None, Key::Start, Key::A,
                                       Key::None,  Key::None, Key::None, Key::B};
    return DONE[step % DONE.size()];
  }
  // The list takes a moment to appear.
  if (m_reports == 0)
  {
    if (step < 3)
      return Key::None;
    step -= 3;
  }
  // No report: a press got lost. B closes the menu, or takes a Pokemon back, which is reported.
  constexpr std::array<Key, 6> NEXT{Key::Down, Key::A, Key::A, Key::None, Key::None, Key::B};
  const size_t round = step / NEXT.size();
  // Down goes on from one that is in, and now and then from wherever else the cursor has ended up.
  const bool stay = round == 0 ? m_reports == 0 || (m_taken_back && m_reports % 2) : round == 1;
  if (step % NEXT.size() == 0 && stay)
    return Key::None;
  return NEXT[step % NEXT.size()];
}

// Sends in the first that can come. The list has the order of the battle and opens on its first,
// who may well have fainted. Start does nothing here.
Key Session::TapReplacement(size_t step) const
{
  constexpr size_t APPEARS = 4;
  const auto& places = m_question.asked.places;
  const auto bench = std::find(places.begin(), places.end(), Asked::Place::Bench);
  const size_t downs = bench == places.end() ? 0 : size_t(bench - places.begin());
  if (step < APPEARS)
    return Key::None;
  step -= APPEARS;
  if (step < downs)
    return Key::Down;
  step -= downs;
  // Not sent yet: a press got lost. Close what is open and try one after the other.
  constexpr std::array<Key, 6> NEXT{Key::A, Key::A, Key::None, Key::None, Key::B, Key::Down};
  return NEXT[step % NEXT.size()];
}

int Session::FirstUsableMove() const
{
  const Asked& asked = m_question.asked;
  if (asked.only_struggle || asked.slot < 0 || size_t(asked.slot) >= asked.party.size())
    return -1;
  const Asked::Member& member = asked.party[asked.slot];
  for (int i = 0; i < 4; ++i)
  {
    if (member.moves[i] != 0 && member.pp[i] > 0 && asked.blocked[i] == 0)
      return i;
  }
  return -1;
}

Key Session::Tap(std::uint64_t milliseconds)
{
  if (m_tapped_wait != m_waits)
  {
    m_tapped_wait = m_waits;
    m_tap_since = milliseconds;
  }
  const std::uint64_t waited = milliseconds - m_tap_since;
  const auto step = size_t(waited / TAP_STEP);
  if (waited % TAP_STEP >= TAP_HELD)
    return Key::None;

  if (m_picking > 0)
    return TapPick(waited);
  if (m_asked && m_question.asked.replacing)
    return TapReplacement(step);
  // In battle A takes the first move at the first target, which is enough: the bot's own choice
  // goes in its place. When that leads nowhere (a move that cannot be used), back out and try the
  // next entry. With nothing asked there is nothing to back out of, and B would leave XD's menus.
  constexpr size_t PATIENCE = 7;
  // XD also waits for START on GBA 1 before it asks for the teams.
  if (!m_asked && m_side == 0 && m_turn == 0 && step % 3 == 2)
    return Key::Start;
  // The GBA refuses a first move that cannot be used (a Choice Band, Encore, Taunt), and backing out
  // with B sends XD back to the other position, forever. So this goes to one that can be used. Three
  // presses of A a round: with a refusal open they alternate between closing it and choosing.
  constexpr size_t APPEARS = 4, ROUND = 7, GO_TO = APPEARS + 4 * ROUND;
  const int usable = m_asked ? FirstUsableMove() : -1;
  const size_t since = step % (GO_TO + 2 * 8);
  if (usable > 0 && since < GO_TO)
  {
    if (since < APPEARS)
      return Key::None;
    const std::array<Key, ROUND> round{Key::A,
                                       Key::Up,
                                       Key::Left,
                                       (usable & 1) != 0 ? Key::Right : Key::None,
                                       (usable & 2) != 0 ? Key::Down : Key::None,
                                       Key::A,
                                       Key::A};
    return round[(since - APPEARS) % ROUND];
  }
  if (!m_asked || step < PATIENCE)
    return Key::A;
  constexpr std::array<Key, 4> AWAY{Key::Down, Key::Right, Key::Up, Key::Left};
  const size_t round = (step - PATIENCE) / 8;
  switch ((step - PATIENCE) % 8)
  {
  case 0:
  case 1:
    return Key::B;
  case 3:
    return AWAY[round % 4];
  case 5:
    return AWAY[(round + round / 4) % 4];
  default:
    return Key::A;
  }
}

// A new Pokemon stands on a position: nothing that was tied to the old one still holds.
void Session::Enter(int position, std::uint32_t pokemon, int species, const ReadByte& read)
{
  Position& place = m_positions[position];
  if (IsOwn(position))
  {
    for (size_t i = 0; i < m_team.size(); ++i)
    {
      if (m_team[i].species == place.species && m_team[i].ability == NATURAL_CURE)
        m_status[i] = Healthy;
    }
  }
  else
  {
    for (Seen& seen : m_seen)
    {
      // Starmie, Celebi, Blissey, Chansey, Roselia, Swablu and Altaria may well have Natural Cure.
      constexpr int CURED[] = {121, 251, 242, 113, 315, 333, 334};
      if (seen.species == place.species && OneOf(DexNumber(seen.species), CURED))
        seen.status = Healthy;
    }
  }
  place = {};
  place.pokemon = pokemon;
  place.species = species;
  for (std::uint32_t i = 0; i < 4; ++i)
    place.pp += read(pokemon + 4 + MON_PP + i * 4);

  if (const Weather weather = WeatherOf(DexNumber(species)); weather != Weather::None)
  {
    m_weather = weather;
    m_weather_until = FOREVER;
  }
}

// What the last move did, once it is over.
void Session::Settle()
{
  const LastMove last = std::exchange(m_last, LastMove{});
  if (last.actor < 0)
    return;
  Position& actor = m_positions[last.actor];
  SideEffects& side = m_sides[last.actor / 2];
  const int until = last.turn + 5;

  constexpr int RECHARGING[] = {63, 307, 308, 338};
  switch (last.move)
  {
  case RainDance:
  case SunnyDay:
  case Sandstorm:
  case Hail:
    m_weather = last.move == RainDance ? Weather::Rain :
                last.move == SunnyDay  ? Weather::Sun :
                last.move == Sandstorm ? Weather::Sand :
                                         Weather::Hail;
    m_weather_until = until;
    return;
  case Reflect:
    side.reflect_until = std::max(side.reflect_until, until);
    return;
  case LightScreen:
    side.light_screen_until = std::max(side.light_screen_until, until);
    return;
  case Safeguard:
    side.safeguard_until = std::max(side.safeguard_until, until);
    return;
  case Protect:
  case Detect:
  case Endure:
    actor.protect_turn = last.turn;
    return;
  case Substitute:
    actor.substitute = true;
    return;
  case Ingrain:
    actor.cannot_leave = true;
    return;
  case PerishSong:
    for (Position& place : m_positions)
    {
      if (place.perish_turn < 0)
        place.perish_turn = last.turn;
    }
    return;
  case HealBell:
  case Aromatherapy:
    if (IsOwn(last.actor))
    {
      std::ranges::fill(m_status, Healthy);
    }
    else
    {
      for (Seen& seen : m_seen)
        seen.status = Healthy;
    }
    return;
  default:
    break;
  }

  if (last.missed || last.target < 0 || last.target == last.actor)
    return;
  Position& target = m_positions[last.target];
  if (target.pokemon != last.target_pokemon)
    return;
  if (OneOf(last.move, RECHARGING))
    actor.recharge_turn = last.turn;
  if (last.move == BrickBreak)
  {
    SideEffects& broken = m_sides[last.target / 2];
    broken.reflect_until = broken.light_screen_until = -1;
  }

  constexpr int CONFUSING[] = {48, 109, 186, 207, 223, 260, 298};
  constexpr int HOLDING[] = {20, 35, 83, 128, 250, 328};
  constexpr int BLOCKING[] = {169, 212, 335};
  if (IsAttack(last.move))
    target.substitute = false;
  if (OneOf(last.move, CONFUSING))
    target.confused_until = last.turn + 3;
  if (OneOf(last.move, HOLDING))
    target.held_until = last.turn + 4;
  if (OneOf(last.move, BLOCKING))
    target.cannot_leave = true;
  switch (last.move)
  {
  case LeechSeed:
    target.seeded = true;
    break;
  case Taunt:
    target.taunt_until = last.turn + 2;
    break;
  case Torment:
    target.tormented = true;
    break;
  case Encore:
    target.encore_until = last.turn + 4;
    target.encore_move = target.last_move;
    break;
  case Disable:
    target.disable_until = last.turn + 4;
    target.disable_move = target.last_move;
    break;
  default:
    break;
  }
}

bool Session::EndsBattle(const ReadByte& read) const
{
  return (m_turn != 0 || !m_seen.empty()) && Read16(read, FLOOR_PHASE) == 0;
}

void Session::Field(const ReadByte& read)
{
  if (Read16(read, FLOOR_PHASE) == 0)
  {
    if (!EndsBattle(read))
      return;
    // The battle is over; a rematch starts afresh.
    m_turn = 0;
    m_positions = {};
    m_sides = {};
    m_seen.clear();
    std::ranges::fill(m_status, Healthy);
    m_last = {};
    m_weather = Weather::None;
    m_weather_until = -1;
    m_plan.reset();
    m_plan_turn = -1;
    m_thought.reset();
    m_last_question.clear();
    // Nobody waits for an answer any more, as after the other side gave up.
    m_question = {};
    m_asked = false;
    // Nor does the rest of a question come that was still on its way.
    m_in_block = false;
    m_block.clear();
    ++m_waits;
    return;
  }

  if (const int turn = Read16(read, FLOOR_TURN); turn != m_turn)
  {
    Settle();
    m_turn = turn;
  }
  if (m_last.actor >= 0 &&
      read(POSITIONS[m_last.actor] + POSITION_MOVE + MOVE_RESULT) == RESULT_MISSED)
  {
    m_last.missed = true;
  }

  const int attacker = PositionOf(Read32(read, FLOOR_ATTACKER));
  for (int i = 0; i < 4; ++i)
  {
    const std::uint32_t pokemon = Read32(read, POSITIONS[i] + 4);
    if (pokemon < 0x80000000 || pokemon >= 0x817FFF00)
      continue;
    const std::uint32_t data = pokemon + 4;
    const int species = Read16(read, data);
    const int level = read(data + MON_LEVEL);
    if (DexNumber(species) == 0 || level == 0 || level > 100)
      continue;
    Position& place = m_positions[i];
    if (pokemon != place.pokemon || species != place.species)
      Enter(i, pokemon, species, read);

    const int hp = Read16(read, data + MON_HP);
    const Status status = StatusOf(read(data + MON_STATUS));
    Seen* seen = nullptr;
    if (IsOwn(i))
    {
      for (size_t k = 0; k < m_team.size(); ++k)
      {
        if (m_team[k].species == species)
          m_status[k] = status;
      }
    }
    else
    {
      const auto it = std::ranges::find(m_seen, species, &Seen::species);
      seen = it == m_seen.end() ? &m_seen.emplace_back(Seen{.species = species}) : &*it;
      seen->level = level;
      seen->hp = float(hp);
      seen->max_hp = std::max(seen->max_hp, hp);
      seen->status = status;
    }

    int pp = 0;
    std::array<int, 4> moves{};
    for (std::uint32_t k = 0; k < 4; ++k)
    {
      moves[k] = Read16(read, data + MON_MOVES + k * 4);
      pp += read(data + MON_PP + k * 4);
    }
    // A move was used: its PP went down (Pokemon that flinch or sleep spend none).
    if (pp < place.pp && attacker == i)
    {
      Settle();
      const int move = Read16(read, POSITIONS[i] + POSITION_MOVE + MOVE_ID);
      if (std::ranges::find(moves, move) != moves.end())
      {
        place.last_move = move;
        m_last = {i, PositionOf(Read32(read, FLOOR_TARGET)), move, m_turn, 0, 0, false};
        if (m_last.target >= 0)
          m_last.target_pokemon = m_positions[m_last.target].pokemon;
        if (seen && std::ranges::find(seen->moves, move) == seen->moves.end())
          seen->moves.push_back(move);
      }
    }
    place.pp = pp;
  }
}

void Session::StartBlock()
{
  m_picking = 0;
  m_asked = true;
  ++m_waits;
  m_block.clear();
  m_in_block = true;
  m_question.open = false;
}

bool Session::Word(const std::uint8_t* word, const ReadByte& read)
{
  const std::uint32_t value = std::uint32_t(word[0]) << 24 | std::uint32_t(word[1]) << 16 |
                              std::uint32_t(word[2]) << 8 | word[3];
  // Within a question these are its contents.
  if (!m_in_block && (value == 0x47585845 || value == 0x000000AA || value == 0x00000011))
    return false;
  if (m_pick_next)
  {
    // [most, fewest, 0, 1 = single or 2 = double battle] Pokemon to bring.
    m_pick_next = false;
    const int team = int(std::min<size_t>(m_team.size(), 6));
    if (word[1] >= 1 && word[1] <= word[0] && word[0] <= 6 && word[1] <= team)
    {
      m_picking = std::min<int>(word[0], team);
      m_pick_least = word[1];
      m_pick_most = word[0];
      m_pick_singles = word[3] == 1;
      m_picked = m_reports = 0;
      m_taken_back = false;
      ++m_waits;
    }
    return false;
  }
  if (!m_in_block && value == 0x00000077)
  {
    m_pick_next = true;
    return false;
  }
  if (!m_in_block)
  {
    if (value == 0x00000066)
      StartBlock();
    return false;
  }
  m_block.insert(m_block.end(), word, word + 4);
  // A new question in the middle of one: the old one was cut off.
  constexpr std::array<std::uint8_t, 4> START{0, 0, 0, 0x66};
  if (m_block.size() >= 8 && std::equal(START.begin(), START.end(), m_block.end() - 8) &&
      StartsQuestion(word))
  {
    StartBlock();
    m_block.assign(word, word + 4);
  }

  if (m_block.size() < 8)
    return false;
  const size_t size = QuestionSize(m_block);
  if (size == 0)
  {
    m_in_block = false;
    return false;
  }
  if (m_block.size() < size)
    return false;
  m_in_block = false;
  Settle();
  return Ask(read);
}

// Which of the team each of the party is, or nothing when one is none of them (after Transform).
// The place in the save says it. Should that not fit, the moves do, with the species and the item
// to tell two with the same moves apart. Nobody is taken twice.
std::vector<int> Session::FindMembers(const Asked& asked) const
{
  std::vector<int> out(asked.party.size(), -1);
  std::vector<bool> taken(m_team.size(), false);
  const auto fits = [&](size_t i, int index) {
    return index >= 0 && index < int(m_team.size()) && !taken[index] &&
           m_team[index].moves == asked.party[i].moves &&
           (i != size_t(asked.slot) || m_team[index].species == asked.species);
  };
  const auto take = [&](size_t i, int index) {
    out[i] = index;
    taken[index] = true;
  };
  for (size_t i = 0; i < out.size(); ++i)
  {
    if (fits(i, asked.party[i].place))
      take(i, asked.party[i].place);
  }
  // The one that is asked about first: its species is known.
  for (const bool is_asked : {true, false})
  {
    for (size_t i = 0; i < out.size(); ++i)
    {
      if (out[i] >= 0 || (i == size_t(asked.slot)) != is_asked)
        continue;
      int best = -1;
      for (int k = 0; k < int(m_team.size()); ++k)
      {
        if (fits(i, k) && (best < 0 || (m_team[best].item != asked.party[i].item &&
                                        m_team[k].item == asked.party[i].item)))
        {
          best = k;
        }
      }
      if (best < 0)
        return {};
      take(i, best);
    }
  }
  return out;
}

// A complete question is in m_block: takes down all there is to know for the answer.
bool Session::Ask(const ReadByte& read)
{
  Question& q = m_question;
  q = {};
  std::optional<Asked> asked = ReadQuestion(m_block);
  if (!asked || m_turn < 0)
    return false;
  q.asked = std::move(*asked);
  q.state.format = m_format;
  q.turn = m_turn;
  const size_t party = q.asked.party.size();

  // The same question again: XD did not take the bot's answer, so the GBA's own stands.
  std::vector<std::uint8_t> key{m_block[0], m_block[1], m_block[2], m_block[3],
                                std::uint8_t(m_turn), std::uint8_t(m_turn >> 8)};
  for (size_t i = 0; i < party; ++i)
  {
    const size_t at = (HEADER_WORDS + MON_WORDS * i) * 4;
    key.insert(key.end(), {m_block[at], m_block[at + 1]});
    key.insert(key.end(), m_block.begin() + at + 8, m_block.begin() + at + 20);
  }
  q.members = FindMembers(q.asked);
  if (q.members.empty())
    return false;
  if (key == m_last_question)
    return false;
  m_last_question = std::move(key);

  Side& own = q.state.sides[0];
  Side& foe = q.state.sides[1];
  for (size_t i = 0; i < party; ++i)
  {
    const Asked::Member& member = q.asked.party[i];
    Mon& mon = own.mons[i];
    mon = OwnMon(m_team[q.members[i]]);
    mon.hp = float(member.hp);
    std::tie(mon.item, mon.item_type) = ItemOf(member.item);
    mon.status = m_status[q.members[i]];
    for (size_t m = 0; m < 4; ++m)
      mon.moves[m].usable = member.moves[m] != 0 && member.pp[m] > 0;
  }

  // Foes: only what has come out so far, and only the moves it has shown.
  for (size_t i = 0; i < m_seen.size() && i < foe.mons.size(); ++i)
  {
    Seen& seen = m_seen[i];
    const size_t each = q.asked.doubles ? 2 : 1;
    for (size_t position = 0; position < each; ++position)
    {
      const Asked::Position& place = q.asked.positions[(1 - m_side) * each + position];
      if (place.species == seen.species && float(place.max_hp) >= seen.hp)
        seen.max_hp = std::max(1, place.max_hp);
    }
    Mon& mon = foe.mons[i];
    mon.species = DexNumber(seen.species);
    mon.max_hp = float(std::max(2, seen.max_hp));
    // As exactly as the HP bar shows it.
    mon.hp = seen.hp <= 0 ?
                 0 :
                 std::max(1.0f, std::round(seen.hp / mon.max_hp * 48) / 48 * mon.max_hp);
    mon.status = seen.status;
    for (size_t m = 0; m < seen.moves.size() && m < 4; ++m)
      mon.moves[m] = {seen.moves[m], 0, true};
    FillUnknown(&mon, seen.level, m_format);
  }
  // Where all six battle the other team may be smaller or larger than the bot's own.
  const size_t foes = AllSixBattle(m_format) && !m_foes.empty() ? m_foes.size() : party;
  foe.unseen = std::max(0, int(std::min<size_t>(foes, 6)) - int(m_seen.size()));

  q.state.weather = m_turn < m_weather_until ? m_weather : Weather::None;
  for (int side = 0; side < 2; ++side)
  {
    const SideEffects& effects = m_sides[side == 0 ? m_side : 1 - m_side];
    Side& out = q.state.sides[side];
    out.reflect = m_turn < effects.reflect_until;
    out.light_screen = m_turn < effects.light_screen_until;
    out.safeguard = m_turn < effects.safeguard_until;
  }

  for (int i = 0; i < 4; ++i)
  {
    if (!q.asked.doubles && i % 2 == 1)
      continue;
    Position& place = m_positions[i];
    const bool is_own = IsOwn(i);
    Side& side = is_own ? own : foe;
    int index = i % 2;
    if (!is_own)
    {
      const auto it = std::ranges::find(m_seen, place.species, &Seen::species);
      index = it == m_seen.end() ? -1 : int(it - m_seen.begin());
    }
    if (index < 0 || index >= 6 || (is_own && size_t(index) >= party))
      continue;
    Mon& mon = side.mons[index];
    if (mon.species == 0 || mon.hp <= 0)
      continue;
    side.active[i % 2] = index;
    for (std::uint32_t s = 0; s < 7; ++s)
    {
      const int stage = read(POSITIONS[i] + POSITION_STAGES + s);
      mon.boosts[s] = stage <= 12 ? stage - 6 : 0;
    }
    if (place.first_turn < 0 && !q.asked.replacing)
      place.first_turn = m_turn;
    mon.just_in = place.first_turn < 0 || place.first_turn == m_turn;
    mon.protected_last = place.protect_turn >= 0 && place.protect_turn == m_turn - 1;
    mon.recharging = place.recharge_turn >= 0 && place.recharge_turn == m_turn - 1;
    mon.confused = m_turn <= place.confused_until;
    mon.seeded = place.seeded;
    mon.substitute = place.substitute;
    mon.perish = place.perish_turn >= 0 ? std::max(1, place.perish_turn + 4 - m_turn) : 0;
    mon.trapped = place.cannot_leave || m_turn <= place.held_until;

    // For the one that is asked about XD says what can be chosen.
    const bool told = is_own && i % 2 == q.asked.slot && !q.asked.replacing;
    for (size_t m = 0; m < mon.moves.size(); ++m)
    {
      MoveSlot& slot = mon.moves[m];
      const int id = slot.id;
      const bool locked = !told && is_own && mon.item == Item::ChoiceBand &&
                          place.last_move != 0 && place.last_move != STRUGGLE &&
                          place.last_move != id;
      const bool encored = m_turn < place.encore_until && place.encore_move != 0 &&
                           place.encore_move != id;
      const bool disabled = m_turn < place.disable_until && place.disable_move == id;
      const bool taunted = m_turn < place.taunt_until && !IsAttack(id);
      const bool repeats = place.tormented && place.last_move == id;
      const bool blocked = told && q.asked.blocked[m] != 0;
      if (blocked || locked || encored || disabled || taunted || repeats)
        slot.usable = false;
    }
    if (told)
    {
      mon.trapped = mon.trapped || q.asked.trapped;
      // All that was worked out above leaves nothing, and XD does not say so: XD is right.
      if (!q.asked.only_struggle && std::ranges::none_of(mon.moves, &MoveSlot::usable))
      {
        for (size_t m = 0; m < mon.moves.size(); ++m)
          mon.moves[m].usable = mon.moves[m].id != 0 && q.asked.blocked[m] == 0;
      }
    }
  }

  // Abilities that keep the others in.
  for (int side = 0; side < 2; ++side)
  {
    for (const int holder_index : q.state.sides[1 - side].active)
    {
      if (holder_index < 0)
        continue;
      const int holder = q.state.sides[1 - side].mons[holder_index].species;
      for (const int index : q.state.sides[side].active)
      {
        if (index < 0)
          continue;
        Mon& mon = q.state.sides[side].mons[index];
        const bool shadow_tag = holder == 202 || holder == 360;
        constexpr int FLYING[] = {6, 12, 18, 130, 142, 144, 145, 146, 149, 169, 176, 226, 227, 249,
                                  250, 267, 291, 310, 334, 357, 373, 384};
        const bool arena_trap = (holder == 51 || holder == 50 || holder == 328) &&
                                mon.ability != LEVITATE && !OneOf(mon.species, FLYING);
        constexpr int STEEL[] = {81, 82, 205, 208, 212, 227, 303, 304, 305, 306, 374, 375, 376,
                                 379, 385};
        const bool magnet = (holder == 81 || holder == 82 || holder == 299) &&
                            OneOf(mon.species, STEEL);
        mon.trapped = mon.trapped || shadow_tag || arena_trap || magnet;
      }
    }
  }

  // A replacement is for whoever has fallen, or for the one passing its place on.
  if (q.asked.replacing)
  {
    for (size_t i = 0; i < (q.asked.doubles ? 2u : 1u); ++i)
      q.needed[i] = int(i) == q.asked.slot || own.active[i] < 0;
  }
  m_seed = m_seed * 1664525 + 1013904223;
  q.seed = m_seed;
  q.open = true;
  return true;
}

// Stands in for the engine of single battles: the one for doubles, with nobody beside.
Action Session::ChooseSingle(const Question& question, std::vector<Line>* weighed) const
{
  return question.asked.replacing ?
             ChooseSwitches(question.state, {true, false}, question.seed, weighed)[0] :
             ChooseMoves(question.state, question.seed, weighed)[0];
}

// Stands in as well: the team as it is.
std::vector<int> Session::OrderSingle(std::uint32_t) const
{
  std::vector<int> order(m_team.size());
  std::iota(order.begin(), order.end(), 0);
  return order;
}

void Session::Think()
{
  const Question& q = m_question;
  if (!q.open)
    return;
  // The second position's half of a plan made for both.
  if (m_plan && q.asked.slot == 1 && m_plan_turn == q.turn &&
      m_plan_switching == q.asked.replacing)
  {
    const Action& own = (*m_plan)[1];
    if (own.kind != Action::Kind::Pass)
      return;
  }
  std::vector<Line> lines;
  std::vector<Line>* const weighed = m_keeps_thoughts ? &lines : nullptr;
  if (!q.asked.doubles)
    m_plan = Actions{ChooseSingle(q, weighed)};
  else if (q.asked.replacing)
    m_plan = ChooseSwitches(q.state, q.needed, q.seed, weighed);
  else
    m_plan = ChooseMoves(q.state, q.seed, weighed);
  if (weighed)
  {
    std::ranges::stable_sort(lines, std::ranges::greater{}, &Line::score);
    m_thought = Thought{q.state, q.turn, q.asked.replacing, std::move(lines), *m_plan};
  }
  m_plan_turn = q.turn;
  m_plan_switching = q.asked.replacing;
}

// Puts the plan's choice in the place of the GBA's.
bool Session::Replace(std::uint8_t* word) const
{
  const Question& q = m_question;
  if (!m_plan || m_plan_turn != q.turn || m_plan_switching != q.asked.replacing)
    return false;
  const Action& action = (*m_plan)[q.asked.slot];
  const Side& own = q.state.sides[0];
  if (action.kind == Action::Kind::Switch)
  {
    const int first_bench = q.asked.doubles ? 2 : 1;
    if (action.to < first_bench || action.to >= 6 || own.mons[action.to].hp <= 0 ||
        q.asked.places[action.to] == Asked::Place::ComingIn)
    {
      return false;
    }
    word[0] = std::uint8_t(action.to);
    word[1] = 0;
    word[2] = SWITCH;
    return true;
  }
  if (action.kind != Action::Kind::Move || q.asked.replacing || own.active[q.asked.slot] < 0)
    return false;
  const MoveSlot& move = own.mons[own.active[q.asked.slot]].moves[action.move];
  if (!move.usable)
    return false;
  word[0] = std::uint8_t(action.move);
  word[1] = q.asked.doubles && TakesTarget(move.id) ?
                std::uint8_t((1 - m_side) * 2 + action.target) :
                NO_TARGET;
  word[2] = FIGHT;
  return true;
}

// Anything that XD takes, for when the GBA gave up and there is no plan.
void Session::GiveLegal(std::uint8_t* word) const
{
  const Asked& asked = m_question.asked;
  if (asked.replacing)
  {
    for (size_t i = asked.doubles ? 2 : 1; i < asked.party.size(); ++i)
    {
      if (asked.party[i].hp > 0 && asked.places[i] == Asked::Place::Bench)
      {
        word[0] = std::uint8_t(i);
        word[1] = 0;
        word[2] = SWITCH;
        return;
      }
    }
    return;
  }
  if (size_t(asked.slot) >= asked.party.size())
    return;
  const Asked::Member& member = asked.party[asked.slot];
  word[0] = 0;
  word[1] = STRUGGLE_TARGET;
  word[2] = FIGHT;
  for (size_t i = 0; i < 4 && !asked.only_struggle; ++i)
  {
    if (member.moves[i] == 0 || member.pp[i] == 0 || asked.blocked[i] != 0)
      continue;
    word[0] = std::uint8_t(i);
    word[1] = asked.doubles && TakesTarget(member.moves[i]) ? std::uint8_t((1 - m_side) * 2) :
                                                              NO_TARGET;
    return;
  }
}

bool Session::Answer(std::uint8_t* word)
{
  if (m_picking > 0)
  {
    if ((word[0] | word[1] | word[2]) == 0 && (word[3] == 0x01 || word[3] == 0xFF))
    {
      m_taken_back = word[3] != 0x01;
      m_picked += m_taken_back ? -1 : 1;
      ++m_reports;
      ++m_waits;
    }
    bool is_pick = false;
    for (int count = m_pick_least; count <= m_pick_most; ++count)
      is_pick = is_pick || IsPick(word, count);
    if (!is_pick)
      return false;
    const std::vector<int> order =
        ChooseOrder(m_seed + 7919u * std::uint32_t(m_picks_made++), m_pick_singles);
    word[0] = word[1] = word[2] = 0xFF;
    for (int i = 0; i < m_picking; ++i)
    {
      std::uint8_t& byte = word[i / 2];
      byte = i % 2 ? std::uint8_t((byte & 0x0F) | order[i] << 4) : std::uint8_t(0xF0 | order[i]);
    }
    m_picking = 0;
    ++m_waits;
    return true;
  }
  if (!IsChoice(word))
    return false;
  if (m_asked)
  {
    m_asked = false;
    ++m_waits;
  }
  Question& q = m_question;
  bool replaced = std::exchange(q.open, false) && Replace(word);
  if (!replaced && word[2] == GIVE_UP)
  {
    GiveLegal(word);
    replaced = word[2] != GIVE_UP;
  }
  ++(replaced ? m_answered : m_left_to_gba);
  return replaced;
}
}  // namespace XDNetplay::Bot
