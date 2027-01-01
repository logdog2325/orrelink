// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "Core/XDPractice/PracticeBot.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <vector>
#ifdef BOT_TUNE
#include <cstdio>
#include <cstdlib>
#endif

namespace XDNetplay::Bot
{
namespace
{
enum class Effect : unsigned char
{
  None,
  Ohko,
  TwoTurn,
  Recharge,
  LowKick,
  Counter,
  Level,
  LeechSeed,
  SolarBeam,
  Thunder,
  Useless,
  Heal,
  LightScreen,
  Haze,
  Reflect,
  Explode,
  DreamEater,
  Rest,
  SuperFang,
  Substitute,
  SleepOnly,
  Curse,
  Flail,
  Protect,
  BellyDrum,
  DestinyBond,
  PerishSong,
  Sand,
  Endure,
  Swagger,
  Return,
  Safeguard,
  PainSplit,
  Magnitude,
  BatonPass,
  Encore,
  Rain,
  Sun,
  MirrorCoat,
  Delayed,
  FakeOut,
  Hail,
  Facade,
  FocusPunch,
  FollowMe,
  Taunt,
  HelpingHand,
  BrickBreak,
  Endeavor,
  Eruption,
};
enum Target : unsigned char
{
  OneFoe,
  Ally,
  Self,
  Field,
  BothFoes,
  Others,  // both foes and the partner
  RandomFoe,
  Scripted,
};
struct Move
{
  const char* name = "";
  int type = 0, power = 0, accuracy = 0, priority = 0, target = Self, effect = int(Effect::Useless);
  int status = 0, status_chance = 0;
  int boost_target = 0, boost_chance = 0;  // 1 = the user, 2 = the target
  std::array<signed char, 7> boosts{};
  int confuse = 0, flinch = 0, drain = 0, hits = 1, flags = 0;
};
constexpr int CAN_PROTECT = 1, SOUND = 4, HIGH_CRIT = 16;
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
#include "Core/XDPractice/PracticeHumanData.inc"
// The same numbers learnt from Doubles OU games, and what that format alone needs.
namespace DoublesOu
{
#include "Core/XDPractice/PracticeHumanDataDoublesOu.inc"
}

// What a Pokemon usually has, where a format differs from the sample teams of Orre Colosseum.
struct Usual
{
  int species = 0, ability = 0;
  std::array<Typical, 4> moves{};
};
namespace Realgam
{
#include "Core/XDPractice/PracticeHumanDataRealgam.inc"
}

// What was learnt for one format.
struct Learnt
{
  const float (*hidden)[std::size(HUMAN_HIDDEN[0])];
  const float* bias;
  const float* out;
  const float* direct;
  const float* pair;
  const float (*move)[std::size(HUMAN_MOVE[0])];
  const float (*species)[std::size(HUMAN_SPECIES[0])];
  const float* judge;
};
constexpr Learnt LEARNT[3] = {
    {HUMAN_HIDDEN, HUMAN_BIAS, HUMAN_OUT, HUMAN_DIRECT, HUMAN_PAIR, HUMAN_MOVE, HUMAN_SPECIES,
     JUDGE},
    {DoublesOu::HUMAN_HIDDEN, DoublesOu::HUMAN_BIAS, DoublesOu::HUMAN_OUT,
     DoublesOu::HUMAN_DIRECT, DoublesOu::HUMAN_PAIR, DoublesOu::HUMAN_MOVE,
     DoublesOu::HUMAN_SPECIES, DoublesOu::JUDGE},
    {Realgam::HUMAN_HIDDEN, Realgam::HUMAN_BIAS, Realgam::HUMAN_OUT, Realgam::HUMAN_DIRECT,
     Realgam::HUMAN_PAIR, Realgam::HUMAN_MOVE, Realgam::HUMAN_SPECIES, JUDGE},
};
static_assert(std::size(DoublesOu::HUMAN_BIAS) == std::size(HUMAN_BIAS) &&
              std::size(DoublesOu::HUMAN_DIRECT) == std::size(HUMAN_DIRECT) &&
              std::size(DoublesOu::HUMAN_PAIR) == std::size(HUMAN_PAIR) &&
              std::size(DoublesOu::HUMAN_MOVE) == std::size(HUMAN_MOVE) &&
              std::size(DoublesOu::HUMAN_SPECIES) == std::size(HUMAN_SPECIES) &&
              std::size(DoublesOu::JUDGE) == std::size(JUDGE));
static_assert(std::size(Realgam::HUMAN_BIAS) == std::size(HUMAN_BIAS) &&
              std::size(Realgam::HUMAN_DIRECT) == std::size(HUMAN_DIRECT) &&
              std::size(Realgam::HUMAN_PAIR) == std::size(HUMAN_PAIR) &&
              std::size(Realgam::HUMAN_MOVE) == std::size(HUMAN_MOVE) &&
              std::size(Realgam::HUMAN_SPECIES) == std::size(HUMAN_SPECIES));
// Where a format's own numbers are.
constexpr size_t PlaceOf(Format format)
{
  return format == Format::DoublesOu ? 1 : format == Format::Realgam ? 2 : 0;
}
const Learnt& LearntFor(Format format)
{
  return LEARNT[PlaceOf(format)];
}

enum Type
{
  Normal, Fighting, Flying, PoisonType, Ground, Rock, Bug, Ghost, Steel,  // physical
  Fire, Water, Grass, Electric, Psychic, Ice, Dragon, Dark,
};
constexpr int MAROWAK = 105, CUBONE = 104, PIKACHU = 25, CLAMPERL = 366, DITTO = 132,
              LATIAS = 380, LATIOS = 381;
constexpr int FLAIL = 175, REVERSAL = 179, WEATHER_BALL = 311;
namespace Ab
{
constexpr int SpeedBoost = 3, BattleArmor = 4, Damp = 6, Limber = 7, VoltAbsorb = 10,
              WaterAbsorb = 11, Insomnia = 15, Immunity = 17, FlashFire = 18, WonderGuard = 25,
              Levitate = 26, ClearBody = 29, NaturalCure = 30, LightningRod = 31,
              SwiftSwim = 33, Chlorophyll = 34, HugePower = 37, InnerFocus = 39, MagmaArmor = 40,
              WaterVeil = 41, Soundproof = 43, SandStream = 45, ThickFat = 47,
              HyperCutter = 52, Hustle = 55, Guts = 62, MarvelScale = 63, Overgrow = 65,
              Blaze = 66, Torrent = 67, Swarm = 68, RockHead = 69, Drought = 70, VitalSpirit = 72,
              WhiteSmoke = 73, PurePower = 74, ShellArmor = 75, Drizzle = 2, Intimidate = 22,
              OwnTempo = 20, SandVeil = 8, CloudNine = 13, SereneGrace = 32, AirLock = 76;
}

// What a position is worth is a matter of taste; these were tuned by letting the bot play itself.
struct Weights
{
  float health = 0.45f;     // share of a Pokemon's worth that goes with its HP
  float pressure = 0.4f;    // threats on the field against Pokemon
  float last = 1.5f;        // extra for the last Pokemon
  float second_turn = 0.6f; // the turn after this one against this one
  float people = 0.5f;      // how far the other player is from perfect play
  float temperature = 0.05f;
  float protect = 0.05f;
  float human = 2.0f;  // how much the bot goes by what people would do, among its good lines
  float team = 1.0f;   // the same for the four it brings, against its own judgement
  float team_engine = 3.0f;
  float learnt = 0.5f;  // the learnt judgement of a position against the one above
  float beaten = 4.0f, bonus = 1.0f;
  float width = 1.0f;       // how many lines are looked at closely
  float next_width = 2.0f;  // and in the turn after
  // For battles of six, where most of the other team is still unseen and four wait in the back.
  // The first two made no difference in 1,600 games each and a little less of what people do.
  float unseen_in = 0;     // a usual Pokemon comes in for a fallen one when nothing else is known
  float replace_look = 0;  // how far a replacement is judged by the turn it then plays
  float leads = 1.0f;      // how far the two in front are what people lead with
  float leads_unknown = 1.0f;  // the same for six that were not among what it learnt from
};
// Doubles OU, settled by matches against the Orre Colosseum numbers and by what people did: among
// lines that are as good it goes further by people. One player leads more alike from game to game
// than all players together do. What people lead with says much less about six that none of them
// had: there 2 is worse than chance, and .5 was best.
constexpr Weights DOUBLES_OU_DEFAULTS = [] {
  Weights w;
  w.human = 4.0f;
  w.leads = 2.0f;
  w.leads_unknown = 0.5f;
  return w;
}();
#ifdef BOT_TUNE
Weights FromEnvironment(const char* name, Weights w)
{
  if (const char* const text = std::getenv(name))
  {
    std::sscanf(text, "%f,%f,%f,%f,%f,%f,%f,%f,%f,%f,%f,%f,%f,%f,%f,%f,%f,%f,%f", &w.health,
                &w.pressure, &w.last, &w.second_turn,
                &w.people, &w.temperature, &w.protect, &w.human,
                &w.team, &w.team_engine, &w.learnt, &w.beaten, &w.bonus,
                &w.width, &w.next_width, &w.unseen_in, &w.replace_look, &w.leads,
                &w.leads_unknown);
  }
  return w;
}
const Weights WEIGHTS[3] = {FromEnvironment("BOT_WEIGHTS", {}),
                            FromEnvironment("BOT_WEIGHTS_DOU", DOUBLES_OU_DEFAULTS),
                            FromEnvironment("BOT_WEIGHTS_RG", {})};
#else
constexpr Weights WEIGHTS[3] = {{}, DOUBLES_OU_DEFAULTS, {}};
#endif
const Weights& Tune(Format format)
{
  return WEIGHTS[PlaceOf(format)];
}

class Random
{
public:
  explicit Random(std::uint32_t seed) : m_state(seed * 2654435761u + 0x9E3779B9u | 1u) {}
  float Unit()
  {
    m_state ^= m_state << 13;
    m_state ^= m_state >> 17;
    m_state ^= m_state << 5;
    return float(m_state >> 8) / float(1 << 24);
  }

private:
  std::uint32_t m_state;
};

const Move& Get(const MoveSlot& slot)
{
  return MOVES[slot.id > 0 && slot.id < 355 ? slot.id : 0];
}
int TypeOf(const MoveSlot& slot)
{
  return slot.id == 237 ? slot.type : Get(slot).type;
}
bool HasType(const Mon& mon, int type)
{
  const auto& types = SPECIES[mon.species].types;
  return types[0] == type || types[1] == type;
}
bool Standing(const Mon& mon)
{
  return mon.species != 0 && mon.hp > 0 && mon.alive > 0.02f;
}
float Boosted(int stage)
{
  stage = std::clamp(stage, -6, 6);
  return stage >= 0 ? (2 + stage) / 2.0f : 2.0f / (2 - stage);
}
// The weather that counts: with Air Lock or Cloud Nine on the field there is some, but it does
// nothing.
Weather Felt(const State& s)
{
  if (s.weather == Weather::None)
    return Weather::None;
  for (const Side& side : s.sides)
  {
    for (const int index : side.active)
    {
      if (index >= 0 && Standing(side.mons[index]) &&
          (side.mons[index].ability == Ab::AirLock || side.mons[index].ability == Ab::CloudNine))
      {
        return Weather::None;
      }
    }
  }
  return s.weather;
}
int StandingOn(const Side& side)
{
  int count = 0;
  for (const int index : side.active)
    count += index >= 0 && Standing(side.mons[index]);
  return count;
}
float SpeedOf(const State& s, const Mon& mon)
{
  float speed = mon.stats[4] * Boosted(mon.boosts[4]);
  if (mon.status == Paralysis)
    speed /= 4;
  if ((mon.ability == Ab::SwiftSwim && Felt(s) == Weather::Rain) ||
      (mon.ability == Ab::Chlorophyll && Felt(s) == Weather::Sun))
  {
    speed *= 2;
  }
  return speed;
}

float Effectiveness(const Mon& target, int type)
{
  const auto& types = SPECIES[target.species].types;
  float factor = CHART[type][types[0]] / 2.0f;
  if (types[1] != types[0])
    factor *= CHART[type][types[1]] / 2.0f;
  return factor;
}

// The power of Flail and Reversal is worked out. The table has to keep 0 for them: the singles bot
// shares it, and its guesses count the moves that have a number.
static_assert(MOVES[FLAIL].power == 0 && MOVES[REVERSAL].power == 0);
bool HasPower(const Move& move)
{
  return move.power > 0 || move.effect == int(Effect::Flail);
}

bool IsWeatherBall(const MoveSlot& slot, Weather weather)
{
  return slot.id == WEATHER_BALL && weather != Weather::None;
}
// Weather Ball has the type of the weather.
int TypeIn(const State& s, const MoveSlot& slot)
{
  constexpr int BALL[] = {Normal, Water, Fire, Rock, Ice};
  const Weather weather = Felt(s);
  return IsWeatherBall(slot, weather) ? BALL[int(weather)] : TypeOf(slot);
}

bool Ignores(const Mon& target, const MoveSlot& slot, int type)
{
  const Move& move = Get(slot);
  const int ability = target.ability;
  return (ability == Ab::Levitate && type == Ground) ||
         (ability == Ab::VoltAbsorb && type == Electric && HasPower(move)) ||
         (ability == Ab::WaterAbsorb && type == Water && HasPower(move)) ||
         (ability == Ab::FlashFire && type == Fire && HasPower(move)) ||
         (ability == Ab::Soundproof && (move.flags & SOUND));
}

float FactorOf(const State& s, const Mon& target, const MoveSlot& slot)
{
  const int type = TypeIn(s, slot);
  if (Ignores(target, slot, type))
    return 0;
  // Future Sight and Doom Desire have no type.
  return Effect(Get(slot).effect) == Effect::Delayed ? 1.0f : Effectiveness(target, type);
}

// The average damage of a hit, as the Gen 3 games work it out.
float Damage(const State& s, int side, const Mon& user, const Mon& target, const MoveSlot& slot,
             bool helped = false)
{
  const Move& move = Get(slot);
  const Effect effect = Effect(move.effect);
  const Weather weather = Felt(s);
  const int type = TypeIn(s, slot);
  const bool typeless = effect == Effect::Delayed;
  const float factor = FactorOf(s, target, slot);
  if (factor == 0 || (target.ability == Ab::WonderGuard && factor <= 1 && !typeless))
    return 0;
  if (effect == Effect::Level)
    return 100;
  if (effect == Effect::SuperFang)
    return target.hp / 2;
  if (effect == Effect::Endeavor)
    return std::max(0.0f, target.hp - user.hp);
  if (effect == Effect::Ohko)
    return target.hp;
  if (!HasPower(move) || (effect == Effect::DreamEater && target.status != Sleep) ||
      (effect == Effect::SleepOnly && user.status != Sleep))
  {
    return 0;
  }

  float power = float(IsWeatherBall(slot, weather) ? 2 * move.power : move.power);
  const float share = user.hp / user.max_hp;
  if (effect == Effect::Eruption)
    power = std::max(1.0f, 150 * share);
  else if (effect == Effect::Flail)
    power = share > 0.69f ? 20 : share > 0.35f ? 40 : share > 0.2f ? 80 : share > 0.1f ? 100 :
            share > 0.04f ? 150 : 200;
  else if (effect == Effect::Facade && user.status != Healthy)
    power *= 2;
  else if (effect == Effect::SolarBeam && weather != Weather::None && weather != Weather::Sun)
    power /= 2;
  if (user.hp * 3 <= user.max_hp &&
      ((user.ability == Ab::Overgrow && type == Grass) ||
       (user.ability == Ab::Blaze && type == Fire) ||
       (user.ability == Ab::Torrent && type == Water) ||
       (user.ability == Ab::Swarm && type == Bug)))
  {
    power *= 1.5f;
  }

  const bool physical = type <= Steel;
  float attack = user.stats[physical ? 0 : 2] * Boosted(user.boosts[physical ? 0 : 2]);
  float defense = target.stats[physical ? 1 : 3] * Boosted(target.boosts[physical ? 1 : 3]);
  if (physical)
  {
    if (user.ability == Ab::HugePower || user.ability == Ab::PurePower)
      attack *= 2;
    if (user.ability == Ab::Hustle || (user.ability == Ab::Guts && user.status != Healthy))
      attack *= 1.5f;
    if (user.item == Item::ChoiceBand)
      attack *= 1.5f;
    if (user.item == Item::ThickClub && (user.species == MAROWAK || user.species == CUBONE))
      attack *= 2;
    if (target.ability == Ab::MarvelScale && target.status != Healthy)
      defense *= 1.5f;
  }
  if (user.item == Item::TypeBoost && user.item_type == type)
    attack *= 1.1f;
  const auto is_lati = [](const Mon& mon) {
    return mon.species == LATIAS || mon.species == LATIOS;
  };
  if (physical)
  {
    if (target.item == Item::MetalPowder && target.species == DITTO)
      defense *= 2;
  }
  else
  {
    if ((user.item == Item::LightBall && user.species == PIKACHU) ||
        (user.item == Item::DeepSeaTooth && user.species == CLAMPERL))
    {
      attack *= 2;
    }
    if (target.item == Item::DeepSeaScale && target.species == CLAMPERL)
      defense *= 2;
    if (user.item == Item::SoulDew && is_lati(user))
      attack *= 1.5f;
    if (target.item == Item::SoulDew && is_lati(target))
      defense *= 1.5f;
  }
  if (target.ability == Ab::ThickFat && (type == Fire || type == Ice))
    attack /= 2;
  if (effect == Effect::Explode)
    defense /= 2;

  float damage = 42 * power * attack / std::max(1.0f, defense) / 50;
  if (physical && user.status == Burn && user.ability != Ab::Guts)
    damage /= 2;
  const Side& other = s.sides[1 - side];
  const bool both = StandingOn(other) == 2;
  if ((physical ? other.reflect : other.light_screen) && effect != Effect::BrickBreak)
    damage *= both ? 2 / 3.0f : 0.5f;
  if (move.target == BothFoes && both)
    damage /= 2;
  if (weather == Weather::Rain || weather == Weather::Sun)
  {
    const bool rain = weather == Weather::Rain;
    if (type == Water)
      damage *= rain ? 1.5f : 0.5f;
    if (type == Fire)
      damage *= rain ? 0.5f : 1.5f;
  }
  damage += 2;
  if (helped)
    damage *= 1.5f;
  if (HasType(user, type) && !typeless)
    damage *= 1.5f;
  const bool no_crits =
      typeless || target.ability == Ab::BattleArmor || target.ability == Ab::ShellArmor;
  const float crit = no_crits ? 1 : (move.flags & HIGH_CRIT) ? 1.125f : 1.0625f;
  return damage * factor * 0.925f * crit * move.hits;
}

float KnockoutChance(float damage, float hp)
{
  // The roll goes from 85 % to 100 %, the average is 92.5 %.
  const float low = damage * 0.92f, high = damage * 1.08f;
  return low >= hp ? 1 : high <= hp ? 0 : (high - hp) / (high - low);
}

float HitChance(const State& s, const Mon& user, const Mon& target, const MoveSlot& slot)
{
  const Move& move = Get(slot);
  if (Effect(move.effect) == Effect::Ohko)
    return target.ability == 5 ? 0 : 0.3f;
  if (move.accuracy == 0 || move.target == Self || move.target == Field)
    return 1;
  float chance = move.accuracy / 100.0f;
  if (Effect(move.effect) == Effect::Thunder && Felt(s) == Weather::Rain)
    return 1;
  if (Effect(move.effect) == Effect::Thunder && Felt(s) == Weather::Sun)
    chance = 0.5f;
  const int stage = std::clamp(user.boosts[5] - target.boosts[6], -6, 6);
  chance *= stage >= 0 ? (3 + stage) / 3.0f : 3.0f / (3 - stage);
  if (target.ability == Ab::SandVeil && Felt(s) == Weather::Sand)
    chance *= 0.8f;
  if (user.ability == Ab::Hustle && TypeOf(slot) <= Steel)
    chance *= 0.8f;
  return std::min(1.0f, chance);
}

// The chance that the Pokemon gets to move at all.
float ActChance(const Mon& mon)
{
  float chance = mon.alive;
  if (mon.recharging)
    return 0;
  switch (mon.status)
  {
  case Paralysis:
    chance *= 0.75f;
    break;
  case Sleep:
    chance *= 0.3f;
    break;
  case Freeze:
    chance *= 0.2f;
    break;
  default:
    break;
  }
  return mon.confused ? chance * 0.6f : chance;
}

// How much a status costs the one who has it, in Pokemon.
float StatusCost(const Mon& mon, int status)
{
  float cost = 0;
  const bool hits_physically = mon.stats[0] > mon.stats[2];
  switch (status)
  {
  case Burn:
    cost = hits_physically && mon.ability != Ab::Guts ? 0.35f : 0.12f;
    break;
  case Paralysis:
    cost = 0.3f;
    break;
  case Sleep:
    cost = 0.5f;
    break;
  case Poison:
    cost = 0.12f;
    break;
  case Toxic:
    cost = 0.2f;
    break;
  case Freeze:
    cost = 0.65f;
    break;
  default:
    return 0;
  }
  if (mon.ability == Ab::NaturalCure)
    cost *= 0.6f;
  return cost;
}

float ChanceOfStatus(const State& s, int side, const Mon& target, const MoveSlot& slot)
{
  const Move& move = Get(slot);
  if (!move.status || target.status != Healthy || target.substitute)
    return 0;
  if (s.sides[side].safeguard)
    return 0;
  const int type = TypeOf(slot), ability = target.ability;
  if (Ignores(target, slot, type) || (HasPower(move) && Effectiveness(target, type) == 0) ||
      (slot.id == 86 && HasType(target, Ground)))
  {
    return 0;
  }
  switch (move.status)
  {
  case Burn:
    if (HasType(target, Fire) || ability == Ab::WaterVeil)
      return 0;
    break;
  case Paralysis:
    if (ability == Ab::Limber)
      return 0;
    break;
  case Sleep:
    if (ability == Ab::Insomnia || ability == Ab::VitalSpirit)
      return 0;
    for (const Mon& mon : s.sides[side].mons)
    {
      if (mon.species && mon.hp > 0 && mon.status == Sleep)
        return 0;  // one sleeper a side
    }
    break;
  case Poison:
  case Toxic:
    if (HasType(target, PoisonType) || HasType(target, Steel) || ability == Ab::Immunity)
      return 0;
    break;
  case Freeze:
    if (HasType(target, Ice) || ability == Ab::MagmaArmor || Felt(s) == Weather::Sun)
      return 0;
    break;
  default:
    break;
  }
  return move.status_chance / 100.0f;
}

bool KeepsStats(const Mon& mon, int stat)
{
  return mon.ability == Ab::ClearBody || mon.ability == Ab::WhiteSmoke || mon.substitute ||
         (stat == 0 && mon.ability == Ab::HyperCutter);
}

Weather BroughtBy(const Mon& mon)
{
  return mon.ability == Ab::Drizzle    ? Weather::Rain :
         mon.ability == Ab::Drought    ? Weather::Sun :
         mon.ability == Ab::SandStream ? Weather::Sand :
                                         Weather::None;
}

void EnterBattle(State* s, int side, int slot, int to)
{
  Side& own = s->sides[side];
  if (own.active[slot] >= 0)
  {
    Mon& old = own.mons[own.active[slot]];
    old.boosts.fill(0);
    old.substitute = old.confused = old.seeded = old.recharging = false;
    old.perish = 0;
    if (old.ability == Ab::NaturalCure)
      old.status = Healthy;
  }
  own.active[slot] = to;
  Mon& mon = own.mons[to];
  mon.boosts.fill(0);
  mon.just_in = true;
  if (mon.ability == Ab::Intimidate)
  {
    for (const int foe : s->sides[1 - side].active)
    {
      if (foe < 0)
        continue;
      Mon& target = s->sides[1 - side].mons[foe];
      if (!KeepsStats(target, 0) && target.item != Item::WhiteHerb)
        target.boosts[0] = std::max(-6, target.boosts[0] - 1);
    }
  }
  else if (const Weather brought = BroughtBy(mon); brought != Weather::None)
  {
    s->weather = brought;
  }
}

// What the active Pokemon of `side` could take off the other side's next turn, in Pokemon.
float Pressure(const State& s, int side)
{
  const Side& own = s.sides[side];
  const Side& other = s.sides[1 - side];
  float total = 0;
  for (const int index : own.active)
  {
    if (index < 0 || !Standing(own.mons[index]))
      continue;
    const Mon& user = own.mons[index];
    float best = 0;
    for (const MoveSlot& slot : user.moves)
    {
      const Move& move = Get(slot);
      if (!slot.id || !slot.usable || !HasPower(move))
        continue;
      float sum = 0, single = 0;
      for (const int foe : other.active)
      {
        if (foe < 0 || !Standing(other.mons[foe]))
          continue;
        const Mon& target = other.mons[foe];
        const float taken = std::min(1.0f, Damage(s, side, user, target, slot) / target.hp) *
                            HitChance(s, user, target, slot) * target.alive *
                            (0.35f + 0.65f * target.hp / target.max_hp);
        // Moving first is worth something.
        const float weighted = taken * (SpeedOf(s, user) > SpeedOf(s, target) ? 1.15f : 0.9f);
        sum += weighted;
        single = std::max(single, weighted);
      }
      float value = move.target == BothFoes || move.target == Others ? sum : single;
      const Effect effect = Effect(move.effect);
      if (effect == Effect::Explode)
        value -= 0.6f;
      else if (effect == Effect::Recharge || effect == Effect::TwoTurn ||
               effect == Effect::FocusPunch ||
               (effect == Effect::SolarBeam && Felt(s) != Weather::Sun))
        value *= 0.55f;
      best = std::max(best, value);
    }
    total += best * ActChance(user);
  }
  return total;
}

float Worth(const State& s, int side)
{
  float total = 0;
  for (const Mon& mon : s.sides[side].mons)
  {
    if (!mon.species || mon.hp <= 0)
      continue;
    float value = 1 - Tune(s.format).health * (1 - mon.hp / mon.max_hp) -
                  StatusCost(mon, mon.status);
    if (mon.confused)
      value -= 0.08f;
    if (mon.seeded)
      value -= 0.1f;
    if (mon.substitute)
      value += 0.15f;
    if (mon.perish)
      value -= mon.perish <= 1 ? 0.45f : 0.1f;
    total += std::max(0.1f, value) * mon.alive;
  }
  return total;
}

float Evaluate(const State& s)
{
  float standing[2] = {float(s.sides[0].unseen), float(s.sides[1].unseen)};
  for (int side = 0; side < 2; ++side)
  {
    for (const Mon& mon : s.sides[side].mons)
      standing[side] += mon.species && mon.hp > 0 ? mon.alive : 0;
  }
  const Weights& tune = Tune(s.format);
  float value = Worth(s, 0) - Worth(s, 1) + tune.pressure * (Pressure(s, 0) - Pressure(s, 1));
  // The last Pokemon count for the whole battle.
  value += tune.last * (std::max(0.0f, 1 - standing[1]) - std::max(0.0f, 1 - standing[0]));
  for (int side = 0; side < 2; ++side)
  {
    const float sign = side == 0 ? 1.0f : -1.0f;
    value += sign * ((s.sides[side].reflect ? 0.12f : 0) +
                     (s.sides[side].light_screen ? 0.12f : 0));
  }
  return value;
}

// What one side has going for it, in numbers; the worth of a position is a weighted difference.
constexpr int ASSETS = 27;
using Assets = std::array<float, ASSETS>;
Assets Describe(const State& s, int side)
{
  Assets x{};
  const Side& own = s.sides[side];
  const Side& other = s.sides[1 - side];
  float count = float(own.unseen), best_share = 0;
  x[1] = x[2] = count;
  for (const Mon& mon : own.mons)
  {
    if (!mon.species || mon.hp <= 0)
      continue;
    const float share = mon.hp / mon.max_hp;
    count += mon.alive;
    x[1] += mon.alive * share;
    x[2] += mon.alive * std::min(1.0f, share * 2);
    best_share = std::max(best_share, mon.alive * share);
    const float cured = mon.ability == Ab::NaturalCure ? 0.5f : 1.0f;
    const bool hits_physically = mon.stats[0] > mon.stats[2];
    if (mon.status == Burn)
      x[hits_physically && mon.ability != Ab::Guts ? 3 : 4] += mon.alive * cured;
    else if (mon.status == Paralysis)
      x[5] += mon.alive * cured;
    else if (mon.status == Sleep || mon.status == Freeze)
      x[6] += mon.alive * cured;
    else if (mon.status != Healthy)
      x[7] += mon.alive * cured;
  }
  x[0] = count;
  x[8] = std::max(0.0f, 2 - count);
  x[9] = std::max(0.0f, 1 - count);
  for (const int index : own.active)
  {
    if (index < 0 || !Standing(own.mons[index]))
      continue;
    const Mon& mon = own.mons[index];
    const float act = ActChance(mon);
    float most = 0, sum = 0;
    for (const int foe : other.active)
    {
      if (foe < 0 || !Standing(other.mons[foe]))
        continue;
      const Mon& target = other.mons[foe];
      // The best move against this foe, and whether it comes before the foe's own.
      float best = 0;
      for (const MoveSlot& slot : mon.moves)
      {
        const Move& move = Get(slot);
        if (!slot.id || !slot.usable || (!HasPower(move) && Effect(move.effect) != Effect::Level))
          continue;
        const Effect effect = Effect(move.effect);
        float share = std::min(1.2f, Damage(s, side, mon, target, slot) / target.hp) *
                      HitChance(s, mon, target, slot);
        if (effect == Effect::Explode || effect == Effect::Recharge || effect == Effect::TwoTurn ||
            effect == Effect::FocusPunch ||
            (effect == Effect::SolarBeam && Felt(s) != Weather::Sun))
        {
          share *= 0.5f;
        }
        best = std::max(best, share);
      }
      best *= act * target.alive;
      const bool first = SpeedOf(s, mon) > SpeedOf(s, target);
      x[10] += first * mon.alive * target.alive;
      x[11] += best * first;
      most = std::max(most, best);
      sum += best;
    }
    x[12] += most;
    x[13] += sum;
    x[14] += most > 0.95f;
    x[15] += mon.substitute * mon.alive;
    x[16] += mon.confused * mon.alive;
    x[17] += mon.seeded * mon.alive;
    x[18] += (mon.perish > 0) * mon.alive;
    x[19] += (mon.perish == 1) * mon.alive;
    x[20] += std::max(mon.boosts[0], mon.boosts[2]) * mon.alive;
    x[21] += (mon.boosts[1] + mon.boosts[3]) * mon.alive;
    x[22] += mon.boosts[4] * mon.alive;
    x[23] += mon.alive * mon.hp / mon.max_hp;
  }
  x[24] = own.reflect * std::min(1.0f, count);
  x[25] = own.light_screen * std::min(1.0f, count);
  x[26] = best_share;
  return x;
}

// How a position stands after something that is worth `bonus` Pokemon to the bot: near 0 when it is
// even, and flat when the battle is as good as decided.
float Judge(const State& s, float bonus)
{
  const Assets own = Describe(s, 0), other = Describe(s, 1);
  const Weights& tune = Tune(s.format);
  const float* const judge = LearntFor(s.format).judge;
  float odds = 0;
  for (int i = 0; i < ASSETS; ++i)
    odds += judge[i] * (own[i] - other[i]);
  // Nobody left is a lost battle; no example shows one.
  odds -= tune.beaten * (own[9] - other[9]);
  const float learnt = 2 * std::tanh((odds + tune.bonus * bonus) / 2);
  return tune.learnt * learnt + (1 - tune.learnt) * (Evaluate(s) + bonus);
}

// One of the side's unseen Pokemon comes in: the commonest that it has not shown.
void BringUsual(State* s, int side, int slot)
{
  Side& own = s->sides[side];
  const auto has = [&](int species) {
    return std::any_of(own.mons.begin(), own.mons.end(),
                       [&](const Mon& mon) { return mon.species == species; });
  };
  const auto place = std::find_if(own.mons.begin(), own.mons.end(),
                                  [](const Mon& mon) { return mon.species == 0; });
  const auto usual = std::find_if(std::begin(DoublesOu::USUAL), std::end(DoublesOu::USUAL),
                                  [&](int species) { return !has(species); });
  if (place == own.mons.end() || usual == std::end(DoublesOu::USUAL))
    return;
  *place = {};
  place->species = *usual;
  FillUnknown(&*place, 100, s->format);
  --own.unseen;
  EnterBattle(s, side, slot, int(place - own.mons.begin()));
}

struct Actor
{
  int side, slot;
  const Action* action;
  int priority;
  float speed;
};

// Plays one turn by expected values: hit points go down by the average, and the chance of
// fainting is kept beside them.
class Turn
{
public:
  Turn(const State& start, const Actions& own, const Actions& other, float bonus = 0)
      : m(start), m_bonus(bonus)
  {
    const Actions* const all[2] = {&own, &other};
    for (int side = 0; side < 2; ++side)
    {
      for (int slot = 0; slot < 2; ++slot)
      {
        const Action& action = (*all[side])[slot];
        if (action.kind == Action::Kind::Switch)
          EnterBattle(&m, side, slot, action.to);
      }
    }
    // The faster ones leave first, so the slower one's successor brings the weather that stays.
    float slowest = 0;
    for (int side = 0; side < 2; ++side)
    {
      for (int slot = 0; slot < 2; ++slot)
      {
        const int leaves = start.sides[side].active[slot];
        if ((*all[side])[slot].kind != Action::Kind::Switch || leaves < 0)
          continue;
        const Weather brought = BroughtBy(*Active(side, slot));
        const float speed = SpeedOf(start, start.sides[side].mons[leaves]);
        if (brought == Weather::None || (slowest > 0 && speed >= slowest))
          continue;
        m.weather = brought;
        slowest = speed;
      }
    }
    for (int side = 0; side < 2; ++side)
    {
      for (int slot = 0; slot < 2; ++slot)
      {
        const Mon* const mon = Active(side, slot);
        m_start_hp[side][slot] = mon ? mon->hp : 0;
      }
    }
    std::array<Actor, 4> actors;
    int count = 0;
    for (int side = 0; side < 2; ++side)
    {
      for (int slot = 0; slot < 2; ++slot)
      {
        const Action& action = (*all[side])[slot];
        const int index = m.sides[side].active[slot];
        if (action.kind != Action::Kind::Move || index < 0)
          continue;
        const Mon& mon = m.sides[side].mons[index];
        actors[count++] = {side, slot, &action, Get(mon.moves[action.move]).priority,
                           SpeedOf(m, mon)};
      }
    }
    std::sort(actors.begin(), actors.begin() + count, [](const Actor& a, const Actor& b) {
      if (a.priority != b.priority)
        return a.priority > b.priority;
      if (a.speed != b.speed)
        return a.speed > b.speed;
      return a.side > b.side;  // a speed tie counts against the bot
    });
    for (int i = 0; i < count; ++i)
      Act(actors[i]);
    EndOfTurn();
  }

