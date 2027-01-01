// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "Core/XDPractice/PracticeSingles.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <utility>
#include <vector>
#ifdef BOT_TUNE
#include <cstdio>
#include <cstdlib>
#endif

namespace XDNetplay::Bot::Singles
{
namespace
{
struct Move
{
  const char* name = "";
  int type = 0, power = 0, accuracy = 0, priority = 0, target = 0, effect = 0;
  int status = 0, status_chance = 0;
  int boost_target = 0, boost_chance = 0;  // 1 = the user, 2 = the target
  std::array<signed char, 7> boosts{};
  int confuse = 0, flinch = 0, drain = 0, hits = 1, flags = 0;
};
constexpr int CAN_PROTECT = 1, CONTACT = 2, SOUND = 4, PAST_SUBSTITUTE = 8, HIGH_CRIT = 16;
constexpr int TARGET_SELF = 2;
struct Typical
{
  int move = 0, type = 0;
};
struct Species
{
  const char* name = "";
  std::array<int, 6> base{};
  std::array<int, 2> types{};
  int ability = 0, ability2 = 0;
  std::array<Typical, 4> typical{};
};
#include "Core/XDPractice/PracticeBotData.inc"
#include "Core/XDPractice/PracticeHumanDataOu.inc"

enum Type
{
  Normal, Fighting, Flying, PoisonType, Ground, Rock, Bug, Ghost, Steel,  // physical
  Fire, Water, Grass, Electric, Psychic, Ice, Dragon, Dark,
};
constexpr int HIDDEN_POWER = 237, PURSUIT = 228, THUNDER_WAVE = 86, LOW_KICK = 67;
constexpr int FLAME_WHEEL = 172, SACRED_FIRE = 221, TRI_ATTACK = 161;
constexpr int SHEDINJA = 292;
namespace Ab
{
constexpr int Drizzle = 2, SpeedBoost = 3, BattleArmor = 4, Sturdy = 5, Damp = 6, Limber = 7,
              SandVeil = 8, Static = 9, VoltAbsorb = 10, WaterAbsorb = 11, CloudNine = 13,
              CompoundEyes = 14, Insomnia = 15, Immunity = 17, FlashFire = 18, ShieldDust = 19,
              OwnTempo = 20, SuctionCups = 21, Intimidate = 22, ShadowTag = 23, RoughSkin = 24,
              WonderGuard = 25, Levitate = 26, EffectSpore = 27, Synchronize = 28, ClearBody = 29,
              NaturalCure = 30, SereneGrace = 32, SwiftSwim = 33, Chlorophyll = 34, Trace = 36,
              HugePower = 37, PoisonPoint = 38, InnerFocus = 39, MagmaArmor = 40, WaterVeil = 41,
              MagnetPull = 42, Soundproof = 43, RainDish = 44, SandStream = 45, Pressure = 46,
              ThickFat = 47, EarlyBird = 48, FlameBody = 49, HyperCutter = 52, Truant = 54,
              Hustle = 55, ShedSkin = 61, Guts = 62, MarvelScale = 63, LiquidOoze = 64,
              Overgrow = 65, Blaze = 66, Torrent = 67, Swarm = 68, RockHead = 69, Drought = 70,
              ArenaTrap = 71, VitalSpirit = 72, WhiteSmoke = 73, PurePower = 74, ShellArmor = 75,
              AirLock = 76;
}

// What a move does beside its damage, status and boosts.
enum class Fx : std::uint8_t
{
  Plain,
  Nothing,  // not played out; costs the turn
  Ohko,
  TwoTurn,
  OutOfReach,  // two turns, cannot be hit in between
  SolarBeam,
  Recharge,
  Rampage,
  Counter,
  MirrorCoat,
  Level,
  SuperFang,
  Endeavor,
  Flail,
  Eruption,
  Facade,
  Revenge,
  DreamEater,
  FakeOut,
  FocusPunch,
  BrickBreak,
  Thunder,
  Explode,
  Pursuit,
  RapidSpin,
  KnockOff,
  Thief,
  Heal,
  WeatherHeal,
  Rest,
  Wish,
  HealBell,
  Refresh,
  Substitute,
  Protect,
  Endure,
  Reflect,
  LightScreen,
  Safeguard,
  Haze,
  PsychUp,
  BellyDrum,
  Curse,
  LeechSeed,
  Spikes,
  Roar,
  BatonPass,
  SleepTalk,
  Snore,
  DestinyBond,
  PerishSong,
  MeanLook,
  Encore,
  Disable,
  Taunt,
  Trick,
  PainSplit,
  Yawn,
  Attract,
  Memento,
  Rain,
  Sun,
  Sand,
  Hail,
  BeatUp,
  Future,
};
constexpr Fx FxOf(int id)
{
  switch (id)
  {
  case 12: case 32: case 90: case 329:
    return Fx::Ohko;
  case 13: case 130: case 143:
    return Fx::TwoTurn;
  case 19: case 91: case 291: case 340:
    return Fx::OutOfReach;
  case 76:
    return Fx::SolarBeam;
  case 63: case 307: case 308: case 338:
    return Fx::Recharge;
  case 37: case 80: case 200:
    return Fx::Rampage;
  case 68:
    return Fx::Counter;
  case 243:
    return Fx::MirrorCoat;
  case 69: case 101:
    return Fx::Level;
  case 162:
    return Fx::SuperFang;
  case 283:
    return Fx::Endeavor;
  case 175: case 179:
    return Fx::Flail;
  case 284: case 323:
    return Fx::Eruption;
  case 263:
    return Fx::Facade;
  case 279:
    return Fx::Revenge;
  case 138:
    return Fx::DreamEater;
  case 252:
    return Fx::FakeOut;
  case 264:
    return Fx::FocusPunch;
  case 280:
    return Fx::BrickBreak;
  case 87:
    return Fx::Thunder;
  case 120: case 153:
    return Fx::Explode;
  case 228:
    return Fx::Pursuit;
  case 229:
    return Fx::RapidSpin;
  case 282:
    return Fx::KnockOff;
  case 168: case 343:
    return Fx::Thief;
  case 105: case 135: case 208: case 303:
    return Fx::Heal;
  case 234: case 235: case 236:
    return Fx::WeatherHeal;
  case 156:
    return Fx::Rest;
  case 273:
    return Fx::Wish;
  case 215: case 312:
    return Fx::HealBell;
  case 287:
    return Fx::Refresh;
  case 164:
    return Fx::Substitute;
  case 182: case 197:
    return Fx::Protect;
  case 203:
    return Fx::Endure;
  case 115:
    return Fx::Reflect;
  case 113:
    return Fx::LightScreen;
  case 219:
    return Fx::Safeguard;
  case 114:
    return Fx::Haze;
  case 244:
    return Fx::PsychUp;
  case 187:
    return Fx::BellyDrum;
  case 174:
    return Fx::Curse;
  case 73:
    return Fx::LeechSeed;
  case 191:
    return Fx::Spikes;
  case 18: case 46:
    return Fx::Roar;
  case 226:
    return Fx::BatonPass;
  case 214:
    return Fx::SleepTalk;
  case 173:
    return Fx::Snore;
  case 194:
    return Fx::DestinyBond;
  case 195:
    return Fx::PerishSong;
  case 169: case 212: case 335:
    return Fx::MeanLook;
  case 227:
    return Fx::Encore;
  case 50:
    return Fx::Disable;
  case 269:
    return Fx::Taunt;
  case 271:
    return Fx::Trick;
  case 220:
    return Fx::PainSplit;
  case 281:
    return Fx::Yawn;
  case 213:
    return Fx::Attract;
  case 262:
    return Fx::Memento;
  case 240:
    return Fx::Rain;
  case 241:
    return Fx::Sun;
  case 201:
    return Fx::Sand;
  case 258:
    return Fx::Hail;
  case 251:
    return Fx::BeatUp;
  case 248: case 353:
    return Fx::Future;
  case 117: case 217: case 255:
    return Fx::Nothing;  // Bide, Present, Spit Up
  default:
    return Fx::Plain;
  }
}

struct Weights
{
  float rounds = ROUNDS;
  float guesses = 8;     // what the other side may have hidden, tried side by side
  float explore = 0.6f;
  float trust = 0.7f;      // how far people's habits lead the search for the own side
  float foe_trust = 1.0f;  // and for the other
  float temperature = 0.005f;
  float human = 0.25f;  // among good moves, how much those are preferred that people play
  float unsure = 0.1f;  // what a move not tried yet is worth less than the position
  // Taken off in an open position for each time more than twice that the same was done.
  float bored = 0.01f;
  float bored_most = 0.08f;
  float haste = 0.003f;
  float daring = 0.02f;
};
#ifdef BOT_TUNE
Weights FromEnvironment()
{
  Weights w;
  if (const char* const text = std::getenv("BOT_WEIGHTS"))
  {
    std::sscanf(text, "%f,%f,%f,%f,%f,%f,%f,%f,%f,%f,%f,%f", &w.rounds, &w.guesses, &w.explore,
                &w.trust, &w.foe_trust, &w.temperature, &w.human, &w.unsure, &w.bored,
                &w.bored_most, &w.haste, &w.daring);
  }
  return w;
}
const Weights TUNE = FromEnvironment();
#else
constexpr Weights TUNE;
#endif

class Random
{
public:
  explicit Random(std::uint32_t seed) : m_state((seed * 2654435761u + 0x9E3779B9u) | 1u) {}
  std::uint32_t Next()
  {
    m_state ^= m_state << 13;
    m_state ^= m_state >> 17;
    m_state ^= m_state << 5;
    return m_state;
  }
  float Unit() { return float(Next() >> 8) / float(1 << 24); }
  bool Chance(float chance) { return Unit() < chance; }
  int Below(int count) { return int((std::uint64_t(Next() >> 1) * std::uint32_t(count)) >> 31); }

private:
  std::uint32_t m_state;
};

// ---------------------------------------------------------------------------------------------
// A battle as it is played on in the head: small, and copied for every look ahead.
// ---------------------------------------------------------------------------------------------

// Actions by number: 0-3 a move, 4-9 a switch, 10 nothing or Struggle.
constexpr int SWITCH = 4, NOTHING = 10, ACTIONS = 11;

// What does not change during a battle.
struct Slot
{
  const Move* move = &MOVES[0];
  int id = 0, type = 0;
  Fx fx = Fx::Nothing;
  bool physical = false;
  bool attack = false;  // does damage to the other side
  bool shown = false;
  float accuracy = 1;               // 2 = never misses
  std::array<float, 6> strength{};  // by target: the damage before boosts, without factor
  std::array<float, 6> factor{};    // by target: types, same type bonus and number of hits
  std::array<float, 6> rough{};     // the same as the move model was taught with
  std::array<float, 6> rough_factor{};
};
struct Card
{
  int species = 0;
  std::array<int, 2> types{};
  int ability = 0;
  int item_type = 0;
  float max_hp = 1;
  std::array<float, 5> stats{};
  bool grounded = true;
  bool hits_physically = false;
  float base_speed = 0;
  std::array<Slot, 4> slots{};
  // By target: the average of the best physical and special attack, without boosts.
  std::array<float, 6> physical{}, special{};
  std::array<float, 6> menace{};  // how the types and the shown moves do, as the model was taught
  float regain = 0;               // what it heals a turn when it has to, as a share
};
struct Fixed
{
  std::array<std::array<Card, 6>, 2> cards;
};

struct Body
{
  std::int16_t hp = 0;
  std::uint8_t status = Healthy;
  std::int8_t sleep = 0;  // turns still to lose
  bool resting = false;
  bool been_out = false;
  Item item = Item::None;
  std::array<std::int8_t, 4> pp{};
};
struct Out
{
  std::array<std::int8_t, 7> boosts{};
  std::int16_t substitute = 0;
  std::int16_t lost = 0;  // to the last hit this turn
  bool lost_physical = false;
  std::uint8_t turns_in = 0;
  std::uint8_t confused = 0, seeded = 0, cursed = 0, attracted = 0, flash_fire = 0, held = 0;
  std::uint8_t recharging = 0, loafing = 0, drowsy = 0, guards = 0, taunted = 0, perish = 0;
  std::uint8_t toxic = 0, destiny = 0, rampage = 0, talked = 0;
  // Slots are counted from 1, 0 = none.
  std::uint8_t charging = 0, last = 0, band = 0, encored = 0, encore_turns = 0, disabled = 0,
               disable_turns = 0;
  std::uint8_t blocked = 0;  // slots the game does not allow this turn
  bool may_leave = false;    // the game allows it this turn, whatever the other side may have
  bool protecting = false, enduring = false, flinched = false;
};
struct Half
{
  std::array<Body, 6> mons{};
  Out out;
  std::int8_t active = -1;
  std::int8_t todo = -1;
  std::uint8_t spikes = 0, reflect = 0, light_screen = 0, safeguard = 0, wish = 0, future = 0;
  std::int16_t future_damage = 0;
  bool switched_last = false;
  bool need = false;  // somebody has to come in
  bool passing = false;
};
enum class Result : std::uint8_t
{
  Open,
  Won,
  Lost,
  Drawn,
};
struct World
{
  std::array<Half, 2> halves;
  Weather weather = Weather::None;
  std::uint8_t weather_turns = 0;
  std::int8_t first = 0;
  bool turn_end_due = false;
  bool sleep_clause = true;
  Result result = Result::Open;
  std::int16_t turn = 1;
};

constexpr float STAGES[13] = {2 / 8.0f, 2 / 7.0f, 2 / 6.0f, 2 / 5.0f, 2 / 4.0f, 2 / 3.0f, 1,
                              1.5f,     2,        2.5f,     3,        3.5f,     4};
float Boosted(int stage)
{
  return STAGES[std::clamp(stage, -6, 6) + 6];
}

bool HasType(const Card& card, int type)
{
  return card.types[0] == type || card.types[1] == type;
}
float Effectiveness(const std::array<int, 2>& types, int type)
{
  float factor = CHART[type][types[0]] / 2.0f;
  if (types[1] != types[0])
    factor *= CHART[type][types[1]] / 2.0f;
  return factor;
}

Weather WeatherNow(const Fixed& fixed, const World& w)
{
  for (int side = 0; side < 2; ++side)
  {
    const int active = w.halves[side].active;
    if (active < 0 || w.halves[side].mons[active].hp <= 0)
      continue;
    const int ability = fixed.cards[side][active].ability;
    if (ability == Ab::CloudNine || ability == Ab::AirLock)
      return Weather::None;
  }
  return w.weather;
}

float SpeedOf(const Fixed& fixed, const World& w, int side, int index)
{
  const Card& card = fixed.cards[side][index];
  const Half& half = w.halves[side];
  float speed = card.stats[4];
  if (half.active == index)
    speed *= Boosted(half.out.boosts[4]);
  if (half.mons[index].status == Paralysis)
    speed *= 0.25f;
  if ((card.ability == Ab::SwiftSwim && WeatherNow(fixed, w) == Weather::Rain) ||
      (card.ability == Ab::Chlorophyll && WeatherNow(fixed, w) == Weather::Sun))
  {
    speed *= 2;
  }
  return speed;
}

float FlailPower(float share)
{
  return share > 0.69f ? 20 : share > 0.35f ? 40 : share > 0.2f ? 80 : share > 0.1f ? 100 :
         share > 0.04f ? 150 : 200;
}

// The highest damage of a hit, as the Gen 3 games work it out. In single battles nothing is halved
// for moves that would hit two.
float Damage(const Fixed& fixed, const World& w, int side, int index, int k, int target_index,
             bool crit = false)
{
  const Card& user = fixed.cards[side][index];
  const Slot& slot = user.slots[k];
  const float factor = slot.factor[target_index];
  if (factor <= 0 || !slot.attack)
    return 0;
  const Half& own = w.halves[side];
  const Half& other = w.halves[1 - side];
  const Body& body = own.mons[index];
  const Body& target = other.mons[target_index];
  const Card& target_card = fixed.cards[1 - side][target_index];
  float damage = slot.strength[target_index];
  const Weather weather = WeatherNow(fixed, w);
  switch (slot.fx)
  {
  case Fx::Level:
    return 100;
  case Fx::SuperFang:
    return std::max(1.0f, target.hp / 2.0f);
  case Fx::Endeavor:
    return std::max(0.0f, float(target.hp - body.hp));
  case Fx::Ohko:
    return target_card.ability == Ab::Sturdy ? 0.0f : float(target.hp);
  case Fx::Counter:
  case Fx::MirrorCoat:
    return 0;
  case Fx::BeatUp:
    // One hit by every healthy Pokemon of the party, by the base stats alone.
    damage = 0;
    for (int i = 0; i < 6; ++i)
    {
      if (own.mons[i].hp > 0 && own.mons[i].status == Healthy)
      {
        damage += 2 + 42 * 10 * SPECIES[fixed.cards[side][i].species].base[1] /
                          float(SPECIES[target_card.species].base[2]) / 50;
      }
    }
    return damage;
  case Fx::Flail:
    damage *= FlailPower(body.hp / user.max_hp);
    break;
  case Fx::Eruption:
    damage *= std::max(1.0f, 150 * body.hp / user.max_hp);
    break;
  case Fx::Facade:
    if (body.status == Burn || body.status == Paralysis || body.status == Poison ||
        body.status == Toxic)
      damage *= 2;
    break;
  case Fx::SolarBeam:
    if (weather != Weather::None && weather != Weather::Sun)
      damage /= 2;
    break;
  case Fx::DreamEater:
    if (target.status != Sleep)
      return 0;
    break;
  case Fx::Snore:
    if (body.status != Sleep)
      return 0;
    break;
  default:
    break;
  }
  int attack = own.active == index ? own.out.boosts[slot.physical ? 0 : 2] : 0;
  int defense = other.active == target_index ? other.out.boosts[slot.physical ? 1 : 3] : 0;
  if (crit)
  {
    attack = std::max(attack, 0);
    defense = std::min(defense, 0);
  }
  if (attack || defense)
    damage *= Boosted(attack) / Boosted(defense);
  if (slot.physical)
  {
    if (body.item == Item::ChoiceBand)
      damage *= 1.5f;
    if (body.status != Healthy && user.ability == Ab::Guts)
      damage *= 1.5f;
    else if (body.status == Burn)
      damage /= 2;
    if (target.status != Healthy && target_card.ability == Ab::MarvelScale)
      damage /= 1.5f;
  }
  if (!crit && slot.fx != Fx::BrickBreak && (slot.physical ? other.reflect : other.light_screen))
    damage /= 2;
  if (body.hp * 3 <= user.max_hp &&
      ((user.ability == Ab::Torrent && slot.type == Water) ||
       (user.ability == Ab::Blaze && slot.type == Fire) ||
       (user.ability == Ab::Overgrow && slot.type == Grass) ||
       (user.ability == Ab::Swarm && slot.type == Bug)))
  {
    damage *= 1.5f;
  }
  if (slot.type == Water || slot.type == Fire)
  {
    if (weather == Weather::Rain)
      damage *= slot.type == Water ? 1.5f : 0.5f;
    else if (weather == Weather::Sun)
      damage *= slot.type == Fire ? 1.5f : 0.5f;
    if (slot.type == Fire && own.active == index && own.out.flash_fire)
      damage *= 1.5f;
  }
  return (damage + 2) * factor * (crit ? 2 : 1);
}

float HitChance(const Fixed& fixed, const World& w, int side, int k)
{
  const Half& own = w.halves[side];
  const Half& other = w.halves[1 - side];
  const Slot& slot = fixed.cards[side][own.active].slots[k];
  if (slot.accuracy > 1)
    return 1;
  float chance = slot.accuracy;
  if (slot.fx == Fx::Ohko)
    return chance;
  const Weather weather = WeatherNow(fixed, w);
  if (slot.fx == Fx::Thunder && weather != Weather::None)
  {
    if (weather == Weather::Rain)
      return 1;
    if (weather == Weather::Sun)
      chance = 0.5f;
  }
  const int stage = std::clamp(own.out.boosts[5] - other.out.boosts[6], -6, 6);
  if (stage)
    chance *= stage > 0 ? (3 + stage) / 3.0f : 3.0f / (3 - stage);
  if (weather == Weather::Sand &&
      fixed.cards[1 - side][other.active].ability == Ab::SandVeil)
  {
    chance *= 0.8f;
  }
  if (other.mons[other.active].item == Item::BrightPowder)
    chance *= 0.9f;
  return std::min(chance, 1.0f);
}

int CountStanding(const Half& half)
{
  int count = 0;
  for (const Body& body : half.mons)
    count += body.hp > 0;
  return count;
}

bool CanLeave(const Fixed& fixed, const World& w, int side)
{
  const Half& own = w.halves[side];
  const Half& other = w.halves[1 - side];
  if (own.out.may_leave)
    return true;
  if (own.out.held)
    return false;
  if (other.active < 0 || other.mons[other.active].hp <= 0)
    return true;
  const Card& card = fixed.cards[side][own.active];
  switch (fixed.cards[1 - side][other.active].ability)
  {
  case Ab::ShadowTag:
    return card.ability == Ab::ShadowTag;
  case Ab::ArenaTrap:
    return !card.grounded;
  case Ab::MagnetPull:
    return !HasType(card, Steel);
  default:
    return true;
  }
}

// What a side may do, as a set of bits; never empty.
unsigned Legal(const Fixed& fixed, const World& w, int side)
{
  const Half& own = w.halves[side];
  const Half& other = w.halves[1 - side];
  constexpr unsigned NONE = 1u << NOTHING;
  if (w.result != Result::Open || (own.need || other.need ? !own.need : own.active < 0))
    return NONE;
  unsigned out = 0;
  const Out& o = own.out;
  if (!own.need)
  {
    if (o.recharging)
      return NONE;
    if (o.charging)
      return 1u << (o.charging - 1);
    const Card& card = fixed.cards[side][own.active];
    const Body& body = own.mons[own.active];
    const int only = o.band && body.item == Item::ChoiceBand ? o.band : o.encored;
    for (int k = 0; k < 4; ++k)
    {
      const Slot& slot = card.slots[k];
      if (!slot.id || body.pp[k] <= 0 || (o.blocked >> k & 1) || (only && only != k + 1) ||
          o.disabled == k + 1 || (o.taunted && slot.move->power <= 0 && !slot.attack))
        continue;
      out |= 1u << k;
    }
    if (!CanLeave(fixed, w, side))
      return out ? out : NONE;
  }
  for (int i = 0; i < 6; ++i)
  {
    if (i != own.active && own.mons[i].hp > 0)
      out |= 1u << (SWITCH + i);
  }
  // Struggle is there only when no move is.
  if (!own.need && !(out & 15))
    out |= NONE;
  return out ? out : NONE;
}

// Whether a move does nothing to the one that stands there.
bool MissesPoint(const Fixed& fixed, const World& w, int side, int k)
{
  const Half& other = w.halves[1 - side];
  if (other.active < 0)
    return false;
  const Slot& slot = fixed.cards[side][w.halves[side].active].slots[k];
  const Card& foe = fixed.cards[1 - side][other.active];
  if (slot.attack)
    return slot.factor[other.active] <= 0;
  if (slot.fx == Fx::LeechSeed)
    return other.out.seeded || HasType(foe, Grass);
  const int gives = slot.move->status;
  if (!gives)
    return false;
  const int status = other.mons[other.active].status;
  return (status != Healthy && status != Sleep) ||
         ((gives == Poison || gives == Toxic) &&
          (HasType(foe, PoisonType) || HasType(foe, Steel))) ||
         (gives == Burn && HasType(foe, Fire)) ||
         (slot.id == THUNDER_WAVE && HasType(foe, Ground));
}

// Whether a move does nothing at all, whatever the other side does this turn.
bool IsWasted(const Fixed& fixed, const World& w, int side, int k)
{
  const Half& own = w.halves[side];
  const Half& other = w.halves[1 - side];
  const Out& o = own.out;
  const Body& body = own.mons[own.active];
  const Card& card = fixed.cards[side][own.active];
  const Slot& slot = card.slots[k];
  const Move& move = *slot.move;
  switch (slot.fx)
  {
  case Fx::Spikes:
    return other.spikes >= 3;
  case Fx::Substitute:
    return o.substitute || body.hp * 4 <= card.max_hp;
  case Fx::BellyDrum:
    return o.boosts[0] >= 6 || body.hp * 2 <= card.max_hp;
  case Fx::Reflect:
    return own.reflect > 1;
  case Fx::LightScreen:
    return own.light_screen > 1;
  case Fx::Safeguard:
    return own.safeguard > 1;
  case Fx::Wish:
    return own.wish > 1;
  case Fx::SleepTalk:
  case Fx::Snore:
    return body.status != Sleep;
  case Fx::FakeOut:
    return o.turns_in > 1;
  case Fx::Future:
    return other.future > 1;
  case Fx::BatonPass:
    return CountStanding(own) < 2;
  case Fx::Roar:
    return CountStanding(other) < 2;
  case Fx::HealBell:
    return std::none_of(own.mons.begin(), own.mons.end(),
                        [](const Body& each) { return each.hp > 0 && each.status != Healthy; });
  default:
    break;
  }
  if (move.boost_target == 1 && !slot.attack && slot.fx == Fx::Plain)
  {
    for (int stat = 0; stat < 7; ++stat)
    {
      if (move.boosts[stat] > 0 && o.boosts[stat] < 6)
        return false;
    }
    return true;
  }
  // What the one there cannot be hit by may still be meant for another that comes in.
  return CountStanding(other) < 2 && MissesPoint(fixed, w, side, k);
}

// What may do something; can be empty.
unsigned Useful(const Fixed& fixed, const World& w, int side)
{
  unsigned out = Legal(fixed, w, side);
  for (int k = 0; k < 4; ++k)
  {
    if ((out >> k & 1) && !w.halves[side].out.charging && IsWasted(fixed, w, side, k))
      out &= ~(1u << k);
  }
  return out;
}

// What is worth a thought.
unsigned Sensible(const Fixed& fixed, const World& w, int side)
{
  const unsigned out = Useful(fixed, w, side);
  return out ? out : Legal(fixed, w, side);
}

class Turn
{
public:
  Turn(const Fixed& fixed, World* world, Random* random) : f(fixed), w(*world), m_random(*random) {}

