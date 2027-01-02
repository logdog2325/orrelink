// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// Pins what two builds with the same NetPlay::COMPAT_ID must agree on. See NetPlayCompat/README.md.

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <SFML/Network/Packet.hpp>
#include <enet/enet.h>
#include <fmt/format.h>

#include "Common/CommonTypes.h"
#include "Common/Config/Config.h"
#include "Common/ENet.h"
#include "Common/FileUtil.h"
#include "Common/IOFile.h"
#include "Common/SFMLHelper.h"
#include "Common/Version.h"
#include "Core/Boot/Boot.h"
#include "Core/Config/GraphicsSettings.h"
#include "Core/Config/MainSettings.h"
#include "Core/Config/NetplaySettings.h"
#include "Core/ConfigManager.h"
#include "Core/HLE/HLE_XD.h"
#include "Core/HW/GBACore.h"
#include "Core/HW/Memmap.h"
#include "Core/NetPlayClient.h"
#include "Core/NetPlayPackets.h"
#include "Core/NetPlayServer.h"
#include "Core/PatchEngine.h"
#include "Core/PowerPC/PowerPC.h"
#include "DiscIO/Enums.h"
#include "InputCommon/GCPadStatus.h"
#include "UICommon/GameFile.h"
#include "UICommon/UICommon.h"
#include "UICommon/XDNetplay/Gen3Data.h"
#include "UICommon/XDNetplay/Gen3Mon.h"
#include "UICommon/XDNetplay/Gen3Save.h"
#include "UICommon/XDNetplay/MonFactory.h"
#include "UICommon/XDNetplay/PartyBundle.h"
#include "UICommon/XDNetplay/ShowdownParser.h"
#include "UICommon/XDNetplay/TeamInjector.h"

namespace
{
using namespace XDNetplay;

// -- reference files ---------------------------------------------------------

std::string ReferenceDir()
{
  if (const char* dir = std::getenv("ORRELINK_COMPAT_DIR"))
    return std::string(dir) + "/";
#ifdef NETPLAY_COMPAT_DIR
  return NETPLAY_COMPAT_DIR "/";
#else
  return (std::filesystem::path(__FILE__).parent_path() / "NetPlayCompat").string() + "/";
#endif
}

std::string ReadReference(const std::string& name)
{
  std::string data;
  EXPECT_TRUE(File::ReadFileToString(ReferenceDir() + name, data)) << name;
  return data;
}

std::string AsString(const std::vector<u8>& v)
{
  return {reinterpret_cast<const char*>(v.data()), v.size()};
}

std::string AsString(const sf::Packet& p)
{
  return {static_cast<const char*>(p.getData()), p.getDataSize()};
}

// Text files must not depend on how git checks out line endings.
std::string WithoutCr(std::string s)
{
  std::erase(s, '\r');
  return s;
}

void CheckReference(const std::string& name, const std::string& actual, bool text = false)
{
  if (std::getenv("ORRELINK_COMPAT_WRITE"))
  {
    File::IOFile(ReferenceDir() + name, "wb").WriteBytes(actual.data(), actual.size());
    return;
  }
  const std::string expected = text ? WithoutCr(ReadReference(name)) : ReadReference(name);
  ASSERT_EQ(expected.size(), actual.size()) << name;
  for (size_t i = 0; i < actual.size(); ++i)
  {
    ASSERT_EQ(static_cast<u8>(expected[i]), static_cast<u8>(actual[i]))
        << name << " differs at byte " << i;
  }
}

// -- fixed inputs ------------------------------------------------------------

NetPlay::ConnectRequest ReferenceConnect()
{
  return {.compat_id = NetPlay::COMPAT_ID,
          .revision = "0000-000 Test ppc",
          .player_name = "Pok\xC3\xA9 One",
          .arch = "ppc",
          .app_version = "0.0.0",
          .git_revision = "0123456789abcdef0123456789abcdef01234567"};
}

constexpr NetPlay::StartGameInfo REFERENCE_INFO{.current_game = 0x01020304,
                                                .initial_rtc = 0x0000000165432100};

// Every field that travels holds a value it cannot have by accident.
NetPlay::NetSettings ReferenceSettings()
{
  NetPlay::NetSettings s;
  u32 n = 0;
  const auto flag = [&n] { return (++n % 3) != 0; };
  const auto number = [&n] { return static_cast<int>(0x01000000 + 0x010203 * ++n); };
  s.cpu_thread = flag();
  s.cpu_core = PowerPC::CPUCore::JITPPC;
  s.enable_cheats = flag();
  s.enable_hardcore = flag();
  s.selected_language = number();
  s.override_region_settings = flag();
  s.dsp_hle = flag();
  s.dsp_enable_jit = flag();
  s.ram_override_enable = flag();
  s.mem1_size = 0x01800000;
  s.mem2_size = 0x04000000;
  s.fallback_region = DiscIO::Region::PAL;
  s.allow_sd_writes = flag();
  s.oc_enable = flag();
  s.oc_factor = 1.25f;
  s.vi_oc_enable = flag();
  s.vi_oc_factor = 0.3f;
  s.exi_device.fill(ExpansionInterface::EXIDeviceType::MemoryCardFolder);
  s.exi_device[ExpansionInterface::Slot::SP1] = ExpansionInterface::EXIDeviceType::None;
  s.memcard_size_override = -1;
  for (u32& value : s.sysconf_settings)
    value = static_cast<u32>(number());
  s.efb_access_enable = flag();
  s.bbox_enable = flag();
  s.force_progressive = flag();
  s.efb_to_texture_enable = flag();
  s.xfb_to_texture_enable = flag();
  s.disable_copy_to_vram = flag();
  s.immediate_xfb_enable = flag();
  s.efb_emulate_format_changes = flag();
  s.safe_texture_cache_color_samples = number();
  s.perf_queries_enable = flag();
  s.float_exceptions = flag();
  s.divide_by_zero_exceptions = flag();
  s.fprf = flag();
  s.accurate_nans = flag();
  s.accurate_fmadds = flag();
  s.disable_icache = flag();
  s.sync_on_skip_idle = flag();
  s.sync_gpu = flag();
  s.sync_gpu_max_distance = number();
  s.sync_gpu_min_distance = -number();
  s.sync_gpu_overclock = 1.0f;
  s.jit_follow_branch = flag();
  s.fast_disc_speed = flag();
  s.mmu = flag();
  s.fastmem = flag();
  s.skip_ipl = flag();
  s.load_ipl_dump = flag();
  s.vertex_rounding = flag();
  s.internal_resolution = number();
  s.efb_scaled_copy = flag();
  s.fast_depth_calc = flag();
  s.enable_pixel_lighting = flag();
  s.widescreen_hack = flag();
  s.force_texture_filtering = TextureFilteringMode::Linear;
  s.max_anisotropy = AnisotropicFilteringMode::Force4x;
  s.force_true_color = flag();
  s.disable_copy_filter = flag();
  s.disable_fog = flag();
  s.arbitrary_mipmap_detection = flag();
  s.arbitrary_mipmap_detection_threshold = 14.0f;
  s.enable_gpu_texture_decoding = flag();
  s.defer_efb_copies = flag();
  s.efb_access_tile_size = number();
  s.efb_access_defer_invalidation = flag();
  s.savedata_load = true;
  s.savedata_write = flag();
  s.savedata_sync_all_wii = flag();
  s.strict_settings_sync = flag();
  s.sync_codes = flag();
  s.save_data_region = "USA";
  s.golf_mode = flag();
  s.use_fma = flag();
  s.hide_remote_gbas = flag();
  s.xd_deterministic_clock = true;
  s.xd_clock_salt = 0x89ABCDEF;
  s.xd_rng_seed = 0x76543210;
  s.xd_multi_p1 = false;
  s.xd_boot_copies = true;
  for (size_t i = 0; i < sizeof(s.sram); ++i)
    s.sram[i] = static_cast<u8>(i * 7 + 1);
  return s;
}

// An Emerald save with made-up contents: a byte pattern in the PC boxes, zeros elsewhere.
std::vector<u8> ReferenceTemplate()
{
  constexpr size_t SECTION = EmeraldSave::SECTION_SIZE;
  std::vector<u8> raw(0x20000, 0);
  for (u32 block = 0; block < 2; ++block)
  {
    for (u32 id = 0; id < EmeraldSave::SECTIONS_PER_BLOCK; ++id)
    {
      // Rotated like the game does, so the reader has to go by section id.
      const u32 slot = (id + 3 + block) % EmeraldSave::SECTIONS_PER_BLOCK;
      const size_t base = (block * EmeraldSave::SECTIONS_PER_BLOCK + slot) * SECTION;
      const u32 length = EmeraldSave::EMERALD_SECTION_DATA_LENGTHS[id];
      if (id == 0)
      {
        for (size_t i = 0; i < EmeraldSave::TRAINER_NAME_FIELD_SIZE; ++i)
          raw[base + i] = i < 4 ? static_cast<u8>(0xBB + i) : 0xFF;  // "ABCD"
        Gen3Bytes::WriteU32(raw.data(), base + EmeraldSave::TRAINER_ID_OFFSET, 0x3039D431);
        Gen3Bytes::WriteU32(raw.data(), base + EmeraldSave::GAME_CODE_OFFSET, 0x5A5A1234);
      }
      else if (id >= 5)
      {
        for (u32 i = 0; i < length; ++i)
          raw[base + i] = static_cast<u8>(i * 31 + id);
      }
      const size_t footer = base + EmeraldSave::SECTION_FOOTER_OFFSET;
      Gen3Bytes::WriteU16(raw.data(), footer, id);
      Gen3Bytes::WriteU16(raw.data(), footer + 2,
                          EmeraldSave::SectionChecksum(raw.data(), base, length));
      Gen3Bytes::WriteU32(raw.data(), footer + 4, EmeraldSave::SAVE_SIGNATURE);
      Gen3Bytes::WriteU32(raw.data(), footer + 8, 7 + block);
    }
  }
  return raw;
}

// A MEM1 image that reads as Pokemon XD in a battle. Every byte is a made-up pattern except the
// disc id and the battle context cell.
std::vector<u8> ReferenceMem1(u32 context_cell)
{
  std::vector<u8> mem(Memory::MEM1_SIZE_RETAIL);
  u32 x = 0x12345678;
  for (u8& byte : mem)
  {
    x = x * 1664525 + 1013904223;
    byte = static_cast<u8>(x >> 24);
  }
  std::memcpy(mem.data(), "GXXE01", 6);
  for (int i = 0; i < 4; ++i)
    mem[0x4AF528 + i] = static_cast<u8>(context_cell >> (24 - 8 * i));
  return mem;
}

std::optional<Gen3Data> LoadGen3Data()
{
  std::string json;
  if (!File::ReadFileToString(ReferenceDir() + "gen3data.json", json))
    File::ReadFileToString(ReferenceDir() + "../../../../Data/Sys/XDNetplay/gen3data.json", json);
  return Gen3Data::FromJson(json);
}

std::string DigestLine(const char* name, const HLE_XD::XdDigest& d)
{
  return fmt::format("{} seed={:08x} jb={:08x} flags={:08x} ctx={:08x} crcA={:08x} crcB={:08x} "
                     "crcC={:08x} hash={:08x}\n",
                     name, d.seed, d.jb, d.flags, d.ctx, d.crc_a, d.crc_b, d.crc_c,
                     HLE_XD::XdDigestHash(d));
}
}  // namespace