  float Value() const { return Judge(m, m_bonus); }
  float Bonus() const { return m_bonus; }

  // The position for the turn after: whoever most likely fell is replaced.
  State Next() const
  {
    State next = m;
    for (int side = 0; side < 2; ++side)
    {
      Side& own = next.sides[side];
      for (int slot = 0; slot < 2; ++slot)
      {
        const int index = own.active[slot];
        if (index < 0)
          continue;
        Mon& mon = own.mons[index];
        mon.just_in = false;
        mon.protected_last = m_protect[side][slot] > 0;
        if (mon.alive > 0.4f && mon.hp > 0)
          continue;
        bool filled = false;
        for (int to = 0; to < 6 && !filled; ++to)
        {
          if (to != own.active[0] && to != own.active[1] && Standing(own.mons[to]))
          {
            EnterBattle(&next, side, slot, to);
            filled = true;
          }
        }
        if (!filled && own.unseen > 0 && Tune(next.format).unseen_in > 0)
          BringUsual(&next, side, slot);
      }
    }
    return next;
  }

private:
  Mon* Active(int side, int slot)
  {
    const int index = m.sides[side].active[slot];
    return index < 0 ? nullptr : &m.sides[side].mons[index];
  }

  void Hurt(Mon* target, float damage, float chance)
  {
    if (chance <= 0 || damage <= 0 || target->hp <= 0)
      return;
    if (target->substitute)
    {
      if (damage * chance > target->max_hp / 8)
        target->substitute = false;
      return;
    }
    const float knockout = KnockoutChance(damage, target->hp);
    target->alive *= 1 - chance * knockout;
    target->hp = std::max(1.0f, target->hp - chance * std::min(damage, target->hp) *
                                                 (1 - 0.5f * knockout));
  }