  // Plays on until somebody has to choose again.
  void Play(int own, int other)
  {
    const std::array<int, 2> actions{own, other};
    if (w.halves[0].need || w.halves[1].need)
    {
      // Two at once are both there before Spikes and abilities come to them.
      bool came[2] = {false, false};
      for (int side = 0; side < 2; ++side)
      {
        Half& half = w.halves[side];
        if (!half.need)
          continue;
        half.need = false;
        if (actions[side] >= SWITCH && actions[side] < NOTHING)
        {
          Change(side, actions[side] - SWITCH, half.passing);
          came[side] = true;
        }
        half.passing = false;
      }
      const int faster = came[0] && came[1] && SpeedOf(f, w, 1, w.halves[1].active) >
                                                   SpeedOf(f, w, 0, w.halves[0].active) ? 1 : 0;
      for (const int side : {faster, 1 - faster})
      {
        if (came[side])
          Arrive(side);
      }
      CheckFainted();
      Continue();
      return;
    }
    Begin(actions);
    Continue();
  }

private:
  Body& Active(int side) { return w.halves[side].mons[w.halves[side].active]; }
  const Card& ActiveCard(int side) const { return f.cards[side][w.halves[side].active]; }

  void Begin(const std::array<int, 2>& actions)
  {
    w.turn_end_due = true;
    float speeds[2];
    int priorities[2] = {0, 0};
    for (int side = 0; side < 2; ++side)
    {
      Half& half = w.halves[side];
      half.todo = std::int8_t(actions[side]);
      half.switched_last = actions[side] >= SWITCH && actions[side] < NOTHING;
      speeds[side] = SpeedOf(f, w, side, half.active);
      if (actions[side] < SWITCH)
        priorities[side] = ActiveCard(side).slots[actions[side]].move->priority;
      if (Active(side).item == Item::QuickClaw && m_random.Chance(0.2f))
        speeds[side] = 100000;
    }
    const bool tie = speeds[0] == speeds[1];
    const int faster = tie ? m_random.Below(2) : speeds[0] > speeds[1] ? 0 : 1;
    const int switching = int(w.halves[0].switched_last) + int(w.halves[1].switched_last);
    if (switching == 1)
    {
      const int leaver = w.halves[0].switched_last ? 0 : 1, chaser = 1 - leaver;
      const int todo = w.halves[chaser].todo;
      if (todo < SWITCH && ActiveCard(chaser).slots[todo].fx == Fx::Pursuit)
      {
        w.halves[chaser].todo = -1;
        m_chasing = true;
        UseMove(chaser, todo);
        m_chasing = false;
      }
      // In Gen 3 the change goes on even when Pursuit has knocked out the one that leaves.
      Leave(leaver);
    }
    else if (switching == 2)
    {
      Leave(faster);
      Leave(1 - faster);
    }
    w.first = std::int8_t(priorities[0] == priorities[1] ? faster :
                          priorities[0] > priorities[1] ? 0 : 1);
    CheckFainted();
  }

  void Leave(int side)
  {
    Half& half = w.halves[side];
    const int to = half.todo - SWITCH;
    half.todo = -1;
    Enter(side, to, false);
  }

  void Continue()
  {
    while (w.result == Result::Open && !w.halves[0].need && !w.halves[1].need)
    {
      const int side = w.halves[w.first].todo >= 0 ? w.first : 1 - w.first;
      Half& half = w.halves[side];
      if (half.todo >= 0)
      {
        const int k = half.todo;
        half.todo = -1;
        UseMove(side, k);
        CheckFainted();
        continue;
      }
      if (w.turn_end_due)
      {
        w.turn_end_due = false;
        EndOfTurn();
        CheckFainted();
        continue;
      }
      ++w.turn;
      for (Half& each : w.halves)
      {
        Out& o = each.out;
        o.turns_in = std::uint8_t(std::min(o.turns_in + 1, 200));
        o.blocked = 0;
        o.may_leave = false;
        o.lost = 0;
        o.protecting = o.enduring = o.flinched = false;
      }
      return;
    }
  }

  // In Gen 3 nothing more is done by either side once somebody has fainted, and the next one comes
  // in before the end of the turn.
  void CheckFainted()
  {
    if (w.result != Result::Open)
      return;
    bool fainted = false;
    for (int side = 0; side < 2; ++side)
    {
      Half& half = w.halves[side];
      if (half.active >= 0 && half.mons[half.active].hp <= 0)
      {
        fainted = true;
        half.need = true;
        half.passing = false;
      }
    }
    if (!fainted)
      return;
    const int standing[2] = {CountStanding(w.halves[0]), CountStanding(w.halves[1])};
    if (!standing[0] || !standing[1])
    {
      w.result = standing[0] ? Result::Won : standing[1] ? Result::Lost : Result::Drawn;
      return;
    }
    for (Half& half : w.halves)
    {
      half.todo = -1;
      if (half.mons[half.active].hp > 0)
        half.need = half.passing = false;
    }
  }

  void Enter(int side, int index, bool passing)
  {
    Change(side, index, passing);
    Arrive(side);
  }

  void Change(int side, int index, bool passing)
  {
    Half& half = w.halves[side];
    Half& other = w.halves[1 - side];
    if (half.active >= 0)
    {
      Body& old = half.mons[half.active];
      // Turns slept through with Sleep Talk do not count for who leaves.
      if (old.status == Sleep)
        old.sleep = std::int8_t(std::min(old.sleep + half.out.talked, 4));
      if (f.cards[side][half.active].ability == Ab::NaturalCure && old.hp > 0)
      {
        old.status = Healthy;
        old.resting = false;
      }
    }
    const Out before = half.out;
    half.out = Out{};
    if (passing)
    {
      half.out.boosts = before.boosts;
      half.out.substitute = before.substitute;
      half.out.seeded = before.seeded;
      half.out.confused = before.confused;
      half.out.perish = before.perish;
      half.out.held = before.held;
      half.out.cursed = before.cursed;
    }
    else
    {
      other.out.held = 0;
    }
    other.out.attracted = 0;
    half.active = std::int8_t(index);
    half.mons[index].been_out = true;
  }

  void Arrive(int side)
  {
    Half& half = w.halves[side];
    Half& other = w.halves[1 - side];
    const Body& body = Active(side);
    const Card& card = ActiveCard(side);
    if (half.spikes && card.grounded)
    {
      constexpr int PARTS[4] = {1, 8, 6, 4};
      Lose(side, int(card.max_hp) / PARTS[std::min<int>(half.spikes, 3)]);
      if (body.hp <= 0)
        return;
    }
    switch (card.ability)
    {
    case Ab::Intimidate:
      if (other.active >= 0 && Active(1 - side).hp > 0 && !other.out.substitute)
        Lower(1 - side, 0, 1);
      break;
    case Ab::Drizzle:
      SetWeather(Weather::Rain, 0);
      break;
    case Ab::Drought:
      SetWeather(Weather::Sun, 0);
      break;
    case Ab::SandStream:
      SetWeather(Weather::Sand, 0);
      break;
    case Ab::Truant:
      half.out.loafing = 1;  // gone by the end of the turn
      break;
    default:
      break;
    }
  }