// -- messages ----------------------------------------------------------------

TEST(NetPlayCompat, ConnectBytes)
{
  sf::Packet packet;
  NetPlay::WriteConnectRequest(packet, ReferenceConnect());
  CheckReference("connect.bin", AsString(packet));

  const NetPlay::ConnectRequest read = NetPlay::ReadConnectRequest(packet);
  EXPECT_EQ(NetPlay::COMPAT_ID, read.compat_id);
  EXPECT_EQ(ReferenceConnect().player_name, read.player_name);
  EXPECT_EQ("ppc", read.arch);
  EXPECT_EQ(ReferenceConnect().git_revision, read.git_revision);
}

TEST(NetPlayCompat, ConnectAgainstOldReleases)
{
  // 1.8.4 and older send hash, revision, name, arch.
  const std::string hash = "1bb084964ece2a224d97a90cdf928fe8a975d672";
  sf::Packet old_client;
  old_client << hash << std::string("2512-1 Mac arm64") << std::string("Old")
             << std::string("arm64");
  EXPECT_NE(NetPlay::COMPAT_ID, NetPlay::ReadConnectRequest(old_client).compat_id);

  // An old host reads one string and compares it with its own hash.
  sf::Packet new_client;
  NetPlay::WriteConnectRequest(new_client, NetPlay::LocalConnectRequest("New"));
  std::string first;
  new_client >> first;
  EXPECT_EQ(NetPlay::COMPAT_ID, first);
  EXPECT_NE(40u, first.size());
}

