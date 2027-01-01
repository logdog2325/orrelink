// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "Core/XDPractice/PracticeMode.h"

#include <array>
#include <atomic>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <utility>

#include <fmt/format.h>

#include "Common/Thread.h"
#include "Core/ConfigManager.h"
#include "Core/CoreTiming.h"
#include "Core/HW/GBADetectLog.h"
#include "Core/HW/Memmap.h"
#include "Core/HW/SystemTimers.h"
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
std::string s_save_path;
std::unique_ptr<XDNetplay::Bot::Session> s_session;
std::future<void> s_thinking;

void WaitForThought()
{
  if (s_thinking.valid())
    s_thinking.get();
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
         u32 seed)
{
  std::lock_guard lock(s_mutex);
  WaitForThought();
  s_session = std::make_unique<XDNetplay::Bot::Session>(std::move(team), std::move(foes), seed);
  s_save_path = std::move(save_path);
  s_armed = true;
}

void Disarm()
{
  std::lock_guard lock(s_mutex);
  s_armed = false;
  WaitForThought();
  s_session.reset();
  s_save_path.clear();
}

bool IsArmed()
{
  return s_armed.load(std::memory_order_relaxed);
}

bool IsBot(int device)
{
  return device == BOT_DEVICE && s_armed.load(std::memory_order_relaxed) &&
         !NetPlay::IsNetPlayRunning();
}

std::string GetSavePath()
{
  std::lock_guard lock(s_mutex);
  return s_save_path;
}

void OnField(Core::System& system)
{
  if (!IsBot(BOT_DEVICE) || !IsXd(system))
    return;
  std::lock_guard lock(s_mutex);
  if (!s_session)
    return;
  s_session->Field(Reader(system.GetMemory()));
}

void OnLinkWrite(Core::System& system, const u8* word)
{
  if (!IsBot(BOT_DEVICE) || !IsXd(system))
    return;
  std::lock_guard lock(s_mutex);
  if (!s_session)
    return;
  // Think() reads the question that the next words would replace.
  const bool starts_question = word[0] == 0 && word[1] == 0 && word[2] == 0 && word[3] == 0x66;
  if (starts_question)
    WaitForThought();
  const bool asked = s_session->Word(word, Reader(system.GetMemory()));
  if (!asked)
    return;
  WaitForThought();
  // The GBA takes a second or more to answer, so the game does not wait for this.
  s_thinking = std::async(std::launch::async, [session = s_session.get()] {
    Common::SetCurrentThreadName("Practice bot");
    session->Think();
  });
}

void OnLinkRead(Core::System& system, u8* word)
{
  if (!IsBot(BOT_DEVICE))
    return;
  if (word[0] == 0xAA)
    return;  // the buttons it holds
  std::lock_guard lock(s_mutex);
  if (!s_session || !s_session->IsAsked())
    return;
  if (XDNetplay::Bot::IsChoice(word))
    WaitForThought();
  const std::array<u8, 4> gba{word[0], word[1], word[2], word[3]};
  const bool replaced = s_session->Answer(word);
  if (!replaced && !XDNetplay::Bot::IsChoice(word))
    return;
  GBADetectLog::LogEvent(
      BOT_DEVICE, system.GetCoreTiming().GetTicks(), "practice-answer",
      fmt::format("gba={:02x}{:02x}{:02x}{:02x} bot={:02x}{:02x}{:02x}{:02x} {}", gba[0], gba[1],
                  gba[2], gba[3], word[0], word[1], word[2], word[3],
                  replaced ? "sent" : "kept"));
}

u16 GetButtons(Core::System& system, bool link_ready)
{
  // Emerald only answers the link from its boot screen, and A walks straight past that.
  if (!link_ready)
    return 0;
  const u64 milliseconds =
      system.GetCoreTiming().GetTicks() / (system.GetSystemTimers().GetTicksPerSecond() / 1000);
  std::lock_guard lock(s_mutex);
  if (!s_session)
    return 0;
  using XDNetplay::Bot::Key;
  switch (s_session->Tap(milliseconds))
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
  case Key::None:
    break;
  }
  return 0;
}
}  // namespace XDPracticeMode