  void SetWeather(Weather weather, int turns)
  {
    w.weather = weather;
    w.weather_turns = std::uint8_t(turns);
  }

  // By a move. It fails when that weather is there already, and does not make it last longer.
  void CallWeather(Weather weather)
  {
    if (w.weather != weather)
      SetWeather(weather, 5);
  }

  void Lower(int side, int stat, int count)
  {
    const int ability = ActiveCard(side).ability;
    if (ability == Ab::ClearBody || ability == Ab::WhiteSmoke ||
        (stat == 0 && ability == Ab::HyperCutter))
    {
      return;
    }
    Body& body = Active(side);
    if (body.item == Item::WhiteHerb)
    {
      body.item = Item::None;
      return;
    }
    std::int8_t& boost = w.halves[side].out.boosts[stat];
    boost = std::int8_t(std::max(-6, boost - count));
  }
  void Raise(int side, int stat, int count)
  {
    std::int8_t& boost = w.halves[side].out.boosts[stat];
    boost = std::int8_t(std::clamp(boost + count, -6, 6));
  }

  void Lose(int side, int damage)
  {
    Body& body = Active(side);
    if (body.hp <= 0)
      return;
    body.hp = std::int16_t(std::max(0, body.hp - std::max(1, damage)));
  }
  void Gain(int side, int amount)
  {
    Body& body = Active(side);
    if (body.hp > 0)
      body.hp = std::int16_t(std::min(int(ActiveCard(side).max_hp), body.hp + std::max(1, amount)));
  }

  // In Gen 3 these are only eaten at the end of a turn.
  void EatBerry(int side)
  {
    Body& body = Active(side);
    const int max_hp = int(ActiveCard(side).max_hp);
    if (body.item == Item::SitrusBerry)
    {
      if (body.hp * 2 > max_hp)
        return;
      body.item = Item::None;
      Gain(side, 30);
      return;
    }
    if (body.hp * 4 > max_hp)
      return;
    switch (body.item)
    {
    case Item::LiechiBerry:
      Raise(side, 0, 1);
      break;
    case Item::GanlonBerry:
      Raise(side, 1, 1);
      break;
    case Item::PetayaBerry:
      Raise(side, 2, 1);
      break;
    case Item::ApicotBerry:
      Raise(side, 3, 1);
      break;
    case Item::SalacBerry:
      Raise(side, 4, 1);
      break;
    case Item::StarfBerry:
      Raise(side, m_random.Below(5), 2);
      break;
    default:
      break;
    }
    body.item = Item::None;
  }

  bool Afflict(int side, int status, bool from_rest = false)
  {
    Half& half = w.halves[side];
    Body& body = Active(side);
    const Card& card = ActiveCard(side);
    if (body.hp <= 0 || (body.status != Healthy && !from_rest))
      return false;
    if (!from_rest && half.safeguard)
      return false;
    const int ability = card.ability;
    switch (status)
    {
    case Burn:
      if (HasType(card, Fire) || ability == Ab::WaterVeil)
        return false;
      break;
    case Paralysis:
      if (ability == Ab::Limber)
        return false;
      break;
    case Poison:
    case Toxic:
      if (HasType(card, PoisonType) || HasType(card, Steel) || ability == Ab::Immunity)
        return false;
      break;
    case Freeze:
      if (HasType(card, Ice) || ability == Ab::MagmaArmor ||
          WeatherNow(f, w) == Weather::Sun)
        return false;
      break;
    case Sleep:
      if (ability == Ab::Insomnia || ability == Ab::VitalSpirit)
        return false;
      if (!from_rest && w.sleep_clause)
      {
        for (const Body& each : half.mons)
        {
          if (each.hp > 0 && each.status == Sleep && !each.resting)
            return false;
        }
      }
      break;
    default:
      return false;
    }
    body.status = std::uint8_t(status);
    half.out.toxic = 0;
    if (status == Sleep)
    {
      body.resting = from_rest;
      body.sleep = std::int8_t(from_rest ? 2 : 1 + m_random.Below(4));
      if (ability == Ab::EarlyBird)
        body.sleep /= 2;
    }
    if (body.item == Item::LumBerry || (body.item == Item::CuresSleep && status == Sleep) ||
        (body.item == Item::CuresOther &&
         card.item_type == (status == Toxic ? int(Poison) : status)))
    {
      body.item = Item::None;
      body.status = Healthy;
      body.resting = false;
    }
    else if (!from_rest && ability == Ab::Synchronize && status != Sleep && status != Freeze)
    {
      if (Active(1 - side).status == Healthy && !w.halves[1 - side].out.substitute &&
          ActiveCard(1 - side).ability != Ab::Synchronize)
      {
        Afflict(1 - side, status == Toxic ? Poison : status);
      }
    }
    return true;
  }

  void Confuse(int side)
  {
    Out& o = w.halves[side].out;
    if (o.confused || ActiveCard(side).ability == Ab::OwnTempo || w.halves[side].safeguard)
      return;
    if (Active(side).item == Item::LumBerry)
    {
      Active(side).item = Item::None;
      return;
    }
    o.confused = std::uint8_t(2 + m_random.Below(4));
  }

  void UseMove(int side, int k)
  {
    Half& own = w.halves[side];
    Out& o = own.out;
    Body& body = Active(side);
    const Card& card = ActiveCard(side);
    if (body.hp <= 0 || w.halves[1 - side].active < 0)
      return;
    o.destiny = 0;
    if (o.recharging)
    {
      o.recharging = 0;
      return;
    }
    if (k >= NOTHING)
    {
      Struggle(side);
      return;
    }
    const Slot& slot = card.slots[k];
    bool asleep = false;
    if (body.status == Sleep)
    {
      if (body.sleep <= 0)
      {
        body.status = Healthy;
        body.resting = false;
      }
      else
      {
        --body.sleep;
        asleep = true;
        if (slot.fx != Fx::SleepTalk && slot.fx != Fx::Snore)
        {
          o.talked = 0;
          Interrupt(&o);
          return;
        }
        ++o.talked;
      }
    }
    else if (body.status == Freeze)
    {
      if (!m_random.Chance(0.2f) && slot.id != FLAME_WHEEL && slot.id != SACRED_FIRE)
      {
        Interrupt(&o);
        return;
      }
      body.status = Healthy;
    }
    if (card.ability == Ab::Truant && o.loafing)
      return;
    if (o.flinched && !m_chasing)
      return Interrupt(&o);
    if (o.disabled == k + 1 || (o.taunted && !slot.attack && slot.move->power <= 0))
      return Interrupt(&o);
    if (o.confused)
    {
      if (--o.confused && m_random.Chance(0.5f))
      {
        const float hit = 42 * 40 * card.stats[0] * Boosted(o.boosts[0]) /
                              (card.stats[1] * Boosted(o.boosts[1])) / 50 + 2;
        Lose(side, int(hit * 0.925f));
        Interrupt(&o);
        return;
      }
    }
    if (body.status == Paralysis && m_random.Chance(0.25f))
      return Interrupt(&o);
    if (o.attracted && m_random.Chance(0.5f))
      return Interrupt(&o);
    if (slot.fx != Fx::Protect && slot.fx != Fx::Endure)
      o.guards = 0;
    if (!o.charging && !o.rampage)
    {
      const bool pressed = ActiveCard(1 - side).ability == Ab::Pressure &&
                           slot.move->target != TARGET_SELF && Active(1 - side).hp > 0;
      body.pp[k] = std::int8_t(std::max(0, body.pp[k] - (pressed ? 2 : 1)));
    }
    if (body.item == Item::ChoiceBand)
      o.band = std::uint8_t(k + 1);
    o.last = std::uint8_t(k + 1);
    if (slot.fx == Fx::SleepTalk || (slot.fx == Fx::Snore && !asleep))
    {
      if (!asleep || slot.fx == Fx::Snore)
        return;
      int choices[4], count = 0;
      for (int i = 0; i < 4; ++i)
      {
        const Fx fx = card.slots[i].fx;
        if (i != k && card.slots[i].id && fx != Fx::TwoTurn && fx != Fx::OutOfReach &&
            fx != Fx::SolarBeam && fx != Fx::FocusPunch && fx != Fx::SleepTalk)
          choices[count++] = i;
      }
      if (count)
        Execute(side, choices[m_random.Below(count)]);
      return;
    }
    Execute(side, k);
  }

  static void Interrupt(Out* o)
  {
    o->charging = 0;
    o->guards = 0;
    o->rampage = 0;
  }

  void Struggle(int side)
  {
    const Card& card = ActiveCard(side);
    const Card& target = ActiveCard(1 - side);
    if (Active(1 - side).hp <= 0 || w.halves[1 - side].out.protecting)
      return;
    const Out& o = w.halves[side].out;
    const Out& t = w.halves[1 - side].out;
    float hit = 42 * 50 * card.stats[0] * Boosted(o.boosts[0]) /
                (target.stats[1] * Boosted(t.boosts[1])) / 50;
    if (Active(side).status == Burn)
      hit /= 2;
    if (Active(side).item == Item::ChoiceBand)
      hit *= 1.5f;
    hit = (hit + 2) * (0.85f + 0.01f * m_random.Below(16));
    Strike(1 - side, int(hit), true);
    Lose(side, int(hit / 4));
  }

  // Returns what was taken off the Pokemon itself or off its substitute.
  int Strike(int side, int damage, bool physical, bool* broke_on_substitute = nullptr)
  {
    Half& half = w.halves[side];
    Body& body = Active(side);
    damage = std::max(1, damage);
    if (half.out.substitute)
    {
      if (broke_on_substitute)
        *broke_on_substitute = true;
      damage = std::min<int>(damage, half.out.substitute);
      half.out.substitute = std::int16_t(half.out.substitute - damage);
      return damage;
    }
    if (damage >= body.hp &&
        (half.out.enduring || (body.item == Item::FocusBand && m_random.Chance(0.1f))))
    {
      damage = body.hp - 1;
      if (damage <= 0)
        return 0;
    }
    damage = std::min<int>(damage, body.hp);
    half.out.lost = std::int16_t(damage);
    half.out.lost_physical = physical;
    Lose(side, damage);
    return damage;
  }

  void Execute(int side, int k)
  {
    Half& own = w.halves[side];
    Half& other = w.halves[1 - side];
    Out& o = own.out;
    Body& body = Active(side);
    Body& target = Active(1 - side);
    const Card& card = ActiveCard(side);
    const Card& target_card = ActiveCard(1 - side);
    const Slot& slot = card.slots[k];
    const Move& move = *slot.move;
    const bool there = target.hp > 0;

    // The first of two turns.
    if (slot.fx == Fx::TwoTurn || slot.fx == Fx::OutOfReach || slot.fx == Fx::SolarBeam)
    {
      const bool at_once = slot.fx == Fx::SolarBeam && WeatherNow(f, w) == Weather::Sun;
      if (!o.charging && !at_once)
      {
        o.charging = std::uint8_t(k + 1);
        return;
      }
      o.charging = 0;
    }
    if (slot.fx == Fx::Explode)
    {
      if (card.ability == Ab::Damp || (there && target_card.ability == Ab::Damp))
        return;
      body.hp = 0;
    }
    if (slot.fx == Fx::FocusPunch && o.lost > 0)
      return;
    if (slot.fx == Fx::Rampage)
    {
      if (!o.rampage)
        o.rampage = std::uint8_t(2 + m_random.Below(2));
      if (--o.rampage == 0)
        Confuse(side);
      else
        o.charging = std::uint8_t(k + 1);
      if (!o.rampage)
        o.charging = 0;
    }
    if (!slot.attack && Help(side, k))
      return;

    if (!there)
      return;
    if (slot.fx == Fx::Future)
    {
      if (!other.future)
      {
        other.future = 3;
        const float damage = m_random.Chance(slot.accuracy) ?
                                 Damage(f, w, side, own.active, k, other.active) * 0.925f :
                                 0.0f;
        other.future_damage = std::int16_t(std::min(damage, 30000.0f));
      }
      return;
    }
    if (other.out.protecting && (move.flags & CAN_PROTECT))
      return;
    if (other.out.charging &&
        target_card.slots[other.out.charging - 1].fx == Fx::OutOfReach)
      return;
    if ((move.flags & SOUND) && target_card.ability == Ab::Soundproof)
      return;
    if (!m_random.Chance(HitChance(f, w, side, k)))
      return;

    if (!slot.attack)
    {
      Hinder(side, k);
      return;
    }

    if (slot.fx == Fx::Counter || slot.fx == Fx::MirrorCoat)
    {
      const bool counter = slot.fx == Fx::Counter;
      if (o.lost > 0 && o.lost_physical == counter && slot.factor[other.active] > 0)
        Strike(1 - side, 2 * o.lost, counter);
      return;
    }
    if (slot.fx == Fx::FakeOut && o.turns_in > 1)
      return;
    if (slot.factor[other.active] <= 0)
    {
      Absorb(1 - side, slot);
      return;
    }
    const bool no_crits =
        target_card.ability == Ab::BattleArmor || target_card.ability == Ab::ShellArmor;
    const bool crit =
        !no_crits && m_random.Chance((move.flags & HIGH_CRIT) ? 0.125f : 0.0625f);
    float damage = Damage(f, w, side, own.active, k, other.active, crit);
    if (damage <= 0)
      return;
    if (slot.fx != Fx::Level && slot.fx != Fx::SuperFang && slot.fx != Fx::Endeavor &&
        slot.fx != Fx::Ohko)
    {
      damage *= 0.85f + 0.01f * m_random.Below(16);
    }
    if (m_chasing || (slot.fx == Fx::Revenge && o.lost > 0))
      damage *= 2;
    if (slot.fx == Fx::BrickBreak)
      other.reflect = other.light_screen = 0;
    bool stopped = false;
    // To Counter and Mirror Coat every Hidden Power is a physical attack.
    const int done =
        Strike(1 - side, int(damage), slot.physical || slot.id == HIDDEN_POWER, &stopped);
    if (slot.fx == Fx::Recharge)
      o.recharging = 1;

    if (move.drain > 0)
    {
      if (target_card.ability == Ab::LiquidOoze)
        Lose(side, done / 2);
      else
        Gain(side, done / 2);
    }
    else if (move.drain < 0 && card.ability != Ab::RockHead)
    {
      Lose(side, int(-done * move.drain / 100.0f));
    }
    if (body.item == Item::ShellBell && body.hp > 0)
      Gain(side, done / 8);
    if ((move.flags & CONTACT) && !stopped)
      Touch(side);
    if (slot.fx == Fx::RapidSpin && body.hp > 0)
    {
      own.spikes = 0;
      o.seeded = 0;
    }
    if (target.hp <= 0)
    {
      if (other.out.destiny)
        body.hp = 0;
    }
    else if (!stopped)
    {
      if (slot.fx == Fx::KnockOff)
        target.item = Item::None;
      else if (slot.fx == Fx::Thief && body.item == Item::None && target.item != Item::None)
        std::swap(body.item, target.item);
      const bool dusty = target_card.ability == Ab::ShieldDust;
      const float luck = card.ability == Ab::SereneGrace ? 0.02f : 0.01f;
      if (!dusty)
      {
        if (slot.id == TRI_ATTACK && m_random.Chance(20 * luck))
        {
          constexpr int THREE[3] = {Burn, Paralysis, Freeze};
          Afflict(1 - side, THREE[m_random.Below(3)]);
        }
        if (move.status && m_random.Chance(move.status_chance * luck))
          Afflict(1 - side, move.status);
        if (move.flinch && target_card.ability != Ab::InnerFocus &&
            m_random.Chance(move.flinch * luck))
          other.out.flinched = true;
        if (move.confuse && m_random.Chance(move.confuse * luck))
          Confuse(1 - side);
        if (move.boost_target == 2 && m_random.Chance(move.boost_chance * luck))
          Shift(1 - side, move, true);
      }
      if (target.status == Freeze && slot.type == Fire && slot.id != HIDDEN_POWER)
        target.status = Healthy;
    }
    if (move.boost_target == 1 && body.hp > 0 &&
        (move.boost_chance >= 100 ||
         m_random.Chance(move.boost_chance * (card.ability == Ab::SereneGrace ? 0.02f : 0.01f))))
    {
      Shift(side, move, false);
    }
  }

