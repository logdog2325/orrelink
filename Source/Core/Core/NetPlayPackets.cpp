// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "Core/NetPlayPackets.h"

#include <algorithm>
#include <bit>
#include <type_traits>

#include <SFML/Network/Packet.hpp>

#include "Common/SFMLHelper.h"
#include "Common/Version.h"
#include "Core/HW/EXI/EXI.h"
#include "Core/HW/EXI/EXI_Device.h"
#include "Core/PowerPC/PowerPC.h"
#include "DiscIO/Enums.h"
#include "InputCommon/GCPadStatus.h"
#include "UICommon/XDNetplay/Version.h"

namespace NetPlay
{
namespace
{
// sf::Packet sends integers and string lengths in network byte order but copies floats as they lie
// in host memory. Floats therefore travel as their u32 bit pattern.
struct FieldWriter
{
  sf::Packet& packet;

  template <typename T>
  void operator()(const T& value) const
  {
    static_assert(!std::is_same_v<T, double> && !std::is_same_v<T, long double>);
    if constexpr (std::is_same_v<T, float>)
      packet << std::bit_cast<u32>(value);
    else
      packet << value;
  }
};

struct FieldReader
{
  sf::Packet& packet;

  template <typename T>
  void operator()(T& value) const
  {
    static_assert(!std::is_same_v<T, double> && !std::is_same_v<T, long double>);
    if constexpr (std::is_same_v<T, float>)
    {
      u32 bits = 0;
      packet >> bits;
      value = std::bit_cast<float>(bits);
    }
    else if constexpr (std::is_same_v<T, u64>)
    {
      value = Common::PacketReadU64(packet);
    }
    else
    {
      packet >> value;
    }
  }
};

// FNV-1a step over one byte.
u32 MixByte(u32 h, u32 b)
{
  return (h ^ (b & 0xFF)) * 16777619u;
}

template <typename Fields, typename Request>
void VisitConnectRequest(const Fields& f, Request& r)
{
  f(r.compat_id);  // must stay first: it is what every other build compares
  f(r.revision);
  f(r.player_name);
  f(r.arch);
  f(r.app_version);
  f(r.git_revision);
}

template <typename Fields, typename Info, typename Settings>
void VisitStartGame(const Fields& f, Info& info, Settings& s)
{
  f(info.current_game);
  f(s.cpu_thread);
  f(s.cpu_core);
  f(s.enable_cheats);
  f(s.enable_hardcore);
  f(s.selected_language);
  f(s.override_region_settings);
  f(s.dsp_enable_jit);
  f(s.dsp_hle);
  f(s.ram_override_enable);
  f(s.mem1_size);
  f(s.mem2_size);
  f(s.fallback_region);
  f(s.allow_sd_writes);
  f(s.oc_enable);
  f(s.oc_factor);
  f(s.vi_oc_enable);
  f(s.vi_oc_factor);

  for (auto slot : ExpansionInterface::SLOTS)
    f(s.exi_device[slot]);

  f(s.memcard_size_override);

  for (auto& value : s.sysconf_settings)
    f(value);

  f(s.efb_access_enable);
  f(s.bbox_enable);
  f(s.force_progressive);
  f(s.efb_to_texture_enable);
  f(s.xfb_to_texture_enable);
  f(s.disable_copy_to_vram);
  f(s.immediate_xfb_enable);
  f(s.efb_emulate_format_changes);
  f(s.safe_texture_cache_color_samples);
  f(s.perf_queries_enable);
  f(s.float_exceptions);
  f(s.divide_by_zero_exceptions);
  f(s.fprf);
  f(s.accurate_nans);
  f(s.accurate_fmadds);
  f(s.disable_icache);
  f(s.sync_on_skip_idle);
  f(s.sync_gpu);
  f(s.sync_gpu_max_distance);
  f(s.sync_gpu_min_distance);
  f(s.sync_gpu_overclock);
  f(s.jit_follow_branch);
  f(s.fast_disc_speed);
  f(s.mmu);
  f(s.fastmem);
  f(s.skip_ipl);
  f(s.load_ipl_dump);
  f(s.vertex_rounding);
  f(s.internal_resolution);
  f(s.efb_scaled_copy);
  f(s.fast_depth_calc);
  f(s.enable_pixel_lighting);
  f(s.widescreen_hack);
  f(s.force_texture_filtering);
  f(s.max_anisotropy);
  f(s.force_true_color);
  f(s.disable_copy_filter);
  f(s.disable_fog);
  f(s.arbitrary_mipmap_detection);
  f(s.arbitrary_mipmap_detection_threshold);
  f(s.enable_gpu_texture_decoding);
  f(s.defer_efb_copies);
  f(s.efb_access_tile_size);
  f(s.efb_access_defer_invalidation);
  f(s.savedata_load);
  f(s.savedata_write);
  f(s.savedata_sync_all_wii);
  f(s.strict_settings_sync);
  f(info.initial_rtc);
  f(s.save_data_region);
  f(s.sync_codes);

  f(s.golf_mode);
  f(s.use_fma);
  f(s.hide_remote_gbas);

  using SramByte = std::conditional_t<std::is_const_v<Settings>, const u8, u8>;
  auto* const sram = reinterpret_cast<SramByte*>(&s.sram);
  for (size_t i = 0; i < sizeof(s.sram); ++i)
    f(sram[i]);

  // OrreLink v1.5.11.
  f(s.xd_deterministic_clock);
  f(s.xd_clock_salt);
  f(s.xd_rng_seed);
  // XD multi battles.
  f(s.xd_multi_p1);
  f(s.xd_boot_copies);
}
}  // namespace

ConnectRequest LocalConnectRequest(const std::string& player_name)
{
  // The Revision column in every room UI then reads e.g. "... Mac arm64" / "... Win x86_64" with
  // no UI change; the separate arch field is what the host's cross-architecture policy uses
  // (NetPlayServer::SetupNetSettings).
  return {.compat_id = COMPAT_ID,
          .revision = Common::GetNetplayDolphinVer() + " " + LocalCpuArch(),
          .player_name = player_name,
          .arch = LocalCpuArch(),
          .app_version = XDNetplay::VERSION,
          .git_revision = Common::GetScmRevGitStr()};
}

void WriteConnectRequest(sf::Packet& packet, const ConnectRequest& request)
{
  VisitConnectRequest(FieldWriter{packet}, request);
}

ConnectRequest ReadConnectRequest(sf::Packet& packet)
{
  ConnectRequest request;
  VisitConnectRequest(FieldReader{packet}, request);
  return request;
}

void WriteStartGame(sf::Packet& packet, const StartGameInfo& info, const NetSettings& settings)
{
  packet << MessageID::StartGame;
  VisitStartGame(FieldWriter{packet}, info, settings);
}

void ReadStartGame(sf::Packet& packet, StartGameInfo& info, NetSettings& settings)
{
  VisitStartGame(FieldReader{packet}, info, settings);
}

PowerPC::CPUCore LocalCoreFor(PowerPC::CPUCore host_core, bool xd_clock)
{
  const auto available = PowerPC::AvailableCPUCores();
  if (std::ranges::find(available, host_core) != available.end())
    return host_core;
  return xd_clock ? PowerPC::DefaultCPUCore() : PowerPC::CPUCore::CachedInterpreter;
}

// One popped pad entry, field by field in a fixed order (no type punning), exactly the fields
// AddPadStateToPacket sends: a GBA pad's analog fields never travel, so they differ between the
// owner's copy and everyone else's and must not count.
u32 MixPadEntry(u32 h, int pad_nb, const GCPadStatus& pad, bool gba)
{
  if (h == 0)
    h = 2166136261u;
  h = MixByte(h, static_cast<u32>(pad_nb));
  h = MixByte(h, pad.button);
  h = MixByte(h, static_cast<u32>(pad.button) >> 8);
  if (!gba)
  {
    for (const u32 v : {static_cast<u32>(pad.analogA), static_cast<u32>(pad.analogB),
                        static_cast<u32>(pad.stickX), static_cast<u32>(pad.stickY),
                        static_cast<u32>(pad.substickX), static_cast<u32>(pad.substickY),
                        static_cast<u32>(pad.triggerLeft), static_cast<u32>(pad.triggerRight),
                        static_cast<u32>(pad.isConnected ? 1 : 0)})
    {
      h = MixByte(h, v);
    }
  }
  return h;
}
}  // namespace NetPlay