TEST(NetPlayCompat, StartGameBytes)
{
  const NetPlay::NetSettings settings = ReferenceSettings();
  sf::Packet packet;
  NetPlay::WriteStartGame(packet, REFERENCE_INFO, settings);
  const std::string bytes = AsString(packet);
  CheckReference("startgame.bin", bytes);

  // Reading and writing again must give the same bytes: nothing is lost or reordered.
  NetPlay::MessageID id;
  packet >> id;
  EXPECT_EQ(NetPlay::MessageID::StartGame, id);
  NetPlay::StartGameInfo info;
  NetPlay::NetSettings read;
  NetPlay::ReadStartGame(packet, info, read);
  EXPECT_TRUE(static_cast<bool>(packet));
  EXPECT_TRUE(packet.endOfPacket());
  sf::Packet again;
  NetPlay::WriteStartGame(again, info, read);
  EXPECT_EQ(bytes, AsString(again));

  EXPECT_EQ(1.25f, read.oc_factor);
  EXPECT_EQ(0.3f, read.vi_oc_factor);
  EXPECT_EQ(1.0f, read.sync_gpu_overclock);
  EXPECT_EQ(14.0f, read.arbitrary_mipmap_detection_threshold);
  // 1.0f in network byte order; a float copied from a little-endian host would be 00 00 80 3f.
  EXPECT_NE(std::string::npos, bytes.find(std::string("\x3f\x80\x00\x00", 4)));
  EXPECT_EQ(std::string::npos, bytes.find(std::string("\x00\x00\x80\x3f", 4)));
}

// -- teams and saves ---------------------------------------------------------

TEST(NetPlayCompat, TeamsAndSaves)
{
  const std::string text = WithoutCr(ReadReference("team.txt"));
  const std::string payload = BuildTeamSubmissionPayload(text, "Tester", 12, true);
  CheckReference("team_payload.txt", payload, true);
  const TeamSubmission submission = ParseTeamSubmissionPayload(payload);
  // The parser leaves trimming to its callers.
  EXPECT_EQ("Tester", EmeraldSave::SanitizeTrainerName(submission.trainer_name));
  EXPECT_EQ(12, submission.model);
  EXPECT_TRUE(submission.raise_to_level_100);
  EXPECT_EQ(text, submission.showdown_text);

  const auto data = LoadGen3Data();
  ASSERT_TRUE(data);
  CheckReference("template.bin", AsString(ReferenceTemplate()));
  std::string error;
  auto save = EmeraldSave::Create(ReferenceTemplate(), &error);
  ASSERT_TRUE(save) << error;
  EXPECT_TRUE(save->VerifyAllChecksums().empty());

  std::vector<Gen3Mon> party;
  for (const ShowdownSet& set : ShowdownParser::ParseTeam(text))
  {
    const auto mon =
        MonFactory::Build(set, *data, save->GetTrainerName(), save->GetTrainerId(), &error);
    ASSERT_TRUE(mon) << error;
    party.push_back(*mon);
  }
  ASSERT_EQ(3u, party.size());
  ASSERT_TRUE(save->WriteParty(party));
  EXPECT_TRUE(save->VerifyAllChecksums().empty());
  CheckReference("party_save.bin", AsString(save->ToBytes()));

  const auto bundle = PartyBundle::Extract(*save, &error);
  ASSERT_TRUE(bundle) << error;
  CheckReference("bundle.bin", AsString(*bundle));
  const std::string bundle_payload = BuildBundleSubmissionPayload(*bundle, 12, false);
  CheckReference("bundle_payload.txt", bundle_payload, true);
  EXPECT_EQ(bundle, ParseTeamSubmissionPayload(bundle_payload).save_bundle);

  const auto built = PartyBundle::BuildSave(ReferenceTemplate(), *bundle, &error);
  ASSERT_TRUE(built) << error;
  EXPECT_TRUE(built->VerifyAllChecksums().empty());
  CheckReference("bundle_save.bin", AsString(built->ToBytes()));
}

// -- hashes ------------------------------------------------------------------

TEST(NetPlayCompat, Hashes)
{
  std::string out;
  // The context base, a trainer's active slot in the second context, and no battle.
  out += DigestLine("xd-context", HLE_XD::ComputeXdDigest(ReferenceMem1(0x804A1744)));
  out += DigestLine("xd-slot", HLE_XD::ComputeXdDigest(ReferenceMem1(0x804AAAA8)));
  out += DigestLine("xd-no-battle", HLE_XD::ComputeXdDigest(ReferenceMem1(0)));

  std::vector<u8> other = ReferenceMem1(0x804A1744);
  other[3] = 'P';
  EXPECT_FALSE(HLE_XD::ComputeXdDigest(other).is_xd);
  EXPECT_FALSE(HLE_XD::ComputeXdDigest(std::span<const u8>()).is_xd);

  GCPadStatus pad{};
  pad.button = 0x1234;
  pad.stickX = 1;
  pad.stickY = 2;
  pad.substickX = 3;
  pad.substickY = 4;
  pad.triggerLeft = 5;
  pad.triggerRight = 6;
  pad.analogA = 7;
  pad.analogB = 8;
  pad.isConnected = true;
  u32 h = NetPlay::MixPadEntry(0, 0, pad, false);
  out += fmt::format("pads gc={:08x}", h);
  h = NetPlay::MixPadEntry(h, 1, pad, true);
  h = NetPlay::MixPadEntry(h, 2, pad, true);
  out += fmt::format(" gc+gba+gba={:08x}\n", h);

  PatchEngine::Patch patch;
  patch.name = "Any name";
  patch.enabled = true;
  patch.entries.emplace_back(PatchEngine::PatchType::Patch32Bit, 0x80001234, 0x60000000);
  std::vector<PatchEngine::Patch> patches{patch};
  const auto print = PatchEngine::FingerprintPatches(patches);
  out += fmt::format("patches crc32={:08x} patches={} lines={}\n", print.crc32, print.patches,
                     print.lines);
  CheckReference("hashes.txt", out, true);

  // Names do not count, disabled patches do not count, a different write does.
  patches[0].name = "Another name";
  patches.push_back(patch);
  patches[1].enabled = false;
  EXPECT_EQ(print, PatchEngine::FingerprintPatches(patches));
  patches[0].entries[0].value ^= 1;
  EXPECT_NE(print, PatchEngine::FingerprintPatches(patches));
}

// -- rules -------------------------------------------------------------------

// One port of one machine: `writes` WRITEs in every field of [from, to).
std::vector<u32> SampledTags(HLE_XD::StateSampler& sampler, int port, u32& count, u32 from, u32 to,
                             u32 writes, bool clock = true)
{
  std::vector<u32> tags;
  for (u32 field = from; field < to; ++field)
  {
    for (u32 i = 0; i < writes; ++i)
    {
      const auto tag =
          sampler.OnWrite(port, ++count, clock ? std::optional<u32>(field) : std::nullopt);
      if (tag)
        tags.push_back(*tag);
    }
  }
  return tags;
}