  void Shift(int side, const Move& move, bool by_foe)
  {
    for (int stat = 0; stat < 7; ++stat)
    {
      const int change = move.boosts[stat];
      if (change > 0 || (change < 0 && !by_foe))
      {
        if (change < 0 && Active(side).item == Item::WhiteHerb)
          Active(side).item = Item::None;
        else
          Raise(side, stat, change);
      }
      else if (change < 0)
      {
        Lower(side, stat, -change);
      }
    }
  }

  // An attack that does nothing to this Pokemon.
  void Absorb(int side, const Slot& slot)
  {
    const Card& card = ActiveCard(side);
    if ((card.ability == Ab::WaterAbsorb && slot.type == Water) ||
        (card.ability == Ab::VoltAbsorb && slot.type == Electric))
      Gain(side, int(card.max_hp) / 4);
    else if (card.ability == Ab::FlashFire && slot.type == Fire)
      w.halves[side].out.flash_fire = 1;
  }

  // The user of a contact move may suffer for it.
  void Touch(int user)
  {
    const Card& card = ActiveCard(1 - user);
    switch (card.ability)
    {
    case Ab::Static:
      if (m_random.Chance(1 / 3.0f))
        Afflict(user, Paralysis);
      break;
    case Ab::FlameBody:
      if (m_random.Chance(1 / 3.0f))
        Afflict(user, Burn);
      break;
    case Ab::PoisonPoint:
      if (m_random.Chance(1 / 3.0f))
        Afflict(user, Poison);
      break;
    case Ab::EffectSpore:
      if (m_random.Chance(0.1f))
      {
        constexpr int SPORES[3] = {Poison, Paralysis, Sleep};
        Afflict(user, SPORES[m_random.Below(3)]);
      }
      break;
    case Ab::RoughSkin:
      Lose(user, int(ActiveCard(user).max_hp) / 16);
      break;
    default:
      break;
    }
  }

  // Moves for the own side. False when the move goes at the other side.
  bool Help(int side, int k)
  {
    Half& own = w.halves[side];
    Half& other = w.halves[1 - side];
    Out& o = own.out;
    Body& body = Active(side);
    const Card& card = ActiveCard(side);
    const Slot& slot = card.slots[k];
    const int max_hp = int(card.max_hp);
    const Weather weather = WeatherNow(f, w);
    switch (slot.fx)
    {
    case Fx::Nothing:
      return true;
    case Fx::Heal:
      Gain(side, max_hp / 2);
      return true;
    case Fx::WeatherHeal:
      Gain(side, weather == Weather::None ? max_hp / 2 :
                 weather == Weather::Sun  ? max_hp * 2 / 3 :
                                            max_hp / 4);
      return true;
    case Fx::Rest:
      if (body.hp < max_hp && body.status != Sleep && Afflict(side, Sleep, true))
        body.hp = std::int16_t(max_hp);
      return true;
    case Fx::Wish:
      if (!own.wish)
        own.wish = 2;
      return true;
    case Fx::HealBell:
      for (Body& each : own.mons)
      {
        each.status = Healthy;
        each.resting = false;
      }
      return true;
    case Fx::Refresh:
      if (body.status != Sleep && body.status != Freeze)
        body.status = Healthy;
      return true;
    case Fx::Substitute:
      if (!o.substitute && body.hp > max_hp / 4 && max_hp >= 4)
      {
        Lose(side, max_hp / 4);
        o.substitute = std::int16_t(max_hp / 4);
      }
      return true;
    case Fx::Protect:
    case Fx::Endure:
    {
      const float chance = 1.0f / float(1 << std::min<int>(o.guards, 3));
      const bool works = other.todo >= 0 && m_random.Chance(chance);
      (slot.fx == Fx::Protect ? o.protecting : o.enduring) = works;
      o.guards = std::uint8_t(works ? o.guards + 1 : 0);
      return true;
    }
    case Fx::Reflect:
      if (!own.reflect)
        own.reflect = 5;
      return true;
    case Fx::LightScreen:
      if (!own.light_screen)
        own.light_screen = 5;
      return true;
    case Fx::Safeguard:
      if (!own.safeguard)
        own.safeguard = 5;
      return true;
    case Fx::Haze:
      o.boosts.fill(0);
      other.out.boosts.fill(0);
      return true;
    case Fx::PsychUp:
      o.boosts = other.out.boosts;
      return true;
    case Fx::BellyDrum:
      if (body.hp > max_hp / 2 && o.boosts[0] < 6)
      {
        Lose(side, max_hp / 2);
        o.boosts[0] = 6;
      }
      return true;
    case Fx::Curse:
      if (HasType(card, Ghost))
      {
        if (!other.out.cursed && !other.out.substitute && Active(1 - side).hp > 0)
        {
          other.out.cursed = 1;
          Lose(side, max_hp / 2);
        }
        return true;
      }
      Raise(side, 0, 1);
      Raise(side, 1, 1);
      Raise(side, 4, -1);
      return true;
    case Fx::Spikes:
      other.spikes = std::uint8_t(std::min(3, other.spikes + 1));
      return true;
    case Fx::BatonPass:
      if (CountStanding(own) > 1)
        own.need = own.passing = true;
      return true;
    case Fx::DestinyBond:
      o.destiny = 1;
      return true;
    case Fx::PerishSong:
      for (int each = 0; each < 2; ++each)
      {
        if (!w.halves[each].out.perish && ActiveCard(each).ability != Ab::Soundproof)
          w.halves[each].out.perish = 4;
      }
      return true;
    case Fx::Rain:
      CallWeather(Weather::Rain);
      return true;
    case Fx::Sun:
      CallWeather(Weather::Sun);
      return true;
    case Fx::Sand:
      CallWeather(Weather::Sand);
      return true;
    case Fx::Hail:
      CallWeather(Weather::Hail);
      return true;
    default:
      break;
    }
    if (slot.move->target != TARGET_SELF)
      return false;
    if (slot.move->boost_target == 1)
      Shift(side, *slot.move, false);
    return true;
  }

  // Moves that do something to the other Pokemon without damage.
  void Hinder(int side, int k)
  {
    Half& other = w.halves[1 - side];
    Out& o = w.halves[side].out;
    Out& t = other.out;
    Body& body = Active(side);
    Body& target = Active(1 - side);
    const Card& card = ActiveCard(side);
    const Card& target_card = ActiveCard(1 - side);
    const Slot& slot = card.slots[k];
    const Move& move = *slot.move;
    if (slot.fx == Fx::Roar)
    {
      int choices[6], count = 0;
      for (int i = 0; i < 6; ++i)
      {
        if (i != other.active && other.mons[i].hp > 0)
          choices[count++] = i;
      }
      if (count && target_card.ability != Ab::SuctionCups)
      {
        other.todo = -1;
        Enter(1 - side, choices[m_random.Below(count)], false);
      }
      return;
    }
    if (t.substitute && !(move.flags & PAST_SUBSTITUTE))
      return;
    switch (slot.fx)
    {
    case Fx::LeechSeed:
      if (!HasType(target_card, Grass))
        t.seeded = 1;
      return;
    case Fx::MeanLook:
      t.held = 1;
      return;
    case Fx::Encore:
      if (t.last && !t.encored && target.pp[t.last - 1] > 0 &&
          target_card.slots[t.last - 1].fx != Fx::Encore)
      {
        t.encored = t.last;
        t.encore_turns = std::uint8_t(3 + m_random.Below(4));
        if (other.todo >= 0 && other.todo < SWITCH)
          other.todo = std::int8_t(t.last - 1);
      }
      return;
    case Fx::Disable:
      if (t.last && !t.disabled)
      {
        t.disabled = t.last;
        t.disable_turns = std::uint8_t(2 + m_random.Below(4));
      }
      return;
    case Fx::Taunt:
      if (!t.taunted)
        t.taunted = 2;
      return;
    case Fx::Trick:
      std::swap(body.item, target.item);
      o.band = t.band = 0;
      return;
    case Fx::PainSplit:
    {
      const int half = std::max(1, (body.hp + target.hp) / 2);
      body.hp = std::int16_t(std::min(half, int(card.max_hp)));
      target.hp = std::int16_t(std::min(half, int(target_card.max_hp)));
      return;
    }
    case Fx::Yawn:
      if (target.status == Healthy && !t.drowsy)
        t.drowsy = 2;
      return;
    case Fx::Attract:
      if (m_random.Chance(0.5f))
        t.attracted = 1;
      return;
    case Fx::Memento:
      body.hp = 0;
      break;
    default:
      break;
    }
    if (move.status)
    {
      // Thunder Wave is the one status move that goes by types.
      if ((slot.id == THUNDER_WAVE && HasType(target_card, Ground)) ||
          (target_card.ability == Ab::FlashFire && slot.type == Fire))
      {
        return;
      }
      if (m_random.Chance(move.status_chance * 0.01f))
        Afflict(1 - side, move.status);
    }
    if (move.boost_target == 2)
      Shift(1 - side, move, true);
    if (move.confuse)
      Confuse(1 - side);
  }

  void EndOfTurn()
  {
    for (Half& half : w.halves)
    {
      for (std::uint8_t* const turns : {&half.reflect, &half.light_screen, &half.safeguard})
        *turns -= *turns > 0;
    }
    if (w.weather_turns && --w.weather_turns == 0)
      w.weather = Weather::None;
    const Weather weather = WeatherNow(f, w);
    const int faster = SpeedOf(f, w, 0, w.halves[0].active) >=
                               SpeedOf(f, w, 1, w.halves[1].active) ? 0 : 1;
    for (const int side : {faster, 1 - faster})
    {
      Half& half = w.halves[side];
      const Card& card = ActiveCard(side);
      if (half.future && --half.future == 0 && half.future_damage > 0 && Active(side).hp > 0)
        Strike(side, half.future_damage, true);
      if (half.wish && --half.wish == 0)
        Gain(side, int(card.max_hp) / 2);
      if (Active(side).hp <= 0)
        continue;
      if (weather == Weather::Sand && !HasType(card, Rock) && !HasType(card, Ground) &&
          !HasType(card, Steel) && card.ability != Ab::SandVeil)
        Lose(side, int(card.max_hp) / 16);
      else if (weather == Weather::Hail && !HasType(card, Ice))
        Lose(side, int(card.max_hp) / 16);
      else if (weather == Weather::Rain && card.ability == Ab::RainDish)
        Gain(side, int(card.max_hp) / 16);
    }
    for (const int side : {faster, 1 - faster})
    {
      if (Active(side).hp > 0)
        EndOfTurn(side);
    }
    for (Half& half : w.halves)
    {
      if (half.out.perish && --half.out.perish == 0)
        half.mons[half.active].hp = 0;
    }
  }

  void EndOfTurn(int side)
  {
    Half& half = w.halves[side];
    Out& o = half.out;
    Body& body = Active(side);
    const Card& card = ActiveCard(side);
    const int max_hp = int(card.max_hp);
    if (card.ability == Ab::Truant)
      o.loafing ^= 1;
    if (card.ability == Ab::SpeedBoost && o.turns_in > 0)
      Raise(side, 4, 1);
    if (card.ability == Ab::ShedSkin && body.status != Healthy && m_random.Chance(1 / 3.0f))
      body.status = Healthy;
    if (body.item == Item::Leftovers)
      Gain(side, max_hp / 16);
    else if (body.item >= Item::SalacBerry && body.item <= Item::SitrusBerry)
      EatBerry(side);
    if (o.seeded && Active(1 - side).hp > 0)
    {
      const int taken = std::min<int>(std::max(1, max_hp / 8), body.hp);
      Lose(side, taken);
      if (card.ability == Ab::LiquidOoze)
        Lose(1 - side, taken);
      else
        Gain(1 - side, taken);
    }
    if (body.hp <= 0)
      return;
    if (body.status == Burn || body.status == Poison)
    {
      Lose(side, max_hp / 8);
    }
    else if (body.status == Toxic)
    {
      o.toxic = std::uint8_t(std::min(o.toxic + 1, 15));
      Lose(side, std::max(1, max_hp / 16) * o.toxic);
    }
    if (body.hp > 0 && o.cursed)
      Lose(side, max_hp / 4);
    if (body.hp <= 0)
      return;
    if (o.drowsy && --o.drowsy == 0)
      Afflict(side, Sleep);
    o.taunted -= o.taunted > 0;
    if (o.encored && (--o.encore_turns == 0 || body.pp[o.encored - 1] <= 0))
      o.encored = 0;
    if (o.disabled && --o.disable_turns == 0)
      o.disabled = 0;
  }

