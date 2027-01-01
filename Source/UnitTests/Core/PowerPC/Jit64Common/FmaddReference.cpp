// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// Writes what the x86-64 recompiler computes for every fused multiply-add instruction when it has
// no hardware FMA to use, so that another machine can be compared with it bit for bit. Runs only
// with ORRELINK_FMADD_REFERENCE=<output file>.

#include <array>
#include <bit>
#include <cstdio>
#include <cstdlib>
#include <string_view>
#include <utility>
#include <vector>

#include "Common/CPUDetect.h"
#include "Common/CommonTypes.h"
#include "Common/Config/Config.h"
#include "Core/Config/MainSettings.h"
#include "Core/Config/SessionSettings.h"
#include "Core/ConfigManager.h"
#include "Core/Core.h"
#include "Core/CoreTiming.h"
#include "Core/HW/Memmap.h"
#include "Core/PowerPC/JitInterface.h"
#include "Core/PowerPC/PowerPC.h"
#include "Core/System.h"

#include <gtest/gtest.h>

namespace
{
constexpr u32 CODE = 0x00003000;
constexpr u64 MARKER = 0x4010000000000000;  // 4.0 in the target, to show a half left alone

struct Op
{
  const char* name;
  u32 opcd;
  u32 xo;
  bool paired;
  bool single;
};
constexpr std::array OPS{
    Op{"fmadd", 63, 29, false, false},  Op{"fmsub", 63, 28, false, false},
    Op{"fnmadd", 63, 31, false, false}, Op{"fnmsub", 63, 30, false, false},
    Op{"fmadds", 59, 29, false, true},  Op{"fmsubs", 59, 28, false, true},
    Op{"fnmadds", 59, 31, false, true}, Op{"fnmsubs", 59, 30, false, true},
    Op{"ps_madd", 4, 29, true, true},   Op{"ps_msub", 4, 28, true, true},
    Op{"ps_nmadd", 4, 31, true, true},  Op{"ps_nmsub", 4, 30, true, true},
    Op{"ps_madds0", 4, 14, true, true}, Op{"ps_madds1", 4, 15, true, true},
};

// fD = 4, fA = 1, fB = 2, fC = 3.
constexpr u32 Encode(const Op& op)
{
  return op.opcd << 26 | 4 << 21 | 1 << 16 | 2 << 11 | 3 << 6 | op.xo << 1;
}

struct Input
{
  u64 a, b, c;
};

u64 D(double value)
{
  return std::bit_cast<u64>(value);
}
double F(u32 bits)
{
  return std::bit_cast<float>(bits);
}

class Random
{
public:
  u64 Next()
  {
    m_state ^= m_state << 13;
    m_state ^= m_state >> 7;
    m_state ^= m_state << 17;
    return m_state;
  }

private:
  u64 m_state = 0x9E3779B97F4A7C15;
};

// singles: every value is a single precision number, as the paired instructions expect.
std::vector<Input> MakeInputs(bool singles)
{
  std::vector<Input> out;
  const double inf = std::bit_cast<double>(u64{0x7FF0000000000000});
  const double tiny = F(0x00000001);
  const double min_normal = F(0x00800000);
  const double max_denormal = F(0x007FFFFF);
  const double largest = F(0x7F7FFFFF);
  const double one_up = F(0x3F800001);

  // Signed zeros, infinities, NaNs (quiet and signalling, either sign) in every position.
  const std::array<u64, 11> special{D(0.0),
                                    D(-0.0),
                                    D(1.0),
                                    D(-1.5),
                                    D(inf),
                                    D(-inf),
                                    0x7FF8000000000000,
                                    0xFFF8000020000000,
                                    0x7FF0000020000000,
                                    0xFFF4000040000000,
                                    D(tiny)};
  for (const u64 a : special)
  {
    for (const u64 b : special)
    {
      for (const u64 c : special)
        out.push_back({a, b, c});
    }
  }

  // Results around and below the single denormal range, exact ties included.
  for (const double b : {0.0, -0.0, tiny, -tiny, max_denormal, min_normal, -min_normal})
  {
    for (const double a : {tiny, 3 * tiny, max_denormal, min_normal, double(F(0x00800001)),
                           double(F(0x01000003)), double(F(0x1F800001))})
    {
      for (const double c : {0.5, 1.5, 0.75, 1.0, double(one_up), double(F(0x1F800003)),
                             double(F(0x3F7FFFFF)), -0.5})
      {
        out.push_back({D(a), D(b), D(c)});
      }
    }
  }
  // Around overflow.
  for (const double b : {0.0, largest, -largest, double(F(0x73000000)), double(F(0x72FFFFFF))})
  {
    for (const double c : {1.0, double(one_up), 2.0, double(F(0x3F7FFFFF))})
      out.push_back({D(largest), D(b), D(c)});
  }

  // Rounding to double first and to single afterwards gives another result for these: the exact
  // sum lies just beside the middle of two singles, closer than a double can tell.
  for (int e = 30; e <= 90; e += 3)
  {
    const double small = std::bit_cast<double>(u64(1023 - e) << 52);
    for (const double sign : {1.0, -1.0})
    {
      for (const u32 mantissa : {0x3F800001u, 0x3F800000u, 0x3FFFFFFFu, 0x40490FDBu})
      {
        // a * c = m * 2^-24 (half of b's last place when b = 2m), moved by a tiny factor.
        const double b = F(mantissa);
        const double half = std::bit_cast<double>(u64(1023 - 24) << 52);
        if (singles)
        {
          // (1 + 2^-12)(1 - 2^-12) style products: 48 exact bits from two singles.
          out.push_back({D(half * F(0x3F800001)), D(b), D(sign * F(0x3F7FFFFF))});
          out.push_back({D(half * F(0x3F800000 + e)), D(b), D(sign * F(0x3F800000 - e))});
          out.push_back({D(small), D(b), D(sign * one_up)});
        }
        else
        {
          out.push_back({D(half * (1.0 + small)), D(b), D(sign)});
          out.push_back({D(half), D(b), D(sign * (1.0 + small))});
          out.push_back({D(1.0 + small), D(-sign), D(1.0 - small)});
        }
      }
    }
  }

  Random random;
  if (!singles)
  {
    // frC with more than 25 significant bits, its 26th bit set and clear, and carries.
    for (const u64 low : std::initializer_list<u64>{
             0x0000000008000000, 0x0000000007FFFFFF, 0x0000000008000001, 0x0000000018000000,
             0x000000000FFFFFFF, 0x000FFFFFF8000000, 0x000FFFFFFFFFFFFF})
    {
      for (const u64 high : {u64{0x3FF0000000000000}, u64{0x4000000000000000},
                             u64{0x3690000000000000}, u64{0xBFF5555540000000}})
      {
        for (const u64 b : {D(0.0), D(-1.0), D(1.0), D(F(0x33800000))})
        {
          out.push_back({D(1.0), b, high | low});
          out.push_back({D(one_up), b, high | low});
        }
      }
    }
  }
  for (int i = 0; i < 1500; ++i)
  {
    // Exponents close to each other, so that the sum cancels or nearly does.
    const auto make = [&](int spread) {
      const u64 bits = random.Next();
      const u64 exponent = 1023 - spread + random.Next() % (2 * spread + 1);
      u64 value = (bits & 0x800FFFFFFFFFFFFF) | exponent << 52;
      if (singles || i % 2)
        value &= 0xFFFFFFFFE0000000;
      return value;
    };
    Input in{make(8), make(12), make(8)};
    if (i % 3 == 0)
    {
      const double product = std::bit_cast<double>(in.a) * std::bit_cast<double>(in.c);
      in.b = D(-static_cast<double>(static_cast<float>(product)));
    }
    out.push_back(in);
  }
  return out;
}
}  // namespace