TEST(NetPlayStateSampler, CountsWritesWithoutTheClock)
{
  HLE_XD::StateSampler sampler;
  u32 count = 0;
  EXPECT_EQ(SampledTags(sampler, 1, count, 0, 300, 2, false), (std::vector<u32>{256, 512}));
  // A burst is sampled too: the same core makes the same WRITEs.
  EXPECT_EQ(SampledTags(sampler, 1, count, 300, 310, 30, false), (std::vector<u32>{768}));
  EXPECT_FALSE(sampler.OnWrite(1, 0, std::nullopt));
  EXPECT_FALSE(sampler.OnWrite(-1, 256, std::nullopt));
  EXPECT_FALSE(sampler.OnWrite(4, 256, std::nullopt));
}

TEST(NetPlayStateSampler, ExtraWritesKeepTheTags)
{
  // The first Thor and Wii U battle: the same game, one machine 1 to 4 WRITEs ahead.
  HLE_XD::StateSampler a, b;
  u32 count_a = 1000, count_b = 1004;
  const auto tags = SampledTags(a, 1, count_a, 1000, 2000, 2);
  EXPECT_EQ(tags, SampledTags(b, 1, count_b, 1000, 2000, 2));
  ASSERT_EQ(tags.size(), 9u);  // windows 7 to 15
  EXPECT_EQ(tags[0], HLE_XD::StateSampler::TAG_FIELD | 1000);
  EXPECT_EQ(tags[1], HLE_XD::StateSampler::TAG_FIELD | 1024);
  EXPECT_EQ(HLE_XD::StateTagName(tags[1]), "lf1024");
  EXPECT_EQ(HLE_XD::StateTagName(35072), "35072");
  EXPECT_EQ(HLE_XD::StateTagSlot(35072), 35072u);
  EXPECT_EQ(HLE_XD::StateTagSlot(tags[1]), HLE_XD::StateTagSlot(tags[1] + 1));
  EXPECT_NE(HLE_XD::StateTagSlot(tags[1]), HLE_XD::StateTagSlot(tags[1] + 128));
}

TEST(NetPlayStateSampler, LeavesOutHandshakeAndBursts)
{
  HLE_XD::StateSampler sampler;
  u32 count_1 = 0, count_2 = 1000;
  // The handshake, then an upload of 30 WRITEs a field that ends at field 1000.
  EXPECT_TRUE(SampledTags(sampler, 1, count_1, 100, 110, 20).empty());
  EXPECT_TRUE(SampledTags(sampler, 1, count_1, 110, 1000, 30).empty());
  // The other port waits with it. Window 8 (1024) opens 25 fields after the burst and is given up.
  EXPECT_EQ(SampledTags(sampler, 2, count_2, 1000, 1200, 2),
            (std::vector<u32>{HLE_XD::StateSampler::TAG_FIELD | 1152}));
  // A new game starts the clock at 0 again.
  EXPECT_EQ(SampledTags(sampler, 2, count_2, 0, 200, 2),
            (std::vector<u32>{HLE_XD::StateSampler::TAG_FIELD | 0,
                              HLE_XD::StateSampler::TAG_FIELD | 128}));
}

TEST(NetPlayCompat, HostCoreThisBuildDoesNotHave)
{
  using PowerPC::CPUCore;
  EXPECT_EQ(6, static_cast<int>(CPUCore::JITPPC));
  const auto available = PowerPC::AvailableCPUCores();
  for (const CPUCore core : available)
  {
    EXPECT_EQ(core, NetPlay::LocalCoreFor(core, true));
    EXPECT_EQ(core, NetPlay::LocalCoreFor(core, false));
  }
  for (const CPUCore core : {CPUCore::JIT64, CPUCore::JITARM64, CPUCore::JITPPC})
  {
    if (std::ranges::find(available, core) != available.end())
      continue;
    EXPECT_EQ(PowerPC::DefaultCPUCore(), NetPlay::LocalCoreFor(core, true));
    EXPECT_EQ(CPUCore::CachedInterpreter, NetPlay::LocalCoreFor(core, false));
  }
}

#if defined(HAS_LIBMGBA) && !defined(_WIN32)
TEST(NetPlayCompat, GbaClockIgnoresTheTimeZone)
{
  const char* const old_tz = std::getenv("TZ");
  const std::string restore = old_tz ? old_tz : "";
  // 2026-03-08 and 2026-03-29 are the US and EU daylight saving days, 2026-11-01 the US end.
  for (const u64 day : {0u, 20520u, 20541u, 20758u, 20818u})
  {
    const u64 start = HW::GBA::NetPlayRTCStart(day * 86400 + 9000);
    EXPECT_EQ(day * 86400 + 43200, start);
    for (const u64 elapsed : {0u, 59u, 3600u, 5u * 3600u + 61u})
    {
      std::map<std::string, std::string> seen;
      for (const char* zone : {"UTC0", "America/Los_Angeles", "Europe/Berlin", "Asia/Kolkata",
                               "Pacific/Auckland", "America/Sao_Paulo"})
      {
        setenv("TZ", zone, 1);
        tzset();
        const time_t t = HW::GBA::LocalTimeShowing(start + elapsed);
        std::tm shown{};
        localtime_r(&t, &shown);
        std::array<char, 64> text{};
        std::strftime(text.data(), text.size(), "%Y-%m-%d %w %H:%M:%S", &shown);
        seen[text.data()] = zone;
      }
      EXPECT_EQ(1u, seen.size()) << "day " << day << " elapsed " << elapsed;
    }
  }
  if (old_tz)
    setenv("TZ", restore.c_str(), 1);
  else
    unsetenv("TZ");
  tzset();
}
#endif

// -- a real room over localhost ----------------------------------------------

namespace
{
class TestUI final : public NetPlay::NetPlayUI
{
public:
  std::shared_ptr<const UICommon::GameFile> game;
  std::mutex mutex;
  std::string chat;
  NetPlay::XdTeamResult team_result;
  std::atomic<int> started{0};
  std::atomic<int> aborted{0};
  std::atomic<int> lost{0};

  std::string Chat()
  {
    std::lock_guard lk(mutex);
    return chat;
  }