  const Fixed& f;
  World& w;
  Random& m_random;
  bool m_chasing = false;
};

// ---------------------------------------------------------------------------------------------
// What the other side may have: one guess out of what people carry.
// ---------------------------------------------------------------------------------------------
bool Known(int species)
{
  return species > 0 && species < int(std::size(SPECIES));
}

// The place of one of these, drawn by weight; -1 when all are 0.
template <typename Weight>
int Draw(Random* random, int count, const Weight& weight)
{
  float total = 0;
  for (int i = 0; i < count; ++i)
    total += weight(i);
  if (total <= 0)
    return -1;
  float at = random->Unit() * total;
  int last = -1;
  for (int i = 0; i < count; ++i)
  {
    const float each = weight(i);
    if (each <= 0)
      continue;
    last = i;
    at -= each;
    if (at < 0)
      break;
  }
  return last;
}

int CountMoves(const Mon& mon)
{
  return int(std::count_if(mon.moves.begin(), mon.moves.end(),
                           [](const MoveSlot& slot) { return slot.id != 0; }));
}

void GuessMoves(Mon* mon, Random* random)
{
  const int place = OU_SET_PLACE[mon->species];
  int count = CountMoves(*mon);
  const auto has = [&](int id) {
    return std::any_of(mon->moves.begin(), mon->moves.end(),
                       [&](const MoveSlot& slot) { return slot.id == id; });
  };
  const auto add = [&](int id, int type) {
    if (count >= 4 || id <= 0 || has(id))
      return;
    const auto slot = std::find_if(mon->moves.begin(), mon->moves.end(),
                                   [](const MoveSlot& each) { return each.id == 0; });
    *slot = {id, type, -1, true, false};
    ++count;
  };
  while (place >= 0 && count < 4)
  {
    const int pick = Draw(random, 10, [&](int i) {
      const int id = OU_SET_MOVE[place][i];
      if (!id || has(id))
        return 0.0f;
      float chance = OU_SET_MOVE_PCT[place][i] + 0.1f;
      for (int k = 0; k < 10; ++k)
      {
        if (OU_SET_MOVE[place][k] && has(OU_SET_MOVE[place][k]))
          chance *= OU_SET_PAIR[place][k][i] / 100.0f;
      }
      return chance;
    });
    if (pick < 0)
      break;
    add(OU_SET_MOVE[place][pick], -1);
  }
  const Species& species = SPECIES[mon->species];
  for (const Typical& typical : species.typical)
    add(typical.move, typical.type);
  // A plain attack of each of its types for what is still open.
  constexpr int PLAIN[17] = {216, 280, 332, 188, 89, 157, 224, 247, 231,
                             53,  57,  202, 85,  94, 58,  337, 242};
  for (const int type : species.types)
    add(PLAIN[type], -1);
  add(182, -1);  // Protect
  for (MoveSlot& slot : mon->moves)
  {
    if (slot.id != HIDDEN_POWER || slot.type >= 0)
      continue;
    const auto fits = [&](int type) { return !(slot.not_types >> type & 1); };
    int pick = place < 0 ? -1 : Draw(random, 3, [&](int i) {
      return fits(OU_SET_HIDDEN_POWER[place][2 * i]) ?
                 float(OU_SET_HIDDEN_POWER[place][2 * i + 1]) :
                 0.0f;
    });
    if (pick >= 0)
    {
      slot.type = OU_SET_HIDDEN_POWER[place][2 * pick];
      continue;
    }
    constexpr int USUAL[6] = {Grass, Ice, Fire, Fighting, Bug, Ghost};
    pick = Draw(random, 6, [&](int i) { return fits(USUAL[i]) ? 1.0f / (1 + i) : 0.0f; });
    slot.type = pick >= 0 ? USUAL[pick] : int(Grass);
  }
}

bool IsDamaging(const MoveSlot& slot)
{
  const Fx fx = FxOf(slot.id);
  return slot.id > 0 && slot.id < 355 &&
         (MOVES[slot.id].power > 0 || fx == Fx::Level || fx == Fx::SuperFang ||
          fx == Fx::Endeavor || fx == Fx::Ohko || fx == Fx::Counter || fx == Fx::MirrorCoat ||
          fx == Fx::Flail);
}
int TypeOf(const MoveSlot& slot)
{
  return slot.id == HIDDEN_POWER ? std::clamp(slot.type, 0, 16) : MOVES[slot.id].type;
}

void GuessRest(Mon* mon, Random* random)
{
  const Species& species = SPECIES[mon->species];
  const int place = OU_SET_PLACE[mon->species];
  int physical = 0, special = 0;
  bool raises = false;
  for (const MoveSlot& slot : mon->moves)
  {
    const Fx fx = FxOf(slot.id);
    const Move& move = MOVES[slot.id];
    if (move.power > 0 && fx != Fx::RapidSpin && fx != Fx::KnockOff && fx != Fx::Explode)
      ++(TypeOf(slot) <= Steel ? physical : special);
    else if (move.boost_target == 1 && move.power == 0)
      raises = true;
  }
  if (!mon->ability)
  {
    mon->ability = species.ability;
    if (species.ability2 && species.ability2 != species.ability)
    {
      const int pick = place < 0 ? -1 : Draw(random, 2, [&](int i) {
        return float(OU_SET_ABILITY[place][2 * i + 1]);
      });
      if (pick >= 0 && OU_SET_ABILITY[place][2 * pick])
        mon->ability = OU_SET_ABILITY[place][2 * pick];
      else if (random->Chance(0.5f))
        mon->ability = species.ability2;
      // Sand Veil is not allowed in OU.
      if (mon->ability == Ab::SandVeil)
        mon->ability = species.ability == Ab::SandVeil ? species.ability2 : species.ability;
      // Who hurts itself with its own move is there for the ability that prevents it.
      if ((species.ability == Ab::RockHead || species.ability2 == Ab::RockHead) &&
          std::any_of(mon->moves.begin(), mon->moves.end(), [](const MoveSlot& slot) {
            return MOVES[slot.id].drain < 0;
          }))
      {
        mon->ability = Ab::RockHead;
      }
    }
  }
  if (mon->item == Item::Unknown)
  {
    // Choice Band is never announced, so the tables cannot tell; who carries nothing but attacks
    // is likely to.
    if (!mon->no_choice_band && physical + special >= 4 && physical >= 2 &&
        random->Chance(mon->no_leftovers ? 0.9f : 0.5f))
    {
      mon->item = Item::ChoiceBand;
    }
    else
    {
      const int pick = place < 0 ? -1 : Draw(random, 3, [&](int i) {
        const OuItem& each = OU_SET_ITEM[place][i];
        return mon->no_leftovers && each.item == Item::Leftovers ? 0.0f : float(each.chance);
      });
      mon->item = pick >= 0           ? OU_SET_ITEM[place][pick].item :
                  mon->no_leftovers ? Item::Other :
                                      Item::Leftovers;
    }
  }
  if (mon->stats[4] > 0)
    return;
  // Where the effort went: nobody shows it, so it follows from the base stats and the moves.
  const auto& base = species.base;
  const bool attacks = physical + special >= 3 || (raises && physical + special >= 1);
  const bool fast = base[5] >= 65;
  const bool bulky = random->Chance(!attacks ? 0.95f : !fast ? 0.8f :
                                    mon->item == Item::ChoiceBand ? 0.1f : 0.35f);
  const bool hits_physically = physical > special || (physical == special && base[1] >= base[3]);
  std::array<int, 6> effort{};
  std::array<float, 6> nature{1, 1, 1, 1, 1, 1};
  const int main_attack = hits_physically ? 1 : 3;
  if (bulky)
  {
    effort[0] = 252;
    if (attacks && !fast && random->Chance(0.6f))
    {
      effort[main_attack] = 200;
      effort[2] = effort[4] = 28;
      nature[main_attack] = 1.1f;
    }
    else
    {
      const int wall = random->Chance(0.5f) ? 2 : 4;
      effort[wall] = 180;
      effort[wall == 2 ? 4 : 2] = 40;
      effort[5] = 36;
      nature[wall] = 1.1f;
    }
  }
  else
  {
    effort[main_attack] = 252;
    effort[fast ? 5 : 0] = 252;
    nature[fast && random->Chance(0.5f) ? 5 : main_attack] = 1.1f;
  }
  const int weak = hits_physically ? 3 : 1;
  if (!(physical && special))
    nature[weak] = 0.9f;
  for (int i = 0; i < 5; ++i)
  {
    const int stat = i + 1;
    mon->stats[i] =
        int((2 * base[stat] + 31 + effort[stat] / 4 + 5) * nature[stat]);
  }
  if (mon->speed_at_least > 0)
    mon->stats[4] = std::max(mon->stats[4], mon->speed_at_least);
  if (mon->speed_at_most > 0)
    mon->stats[4] = std::min(mon->stats[4], std::max(mon->speed_at_most, 1));
  const float share = std::clamp(mon->hp / std::max(mon->max_hp, 0.001f), 0.0f, 1.0f);
  mon->max_hp = mon->species == SHEDINJA ? 1.0f : float(2 * base[0] + 31 + effort[0] / 4 + 110);
  mon->hp = mon->hp <= 0 ? 0 : std::max(1.0f, share * mon->max_hp);
}

bool Traps(int ability, const Mon& other)
{
  const auto& types = SPECIES[other.species].types;
  switch (ability)
  {
  case Ab::ShadowTag:
    return other.ability != Ab::ShadowTag;
  case Ab::ArenaTrap:
    return other.ability != Ab::Levitate && types[0] != Flying && types[1] != Flying;
  case Ab::MagnetPull:
    return types[0] == Steel || types[1] == Steel;
  default:
    return false;
  }
}

// When the game lets the bot's Pokemon go, the other one does not hold it.
void RuleOutTrap(const State& state, Mon* foe)
{
  const Side& own = state.sides[0];
  if (own.active < 0 || own.active >= 6 || own.stay.cannot_leave || own.stay.held)
    return;
  const Mon& mon = own.mons[own.active];
  if (!Known(mon.species) || mon.hp <= 0 || !Traps(foe->ability, mon))
    return;
  const Species& species = SPECIES[foe->species];
  foe->ability = foe->ability == species.ability ? species.ability2 : species.ability;
  if (Traps(foe->ability, mon))
    foe->ability = 0;
}

// Fills in all that the state leaves open, one way it may be.
State GuessAll(const State& state, Random* random)
{
  State out = state;
  for (Side& side : out.sides)
  {
    int unseen = std::clamp(side.unseen, 0, 6);
    for (Mon& mon : side.mons)
    {
      if (Known(mon.species) || unseen <= 0)
        continue;
      const int pick = Draw(random, int(std::size(OU_SET_SPECIES)), [&](int i) {
        const int species = OU_SET_SPECIES[i];
        return std::any_of(side.mons.begin(), side.mons.end(),
                           [&](const Mon& each) { return each.species == species; }) ?
                   0.0f :
                   float(OU_SET_COUNT[i]);
      });
      mon = {};
      mon.species = OU_SET_SPECIES[std::max(pick, 0)];
      mon.hp = mon.max_hp = 1;
      --unseen;
    }
    for (Mon& mon : side.mons)
    {
      if (!Known(mon.species))
      {
        mon = {};
        continue;
      }
      for (MoveSlot& slot : mon.moves)
      {
        if (slot.id < 0 || slot.id >= int(std::size(MOVES)))
          slot = {};
      }
      const bool own = &side == &out.sides[0] && mon.stats[4] > 0;
      if (!own)
        GuessMoves(&mon, random);
      const bool open = mon.ability == 0;
      GuessRest(&mon, random);
      if (open && &side == &out.sides[1] && int(&mon - side.mons.data()) == side.active)
        RuleOutTrap(state, &mon);
      for (int& stat : mon.stats)
        stat = std::max(stat, 1);
    }
  }
  return out;
}

int MenaceBits(const Move& move)
{
  return OU_MOVE_KIND[&move - MOVES];
}
enum Kind
{
  KindStatus = 7,
  KindSetup = 8,
  KindHeals = 16,
  KindPhazes = 32,
  KindExplodes = 64,
  KindFirst = 128,
  KindMayMiss = 256,
  KindWasted = 512,
};

// How a hit does against a Pokemon by the two sides' types and abilities, 0 when it does nothing.
float TypeFactor(const Card& target, const Slot& slot)
{
  const int ability = target.ability;
  if ((ability == Ab::Levitate && slot.type == Ground) ||
      (ability == Ab::VoltAbsorb && slot.type == Electric) ||
      (ability == Ab::WaterAbsorb && slot.type == Water) ||
      (ability == Ab::FlashFire && slot.type == Fire) ||
      (ability == Ab::Soundproof && (slot.move->flags & SOUND)))
  {
    return 0;
  }
  const float factor = Effectiveness(target.types, slot.type);
  return ability == Ab::WonderGuard && factor <= 1 ? 0 : factor;
}

// The damage figure the move model was taught with, which knows base stats only; without what
// changes during a battle.
void Rough(const Card& user, const Card& target, Slot* slot, int j)
{
  const auto& from = SPECIES[user.species].base;
  const auto& to = SPECIES[target.species].base;
  const auto stat = [](int value) { return 2.0f * value + 57; };
  const float hp = target.species == SHEDINJA ? 1.0f : 2.0f * to[0] + 162;
  float factor = TypeFactor(target, *slot);
  slot->rough[j] = slot->rough_factor[j] = 0;
  if (!slot->attack || slot->fx == Fx::Counter || slot->fx == Fx::MirrorCoat)
    return;
  if (slot->fx == Fx::Level)
  {
    slot->rough_factor[j] = Effectiveness(target.types, slot->type) > 0 ? 1.0f : 0.0f;
    slot->rough[j] = 100 * 100 / hp;
    return;
  }
  float power = float(slot->move->power);
  switch (slot->fx)
  {
  case Fx::Flail:
  case Fx::Eruption:
    power = 1;
    break;
  case Fx::FocusPunch:
    power = 150;
    break;
  case Fx::TwoTurn:
  case Fx::OutOfReach:
  case Fx::SolarBeam:
  case Fx::Recharge:
    power /= 2;
    break;
  default:
    break;
  }
  if (slot->id == LOW_KICK)
    power = 80;
  if (target.ability == Ab::ThickFat && (slot->type == Fire || slot->type == Ice))
    power /= 2;
  float attack = stat(from[slot->physical ? 1 : 3]);
  float defense = stat(to[slot->physical ? 2 : 4]);
  if (slot->physical && (user.ability == Ab::HugePower || user.ability == Ab::PurePower))
    attack *= 2;
  if (slot->fx == Fx::Explode)
    defense /= 2;
  slot->rough[j] = 42 * power * slot->move->hits * attack / defense / 50;
  if (HasType(user, slot->type))
    factor *= 1.5f;
  slot->rough_factor[j] = factor * 0.925f * 100 / hp;
}

// Works out once what every move does to every Pokemon.
void Prepare(const State& state, Fixed* fixed, World* world)
{
  *world = {};
  world->weather = state.weather;
  world->weather_turns = std::uint8_t(std::clamp(state.weather_turns, 0, 200));
  world->sleep_clause = state.sleep_clause;
  world->turn = std::int16_t(std::clamp(state.turn, 1, 30000));
  for (int s = 0; s < 2; ++s)
  {
    const Side& side = state.sides[s];
    Half& half = world->halves[s];
    for (int i = 0; i < 6; ++i)
    {
      const Mon& mon = side.mons[i];
      Card& card = fixed->cards[s][i];
      card = {};
      if (!mon.species)
        continue;
      card.species = mon.species;
      card.types = SPECIES[mon.species].types;
      card.ability = mon.ability == Ab::Trace ? 0 : mon.ability;
      card.item_type = mon.item_type;
      card.max_hp = std::clamp(mon.max_hp, 1.0f, 2000.0f);
      for (int k = 0; k < 5; ++k)
        card.stats[k] = float(mon.stats[k]);
      card.grounded = !HasType(card, Flying) && card.ability != Ab::Levitate;
      card.hits_physically = mon.stats[0] > mon.stats[2];
      card.base_speed = float(SPECIES[mon.species].base[5]);
      Body& body = half.mons[i];
      body.hp = std::int16_t(
          mon.hp <= 0 ? 0 : std::clamp(int(std::lround(mon.hp)), 1, int(card.max_hp)));
      body.status = body.hp > 0 ? std::uint8_t(mon.status) : std::uint8_t(Healthy);
      body.resting = mon.status == Sleep && mon.resting;
      body.been_out = mon.been_out;
      body.item = mon.item;
      card.regain = mon.item == Item::Leftovers ? 1 / 16.0f : 0;
      for (int k = 0; k < 4; ++k)
      {
        const MoveSlot& from = mon.moves[k];
        Slot& slot = card.slots[k];
        if (!from.id)
          continue;
        slot.move = &MOVES[from.id];
        slot.id = from.id;
        slot.type = TypeOf(from);
        slot.fx = FxOf(from.id);
        slot.physical = slot.type <= Steel;
        slot.attack = IsDamaging(from) && slot.fx != Fx::Nothing;
        slot.shown = from.shown;
        const bool sure = slot.move->accuracy == 0 || slot.move->target == TARGET_SELF;
        slot.accuracy = sure ? 2.0f : slot.move->accuracy / 100.0f;
        if (!sure && card.ability == Ab::CompoundEyes)
          slot.accuracy *= 1.3f;
        if (!sure && card.ability == Ab::Hustle && slot.physical)
          slot.accuracy *= 0.8f;
        if (!sure)
          slot.accuracy = std::min(slot.accuracy, 1.0f);
        const int most = MaxPP(from.id);
        body.pp[k] = std::int8_t(std::clamp(from.pp < 0 ? most : from.pp, 0, 64));
        if (slot.fx == Fx::Heal || slot.fx == Fx::WeatherHeal)
          card.regain += 0.2f;
        else if (slot.fx == Fx::Rest || slot.fx == Fx::Wish)
          card.regain += 0.1f;
      }
    }
    Out& o = half.out;
    const Stay& stay = side.stay;
    const bool there =
        side.active >= 0 && side.active < 6 && fixed->cards[s][side.active].species != 0;
    half.active = std::int8_t(there ? side.active : -1);
    half.spikes = std::uint8_t(std::clamp(side.spikes, 0, 3));
    half.reflect = std::uint8_t(std::clamp(side.reflect, 0, 5));
    half.light_screen = std::uint8_t(std::clamp(side.light_screen, 0, 5));
    half.safeguard = std::uint8_t(std::clamp(side.safeguard, 0, 5));
    half.wish = std::uint8_t(std::clamp(side.wish, 0, 2));
    half.future = std::uint8_t(std::clamp(side.future, 0, 3));
    half.switched_last = side.switched_last;
    if (!there)
      continue;
    const Mon& mon = side.mons[side.active];
    const Card& card = fixed->cards[s][side.active];
    for (int k = 0; k < 7; ++k)
      o.boosts[k] = std::int8_t(std::clamp(stay.boosts[k], -6, 6));
    o.turns_in = std::uint8_t(std::clamp(stay.turns_in, 0, 200));
    if (stay.substitute > 0)
      o.substitute = std::int16_t(std::max(1.0f, std::min(stay.substitute, 0.25f) * card.max_hp));
    o.confused = stay.confused ? 3 : 0;
    o.seeded = stay.seeded;
    o.cursed = stay.cursed;
    o.attracted = stay.attracted;
    o.flash_fire = stay.flash_fire;
    o.held = stay.held || stay.cannot_leave;
    o.may_leave = s == 0 && !o.held;
    o.recharging = stay.recharging;
    o.loafing = stay.loafing;
    o.drowsy = std::uint8_t(std::clamp(stay.drowsy, 0, 2));
    o.guards = std::uint8_t(std::clamp(stay.guards, 0, 3));
    o.taunted = std::uint8_t(std::clamp(stay.taunted, 0, 2));
    o.perish = std::uint8_t(std::clamp(stay.perish, 0, 4));
    o.toxic = std::uint8_t(std::clamp(stay.toxic_turns, 0, 15));
    for (int k = 0; k < 4; ++k)
    {
      const MoveSlot& slot = mon.moves[k];
      if (!slot.id)
        continue;
      const std::uint8_t place = std::uint8_t(k + 1);
      if (slot.id == stay.last_move)
        o.last = place;
      if (slot.id == stay.charging)
        o.charging = place;
      if (slot.id == stay.encored)
      {
        o.encored = place;
        o.encore_turns = 2;
      }
      if (slot.id == stay.disabled)
      {
        o.disabled = place;
        o.disable_turns = 2;
      }
      if (s == 0 && !slot.usable)
        o.blocked = std::uint8_t(o.blocked | 1 << k);
    }
    // Who has just been handed the band is free until the next move; for the own side the game
    // tells.
    bool locked = s == 1 || !mon.moves[0].id;
    for (int k = 0; k < 4; ++k)
      locked |= mon.moves[k].id && k + 1 != o.last && !mon.moves[k].usable;
    if (mon.item == Item::ChoiceBand && !stay.new_item && locked)
      o.band = o.last;
  }
  for (int s = 0; s < 2; ++s)
  {
    for (Card& user : fixed->cards[s])
    {
      if (!user.species)
        continue;
      const Mon& mon = state.sides[s].mons[&user - fixed->cards[s].data()];
      for (int j = 0; j < 6; ++j)
      {
        const Card& target = fixed->cards[1 - s][j];
        if (!target.species)
          continue;
        const Mon& target_mon = state.sides[1 - s].mons[j];
        float menace = 0;
        for (const int type : user.types)
        {
          const bool floats = target.ability == Ab::Levitate && type == Ground;
          menace = std::max(menace, floats ? 0 : Effectiveness(target.types, type));
        }
        for (Slot& slot : user.slots)
        {
          if (!slot.id)
            continue;
          Rough(user, target, &slot, j);
          if (slot.shown && (slot.attack || slot.move->power > 0))
          {
            const bool floats = target.ability == Ab::Levitate && slot.type == Ground;
            menace = std::max(menace, floats ? 0 : Effectiveness(target.types, slot.type));
          }
          if (!slot.attack)
            continue;
          float factor = TypeFactor(target, slot);
          float power = float(slot.move->power);
          if (slot.fx == Fx::Flail || slot.fx == Fx::Eruption)
            power = 1;
          else if (slot.id == LOW_KICK)
            power = 70;
          float attack = user.stats[slot.physical ? 0 : 2];
          float defense = target.stats[slot.physical ? 1 : 3];
          if (slot.physical)
          {
            if (user.ability == Ab::HugePower || user.ability == Ab::PurePower)
              attack *= 2;
            if (user.ability == Ab::Hustle)
              attack *= 1.5f;
            if (mon.item == Item::ThickClub && (user.species == 104 || user.species == 105))
              attack *= 2;
          }
          else
          {
            if (mon.item == Item::SoulDew && (user.species == 380 || user.species == 381))
              attack *= 1.5f;
            if (mon.item == Item::LightBall && user.species == 25)
              attack *= 2;
            if (target_mon.item == Item::SoulDew &&
                (target.species == 380 || target.species == 381))
              defense *= 1.5f;
          }
          if (mon.item == Item::TypeBoost && mon.item_type == slot.type)
            attack *= 1.1f;
          if (target.ability == Ab::ThickFat && (slot.type == Fire || slot.type == Ice))
            attack /= 2;
          if (slot.fx == Fx::Explode)
            defense /= 2;
          if (HasType(user, slot.type))
            factor *= 1.5f;
          slot.strength[j] = 42 * power * attack / std::max(defense, 1.0f) / 50;
          slot.factor[j] = factor * std::max(slot.move->hits, 1);
          if (slot.fx == Fx::Future)
          {
            slot.factor[j] = 1;
          }
          else if (slot.fx == Fx::BeatUp)
          {
            slot.factor[j] = 6;
            slot.strength[j] = 42 * 10 * 90 / float(SPECIES[target.species].base[2]) / 50;
          }

          float usual = slot.fx == Fx::Level ?
                            (factor > 0 ? 100.0f : 0.0f) :
                            (slot.strength[j] + 2) * slot.factor[j] * 0.925f;
          usual *= std::min(slot.accuracy, 1.0f);
          if (slot.fx == Fx::Flail)
            usual *= 60;
          else if (slot.fx == Fx::Eruption)
            usual *= 100;
          else if (slot.fx == Fx::Recharge || slot.fx == Fx::TwoTurn ||
                   slot.fx == Fx::OutOfReach || slot.fx == Fx::SolarBeam ||
                   slot.fx == Fx::FocusPunch || slot.fx == Fx::DreamEater ||
                   slot.fx == Fx::Snore)
            usual /= 2;
          else if (slot.fx == Fx::Explode || slot.fx == Fx::Ohko || slot.fx == Fx::SuperFang ||
                   slot.fx == Fx::Endeavor || slot.fx == Fx::Counter ||
                   slot.fx == Fx::MirrorCoat || slot.fx == Fx::FakeOut)
            usual = 0;
          if (slot.physical && mon.item == Item::ChoiceBand)
            usual *= 1.5f;
          float& best = slot.physical ? user.physical[j] : user.special[j];
          best = std::max(best, usual);
        }
        user.menace[j] = menace > 0 ? std::log2(menace) : -3.0f;
      }
    }
  }
  // What an attack that is on its way will do.
  for (int s = 0; s < 2; ++s)
  {
    Half& half = world->halves[s];
    if (!half.future || half.active < 0)
      continue;
    half.future_damage = std::int16_t(fixed->cards[s][half.active].max_hp * 0.3f);
    for (int i = 0; i < 6; ++i)
    {
      for (int k = 0; k < 4; ++k)
      {
        if (fixed->cards[1 - s][i].slots[k].fx == Fx::Future)
        {
          half.future_damage = std::int16_t(
              std::min(Damage(*fixed, *world, 1 - s, i, k, half.active) * 0.8f, 30000.0f));
        }
      }
    }
  }
}

// How long a sleep goes on is not shown; only how long it has lasted.
void GuessSleep(const State& state, World* world, Random* random)
{
  for (int s = 0; s < 2; ++s)
  {
    for (int i = 0; i < 6; ++i)
    {
      const Mon& mon = state.sides[s].mons[i];
      Body& body = world->halves[s].mons[i];
      if (body.status != Sleep)
        continue;
      const int lost = std::clamp(mon.sleep_turns, 0, 4);
      if (body.resting)
        body.sleep = std::int8_t(std::max(0, 2 - lost));
      else  // one to four turns are lost
        body.sleep = std::int8_t(lost >= 4 ? 0 : lost == 0 ? 1 + random->Below(4) :
                                                            random->Below(5 - lost));
    }
  }
}

// ---------------------------------------------------------------------------------------------
// How people play, learnt from public games of the ladder and of tournaments.
// ---------------------------------------------------------------------------------------------
constexpr int ALL_INPUTS = OU_MOVE_INPUTS + OU_SWITCH_INPUTS;
constexpr int HIDDEN_UNITS = int(std::size(OU_HIDDEN_BIAS));
static_assert(std::size(OU_TURN_W) == ALL_INPUTS && std::size(OU_HIDDEN) == ALL_INPUTS &&
              std::size(OU_REPLACE_W) == OU_SWITCH_INPUTS);

// Adds up the model's answer while the inputs are worked out; most of them are 0.
class Taste
{
public:
  explicit Taste(bool replacing) : m_replacing(replacing)
  {
    std::copy(std::begin(OU_HIDDEN_BIAS), std::end(OU_HIDDEN_BIAS), m_hidden.begin());
  }
  void Add(int input, float value)
  {
    if (value == 0)
      return;
    m_sum += value * (m_replacing ? OU_REPLACE_W[input - OU_MOVE_INPUTS] : OU_TURN_W[input]);
    for (int h = 0; h < HIDDEN_UNITS; ++h)
      m_hidden[h] += value * OU_HIDDEN[input][h];
  }
  void Add(float value) { m_sum += value; }
  float Sum() const
  {
    float sum = m_sum;
    for (int h = 0; h < HIDDEN_UNITS; ++h)
      sum += std::max(0.0f, m_hidden[h]) * OU_HIDDEN_OUT[h];
    return sum;
  }

private:
  bool m_replacing;
  float m_sum = 0;
  std::array<float, HIDDEN_UNITS> m_hidden{};
};

int PositiveBoosts(const Out& o)
{
  int sum = 0;
  for (int i = 0; i < 5; ++i)
    sum += std::max<int>(0, o.boosts[i]);
  return sum;
}

// Share of the target's full HP in percent, as the model was taught.
float RoughDamage(const Fixed& fixed, const World& w, int side, int index, int k, int target_index)
{
  const Card& user = fixed.cards[side][index];
  const Slot& slot = user.slots[k];
  const Half& own = w.halves[side];
  const Half& other = w.halves[1 - side];
  const Body& body = own.mons[index];
  const Body& target = other.mons[target_index];
  const Card& target_card = fixed.cards[1 - side][target_index];
  if (!slot.attack)
    return 0;
  if (slot.fx == Fx::SuperFang)
    return HasType(target_card, Ghost) ? 0 : 50.0f * target.hp / target_card.max_hp;
  if (slot.rough_factor[target_index] <= 0 || slot.fx == Fx::Endeavor || slot.fx == Fx::Ohko)
    return 0;
  float damage = slot.rough[target_index];
  if (slot.fx == Fx::Level)
    return damage;
  const bool out = own.active == index;
  switch (slot.fx)
  {
  case Fx::Flail:
    damage *= FlailPower(body.hp / user.max_hp);
    break;
  case Fx::Eruption:
    damage *= std::max(1.0f, 150 * body.hp / user.max_hp);
    break;
  case Fx::Facade:
    if (body.status != Healthy)
      damage *= 2;
    break;
  case Fx::FakeOut:
    if (out && own.out.turns_in > 1)
      return 0;
    break;
  case Fx::DreamEater:
    if (target.status != Sleep)
      return 0;
    break;
  case Fx::SolarBeam:
    if (w.weather == Weather::Sun)
      damage *= 2;
    break;
  default:
    break;
  }
  if (out)
    damage *= Boosted(own.out.boosts[slot.physical ? 0 : 2]);
  damage /= Boosted(other.out.boosts[slot.physical ? 1 : 3]);
  if (slot.physical)
  {
    if (user.ability == Ab::Guts && body.status != Healthy)
      damage *= 1.5f;
    else if (body.status == Burn)
      damage /= 2;
    if (body.item == Item::ChoiceBand)
      damage *= 1.5f;
    if (user.species == 105)
      damage *= 2;
  }
  if (slot.physical ? other.reflect : other.light_screen)
    damage /= 2;
  damage += 2;
  if (w.weather == Weather::Rain)
    damage *= slot.type == Water ? 1.5f : slot.type == Fire ? 0.5f : 1;
  else if (w.weather == Weather::Sun)
    damage *= slot.type == Fire ? 1.5f : slot.type == Water ? 0.5f : 1;
  return damage * slot.rough_factor[target_index];
}

using Odds = std::array<float, ACTIONS>;

// How likely a person is to take each of the actions in `legal`. Each input has the number that
// the lists in PracticeHumanDataOu.inc give it.
Odds HumanOdds(const Fixed& fixed, const World& w, int side, unsigned legal)
{
  Odds odds{};
  if (legal == 1u << NOTHING)
  {
    odds[NOTHING] = 1;
    return odds;
  }
  const Half& own = w.halves[side];
  const Half& other = w.halves[1 - side];
  const bool replacing = own.need || own.active < 0;
  const int foe = other.active;
  if (foe < 0)
  {
    for (int a = 0; a < ACTIONS; ++a)
      odds[a] = legal >> a & 1 ? 1.0f / float(std::max(1, CountStanding(own))) : 0.0f;
    return odds;
  }
  const Body& foe_body = other.mons[foe];
  const Card& foe_card = fixed.cards[1 - side][foe];
  const Out& o = own.out;
  const Out& t = other.out;
  const float foe_hp = 100.0f * foe_body.hp / foe_card.max_hp;
  const float foe_speed = foe_card.base_speed * Boosted(t.boosts[4]) *
                          (foe_body.status == Paralysis ? 0.25f : 1.0f);
  int foe_boosts = PositiveBoosts(t);
  const bool first_turn = w.turn == 1;
  const bool foe_new = t.turns_in <= 1 && !first_turn;
  float best = 0, scores[ACTIONS];
  std::fill(std::begin(scores), std::end(scores), -1e9f);

  const int active = own.active;
  const bool here = !replacing && own.mons[active].hp > 0;
  float damage[4]{}, menace_here = 0, hp_here = 0, speed_here = 0;
  const int boosts = PositiveBoosts(o);
  if (here)
  {
    const Card& card = fixed.cards[side][active];
    const Body& body = own.mons[active];
    for (int k = 0; k < 4; ++k)
    {
      if (legal >> k & 1)
      {
        damage[k] = RoughDamage(fixed, w, side, active, k, foe);
        best = std::max(best, damage[k]);
      }
    }
    menace_here = fixed.cards[1 - side][foe].menace[active];
    hp_here = 100.0f * body.hp / card.max_hp;
    speed_here = card.base_speed * Boosted(o.boosts[4]) *
                 (body.status == Paralysis ? 0.25f : 1.0f);
    bool sleeper = false;
    for (const Body& each : other.mons)
      sleeper |= each.hp > 0 && each.status == Sleep && !each.resting;
    for (int k = 0; k < 4; ++k)
    {
      if (!(legal >> k & 1))
        continue;
      const Slot& slot = card.slots[k];
      const int bits = MenaceBits(*slot.move);
      const float d = damage[k];
      const bool hits = slot.attack && slot.fx != Fx::Counter && slot.fx != Fx::MirrorCoat;
      const bool knocks_out = hits && d >= std::max(foe_hp, 1.0f);
      Taste x(false);
      x.Add(0, 1);
      if (hits)
      {
        const float factor = slot.fx == Fx::SuperFang || slot.fx == Fx::Endeavor ||
                                     slot.fx == Fx::Ohko ? 1 :
                             slot.fx == Fx::Level ? slot.rough_factor[foe] :
                                                    TypeFactor(foe_card, slot);
        x.Add(1, std::min(d / std::max(foe_hp, 1.0f), 1.5f));
        x.Add(2, std::min(d / 100, 1.5f));
        x.Add(3, knocks_out);
        x.Add(4, d >= best && d > 0);
        x.Add(5, factor > 1);
        x.Add(6, factor > 0 && factor < 1);
        x.Add(7, factor == 0);
        x.Add(8, t.substitute > 0);
        x.Add(35, foe_new);
        x.Add(36, (bits & KindMayMiss) != 0);
      }
      const int status = bits & KindStatus;
      if (status && !hits)
      {
        const bool poisons = status == 3 || status == 4;
        const int ability = foe_card.ability;
        const bool immune =
            (poisons && (HasType(foe_card, PoisonType) || HasType(foe_card, Steel) ||
                         ability == Ab::Immunity)) ||
            (status == 5 && HasType(foe_card, Fire)) ||
            (slot.id == THUNDER_WAVE && HasType(foe_card, Ground)) ||
            (status == 1 && ability == Ab::Limber) ||
            (status == 2 && (ability == Ab::Insomnia || ability == Ab::VitalSpirit));
        const bool works = foe_body.status == Healthy && !t.substitute && !immune &&
                           !other.safeguard && !(status == 2 && sleeper);
        x.Add(works ? 9 : 10, 1);
        x.Add(11, works && status == 2);
      }
      else if (slot.fx == Fx::Curse ? !HasType(card, Ghost) : (bits & KindSetup) != 0)
      {
        x.Add(12, hp_here / 100);
        x.Add(13, boosts >= 2);
        x.Add(14, std::max(0.0f, menace_here));
      }
      else if (slot.fx == Fx::Wish)
      {
        x.Add(33, own.wish ? 0 : 1 - hp_here / 200);
      }
      else if (bits & KindHeals)
      {
        x.Add(15, 1 - hp_here / 100);
        x.Add(16, hp_here > 80);
      }
      else if (slot.fx == Fx::Spikes)
      {
        x.Add(other.spikes < 3 ? 17 : 18, 1);
        if (other.spikes < 3)
          x.Add(19, (CountStanding(other) - 1) / 5.0f);
      }
      else if (bits & KindPhazes)
      {
        x.Add(22, std::min(foe_boosts, 4) / 2.0f);
        x.Add(23, other.spikes / 3.0f);
      }
      else if (slot.fx == Fx::Protect || slot.fx == Fx::Endure)
      {
        x.Add(26, o.last == k + 1);
      }
      else if (slot.fx == Fx::Substitute)
      {
        x.Add(hp_here > 25 && !o.substitute ? 27 : 28, 1);
      }
      else if (slot.fx == Fx::BatonPass)
      {
        x.Add(31, std::min(boosts, 4) / 2.0f + (o.substitute > 0 ? 1 : 0));
      }
      else if (slot.fx == Fx::LeechSeed)
      {
        x.Add(32, !t.seeded && !HasType(foe_card, Grass) && !t.substitute);
      }
      else if (!hits)
      {
        x.Add(44, (bits & KindWasted) != 0);
      }
      if (slot.fx == Fx::RapidSpin)
      {
        x.Add(20, own.spikes / 3.0f + (o.seeded ? 1 : 0));
        x.Add(21, !own.spikes && !o.seeded);
      }
      if (bits & KindExplodes)
      {
        x.Add(24, hp_here / 100);
        x.Add(25, hp_here > 60);
      }
      x.Add(29, o.last == k + 1);
      if ((bits & KindFirst) && hits)
        x.Add(30, knocks_out);
      if (slot.id == PURSUIT)
        x.Add(34, foe_hp < 40 || HasType(foe_card, Psychic) || HasType(foe_card, Ghost));
      if (slot.fx == Fx::FocusPunch)
        x.Add(37, o.substitute > 0 || foe_body.status == Sleep);
      if (body.status == Sleep)
        x.Add(slot.fx == Fx::SleepTalk || slot.fx == Fx::Snore ? 38 : 39, 1);
      x.Add(40, body.pp[k] <= 2);
      x.Add(41, speed_here < foe_speed && menace_here >= 1 && hp_here < 50 && !knocks_out);
      if (slot.move->drain < 0)
        x.Add(42, hp_here < 30);
      x.Add(43, first_turn);
      float sum = x.Sum() + OU_MOVE_BIAS[slot.id];
      for (int i = 0; i < 4; ++i)
        sum += OU_MOVE_VS[slot.id][i] * OU_VS_MOVE[foe_card.species][i];
      scores[k] = sum;
    }
  }

  constexpr int S = OU_MOVE_INPUTS;
  const Slot* const last =
      t.last && foe_card.slots[t.last - 1].id != HIDDEN_POWER &&
              foe_card.slots[t.last - 1].attack ? &foe_card.slots[t.last - 1] : nullptr;
  for (int i = 0; i < 6; ++i)
  {
    if (!(legal >> (SWITCH + i) & 1))
      continue;
    const Card& card = fixed.cards[side][i];
    const Body& body = own.mons[i];
    const float hp = 100.0f * body.hp / card.max_hp;
    const float menace = foe_card.menace[i];
    float hit = 0;
    for (int k = 0; k < 4; ++k)
    {
      if (card.slots[k].id)
        hit = std::max(hit, RoughDamage(fixed, w, side, i, k, foe));
    }
    Taste x(replacing);
    x.Add(S, 1);
    x.Add(S + 1, hp / 100);
    x.Add(S + 2, body.status != Healthy);
    x.Add(S + 4, menace / 2);
    x.Add(S + 6, std::min(hit / std::max(foe_hp, 1.0f), 1.5f));
    x.Add(S + 12, card.grounded ? own.spikes / 3.0f : 0);
    x.Add(S + 18, body.status == Sleep);
    x.Add(S + 19, std::min(foe_boosts, 4) / 2.0f);
    if (last)
    {
      const bool floats = card.ability == Ab::Levitate && last->type == Ground;
      const float factor = floats ? 0 : Effectiveness(card.types, last->type);
      x.Add(S + 23, factor > 0 ? std::log2(factor) / 2 : -1.5f);
      x.Add(S + 24, factor == 0);
    }
    x.Add(S + 26, card.base_speed * (body.status == Paralysis ? 0.25f : 1.0f) > foe_speed);
    x.Add(S + 28, foe_body.status == Sleep);
    x.Add(S + 29, foe_new);
    x.Add(S + 30, !body.been_out);
    x.Add(S + 33, menace >= 1 && hp < 50);
    if (here)
    {
      const Body& leaver = own.mons[active];
      const float share = best / std::max(foe_hp, 1.0f);
      x.Add(S + 3, menace_here / 2);
      x.Add(S + 5, (menace_here - menace) / 2);
      x.Add(S + 7, std::min(share, 1.5f));
      x.Add(S + 8, share >= 1);
      x.Add(S + 9, hp_here / 100);
      x.Add(S + 10, leaver.status != Healthy);
      x.Add(S + 11, std::min<int>(o.toxic, 6) / 3.0f);
      x.Add(S + 13, std::min(boosts, 4) / 2.0f);
      x.Add(S + 14, o.substitute > 0);
      x.Add(S + 15, own.switched_last);
      x.Add(S + 16, o.turns_in <= 1 && !first_turn);
      x.Add(S + 17, leaver.status == Sleep);
      x.Add(S + 20, o.perish > 0);
      x.Add(S + 21, o.seeded > 0);
      x.Add(S + 22, leaver.item == Item::ChoiceBand && o.band && share < 0.3f);
      x.Add(S + 25, share < 0.25f);
      x.Add(S + 27, fixed.cards[side][active].ability == Ab::NaturalCure &&
                        leaver.status != Healthy);
      x.Add(S + 31, first_turn);
      x.Add(S + 32, speed_here < foe_speed && menace_here >= 1 && hp_here < 50);
    }
    float sum = x.Sum() + (replacing ? OU_REPLACE_IN : OU_SWITCH_IN)[card.species];
    if (!replacing && active >= 0)
      sum += OU_SWITCH_OUT[fixed.cards[side][active].species];
    for (int n = 0; n < 4; ++n)
      sum += OU_IN_VS[card.species][n] * OU_IN_VS[foe_card.species][4 + n];
    scores[SWITCH + i] = sum;
  }
  if (legal >> NOTHING & 1)
    scores[NOTHING] = 0;
  const float top = *std::max_element(std::begin(scores), std::end(scores));
  float total = 0;
  for (int a = 0; a < ACTIONS; ++a)
  {
    if (legal >> a & 1)
      total += odds[a] = std::exp(scores[a] - top);
  }
  for (float& x : odds)
    x /= total;
  return odds;
}

// ---------------------------------------------------------------------------------------------
// How good a position is. Learnt from who won, in games of the engine against itself.
// ---------------------------------------------------------------------------------------------
constexpr int ASSETS = 34;
using Assets = std::array<float, ASSETS>;

// The best average hit of the active Pokemon on the other one, as a share of what it has left.
float Threat(const Fixed& fixed, const World& w, int side)
{
  const Half& own = w.halves[side];
  const Half& other = w.halves[1 - side];
  const Body& body = own.mons[own.active];
  float best = 0;
  for (int k = 0; k < 4; ++k)
  {
    const Slot& slot = fixed.cards[side][own.active].slots[k];
    if (!slot.attack || body.pp[k] <= 0 ||
        (own.out.band && body.item == Item::ChoiceBand && own.out.band != k + 1))
      continue;
    float damage = Damage(fixed, w, side, own.active, k, other.active) * 0.925f;
    if (damage <= 0)
      continue;
    damage *= HitChance(fixed, w, side, k);
    if (slot.fx == Fx::Recharge || slot.fx == Fx::TwoTurn || slot.fx == Fx::OutOfReach ||
        slot.fx == Fx::SolarBeam || slot.fx == Fx::Explode || slot.fx == Fx::Future ||
        (slot.fx == Fx::FocusPunch && !own.out.substitute))
      damage /= 2;
    best = std::max(best, damage);
  }
  return std::min(1.2f, best / std::max<float>(1, float(other.mons[other.active].hp)));
}

float ActShare(const Body& body)
{
  return body.status == Paralysis ? 0.75f :
         body.status == Sleep     ? (body.sleep > 1 ? 0.35f : 0.6f) :
         body.status == Freeze    ? 0.25f :
                                    1.0f;
}

void Describe(const Fixed& fixed, const World& w, std::array<Assets, 2>* out)
{
  float duel[6][6];  // how a fight of each against each ends, 1 = the own side's wins easily
  const Half& h0 = w.halves[0];
  const Half& h1 = w.halves[1];
  float speeds[2][6], act[2][6];
  for (int s = 0; s < 2; ++s)
  {
    for (int i = 0; i < 6; ++i)
    {
      if (w.halves[s].mons[i].hp > 0)
      {
        speeds[s][i] = SpeedOf(fixed, w, s, i);
        act[s][i] = ActShare(w.halves[s].mons[i]);
      }
    }
  }
  const auto rate = [&](int s, int i, int j) {
    const Card& card = fixed.cards[s][i];
    const Half& own = w.halves[s];
    const Half& other = w.halves[1 - s];
    float physical = card.physical[j], special = card.special[j];
    if (own.mons[i].status == Burn && card.ability != Ab::Guts)
      physical /= 2;
    if (own.active == i)
    {
      physical *= Boosted(own.out.boosts[0]);
      special *= Boosted(own.out.boosts[2]);
    }
    if (other.active == j)
    {
      physical /= Boosted(other.out.boosts[1]);
      special /= Boosted(other.out.boosts[3]);
    }
    const Card& target = fixed.cards[1 - s][j];
    const Body& body = other.mons[j];
    float drain = body.status == Toxic ? 0.15f : body.status == Burn || body.status == Poison ?
                                         0.1f : 0.0f;
    drain -= target.regain;
    return std::max(std::max(physical, special) * act[s][i] + drain * target.max_hp,
                    0.02f * target.max_hp);
  };
  for (int i = 0; i < 6; ++i)
  {
    for (int j = 0; j < 6; ++j)
    {
      duel[i][j] = 0.5f;
      if (h0.mons[i].hp <= 0 || h1.mons[j].hp <= 0)
        continue;
      float lasts_own = h0.mons[i].hp / rate(1, j, i), lasts_other = h1.mons[j].hp / rate(0, i, j);
      (speeds[0][i] > speeds[1][j] ? lasts_own : lasts_other) += 0.5f;
      duel[i][j] = lasts_own / (lasts_own + lasts_other);
    }
  }
  for (int s = 0; s < 2; ++s)
  {
    Assets& x = (*out)[s];
    x = {};
    const Half& own = w.halves[s];
    const Half& other = w.halves[1 - s];
    constexpr float EACH = 1 / 6.0f;
    int count = 0;
    float closer = 0, general = 0, species = 0;
    for (int i = 0; i < 6; ++i)
    {
      const Body& body = own.mons[i];
      if (body.hp <= 0)
        continue;
      const Card& card = fixed.cards[s][i];
      ++count;
      const float share = body.hp / card.max_hp;
      x[1] += share * EACH;
      x[2] += std::min(1.0f, 2 * share) * EACH;
      species += OU_VALUE_SPECIES[card.species];
      const float cured = card.ability == Ab::NaturalCure ? 0.4f : 1.0f;
      if (body.status == Paralysis)
        x[5] += EACH * cured;
      else if (body.status == Sleep)
        x[6] += (1 + body.sleep) * 0.25f * EACH;
      else if (body.status == Poison || body.status == Toxic)
        x[7] += EACH * cured;
      else if (body.status == Burn)
        x[card.hits_physically && card.ability != Ab::Guts ? 8 : 9] += EACH * cured;
      else if (body.status == Freeze)
        x[10] += EACH;
      if (own.spikes && card.grounded && i != own.active)
        x[11] += own.spikes * EACH / 3;
      float sum = 0, least = 1;
      int foes = 0;
      for (int j = 0; j < 6; ++j)
      {
        if (other.mons[j].hp <= 0)
          continue;
        const float d = s == 0 ? duel[i][j] : 1 - duel[j][i];
        ++foes;
        sum += d;
        least = std::min(least, d);
      }
      if (foes)
        general += sum / foes;
      closer = std::max(closer, least);
    }
    x[0] = count * EACH;
    x[3] = count == 1;
    x[4] = x[0] * x[0];
    x[33] = species;
    if (!count)
      continue;
    float answers = 0;
    int foes = 0;
    for (int j = 0; j < 6; ++j)
    {
      if (other.mons[j].hp <= 0)
        continue;
      float most = 0;
      for (int i = 0; i < 6; ++i)
      {
        if (own.mons[i].hp > 0)
          most = std::max(most, s == 0 ? duel[i][j] : 1 - duel[j][i]);
      }
      answers += most;
      ++foes;
    }
    x[28] = general / count;
    x[29] = foes ? answers / foes : 1;
    x[30] = closer;
    x[22] = ((own.reflect > 0) + (own.light_screen > 0)) * 0.5f;
    x[23] = own.wish > 0;
    const int a = own.active, b = other.active;
    if (a < 0 || own.mons[a].hp <= 0)
      continue;
    const Out& o = own.out;
    const Card& card = fixed.cards[s][a];
    const Body& body = own.mons[a];
    x[12] = body.hp / card.max_hp;
    x[13] = std::max(o.boosts[0], o.boosts[2]) / 3.0f;
    x[14] = (o.boosts[1] + o.boosts[3]) / 3.0f;
    x[15] = o.boosts[4] / 3.0f;
    x[16] = o.substitute > 0;
    x[17] = o.seeded;
    x[18] = o.confused || o.attracted;
    x[19] = o.perish ? 1.0f / o.perish : 0.0f;
    x[21] = o.toxic / 4.0f;
    x[31] = body.status == Sleep && body.sleep > 0;
    x[32] = o.recharging || o.charging;
    if (b < 0 || other.mons[b].hp <= 0)
      continue;
    const float d = s == 0 ? duel[a][b] : 1 - duel[b][a];
    x[20] = CanLeave(fixed, w, s) ? 0.0f : 1 - d;
    const float threat = Threat(fixed, w, s) * act[s][a];
    const bool first = speeds[s][a] > speeds[1 - s][b];
    x[24] = threat;
    x[25] = first ? threat : 0;
    x[26] = first;
    x[27] = d;
  }
}

// The chance that the bot wins.
float Judge(const Fixed& fixed, const World& w)
{
  if (w.result != Result::Open)
    return w.result == Result::Won ? 1.0f : w.result == Result::Lost ? 0.0f : 0.5f;
  std::array<Assets, 2> x;
  Describe(fixed, w, &x);
  float sum = 0;
  for (int i = 0; i < ASSETS; ++i)
    sum += OU_VALUE_DIRECT[i] * (x[0][i] - x[1][i]);
  constexpr int UNITS = int(std::size(OU_VALUE_BIAS));
  static_assert(std::size(OU_VALUE_W) == 2 * ASSETS && std::size(OU_VALUE_DIRECT) == ASSETS);
  std::array<float, UNITS> as_own, as_other;
  std::copy(std::begin(OU_VALUE_BIAS), std::end(OU_VALUE_BIAS), as_own.begin());
  as_other = as_own;
  for (int i = 0; i < ASSETS; ++i)
  {
    const float a = x[0][i], b = x[1][i];
    if (a == 0 && b == 0)
      continue;
    for (int h = 0; h < UNITS; ++h)
    {
      as_own[h] += a * OU_VALUE_W[i][h] + b * OU_VALUE_W[ASSETS + i][h];
      as_other[h] += b * OU_VALUE_W[i][h] + a * OU_VALUE_W[ASSETS + i][h];
    }
  }
  for (int h = 0; h < UNITS; ++h)
    sum += (std::max(as_own[h], 0.0f) - std::max(as_other[h], 0.0f)) * OU_VALUE_OUT[h];
  return 1 / (1 + std::exp(-sum));
}

// ---------------------------------------------------------------------------------------------
// The search: the battle is played on thousands of times. Both sides choose at the same time, each
// by what has gone well for it so far and by what people do there; luck is drawn anew every time.
// ---------------------------------------------------------------------------------------------
struct Tries
{
  std::array<float, ACTIONS> won{};
  std::array<float, ACTIONS> count{};
};
struct Node
{
  std::array<Tries, 2> tries;
  std::array<Odds, 2> odds;
  float won = 0;
  float visits = 0;
  bool ready = false;  // odds are worked out at the second visit
};

Action ActionOf(int number)
{
  if (number >= 0 && number < SWITCH)
    return {Action::Kind::Move, number, 0};
  if (number >= SWITCH && number < NOTHING)
    return {Action::Kind::Switch, 0, number - SWITCH};
  return {Action::Kind::Struggle, 0, 0};
}

class Search
{
public:
  Search(const State& state, std::uint32_t seed, bool replacing, bool passing, int rounds = 0)
      : m_state(state), m_random(seed)
  {
    const int guesses = std::max(1, int(TUNE.guesses));
    m_rounds = std::clamp(rounds > 0 ? rounds : int(TUNE.rounds), 1, 100000);
    m_fixed.resize(guesses);
    m_roots.resize(guesses);
    m_nodes.reserve(m_rounds + guesses);
    std::size_t size = 64;
    while (size < std::size_t(m_rounds + guesses) * 2)
      size *= 2;
    m_table.assign(size, {});
    for (int i = 0; i < guesses; ++i)
    {
      const State full = GuessAll(state, &m_random);
      Prepare(full, &m_fixed[i], &m_roots[i]);
      World& root = m_roots[i];
      if (!CountStanding(root.halves[0]) || !CountStanding(root.halves[1]))
        m_over = true;
      // Somebody who should be there but is not has to come in first.
      for (int s = 0; s < 2; ++s)
      {
        Half& half = root.halves[s];
        if (half.active < 0 || half.mons[half.active].hp <= 0)
          half.need = true;
      }
      if (replacing)
      {
        root.halves[0].need = true;
        root.halves[0].passing = passing && root.halves[0].active >= 0;
        root.turn_end_due = !state.turn_over;
      }
      if (replacing && passing && state.foe_to_move && !m_over && root.halves[1].active >= 0 &&
          root.halves[0].active >= 0)
      {
        // The other side chose its move with the Pokemon in view that passes on.
        World before = root;
        before.halves[0].need = before.halves[1].need = false;
        const unsigned moves = Legal(m_fixed[i], before, 1) & 15;
        m_answers.push_back(moves ? HumanOdds(m_fixed[i], before, 1, moves) : Odds{});
      }
      m_nodes.emplace_back();
    }
    if (!m_over)
    {
      // Only what is useless whatever the other side may be hiding is not thought about.
      m_legal = Legal(m_fixed[0], m_roots[0], 0);
      unsigned useful = 0;
      for (std::size_t i = 0; i < m_roots.size(); ++i)
        useful |= Useful(m_fixed[i], m_roots[i], 0);
      if (useful)
        m_legal = useful;
    }
    if (!replacing && !m_over)
    {
      CountPast();
      // A move that only works on somebody else who may come in has to be clearly better.
      const float risk = TUNE.daring / float(m_roots.size());
      for (std::size_t i = 0; i < m_roots.size(); ++i)
      {
        if (CountStanding(m_roots[i].halves[1]) < 2)
          continue;
        for (int k = 0; k < 4; ++k)
        {
          if ((m_legal >> k & 1) && MissesPoint(m_fixed[i], m_roots[i], 0, k))
            m_deterred[k] += risk;
        }
      }
    }
  }

