// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "UICommon/XDNetplay/BattleCustomizer.h"

#include <mutex>
#include <algorithm>
#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <fmt/format.h>

#include "Common/CommonTypes.h"
#include "Common/Config/Config.h"
#include "Common/FileUtil.h"
#include "Common/IniFile.h"
#include "Common/StringUtil.h"
#include "Common/Hash.h"

#include "Core/Config/MainSettings.h"
#include "Core/Core.h"
#include "Core/System.h"
#include "Core/NetPlayProto.h"

#ifdef HAS_LIBMGBA
#include "Core/HW/GBACore.h"
#include "Core/HW/GBADetectLog.h"
#include "Core/HW/XDBattleRecorder.h"
#include "Core/XDPractice/PracticeMode.h"
#endif

#include "Common/IOFile.h"

#include "UICommon/XDNetplay/FormatRules.h"
#include "UICommon/XDNetplay/Gen3Save.h"

namespace XDNetplay::BattleCustomizer
{
namespace
{
// The one code this module owns in User/GameSettings/GXXE01.ini. The leading
// '$' is how ActionReplay::LoadCodes and ReadEnabledOrDisabled spell a code
// name inside the three sections.
constexpr std::string_view STYLE_CODE_LINE = "$OrreLink Battle Style";
// The Sys-bundled code (Data/Sys/GameSettings/GXXE01.ini) that must be locally
// disabled while cheats are forced on for a cosmetics-only session.
constexpr std::string_view OU_FIXES_LINE = "$XD OU Fixes";
// The feature is pinned to Pokemon XD (USA). Every address below is NTSC-U;
// writing only this file is what keeps a future PAL/JP experiment from
// inheriting wrong patches.
constexpr std::string_view GAME_INI_NAME = "GXXE01.ini";

// ---------------------------------------------------------------------------
// AR line constants (all NTSC-U GXXE01; MEM1 addresses in the comments)
// ---------------------------------------------------------------------------

// Trainer models, GBA-LINK PATH. Field-tested fact: Ralf's community model
// modifier (li-r3 pins at 0x801FFEF0..0x801FFF00, 0x801FD4FC, 0x802262CC,
// 0x801FFF84) does NOTHING in link battles -- those sites serve the story
// (TID 0x1388) and deck-trainer paths. The link flow instead converts each
// GBA save's game+gender to a virtual trainer id 0x1389..0x138E at handshake
// (fn 0x80047884) and stores it as a u16 at +0 of fixed .bss per-side structs
// (accessor 0x80047CEC: base 0x804299F8 + 0x18 + slot*0x1320). The battle
// scene reads that u16 and maps it to a model through the switch at
// 0x801FFE74. Derived by disassembly of a clean main.dol in this repo; the
// runtime address math is calibrated by the venue writes, which target the
// same battle records and visibly work on device.
//
// Side mapping (slot0 = host under OrreLink's port order) is the one
// unverified hop: if a device test shows the two sides swapped, swap the P1/P2
// constants below -- nothing else changes.
//
// Tier 1 (any of the six GBA player models): pin the side's TID u16. 16-bit
// writes ONLY, upper halfword zero -- it is a repeat count, and a nonzero one
// would clobber the slot-ordinal u16 at struct+2.
constexpr u32 MODEL_TID_P1_LINES[] = {
    0x02429A10,  // 16-bit write: side-0 VS struct TID @ 0x80429A10 (A slot)
    0x0242E690,  // 16-bit write: side-0 staging block @ 0x8042E690 (B slot, belt-and-braces
                 // against the same-frame B->A memcpy at battle start, 0x8004D9E8)
};
constexpr u32 MODEL_TID_P2_LINES[] = {
    0x0242AD30,  // 16-bit write: side-1 VS struct TID @ 0x8042AD30 (A slot)
    0x0242F9B0,  // 16-bit write: side-1 staging block @ 0x8042F9B0 (B slot)
};
// Tier 2 (any model id): route the side through a known switch arm by TID,
// then patch that arm's li. Original words verified in main.dol:
// 0x801FFF60 = 38600005 (TID 0x138D -> Brendan Emerald), 0x801FFF68 =
// 38600004 (TID 0x138E -> May Emerald).
constexpr u16 TID_ARM_P1 = 0x138D;         // Emerald male arm, patched for host picks
constexpr u16 TID_ARM_P2 = 0x138E;         // Emerald female arm, patched for guest picks
constexpr u32 MODEL_ARM_P1_LINE = 0x041FFF60;  // 32-bit write: li r3, id @ 0x801FFF60
constexpr u32 MODEL_ARM_P2_LINE = 0x041FFF68;  // 32-bit write: li r3, id @ 0x801FFF68
constexpr u32 PPC_LI_R3 = 0x38600000;      // li r3, 0 -- the id occupies the low byte

// Multi (four seats). XD keeps one staging record per SI port (record k = port k+1, 0x1320 bytes
// apart from 0x8042E690; the handshake fills its TID u16 at +0 from that GBA's save: 0x138D +
// gender for Emerald), and battle setup copies them into the four battle slots in the picked
// combination's order (A_k = staging[perm[k]], 0x8004DA28) before it registers the slots' TIDs.
// So a pin on a staging TID follows its player into whatever slot the combination gives them.
// The battle slots themselves are NOT pinned: a slot pin could land between that copy and the
// registration and dress the wrong player under combination 1 or 2.
// Every seat's TID must stay one of the six GBA TIDs 0x1389..0x138E: only those route a trainer's
// input to its GBA (classes 2/3, 0x801FFFD8 and 0x801FD36C). The switch arm of TID 0x1389 + j is
// at 0x801FFF40 + 8j (vanilla li r3, 9 - j: the six GBA player models).
constexpr u32 MULTI_STAGING_TID_LINE = 0x0242E690;  // 16-bit write, + k * MULTI_RECORD_STRIDE
constexpr u32 MULTI_RECORD_STRIDE = 0x1320;
constexpr u32 MODEL_ARM_BASE_LINE = 0x041FFF40;  // 32-bit write, + 8 * (tid - GBA_TID_FIRST)
constexpr u16 GBA_TID_FIRST = 0x1389;
constexpr u16 GBA_TID_COUNT = 6;
constexpr u16 EMERALD_NATURAL_TID = 0x138D;  // + save gender

// Model id -> the virtual TID whose switch arm yields it natively (the six
// GBA player models; everything else needs the Tier-2 arm patch).
constexpr u16 GbaModelTid(int model_id)
{
  switch (model_id)
  {
  case 0x09: return 0x1389;  // Brendan (Ruby/Sapphire)
  case 0x08: return 0x138A;  // May (Ruby/Sapphire)
  case 0x07: return 0x138B;  // Red (FireRed/LeafGreen)
  case 0x06: return 0x138C;  // Leaf (FireRed/LeafGreen)
  case 0x05: return 0x138D;  // Brendan (Emerald)
  case 0x04: return 0x138E;  // May (Emerald)
  default: return 0;
  }
}

// The model a GBA TID's switch arm yields when it is not patched (0 for any other TID).
constexpr int GbaTidModel(u16 tid)
{
  for (int model = 0x04; model <= 0x09; model++)
  {
    if (GbaModelTid(model) == tid)
      return model;
  }
  return 0;
}

// Pre-battle bust remap (the connection-screen close-up). The bust never
// consults the TID->model switch: a save-class mapper (fn 0x80085BB0; game u32
// at staging+4, gender byte in the save mirror) indexes two 7-entry u32
// widget-id tables in DOL .data, and the chosen widget carries the model the
// menu close-up renders. Remapping the entry for a side's SAVE class to the
// PICKED model's class makes the bust match the battle. Verified by
// disassembly with an exhaustive reach audit: the tables are read only by the
// ten class-indexed connection-menu sites and written by nothing, so the remap
// is cosmetic-only and nothing fights it. Vanilla words, clean main.dol at
// file 0x2E8684/0x2E86A0: A = {208,209,20A,210,211,212,213}, B = {201..207}.
constexpr u32 BUST_TABLE_A = 0x042EB684;  // 32-bit writes into 0x802EB684[class]
constexpr u32 BUST_TABLE_B = 0x042EB6A0;  // 32-bit writes into 0x802EB6A0[class]
constexpr u32 BUST_A_BY_CLASS[7] = {0, 0x209, 0x20A, 0x210, 0x211, 0x212, 0x213};
constexpr u32 BUST_B_BY_CLASS[7] = {0, 0x202, 0x203, 0x204, 0x205, 0x206, 0x207};

// The bust widgets per class, both sizes. Each widget's record sits at the
// static address 0x803001A8 + id*72 (verified dump), with five per-language
// 12-byte sub-records at +8 whose W/H u16 pair is one u32 at sub+4. Zeroing
// that word on all five sub-records makes the widget draw NOTHING -- the
// chosen way to hide the bust when a picked model has no portrait, because it
// touches no lookup path that can miss (repointing at absent records or
// textures null-derefs; a zero-size crop just draws no pixels). The busts are
// pre-rendered 2D art -- the disc ships exactly seven portraits -- so hiding
// is the only honest presentation for the other sixty models.
constexpr u32 BUST_WIDGET_A[7] = {0x208, 0x209, 0x20A, 0x210, 0x211, 0x212, 0x213};  // small
constexpr u32 BUST_WIDGET_B[7] = {0x201, 0x202, 0x203, 0x204, 0x205, 0x206, 0x207};  // large
constexpr u32 BustWhWordAddr(u32 widget_id, u32 language_slot)
{
  return 0x04000000u | ((0x803001A8u + widget_id * 72 + 8 + 12 * language_slot + 4) & 0x01FFFFFFu);
}

// THE preview mugshot drawer -- found on the sixth attempt, and the reason
// the five before it failed: the mugshot never goes through the element/
// image system at all. It is drawn by a raw-GX quad writer at 0x800845AC
// that reads a PRE-RESOLVED texture-object pointer from a per-side BSS slot
// ([0x80435050 + side*8 + 0xC], filled by an async loader callback at
// 0x800475B8) and pushes a textured quad directly. Every earlier patch
// (element records, img entries, dispatcher jump tables, SetElementImage
// call sites -- all applied and verified on device) targeted machinery this
// drawer never touches. Eight bl callers, byte-verified: the 6v6 preview
// sides (0x8007644C/58), the 3v3 sides (0x80075D64/70) and the 4-slot
// layout (0x80076C9C/A8/B4/C0).
//
// The kill reuses the drawer's OWN control flow: at 0x800845F8 it does
// `beq 0x80084738` -- skip straight to the epilogue when the texobj is NULL
// (vanilla takes this branch for empty sides). Patching that beq
// (0x41820140) to an unconditional b (0x48000140) makes EVERY call take the
// game's own no-draw path: stack-balanced by construction, covers all three
// preview layouts and any caller, in text (never reloaded, never raced).
constexpr u32 PREVIEW_DRAWER_SKIP_LINE = 0x040845F8;
constexpr u32 PREVIEW_DRAWER_SKIP_VALUE = 0x48000140;  // vanilla 0x41820140 (beq -> b)

// What the preview mugshot shows when the drawer is left alone. The texobj comes from the
// loader at 0x800475B8: it reads each side's TID from the VS struct (0x80429A10 / 0x8042AD30,
// the u16s the model pick pins), maps it through the TID->model switch 0x801FFE74, finds the
// model in a 28-record table in the toolbattle_menu module (0x14 bytes each: model u16, then
// the big-left, big-right, small-left and small-right texture ids; located by 0x80232730 via
// r13-0x7614) and async-loads the texture from chara_big.fsys (group 0x5C3; chara_small.fsys,
// 0x5C4, only for the four-slot tag layout). A model missing from the table falls back to
// record 1, Michael: the protagonist head the field saw on both sides with default picks,
// because unpinned sides still hold the game's pre-battle TIDs when the preview loads. The
// table's models, decoded from a clean GXXE01 disc: Michael (variant 1), the six GBA players
// and twenty story trainers, each with its own charaface_big_l/r art. Michael's other
// variants are not in it (they would get the fallback, the wrong outfit). The art is read
// from the player's own disc; nothing is written beyond the TID pins the pick already makes.
constexpr bool ModelHasPreviewPortrait(int model_id)
{
  switch (model_id)
  {
  case 0x01:  // Michael (variant 1)
  case 0x04: case 0x05: case 0x06: case 0x07: case 0x08: case 0x09:  // GBA players
  case 0x16: case 0x19: case 0x1B: case 0x24: case 0x25: case 0x26: case 0x27:
  case 0x28: case 0x2C: case 0x2D: case 0x2F: case 0x30: case 0x31: case 0x32:
  case 0x37: case 0x38: case 0x39: case 0x3B: case 0x3C: case 0x3F:
    return true;
  default:
    return false;
  }
}

// Model id -> bust class (1 FRLG-m, 2 FRLG-f, 3 RS-m, 4 RS-f, 5 E-m, 6 E-f).
// Only the six GBA player models have bust widgets in the connection menu;
// anything else returns 0 = no bust remap (battle model still changes).
constexpr int ModelBustClass(int model_id)
{
  switch (model_id)
  {
  case 0x07: return 1;  // Red (FireRed/LeafGreen)
  case 0x06: return 2;  // Leaf (FireRed/LeafGreen)
  case 0x09: return 3;  // Brendan (Ruby/Sapphire)
  case 0x08: return 4;  // May (Ruby/Sapphire)
  case 0x05: return 5;  // Brendan (Emerald)
  case 0x04: return 6;  // May (Emerald)
  default: return 0;
  }
}

// VS-mode battle music: pin the static staBGM_tunaide table in start.dol data
// (three identical consecutive slots). VERIFIED against a clean GXXE01
// main.dol: the DOL data section loading at 0x802EA020 holds, at file offset
// 0x2E7F0C = 0x802EAF0C, the u32 BE sequence 000004F3 000004F3 000004F3 --
// three identical stride-4 slots, vanilla value 0x4F3 = 1267 =
// stm_bgm_tool_minnade.fsys, the multiplayer-mode BGM family. That confirms
// the address, the u32 encoding below, and that the third write ends before
// the neighbouring data at +0x0C. (The old prediction of 0x5DB for the
// vanilla value was wrong; irrelevant, since "game default" never writes it.)
// Story battles carry their own BGM id in their common.rel record and never
// read this table, so the pick cannot bleed into a story save.
constexpr u32 MUSIC_LINES[] = {
    0x042EAF0C,  // 32-bit write: staBGM_tunaide[0] @ 0x802EAF0C
    0x042EAF10,  // 32-bit write: staBGM_tunaide[1] @ 0x802EAF10
    0x042EAF14,  // 32-bit write: staBGM_tunaide[2] @ 0x802EAF14
};

// Battle location: the four GBA-link battle records in the resident common_rel
// image (base 0x80B18DC0; record i = 0x80B1CDE0 + i*0x3C, battlefield index at
// +0x06, u16). Records 5-8 are only consumed by the type-11 GBA-link flow --
// story mode never reads them -- and the AR engine re-applies these every
// frame, which kills any ordering race against the game's own one-shot writes.
// All four are written so the venue holds for every battle style. Derived in
// this repo (scratchpad/dump_battles.py); engine path GetBattleRecord
// (0x801F19CC) -> lhz+6 -> GetBattleField (0x801F5E64).
// The record's own BGM field lives at +0x10 -- deliberately untouched here, so
// venue and music choices stay independent.
constexpr u32 VENUE_LINES[] = {
    0x02B1CF12,  // 16-bit write: link_battle record 5 (+0x06) -- single 6v6, the OU record
    0x02B1CF4E,  // 16-bit write: link_battle record 6 (+0x06) -- double, 2 mons
    0x02B1CF8A,  // 16-bit write: link_battle record 7 (+0x06) -- double 6v6
    0x02B1CFC6,  // 16-bit write: link_battle record 8 (+0x06) -- tag 2v2
};

// ---------------------------------------------------------------------------
// ID tables (see the tier note in BattleCustomizer.h)
// ---------------------------------------------------------------------------

// Trainer models: every valid id in 0x01..0x43 except 0x0A. 0x00 ("none") and
// 0x0A ("noTrainer") have no model file (expect invisible trainer or hang) and
// ids >= 0x44 read past the model table -- all excluded by omission.
// tested-safe = the six GBA player models, served natively by the link flow's
// TID switch (pure data pin); experimental = everything else -- reachable only
// through the Tier-2 arm patch, and whether the link scene's people archive
// can load these models at all is not yet device-verified.
constexpr StyleOption MODELS[] = {
    {0x01, "Michael (variant 1)", Tier::Experimental},
    {0x02, "Michael (variant 2, Snag Machine)", Tier::Experimental},
    {0x03, "Michael (variant 2)", Tier::Experimental},
    {0x04, "May (Emerald)", Tier::TestedSafe},
    {0x05, "Brendan (Emerald)", Tier::TestedSafe},
    {0x06, "Leaf (FireRed/LeafGreen)", Tier::TestedSafe},
    {0x07, "Red (FireRed/LeafGreen)", Tier::TestedSafe},
    {0x08, "May (Ruby/Sapphire)", Tier::TestedSafe},
    {0x09, "Brendan (Ruby/Sapphire)", Tier::TestedSafe},
    {0x0B, "Cipher Peon (female)", Tier::Experimental},
    {0x0C, "Cipher Peon (male A)", Tier::Experimental},
    {0x0D, "Cipher Peon (male B)", Tier::Experimental},
    {0x0E, "Cipher Peon (male C)", Tier::Experimental},
    {0x0F, "Resix (Hexagon Bros, red)", Tier::Experimental},
    {0x10, "Blusix (Hexagon Bros, blue)", Tier::Experimental},
    {0x11, "Browsix (Hexagon Bros, brown)", Tier::Experimental},
    {0x12, "Yellosix (Hexagon Bros, yellow)", Tier::Experimental},
    {0x13, "Purpsix (Hexagon Bros, purple)", Tier::Experimental},
    {0x14, "Greesix (Hexagon Bros, green)", Tier::Experimental},
    {0x15, "Cipher Admin Lovrina", Tier::Experimental},
    {0x16, "Sailor", Tier::Experimental},
    {0x17, "Thug Zook", Tier::Experimental},
    {0x18, "Cipher Admin Ardos", Tier::Experimental},
    {0x19, "Matron", Tier::Experimental},
    {0x1A, "Grand Master Greevil", Tier::Experimental},
    {0x1C, "Cipher Admin Eldes", Tier::Experimental},
    {0x1D, "Cipher Admin Gorigan", Tier::Experimental},
    {0x1E, "Snagem Head Gonzap", Tier::Experimental},
    {0x1F, "Super Trainer (female A)", Tier::Experimental},
    {0x20, "Super Trainer (female B)", Tier::Experimental},
    {0x21, "Vander", Tier::Experimental},
    {0x22, "Super Trainer (male B)", Tier::Experimental},
    {0x23, "Super Trainer (male C)", Tier::Experimental},
    {0x24, "Hunter", Tier::Experimental},
    {0x25, "Beauty", Tier::Experimental},
    {0x26, "Casual Dude", Tier::Experimental},
    {0x27, "Fun Old Man", Tier::Experimental},
    {0x28, "Curmudgeon", Tier::Experimental},
    {0x2B, "Miror B.", Tier::Experimental},
    {0x2C, "Bodybuilder (female)", Tier::Experimental},
    {0x2D, "Bodybuilder (male)", Tier::Experimental},
    {0x2E, "Mt. Battle Master Battlus", Tier::Experimental},
    {0x2F, "Casual Guy", Tier::Experimental},
    {0x30, "Researcher", Tier::Experimental},
    {0x31, "Rider", Tier::Experimental},
    {0x32, "Navigator", Tier::Experimental},
    {0x33, "Pre Gym Leader Justy", Tier::Experimental},
    {0x34, "Team Snagem Grunt (A)", Tier::Experimental},
    {0x35, "Team Snagem Grunt (B)", Tier::Experimental},
    {0x36, "Chobin", Tier::Experimental},
    {0x37, "Chaser (female A)", Tier::Experimental},
    {0x38, "Chaser (female B)", Tier::Experimental},
    {0x39, "Chaser (male)", Tier::Experimental},
    {0x3A, "Cail", Tier::Experimental},
    {0x3B, "Cooltrainer (female)", Tier::Experimental},
    {0x3C, "Cooltrainer (male)", Tier::Experimental},
    {0x3D, "Cipher Admin Snattle", Tier::Experimental},
    {0x3E, "Willie", Tier::Experimental},
    {0x3F, "Worker", Tier::Experimental},
    {0x42, "Michael (variant 3, Snag Machine)", Tier::Experimental},
    {0x43, "Michael (variant 3)", Tier::Experimental},
    // Non-battling NPCs in vanilla XD (battle animation set unverified), plus
    // the giant-mech-scale Robo Groudon and the robed Greevil variant.
    {0x1B, "Newscaster", Tier::Experimental},
    {0x29, "Eagun", Tier::Experimental},
    {0x2A, "Robo Groudon (Chobin)", Tier::Experimental},
    {0x40, "Cipher Peon holding Professor Krane", Tier::Experimental},
    {0x41, "Grand Master Greevil (robed)", Tier::Experimental},
};

// Battle music. tested-safe = looping battle-context streams the game itself
// plays in battles; experimental = looping non-battle BGM, should loop fine in
// battle but unverified in the VS context. Non-looping jingles/stingers, cry
// SFX and archive containers are excluded by omission -- a non-looping pick
// would leave the battle permanently silent. 1499 (stm_bgm_tool_battle, the
// predicted stock VS theme) is deliberately NOT listed: it is what "Game
// default" already plays, and the vanilla value must never be written.
// Display names are best-effort stem translations; finalize EVERY label with a
// listening pass through the selector before release.
// Placeholder streams are excluded too. An id reaches its file through
// common.rel's sound records (*0x804E8A24 + id*12, stream index at +6) and
// stream table (*0x804E8844 + index*12, fsys group id at +0). Thirty of the
// disc's 128 stm_*.fsys archives hold one identical 0.41 s non-looping clip
// instead of music, so a pick that resolves to one plays a blip and then
// nothing for the whole battle (field-confirmed on 1315 and on id 7). Removed
// on that evidence: 1313 XD_battle1, 1314 XD_battle1b, 1315 XD_battle6, 1240
// B_ore, 1066 life, 1131 ev_trouble, 1 02snowfreak32, 5 01Latin_st32 and 6
// 05Keio2_azuchi32. A saved pick of a removed id fails IsValidMusicId and
// falls back to the game default.
// "No music": the VS BGM selector (0x8004D580) hands staBGM_tunaide[n] to a
// null-guarded setter with no range check, and the streamed-voice starter
// (0x801871B4) tests the stored id against ZERO before touching the GSDVD
// stream table -- id 0 is the engine's own "start nothing" sentinel: no
// stream, no fault, cries/hit SFX unaffected (they go through MusyX, a
// separate table). The table id is kept OUTSIDE u16 range so it can never
// collide with a real stream id or with 0 (= "Game default" in the pickers);
// GenerateCodeBlock maps it to the written value 0. Requested by a community
// player; the old silent "Event Theme" pick was removed for the same effect
// with none of the guarantees.
constexpr int MUSIC_SILENT_ID = 0x10000;

// The story battle themes are named by who the game itself plays them against (common.rel's
// battle records against DeckData_Story's trainer models): 1127 every ordinary trainer, 1128 every
// Cipher Peon, 1407 the Cipher Admins and Gonzap. 1316 (stm_bgm_XD_battle8) no story battle uses.
constexpr StyleOption MUSICS[] = {
    {MUSIC_SILENT_ID, "No music (silent battle)", Tier::TestedSafe},
    {1316, "XD Battle 8", Tier::TestedSafe},
    {1127, "Trainer Battle", Tier::TestedSafe},
    {1128, "Cipher Peon Battle", Tier::TestedSafe},
    {1407, "Cipher Admin Battle", Tier::TestedSafe},
    {1318, "Colosseum Round 1", Tier::TestedSafe},
    {1319, "Colosseum Round 2", Tier::TestedSafe},
    {1320, "Colosseum Round 3", Tier::TestedSafe},
    {1321, "Colosseum Round 4", Tier::TestedSafe},
    {1241, "Pyrite Battle", Tier::TestedSafe},
    {1242, "Realgam Battle", Tier::TestedSafe},
    {1243, "Citadark Battle", Tier::TestedSafe},
    {1390, "Miror B. Battle", Tier::TestedSafe},
    {1251, "Final Battle (Greevil)", Tier::TestedSafe},
    {1252, "Shadow Lugia Battle", Tier::TestedSafe},
    {1264, "Battle Bingo", Tier::TestedSafe},
    {1265, "Battle Sim", Tier::TestedSafe},
    {1293, "Pokespot Battle", Tier::TestedSafe},
    {1410, "Willie Battle", Tier::TestedSafe},
    // Field-tested in VS battles (2026-09).
    {1068, "Mt. Battle", Tier::TestedSafe},
    {1370, "Gateon Port 2", Tier::TestedSafe},
    {1485, "Battle Now 2", Tier::TestedSafe},
    {1132, "Greevil Encounter", Tier::TestedSafe},
    {1088, "Miror B. Theme", Tier::TestedSafe},
    // Looping non-battle BGM (locations, themes, menus).
    {1075, "Pokemon Center", Tier::Experimental},
    {1070, "Gateon Port", Tier::Experimental},
    {1124, "HQ Lab", Tier::Experimental},
    {1292, "S.S. Libra", Tier::Experimental},
    {1317, "Snagem Hideout", Tier::Experimental},
    {1341, "Citadark Isle", Tier::Experimental},
    {1409, "Cipher Lab", Tier::Experimental},
    {1129, "Purify Chamber", Tier::Experimental},
    {1468, "Orre Colosseum Lobby", Tier::Experimental},
    {1471, "Greevil Theme", Tier::Experimental},
    {1486, "Gonzap Theme", Tier::Experimental},
    {1362, "Lugia Theme", Tier::Experimental},
    {1419, "Title Theme", Tier::Experimental},
    {1266, "Battle Now Menu", Tier::Experimental},
    {1267, "Group Battle Menu", Tier::Experimental},
    {1133, "World Map", Tier::Experimental},
    {1193, "Mt. Battle Rest Area", Tier::Experimental},
    {1194, "Mt. Battle Reception", Tier::Experimental},
    {1126, "Krabby Club", Tier::Experimental},
    {1343, "Bingo Lobby", Tier::Experimental},
    {1342, "Pokespot", Tier::Experimental},
    {1291, "Kaminko's Manor 2", Tier::Experimental},
    {4, "Kaminko's Manor", Tier::Experimental},
    {1412, "Mecha Theme 2", Tier::Experimental},
    {1371, "Chiriru Theme", Tier::Experimental},
    {1383, "Music Player 1", Tier::Experimental},
    {1384, "Music Player 2", Tier::Experimental},
    {1067, "Darkside 4", Tier::Experimental},
    {1074, "Darkside", Tier::Experimental},
    {1071, "Outskirt Stand", Tier::Experimental},
    {1072, "Saint Theme", Tier::Experimental},
    // Looping event (ev_*) streams. Named from the game's own stream file names where those say
    // what the scene is (stm_bgm_ev_6brothers, stm_bgm_ev_mechagradon, stm_bgm_relive_ceremony);
    // the rest keep their id until someone has listened to them.
    {1130, "Event Theme 1130", Tier::Experimental},
    {1297, "Robo Groudon Event", Tier::Experimental},
    {1361, "Event Theme 1361", Tier::Experimental},
    {1363, "Event Theme 1363", Tier::Experimental},
    {1391, "Event Theme 1391", Tier::Experimental},
    {1408, "Hexagon Bros", Tier::Experimental},
    {1411, "Event Theme 1411", Tier::Experimental},
    {1448, "Purification Ceremony", Tier::Experimental},
    {1449, "Event Theme 1449", Tier::Experimental},
    {1450, "Event Theme 1450", Tier::Experimental},
    {1469, "Event Theme 1469", Tier::Experimental},
    {1470, "Event Theme 1470", Tier::Experimental},
    // The low-id block (unused/leftover LOOPING STREAMS -- ids 1-6 are all
    // classified as streams in the original archive research, re-checked
    // 2026-08). Id 7 ("Shadow Event") is deliberately ABSENT: the research
    // classified it as a sequenced-archive CONTAINER, the excluded class
    // (sequenced/ME/jingle data, not a looping stream), and it slipped into
    // this tier anyway; a field report confirmed picking it plays no music at
    // all. Excluded by omission, exactly like the jingles. The re-check found
    // no other excluded-class entries in the experimental tier: everything
    // above is a looping stm_* / ev_* stream per the same classification.
    {2, "Shinpi (unused)", Tier::Experimental},
    {3, "Tretre (unused)", Tier::Experimental},
};

// Battle locations (battlefield-table indices). tested-safe = the retail VS
// colosseum pool; experimental = colosseum rooms the retail pool never offers
// plus story battle maps (outdoor/cave/water rooms alter Nature Power /
// Camouflage / Secret Power terrain -- test once if strict OU parity
// matters). Index 0 (null staging entry), the story/staging duplicates and
// anything >= 66 (GetBattleField returns NULL -> venue 0 -> hang risk) are
// excluded by omission. "Game default" (absent) is stock Pyrite Colosseum.
constexpr StyleOption VENUES[] = {
    {36, "Pyrite Colosseum", Tier::TestedSafe},
    {37, "Mt. Battle Colosseum", Tier::TestedSafe},
    {38, "Realgam Colosseum", Tier::TestedSafe},
    // Field-tested in VS battles (2026-09); still alters Nature Power etc.
    {53, "HQ Lab grounds", Tier::TestedSafe},
    {57, "Rock Pokespot", Tier::TestedSafe},
    {7, "Phenac City streets", Tier::TestedSafe},
    {23, "Mt. Battle clouds", Tier::TestedSafe},
    // Colosseums outside the retail VS pool.
    {35, "Phenac Colosseum", Tier::Experimental},
    {39, "Orre Colosseum", Tier::Experimental},
    // Story battle maps; 54 is the best non-colosseum bet (the game's own demo
    // battles stage there).
    {54, "Gateon Port docks", Tier::Experimental},
    {5, "Outskirt Stand", Tier::Experimental},
    {9, "Phenac Pre Gym", Tier::Experimental},
    {8, "Phenac house interior", Tier::Experimental},
    {10, "Pyrite Town streets", Tier::Experimental},
    {11, "Pyrite building", Tier::Experimental},
    {12, "Pyrite cave (Miror B. hideout)", Tier::Experimental},
    {14, "Agate Village", Tier::Experimental},
    {15, "Agate cave", Tier::Experimental},
    {16, "Relic Shrine", Tier::Experimental},
    {17, "Cipher Lab grounds", Tier::Experimental},
    {18, "Cipher Lab B1", Tier::Experimental},
    {41, "Cipher Lab garage", Tier::Experimental},
    {19, "Mt. Battle entrance", Tier::Experimental},
    {20, "Mt. Battle lobby", Tier::Experimental},
    {21, "Mt. Battle valley", Tier::Experimental},
    {22, "Mt. Battle magma zone", Tier::Experimental},
    {42, "S.S. Libra deck", Tier::Experimental},
    {24, "Realgam dome", Tier::Experimental},
    {25, "Realgam Tower hall", Tier::Experimental},
    {64, "Battle Bingo hall", Tier::Experimental},
    {43, "Cipher Key Lair 1F", Tier::Experimental},
    {44, "Cipher Key Lair roof", Tier::Experimental},
    {63, "Cipher Key Lair dome", Tier::Experimental},
    {45, "Cipher Key Lair grounds", Tier::Experimental},
    {46, "Citadark dome 2F", Tier::Experimental},
    {47, "Citadark dome B1", Tier::Experimental},
    {48, "Citadark fort", Tier::Experimental},
    {49, "Citadark outer dome", Tier::Experimental},
    {50, "Citadark shore", Tier::Experimental},
    {52, "Pokemon HQ Lab", Tier::Experimental},
    {55, "Gateon lighthouse top", Tier::Experimental},
    {56, "Kaminko's manor grounds", Tier::Experimental},
    {34, "Snagem Hideout", Tier::Experimental},
    {58, "Oasis Pokespot", Tier::Experimental},
    {59, "Cave Pokespot", Tier::Experimental},
};

const StyleOption* FindOption(std::span<const StyleOption> table, int id)
{
  for (const StyleOption& option : table)
  {
    if (option.id == id)
      return &option;
  }
  return nullptr;
}

// ---------------------------------------------------------------------------
// Session state
// ---------------------------------------------------------------------------

std::mutex s_mutex;
// The guest's submitted model, already validated. Overwritten (or reset) by
// every TeamData arrival; wins over the host's fallback dropdown.
std::optional<int> s_guest_model;
// The user's MAIN_ENABLE_CHEATS value from before PrepareForStart first
// reconciled it for this session (the flag is DERIVED state during an XD
// session: on iff the style/rules block or the OU format needs the AR engine).
// Set once per session on the first reconciliation that changes the flag;
// EndSession writes it back, so a desktop user's global cheats preference for
// other games survives XD sessions unchanged.
std::optional<bool> s_cheats_before;
// A watched battle's looks (SetStartSelection).
std::optional<Selection> s_start_selection;
// Whether the most recent RegenerateIni left a non-empty block in the file.
bool s_block_active = false;
// True between BeginSession and EndSession -- i.e. a netplay room owns the
// lifecycle. A solo boot has no room, so its cleanup rides the emulation
// state hook instead, and that hook must stand down while a room is open
// (in netplay the game stopping does not mean the session is over).
bool s_netplay_session = false;

// Into the per-session GBA detect log -- the file testers already know how to
// hand over. GBADetectLog only exists in mGBA builds (same guard TeamInjector's
// cleanup line uses; an unguarded call here is a link error with USE_MGBA=OFF).
void LogNote(const std::string& line)
{
#ifdef HAS_LIBMGBA
  GBADetectLog::NoteBoot(line);
#else
  (void)line;
#endif
}

std::string LocalIniPath()
{
  return File::GetUserPath(D_GAMESETTINGS_IDX) + std::string(GAME_INI_NAME);
}

void AppendLine(std::string* block, u32 addr_word, u32 value_word)
{
  if (!block->empty())
    block->push_back('\n');
  *block += fmt::format("{:08X} {:08X}", addr_word, value_word);
}

// Hide one bust class's two widgets (all five language sub-records): the same lines as
// GenerateCodeBlock's hide.
void AppendBustHide(std::string* block, int bust_class)
{
  for (u32 m = 0; m < 5; m++)
  {
    AppendLine(block, BustWhWordAddr(BUST_WIDGET_A[bust_class], m), 0);
    AppendLine(block, BustWhWordAddr(BUST_WIDGET_B[bust_class], m), 0);
  }
}

// Remove every line of ours from a section's line list. For [ActionReplay]
// that means the "$OrreLink Battle Style" name line plus everything up to the
// next "$" name (or the section end); for the enabled/disabled sections it is
// a single exact name line. Comparison ignores surrounding whitespace only --
// user comments and codes are preserved byte for byte.
std::vector<std::string> WithoutStyleBlock(const std::vector<std::string>& lines)
{
  std::vector<std::string> kept;
  kept.reserve(lines.size());
  bool in_ours = false;
  for (const std::string& line : lines)
  {
    const std::string_view trimmed = StripWhitespace(line);
    if (trimmed == STYLE_CODE_LINE)
    {
      in_ours = true;
      continue;
    }
    if (in_ours && !trimmed.empty() && trimmed[0] == '$')
      in_ours = false;
    if (!in_ours)
      kept.push_back(line);
  }
  return kept;
}

std::vector<std::string> WithoutExactLine(const std::vector<std::string>& lines,
                                          std::string_view target)
{
  std::vector<std::string> kept;
  kept.reserve(lines.size());
  for (const std::string& line : lines)
  {
    if (StripWhitespace(line) != target)
      kept.push_back(line);
  }
  return kept;
}

// SetLines, or drop the section entirely when nothing of substance remains --
// so an all-default regenerate leaves the user's file as clean as it found it.
void StoreSection(Common::IniFile* ini, std::string_view section, std::vector<std::string> lines)
{
  bool only_blank = true;
  for (const std::string& line : lines)
  {
    if (!StripWhitespace(line).empty())
    {
      only_blank = false;
      break;
    }
  }
  if (only_blank)
    ini->DeleteSection(section);
  else
    ini->SetLines(section, std::move(lines));
}
}  // namespace

std::span<const StyleOption> ModelTable()
{
  return MODELS;
}

std::span<const StyleOption> MusicTable()
{
  return MUSICS;
}

std::span<const StyleOption> VenueTable()
{
  return VENUES;
}

bool IsValidModelId(int id)
{
  return FindOption(MODELS, id) != nullptr;
}

bool IsValidMusicId(int id)
{
  return FindOption(MUSICS, id) != nullptr;
}

bool IsValidVenueId(int id)
{
  return FindOption(VENUES, id) != nullptr;
}

bool ModelHasPortrait(int model_id)
{
  // The models the team preview has art for (see ModelHasPreviewPortrait). The
  // connection-screen bust is narrower: only the six GBA player models.
  return ModelHasPreviewPortrait(model_id);
}

std::string GenerateCodeBlock(std::optional<int> p1_model, std::optional<int> p2_model,
                              std::optional<int> bgm, std::optional<int> venue, int p1_class,
                              int p2_class, bool hide_default_busts)
{
  // Each field independently: an id that fails validation is treated as absent
  // (fall back, never clamp -- an out-of-table model id dereferences garbage
  // past trainer_pkx_data, an out-of-table venue can hang the battle load).
  const bool p1 = p1_model && IsValidModelId(*p1_model);
  const bool p2 = p2_model && IsValidModelId(*p2_model);
  const bool music = bgm && IsValidMusicId(*bgm);
  const bool location = venue && IsValidVenueId(*venue);

  std::string block;
  if (!p1 && !p2 && !music && !location && !hide_default_busts)
    return block;  // genuine game default: no code at all
  // hide_default_busts alone still builds a block: a format session with
  // all-default cosmetic picks -- exactly the field-reported case -- must
  // emit the guard line plus the class-0 bust zeroes, or the fix (and the
  // guard preceding the appended format lines) silently no-ops.

  // Guard line first: "00000000 40000000" is the AR full terminator. On the
  // host -- where this runs as its own fresh code -- it is a no-op (Dolphin
  // logs it as an unsupported zero code and moves on), but a GUEST executes
  // every synced code merged into ONE "Synced Codes" stream, where an
  // all-lines-until conditional leaked by an earlier code would otherwise
  // swallow our writes. The terminator closes any such scope. Our own lines
  // are unconditional 04/02 writes, so nothing here can leak forward either.
  AppendLine(&block, 0x00000000, 0x40000000);

  // Each side independently: a GBA player model is a pure TID pin (Tier 1);
  // any other model routes the side through a fixed Emerald arm and patches
  // that arm's li (Tier 2). When only ONE side takes the Tier-2 route, the
  // other side's TID is pinned to its bundled-save natural value too, so a
  // same-gender custom save cannot wander into the patched arm and wear the
  // wrong model.
  // A Tier-1 pick whose natural TID IS the other side's patched arm (May
  // (Emerald) 0x138E on side 0 against a Tier-2 pick on side 1, or Brendan
  // (Emerald) 0x138D on side 1 against one on side 0) would resolve through
  // that arm and wear the other side's model, so it takes its own arm
  // instead, patched to its own id. Only one side can need this: it needs
  // the other side to be Tier 2 already.
  const bool p1_tier2 = p1 && GbaModelTid(*p1_model) == 0;
  const bool p2_tier2 = p2 && GbaModelTid(*p2_model) == 0;
  const bool p1_arm = p1_tier2 || (p1 && p2_tier2 && GbaModelTid(*p1_model) == TID_ARM_P2);
  const bool p2_arm = p2_tier2 || (p2 && p1_tier2 && GbaModelTid(*p2_model) == TID_ARM_P1);
  // Each side's pinned TID; 0 = not pinned (the game's own TID stays).
  const u16 tid1 = p1 ? (p1_arm ? TID_ARM_P1 : GbaModelTid(*p1_model)) : (p2_arm ? TID_ARM_P1 : 0);
  const u16 tid2 = p2 ? (p2_arm ? TID_ARM_P2 : GbaModelTid(*p2_model)) : (p1_arm ? TID_ARM_P2 : 0);
  if (tid1 != 0)
  {
    for (const u32 addr : MODEL_TID_P1_LINES)
      AppendLine(&block, addr, tid1);
  }
  if (tid2 != 0)
  {
    for (const u32 addr : MODEL_TID_P2_LINES)
      AppendLine(&block, addr, tid2);
  }
  if (p1_arm)
    AppendLine(&block, MODEL_ARM_P1_LINE, PPC_LI_R3 | (static_cast<u32>(*p1_model) & 0xFF));
  if (p2_arm)
    AppendLine(&block, MODEL_ARM_P2_LINE, PPC_LI_R3 | (static_cast<u32>(*p2_model) & 0xFF));

  // Bust remap, per side: only for the six GBA player models, only when the
  // side's save class is known, differs from the picked class, and does not
  // collide with the other side's table slot (same class on both saves would
  // make the two sides' writes fight over one entry -- skip both, bust stays
  // vanilla, and the log's ar dump shows the absence).
  {
    const int w1 = p1 ? ModelBustClass(*p1_model) : 0;
    const int w2 = p2 ? ModelBustClass(*p2_model) : 0;
    const bool classes_collide = p1_class != 0 && p1_class == p2_class;
    if (w1 != 0 && p1_class >= 1 && p1_class <= 6 && w1 != p1_class && !classes_collide)
    {
      AppendLine(&block, BUST_TABLE_A + 4 * static_cast<u32>(p1_class), BUST_A_BY_CLASS[w1]);
      AppendLine(&block, BUST_TABLE_B + 4 * static_cast<u32>(p1_class), BUST_B_BY_CLASS[w1]);
    }
    if (w2 != 0 && p2_class >= 1 && p2_class <= 6 && w2 != p2_class && !classes_collide)
    {
      AppendLine(&block, BUST_TABLE_A + 4 * static_cast<u32>(p2_class), BUST_A_BY_CLASS[w2]);
      AppendLine(&block, BUST_TABLE_B + 4 * static_cast<u32>(p2_class), BUST_B_BY_CLASS[w2]);
    }

    // A pick with NO portrait (w == 0 while a model IS picked): hide that
    // side's bust rather than showing the protagonist over a Miror B battle.
    // Zero the crop size on the class's two widgets, all five language
    // sub-records. Collision rule as above: same class on both saves shares
    // the widgets, so stand down unless BOTH sides want them hidden.
    const bool p1_hide = p1 && w1 == 0 && p1_class >= 1 && p1_class <= 6;
    const bool p2_hide = p2 && w2 == 0 && p2_class >= 1 && p2_class <= 6;
    const auto emit_hide = [&block](int cls) {
      for (u32 m = 0; m < 5; m++)
      {
        AppendLine(&block, BustWhWordAddr(BUST_WIDGET_A[cls], m), 0);
        AppendLine(&block, BustWhWordAddr(BUST_WIDGET_B[cls], m), 0);
      }
    };
    // No collision: each side hides its own class. Collision (shared class):
    // hide only when BOTH sides are bustless, emitted once.
    bool any_hide = false;
    if (p1_hide && (!classes_collide || p2_hide))
    {
      emit_hide(p1_class);
      any_hide = true;
    }
    if (p2_hide && !classes_collide)
    {
      emit_hide(p2_class);
      any_hide = true;
    }
    // Class 0 rides along with any hide OR any format pin: the column-0
    // GC-protagonist bust is every bust widget's compile-time DEFAULT record
    // (verified: all sixteen bust descriptors default to 0x201/0x208), so a
    // widget drawn before its per-class re-crop -- the team preview screen
    // does this -- shows the protagonist even though no class ever selected
    // it. The complete-image scan proved these fourteen records are the ONLY
    // path to the bust atlas, so zeroing class 0 closes the last surface.
    // With a format pinned the session is GBA-vs-GBA by construction, where
    // that default head is ALWAYS wrong (field report: both preview sides
    // showed the protagonist with default picks) -- so formats hide it
    // unconditionally. A genuine GC-vs-GBA session (where column 0 is a real
    // player's bust) never gets these lines: no format pin, no hide.
    //
    // The preview mugshot is a different system (see ModelHasPreviewPortrait): each side
    // shows the table art for the model its TID resolves to, the same model the battle
    // draws. That head is right when the side's TID is pinned and its model has art. The
    // skip is one text patch for both sides, so it stays unless both heads are right.
    const auto preview_model = [&](u16 tid) -> int {
      if (tid == 0)
        return -1;  // unpinned: the Michael fallback
      if (tid == TID_ARM_P1 && p1_arm)
        return *p1_model;
      if (tid == TID_ARM_P2 && p2_arm)
        return *p2_model;
      for (int model = 0x04; model <= 0x09; model++)
      {
        if (GbaModelTid(model) == tid)
          return model;
      }
      return -1;
    };
    const bool preview_heads_right = ModelHasPreviewPortrait(preview_model(tid1)) &&
                                     ModelHasPreviewPortrait(preview_model(tid2));
    if (any_hide || hide_default_busts)
    {
      emit_hide(0);
      // Same trigger, one line: skip the preview mugshot drawer entirely (see
      // PREVIEW_DRAWER_SKIP_LINE above), unless both preview heads are right.
      if (!preview_heads_right)
        AppendLine(&block, PREVIEW_DRAWER_SKIP_LINE, PREVIEW_DRAWER_SKIP_VALUE);
    }
  }
  if (music)
  {
    // Three identical u32 slots (primary encoding; see MUSIC_LINES). The
    // silent pick writes 0 (see MUSIC_SILENT_ID); everything else is a u16
    // stream id.
    const u32 value = *bgm == MUSIC_SILENT_ID ? 0u : (static_cast<u32>(*bgm) & 0xFFFF);
    for (const u32 addr : MUSIC_LINES)
      AppendLine(&block, addr, value);
  }
  if (location)
  {
    // All four link-battle records, 16-bit writes (value's upper half = fill
    // count 0, i.e. one write each; see VENUE_LINES).
    const u32 value = static_cast<u32>(*venue) & 0xFFFF;
    for (const u32 addr : VENUE_LINES)
      AppendLine(&block, addr, value);
    // VS-mode setup menu, stage row (menu global idx10 0x804349F4, bounded 0..6 by the
    // input handler 0x8007B520; >=7 crashes the sprite draw). Pinned to 6 -- the "random"
    // choice -- so the in-game picker cannot contradict the host's location: the game then
    // writes rand()%6 into rec+6 once at battle start (0x8004D45C), which the four lines
    // above overwrite every frame. idx11 (slide-anim "from", 0x804349F8) and the B-cancel
    // backup (0x80434A74) are pinned too so a left/right press slides and snaps back.
    // Never touch 0x80434B0C (blocks Start).
    constexpr u32 STAGE_ROW_RANDOM = 6;
    AppendLine(&block, 0x044349F4, STAGE_ROW_RANDOM);
    AppendLine(&block, 0x044349F8, STAGE_ROW_RANDOM);
    AppendLine(&block, 0x04434A74, STAGE_ROW_RANDOM);
    // Blank the "random" sprite so the row reads empty, the same signal as the blanked
    // Custom-1 rules name: sprite id 0x2D7's descriptor at 0x803001A8 + 0x2D7*0x48, five
    // language sub-records at +8 + lang*0xC, W/H word at +4 -> 0 draws nothing (the same
    // mechanism as the bust hides above).
    for (const u32 addr : {0x0430CE2Cu, 0x0430CE38u, 0x0430CE44u, 0x0430CE50u, 0x0430CE5Cu})
      AppendLine(&block, addr, 0);
  }
  return block;
}

std::string GenerateMultiModelLines(const SeatLooks& looks)
{
  std::array<bool, 4> picked{};
  bool any_pick = false;
  bool genders_known = true;
  for (size_t k = 0; k < looks.size(); ++k)
  {
    picked[k] = looks[k].model && IsValidModelId(*looks[k].model);
    any_pick |= picked[k];
    genders_known &= looks[k].gender == 0 || looks[k].gender == 1;
  }
  const auto pick_text = [&](size_t k) {
    if (picked[k])
      return fmt::format("{:#x}", *looks[k].model);
    return std::string(looks[k].model ? "invalid" : "default");
  };
  if (!any_pick || !genders_known)
  {
    for (size_t k = 0; k < looks.size(); ++k)
    {
      LogNote(fmt::format("battlestyle multi seat={} pick={} gender={}", k + 1, pick_text(k),
                          looks[k].gender));
    }
    LogNote(fmt::format("battlestyle multi models=off reason={}",
                        !any_pick ? "no-picks" : "save-unreadable"));
    return {};
  }

  // What each port wears: its pick, else its save's own trainer (Brendan or May, Emerald).
  std::array<u16, 4> natural{};
  std::array<int, 4> want{};
  for (size_t k = 0; k < looks.size(); ++k)
  {
    natural[k] = static_cast<u16>(EMERALD_NATURAL_TID + looks[k].gender);
    want[k] = picked[k] ? *looks[k].model : GbaTidModel(natural[k]);
  }

  // 1. A GBA player model keeps its own TID (seats wearing the same one share it).
  std::array<u16, 4> tid{};
  std::array<bool, GBA_TID_COUNT> claimed{};
  std::array<int, GBA_TID_COUNT> arm_model{};
  for (size_t k = 0; k < looks.size(); ++k)
  {
    if (const u16 own = GbaModelTid(want[k]); own != 0)
    {
      tid[k] = own;
      claimed[own - GBA_TID_FIRST] = true;
    }
  }
  // 2. Any other model shares an earlier seat's TID for the same model, else borrows a TID whose
  // own model nobody wears, of the same kind as the save (male 0x1389/8B/8D, female 0x138A/8C/8E)
  // when one is free, and that TID's arm is patched to the model. Six TIDs always cover four seats.
  for (size_t k = 0; k < looks.size(); ++k)
  {
    if (tid[k] != 0)
      continue;
    for (size_t j = 0; j < k; ++j)
    {
      if (want[j] == want[k])
      {
        tid[k] = tid[j];
        break;
      }
    }
    if (tid[k] != 0)
      continue;
    const u16 kind = natural[k] & 1;  // 0x1389, 0x138B, 0x138D are odd: male
    std::optional<u16> free_tid;
    for (u16 i = 0; i < GBA_TID_COUNT && !free_tid; ++i)
    {
      if (!claimed[i] && ((GBA_TID_FIRST + i) & 1) == kind)
        free_tid = static_cast<u16>(GBA_TID_FIRST + i);
    }
    for (u16 i = 0; i < GBA_TID_COUNT && !free_tid; ++i)
    {
      if (!claimed[i])
        free_tid = static_cast<u16>(GBA_TID_FIRST + i);
    }
    if (!free_tid)
    {
      LogNote("battlestyle multi models=off reason=no-free-tid");
      return {};
    }
    tid[k] = *free_tid;
    claimed[*free_tid - GBA_TID_FIRST] = true;
    arm_model[*free_tid - GBA_TID_FIRST] = want[k];
  }

  // Every port is pinned once any seat has a pick, so no save's own TID can land on a patched arm.
  std::string block;
  for (size_t k = 0; k < looks.size(); ++k)
    AppendLine(&block, MULTI_STAGING_TID_LINE + static_cast<u32>(k) * MULTI_RECORD_STRIDE, tid[k]);
  for (u16 i = 0; i < GBA_TID_COUNT; ++i)
  {
    if (arm_model[i] != 0)
    {
      AppendLine(&block, MODEL_ARM_BASE_LINE + 8u * i,
                 PPC_LI_R3 | (static_cast<u32>(arm_model[i]) & 0xFF));
    }
  }
  // Connection-screen busts are per class, not per seat (class 5 Emerald male, 6 Emerald female:
  // the class comes from the save, and a TID pin never moves it). A class is hidden when any seat
  // of that class wears something other than the class's own trainer.
  for (const int bust_class : {5, 6})
  {
    const u16 class_tid = static_cast<u16>(EMERALD_NATURAL_TID + (bust_class - 5));
    bool hide = false;
    for (size_t k = 0; k < looks.size(); ++k)
      hide |= natural[k] == class_tid && want[k] != GbaTidModel(class_tid);
    if (hide)
      AppendBustHide(&block, bust_class);
  }

  for (size_t k = 0; k < looks.size(); ++k)
  {
    const u16 i = static_cast<u16>(tid[k] - GBA_TID_FIRST);
    LogNote(fmt::format("battlestyle multi seat={} pick={} gender={} natural={:#x} tid={:#x} "
                        "arm={}",
                        k + 1, pick_text(k), looks[k].gender, natural[k], tid[k],
                        arm_model[i] != 0 ? fmt::format("{:#x}", arm_model[i]) :
                                            std::string("-")));
  }
  LogNote("battlestyle multi models=on");
  return block;
}

// The community formats' in-game rulesets, pinned into Custom 1. Design:
// instead of pinning individual clause bytes -- several of whose meanings are
// unverified -- the WHOLE 144-byte slot is written with one of the game's own
// stock tournament presets (main.dol preset table at file 0x2E7C08 +
// slot*0x90: slot 3 = Lv100, min 1 / max 100 / total 600; slot 2 = Lv50,
// min 1 / max 50 / total 300; both share every other byte, tournament marker
// at +0x08, all-zero tail -- verified by extracting both slots from a clean
// GXXE01 main.dol), with exactly one change: the u16 at +0x1A (entries, the
// low half of word 6) set to 4 for the Orre bring-6-pick-4 shapes or 3 for
// the Hoenn bring-6-pick-3 shapes. Every byte is the game's own tournament
// value, so no unverified meaning is ever guessed at. The rules screen's menu
// globals are pinned alongside so the selection is Double / Custom 1 and
// enforcement (GameCube-side entry validator, lha ruleset+0/+2) routes
// through the pinned slot. Do-not-pin findings from the field map are
// respected: never the getter's working buffer (rebuilt in-call), never
// ctx+0x10 (races the random venue roll); the venue stays on the
// field-proven record +0x06 pin.
constexpr u32 ORRE_MENU_GLOBAL_LINES[][2] = {
    {0x044349EC, 0x00000001},  // player layout = GBA vs GBA. The layout global IS the mode row:
                               // 0 = GC vs GBA, 1 = GBA vs GBA, 2/3 = tag (>= 2 forces tag at
                               // commit). Pinning 0 held the row on GC vs GBA and per-frame
                               // reverted any attempt to select GBA vs GBA -- the field bug.
                               // Value 1 verified against the layout table at 0x802EAA70 (ports
                               // {2,3}, matching this fork's SI config exactly) and the mode
                               // label atlas; layout 1 also skips the GC-pad presence gates, so
                               // no new refusal dialog becomes reachable.
    {0x044349FC, 0x00000003},  // rules choice = Custom 1 (save-backed slot the getter
                               // returns DIRECTLY for selections 3..5 -- the pin holds)
};
// Battle type is per SHAPE, so it is emitted separately from the shared
// globals above: Orre shapes battle Double (1 -> ctx+8 = 1 -> record 7),
// Hoenn shapes battle SINGLE (0 -- the constructor default, verified against
// the commit path: it composes cleanly with layout 1 and the Custom-1 pin,
// and the tag-forcing override only fires for layout >= 2).
constexpr u32 BATTLE_TYPE_GLOBAL = 0x044349F0;
constexpr u32 ORRE_RULESET_BASE = 0x044334C0;  // Custom 1: 0x80433310 + 3*144
// Stock preset slots with two deliberate edits applied at emit time / below:
// the entries word (index 6) is still at the STOCK value 6 -- the emitter
// patches its low half per format -- and word 7's high u16 (+0x1C, the ENTRY
// MODE) is zeroed from the stock 1. Entry mode is the decoded reason
// "entries" never bit: the effective-entries getter (0x8004cfe0) returns 6
// whenever +0x1C != 0 and only reads +0x1A (entries) when it is 0, while the
// rules SCREEN prints +0x1A either way -- hence the 1.5.0 field bug "shows 4,
// plays 6v6". With +0x1C = 0 the game's own pick-N flow runs and the whole
// chain enforces N (getter -> entry validator 0x8004b14c -> init 0x8004b210
// -> GBA reply handler -> marshaller), matching what the game's own
// default-custom builder writes (li 4 / sth +0x1A, li 0 -> +0x1C).
// Clause bytes (+0x0C..+0x13) are stock and were decoded: Species, Item,
// Sleep, Freeze and BOTH Self-KO halves are all ON in these values -- the
// game itself enforces them, no honor system needed. The per-item ban flags
// (+0x52..+0x71, all 0) CANNOT ban Soul Dew: the 32-entry bannable-item
// table (0x8032EB08) does not contain item 191 at all, and the game's
// hardcoded Soul Dew check lives only in the default-rules builder that
// custom slots bypass -- so Soul Dew stays app-side-enforced (the paste/
// host/submission gates), by structural necessity.
// Only words 0-1 differ between the two levels.
constexpr u32 RULESET_LV100_WORDS[36] = {
    0x00010064, 0x02580006, 0x00000002, 0x00000000, 0x01010001, 0xFFC4FFEC,
    0x01010006, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
};
constexpr u32 RULESET_LV50_WORDS[36] = {
    0x00010032, 0x012C0006, 0x00000002, 0x00000000, 0x01010001, 0xFFC4FFEC,
    0x01010006, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
};
constexpr int RULESET_ENTRIES_WORD = 6;  // u16 at +0x1A = low half of word 6
// The clause bytes, decoded (ruleset RE, 2026-08-30), as two words:
//   word 3 = +0x0C Species Clause, +0x0D Item Clause, +0x0E Sleep Clause,
//            +0x0F Freeze Clause. 0 = ON, nonzero = OFF.
//   word 4 = +0x10 Skill Swap allowed (1 = allowed), +0x11 Self-KO Clause,
//            Explosion half (1 = ON: the one INVERTED byte), +0x12 Self-KO
//            Clause, Destiny Bond/Perish Song half (0 = ON), +0x13 SonicBoom/
//            Dragon Rage allowed (1 = allowed).
// The stock preset words above (0x00000000, 0x01010001) are every clause ON.
// The stock "no clauses" preset (DOL slot 1) carries 0x01010101 / 0x01000101,
// which is where the OFF values below come from.
constexpr int RULESET_CLAUSE_WORD_A = 3;
constexpr int RULESET_CLAUSE_WORD_B = 4;
// Word 7's high u16 is the ENTRY MODE (+0x1C, see above).
constexpr int RULESET_ENTRY_MODE_WORD = 7;
// Doubles OU: Species ON, Item OFF, Sleep OFF, Freeze OFF.
constexpr u32 DOUBLES_OU_CLAUSE_WORD_A = 0x00010101;
// Doubles OU: Skill Swap allowed, Self-KO OFF (+0x11 = 0 because that byte is
// inverted, +0x12 = 1), SonicBoom/Dragon Rage allowed.
constexpr u32 DOUBLES_OU_CLAUSE_WORD_B = 0x01000101;
// The stock entry mode 1: the entry getter then returns 6, so all six battle
// and no pick-N screen runs.
constexpr u32 STOCK_ENTRY_MODE_WORD = 0x00010000;
// Word 5 = the two battle timers: s16 at +0x14 = MINUTES per game (the game's
// getter at 0x8004ce20 multiplies it by 60), s16 at +0x16 = SECONDS per turn
// (getter 0x8004cdfc). The sign is the switch: the rules screen negates a value
// to turn it OFF and the battle's enable wrappers (0x801f1cd8 / 0x801f1d28)
// require > 0. Stock 0xFFC4FFEC = 60 min / 20 s, both off. The battle reads
// the record LIVE through those getters (no copy at battle start), so the
// per-frame pin below is all it takes; the in-game rules screen renders one
// digit per cell, so values above 99 misdraw there -- the ranges below are the
// screen's own limits (up/down clamp 1..99 for the game, 10..99 for the turn).
constexpr int RULESET_TIMER_WORD = 5;
constexpr int TIMER_TURN_MIN_S = 10, TIMER_TURN_MAX_S = 99;
constexpr int TIMER_GAME_MIN_MIN = 1, TIMER_GAME_MAX_MIN = 99;

// The timer word to pin, or nullopt when the timer is off.
static std::optional<u32> TimerWord()
{
  {
    std::lock_guard lock(s_mutex);
    if (s_start_selection)
      return std::nullopt;
  }
  if (!Config::Get(Config::MAIN_XD_TIMER_ENABLED))
    return std::nullopt;
  const int turn_s = std::clamp(Config::Get(Config::MAIN_XD_TIMER_TURN_SECONDS),
                                TIMER_TURN_MIN_S, TIMER_TURN_MAX_S);
  const int game_min = std::clamp(Config::Get(Config::MAIN_XD_TIMER_GAME_MINUTES),
                                  TIMER_GAME_MIN_MIN, TIMER_GAME_MAX_MIN);
  return (static_cast<u32>(game_min) & 0xFFFFu) << 16 | (static_cast<u32>(turn_s) & 0xFFFFu);
}

static std::string TimerSummary()
{
  const std::optional<u32> word = TimerWord();
  if (!word)
    return "off";
  return fmt::format("{}s/{}min", *word & 0xFFFFu, *word >> 16);
}

// Multi (layout 3, XD's "GBA + GBA VS GBA + GBA"): the menu globals. Layout 3 is the four-GBA
// tag layout (>= 2 forces tag at commit); rules Custom 1 as for the 1v1 formats. The team
// combination (0x804349E4) is NOT pinned (1.7.6 pinned it to 0, so the picker snapped back): XD's
// picker (state 0xAC, after the team preview) resets it to option 0 on each visit and moves it on
// synced input, so every machine picks the same teams.
constexpr u32 MULTI_MENU_GLOBAL_LINES[][2] = {
    {0x044349EC, 0x00000003},  // player layout = GBA + GBA VS GBA + GBA
    {0x044349FC, 0x00000003},  // rules choice = Custom 1
};
// The optional preview-cancel pin (MAIN_XD_MULTI_PREVIEW_CANCEL_PIN): at 0x80079B64..7C the team
// preview ORs the four slots' pad words and cancels for everyone on B (0x20). mr r0,r3 keeps
// slot 0's word only and the two nops drop the ORs of the other three, so only Seat 1's B backs
// out.
constexpr u32 MULTI_PREVIEW_CANCEL_PIN_LINES[][2] = {
    {0x04079B70, 0x7C601B78},  // mr r0,r3
    {0x04079B78, 0x60000000},  // nop
    {0x04079B7C, 0x60000000},  // nop
};

std::string FormatRuleLines(StartKind kind)
{
  // Sleep/Freeze/Self-KO clauses ride the stock clause bytes in the preset
  // words above (all decoded ON -- the game itself enforces them);
  // species/item/ban clauses are enforced app-side by FormatRules. This pins
  // only what the in-game rules screen controls -- Double, the level preset,
  // and the entry count -- via the game's own tournament presets (see above).
  // The format matrix: Standard/Unlimited pin Lv100 (they differ only in the
  // app-side legality layer), Limited pins Lv50; Orre shapes enter 4, Hoenn
  // shapes enter 3. Doubles OU pins Lv100 doubles with all six battling (the
  // stock entry mode) and its own clause bytes. Realgam and Realgam Classic
  // pin exactly what Orre Colosseum pins, Pyrite and Phenac what Orre Limited
  // pins: their differences are all in the app-side legality layer.
  const int format = Config::Get(Config::MAIN_XD_FORMAT);
  if (format == FormatRules::FORMAT_MULTI)
  {
    if (kind != StartKind::Multi)
      return {};
    std::string lines;
    for (const auto& line : MULTI_MENU_GLOBAL_LINES)
      AppendLine(&lines, line[0], line[1]);
    const std::optional<u32> timer_word = TimerWord();
    for (size_t i = 0; i < 36; i++)
    {
      u32 word = RULESET_LV100_WORDS[i];
      if (i == RULESET_ENTRIES_WORD)
        word = (word & 0xFFFF0000u) | static_cast<u32>(FormatRules::MULTI_PICK);
      else if (i == RULESET_TIMER_WORD && timer_word)
        word = *timer_word;
      else if (FormatRules::MULTI_EXACTLY_THREE && i == RULESET_ENTRY_MODE_WORD)
        word = STOCK_ENTRY_MODE_WORD;  // three-mon teams, all three battle
      AppendLine(&lines, ORRE_RULESET_BASE + static_cast<u32>(4 * i), word);
    }
    if (Config::Get(Config::MAIN_XD_MULTI_PREVIEW_CANCEL_PIN))
    {
      for (const auto& line : MULTI_PREVIEW_CANCEL_PIN_LINES)
        AppendLine(&lines, line[0], line[1]);
    }
    if (timer_word)
      LogNote(fmt::format("battlestyle timer {} word={:08X}", TimerSummary(), *timer_word));
    return lines;
  }
  const u32* words = nullptr;
  u32 entries = 0;
  u32 battle_type = 1;  // Double (Orre shapes); Hoenn shapes override to Single
  bool doubles_ou = false;
  switch (format)
  {
  case FormatRules::FORMAT_ORRE_COLOSSEUM:
  case FormatRules::FORMAT_ORRE_UNLIMITED:
  case FormatRules::FORMAT_REALGAM:
  case FormatRules::FORMAT_REALGAM_CLASSIC:
    words = RULESET_LV100_WORDS;
    entries = 4;
    break;
  case FormatRules::FORMAT_ORRE_LIMITED:
  case FormatRules::FORMAT_PYRITE:
  case FormatRules::FORMAT_PHENAC:
    words = RULESET_LV50_WORDS;
    entries = 4;
    break;
  case FormatRules::FORMAT_HOENN_STADIUM:
  case FormatRules::FORMAT_HOENN_UNLIMITED:
    words = RULESET_LV100_WORDS;
    entries = 3;
    battle_type = 0;  // Single
    break;
  case FormatRules::FORMAT_HOENN_LIMITED:
    words = RULESET_LV50_WORDS;
    entries = 3;
    battle_type = 0;  // Single
    break;
  case FormatRules::FORMAT_DOUBLES_OU:
    words = RULESET_LV100_WORDS;
    entries = 6;
    doubles_ou = true;
    break;
  default:
    return {};  // Free / OU / unknown: no rules pin, sessions stay stock
  }

  std::string lines;
  for (const auto& line : ORRE_MENU_GLOBAL_LINES)
    AppendLine(&lines, line[0], line[1]);
  AppendLine(&lines, BATTLE_TYPE_GLOBAL, battle_type);
  const std::optional<u32> timer_word = TimerWord();
  for (size_t i = 0; i < 36; i++)
  {
    u32 word = words[i];
    if (i == RULESET_ENTRIES_WORD)
      word = (word & 0xFFFF0000u) | entries;
    else if (i == RULESET_TIMER_WORD && timer_word)
      word = *timer_word;
    else if (doubles_ou && i == RULESET_CLAUSE_WORD_A)
      word = DOUBLES_OU_CLAUSE_WORD_A;
    else if (doubles_ou && i == RULESET_CLAUSE_WORD_B)
      word = DOUBLES_OU_CLAUSE_WORD_B;
    else if (doubles_ou && i == RULESET_ENTRY_MODE_WORD)
      word = STOCK_ENTRY_MODE_WORD;
    AppendLine(&lines, ORRE_RULESET_BASE + static_cast<u32>(4 * i), word);
  }
  if (timer_word)
    LogNote(fmt::format("battlestyle timer {} word={:08X}", TimerSummary(), *timer_word));
  return lines;
}

Selection ConfigSelection()
{
  Selection sel;
  sel.host_model = Config::Get(Config::MAIN_XD_STYLE_HOST_MODEL);
  sel.guest_model_fallback = Config::Get(Config::MAIN_XD_STYLE_GUEST_MODEL);
  sel.music = Config::Get(Config::MAIN_XD_STYLE_MUSIC);
  sel.venue = Config::Get(Config::MAIN_XD_STYLE_VENUE);
  return sel;
}

void SetStartSelection(std::optional<Selection> selection)
{
  std::lock_guard lock(s_mutex);
  s_start_selection = selection;
}

void BeginSession()
{
  {
    std::lock_guard lock(s_mutex);
    s_guest_model.reset();
    s_start_selection.reset();
    s_cheats_before.reset();
    s_block_active = false;
    s_netplay_session = true;
  }
  // All-default = pure removal of anything a crashed session left behind.
  RegenerateIni(Selection{}, /*ou_enabled=*/true, nullptr, /*include_format_rules=*/false);
}

void ScrubLeftovers()
{
  // Same stance as the file heals: while emulation runs, whatever is stashed
  // belongs to the LIVE boot -- most importantly s_cheats_before, which the
  // core-state hook's EndSession needs intact to restore the cheats flag when
  // that boot ends. (Desktop hits this for real: the launcher's Host/Join
  // buttons run EnsureGbaConfig -> here BEFORE MainWindow refuses because a
  // game is running.) Every caller is a recurring boundary, so standing down
  // only delays the scrub.
  if (!Core::IsUninitialized(Core::System::GetInstance()))
    return;
  {
    std::lock_guard lock(s_mutex);
    // A live room owns the stashes and the INI block -- nothing is a leftover.
    if (s_netplay_session)
      return;
    s_guest_model.reset();
    s_cheats_before.reset();
    s_block_active = false;
  }
  RegenerateIni(Selection{}, /*ou_enabled=*/true, nullptr, /*include_format_rules=*/false);
}

bool IsNetplaySessionActive()
{
  std::lock_guard lock(s_mutex);
  return s_netplay_session;
}

void SetGuestModel(std::optional<int> id)
{
  {
    std::lock_guard lock(s_mutex);
    if (id && IsValidModelId(*id))
      s_guest_model = *id;
    else
      s_guest_model.reset();  // no/invalid preference: the host fallback wins
  }
  LogNote(id && IsValidModelId(*id) ?
              fmt::format("battlestyle guest submitted model={:#x}", *id) :
              std::string{"battlestyle guest submitted no model preference"});
}

// The bust class (1..6) of the save that will occupy GBA port |device|+1, or
// 0 when it cannot be determined (no ROM, unreadable save, FRLG-refused build,
// non-mgba build). Same ROM fallback as TeamInjector: the socket's own ROM,
// then the other socket's.
#ifdef HAS_LIBMGBA
static std::optional<EmeraldSave> ReadSaveFile(const std::string& path)
{
  File::IOFile file(path, "rb");
  if (!file)
    return std::nullopt;
  std::vector<u8> bytes(file.GetSize());
  if (!file.ReadBytes(bytes.data(), bytes.size()))
    return std::nullopt;
  std::string error;
  return EmeraldSave::Create(std::move(bytes), &error);
}

// The save path GBA port |device|+1 uses, with TeamInjector's ROM fallback (the socket's own ROM,
// then the other socket's), or "" when no ROM is set up.
static std::string SocketSavePath(int device)
{
  if (XDPracticeMode::IsBot(device))
    return XDPracticeMode::GetSavePath(device);
  std::string rom = Config::Get(Config::MAIN_GBA_ROM_PATHS[device]);
  if (rom.empty() || !File::Exists(rom))
    rom = Config::Get(Config::MAIN_GBA_ROM_PATHS[device == 1 ? 2 : 1]);
  if (rom.empty() || !File::Exists(rom))
    return {};
  return HW::GBA::Core::GetSavePath(rom, device);
}
#endif

int SaveFileGender(const std::string& path)
{
#ifdef HAS_LIBMGBA
  if (path.empty())
    return -1;
  const auto save = ReadSaveFile(path);
  if (!save)
    return -1;
  const u32 gender = save->GetTrainerGender();
  return gender <= 1 ? static_cast<int>(gender) : -1;
#else
  (void)path;
  return -1;
#endif
}

static int SaveBustClass(int device)
{
#ifdef HAS_LIBMGBA
  const std::string path = SocketSavePath(device);
  if (path.empty())
    return 0;
  const auto save = ReadSaveFile(path);
  if (!save)
    return 0;
  const u32 gender = save->GetTrainerGender();
  if (gender > 1)
    return 0;
  switch (EmeraldSave::DetectGame(*save))
  {
  case Gen3Game::FireRedLeafGreen:
    return 1 + static_cast<int>(gender);
  case Gen3Game::RubySapphire:
    return 3 + static_cast<int>(gender);
  case Gen3Game::Emerald:
    return 5 + static_cast<int>(gender);
  }
  return 0;
#else
  (void)device;
  return 0;
#endif
}

// One line per GBA save a start boots: which file, its CRC and the party's species, so a report
// of "the old team played" can be checked against what was actually there.
static std::vector<XDBattleRecorder::TeamMember> LogSocketTeam(int sock, const std::string& path)
{
  std::vector<XDBattleRecorder::TeamMember> team;
#ifdef HAS_LIBMGBA
  std::vector<u8> bytes;
  if (File::IOFile file(path, "rb"); file)
  {
    bytes.resize(file.GetSize());
    if (!file.ReadBytes(bytes.data(), bytes.size()))
      bytes.clear();
  }
  std::string species = "unreadable";
  if (!bytes.empty())
  {
    if (const auto save = EmeraldSave::Create(bytes))
    {
      if (const auto party = save->ReadParty())
      {
        species.clear();
        for (const Gen3Mon& mon : *party)
        {
          species += fmt::format("{}{}", species.empty() ? "" : ",", mon.species);
          XDBattleRecorder::TeamMember member;
          member.species = static_cast<u16>(mon.species);
          member.level = static_cast<u8>(mon.level);
          member.max_hp = static_cast<u16>(mon.max_hp);
          member.item = static_cast<u16>(mon.held_item);
          for (size_t m = 0; m < member.moves.size(); ++m)
            member.moves[m] = static_cast<u16>(mon.moves[m]);
          member.name = mon.GetNickname();
          team.push_back(std::move(member));
        }
        if (species.empty())
          species = "none";
      }
    }
  }
  const std::string name = path.substr(path.find_last_of("/\\") + 1);
  LogNote(fmt::format("team sock={} file={} size={} crc={:08x} species={}", sock, name,
                      bytes.size(), Common::ComputeCRC32(bytes.data(), bytes.size()),
                      species));
#else
  (void)sock;
  (void)path;
#endif
  return team;
}

// A solo Multi boot: "Your model" for port 1 and the MultiSoloModels tester key ("2B,16,41") for
// ports 2-4, each port's gender from its own save.
static SeatLooks SoloMultiLooks()
{
  SeatLooks looks;
  if (const int own = Config::Get(Config::MAIN_XD_STYLE_HOST_MODEL); own > 0)
    looks[0].model = own;
  const std::vector<std::string> fields =
      SplitString(Config::Get(Config::MAIN_XD_MULTI_SOLO_MODELS), ',');
  for (size_t i = 0; i < fields.size() && i < 3; ++i)
  {
    u32 id = 0;
    const std::string field(StripWhitespace(fields[i]));
    if (!field.empty() && TryParse(field, &id, 16) && id > 0)
      looks[i + 1].model = static_cast<int>(id);
  }
#ifdef HAS_LIBMGBA
  for (int k = 0; k < 4; ++k)
  {
    std::string rom = Config::Get(Config::MAIN_GBA_ROM_PATHS[k]);
    if (rom.empty() || !File::Exists(rom))
      rom = Config::Get(Config::MAIN_GBA_ROM_PATHS[1]);
    if (!rom.empty() && File::Exists(rom))
      looks[k].gender = SaveFileGender(HW::GBA::Core::GetSavePath(rom, k));
  }
#endif
  return looks;
}

bool RegenerateIni(const Selection& sel, bool ou_enabled, std::string* status,
                   bool include_format_rules, StartKind kind, const SeatLooks* looks)
{
  const bool multi = kind == StartKind::Multi;
  // A 1v1 start whose host watches: GBA 1 and GBA 2 are two joiners, each wearing its own pick
  // (looks[1] and looks[2], SI ports 2 and 3) and nobody's fallback.
  const bool watch = !multi && looks != nullptr;
  // Guest stash (already validated) wins over the host's fallback dropdown --
  // the same precedence the socket-3 team fallback uses. A Multi block takes
  // its models from `looks` instead (GenerateMultiModelLines).
  std::optional<int> guest_model;
  if (!multi && !watch)
  {
    std::lock_guard lock(s_mutex);
    guest_model = s_guest_model;
  }
  const bool guest_submitted = guest_model.has_value();
  if (!guest_model && !multi && !watch)
    guest_model = sel.guest_model_fallback > 0 ? std::optional<int>(sel.guest_model_fallback) :
                                                 std::nullopt;
  std::optional<int> host_model =
      !multi && !watch && sel.host_model > 0 ? std::optional<int>(sel.host_model) : std::nullopt;
  if (watch)
  {
    const auto valid_pick = [](std::optional<int> id) {
      return id && IsValidModelId(*id) ? id : std::nullopt;
    };
    host_model = valid_pick((*looks)[1].model);
    guest_model = valid_pick((*looks)[2].model);
    // An unpicked side next to a picked one is pinned too (GenerateCodeBlock's collision rule), to
    // its save's own Emerald trainer rather than the bundled template's gender.
    const auto own_trainer = [](int gender) {
      return gender == 0 ? std::optional<int>(0x05) :
             gender == 1 ? std::optional<int>(0x04) :
                           std::nullopt;
    };
    if (host_model && !guest_model)
      guest_model = own_trainer((*looks)[2].gender);
    if (guest_model && !host_model)
      host_model = own_trainer((*looks)[1].gender);
  }
  // An Emerald boot copy's bust class: 5 male, 6 female (0 = unknown).
  const auto look_class = [&](size_t port_index) {
    const int gender = (*looks)[port_index].gender;
    return gender == 0 || gender == 1 ? 5 + gender : 0;
  };

  // Side mapping (host -> "Player" block, guest -> "Opponent" line) is the
  // expected orientation; if the one-time emulator test shows it reversed,
  // swap the first two arguments HERE only.
  // A format rules-pin implies GBA-vs-GBA, where the preview's default
  // protagonist busts are always wrong -- have the block hide them.
  // A Multi block always hides the class-0 bust and always skips the preview drawer: the
  // four-slot preview has art only for the GBA player models and Michael, and it reads the battle
  // slots, which a Multi model pick never pins.
  const bool format_pinned =
      multi ||
      (include_format_rules && FormatRules::HasTeamRules(Config::Get(Config::MAIN_XD_FORMAT)) &&
       Config::Get(Config::MAIN_XD_FORMAT) != FormatRules::FORMAT_MULTI);
  std::string block = GenerateCodeBlock(
      host_model, guest_model, sel.music > 0 ? std::optional<int>(sel.music) : std::nullopt,
      sel.venue > 0 ? std::optional<int>(sel.venue) : std::nullopt,
      multi ? 0 : watch ? look_class(1) : SaveBustClass(1),
      multi ? 0 : watch ? look_class(2) : SaveBustClass(2), format_pinned);
  // Multi: the four seats' trainer models (none when no seat picked one).
  if (multi && looks)
  {
    if (const std::string model_lines = GenerateMultiModelLines(*looks); !model_lines.empty())
    {
      if (!block.empty())
        block.push_back('\n');
      block += model_lines;
    }
  }
  // FORMAT seam: FormatRuleLines() contributes the picked format's in-game
  // rule pins (menu globals, battle type, Custom-1 ruleset); Free/OU return
  // "" and an all-default session stays byte-for-byte stock.
  if (include_format_rules)
  {
    if (const std::string format_lines = FormatRuleLines(kind); !format_lines.empty())
    {
      if (!block.empty())
        block.push_back('\n');
      block += format_lines;
    }
  }
  const bool active = !block.empty();

  // One line per regeneration so a tester's log says exactly what was picked
  // and what it became -- "picked a venue, battle looked stock" is unanswerable
  // without this. The AR lines themselves follow when a block exists.
  {
    const auto id_or = [](std::optional<int> v) { return v ? fmt::format("{:#x}", *v) : std::string{"default"}; };
    LogNote(fmt::format(
        "battlestyle sel{} music={} venue={} -> block={} ou_disable={}",
        multi ? std::string(" multi=1 models=per-seat") :
        watch ? fmt::format(" watch=1 gba1_model={} gba2_model={}", id_or(host_model),
                            id_or(guest_model)) :
                fmt::format(" host_model={} guest_model={}{}", id_or(host_model),
                            id_or(guest_model), guest_submitted ? " (guest pick)" : ""),
        // Validity, not just non-zero: a stored pick that left the catalog
        // (curated-out music, say) generates NO lines, and the log claiming it
        // was live sent a whole debugging session sideways once.
        IsValidMusicId(sel.music) ? fmt::format("{}", sel.music) :
        sel.music > 0             ? fmt::format("default (stored {} not offered)", sel.music) :
                                    std::string{"default"},
        IsValidVenueId(sel.venue) ? fmt::format("{}", sel.venue) :
        sel.venue > 0             ? fmt::format("default (stored {} not offered)", sel.venue) :
                                    std::string{"default"},
        active ? "active" : "empty", active && !ou_enabled ? 1 : 0));
    if (active)
      for (const std::string& op : SplitString(block, '\n'))
        LogNote(fmt::format("battlestyle ar {}", op));
  }

  const std::string path = LocalIniPath();
  Common::IniFile ini;
  ini.Load(path);

  // IniFile's Load->Save round trip is lossy (blank lines and comments are
  // normalized away), and this function runs on EVERY room close, for any
  // game. So the file is only written when this call actually changes it:
  // something of ours removed, or something new to add. A user's hand-kept
  // GXXE01.ini survives a hundred Melee rooms untouched, and no empty file is
  // ever created just to hold nothing.
  bool removed_any = false;

  // [ActionReplay]: strip any previous block of ours, then append the fresh
  // one at the end -- SyncCodes ships codes in file order, so the generated
  // block always lands after the Sys-bundled codes AND after the user's own.
  {
    std::vector<std::string> lines;
    ini.GetLines("ActionReplay", &lines, false);
    const std::size_t before = lines.size();
    lines = WithoutStyleBlock(lines);
    removed_any |= lines.size() != before;
    if (active)
    {
      lines.emplace_back(STYLE_CODE_LINE);
      for (const std::string& op : SplitString(block, '\n'))
        lines.push_back(op);
    }
    StoreSection(&ini, "ActionReplay", std::move(lines));
  }

  // [ActionReplay_Enabled]: our "$" line, exactly how Sys enables OU Fixes.
  {
    std::vector<std::string> lines;
    ini.GetLines("ActionReplay_Enabled", &lines, false);
    const std::size_t before = lines.size();
    lines = WithoutExactLine(lines, STYLE_CODE_LINE);
    removed_any |= lines.size() != before;
    if (active)
      lines.emplace_back(STYLE_CODE_LINE);
    StoreSection(&ini, "ActionReplay_Enabled", std::move(lines));
  }

  // [ActionReplay_Disabled]: only while cosmetics force cheats on for a host
  // whose OU toggle is off does the Sys-enabled "$XD OU Fixes" need a local
  // disable. Note this also removes an identical line the user might have
  // written by hand -- acceptable, because the launcher's OU toggle (not a
  // hand edit) is the supported control for that code.
  {
    std::vector<std::string> lines;
    ini.GetLines("ActionReplay_Disabled", &lines, false);
    const std::size_t before = lines.size();
    lines = WithoutExactLine(lines, OU_FIXES_LINE);
    removed_any |= lines.size() != before;
    if (active && !ou_enabled)
      lines.emplace_back(OU_FIXES_LINE);
    StoreSection(&ini, "ActionReplay_Disabled", std::move(lines));
  }

  if (!active && !removed_any)
  {
    // Nothing of ours in the file and nothing to add: leave the disk alone.
    std::lock_guard lock(s_mutex);
    s_block_active = false;
    if (status)
      *status = "battle style: game default";
    return true;
  }

  File::CreateFullPath(path);
  const bool saved = ini.Save(path);

  {
    std::lock_guard lock(s_mutex);
    s_block_active = saved && active;
  }

  if (status)
  {
    if (!saved)
    {
      *status = "battle style: could not write " + std::string(GAME_INI_NAME);
    }
    else if (!active)
    {
      *status = "battle style: game default";
    }
    else
    {
      const auto describe = [](std::span<const StyleOption> table, std::optional<int> id) {
        const StyleOption* option = id ? FindOption(table, *id) : nullptr;
        return std::string(option ? option->name : "default");
      };
      *status = fmt::format("battle style: host model {}, guest model {}{}, music {}, venue {}",
                            describe(MODELS, host_model), describe(MODELS, guest_model),
                            guest_submitted ? " (guest's pick)" : "", describe(MUSICS, sel.music),
                            describe(VENUES, sel.venue));
    }
  }
  return saved;
}

bool RegenerateFromConfig(std::string* status, StartKind kind, const SeatLooks* looks)
{
  // The OU choice is the Format dropdown now (the old standalone toggle is
  // gone), so it reads straight from the format key -- PrepareForStart's
  // cheats reconciliation can no longer distort it, however many Starts a
  // room sees.
  const bool ou_enabled = Config::Get(Config::MAIN_XD_FORMAT) == FormatRules::FORMAT_OU;
  std::optional<Selection> selection;
  {
    std::lock_guard lock(s_mutex);
    selection = s_start_selection;
  }
  return RegenerateIni(selection ? *selection : ConfigSelection(), ou_enabled, status,
                       /*include_format_rules=*/true, kind, looks);
}

// ---------------------------------------------------------------------------
// Live battle style (MakeLiveStyle). Host only.
// ---------------------------------------------------------------------------

// The random-stage sprite's five W/H words that the location lines blank, and their value in a
// clean GXXE01 main.dol (data section at 0x802FBF00; all five read 0x011600A7). Written back when
// a location pinned only by a live change is released, so the row shows its sprite again.
constexpr u32 STAGE_ROW_SPRITE_LINES[] = {0x0430CE2C, 0x0430CE38, 0x0430CE44, 0x0430CE50,
                                          0x0430CE5C};
constexpr u32 STAGE_ROW_SPRITE_VANILLA = 0x011600A7;
// staBGM_tunaide's value in a clean main.dol (see MUSIC_LINES): "Game default" music written back.
constexpr u32 MUSIC_VANILLA = 0x000004F3;
// The four link-battle records' own BGM field (+0x10, u32; records as in VENUE_LINES). Battle
// setup (0x8004D45C) copies staBGM_tunaide there, and the battle reads the record once, at its
// start (GetBattleBGM 0x801F11D0). A rematch re-runs setup only when XD's stage row is on
// Random, so a live music change is written here too or a rematch on a fixed stage would keep
// the old music. For "Game default", 0x4F3 is exactly what setup would have copied.
constexpr u32 MUSIC_RECORD_LINES[] = {0x04B1CF1C, 0x04B1CF58, 0x04B1CF94, 0x04B1CFD0};

// What the running game's Start block pinned (PrepareForStart), and what the live set currently
// pins on top of it. 0 / -1 = nothing.
static int s_start_venue = 0;
static int s_live_venue = -1;

LiveStyle MakeLiveStyle(int music, int venue)
{
  LiveStyle result;
  const auto add = [&result](u32 addr_word, u32 value) {
    result.ops.emplace_back(addr_word, value);
  };

  // Music: always part of the set, so a change back to "Game default" overrides a Start pin with
  // the vanilla table value rather than leaving it.
  const u32 music_value = !IsValidMusicId(music) ? MUSIC_VANILLA :
                          music == MUSIC_SILENT_ID ? 0u :
                                                     (static_cast<u32>(music) & 0xFFFF);
  for (const u32 addr : MUSIC_LINES)
    add(addr, music_value);
  for (const u32 addr : MUSIC_RECORD_LINES)
    add(addr, music_value);

  const auto add_location = [&add](int id) {
    // Exactly the Start block's location lines (GenerateCodeBlock): the four link-battle
    // records, the stage row pinned to "random", and the row's sprite blanked.
    for (const u32 addr : VENUE_LINES)
      add(addr, static_cast<u32>(id) & 0xFFFF);
    constexpr u32 STAGE_ROW_RANDOM = 6;
    add(0x044349F4, STAGE_ROW_RANDOM);
    add(0x044349F8, STAGE_ROW_RANDOM);
    add(0x04434A74, STAGE_ROW_RANDOM);
    for (const u32 addr : STAGE_ROW_SPRITE_LINES)
      add(addr, 0);
  };

  result.next_live_venue = s_live_venue;
  if (IsValidVenueId(venue))
  {
    add_location(venue);
    result.next_live_venue = venue;
  }
  else if (s_start_venue > 0)
  {
    // The Start block pins its location every frame for the rest of the session and a live
    // line can only override it, not lift it. Keep whatever is showing now.
    if (s_live_venue > 0)
      add_location(s_live_venue);
    result.location_waits_for_next_start = true;
  }
  else
  {
    // Nothing pinned at Start, so none pinned live either once this set is in: the game writes
    // the record's battlefield itself at every battle start from its own stage row, and the next
    // battle is the game's choice again. The row's sprite is put back every time, not only on
    // the set that lifts a pin: a set can be replaced by a newer one before it is sent, and
    // writing the vanilla value again is harmless. The row stays on "random" until someone
    // moves it in XD.
    for (const u32 addr : STAGE_ROW_SPRITE_LINES)
      add(addr, STAGE_ROW_SPRITE_VANILLA);
    result.next_live_venue = -1;
  }
  return result;
}

void CommitLiveStyle(const LiveStyle& live)
{
  s_live_venue = live.next_live_venue;
}

void BeginLiveStyleForStart()
{
  const Selection start = ConfigSelection();
  s_start_venue = IsValidVenueId(start.venue) ? start.venue : 0;
  s_live_venue = -1;
}

void PrepareForStart(StartKind kind, const SeatLooks* looks)
{

  // Solo boots have no room-closed event, so their cleanup rides the emulation
  // state instead: when the core reaches Uninitialized outside a netplay
  // session, the session is over by definition. Registered once, stands down
  // while a room is open (there, stopping the game does not end the session --
  // the room-closed path owns cleanup). Same once-flag idiom as TeamInjector's
  // deferred purge, and EndSession is idempotent and only writes the INI when
  // something of ours is actually in it.
  static std::once_flag hook_once;
  std::call_once(hook_once, [] {
    // The handle is [[nodiscard]] and dropping it unregisters the hook -- a
    // static keeps it alive for the process, same as TeamInjector's.
    static Common::EventHook s_state_hook;
    s_state_hook = Core::AddOnStateChangedCallback([](Core::State state) {
      if (state != Core::State::Uninitialized)
        return;
      {
        std::lock_guard lock(s_mutex);
        if (s_netplay_session)
          return;
      }
      EndSession();
    });
  });

#ifdef HAS_LIBMGBA
  // The two 1v1 GBA saves this start boots (a watched start: its boot copies; Multi's boot copies
  // are logged where they are written).
  XDBattleRecorder::ClearTeams();
  if (kind == StartKind::OneVsOne)
  {
    std::array<std::vector<XDBattleRecorder::TeamMember>, 2> teams;
    for (const int device : {1, 2})
    {
      teams[device - 1] = LogSocketTeam(device, looks ? NetPlay::GetGBANetplayTempPath(device) :
                                                        SocketSavePath(device));
    }
    XDBattleRecorder::SetTeams(std::move(teams[0]), std::move(teams[1]));
  }
#endif
  // A solo Multi boot has no room to collect picks from (see SoloMultiLooks).
  std::optional<SeatLooks> solo_looks;
  if (kind == StartKind::Multi && !looks)
  {
    solo_looks = SoloMultiLooks();
    looks = &*solo_looks;
  }
  RegenerateFromConfig(nullptr, kind, looks);

  bool active;
  {
    std::lock_guard lock(s_mutex);
    active = s_block_active;
  }
  // MAIN_ENABLE_CHEATS is DERIVED state for an XD session: the old standalone
  // "OU Fixes" toggle became the OU entry of the Format dropdown, so nothing
  // user-facing writes this flag for XD any more. The AR engine (and netplay's
  // SyncCodes, via the SetupNetSettings snapshot taken after this hook) must
  // be ON when anything of ours has to load -- the style/rules block, or the
  // Sys-bundled OU Fixes code in OU format -- and OFF otherwise, INCLUDING
  // when a stale true is left over from the removed toggle: without the
  // off-direction, "Free" would silently keep shipping OU patches the UI can
  // no longer show or clear. The pre-session value is remembered once and
  // EndSession writes it back, so a desktop user's global cheats preference
  // for other games survives XD sessions unchanged. Ordering stays safe in
  // both directions: the regenerate above already wrote the INI for exactly
  // this format (OU on -> no local disable; otherwise the block, when active,
  // carries the "$XD OU Fixes" disable).
  const bool ou = Config::Get(Config::MAIN_XD_FORMAT) == FormatRules::FORMAT_OU;
  const bool need_cheats = active || ou;
  if (Config::Get(Config::MAIN_ENABLE_CHEATS) != need_cheats)
  {
    {
      std::lock_guard lock(s_mutex);
      if (!s_cheats_before)
        s_cheats_before = !need_cheats;
    }
    Config::SetBaseOrCurrent(Config::MAIN_ENABLE_CHEATS, need_cheats);
    LogNote(fmt::format("battlestyle cheats {} for this session (format={} timer={} block={})",
                        need_cheats ? "on" : "off",
                        FormatRules::FormatDisplayName(Config::Get(Config::MAIN_XD_FORMAT)),
                        TimerSummary(), active ? "active" : "empty"));
  }
}

void EndSession()
{
#ifdef HAS_LIBMGBA
  XDPracticeMode::Disarm();
#endif
  std::optional<bool> cheats_before;
  {
    std::lock_guard lock(s_mutex);
    s_guest_model.reset();
    s_start_selection.reset();
    cheats_before = s_cheats_before;
    s_cheats_before.reset();
    s_netplay_session = false;
  }
  // Pure removal: with the stash cleared and an all-default selection this
  // strips the block, its enabled line and the OU-Fixes disable, leaving the
  // user's GXXE01.ini as it was before the session.
  RegenerateIni(Selection{}, /*ou_enabled=*/true, nullptr, /*include_format_rules=*/false);
  // Put the cheats flag back the way the user had it before the session's
  // reconciliation (see PrepareForStart): the flag is only DERIVED state while
  // an XD session runs, and a desktop user's global preference for other games
  // must survive it.
  if (cheats_before)
  {
    // Base explicitly, not SetBaseOrCurrent: a mid-game room close runs this
    // while the Netplay config layer still holds MAIN_ENABLE_CHEATS, and
    // SetBaseOrCurrent would then route the restore into the CurrentRun layer
    // -- which BootManager::RestoreConfig wipes moments later, stranding the
    // reconciled value in Base forever. The pre-session value was captured
    // FROM Base (PrepareForStart runs before any boot layers exist), so Base
    // is exactly where it belongs; the still-running game never sees the
    // write because the Netplay layer keeps overriding until teardown.
    Config::Set(Config::LayerType::Base, Config::MAIN_ENABLE_CHEATS, *cheats_before);
    Config::Save();
  }
#ifdef HAS_LIBMGBA
  // The session's log is closed by the time cleanup runs; append like the team
  // purge does, so the same file also records that the block was taken out.
  GBADetectLog::LogPostSession(
      fmt::format("battlestyle cleanup done cheats_restored={}", cheats_before ? 1 : 0));
#endif
}
}  // namespace XDNetplay::BattleCustomizer