TEST(Jit64, FmaddReference)
{
  const char* const path = std::getenv("ORRELINK_FMADD_REFERENCE");
  if (!path)
    GTEST_SKIP() << "ORRELINK_FMADD_REFERENCE is not set";
  std::FILE* const file = std::fopen(path, "w");
  ASSERT_TRUE(file);

  // ORRELINK_FMADD_CPU: "fma" keeps hardware FMA, "sse2" pretends to be a much older processor.
  const char* const cpu = std::getenv("ORRELINK_FMADD_CPU");
  const std::string_view cpu_kind = cpu ? cpu : "";
  if (cpu_kind == "fma")
  {
    ASSERT_TRUE(cpu_info.bFMA) << "no hardware FMA here";
  }
  else
  {
    cpu_info.bFMA = false;
    cpu_info.bFMA4 = false;
  }
  if (cpu_kind == "sse2")
    cpu_info.bAVX = cpu_info.bSSE4_1 = cpu_info.bSSE4_2 = cpu_info.bSSSE3 = false;
  Config::Init();
  SConfig::Init();
  Config::SetCurrent(Config::SESSION_USE_FMA, true);
  Config::SetCurrent(Config::MAIN_ACCURATE_FMADDS, true);
  Config::SetCurrent(Config::MAIN_ACCURATE_NANS, true);
  Config::SetCurrent(Config::MAIN_CPU_THREAD, false);

  auto& system = Core::System::GetInstance();
  Core::DeclareAsCPUThread();
  auto& memory = system.GetMemory();
  memory.Init();
  auto& power_pc = system.GetPowerPC();
  system.GetCoreTiming().Init();
  power_pc.Init(PowerPC::CPUCore::JIT64);
  auto& ppc = system.GetPPCState();
  ppc.msr.Hex = 0;
  ppc.msr.FP = 1;
  power_pc.MSRUpdated();
  HID2(ppc).PSE = 1;

  std::fprintf(file,
               "# name instruction fA.ps0 fA.ps1 fB.ps0 fB.ps1 fC.ps0 fC.ps1 fD.ps0 fD.ps1\n"
               "# fD held %016llx in both halves before. FPSCR = 0 (nearest, NI = 0).\n",
               static_cast<unsigned long long>(MARKER));
  u32 address = CODE;
  size_t lines = 0;
  for (const Op& op : OPS)
  {
    memory.Write_U32(Encode(op), address);
    memory.Write_U32(0x48000000, address + 4);  // b .
    const std::vector<Input> inputs = MakeInputs(op.paired);
    for (size_t i = 0; i < inputs.size(); ++i)
    {
      const Input& x = inputs[i];
      const Input& y = op.paired ? inputs[(i * 7 + 3) % inputs.size()] : x;
      ppc.fpscr.Hex = 0;
      ppc.ps[1].SetBoth(x.a, y.a);
      ppc.ps[2].SetBoth(x.b, y.b);
      ppc.ps[3].SetBoth(x.c, y.c);
      ppc.ps[4].SetBoth(MARKER, MARKER);
      ppc.pc = ppc.npc = address;
      // The processor is not in its running state, so this leaves after the first block.
      power_pc.SingleStep();
      ASSERT_EQ(address + 4, ppc.pc) << op.name;
      std::fprintf(file, "%s %08x", op.name, Encode(op));
      for (const int reg : {1, 2, 3, 4})
      {
        std::fprintf(file, " %016llx %016llx",
                     static_cast<unsigned long long>(ppc.ps[reg].PS0AsU64()),
                     static_cast<unsigned long long>(ppc.ps[reg].PS1AsU64()));
      }
      std::fputc('\n', file);
      ++lines;
    }
    address += 0x100;
  }
  std::fclose(file);
  std::printf("%zu results\n", lines);

  power_pc.Shutdown();
  system.GetCoreTiming().Shutdown();
  memory.Shutdown();
  Core::UndeclareAsCPUThread();
  SConfig::Shutdown();
  Config::Shutdown();
}