  void Hit(const Actor& actor, Mon* user, int side, int slot, const MoveSlot& move_slot,
           float chance)
  {
    Mon* const target = Active(side, slot);
    if (!target || target == user || !Standing(*target) || chance <= 0.01f)
      return;
    const Move& move = Get(move_slot);
    if (move.flags & CAN_PROTECT)
      chance *= 1 - m_protect[side][slot];
    chance *= HitChance(m, *user, *target, move_slot);
    const float sign = side == 1 ? 1.0f : -1.0f;  // good for the bot when a foe suffers
    const float luck = user->ability == Ab::SereneGrace && HasPower(move) ? 2.0f : 1.0f;
    if (HasPower(move) || Effect(move.effect) == Effect::Level ||
        Effect(move.effect) == Effect::SuperFang || Effect(move.effect) == Effect::Endeavor ||
        Effect(move.effect) == Effect::Ohko)
    {
      const float damage =
          Damage(m, actor.side, *user, *target, move_slot, m_helped[actor.side][actor.slot]);
      if (damage <= 0)
        return;
      const float before = target->hp;
      const bool had_substitute = target->substitute;
      Hurt(target, damage, chance);
      if (move.drain)
      {
        const float moved = chance * std::min(damage, before) * move.drain / 100.0f;
        if (moved > 0)
          user->hp = std::min(user->max_hp, user->hp + moved);
        else if (user->ability != Ab::RockHead)
          Hurt(user, -moved, 1);
      }
      if (had_substitute)
        return;
      if (move.flinch && target->ability != Ab::InnerFocus)
        m_stopped[side][slot] =
            1 - (1 - m_stopped[side][slot]) *
                    (1 - chance * std::min(1.0f, luck * move.flinch / 100.0f));
    }
    if (target->substitute && !HasPower(move))
      return;
    const float status =
        std::min(1.0f, ChanceOfStatus(m, side, *target, move_slot) * luck) * chance;
    if (status > 0)
    {
      float cost = StatusCost(*target, move.status);
      if (target->item == Item::CuresAll || target->item == Item::CuresOne)
        cost *= 0.25f;
      m_bonus += sign * status * cost * target->alive * (0.3f + 0.7f * target->hp / target->max_hp);
      if (status > 0.6f && (move.status == Sleep || move.status == Freeze))
        m_stopped[side][slot] = std::max(m_stopped[side][slot], status * 0.9f);
      if (status > 0.6f)
        target->status = target->status == Healthy && target->item != Item::CuresAll &&
                                 move.status == Paralysis ? Paralysis : target->status;
    }
    if (move.confuse && target->ability != Ab::OwnTempo && !target->confused)
    {
      m_bonus += sign * chance * move.confuse / 100.0f * 0.16f * target->alive *
                 (target->item == Item::CuresAll ? 0.25f : 1.0f);
      m_stopped[side][slot] =
          1 - (1 - m_stopped[side][slot]) * (1 - 0.45f * chance * move.confuse / 100.0f);
    }
    if (move.boost_target == 2)
    {
      for (int stat = 0; stat < 7; ++stat)
      {
        const int change = move.boosts[stat];
        if (!change ||
            (change < 0 && (KeepsStats(*target, stat) || target->item == Item::WhiteHerb)))
          continue;
        const float likely = chance * std::min(1.0f, luck * move.boost_chance / 100.0f);
        if (likely > 0.6f)
          target->boosts[stat] = std::clamp(target->boosts[stat] + change, -6, 6);
        else
          m_bonus -= sign * likely * change * 0.05f * target->alive;
      }
    }
    switch (Effect(move.effect))
    {
    case Effect::LeechSeed:
      if (!HasType(*target, Grass) && !target->seeded && chance > 0.5f)
        target->seeded = true;
      break;
    case Effect::Encore:
      m_bonus += sign * chance * (target->protected_last ? 0.45f : 0.06f) * target->alive;
      break;
    case Effect::Taunt:
      m_bonus += sign * chance * 0.06f * target->alive;
      break;
    default:
      break;
    }
  }

