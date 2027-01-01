// Copyright 2021 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <atomic>

#ifdef HAS_LIBMGBA

#include <array>
#include <ctime>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <mgba/core/core.h>
#include <mgba/core/interface.h>
#if !defined(_WIN32)
#define USE_PTHREADS  // Required for Mutex/Condition in mCoreSync.
#endif
#include <mgba/core/sync.h>
#undef USE_PTHREADS
#include <mgba/gba/interface.h>

#include "Common/CommonTypes.h"
#include "Common/WorkQueueThread.h"

class GBAHostInterface;
class Mixer;
class PointerWrap;

namespace Core
{
class System;
}

namespace HW::GBA
{

class Core;

struct SIODriver : GBASIODriver
{
  Core* core;
};

struct AVStream : mAVStream
{
  Core* core;
  Mixer* mixer;
};

// The real-time clock of a netplay GBA. Every machine starts it from the host's start time and
// advances it with the GBA's own frames, so all of them read the same date and time. mGBA's default
// is the machine's wall clock, in its own time zone.
struct NetPlayRTC : mRTCSource
{
  mCore* core;
  u64 start;  // NetPlayRTCStart
};
// `host_time`: seconds since 1970 of the host's local time (StartGameInfo::initial_rtc). The GBA
// clock starts at noon of that date: mGBA turns a time_t into a date with localtime(), and an hour
// that a time zone skips at a daylight saving change, always at night, has no time_t there.
u64 NetPlayRTCStart(u64 host_time);
// The time_t that localtime() shows as this date and time on this machine, whatever its time zone.
time_t LocalTimeShowing(u64 civil_seconds);

struct CoreInfo
{
  int device_number;
  bool is_gba;
  bool has_rom;
  bool has_ereader;
  u32 width;
  u32 height;
  std::string game_title;
};

class Core final
{
public:
  explicit Core(::Core::System& system, int device_number);
  Core(const Core&) = delete;
  Core(Core&&) = delete;
  Core& operator=(const Core&) = delete;
  Core& operator=(Core&&) = delete;
  ~Core();

  bool Start(u64 gc_ticks);
  void Stop();
  void Reset();
  // Queue a reset to run on the core's own event thread, so the caller (the
  // CPU thread) never blocks on Flush() while the event thread may be stuck
  // in a synchronous host frame callback.
  void RequestReset(u64 gc_ticks);
  bool IsStarted() const;
  bool IsLinkEnabled() const { return m_link_enabled.load(std::memory_order_relaxed); }
  // JOYSTAT as sampled on the event thread right after the last joybus command
  // (gba_detect.log's jsa= field). Diagnostic only.
  u8 GetJoyStatAfterCommand() const { return m_joystat_after_cmd.load(std::memory_order_relaxed); }
  CoreInfo GetCoreInfo() const;

  // Host-side audio gate: while true this core's samples are dropped before
  // they reach the mixer. Starts muted so the boot jingle stays silent through
  // the auto-reset churn; the SI device unmutes once the joybus link is
  // established (and keeps remote players' GBAs muted under netplay).
  void SetLinkAudioMuted(bool muted) { m_link_audio_muted = muted; }
  bool IsLinkAudioMuted() const { return m_link_audio_muted; }

  void SetHost(std::weak_ptr<GBAHostInterface> host);
  void SetForceDisconnect(bool force_disconnect);
  void EReaderQueueCard(std::string_view card_path);

  void SyncJoybus(u64 gc_ticks, u16 keys);
  void SendJoybusCommand(u64 gc_ticks, int transfer_time, u8* buffer, u16 keys);
  int GetJoybusResponse(u8* data_out);

  // Wait for requested GBA emulation to complete.
  void Flush();

  mCore* GetCore() { return m_core; }

  mAudioBuffer* GetAudioBuffer() { return m_core->getAudioBuffer(m_core); }
  std::span<const u32> GetVideoBuffer() const { return m_video_buffer; }

  mPlatform GetPlatform() const { return m_core->platform(m_core); }
  u32 GetAudioSampleRate() const { return m_core->audioSampleRate(m_core); }

  void ImportState(std::string_view state_path);
  void ExportState(std::string_view state_path);
  void ImportSave(std::string_view save_path);
  void ExportSave(std::string_view save_path);
  void DoState(PointerWrap& p);

  static bool GetRomInfo(const char* rom_path, std::array<u8, 20>& hash, std::string& title);
  static std::string GetSavePath(std::string_view rom_path, int device_number);

private:
  void RunUntil(u64 gc_ticks);
  void RunFor(u64 gc_ticks);

  enum class SyncEventType : u8
  {
    TimeSync,
    RunCommand,
    RequestReset,
  };
  struct SyncEvent
  {
    SyncEventType event_type{};
    u16 keys{};
    u64 run_until_ticks{};
  };
  void PushEvent(SyncEvent event);
  void HandleEvent(SyncEvent event);
  // I1: sample the GBA's JOY registers on the event thread and log SEND-bit
  // transitions (gba_detect.log). after_command attributes a falling edge to
  // the joybus command that just ran. Never blocks: log lines are unflushed.
  void DiagJoyTap(bool after_command);

  bool LoadBIOS(const char* bios_path);
  bool LoadSave(const char* save_path);

  void SetSIODriver();
  void SetVideoBuffer();
  void SetAudioBufferSize();
  void AddCallbacks();
  void SetAVStream();
  void SetNetPlayRTC();
  void SetupEvent();

  const int m_device_number;

  bool m_started = false;
  std::string m_rom_path;
  std::string m_save_path;
  std::array<u8, 20> m_rom_hash{};
  std::string m_game_title;

  mCore* m_core{};
  mCoreSync m_core_sync{};
  mTimingEvent m_event{};
  bool m_waiting_for_event = false;
  SIODriver m_sio_driver{};
  AVStream m_stream{};
  NetPlayRTC m_netplay_rtc{};
  std::vector<u32> m_video_buffer;

  u64 m_last_gc_ticks = 0;
  u64 m_gc_ticks_remainder = 0;
  u16 m_keys = 0;
  // Written by the GBA event thread on every RCNT mode change, read by the CPU
  // thread in the SI device. Emerald toggles JOYBUS off/on two instructions
  // apart, so this flips constantly during a handshake.
  std::atomic_bool m_link_enabled{false};
  // gba_detect.log JOY-register tap (I1). m_joystat_after_cmd is written on the
  // event thread after each joybus command and read by the SI thread when it
  // logs the response line; the rest are event-thread-only. Pure observation.
  std::atomic<u8> m_joystat_after_cmd{0};
  u8 m_diag_prev_joystat = 0;
  u64 m_diag_last_joy_line_ticks = 0;
  bool m_force_disconnect = false;

  std::weak_ptr<GBAHostInterface> m_host;

  // Set by the GC thread before issuing a SyncEventType::RunCommand.
  int m_joybus_command_transfer_time{};
  GBASIOJOYCommand m_joybus_command{};

  // Commands are synchronous. This buffer is used for the command and the response.
  std::array<u8, 5> m_joybus_buffer{};  // State saved.

  // Set by the GBA thread after filling in the above buffer.
  u8 m_response_size{};  // State saved.
  std::atomic_bool m_command_pending{};

  // Host-side only (audio), not part of saved state.
  std::atomic_bool m_link_audio_muted{true};

  // The entire threaded GBA runs within events pushed to this queue.
  Common::WorkQueueThreadSP<SyncEvent> m_event_thread;

  ::Core::System& m_system;
};

}  // namespace HW::GBA

#endif  // HAS_LIBMGBA