  void BootGame(const std::string&, std::unique_ptr<BootSessionData>) override {}
  void StopGame() override {}
  bool IsHosting() const override { return true; }
  void Update() override {}
  void AppendChat(const std::string& msg) override
  {
    std::lock_guard lk(mutex);
    chat += msg + "\n";
  }
  NetPlay::XdTeamResult OnTeamSubmission(const std::string&, const std::string&,
                                         const NetPlay::XdTeamTarget&) override
  {
    std::lock_guard lk(mutex);
    return team_result;
  }
  void SetTeamResult(NetPlay::XdTeamResult result)
  {
    std::lock_guard lk(mutex);
    team_result = std::move(result);
  }
  bool OnXdGuestSlotReset() override { return true; }
  void OnRoomClosed() override {}
  void OnMsgChangeGame(const NetPlay::SyncIdentifier&, const std::string&) override {}
  void OnMsgChangeGBARom(int, const NetPlay::GBAConfig&) override {}
  void OnMsgStartGame() override { ++started; }
  void OnMsgStopGame() override {}
  void OnMsgPowerButton() override {}
  void OnPlayerConnect(const std::string&) override {}
  void OnPlayerDisconnect(const std::string&) override {}
  void OnPadBufferChanged(u32) override {}
  void OnHostInputAuthorityChanged(bool) override {}
  void OnDesync(u32, const std::string&) override {}
  void OnConnectionLost() override { ++lost; }
  void OnConnectionError(const std::string& msg) override { AppendChat("error: " + msg); }
  void OnTraversalError(Common::TraversalClient::FailureReason) override {}
  void OnTraversalStateChanged(Common::TraversalClient::State) override {}
  void OnGameStartAborted() override { ++aborted; }
  void OnGolferChanged(bool, const std::string&) override {}
  void OnTtlDetermined(u8) override {}
  bool IsRecording() override { return false; }
  std::shared_ptr<const UICommon::GameFile>
  FindGameFile(const NetPlay::SyncIdentifier&, NetPlay::SyncIdentifierComparison* found) override
  {
    if (found)
      *found = NetPlay::SyncIdentifierComparison::SameGame;
    return game;
  }
  std::string FindGBARomPath(const std::array<u8, 20>&, std::string_view, int) override
  {
    return {};
  }
  void ShowGameDigestDialog(const std::string&) override {}
  void SetGameDigestProgress(int, int) override {}
  void SetGameDigestResult(int, const std::string&) override {}
  void AbortGameDigest() override {}
  void OnIndexAdded(bool, std::string) override {}
  void OnIndexRefreshFailed(std::string) override {}
  void ShowChunkedProgressDialog(const std::string&, u64, std::span<const int>) override {}
  void HideChunkedProgressDialog() override {}
  void SetChunkedProgress(int, u64) override {}
  void SetHostWiiSyncData(std::vector<u64>, std::string) override {}
};

// A guest made of raw packets, so it can be any version and give any answer.
class RawGuest
{
public:
  explicit RawGuest(u16 port)
  {
    m_host = enet_host_create(nullptr, 1, NetPlay::CHANNEL_COUNT, 0, 0);
    ENetAddress address{};
    enet_address_set_host(&address, "127.0.0.1");
    address.port = port;
    m_peer = enet_host_connect(m_host, &address, NetPlay::CHANNEL_COUNT, 0);
  }
  ~RawGuest()
  {
    enet_peer_disconnect_now(m_peer, 0);
    enet_host_destroy(m_host);
  }
  RawGuest(const RawGuest&) = delete;
  RawGuest& operator=(const RawGuest&) = delete;

  void Send(const sf::Packet& packet)
  {
    enet_peer_send(
        m_peer, NetPlay::DEFAULT_CHANNEL,
        enet_packet_create(packet.getData(), packet.getDataSize(), ENET_PACKET_FLAG_RELIABLE));
    enet_host_flush(m_host);
  }

  // Hands each packet to `wanted` until it returns true. False after 5 seconds.
  bool WaitFor(const std::function<bool(sf::Packet&)>& wanted, bool want_connect = false)
  {
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < end)
    {
      ENetEvent event;
      if (enet_host_service(m_host, &event, 20) <= 0)
        continue;
      if (event.type == ENET_EVENT_TYPE_CONNECT && want_connect)
        return true;
      if (event.type != ENET_EVENT_TYPE_RECEIVE)
        continue;
      sf::Packet packet;
      packet.append(event.packet->data, event.packet->dataLength);
      enet_packet_destroy(event.packet);
      if (wanted && wanted(packet))
        return true;
    }
    return false;
  }

  std::optional<NetPlay::ConnectionError> Join(const sf::Packet& hello)
  {
    if (!WaitFor(nullptr, true))
      return std::nullopt;
    Send(hello);
    std::optional<NetPlay::ConnectionError> answer;
    WaitFor([&](sf::Packet& packet) {
      NetPlay::ConnectionError error;
      packet >> error;
      answer = error;
      return true;
    });
    return answer;
  }

private:
  ENetHost* m_host = nullptr;
  ENetPeer* m_peer = nullptr;
};

template <typename F>
bool Eventually(const F& condition)
{
  for (int i = 0; i < 250; ++i)
  {
    if (condition())
      return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  return false;
}

class NetPlayRoom : public testing::Test
{
protected:
  void SetUp() override
  {
    m_dir = File::CreateTempDir();
    ASSERT_FALSE(m_dir.empty());
    UICommon::SetUserDirectory(m_dir);
    Config::Init();
    SConfig::Init();
    UICommon::CreateDirectories();
    Config::SetCurrent(Config::NETPLAY_SAVEDATA_LOAD, false);
    Config::SetCurrent(Config::NETPLAY_SYNC_CODES, false);
    Config::SetCurrent(Config::NETPLAY_USE_INDEX, false);
    Config::SetCurrent(Config::MAIN_CPU_THREAD, true);
    Config::SetCurrent(Config::MAIN_OVERCLOCK, 1.5f);

    // An empty GameCube disc image: only the game id and the magic number of the header are set.
    std::string disc(0x8000, '\0');
    disc.replace(0, 6, "GXXE01");
    disc.replace(0x1C, 4, "\xC2\x33\x9F\x3D");
    const std::string path = m_dir + "/made-up.iso";
    File::IOFile(path, "wb").WriteBytes(disc.data(), disc.size());
    m_ui.game = std::make_shared<UICommon::GameFile>(path);
    ASSERT_EQ("GXXE01", m_ui.game->GetGameID());

    m_server =
        std::make_unique<NetPlay::NetPlayServer>(0, false, &m_ui, NetPlay::NetTraversalConfig{});
    ASSERT_TRUE(m_server->is_connected);
    m_client = std::make_unique<NetPlay::NetPlayClient>("127.0.0.1", m_server->GetPort(), &m_ui,
                                                        "Host", NetPlay::NetTraversalConfig{});
    ASSERT_TRUE(m_client->IsConnected()) << m_ui.Chat();
    m_id.game_id = "GXXE01";
    m_server->ChangeGame(m_id, "Pokemon XD (GXXE01)");
  }
  void TearDown() override
  {
    m_client.reset();
    m_server.reset();
    SConfig::Shutdown();
    Config::Shutdown();
    File::DeleteDirRecursively(m_dir);
  }

  sf::Packet Hello(const char* arch)
  {
    NetPlay::ConnectRequest request = NetPlay::LocalConnectRequest("Guest");
    request.arch = arch;
    sf::Packet packet;
    NetPlay::WriteConnectRequest(packet, request);
    return packet;
  }

  // Answers the host's patch check, then waits for StartGame.
  std::optional<NetPlay::NetSettings> StartWith(RawGuest& guest, u32 crc_error,
                                                NetPlay::StartGameInfo* info = nullptr)
  {
    // Join() returns before the host finishes its side.
    EXPECT_TRUE(Eventually([&] { return m_client->GetPlayers().size() == 2; }));
    EXPECT_TRUE(m_server->RequestStartGame());
    return AwaitStart(guest, crc_error, info);
  }

  static std::optional<NetPlay::NetSettings> AwaitStart(RawGuest& guest, u32 crc_error,
                                                        NetPlay::StartGameInfo* info)
  {
    std::optional<NetPlay::NetSettings> out;
    guest.WaitFor([&](sf::Packet& packet) {
      NetPlay::MessageID id;
      packet >> id;
      if (id == NetPlay::MessageID::PatchCheck)
      {
        u32 token = 0;
        packet >> token;
        const auto print = PatchEngine::FingerprintGamePatches("GXXE01", 0);
        // An answer to an earlier start must not count.
        for (const u32 t : {token - 1, token})
        {
          sf::Packet reply;
          reply << NetPlay::MessageID::PatchCheck << t << (print.crc32 ^ crc_error)
                << print.patches;
          guest.Send(reply);
        }
        return crc_error != 0;
      }
      if (id != NetPlay::MessageID::StartGame)
        return false;
      NetPlay::StartGameInfo read_info;
      NetPlay::NetSettings settings;
      NetPlay::ReadStartGame(packet, read_info, settings);
      EXPECT_TRUE(static_cast<bool>(packet) && packet.endOfPacket());
      if (info)
        *info = read_info;
      out = settings;
      return true;
    });
    return out;
  }

  std::string m_dir;
  TestUI m_ui;
  NetPlay::SyncIdentifier m_id;
  std::unique_ptr<NetPlay::NetPlayServer> m_server;
  std::unique_ptr<NetPlay::NetPlayClient> m_client;
};
const char* OtherArch()
{
  return std::string(NetPlay::LocalCpuArch()) == "ppc" ? "arm64" : "ppc";
}
}  // namespace