  unsigned OwnLegal() const { return m_over ? 0 : m_legal; }

  void Run()
  {
    if (m_over)
      return;
    for (int round = 0; round < m_rounds; ++round)
      Round(round % int(m_roots.size()));
  }

  // The choice: of what came out nearly best, more often what people do.
  int Pick()
  {
    const Odds odds = People();
    float most = 0;
    for (const float count : m_own.count)
      most = std::max(most, count);
    float best = 0;
    for (int a = 0; a < ACTIONS; ++a)
    {
      if (m_own.count[a] >= 0.15f * most && m_own.count[a] > 0)
        best = std::max(best, Worth(a, m_own.won[a] / m_own.count[a]));
    }
    return Draw(&m_random, ACTIONS, [&](int a) {
      if (!(m_legal >> a & 1) || m_own.count[a] <= 0 || m_own.count[a] < 0.15f * most)
        return 0.0f;
      // Close to a sure win or loss small differences mean more.
      const float behind = Logit(best) - Logit(Worth(a, m_own.won[a] / m_own.count[a]));
      return std::exp(-0.25f * behind / TUNE.temperature) * std::pow(odds[a] + 0.001f, TUNE.human) *
             m_own.count[a] / most;
    });
  }

  std::vector<Line> Weighed() const
  {
    std::vector<Line> lines;
    const Odds odds = People();
    for (int a = 0; a < ACTIONS; ++a)
    {
      if ((m_legal >> a & 1) && m_own.count[a] > 0)
        lines.push_back({ActionOf(a), Worth(a, m_own.won[a] / m_own.count[a]), odds[a]});
    }
    return lines;
  }