  void Act(const Actor& actor)
  {
    Mon* const user = Active(actor.side, actor.slot);
    if (!user || !Standing(*user))
      return;
    const float chance = ActChance(*user) * (1 - m_stopped[actor.side][actor.slot]);
    const MoveSlot& move_slot = user->moves[actor.action->move];
    const Move& move = Get(move_slot);
    const int other = 1 - actor.side;
    if (user->item == Item::ChoiceBand)
    {
      for (MoveSlot& slot : user->moves)
        slot.usable &= &slot == &move_slot;
    }
    const float sign = actor.side == 0 ? 1.0f : -1.0f;
    Side& own = m.sides[actor.side];

    switch (Effect(move.effect))
    {
    case Effect::Protect:
    case Effect::Endure:
      m_protect[actor.side][actor.slot] = chance * (user->protected_last ? 0.5f : 1.0f) *
                                          (Effect(move.effect) == Effect::Endure ? 0.0f : 1.0f);
      m_bonus -= sign * (user->protected_last ? 0.22f : Tune(m.format).protect);
      return;
    case Effect::FollowMe:
      m_follow[actor.side] = actor.slot;
      m_bonus -= sign * 0.03f;
      return;
    case Effect::HelpingHand:
      if (const Mon* const partner = Active(actor.side, 1 - actor.slot);
          !partner || !Standing(*partner))
      {
        m_bonus -= sign * 0.5f;
        return;
      }
      m_helped[actor.side][1 - actor.slot] = true;
      m_bonus -= sign * 0.04f;
      return;
    case Effect::FakeOut:
      if (!user->just_in)
        return;
      break;
    case Effect::FocusPunch:
      if (user->hp < m_start_hp[actor.side][actor.slot])
        return;
      break;
    case Effect::Substitute:
      if (!user->substitute && user->hp > user->max_hp / 4 + 1)
      {
        user->hp -= user->max_hp / 4;
        user->substitute = true;
      }
      else
        m_bonus -= sign * 0.2f;
      return;
    case Effect::Heal:
      user->hp = std::min(user->max_hp, user->hp + chance * user->max_hp * Healed(move_slot.id));
      return;
    case Effect::Rest:
      if (user->hp < user->max_hp && user->ability != Ab::Insomnia)
      {
        user->hp = user->max_hp;
        user->status = user->item == Item::CuresAll ? Healthy : Sleep;
      }
      return;
    case Effect::Reflect:
      if (own.reflect)
        m_bonus -= sign * 0.2f;
      own.reflect = true;
      return;
    case Effect::LightScreen:
      if (own.light_screen)
        m_bonus -= sign * 0.2f;
      own.light_screen = true;
      return;
    case Effect::Safeguard:
      m_bonus += sign * (own.safeguard ? -0.2f : 0.06f);
      own.safeguard = true;
      return;
    case Effect::Rain:
      m.weather = Weather::Rain;
      return;
    case Effect::Sun:
      m.weather = Weather::Sun;
      return;
    case Effect::Sand:
      m.weather = Weather::Sand;
      return;
    case Effect::Hail:
      m.weather = Weather::Hail;
      return;
    case Effect::BellyDrum:
      if (user->hp > user->max_hp / 2 + 1 && user->boosts[0] < 6)
      {
        user->hp -= user->max_hp / 2;
        user->boosts[0] = 6;
      }
      else
        m_bonus -= sign * 0.2f;
      return;
    case Effect::Curse:
      if (!HasType(*user, Ghost))
      {
        user->boosts[0] = std::min(6, user->boosts[0] + 1);
        user->boosts[1] = std::min(6, user->boosts[1] + 1);
        user->boosts[4] = std::max(-6, user->boosts[4] - 1);
      }
      return;
    case Effect::PerishSong:
      for (Side& side : m.sides)
      {
        for (const int index : side.active)
        {
          if (index >= 0 && side.mons[index].ability != Ab::Soundproof && !side.mons[index].perish)
            side.mons[index].perish = 4;
        }
      }
      // Good when the foes cannot leave.
      for (const int index : m.sides[other].active)
      {
        if (index >= 0 && m.sides[other].mons[index].trapped)
          m_bonus += sign * 0.35f;
      }
      return;
    case Effect::Counter:
    case Effect::MirrorCoat:
      // Pays back twice what was lost this turn; only a guess at which kind it was.
      if (const float lost = m_start_hp[actor.side][actor.slot] - user->hp; lost > 0)
      {
        for (int slot = 0; slot < 2; ++slot)
        {
          if (Mon* const target = Active(other, slot); target && Standing(*target))
            Hurt(target, 2 * lost, chance * 0.35f);
        }
      }
      return;
    case Effect::Useless:
    case Effect::SleepOnly:
    case Effect::DestinyBond:
    case Effect::BatonPass:
    case Effect::Haze:
    case Effect::PainSplit:
      if (!HasPower(move))
      {
        m_bonus -= sign * 0.05f;
        return;
      }
      break;
    default:
      break;
    }

    if (Effect(move.effect) == Effect::Explode)
    {
      for (const Side& side : m.sides)
      {
        for (const int index : side.active)
        {
          if (index >= 0 && side.mons[index].ability == Ab::Damp && Standing(side.mons[index]))
            return;
        }
      }
      bool others = false;
      for (const Mon& mon : own.mons)
        others |= &mon != user && mon.species && mon.hp > 0 && mon.alive > 0.3f;
      if (!others)
        m_bonus -= sign * 5;  // the self-KO clause
    }

    float weight = chance;
    if (Effect(move.effect) == Effect::Recharge || Effect(move.effect) == Effect::TwoTurn ||
        (Effect(move.effect) == Effect::SolarBeam && Felt(m) != Weather::Sun))
    {
      m_bonus -= sign * 0.25f;
      if (Effect(move.effect) != Effect::Recharge)
        weight *= 0.6f;
    }

    if (move.target == BothFoes || move.target == Others)
    {
      for (int slot = 0; slot < 2; ++slot)
        Hit(actor, user, other, slot, move_slot, weight);
      if (move.target == Others)
        Hit(actor, user, actor.side, 1 - actor.slot, move_slot, weight);
    }
    else if (move.target == RandomFoe)
    {
      for (int slot = 0; slot < 2; ++slot)
        Hit(actor, user, other, slot, move_slot, weight / 2);
    }
    else if (move.target == OneFoe || move.target == Scripted)
    {
      if (actor.action->target == 2)
        Hit(actor, user, actor.side, 1 - actor.slot, move_slot, weight);
      else
        HitFoe(actor, user, other, move_slot, weight);
    }

    if (move.boost_target == 1 && (move.target == Self || HasPower(move)))
    {
      const float likely = chance * move.boost_chance / 100.0f;
      if (likely > 0.5f)
      {
        bool changed = false;
        for (int stat = 0; stat < 7; ++stat)
        {
          int change = move.boosts[stat];
          if (change < 0 && user->item == Item::WhiteHerb)
            change = 0;
          const int now = std::clamp(user->boosts[stat] + change, -6, 6);
          changed |= now != user->boosts[stat];
          user->boosts[stat] = now;
        }
        if (!changed && !HasPower(move))
          m_bonus -= sign * 0.2f;
      }
    }
    if (Effect(move.effect) == Effect::Explode)
      user->alive *= 1 - chance;
  }