TEST_F(NetPlayRoom, RefusesOldReleases)
{
  sf::Packet hello;
  hello << std::string("1bb084964ece2a224d97a90cdf928fe8a975d672")
        << std::string("2512-1 Mac arm64") << std::string("Old") << std::string("arm64");
  RawGuest guest(m_server->GetPort());
  EXPECT_EQ(NetPlay::ConnectionError::VersionMismatch, guest.Join(hello));
}

// Host and guest are both this build: every message goes through the real client.
TEST_F(NetPlayRoom, TwoRealClientsStart)
{
  TestUI guest_ui;
  guest_ui.game = m_ui.game;
  NetPlay::NetPlayClient guest("127.0.0.1", m_server->GetPort(), &guest_ui, "Guest",
                               NetPlay::NetTraversalConfig{});
  ASSERT_TRUE(guest.IsConnected()) << guest_ui.Chat();
  ASSERT_TRUE(Eventually([&] { return m_client->GetPlayers().size() == 2; }));
  EXPECT_TRUE(m_server->RequestStartGame());
  EXPECT_TRUE(Eventually([&] { return m_ui.started == 1 && guest_ui.started == 1; }))
      << m_ui.Chat();
  EXPECT_EQ(1.5f, guest.GetNetSettings().oc_factor);
  EXPECT_EQ(0, m_ui.aborted);
}

// The host's state check, with reports two players could have sent. The host itself watches.
class NetPlayStateCheck : public NetPlayRoom
{
protected:
  static constexpr u32 FIELD = HLE_XD::StateSampler::TAG_FIELD;
  static constexpr u32 WINDOW = HLE_XD::StateSampler::FIELDS;

  void Start()
  {
    m_a = std::make_unique<RawGuest>(m_server->GetPort());
    ASSERT_EQ(NetPlay::ConnectionError::NoError, m_a->Join(Hello("arm64")));
    ASSERT_TRUE(Eventually([&] { return m_client->GetPlayers().size() == 2; }));
    m_b = std::make_unique<RawGuest>(m_server->GetPort());
    ASSERT_EQ(NetPlay::ConnectionError::NoError, m_b->Join(Hello("ppc")));
    ASSERT_TRUE(Eventually([&] { return m_client->GetPlayers().size() == 3; }));
    m_server->SetPadMapping({2, 3, 0, 0});
    ASSERT_TRUE(m_server->RequestStartGame());
    NetPlay::StartGameInfo info_a, info_b;
    auto other = std::async(std::launch::async, [&] { return AwaitStart(*m_b, 0, &info_b); });
    ASSERT_TRUE(AwaitStart(*m_a, 0, &info_a));
    ASSERT_TRUE(other.get());
    for (auto& [guest, info] : {std::pair{&m_a, &info_a}, std::pair{&m_b, &info_b}})
    {
      sf::Packet packet;
      packet << NetPlay::MessageID::StartGame << info->current_game;
      (*guest)->Send(packet);
    }
  }
  static void Report(RawGuest& guest, u32 tag, u32 state)
  {
    sf::Packet packet;
    packet << NetPlay::MessageID::StateDigest << u8{2} << tag << state << u32{0} << u32{0} << u32{0}
           << u32{0};
    guest.Send(packet);
  }
  // Each player's reports come in order, but the two players' do not: wait for the server to have
  // read everything, by a chat line of each.
  bool Warned()
  {
    ++m_round;
    for (auto& [guest, name] : {std::pair{&m_a, "a"}, std::pair{&m_b, "b"}})
    {
      sf::Packet packet;
      packet << NetPlay::MessageID::ChatMessage << fmt::format("done {}{};", name, m_round);
      (*guest)->Send(packet);
    }
    EXPECT_TRUE(Eventually([&] {
      const std::string chat = m_ui.Chat();
      return chat.contains(fmt::format("done a{};", m_round)) &&
             chat.contains(fmt::format("done b{};", m_round));
    })) << m_ui.Chat();
    return m_ui.Chat().contains("Out of sync since");
  }

  std::unique_ptr<RawGuest> m_a, m_b;
  int m_round = 0;
};

TEST_F(NetPlayStateCheck, InStepIsQuiet)
{
  ASSERT_NO_FATAL_FAILURE(Start());
  for (u32 w = 10; w < 40; ++w)
  {
    // Every third window only one of them reports, and one report in ten is off.
    Report(*m_a, FIELD | (w * WINDOW), w);
    if (w % 3 != 0)
      Report(*m_b, FIELD | (w * WINDOW), w % 10 == 0 ? 999 : w);
  }
  EXPECT_FALSE(Warned());
}