  const Tries& Own() const { return m_own; }
  float Value() const { return m_visits > 0 ? m_won / m_visits : 0.5f; }
  const std::vector<Fixed>& Guesses() const { return m_fixed; }
  const std::vector<World>& Roots() const { return m_roots; }
  const std::vector<Node>& Nodes() const { return m_nodes; }

private:
  // How likely a person would be to do each, over all guesses.
  Odds People() const
  {
    Odds odds{};
    for (std::size_t i = 0; i < m_roots.size(); ++i)
    {
      const Odds each = HumanOdds(m_fixed[i], m_roots[i], 0, m_legal);
      for (int a = 0; a < ACTIONS; ++a)
        odds[a] += each[a] / float(m_roots.size());
    }
    return odds;
  }

  static float Logit(float chance)
  {
    const float x = std::clamp(chance, 0.001f, 0.999f);
    return std::log(x / (1 - x));
  }

  // What came out for an action, less what speaks against it. Repeating something only counts
  // while the battle is open: what wins is right however often it was done before.
  float Worth(int a, float mean) const
  {
    return mean - m_deterred[a] - m_repeated[a] * std::max(0.0f, 4 * mean * (1 - mean));
  }

  // Doing the same thing at the same Pokemon over and over has shown that it leads nowhere.
  void CountPast()
  {
    const Side& own = m_state.sides[0];
    const Side& other = m_state.sides[1];
    if (own.active < 0 || own.active >= 6 || other.active < 0 || other.active >= 6)
      return;
    const Mon& mon = own.mons[own.active];
    for (const Past& past : m_state.past)
    {
      if (past.own != mon.species || past.foe != other.mons[other.active].species || !past.own)
        continue;
      for (int a = 0; a < NOTHING; ++a)
      {
        m_repeated[a] += a < SWITCH ? past.move && past.move == mon.moves[a].id :
                                     past.to && past.to == own.mons[a - SWITCH].species;
      }
    }
    for (float& x : m_repeated)
      x = std::min(TUNE.bored_most, TUNE.bored * std::max(0.0f, x - 2));
  }