  // Morning Sun, Synthesis and Moonlight depend on the weather.
  float Healed(int move) const
  {
    const Weather weather = Felt(m);
    if (move < 234 || move > 236 || weather == Weather::None)
      return 0.5f;
    return weather == Weather::Sun ? 2 / 3.0f : 0.25f;
  }

  void HitFoe(const Actor& actor, Mon* user, int other, const MoveSlot& move_slot, float weight)
  {
    int slot = actor.action->target;
    if (m_follow[other] >= 0 && Active(other, m_follow[other]) &&
        Standing(*Active(other, m_follow[other])))
    {
      slot = m_follow[other];
    }
    else if (TypeOf(move_slot) == Electric)
    {
      for (int i = 0; i < 2; ++i)
      {
        if (const Mon* const mon = Active(other, i);
            mon && Standing(*mon) && mon->ability == Ab::LightningRod)
        {
          slot = i;
        }
      }
    }
    // A target that has fainted by then leaves the hit to the other foe.
    const Mon* const target = Active(other, slot);
    const float there = target && target->species && target->hp > 0 ? target->alive : 0;
    if (there > 0.02f)
      Hit(actor, user, other, slot, move_slot, weight);
    if (there < 0.98f)
      Hit(actor, user, other, 1 - slot, move_slot, weight * (1 - there));
  }

  void EndOfTurn()
  {
    const Weather weather = Felt(m);
    for (int side = 0; side < 2; ++side)
    {
      for (int slot = 0; slot < 2; ++slot)
      {
        Mon* const mon = Active(side, slot);
        if (!mon || !Standing(*mon))
          continue;
        float change = mon->item == Item::Leftovers ? 1 / 16.0f : 0;
        if (weather == Weather::Sand && !HasType(*mon, Rock) && !HasType(*mon, Ground) &&
            !HasType(*mon, Steel) && mon->ability != Ab::SandVeil)
        {
          change -= 1 / 16.0f;
        }
        if (weather == Weather::Hail && !HasType(*mon, Ice))
          change -= 1 / 16.0f;
        if (mon->status == Burn || mon->status == Poison || mon->status == Toxic || mon->seeded)
          change -= 1 / 8.0f;
        if (mon->ability == Ab::SpeedBoost)
          mon->boosts[4] = std::min(6, mon->boosts[4] + 1);
        if (change > 0)
          mon->hp = std::min(mon->max_hp, mon->hp + change * mon->max_hp);
        else if (change < 0)
          Hurt(mon, -change * mon->max_hp, 1);
        if (mon->perish && --mon->perish == 0)
          mon->alive = 0;
      }
    }
  }