TEST_F(NetPlayStateCheck, TwoDifferentStatesInARow)
{
  ASSERT_NO_FATAL_FAILURE(Start());
  Report(*m_a, FIELD | (10 * WINDOW), 1);
  Report(*m_b, FIELD | (10 * WINDOW), 2);
  EXPECT_FALSE(Warned());
  Report(*m_a, FIELD | (11 * WINDOW), 1);
  Report(*m_b, FIELD | (11 * WINDOW), 2);
  EXPECT_TRUE(Warned());
}

// A split can leave the games one field apart for good; then no two reports are from one field.
TEST_F(NetPlayStateCheck, OneFieldApart)
{
  ASSERT_NO_FATAL_FAILURE(Start());
  for (u32 w = 10; w < 13; ++w)
  {
    Report(*m_a, FIELD | (w * WINDOW), w);
    Report(*m_b, FIELD | (w * WINDOW + 1), w + 100);
  }
  EXPECT_FALSE(Warned());
  Report(*m_a, FIELD | (13 * WINDOW), 13);
  Report(*m_b, FIELD | (13 * WINDOW + 1), 113);
  EXPECT_TRUE(Warned());
}

// An in-game reset starts XD's clock again: the same tags, another battle.
TEST_F(NetPlayStateCheck, ResetStartsOver)
{
  ASSERT_NO_FATAL_FAILURE(Start());
  for (u32 w = 10; w < 20; ++w)
    Report(*m_a, FIELD | (w * WINDOW), w);  // b reports none of these
  EXPECT_FALSE(Warned());
  // After the reset b is ahead: it must not meet what a said about windows 10 to 19 before it.
  for (u32 w = 5; w < 10; ++w)
    Report(*m_a, FIELD | (w * WINDOW), w + 500);
  EXPECT_FALSE(Warned());
  for (u32 w = 5; w < 20; ++w)
    Report(*m_b, FIELD | (w * WINDOW), w + 500);
  EXPECT_FALSE(Warned());
  // Still checked afterwards.
  for (u32 w = 20; w < 22; ++w)
  {
    Report(*m_a, FIELD | (w * WINDOW), 1);
    Report(*m_b, FIELD | (w * WINDOW), 2);
  }
  EXPECT_TRUE(Warned());
}

TEST_F(NetPlayRoom, ClosingTellsTheGuests)
{
  TestUI guest_ui;
  guest_ui.game = m_ui.game;
  NetPlay::NetPlayClient guest("127.0.0.1", m_server->GetPort(), &guest_ui, "Guest",
                               NetPlay::NetTraversalConfig{});
  ASSERT_TRUE(guest.IsConnected()) << guest_ui.Chat();
  ASSERT_TRUE(Eventually([&] { return m_client->GetPlayers().size() == 2; }));
  m_client.reset();
  EXPECT_EQ(0, guest_ui.lost);
  m_server.reset();
  EXPECT_TRUE(Eventually([&] { return guest_ui.lost == 1; }));
}

// A guest that does not answer any more.
TEST_F(NetPlayRoom, ClosingDoesNotHang)
{
  RawGuest guest(m_server->GetPort());
  ASSERT_EQ(NetPlay::ConnectionError::NoError, guest.Join(Hello("arm64")));
  ASSERT_TRUE(Eventually([&] { return m_client->GetPlayers().size() == 2; }));
  m_client.reset();
  const auto start = std::chrono::steady_clock::now();
  m_server.reset();
  // The server's own thread may take a second to notice, then half a second for the guest.
  EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds(3));
}

// Nobody else is in the room, so nothing is left to wait for.
TEST_F(NetPlayRoom, ClosingAnEmptyRoomIsQuick)
{
  m_client.reset();
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  const auto start = std::chrono::steady_clock::now();
  m_server.reset();
  EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::milliseconds(300));
}

TEST_F(NetPlayRoom, OnlyAnAcceptedTeamIsIn)
{
  RawGuest guest(m_server->GetPort());
  ASSERT_EQ(NetPlay::ConnectionError::NoError, guest.Join(Hello("arm64")));
  ASSERT_TRUE(Eventually([&] { return m_client->GetPlayers().size() == 2; }));

  // Sends a team and returns the "team in" bits of the next seats message.
  const auto submit = [&](bool applied) {
    m_ui.SetTeamResult({.applied = applied, .line = applied ? "fine" : "team not applied - no"});
    sf::Packet team;
    team << NetPlay::MessageID::TeamData << std::string("made up");
    guest.Send(team);
    std::optional<int> bits;
    bool answered = false;
    guest.WaitFor([&](sf::Packet& packet) {
      NetPlay::MessageID id;
      packet >> id;
      if (id == NetPlay::MessageID::XdSeats)
      {
        u8 kind, team_bits;
        std::array<NetPlay::PlayerId, 3> seats;
        packet >> kind;
        for (NetPlay::PlayerId& seat : seats)
          packet >> seat;
        packet >> team_bits;
        bits = team_bits;
      }
      if (id == NetPlay::MessageID::ChatMessage)
      {
        NetPlay::PlayerId from;
        std::string text;
        packet >> from >> text;
        answered = text.find("submitted a team") != std::string::npos;
      }
      return answered && bits.has_value();
    });
    return bits.value_or(-1);
  };
  EXPECT_EQ(0, submit(false));
  const int in = submit(true);
  EXPECT_GT(in, 0);
  // The accepted one is still in the slot.
  EXPECT_EQ(in, submit(false));
}

// A refused team never reaches the slot, so what is judged there is the host's spare team and its
// reason must not go to the guest.
TEST_F(NetPlayRoom, RefusedTeamLeavesTheHostsSpare)
{
  RawGuest guest(m_server->GetPort());
  ASSERT_EQ(NetPlay::ConnectionError::NoError, guest.Join(Hello("arm64")));
  ASSERT_TRUE(Eventually([&] { return m_client->GetPlayers().size() == 2; }));

  const auto submit = [&](bool applied) {
    m_ui.SetTeamResult({.applied = applied, .line = applied ? "fine" : "team not applied - no"});
    sf::Packet team;
    team << NetPlay::MessageID::TeamData << std::string("made up");
    guest.Send(team);
    return guest.WaitFor([&](sf::Packet& packet) {
      NetPlay::MessageID id;
      packet >> id;
      if (id != NetPlay::MessageID::ChatMessage)
        return false;
      NetPlay::PlayerId from;
      std::string text;
      packet >> from >> text;
      return text.find("submitted a team") != std::string::npos;
    });
  };
  const auto slot = [&] { return m_server->SetXdFormat(1, nullptr, "").slot.state; };
  const auto starts_as_guest = [&] {
    NetPlay::NetPlayServer::XdStartFreeze freeze(*m_server);
    return freeze.Claim().slot_is_guest;
  };

  ASSERT_TRUE(submit(false));
  EXPECT_EQ(NetPlay::XdSlotState::Spare, slot());
  EXPECT_FALSE(starts_as_guest());
  ASSERT_TRUE(submit(true));
  EXPECT_EQ(NetPlay::XdSlotState::Guest, slot());
  EXPECT_TRUE(starts_as_guest());
  // The accepted one is still in the slot.
  ASSERT_TRUE(submit(false));
  EXPECT_EQ(NetPlay::XdSlotState::Guest, slot());
  EXPECT_TRUE(starts_as_guest());
  // Once the host has watched, that team is nobody's, and not the host's spare either.
  m_client->SendXdWatch(true);
  EXPECT_TRUE(Eventually([&] { return slot() == NetPlay::XdSlotState::Orphan; }));
}

