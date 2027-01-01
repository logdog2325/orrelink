// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "Core/XDPractice/PracticeMode.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <future>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <utility>

#include <fmt/format.h>

#include "Common/StringUtil.h"
#include "Common/Thread.h"
#include "Core/ConfigManager.h"
#include "Core/CoreTiming.h"
#include "Core/HW/GBADetectLog.h"
#include "Core/HW/GBAMoveNames.h"
#include "Core/HW/Memmap.h"
#include "Core/HW/SystemTimers.h"
#include "Core/HW/XDBattleRecorder.h"
#include "Core/NetPlayProto.h"
#include "Core/System.h"
#include "InputCommon/GCPadStatus.h"

namespace XDPracticeMode
{
namespace
{
// Guards what follows. The hooks run on the CPU thread; Arm() and Disarm() on the UI's, while no
// game runs.
std::mutex s_mutex;
std::atomic<bool> s_armed = false;
std::atomic<bool> s_watched = false;
struct Seat
{
  std::unique_ptr<XDNetplay::Bot::Session> session;
  std::string name;
  // Last, so that it is waited for before the session goes.
  std::future<void> thinking;

  void WaitForThought()
  {
    if (thinking.valid())
      thinking.get();
  }
};
// By SI channel: GBA 1 and GBA 2 are on 1 and 2. The bots think apart from each other.
std::array<Seat, 3> s_seats;
std::array<std::string, 3> s_save_paths;

// With s_mutex held.
void Clear()
{
  for (Seat& seat : s_seats)
  {
    seat.WaitForThought();
    seat.session.reset();
    seat.name.clear();
  }
  s_save_paths = {};
}

Seat* SeatOf(int device)
{
  return device >= 0 && device < static_cast<int>(s_seats.size()) && s_seats[device].session ?
             &s_seats[device] :
             nullptr;
}

XDNetplay::Bot::ReadByte Reader(const Memory::MemoryManager& mem)
{
  return [&mem](u32 address) { return mem.Read_U8(address & 0x01FFFFFF); };
}

bool IsXd(Core::System& system)
{
  return SConfig::GetInstance().GetGameID() == "GXXE01" && system.GetMemory().GetRAM() != nullptr;
}
}  // namespace

void Arm(std::vector<XDNetplay::Bot::TeamMon> team, std::vector<int> foes, std::string save_path,
         u32 seed, XDNetplay::Bot::Format format, std::string player_save_path)
{
  Disarm();
  std::lock_guard lock(s_mutex);
  s_seats[BOT_DEVICE].session = std::make_unique<XDNetplay::Bot::Session>(
      std::move(team), std::move(foes), seed, format, BOT_DEVICE);
  s_save_paths[BOT_DEVICE] = std::move(save_path);
  s_save_paths[PLAYER_DEVICE] = std::move(player_save_path);
  s_armed = true;
}

void ArmWatched(std::array<Player, 2> players, XDNetplay::Bot::Format format,
                std::string format_name)
{
  Disarm();
  XDBattleRecorder::SetWatched(XDBattleRecorder::Watched{
      std::move(format_name), {players[0].team_name, players[1].team_name}});
  std::lock_guard lock(s_mutex);
  for (const int device : {1, 2})
  {
    Player& player = players[device - 1];
    Seat& seat = s_seats[device];
    seat.session = std::make_unique<XDNetplay::Bot::Session>(
        std::move(player.team), std::move(player.foes), player.seed, format, device);
    seat.session->KeepThoughts();
    seat.name = std::move(player.name);
    s_save_paths[device] = std::move(player.save_path);
  }
  s_watched = true;
  s_armed = true;
}

void Disarm()
{
  {
    std::lock_guard lock(s_mutex);
    s_armed = false;
    s_watched = false;
    Clear();
  }
  XDBattleRecorder::SetWatched(std::nullopt);
}

bool IsArmed()
{
  return s_armed.load(std::memory_order_relaxed);
}

bool IsWatched()
{
  return s_watched.load(std::memory_order_relaxed);
}

bool IsActive()
{
  return IsArmed() && !NetPlay::IsNetPlayRunning();
}

bool IsBot(int device)
{
  return (device == BOT_DEVICE || (device == PLAYER_DEVICE && IsWatched())) && IsActive();
}

std::string GetSavePath(int device)
{
  std::lock_guard lock(s_mutex);
  return device >= 0 && device < static_cast<int>(s_save_paths.size()) ? s_save_paths[device] :
                                                                        std::string{};
}

void OnField(Core::System& system)
{
  if (!IsBot(BOT_DEVICE) || !IsXd(system))
    return;
  std::lock_guard lock(s_mutex);
  const XDNetplay::Bot::ReadByte read = Reader(system.GetMemory());
  for (Seat& seat : s_seats)
  {
    if (!seat.session)
      continue;
    // Only then does Field() touch what the thinking thread writes, and nobody needs its answer.
    if (seat.thinking.valid() && seat.session->EndsBattle(read))
      seat.WaitForThought();
    seat.session->Field(read);
  }
}

void OnLinkWrite(Core::System& system, int device, const u8* word)
{
  if (!IsBot(device) || !IsXd(system))
    return;
  std::lock_guard lock(s_mutex);
  Seat* const seat = SeatOf(device);
  if (!seat)
    return;
  // Think() reads the question that the next words would replace.
  const bool starts_question = word[0] == 0 && word[1] == 0 && word[2] == 0 && word[3] == 0x66;
  if (starts_question)
    seat->WaitForThought();
  const bool asked = seat->session->Word(word, Reader(system.GetMemory()));
  if (!asked)
    return;
  seat->WaitForThought();
  // The GBA takes a second or more to answer, so the game does not wait for this.
  seat->thinking = std::async(std::launch::async, [session = seat->session.get()] {
    Common::SetCurrentThreadName("Practice bot");
    session->Think();
  });
}

void OnLinkRead(Core::System& system, int device, u8* word)
{
  if (!IsBot(device))
    return;
  if (word[0] == 0xAA)
    return;  // the buttons it holds
  std::string options;
  {
    std::lock_guard lock(s_mutex);
    Seat* const seat = SeatOf(device);
    if (!seat || !seat->session->IsAsked())
      return;
    const bool is_choice = XDNetplay::Bot::IsChoice(word);
    if (is_choice)
      seat->WaitForThought();
    const std::array<u8, 4> gba{word[0], word[1], word[2], word[3]};
    const bool replaced = seat->session->Answer(word);
    if (!replaced && !is_choice)
      return;
    if (is_choice)
    {
      if (const auto thought = seat->session->TakeThought())
        options = DescribeThought(*thought, seat->name, replaced);
      else if (!replaced && IsWatched())
        options = fmt::format("{}: the GBA's own choice was played.\n\n", seat->name);
    }
    GBADetectLog::LogEvent(
        device, system.GetCoreTiming().GetTicks(), "practice-answer",
        fmt::format("gba={:02x}{:02x}{:02x}{:02x} bot={:02x}{:02x}{:02x}{:02x} {}", gba[0], gba[1],
                    gba[2], gba[3], word[0], word[1], word[2], word[3],
                    replaced ? "sent" : "kept"));
  }
  if (!options.empty())
    XDBattleRecorder::AddOptions(options);
}

u16 GetButtons(Core::System& system, int device, bool link_ready)
{
  // Emerald only answers the link from its boot screen, and A walks straight past that.
  if (!link_ready)
    return 0;
  const u64 milliseconds =
      system.GetCoreTiming().GetTicks() / (system.GetSystemTimers().GetTicksPerSecond() / 1000);
  std::lock_guard lock(s_mutex);
  Seat* const seat = SeatOf(device);
  if (!seat)
    return 0;
  using XDNetplay::Bot::Key;
  switch (seat->session->Tap(milliseconds))
  {
  case Key::A:
    return PAD_BUTTON_A;
  case Key::B:
    return PAD_BUTTON_B;
  case Key::Up:
    return PAD_BUTTON_UP;
  case Key::Down:
    return PAD_BUTTON_DOWN;
  case Key::Left:
    return PAD_BUTTON_LEFT;
  case Key::Right:
    return PAD_BUTTON_RIGHT;
  case Key::Start:
    return PAD_BUTTON_START;
  case Key::None:
    break;
  }
  return 0;
}

namespace
{
// By National Dex number, as the bot knows them.
std::string MonName(const XDNetplay::Bot::Mon& mon)
{
  static const std::map<int, std::string> NAMES = [] {
    std::map<int, std::string> out;
    for (int id = 1; id < static_cast<int>(std::size(GBADetectLog::GEN3_SPECIES_IDS)); ++id)
    {
      if (const int dex = XDNetplay::Bot::DexNumber(id); dex != 0)
        out.try_emplace(dex, GBADetectLog::GEN3_SPECIES_IDS[id]);
    }
    return out;
  }();
  const auto it = NAMES.find(mon.species);
  if (it == NAMES.end() || it->second.empty())
    return fmt::format("Pokemon {}", mon.species);
  std::string name = it->second;
  name[0] = Common::ToUpper(name[0]);
  return name;
}

std::string MoveName(int id)
{
  return id > 0 && id < static_cast<int>(std::size(GBADetectLog::GEN3_MOVE_NAMES)) ?
             std::string(GBADetectLog::GEN3_MOVE_NAMES[id]) :
             fmt::format("move {}", id);
}

const XDNetplay::Bot::Mon* ActiveMon(const XDNetplay::Bot::Side& side, int slot)
{
  const int index = slot >= 0 && slot < 2 ? side.active[slot] : -1;
  return index >= 0 && index < static_cast<int>(side.mons.size()) ? &side.mons[index] : nullptr;
}

std::string DescribeField(const XDNetplay::Bot::Side& side)
{
  std::string out;
  for (const int slot : {0, 1})
  {
    if (const auto* const mon = ActiveMon(side, slot))
    {
      // Whoever still stands has at least 1%.
      const float percent = 100 * mon->hp / std::max(1.0f, mon->max_hp);
      out += fmt::format("{}{} {:.0f}%", out.empty() ? "" : ", ", MonName(*mon),
                         mon->hp > 0 ? std::max(1.0f, percent) : 0.0f);
    }
  }
  return out.empty() ? "nobody" : out;
}

std::string DescribeActions(const XDNetplay::Bot::State& state,
                            const XDNetplay::Bot::Actions& actions)
{
  using XDNetplay::Bot::Action;
  const XDNetplay::Bot::Side& own = state.sides[0];
  std::string out;
  for (const int slot : {0, 1})
  {
    const Action& action = actions[slot];
    const auto* const mon = ActiveMon(own, slot);
    std::string text;
    if (action.kind == Action::Kind::Switch && action.to >= 0 &&
        action.to < static_cast<int>(own.mons.size()))
    {
      const std::string next = MonName(own.mons[action.to]);
      text = mon ? fmt::format("{} leaves for {}", MonName(*mon), next) : next + " comes in";
    }
    else if (action.kind == Action::Kind::Move && mon && action.move >= 0 &&
             action.move < static_cast<int>(mon->moves.size()))
    {
      const int move = mon->moves[action.move].id;
      text = fmt::format("{}: {}", MonName(*mon), MoveName(move));
      const auto* const foe = ActiveMon(state.sides[1], action.target);
      if (XDNetplay::Bot::TakesTarget(move) && foe)
        text += " on " + MonName(*foe);
    }
    if (!text.empty())
      out += (out.empty() ? "" : "; ") + text;
  }
  return out.empty() ? "nothing" : out;
}

bool IsSame(const XDNetplay::Bot::Actions& a, const XDNetplay::Bot::Actions& b)
{
  return std::ranges::equal(a, b, [](const auto& x, const auto& y) {
    return x.kind == y.kind && x.move == y.move && x.target == y.target && x.to == y.to;
  });
}
}  // namespace

std::string DescribeThought(const XDNetplay::Bot::Thought& thought, const std::string& name,
                            bool taken)
{
  constexpr size_t SHOWN = 5;
  std::string out = fmt::format(
      "Turn {}, {}{}: {} against {}\n", thought.turn, name,
      thought.replacing ? " (replacement)" : "",
      DescribeField(thought.state.sides[0]), DescribeField(thought.state.sides[1]));
  bool chosen_found = false;
  for (size_t i = 0; i < thought.lines.size(); ++i)
  {
    const XDNetplay::Bot::Line& line = thought.lines[i];
    const bool chosen = !chosen_found && IsSame(line.actions, thought.chosen);
    chosen_found = chosen_found || chosen;
    if (i < SHOWN || chosen)
    {
      out += fmt::format("  {} {:2}. {:+.3f}  {:3.0f}%  {}\n", chosen ? '>' : ' ', i + 1,
                         line.score, 100 * line.people,
                         DescribeActions(thought.state, line.actions));
    }
  }
  if (!chosen_found)
    out += fmt::format("  >  {}\n", DescribeActions(thought.state, thought.chosen));
  if (!taken)
    out += "  The GBA's own choice was played instead.\n";
  return out + '\n';
}
}  // namespace XDPracticeMode