  State m;
  float m_bonus = 0;
  float m_protect[2][2]{};
  float m_stopped[2][2]{};
  bool m_helped[2][2]{};
  int m_follow[2]{-1, -1};
  float m_start_hp[2][2]{};
};

std::vector<Action> Options(const State& s, int side, int slot)
{
  std::vector<Action> out;
  const Side& own = s.sides[side];
  const int index = own.active[slot];
  if (index < 0 || !Standing(own.mons[index]))
    return {Action{}};
  const Mon& mon = own.mons[index];
  for (int i = 0; i < 4; ++i)
  {
    if (!mon.moves[i].id || !mon.moves[i].usable)
      continue;
    const Move& move = Get(mon.moves[i]);
    if (move.target != OneFoe)
    {
      out.push_back({Action::Kind::Move, i, 0, 0});
      continue;
    }
    for (int target = 0; target < 2; ++target)
    {
      const int foe = s.sides[1 - side].active[target];
      if (foe >= 0 && Standing(s.sides[1 - side].mons[foe]))
        out.push_back({Action::Kind::Move, i, target, 0});
    }
  }
  if (!mon.trapped)
  {
    for (int to = 0; to < 6; ++to)
    {
      if (to != own.active[0] && to != own.active[1] && Standing(own.mons[to]))
        out.push_back({Action::Kind::Switch, 0, 0, to});
    }
  }
  if (out.empty())
    out.push_back({Action::Kind::Move, 0, 0, 0});  // Struggle, or a forced move
  return out;
}

std::vector<Actions> Pairs(const State& s, int side)
{
  std::vector<Actions> out;
  const auto first = Options(s, side, 0), second = Options(s, side, 1);
  for (const Action& a : first)
  {
    for (const Action& b : second)
    {
      if (a.kind == Action::Kind::Switch && b.kind == Action::Kind::Switch && a.to == b.to)
        continue;
      out.push_back({a, b});
    }
  }
  // Two that can only leave, and for the same place: one goes, the other stays and struggles.
  if (out.empty())
    out.push_back({first.front(), Action{Action::Kind::Move, 0, 0, 0}});
  return out;
}

// The `count` best of `options` for `side` against the given lines of the other side.
std::vector<Actions> Best(const State& s, int side, const std::vector<Actions>& options,
                          const std::vector<Actions>& against, size_t count)
{
  std::vector<std::pair<float, size_t>> scores;
  for (size_t i = 0; i < options.size(); ++i)
  {
    float sum = 0;
    for (const Actions& other : against)
      sum += side == 0 ? Turn(s, options[i], other).Value() : -Turn(s, other, options[i]).Value();
    scores.emplace_back(-sum, i);
  }
  std::sort(scores.begin(), scores.end());
  std::vector<Actions> out;
  for (size_t i = 0; i < std::min(count, scores.size()); ++i)
    out.push_back(options[scores[i].second]);
  return out;
}

// Both sides learn against each other until neither regrets much; returns the average play.
void Solve(const std::vector<std::vector<float>>& value, std::vector<float>* own,
           std::vector<float>* other)
{
  const size_t rows = value.size(), columns = value[0].size();
  std::vector<float> regret_r(rows), regret_c(columns), sum_r(rows), sum_c(columns), r(rows),
      c(columns);
  const auto play = [](const std::vector<float>& regret, std::vector<float>* out) {
    float total = 0;
    for (const float x : regret)
      total += std::max(0.0f, x);
    for (size_t i = 0; i < regret.size(); ++i)
      (*out)[i] = total > 0 ? std::max(0.0f, regret[i]) / total : 1.0f / regret.size();
  };
  const int ROUNDS = rows * columns > 25 ? 400 : 100;
  for (int round = 0; round < ROUNDS; ++round)
  {
    play(regret_r, &r);
    play(regret_c, &c);
    std::vector<float> gain_r(rows), gain_c(columns);
    float mean = 0;
    for (size_t i = 0; i < rows; ++i)
    {
      for (size_t j = 0; j < columns; ++j)
      {
        gain_r[i] += value[i][j] * c[j];
        gain_c[j] -= value[i][j] * r[i];
      }
      mean += gain_r[i] * r[i];
    }
    for (size_t i = 0; i < rows; ++i)
    {
      regret_r[i] += gain_r[i] - mean;
      sum_r[i] += r[i];
    }
    for (size_t j = 0; j < columns; ++j)
    {
      regret_c[j] += gain_c[j] + mean;
      sum_c[j] += c[j];
    }
  }
  for (float& x : sum_r)
    x /= ROUNDS;
  for (float& x : sum_c)
    x /= ROUNDS;
  *own = sum_r;
  *other = sum_c;
}

// The worth of a position after both sides play a good turn from it.
float LookFurther(const State& s, float bonus)
{
  const Actions nothing{};
  const size_t width = size_t(Tune(s.format).next_width);
  const std::vector<Actions> all_own = Pairs(s, 0), all_other = Pairs(s, 1);
  std::vector<Actions> other = Best(s, 1, all_other, {nothing}, std::max<size_t>(1, width / 2));
  const std::vector<Actions> own = Best(s, 0, all_own, other, width);
  other = Best(s, 1, all_other, own, width);
  std::vector<std::vector<float>> value;
  for (const Actions& a : own)
  {
    value.emplace_back();
    for (const Actions& b : other)
      value.back().push_back(Turn(s, a, b, bonus).Value());
  }
  if (width <= 2)
  {
    float best = -99;
    for (const std::vector<float>& row : value)
      best = std::max(best, *std::min_element(row.begin(), row.end()));
    return best;
  }
  std::vector<float> mix_own, mix_other;
  Solve(value, &mix_own, &mix_other);
  float worth = 0;
  for (size_t i = 0; i < own.size(); ++i)
  {
    for (size_t k = 0; k < other.size(); ++k)
      worth += mix_own[i] * mix_other[k] * value[i][k];
  }
  return worth;
}

// ---------------------------------------------------------------------------------------------
// How people play: a small network, taught with a few thousand public games, that says how likely
// a good player is to take each line. It sees a position through the same eyes as the bot. Its
// numbers are in PracticeHumanData.inc; tools that teach it include this file.
// ---------------------------------------------------------------------------------------------
constexpr int INPUTS = 60, PAIR_INPUTS = 14;
using Inputs = std::array<float, INPUTS>;
using PairInputs = std::array<float, PAIR_INPUTS>;

// The most that one Pokemon could take off another with one move, as a share of what is left.
float Threat(const State& s, int side, const Mon& user, const Mon& target)
{
  float best = 0;
  for (const MoveSlot& slot : user.moves)
  {
    if (!slot.id || !slot.usable)
      continue;
    float share = Damage(s, side, user, target, slot) * HitChance(s, user, target, slot) /
                  std::max(1.0f, target.hp);
    const Effect effect = Effect(Get(slot).effect);
    if (effect == Effect::Recharge || effect == Effect::TwoTurn || effect == Effect::FocusPunch ||
        effect == Effect::Ohko || (effect == Effect::SolarBeam && Felt(s) != Weather::Sun))
    {
      share *= 0.5f;
    }
    best = std::max(best, std::min(1.5f, share));
  }
  return best;
}

const Mon* ActiveMon(const State& s, int side, int slot)
{
  const int index = s.sides[side].active[slot];
  return index >= 0 && Standing(s.sides[side].mons[index]) ? &s.sides[side].mons[index] : nullptr;
}

// What both foes could do to this Pokemon, and how many of them are faster.
struct Danger
{
  float most = 0, sum = 0;
  int faster = 0;
};
Danger DangerTo(const State& s, int side, const Mon& mon)
{
  Danger out;
  for (int slot = 0; slot < 2; ++slot)
  {
    const Mon* const foe = ActiveMon(s, 1 - side, slot);
    if (!foe)
      continue;
    const float threat = Threat(s, 1 - side, *foe, mon) * ActChance(*foe);
    out.most = std::max(out.most, threat);
    out.sum += threat;
    out.faster += SpeedOf(s, *foe) > SpeedOf(s, mon);
  }
  return out;
}

int Count(const Side& side)
{
  int count = side.unseen;
  for (const Mon& mon : side.mons)
    count += mon.species && mon.hp > 0;
  return count;
}

// One Pokemon's action in numbers.
Inputs Describe(const State& s, int side, int slot, const Action& action, bool replacing)
{
  Inputs x{};
  if (action.kind == Action::Kind::Pass)
    return x;
  const Side& own = s.sides[side];
  const Mon* const self = replacing ? nullptr : ActiveMon(s, side, slot);
  const Mon* const partner = ActiveMon(s, side, 1 - slot);
  const bool is_move = action.kind == Action::Kind::Move;
  const Danger danger = self ? DangerTo(s, side, *self) : Danger{};
  float best_attack = 0;
  for (int i = 0; self && i < 2; ++i)
  {
    if (const Mon* const foe = ActiveMon(s, 1 - side, i))
      best_attack = std::max(best_attack, Threat(s, side, *self, *foe));
  }
  const float left = Count(own) / 4.0f, foes_left = Count(s.sides[1 - side]) / 4.0f;
  x[0] = is_move;
  x[1] = !is_move && !replacing;
  x[2] = replacing;
  if (self)
  {
    // For a move and a switch apart, or these would say nothing about the choice between them.
    float* const at = &x[is_move ? 3 : 13];
    at[0] = self->hp / self->max_hp;
    at[1] = danger.most;
    at[2] = danger.sum;
    at[3] = danger.sum >= 1;
    at[4] = danger.faster / 2.0f;
    at[5] = self->status != Healthy;
    at[6] = best_attack;
    at[7] = self->just_in;
    at[8] = left - foes_left;
    at[9] = partner ? 1.0f : 0.0f;
  }
  if (!is_move)
  {
    const Mon& next = own.mons[action.to];
    const Danger after = DangerTo(s, side, next);
    float attack = 0;
    for (int i = 0; i < 2; ++i)
    {
      if (const Mon* const foe = ActiveMon(s, 1 - side, i))
        attack = std::max(attack, Threat(s, side, next, *foe));
    }
    x[23] = next.hp / next.max_hp;
    x[24] = after.most;
    x[25] = after.sum;
    x[26] = after.sum >= 1;
    x[27] = after.faster / 2.0f;
    x[28] = attack;
    x[29] = next.status != Healthy;
    x[30] = next.ability == Ab::Intimidate;
    x[31] = self && self->boosts[0] + self->boosts[2] < 0;
    x[32] = self && self->boosts[0] + self->boosts[2] > 0;
    x[33] = self && (self->status == Sleep || self->perish == 1);
    return x;
  }
  if (!self)
    return x;
  const MoveSlot& move_slot = self->moves[action.move];
  const Move& move = Get(move_slot);
  const Effect effect = Effect(move.effect);
  const bool spread = move.target == BothFoes || move.target == Others;
  float total = 0, knockouts = 0;
  for (int i = 0; i < 2; ++i)
  {
    const Mon* const foe = ActiveMon(s, 1 - side, i);
    if (!foe ||
        (!spread && (move.target == OneFoe ? i != action.target : move.target != RandomFoe)))
      continue;
    const float damage = Damage(s, side, *self, *foe, move_slot);
    const float hit = HitChance(s, *self, *foe, move_slot);
    const float knockout = KnockoutChance(damage, foe->hp) * hit;
    const float share = std::min(1.0f, damage / foe->hp) * hit;
    total += share;
    knockouts += knockout;
    const bool first = SpeedOf(s, *self) > SpeedOf(s, *foe) || move.priority > 0;
    const float factor = FactorOf(s, *foe, move_slot);
    x[34] += knockout * first;
    x[35] += HasPower(move) && damage <= 0;
    x[36] += HasPower(move) && factor > 1;
    x[37] += HasPower(move) && factor < 1;
    if (move.target == OneFoe)
    {
      x[38] = foe->hp / foe->max_hp;
      x[39] = foe->status != Healthy;
      x[40] = foe->protected_last;
      float threat = Threat(s, 1 - side, *foe, *self);
      if (partner)
        threat += Threat(s, 1 - side, *foe, *partner);
      x[41] = threat;
      x[42] = foe->substitute;
      x[43] = foe->boosts[0] + foe->boosts[2] > 0;
      x[44] = foe->just_in;
    }
    x[45] += ChanceOfStatus(s, 1 - side, *foe, move_slot) * hit;
  }
  x[46] = total;
  x[47] = knockouts;
  x[48] = HasPower(move) ? std::min(1.0f, total) - std::min(1.0f, best_attack) : 0;
  if (move.target == Others && partner)
  {
    const float share = std::min(
        1.5f, Damage(s, 1 - side, *self, *partner, move_slot) / std::max(1.0f, partner->hp));
    x[49] = share;
    x[50] = share >= 1;
  }
  if (effect == Effect::Heal || effect == Effect::Rest)
    x[51] = 1 - self->hp / self->max_hp;
  if (effect == Effect::Protect || effect == Effect::Endure)
  {
    x[52] = self->protected_last;
    x[53] = std::min(1.0f, danger.sum);
    x[54] = partner ? 1.0f : 0.0f;
  }
  if (effect == Effect::Explode)
  {
    x[55] = self->hp / self->max_hp;
    x[56] = std::min(1.0f, danger.sum);
  }
  x[57] = !HasPower(move) && move.boost_target == 1;
  x[58] = effect == Effect::FakeOut ? (self->just_in ? 1.0f : -1.0f) : 0;
  x[59] = (effect == Effect::Rain && s.weather == Weather::Rain) ||
          (effect == Effect::Sun && s.weather == Weather::Sun) ||
          (effect == Effect::Reflect && own.reflect) ||
          (effect == Effect::LightScreen && own.light_screen) ||
          (effect == Effect::Substitute && self->substitute) ||
          (effect == Effect::Substitute && self->hp * 4 <= self->max_hp);
  return x;
}

// What only the two actions together tell. `behind` is how much worse the line looks to the bot
// than its best one.
PairInputs DescribePair(const State& s, int side, const Actions& line, float behind)
{
  PairInputs x{};
  x[0] = std::min(3.0f, behind);
  x[1] = std::exp(-behind / 0.15f);
  x[2] = std::exp(-behind / 0.5f);
  const Mon* const mons[2] = {ActiveMon(s, side, 0), ActiveMon(s, side, 1)};
  const auto move_of = [&](int slot) -> const Move* {
    return line[slot].kind == Action::Kind::Move && mons[slot] ?
               &Get(mons[slot]->moves[line[slot].move]) : nullptr;
  };
  const Move* const moves[2] = {move_of(0), move_of(1)};
  const auto is = [&](int slot, Effect effect) {
    return moves[slot] && Effect(moves[slot]->effect) == effect;
  };
  const auto leaves = [&](int slot) { return line[slot].kind == Action::Kind::Switch; };
  if (moves[0] && moves[1] && moves[0]->target == OneFoe && moves[1]->target == OneFoe &&
      HasPower(*moves[0]) && HasPower(*moves[1]))
  {
    if (line[0].target == line[1].target)
    {
      x[3] = 1;
      if (const Mon* const foe = ActiveMon(s, 1 - side, line[0].target))
      {
        float chance[2], damage[2];
        for (int i = 0; i < 2; ++i)
        {
          damage[i] = Damage(s, side, *mons[i], *foe, mons[i]->moves[line[i].move]);
          chance[i] = KnockoutChance(damage[i], foe->hp);
        }
        x[4] = std::max(chance[0], chance[1]);
        x[5] = KnockoutChance(damage[0] + damage[1], foe->hp) - x[4];
      }
    }
    else
    {
      x[6] = 1;
    }
  }
  for (int i = 0; i < 2; ++i)
  {
    if (!moves[i])
      continue;
    const bool hits_partner = moves[i]->target == Others && HasPower(*moves[i]);
    const bool partner_guards = is(1 - i, Effect::Protect) || is(1 - i, Effect::Endure);
    x[7] += hits_partner && partner_guards;
    x[8] += hits_partner && !partner_guards && !leaves(1 - i) && mons[1 - i];
    x[9] += hits_partner && leaves(1 - i);
    x[10] += partner_guards && HasPower(*moves[i]) && !hits_partner;
    x[11] += (is(i, Effect::FollowMe) || is(i, Effect::HelpingHand)) && moves[1 - i] &&
             HasPower(*moves[1 - i]);
  }
  x[12] = (is(0, Effect::Protect) || is(0, Effect::Endure)) &&
          (is(1, Effect::Protect) || is(1, Effect::Endure));
  x[13] = leaves(0) && leaves(1);
  return x;
}

// How good each line looks at a glance, against what the other side would do by itself.
std::vector<float> Glance(const State& s, int side, const std::vector<Actions>& lines,
                          const std::vector<Actions>& against)
{
  std::vector<float> out;
  for (const Actions& line : lines)
  {
    float sum = 0;
    for (const Actions& other : against)
      sum += side == 0 ? Turn(s, line, other).Value() : -Turn(s, other, line).Value();
    out.push_back(sum / against.size());
  }
  return out;
}

// How likely a good player would be to take each line, given how good it looks at a glance.
std::vector<float> HumanOdds(const State& s, int side, const std::vector<Actions>& lines,
                             const std::vector<float>& glance, bool replacing)
{
  constexpr size_t HIDDEN = std::size(HUMAN_BIAS);
  constexpr size_t MOVE = std::size(HUMAN_MOVE[0]) - 1,
                   SPECIES_SIZE = std::size(HUMAN_SPECIES[0]) - 1;
  static_assert(std::size(HUMAN_DIRECT) == INPUTS && std::size(HUMAN_PAIR) == PAIR_INPUTS &&
                std::size(HUMAN_HIDDEN[0]) == INPUTS + MOVE + SPECIES_SIZE);
  const Learnt& learnt = LearntFor(s.format);
  const Side& own = s.sides[side];
  const auto taste = [&](int slot, const Action& action) {
    if (action.kind == Action::Kind::Pass)
      return 0.0f;
    const int index = own.active[slot];
    const bool leaves = action.kind == Action::Kind::Switch;
    const int move = !leaves && index >= 0 ? own.mons[index].moves[action.move].id : 0;
    const int next = leaves ? own.mons[action.to].species : 0;
    const int actor = leaves ? next : index >= 0 ? own.mons[index].species : 0;
    const Inputs x = Describe(s, side, slot, action, replacing);
    const float* const of_move =
        learnt.move[move > 0 && move < int(std::size(HUMAN_MOVE)) ? move : 0];
    const float* const of_species = learnt.species[actor];
    float out = of_move[0] + learnt.species[next][0];
    for (int i = 0; i < INPUTS; ++i)
      out += x[i] * learnt.direct[i];
    for (size_t h = 0; h < HIDDEN; ++h)
    {
      const float* const weights = learnt.hidden[h];
      float sum = learnt.bias[h];
      for (int i = 0; i < INPUTS; ++i)
        sum += x[i] * weights[i];
      for (size_t i = 0; i < MOVE; ++i)
        sum += of_move[i + 1] * weights[INPUTS + i];
      for (size_t i = 0; i < SPECIES_SIZE; ++i)
        sum += of_species[i + 1] * weights[INPUTS + MOVE + i];
      out += std::max(0.0f, sum) * learnt.out[h];
    }
    return out;
  };
  // Every action turns up in many lines.
  std::vector<std::pair<Action, float>> known[2];
  const auto look_up = [&](int slot, const Action& action) {
    for (const auto& [other, value] : known[slot])
    {
      if (other.kind == action.kind && other.move == action.move &&
          other.target == action.target && other.to == action.to)
      {
        return value;
      }
    }
    return known[slot].emplace_back(action, taste(slot, action)).second;
  };
  const float best = *std::max_element(glance.begin(), glance.end());
  std::vector<float> odds;
  for (size_t i = 0; i < lines.size(); ++i)
  {
    const PairInputs x = DescribePair(s, side, lines[i], best - glance[i]);
    float sum = look_up(0, lines[i][0]) + look_up(1, lines[i][1]);
    for (int k = 0; k < PAIR_INPUTS; ++k)
      sum += x[k] * learnt.pair[k];
    odds.push_back(sum);
  }
  const float top = *std::max_element(odds.begin(), odds.end());
  float total = 0;
  for (float& x : odds)
    total += x = std::exp(x - top);
  for (float& x : odds)
    x /= total;
  return odds;
}

// The indexes of the `count` highest.
std::vector<size_t> Highest(const std::vector<float>& values, size_t count)
{
  std::vector<size_t> out(values.size());
  for (size_t i = 0; i < out.size(); ++i)
    out[i] = i;
  std::sort(out.begin(), out.end(), [&](size_t a, size_t b) {
    return values[a] != values[b] ? values[a] > values[b] : a < b;
  });
  out.resize(std::min(out.size(), count));
  return out;
}

// Of several that come in together the slowest brings its weather last. Only those of `one_side`
// came in, when it is given.
void SlowestWeather(State* s, int one_side = -1)
{
  float slowest = 0;
  for (int i = 0; i < 2; ++i)
  {
    const Side& side = s->sides[i];
    for (const int index : side.active)
    {
      if ((one_side >= 0 && i != one_side) || index < 0 ||
          BroughtBy(side.mons[index]) == Weather::None)
      {
        continue;
      }
      const float speed = float(side.mons[index].stats[4]);
      if (slowest > 0 && speed >= slowest)
        continue;
      s->weather = BroughtBy(side.mons[index]);
      slowest = speed;
    }
  }
}

// Who may come in for whoever fell, and what the field is worth then: as it stands, and where the
// format asks for it after a good turn of both sides.
void Replacements(const State& state, int side, std::array<bool, 2> needed,
                  std::vector<Actions>* options, std::vector<float>* scores)
{
  const Side& own = state.sides[side];
  const auto list = [&](int slot) {
    std::vector<Action> out;
    for (int to = 0; needed[slot] && to < 6; ++to)
    {
      if (to != own.active[0] && to != own.active[1] && Standing(own.mons[to]))
        out.push_back({Action::Kind::Switch, 0, 0, to});
    }
    return out;
  };
  auto first = list(0), second = list(1);
  const bool too_few = needed[0] && needed[1] && first.size() < 2;
  if (first.empty() || too_few)
    first.push_back({});
  if (second.empty() || too_few)
    second.push_back({});
  for (const Action& a : first)
  {
    for (const Action& b : second)
    {
      const bool both = a.kind == Action::Kind::Switch && b.kind == Action::Kind::Switch;
      if (both && a.to == b.to)
        continue;
      if (too_few && a.kind == b.kind && first.size() > 1)
        continue;
      State after = state;
      if (a.kind == Action::Kind::Switch)
        EnterBattle(&after, side, 0, a.to);
      if (b.kind == Action::Kind::Switch)
        EnterBattle(&after, side, 1, b.to);
      if (both)
        SlowestWeather(&after, side);
      options->push_back({a, b});
      float score = Judge(after, 0);
      if (const float look = Tune(state.format).replace_look; look > 0)
        score += look * (LookFurther(after, 0) - score);
      scores->push_back(side == 0 ? score : -score);
    }
  }
}

// Of these scores, one of the best: a little worse is taken now and then, much worse never. Among
// the good ones it prefers what people would do.
size_t Pick(const std::vector<float>& scores, float temperature, Random* random,
            const std::vector<float>* odds = nullptr, float human = 0)
{
  const float best = *std::max_element(scores.begin(), scores.end());
  std::vector<float> weights;
  float total = 0;
  for (size_t i = 0; i < scores.size(); ++i)
  {
    const float like = odds ? std::pow((*odds)[i] + 1e-4f, human) : 1.0f;
    weights.push_back(std::exp((scores[i] - best) / temperature) * like);
    total += weights.back();
  }
  float at = random->Unit() * total;
  for (size_t i = 0; i < weights.size(); ++i)
  {
    at -= weights[i];
    if (at <= 0)
      return i;
  }
  return size_t(std::max_element(scores.begin(), scores.end()) - scores.begin());
}

using LeadTable = std::array<std::array<float, 6>, 6>;
// How each pair of leads does against each pair of theirs.
LeadTable JudgeLeads(const State& state)
{
  LeadTable lead{};
  for (int a = 0; a < 6; ++a)
  {
    for (int b = a + 1; b < 6; ++b)
    {
      float sum = 0, worst = 99;
      for (int c = 0; c < 6; ++c)
      {
        for (int d = c + 1; d < 6; ++d)
        {
          State s = state;
          if (!s.sides[0].mons[a].species || !s.sides[0].mons[b].species ||
              !s.sides[1].mons[c].species || !s.sides[1].mons[d].species)
          {
            continue;
          }
          EnterBattle(&s, 0, 0, a);
          EnterBattle(&s, 1, 0, c);
          EnterBattle(&s, 0, 1, b);
          EnterBattle(&s, 1, 1, d);
          SlowestWeather(&s);
          const float value = Pressure(s, 0) - Pressure(s, 1);
          sum += value;
          worst = std::min(worst, value);
        }
      }
      lead[a][b] = lead[b][a] = sum / 15 + 0.2f * worst;
    }
  }
  return lead;
}
}  // namespace

bool TakesTarget(int move_id)
{
  return move_id > 0 && move_id < int(std::size(MOVES)) && MOVES[move_id].target == OneFoe;
}

bool IsAttack(int move_id)
{
  if (move_id <= 0 || move_id >= int(std::size(MOVES)))
    return false;
  // Attacks whose strength depends on more than a number.
  constexpr int SPECIAL[] = {49, 68, 69, 82, 101, 117, 149, 162, 175, 179, 217, 222, 243, 255, 283};
  const Move& move = MOVES[move_id];
  return move.power > 0 || move.effect == int(Effect::Ohko) ||
         std::find(std::begin(SPECIAL), std::end(SPECIAL), move_id) != std::end(SPECIAL);
}

void FillUnknown(Mon* mon, int level, Format format)
{
  if (mon->species <= 0 || mon->species >= int(std::size(SPECIES)))
    return;
  const Species& species = SPECIES[mon->species];
  const auto stat = [&](int index, int effort, float nature) {
    return int((((2 * species.base[index] + 31 + effort / 4) * level) / 100 + 5) * nature);
  };
  const bool physical = species.base[1] >= species.base[3];
  const bool fast = species.base[5] >= 70;
  mon->stats = {stat(1, physical ? 252 : 0, physical ? 1.05f : 0.95f), stat(2, fast ? 20 : 120, 1),
                stat(3, physical ? 0 : 252, physical ? 0.95f : 1.05f), stat(4, fast ? 20 : 120, 1),
                stat(5, fast ? 252 : 40, fast ? 1.05f : 1)};
  if (mon->max_hp <= 1)
  {
    mon->max_hp = mon->species == 292 ? 1 : float(stat(0, fast ? 20 : 200, 1) + level + 5);
    mon->hp = mon->max_hp;
  }
  const Usual* realgam = nullptr;
  if (format == Format::Realgam)
  {
    const auto it = std::find_if(std::begin(Realgam::USUAL), std::end(Realgam::USUAL),
                                 [&](const Usual& x) { return x.species == mon->species; });
    realgam = it == std::end(Realgam::USUAL) ? nullptr : &*it;
  }
  // Who mostly has its second ability in the sample teams and in the teams people showed: Dugtrio,
  // Electrode, Marowak, Starmie, Snorlax, Togetic, Politoed, Houndoom.
  constexpr int SECOND[] = {51, 101, 105, 121, 143, 176, 186, 229};
  const bool second = std::find(std::begin(SECOND), std::end(SECOND), mon->species) !=
                      std::end(SECOND);
  if (!mon->ability && realgam)
    mon->ability = realgam->ability;
  if (!mon->ability)
    mon->ability = second ? species.ability2 : species.ability;

  const auto add = [&](int id, int type) {
    for (const MoveSlot& slot : mon->moves)
    {
      if (slot.id == id && slot.type == type)
        return;
    }
    for (MoveSlot& slot : mon->moves)
    {
      if (!slot.id)
      {
        slot = {id, type, true};
        return;
      }
    }
  };
  const Typical* usual = species.typical.data();
  const bool doubles_ou =
      format == Format::DoublesOu && DoublesOu::TYPICAL[mon->species][0].move != 0;
  if (doubles_ou || realgam)
  {
    usual = realgam ? realgam->moves.data() : DoublesOu::TYPICAL[mon->species];
    // A Hidden Power that was seen does not tell its type.
    const auto hidden =
        std::find_if(usual, usual + 4, [](const Typical& t) { return t.move == 237; });
    for (MoveSlot& slot : mon->moves)
    {
      if (slot.id == 237 && slot.type == 0 && hidden != usual + 4)
        slot.type = hidden->type;
    }
  }
  for (int i = 0; i < 4; ++i)
  {
    if (usual[i].move)
      add(usual[i].move, usual[i].type);
  }
  // A plain attack of each of its types for what is still open.
  constexpr int PLAIN[17] = {216, 280, 65,  188, 89, 157, 224, 247, 231,
                             53,  57,  202, 85,  94, 58,  337, 242};
  for (const int type : species.types)
    add(PLAIN[type], 0);
  add(182, 0);  // Protect
}

Actions ChooseMoves(const State& state, std::uint32_t seed, std::vector<Line>* weighed)
{
  Random random(seed);
  const Weights& tune = Tune(state.format);
  const std::vector<Actions> all_own = Pairs(state, 0), all_other = Pairs(state, 1);
  const Actions nothing{};
  // Each side's good lines, first against nothing, then against what the other may well do.
  const std::vector<Actions> first_other = Best(state, 1, all_other, {nothing}, 4);
  const std::vector<Actions> first_own = Best(state, 0, all_own, {nothing}, 4);
  const std::vector<float> glance_own = Glance(state, 0, all_own, first_other);
  const std::vector<float> glance_other = Glance(state, 1, all_other, first_own);
  const std::vector<float> odds_own = HumanOdds(state, 0, all_own, glance_own, false);
  const std::vector<float> odds_other = HumanOdds(state, 1, all_other, glance_other, false);

  // What either side may do: what looks best and what people do most.
  const auto gather = [](const std::vector<size_t>& best, const std::vector<size_t>& human) {
    std::vector<size_t> out = best;
    for (const size_t i : human)
    {
      if (std::find(out.begin(), out.end(), i) == out.end())
        out.push_back(i);
    }
    return out;
  };
  const auto lines = [](const std::vector<Actions>& all, const std::vector<size_t>& indexes) {
    std::vector<Actions> out;
    for (const size_t i : indexes)
      out.push_back(all[i]);
    return out;
  };
  std::vector<Actions> guess = lines(all_own, gather(Highest(glance_own, 3), Highest(odds_own, 2)));
  const std::vector<size_t> other =
      gather(Highest(Glance(state, 1, all_other, guess), size_t(5 * tune.width)),
             Highest(odds_other, size_t(4 * tune.width)));
  guess = lines(all_other, other);
  const std::vector<size_t> own =
      gather(Highest(Glance(state, 0, all_own, guess), size_t(6 * tune.width)),
             Highest(odds_own, size_t(3 * tune.width)));

  // These lines are played out one turn more.
  std::vector<std::vector<float>> value;
  for (const size_t a : own)
  {
    value.emplace_back();
    for (const size_t b : other)
    {
      const Turn turn(state, all_own[a], all_other[b]);
      float worth = turn.Value();
      if (tune.second_turn > 0)
        worth += tune.second_turn * (LookFurther(turn.Next(), turn.Bonus()) - worth);
      value.back().push_back(worth);
    }
  }
  std::vector<float> mix_own, mix_other;
  Solve(value, &mix_own, &mix_other);
  // People do not play the perfect mix, so some of it is what they are likely to do.
  float likely = 0;
  for (const size_t b : other)
    likely += odds_other[b];
  std::vector<float> scores, odds;
  for (size_t i = 0; i < own.size(); ++i)
  {
    float score = 0;
    for (size_t j = 0; j < other.size(); ++j)
    {
      score += value[i][j] * ((1 - tune.people) * mix_other[j] +
                              tune.people * odds_other[other[j]] / likely);
    }
    scores.push_back(score + 0.05f * mix_own[i]);
    odds.push_back(odds_own[own[i]]);
    if (weighed)
      weighed->push_back({all_own[own[i]], scores.back(), odds.back()});
  }
  return all_own[own[Pick(scores, tune.temperature, &random, &odds, tune.human)]];
}

Actions ChooseSwitches(const State& state, std::array<bool, 2> needed, std::uint32_t seed,
                       std::vector<Line>* weighed)
{
  Random random(seed);
  std::vector<Actions> options;
  std::vector<float> scores;
  Replacements(state, 0, needed, &options, &scores);
  if (options.empty())
    return {};
  const std::vector<float> odds = HumanOdds(state, 0, options, scores, true);
  for (size_t i = 0; weighed && i < options.size(); ++i)
    weighed->push_back({options[i], scores[i], odds[i]});
  return options[Pick(scores, 0.03f, &random, &odds, Tune(state.format).human)];
}

namespace
{
// Whether somebody had these six in the games it learnt the leads from.
bool IsKnownSix(const std::array<Mon, 6>& mons)
{
  std::array<int, 6> species{};
  for (size_t i = 0; i < 6; ++i)
    species[i] = mons[i].species;
  std::sort(species.begin(), species.end());
  std::uint32_t mark = 2166136261u;
  for (const int id : species)
    mark = (mark ^ std::uint32_t(id)) * 16777619u;
  return std::binary_search(std::begin(DoublesOu::KNOWN_SIXES), std::end(DoublesOu::KNOWN_SIXES),
                            mark);
}

// The two in front where all six battle: what people lead with, and against a team that is known
// also what does well against it.
std::array<int, 2> ChooseLeads(const State& state, std::uint32_t seed)
{
  Random random(seed);
  const Weights& tune = Tune(state.format);
  const auto& own = state.sides[0].mons;
  const auto& foes = state.sides[1].mons;
  const bool known =
      std::any_of(foes.begin(), foes.end(), [](const Mon& mon) { return mon.species != 0; });
  const LeadTable lead = known ? JudgeLeads(state) : LeadTable{};
  const float trust = IsKnownSix(own) ? tune.leads : tune.leads_unknown;
  std::vector<std::array<int, 2>> options;
  std::vector<float> scores;
  for (int a = 0; a < 6; ++a)
  {
    for (int b = a + 1; b < 6; ++b)
    {
      if (!own[a].species || !own[b].species)
        continue;
      const float* const x = DoublesOu::LEADS[own[a].species];
      const float* const y = DoublesOu::LEADS[own[b].species];
      const float people = x[0] + y[0] + x[1] * y[1] + x[2] * y[2] - x[3] * y[3] - x[4] * y[4];
      options.push_back({a, b});
      scores.push_back(trust * people + tune.team_engine * lead[a][b]);
    }
  }
  if (options.empty())
    return {0, 1};
  return options[Pick(scores, 1.0f, &random)];
}
}  // namespace

std::array<int, 6> ChooseOrder(const State& state, std::uint32_t seed)
{
  std::array<int, 6> order{};
  int count = 0;
  const auto add = [&](int index) {
    if (std::find(order.begin(), order.begin() + count, index) == order.begin() + count)
      order[count++] = index;
  };
  const auto& own = state.sides[0].mons;
  const auto there = [&](int index) { return own[index].species != 0; };
  if (AllSixBattle(state.format))
  {
    for (const int pick : ChooseLeads(state, seed))
      add(pick);
  }
  else if (std::count_if(own.begin(), own.end(), [](const Mon& m) { return m.species != 0; }) >= 4)
  {
    for (const int pick : ChooseTeam(state, seed))
      add(pick);
  }
  // Whoever is left in the order of the party, empty places last.
  for (const bool wanted : {true, false})
  {
    for (int i = 0; i < 6; ++i)
    {
      if (there(i) == wanted)
        add(i);
    }
  }
  return order;
}

std::array<int, 4> ChooseTeam(const State& state, std::uint32_t seed)
{
  Random random(seed);
  const Weights& tune = Tune(state.format);
  const LeadTable lead = JudgeLeads(state);
  // What people think of a Pokemon as a lead and in the back against this team.
  constexpr int SIZE = 4, PARTNERS = 2, LEADS = PARTNERS + SIZE, BACK = LEADS + SIZE,
                EFFECT = BACK + SIZE;
  std::array<float, SIZE> against{};
  int foes = 0;
  for (const Mon& mon : state.sides[1].mons)
  {
    foes += mon.species != 0;
    for (int i = 0; mon.species && i < SIZE; ++i)
      against[i] += HUMAN_TEAM[mon.species][EFFECT + i];
  }
  const auto& own = state.sides[0].mons;
  const auto human = [&](int index, bool leads) {
    const float* const row = HUMAN_TEAM[own[index].species];
    float out = row[leads ? 0 : 1];
    for (int i = 0; i < SIZE; ++i)
      out += row[(leads ? LEADS : BACK) + i] * against[i] / std::max(1, foes);
    return out;
  };
  const auto partners = [&](int a, int b) {
    const float* const x = &HUMAN_TEAM[own[a].species][PARTNERS];
    const float* const y = &HUMAN_TEAM[own[b].species][PARTNERS];
    return x[0] * y[0] + x[1] * y[1] - x[2] * y[2] - x[3] * y[3];
  };
  std::vector<std::array<int, 4>> options;
  std::vector<float> scores;
  for (int a = 0; a < 6; ++a)
  {
    for (int b = a + 1; b < 6; ++b)
    {
      for (int c = 0; c < 6; ++c)
      {
        for (int d = c + 1; d < 6; ++d)
        {
          if (c == a || c == b || d == a || d == b)
            continue;
          options.push_back({a, b, c, d});
          const float engine = lead[a][b] + 0.5f * lead[c][d] +
                               0.1f * (lead[a][c] + lead[a][d] + lead[b][c] + lead[b][d]);
          const float people = human(a, true) + human(b, true) + human(c, false) +
                               human(d, false) + partners(a, b);
          scores.push_back(tune.team * people + tune.team_engine * engine);
        }
      }
    }
  }
  return options[Pick(scores, 1.0f, &random)];
}
}  // namespace XDNetplay::Bot