TEST_F(NetPlayRoom, RefusalReasonIsNotForEverybody)
{
  RawGuest guest(m_server->GetPort());
  ASSERT_EQ(NetPlay::ConnectionError::NoError, guest.Join(Hello("arm64")));
  TestUI watcher_ui;
  watcher_ui.game = m_ui.game;
  NetPlay::NetPlayClient watcher("127.0.0.1", m_server->GetPort(), &watcher_ui, "Watcher",
                                 NetPlay::NetTraversalConfig{});
  ASSERT_TRUE(watcher.IsConnected()) << watcher_ui.Chat();

  m_ui.SetTeamResult({.applied = false, .line = "team not applied - Mewtwo is banned"});
  sf::Packet team;
  team << NetPlay::MessageID::TeamData << std::string("made up");
  guest.Send(team);
  std::string told;
  EXPECT_TRUE(guest.WaitFor([&](sf::Packet& packet) {
    NetPlay::MessageID id;
    packet >> id;
    if (id != NetPlay::MessageID::ChatMessage)
      return false;
    NetPlay::PlayerId from;
    packet >> from >> told;
    return told.find("submitted a team") != std::string::npos;
  }));
  EXPECT_NE(std::string::npos, told.find("Mewtwo")) << told;
  EXPECT_TRUE(Eventually([&] { return m_ui.Chat().find("Mewtwo") != std::string::npos; }));
  EXPECT_TRUE(Eventually(
      [&] { return watcher_ui.Chat().find("team refused") != std::string::npos; }));
  EXPECT_EQ(std::string::npos, watcher_ui.Chat().find("Mewtwo")) << watcher_ui.Chat();

  // An accepted one is announced to the whole room as before.
  m_ui.SetTeamResult({.applied = true, .line = "6 Pokemon written"});
  guest.Send(team);
  EXPECT_TRUE(Eventually(
      [&] { return watcher_ui.Chat().find("6 Pokemon written") != std::string::npos; }));
}

TEST_F(NetPlayRoom, MixedRoomStartsInSingleCore)
{
  RawGuest guest(m_server->GetPort());
  ASSERT_EQ(NetPlay::ConnectionError::NoError, guest.Join(Hello(OtherArch())));
  NetPlay::StartGameInfo info;
  const auto settings = StartWith(guest, 0, &info);
  ASSERT_TRUE(settings) << m_ui.Chat();
  EXPECT_TRUE(settings->xd_deterministic_clock);
  EXPECT_FALSE(settings->cpu_thread);
  EXPECT_EQ(1.5f, settings->oc_factor);
  EXPECT_NE(0u, info.initial_rtc);
  EXPECT_TRUE(Eventually([&] { return m_ui.started == 1; }));
  EXPECT_EQ(0, m_ui.aborted);
}

// RawGuest never reports FMA support.
TEST_F(NetPlayRoom, NoFmaWithoutAConsole)
{
  RawGuest guest(m_server->GetPort());
  ASSERT_EQ(NetPlay::ConnectionError::NoError, guest.Join(Hello("x86_64")));
  const auto settings = StartWith(guest, 0);
  ASSERT_TRUE(settings) << m_ui.Chat();
  // A PowerPC host is itself the console.
  EXPECT_EQ(std::string(NetPlay::LocalCpuArch()) == "ppc", settings->use_fma);
}

TEST_F(NetPlayRoom, FmaWithAConsole)
{
  RawGuest guest(m_server->GetPort());
  ASSERT_EQ(NetPlay::ConnectionError::NoError, guest.Join(Hello("ppc")));
  const auto settings = StartWith(guest, 0);
  ASSERT_TRUE(settings) << m_ui.Chat();
  EXPECT_TRUE(settings->use_fma);
  EXPECT_TRUE(Eventually([&] {
    return m_ui.Chat().find("this battle may run slowly there") != std::string::npos;
  })) << m_ui.Chat();
}

TEST_F(NetPlayRoom, DifferentPatchesStopTheStart)
{
  RawGuest guest(m_server->GetPort());
  ASSERT_EQ(NetPlay::ConnectionError::NoError, guest.Join(Hello(OtherArch())));
  EXPECT_FALSE(StartWith(guest, 1));
  EXPECT_TRUE(Eventually([&] { return m_ui.aborted == 1; }));
  EXPECT_TRUE(Eventually([&] {
    return m_ui.Chat().find("Can't start: Guest's game patches differ") != std::string::npos;
  })) << m_ui.Chat();
  EXPECT_EQ(0, m_ui.started);
}

TEST_F(NetPlayRoom, DualCoreExperiment)
{
  Config::SetCurrent(Config::NETPLAY_EXPERIMENTAL_MIXED_DUAL_CORE, true);
  Config::SetCurrent(Config::GFX_HACK_EFB_ACCESS_ENABLE, false);
  RawGuest guest(m_server->GetPort());
  ASSERT_EQ(NetPlay::ConnectionError::NoError, guest.Join(Hello(OtherArch())));
  const auto settings = StartWith(guest, 0);
  ASSERT_TRUE(settings) << m_ui.Chat();
  EXPECT_TRUE(settings->xd_deterministic_clock);
  EXPECT_TRUE(settings->cpu_thread);
}

TEST_F(NetPlayRoom, DualCoreExperimentNeedsNoEfbReads)
{
  Config::SetCurrent(Config::NETPLAY_EXPERIMENTAL_MIXED_DUAL_CORE, true);
  Config::SetCurrent(Config::GFX_HACK_EFB_ACCESS_ENABLE, true);
  RawGuest guest(m_server->GetPort());
  ASSERT_EQ(NetPlay::ConnectionError::NoError, guest.Join(Hello(OtherArch())));
  const auto settings = StartWith(guest, 0);
  ASSERT_TRUE(settings) << m_ui.Chat();
  EXPECT_FALSE(settings->cpu_thread);
}