  struct Entry
  {
    std::uint64_t key = 0;
    std::uint32_t node = 0;
  };
  struct Step
  {
    std::uint32_t node;
    int own, other;
  };

  void Round(int guess)
  {
    const Fixed& fixed = m_fixed[guess];
    World w = m_roots[guess];
    GuessSleep(m_state, &w, &m_random);
    if (!m_answers.empty())
    {
      const Odds& odds = m_answers[guess];
      w.halves[1].todo = std::int8_t(Draw(&m_random, SWITCH, [&](int a) { return odds[a]; }));
    }
    std::uint32_t at = std::uint32_t(guess);
    std::array<Step, 24> path;
    int depth = 0;
    float value = -1;
    while (depth < int(path.size()))
    {
      if (w.result != Result::Open)
        break;
      const bool root = at < m_roots.size();
      const unsigned legal[2] = {root ? m_legal : Sensible(fixed, w, 0), Sensible(fixed, w, 1)};
      Node& node = m_nodes[at];
      if (!node.ready)
      {
        if (!root && node.visits == 0)
          break;
        for (int s = 0; s < 2; ++s)
          node.odds[s] = HumanOdds(fixed, w, s, legal[s]);
        node.ready = true;
      }
      const int own = Choose(node, 0, legal[0], root ? m_own : node.tries[0],
                             root ? m_visits : node.visits, root ? m_won : node.won, TUNE.trust,
                             root);
      const int other = Choose(node, 1, legal[1], node.tries[1], node.visits,
                               node.visits - node.won, TUNE.foe_trust);
      path[depth++] = {at, own, other};
      Turn(fixed, &w, &m_random).Play(own, other);
      at = Find(at, own, other, Mark(w));
    }
    // The sooner it is won, and the later it is lost, the better.
    value = 0.5f + (Judge(fixed, w) - 0.5f) * (1 - TUNE.haste * float(depth));
    Count(at, value);
    for (int i = depth - 1; i >= 0; --i)
    {
      const Step& step = path[i];
      Node& node = m_nodes[step.node];
      node.tries[0].won[step.own] += value;
      node.tries[0].count[step.own] += 1;
      node.tries[1].won[step.other] += 1 - value;
      node.tries[1].count[step.other] += 1;
      Count(step.node, value);
    }
    if (depth > 0)
    {
      m_own.won[path[0].own] += value;
      m_own.count[path[0].own] += 1;
      m_visits += 1;
      m_won += value;
    }
  }
  void Count(std::uint32_t at, float value)
  {
    m_nodes[at].won += value;
    m_nodes[at].visits += 1;
  }

  int Choose(const Node& node, int s, unsigned legal, const Tries& tries, float visits, float won,
             float trust, bool deterred = false)
  {
    if (!(legal & (legal - 1)))
    {
      int only = 0;
      while (!(legal >> only & 1))
        ++only;
      return only;
    }
    int options = 0;
    for (unsigned bits = legal; bits; bits &= bits - 1)
      ++options;
    const float even = (1 - 0.9f * trust) / float(options);
    const float scale = TUNE.explore * std::sqrt(visits + 1);
    const float start = (visits > 0 ? won / visits : 0.5f) - TUNE.unsure;
    float best = -1e9f;
    int pick = NOTHING;
    for (int a = 0; a < ACTIONS; ++a)
    {
      if (!(legal >> a & 1))
        continue;
      const float n = tries.count[a];
      const float mean = n > 0 ? tries.won[a] / n : start;
      const float score = (deterred ? Worth(a, mean) : mean) +
                          scale * (0.9f * trust * node.odds[s][a] + even) / (1 + n);
      if (score > best)
      {
        best = score;
        pick = a;
      }
    }
    return pick;
  }

  // What tells one outcome of a turn from another, as far as it changes the next choice.
  static std::uint32_t Mark(const World& w)
  {
    std::uint32_t mark = 2166136261u;
    const auto add = [&](int value) { mark = (mark ^ std::uint32_t(value & 255)) * 16777619u; };
    for (const Half& half : w.halves)
    {
      const Out& o = half.out;
      add(half.active);
      add(int(half.need) | half.passing << 1 | (o.substitute > 0) << 2 | (o.confused > 0) << 3 |
          o.recharging << 4 | (o.seeded > 0) << 5 | (o.taunted > 0) << 6);
      add(o.boosts[0] + 16 * o.boosts[1]);
      add(o.boosts[2] + 16 * o.boosts[3]);
      add(o.boosts[4]);
      add(half.active >= 0 ? half.mons[half.active].status : 0);
      add(half.active >= 0 ? half.mons[half.active].hp / 64 : 0);
      add(half.spikes | half.future << 2);
    }
    add(int(w.result));
    return mark;
  }

  std::uint32_t Find(std::uint32_t parent, int own, int other, std::uint32_t mark)
  {
    const std::uint64_t key = (std::uint64_t(parent + 1) * 121 + std::uint64_t(own * 11 + other))
                                  << 32 | mark;
    std::size_t place = std::size_t((key * 0x9E3779B97F4A7C15ull) >> 40) & (m_table.size() - 1);
    while (m_table[place].key != 0)
    {
      if (m_table[place].key == key)
        return m_table[place].node;
      place = (place + 1) & (m_table.size() - 1);
    }
    m_table[place] = {key, std::uint32_t(m_nodes.size())};
    m_nodes.emplace_back();
    return m_table[place].node;
  }

  const State& m_state;
  Random m_random;
  int m_rounds = 1;
  bool m_over = false;
  unsigned m_legal = 0;
  std::vector<Fixed> m_fixed;
  std::vector<World> m_roots;
  std::vector<Node> m_nodes;
  std::vector<Entry> m_table;
  std::vector<Odds> m_answers;  // after Baton Pass: the move the other side has still to make
  Odds m_deterred{};            // what each action is worth less, see MissesPoint
  Odds m_repeated{};            // and for having been done so often, see CountPast
  Tries m_own;                  // over all guesses, as the bot does not know which is right
  float m_visits = 0, m_won = 0;
};

#ifdef BOT_TUNE
float LAST_VALUE = 0.5f;  // what the last search thought of the position
#endif

Action Choose(const State& state, std::uint32_t seed, bool replacing, bool passing, int rounds,
              std::vector<Line>* weighed)
{
  Search search(state, seed, replacing, passing, rounds);
#ifdef BOT_TUNE
  LAST_VALUE = -1;
#endif
  const unsigned legal = search.OwnLegal();
  if (!legal)
    return {};
  // With one way to go there is nothing to think about.
  if (!(legal & (legal - 1)))
  {
    int only = 0;
    while (!(legal >> only & 1))
      ++only;
    if (replacing && only == NOTHING)
      return {};
    return ActionOf(only);
  }
  search.Run();
#ifdef BOT_TUNE
  LAST_VALUE = search.Value();
#endif
  int pick = search.Pick();
  for (int a = 0; pick < 0 && a < ACTIONS; ++a)
  {
    if (legal >> a & 1)
      pick = a;
  }
  if (weighed)
    *weighed = search.Weighed();
  return ActionOf(pick);
}
}  // namespace

int MaxPP(int move_id)
{
  return move_id > 0 && move_id < int(std::size(OU_MAX_PP)) ? OU_MAX_PP[move_id] : 0;
}

void SetItem(Mon* mon, int game_item)
{
  constexpr std::pair<int, Item> ITEMS[] = {
      {0, Item::None},         {134, Item::CuresSleep},
      {141, Item::LumBerry},   {142, Item::SitrusBerry}, {168, Item::LiechiBerry},
      {169, Item::GanlonBerry}, {170, Item::SalacBerry}, {171, Item::PetayaBerry},
      {172, Item::ApicotBerry}, {174, Item::StarfBerry}, {179, Item::BrightPowder},
      {180, Item::WhiteHerb},  {183, Item::QuickClaw},   {186, Item::ChoiceBand},
      {191, Item::SoulDew},    {196, Item::FocusBand},   {200, Item::Leftovers},
      {202, Item::LightBall},  {219, Item::ShellBell},   {221, Item::BrightPowder},
      {224, Item::ThickClub}};
  constexpr std::pair<int, int> BOOSTERS[] = {
      {217, Normal},   {207, Fighting}, {210, Flying},   {211, PoisonType}, {203, Ground},
      {204, Rock},     {188, Bug},      {213, Ghost},    {199, Steel},      {215, Fire},
      {209, Water},    {220, Water},    {205, Grass},    {208, Electric},   {214, Psychic},
      {212, Ice},      {216, Dragon},   {206, Dark}};
  constexpr std::pair<int, Status> CURES[] = {
      {133, Paralysis}, {135, Poison}, {136, Burn}, {137, Freeze}};
  mon->item = Item::Other;
  mon->item_type = 0;
  for (const auto& [id, item] : ITEMS)
  {
    if (id == game_item)
      mon->item = item;
  }
  for (const auto& [id, status] : CURES)
  {
    if (id == game_item)
    {
      mon->item = Item::CuresOther;
      mon->item_type = status;
    }
  }
  for (const auto& [id, type] : BOOSTERS)
  {
    if (id == game_item)
    {
      mon->item = Item::TypeBoost;
      mon->item_type = type;
    }
  }
}

Action ChooseMove(const State& state, std::uint32_t seed, int rounds, std::vector<Line>* weighed)
{
  return Choose(state, seed, false, false, rounds, weighed);
}

Action ChooseReplacement(const State& state, std::uint32_t seed, bool baton_pass, int rounds,
                         std::vector<Line>* weighed)
{
  return Choose(state, seed, true, baton_pass, rounds, weighed);
}

std::array<int, 6> ChooseOrder(const State& state, std::uint32_t seed)
{
  Random random(seed);
  const auto& own = state.sides[0].mons;
  const int lead = Draw(&random, 6, [&](int i) {
    return Known(own[i].species) && own[i].hp > 0 ? std::exp(OU_LEAD[own[i].species]) : 0.0f;
  });
  std::array<int, 6> order{};
  int count = 0;
  const auto add = [&](int index) {
    if (std::find(order.begin(), order.begin() + count, index) == order.begin() + count)
      order[count++] = index;
  };
  if (lead >= 0)
    add(lead);
  // The others in the order of the party, empty places last.
  for (const bool wanted : {true, false})
  {
    for (int i = 0; i < 6; ++i)
    {
      if ((own[i].species != 0) == wanted)
        add(i);
    }
  }
  return order;
}

int ChooseLead(const State& state, std::uint32_t seed)
{
  const int lead = ChooseOrder(state, seed)[0];
  return state.sides[0].mons[lead].species ? lead : -1;
}
}  // namespace XDNetplay::Bot::Singles
