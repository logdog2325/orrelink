// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// Android bridge for the NetPlay session index ("lobby server", NETPLAY_INDEX_URL,
// default https://lobby.dolphin-emu.org), plus the three other small xdnetplay-package bridges
// that share this file: the XD Netplay release check (second extern "C" group; Kotlin
// counterpart features/xdnetplay/UpdateCheckBridge), the cosmetic battle-style selectors
// (third group; Kotlin counterpart features/xdnetplay/BattleStyleBridge), the per-port
// user-save import (fourth group; Kotlin counterpart features/xdnetplay/SaveImportBridge), and the
// battle-format paste-time validation (fifth group; Kotlin counterpart
// features/xdnetplay/FormatBridge).
//
// Listing only. Publishing is deliberately NOT exposed here: Core's NetPlayServer
// already owns a NetPlayIndex (NetPlayServer::m_index) and publishes automatically
// from NetPlayServer::SetupIndex() whenever the NetPlay/UseIndex, NetPlay/IndexName
// and NetPlay/IndexRegion config keys are set before/while hosting. SetupIndex()
// runs at server creation for "direct" hosting and from OnTraversalStateChanged()
// once a traversal host code has been assigned, and the index entry is removed by
// NetPlayIndex's destructor when the server is torn down. A second, static index
// instance here would double-publish and would not track player count / in-game
// state, so the Android host flow publishes purely by setting those config keys
// from Kotlin (see features/xdnetplay/ui/FindBattlesActivity.kt).
//
// Kotlin counterpart: org.dolphinemu.dolphinemu.features.xdnetplay.NetPlayIndexBridge
//
// Session row encoding (String[10], see NetPlayIndexBridge.kt / LobbySession):
//   [0] name  [1] region  [2] method ("traversal"/"direct")  [3] server_id
//   [4] game  [5] version  [6] player_count  [7] port
//   [8] has_password ("1"/"0")  [9] in_game ("1"/"0")
//
// Version semantics: NetPlayIndex::Add() publishes version=NetPlay::COMPAT_ID, and
// the desktop browser both sends it as the server-side "version" filter and greys
// out rows with any other version. We do the same: the filter is always sent, and
// any stragglers the server returns anyway are dropped client-side, so only rooms
// this build can join are ever surfaced.

#include <jni.h>

#include <algorithm>
#include <atomic>
#include <map>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "Common/Config/Config.h"
#include "Common/FileUtil.h"
#include "Common/Version.h"
#include "Core/Config/MainSettings.h"
#include "Core/Core.h"
#ifdef HAS_LIBMGBA
#include "Core/HW/GBADetectLog.h"
#endif
#include "Core/HW/SI/SI_Device.h"
#include "Core/HW/XDBattleRecorder.h"
#include "Core/NetPlayProto.h"
#include "Core/System.h"
#include "UICommon/NetPlayIndex.h"
#include "UICommon/XDNetplay/BattleCustomizer.h"
#include "UICommon/XDNetplay/DisposableSave.h"
#include "UICommon/XDNetplay/FormatRules.h"
#include "UICommon/XDNetplay/Gen3Data.h"
#include "UICommon/XDNetplay/Gen3Mon.h"
#include "UICommon/XDNetplay/Gen3Sprites.h"
#include "UICommon/XDNetplay/PracticeBattle.h"
#include "UICommon/XDNetplay/SampleTeams.h"
#include "UICommon/XDNetplay/SaveImport.h"
#include "UICommon/XDNetplay/ShowdownParser.h"
#include "UICommon/XDNetplay/TeamInjector.h"
#include "UICommon/XDNetplay/TeamView.h"
#include "UICommon/XDNetplay/TrainerFaces.h"
#include "UICommon/XDNetplay/UpdateCheck.h"
#include "UICommon/XDNetplay/Version.h"
#include "UICommon/XDNetplay/WatchBattle.h"

#include "jni/AndroidCommon/AndroidCommon.h"

namespace
{
std::mutex s_last_error_mutex;
std::string s_last_error;

void SetLastError(std::string error)
{
  std::lock_guard lock(s_last_error_mutex);
  s_last_error = std::move(error);
}

std::string GetLastError()
{
  std::lock_guard lock(s_last_error_mutex);
  return s_last_error;
}

// Battle-style helper: flatten a BattleCustomizer option table for the Kotlin
// side as [id, name, tier, portrait, ...] quads (id decimal, tier "safe"/
// "experimental", portrait "1"/"0" for model tables -- ModelHasPortrait -- and
// "-" for music/venue, where the notion does not apply). Music/venue tables
// are ordered tested-safe first, so a dropdown can insert its "Experimental"
// divider at the first tier change; model dropdowns present the portrait flag
// instead of the tier (the models are field-proven).
jobjectArray StyleTableToJava(JNIEnv* env,
                              std::span<const XDNetplay::BattleCustomizer::StyleOption> table,
                              bool model_table)
{
  std::vector<std::string> flat;
  flat.reserve(table.size() * 4);
  for (const auto& option : table)
  {
    flat.push_back(std::to_string(option.id));
    flat.push_back(option.name);
    flat.push_back(option.tier == XDNetplay::BattleCustomizer::Tier::Experimental ?
                       "experimental" :
                       "safe");
    flat.push_back(!model_table ? "-" :
                   XDNetplay::BattleCustomizer::ModelHasPortrait(option.id) ? "1" :
                                                                              "0");
  }
  return SpanToJStringArray(env, flat);
}

// Format-bridge helper: the bundled gen3data.json, parsed once and cached for
// the process (the file is static data, and the Submit Team sheet revalidates
// on every draft edit -- reparsing 70 KB of JSON per keystroke would be
// wasteful). Returns nullptr when the file is unreadable, in which case the
// validators below report "legal": a paste-time note must NEVER block, and the
// enforcing gates in shared core (TeamInjector) do their own loud refusals in
// that state.
const XDNetplay::Gen3Data* CachedGen3Data()
{
  static const std::optional<XDNetplay::Gen3Data> s_data = XDNetplay::Gen3Data::LoadBundled();
  return s_data ? &*s_data : nullptr;
}

// Format-bridge helper: an int list as a Java int[].
jintArray ToJIntArray(JNIEnv* env, const std::vector<int>& values)
{
  const jsize count = static_cast<jsize>(values.size());
  jintArray result = env->NewIntArray(count);
  if (result != nullptr && count > 0)
  {
    const std::vector<jint> copy(values.begin(), values.end());
    env->SetIntArrayRegion(result, 0, count, copy.data());
  }
  return result;
}

// Battle-style helper: drops the SI ports a practice boot set for its own run.
void ClearPracticePorts()
{
  for (int port = 0; port < 4; ++port)
    Config::DeleteKey(Config::LayerType::CurrentRun, Config::GetInfoForSIDevice(port));
}

// Set by a practice or watch boot; the former also dresses the bot as the guest trainer.
std::atomic<bool> s_practice_prepared = false;

// Battle-style helper: takes a practice boot back, for a boot that is not one. Only with no game
// running. A practice battle that ended has cleaned up already, and little is left to do then.
void DropPracticeBoot()
{
  XDNetplay::PracticeBattle::Cancel();
  ClearPracticePorts();
  if (s_practice_prepared.exchange(false))
    XDNetplay::BattleCustomizer::SetGuestModel(std::nullopt);
}

// Battle-style helper: the boot of a practice or watched battle, armed by `prepare`. Returns ""
// when it may go ahead, else the reason for the player; nothing is armed then.
jstring PrepareBotBoot(JNIEnv* env, bool (*prepare)(std::string* error))
{
  // The leftover heal goes first here: Prepare reads the player's save for the bot, and
  // PrepareForStart logs it. It stands down by itself while a game runs.
  XDNetplay::DisposableSave::HealLeftoverSession();

  std::string error;
  if (!prepare(&error))
  {
    if (Core::IsUninitialized(Core::System::GetInstance()))
      DropPracticeBoot();
    return ToJString(env, error.empty() ? "The battle could not be set up." : error);
  }
  s_practice_prepared = true;

  // A 1v1 for this boot only, whatever solo is set to (it may be a multi battle): a pad on port 1,
  // GBAs on ports 2 and 3, no GBA on port 4. The current-run layer is dropped when the game ends,
  // so the saved ports stay as they are.
  ClearPracticePorts();
  const auto& port_1 = Config::GetInfoForSIDevice(0);
  const auto& port_4 = Config::GetInfoForSIDevice(3);
  if (Config::Get(port_1) == SerialInterface::SIDEVICE_GC_GBA_XDMULTI)
    Config::SetCurrent(port_1, SerialInterface::SIDEVICE_GC_CONTROLLER);
  for (const int channel : {1, 2})
  {
    const auto& gba_port = Config::GetInfoForSIDevice(channel);
    if (Config::Get(gba_port) != SerialInterface::SIDEVICE_GC_GBA_EMULATED)
      Config::SetCurrent(gba_port, SerialInterface::SIDEVICE_GC_GBA_EMULATED);
  }
  if (Config::Get(port_4) == SerialInterface::SIDEVICE_GC_GBA_EMULATED)
    Config::SetCurrent(port_4, SerialInterface::SIDEVICE_NONE);

  XDNetplay::BattleCustomizer::PrepareForStart(XDNetplay::BattleCustomizer::StartKind::OneVsOne);
  return ToJString(env, "");
}
}  // namespace

extern "C" {

// Blocking HTTP call — must be invoked off the Android main thread
// (Dispatchers.IO on the Kotlin side).
JNIEXPORT jobjectArray JNICALL
Java_org_dolphinemu_dolphinemu_features_xdnetplay_NetPlayIndexBridge_nativeListSessions(
    JNIEnv* env, jobject, jstring jname, jstring jregion, jstring jgame_id)
{
  std::map<std::string, std::string> filters;

  const std::string name = GetJString(env, jname);
  const std::string region = GetJString(env, jregion);
  const std::string game_id = GetJString(env, jgame_id);

  if (!name.empty())
    filters["name"] = name;
  if (!region.empty())
    filters["region"] = region;
  if (!game_id.empty())
    filters["game"] = game_id;

  // Only sessions with the same compatibility id are joinable; mirror the desktop browser's
  // "Hide Incompatible Sessions" behaviour, permanently enabled.
  filters["version"] = NetPlay::COMPAT_ID;

  NetPlayIndex client;
  auto sessions = client.List(filters);
  if (!sessions)
  {
    SetLastError(client.GetLastError());
    return nullptr;
  }

  // Belt and suspenders: drop anything the server returned with a foreign version.
  std::vector<NetPlaySession> compatible;
  compatible.reserve(sessions->size());
  for (auto& session : *sessions)
  {
    if (session.version == NetPlay::COMPAT_ID)
      compatible.push_back(std::move(session));
  }

  jclass string_array_class = env->FindClass("[Ljava/lang/String;");
  if (!string_array_class)
  {
    SetLastError("JNI_CLASS_LOOKUP_FAILED");
    return nullptr;
  }

  jobjectArray result =
      env->NewObjectArray(static_cast<jsize>(compatible.size()), string_array_class, nullptr);
  if (!result)
  {
    SetLastError("JNI_ALLOC_FAILED");
    return nullptr;
  }

  for (jsize i = 0; i < static_cast<jsize>(compatible.size()); i++)
  {
    const NetPlaySession& session = compatible[i];
    const std::vector<std::string> fields{
        session.name,
        session.region,
        session.method,
        session.server_id,
        session.game_id,
        session.version,
        std::to_string(session.player_count),
        std::to_string(session.port),
        session.has_password ? "1" : "0",
        session.in_game ? "1" : "0",
    };
    jobjectArray row = SpanToJStringArray(env, fields);
    env->SetObjectArrayElement(result, i, row);
    env->DeleteLocalRef(row);
  }

  return result;
}

JNIEXPORT jstring JNICALL
Java_org_dolphinemu_dolphinemu_features_xdnetplay_NetPlayIndexBridge_nativeGetLastError(
    JNIEnv* env, jobject)
{
  return ToJString(env, GetLastError());
}

// The version string the index stores for this build (NetPlay::COMPAT_ID).
JNIEXPORT jstring JNICALL
Java_org_dolphinemu_dolphinemu_features_xdnetplay_NetPlayIndexBridge_nativeGetScmVersion(
    JNIEnv* env, jobject)
{
  return ToJString(env, NetPlay::COMPAT_ID);
}

// A lobby "password" does not gate the netplay server itself; it merely XOR-encrypts
// the published server_id (traversal code or IP). Decrypting it with the correct
// password (checksum-verified) is all a joiner needs. Returns null on a wrong
// password or corrupt ID.
JNIEXPORT jstring JNICALL
Java_org_dolphinemu_dolphinemu_features_xdnetplay_NetPlayIndexBridge_nativeDecryptServerId(
    JNIEnv* env, jobject, jstring jserver_id, jstring jpassword)
{
  NetPlaySession session;
  session.server_id = GetJString(env, jserver_id);

  const std::optional<std::string> decrypted = session.DecryptID(GetJString(env, jpassword));
  if (!decrypted)
    return nullptr;

  return ToJString(env, *decrypted);
}

// Region codes accepted by the index, flattened as [code0, label0, code1, label1, ...].
JNIEXPORT jobjectArray JNICALL
Java_org_dolphinemu_dolphinemu_features_xdnetplay_NetPlayIndexBridge_nativeGetRegions(JNIEnv* env,
                                                                                      jobject)
{
  std::vector<std::string> flat;
  for (const auto& [code, label] : NetPlayIndex::GetRegions())
  {
    flat.push_back(code);
    flat.push_back(label);
  }
  return SpanToJStringArray(env, flat);
}

// The XD Netplay release this build belongs to, for the hub's version line.
JNIEXPORT jstring JNICALL
Java_org_dolphinemu_dolphinemu_features_xdnetplay_UpdateCheckBridge_nativeGetVersion(JNIEnv* env,
                                                                                     jobject)
{
  return ToJString(env, XDNetplay::VERSION);
}

// Blocking HTTP call -- must be invoked off the Android main thread (Dispatchers.IO on the
// Kotlin side). Flattened as [status, latest_tag, release_name, html_url, published_at, message];
// status is one of "uptodate" / "update" / "unknown" / "network", matching UpdateStatus.
JNIEXPORT jobjectArray JNICALL
Java_org_dolphinemu_dolphinemu_features_xdnetplay_UpdateCheckBridge_nativeCheckForUpdate(
    JNIEnv* env, jobject)
{
  const XDNetplay::UpdateCheckResult result = XDNetplay::CheckForUpdate();

  const char* status = "unknown";
  switch (result.status)
  {
  case XDNetplay::Status::UpToDate:
    status = "uptodate";
    break;
  case XDNetplay::Status::UpdateAvailable:
    status = "update";
    break;
  case XDNetplay::Status::NetworkError:
    status = "network";
    break;
  case XDNetplay::Status::Unknown:
    break;
  }

  const std::vector<std::string> fields{
      status,
      result.latest_tag,
      result.release_name,
      result.html_url,
      result.published_at,
      result.message,
  };
  return SpanToJStringArray(env, fields);
}

// ---------------------------------------------------------------------------
// Battle-style bridge (Kotlin counterpart: features/xdnetplay/BattleStyleBridge)
// ---------------------------------------------------------------------------
//
// The cosmetic battle-style selectors: the option tables live ONLY in
// UICommon/XDNetplay/BattleCustomizer (Kotlin never duplicates them), and the
// four host selections live in the MAIN_XD_STYLE_* config keys that
// BattleCustomizer::ConfigSelection reads when the host assembles the
// "$OrreLink Battle Style" AR code. Nothing here touches AR codes -- the code
// block is assembled in shared core at host time (nativeStartGame ->
// BattleCustomizer::PrepareForStart and the TeamData arrival hook).
//
// Table encoding: flat [id, name, tier, portrait, ...] quads with id decimal,
// tier "safe" or "experimental" and portrait "1"/"0" (models) or "-" (music/
// venue). Music/venue tables are ordered tested-safe first, so a dropdown can
// insert its "Experimental" divider at the first tier change; model dropdowns
// show "(no portrait)" from the portrait flag instead of any tier marking.
//
// Selection encoding ("which", shared with BattleStyleBridge.kt):
//   0 = host's own model   1 = guest-model fallback   2 = music   3 = venue
// A selection of 0 is "Game default" (the AR section is absent, never a write
// of the vanilla value). Setters validate against the same tables the host
// assembly validates against: an unknown id is stored as 0, never clamped.

JNIEXPORT jobjectArray JNICALL
Java_org_dolphinemu_dolphinemu_features_xdnetplay_BattleStyleBridge_nativeGetModelTable(JNIEnv* env,
                                                                                        jobject)
{
  return StyleTableToJava(env, XDNetplay::BattleCustomizer::ModelTable(), true);
}

JNIEXPORT jobjectArray JNICALL
Java_org_dolphinemu_dolphinemu_features_xdnetplay_BattleStyleBridge_nativeGetMusicTable(JNIEnv* env,
                                                                                        jobject)
{
  return StyleTableToJava(env, XDNetplay::BattleCustomizer::MusicTable(), false);
}

JNIEXPORT jobjectArray JNICALL
Java_org_dolphinemu_dolphinemu_features_xdnetplay_BattleStyleBridge_nativeGetVenueTable(JNIEnv* env,
                                                                                        jobject)
{
  return StyleTableToJava(env, XDNetplay::BattleCustomizer::VenueTable(), false);
}

JNIEXPORT jint JNICALL
Java_org_dolphinemu_dolphinemu_features_xdnetplay_BattleStyleBridge_nativeGetSelection(JNIEnv*,
                                                                                       jobject,
                                                                                       jint which)
{
  switch (which)
  {
  case 0:
    return Config::Get(Config::MAIN_XD_STYLE_HOST_MODEL);
  case 1:
    return Config::Get(Config::MAIN_XD_STYLE_GUEST_MODEL);
  case 2:
    return Config::Get(Config::MAIN_XD_STYLE_MUSIC);
  case 3:
    return Config::Get(Config::MAIN_XD_STYLE_VENUE);
  default:
    return 0;
  }
}

JNIEXPORT void JNICALL
Java_org_dolphinemu_dolphinemu_features_xdnetplay_BattleStyleBridge_nativeSetSelection(JNIEnv*,
                                                                                       jobject,
                                                                                       jint which,
                                                                                       jint id)
{
  // The dropdowns only offer table entries, but validate anyway so a bad value
  // can never reach the config keys the host assembles codes from: anything
  // not in the matching table becomes 0 ("Game default"), never a clamp.
  const Config::Info<int>* key = nullptr;
  bool valid = false;
  switch (which)
  {
  case 0:
    key = &Config::MAIN_XD_STYLE_HOST_MODEL;
    valid = XDNetplay::BattleCustomizer::IsValidModelId(id);
    break;
  case 1:
    key = &Config::MAIN_XD_STYLE_GUEST_MODEL;
    valid = XDNetplay::BattleCustomizer::IsValidModelId(id);
    break;
  case 2:
    key = &Config::MAIN_XD_STYLE_MUSIC;
    valid = XDNetplay::BattleCustomizer::IsValidMusicId(id);
    break;
  case 3:
    key = &Config::MAIN_XD_STYLE_VENUE;
    valid = XDNetplay::BattleCustomizer::IsValidVenueId(id);
    break;
  default:
    return;
  }
  Config::SetBaseOrCurrent(*key, valid ? id : 0);
  Config::Save();
}

JNIEXPORT void JNICALL
Java_org_dolphinemu_dolphinemu_features_xdnetplay_BattleStyleBridge_nativePrepareForBoot(JNIEnv*,
                                                                                         jobject)
{
  // Solo boot path: netplay hosting runs this from nativeStartGame, but a solo
  // boot bypasses that entirely -- without this call a solo session never gets
  // the Battle Style block at all (the first field test found exactly that).
  // Cleanup rides the core-state hook PrepareForStart registers.
  // Never while a game runs: it rewrites GXXE01.ini and may set the cheats flag on this machine
  // alone, which in a netplay game could make the two machines run different codes.
  if (!Core::IsUninitialized(Core::System::GetInstance()))
    return;
  // Not a practice battle: the bot stays out, and the ports are the saved ones again. Before the
  // ports are read below.
  DropPracticeBoot();
  // A solo multi battle only when SI port 1 is the XD Multi device and the format is Multi (the
  // launcher keeps port 1 on it only then); every other solo boot gets a 1v1 block.
  const bool multi_solo =
      Config::Get(Config::MAIN_XD_MULTI_ENABLED) &&
      Config::Get(Config::MAIN_XD_FORMAT) == XDNetplay::FormatRules::FORMAT_MULTI &&
      Config::Get(Config::GetInfoForSIDevice(0)) == SerialInterface::SIDEVICE_GC_GBA_XDMULTI;
  XDNetplay::BattleCustomizer::PrepareForStart(
      multi_solo ? XDNetplay::BattleCustomizer::StartKind::Multi :
                   XDNetplay::BattleCustomizer::StartKind::OneVsOne);

  // Crash self-heal for the disposable netplay saves (mirrors the desktop
  // EnsureGbaConfig hook): if a crashed hosted session left a
  // <save>.netplayorig stash behind, the socket save still holds the session's
  // disposable -- put the real import back so this solo boot plays the user's
  // own save again (DisposableSave.h). No-op while a room is open.
  XDNetplay::DisposableSave::HealLeftoverSession();
}

// A practice battle's boot: the bot on GBA 2 (UICommon/XDNetplay/PracticeBattle.h). Returns "" when
// the boot may go ahead, else the reason for the player; nothing is armed then.
JNIEXPORT jstring JNICALL
Java_org_dolphinemu_dolphinemu_features_xdnetplay_BattleStyleBridge_nativePreparePracticeBoot(
    JNIEnv* env, jobject)
{
  return PrepareBotBoot(env, &XDNetplay::PracticeBattle::Prepare);
}

// The same for a watched battle: the bot on both GBAs (UICommon/XDNetplay/WatchBattle.h).
JNIEXPORT jstring JNICALL
Java_org_dolphinemu_dolphinemu_features_xdnetplay_BattleStyleBridge_nativePrepareWatchBoot(
    JNIEnv* env, jobject)
{
  return PrepareBotBoot(env, &XDNetplay::WatchBattle::Prepare);
}

JNIEXPORT jboolean JNICALL
Java_org_dolphinemu_dolphinemu_features_xdnetplay_BattleStyleBridge_nativeIsWatching(JNIEnv*,
                                                                                     jobject)
{
  return static_cast<jboolean>(XDNetplay::WatchBattle::IsRunning());
}

JNIEXPORT jobjectArray JNICALL
Java_org_dolphinemu_dolphinemu_features_xdnetplay_BattleStyleBridge_nativeWatchedTeams(JNIEnv* env,
                                                                                       jobject)
{
  return SpanToJStringArray(env, XDNetplay::WatchBattle::TeamNames());
}

// Flat, for each Pokemon: side, species, name, HP, highest HP, status, "1" if on the field. Empty
// before the battle.
JNIEXPORT jobjectArray JNICALL
Java_org_dolphinemu_dolphinemu_features_xdnetplay_BattleStyleBridge_nativeWatchScore(JNIEnv* env,
                                                                                     jobject)
{
  std::vector<std::string> flat;
  if (const auto score = XDBattleRecorder::GetScore())
  {
    for (size_t side = 0; side < score->size(); ++side)
    {
      for (const XDBattleRecorder::ScoreMember& member : (*score)[side].members)
      {
        flat.insert(flat.end(), {std::to_string(side), std::to_string(member.species), member.name,
                                 std::to_string(member.hp), std::to_string(member.max_hp),
                                 member.status, member.out ? "1" : "0"});
      }
    }
  }
  return SpanToJStringArray(env, flat);
}

JNIEXPORT jboolean JNICALL
Java_org_dolphinemu_dolphinemu_features_xdnetplay_BattleStyleBridge_nativeIsBotBattle(JNIEnv*,
                                                                                      jobject)
{
  return static_cast<jboolean>(XDNetplay::PracticeBattle::IsArmed());
}

// A practice boot that never started (the player backed out of it): the bot and its ports go.
// Not while a game runs; the end of a practice battle cleans up by itself.
JNIEXPORT void JNICALL
Java_org_dolphinemu_dolphinemu_features_xdnetplay_BattleStyleBridge_nativeCancelPractice(JNIEnv*,
                                                                                         jobject)
{
  if (!Core::IsUninitialized(Core::System::GetInstance()))
    return;
  DropPracticeBoot();
}

// Saved teams for the Submit Team sheet (UICommon/XDNetplay/TeamInjector.h). Local files only.
JNIEXPORT jobjectArray JNICALL
Java_org_dolphinemu_dolphinemu_features_xdnetplay_SaveImportBridge_nativeListSavedTeams(JNIEnv* env,
                                                                                       jobject)
{
  const std::vector<std::string> names = XDNetplay::ListSavedTeams();
  return SpanToJStringArray(env, std::span<const std::string>(names));
}

JNIEXPORT jstring JNICALL
Java_org_dolphinemu_dolphinemu_features_xdnetplay_SaveImportBridge_nativeLoadSavedTeam(
    JNIEnv* env, jobject, jstring name)
{
  return ToJString(env, XDNetplay::LoadSavedTeam(GetJString(env, name)).value_or(""));
}

JNIEXPORT jstring JNICALL
Java_org_dolphinemu_dolphinemu_features_xdnetplay_SaveImportBridge_nativeSaveTeam(JNIEnv* env,
                                                                                 jobject,
                                                                                 jstring name,
                                                                                 jstring text)
{
  return ToJString(env, XDNetplay::SaveTeamText(GetJString(env, name), GetJString(env, text)));
}

JNIEXPORT jboolean JNICALL
Java_org_dolphinemu_dolphinemu_features_xdnetplay_SaveImportBridge_nativeDeleteSavedTeam(
    JNIEnv* env, jobject, jstring name)
{
  return XDNetplay::DeleteSavedTeam(GetJString(env, name)) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_org_dolphinemu_dolphinemu_features_xdnetplay_SaveImportBridge_nativeGetRecordLinkTraffic(
    JNIEnv*, jobject)
{
  return Config::Get(Config::MAIN_XD_RECORD_LINK_TRAFFIC) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL
Java_org_dolphinemu_dolphinemu_features_xdnetplay_SaveImportBridge_nativeSetRecordLinkTraffic(
    JNIEnv*, jobject, jboolean on)
{
  // Read when the next game's first GBA starts (GBADetectLog::OnDeviceCreated).
  Config::SetBaseOrCurrent(Config::MAIN_XD_RECORD_LINK_TRAFFIC, on == JNI_TRUE);
  Config::Save();
}

JNIEXPORT void JNICALL
Java_org_dolphinemu_dolphinemu_features_xdnetplay_SaveImportBridge_nativeFlushDetectLog(JNIEnv*,
                                                                                        jobject)
{
  // Share Log: a game may still be running, so write out what the live log holds first.
#ifdef HAS_LIBMGBA
  GBADetectLog::Flush();
#endif
}

// ---------------------------------------------------------------------------
// Save-import bridge (Kotlin counterpart: features/xdnetplay/SaveImportBridge)
// ---------------------------------------------------------------------------
//
// Opt-in import of a user's own Gen 3 save over a GBA socket's bundled
// team-editor save. ALL of the logic lives in UICommon/XDNetplay/SaveImport,
// shared verbatim with the desktop launcher: the validation (size, structure,
// checksums, save-game vs port-ROM match), the refusals while emulation or a
// hosted room owns the save, the once-only <save>.preimport backup, the
// tmp/readback/rename write, and the per-port ImportedSave2/3 config
// bookkeeping. This bridge only ferries a REAL file path in -- the Kotlin
// side copies the SAF content:// pick to one first, exactly like the ROM
// picker, because the core reads plain files -- and the user-displayable
// outcome back.
//
// Outcome encoding (String[2], shared with SaveImportBridge.kt):
//   [0] "1" success / "0" refusal
//   [1] user-displayable message (import success/refusal text from the core;
//       empty on a successful restore, where Kotlin shows its own string)
// device is 1 (GBA port 2, your side) or 2 (GBA port 3, the guest slot),
// matching TeamRole.deviceNumber and the desktop launcher.

JNIEXPORT jobjectArray JNICALL
Java_org_dolphinemu_dolphinemu_features_xdnetplay_SaveImportBridge_nativeImportUserSave(
    JNIEnv* env, jobject, jstring jsource_path, jint device)
{
  std::string status;
  std::string error;
  const bool ok =
      XDNetplay::SaveImport::ImportUserSave(GetJString(env, jsource_path), device, &status, &error);
  const std::vector<std::string> outcome{ok ? "1" : "0", ok ? status : error};
  return SpanToJStringArray(env, outcome);
}

JNIEXPORT jobjectArray JNICALL
Java_org_dolphinemu_dolphinemu_features_xdnetplay_SaveImportBridge_nativeRestoreDefaultSave(
    JNIEnv* env, jobject, jint device)
{
  std::string error;
  const bool ok = XDNetplay::SaveImport::RestoreDefaultSave(device, &error);
  const std::vector<std::string> outcome{ok ? "1" : "0", ok ? std::string{} : error};
  return SpanToJStringArray(env, outcome);
}

JNIEXPORT void JNICALL
Java_org_dolphinemu_dolphinemu_features_xdnetplay_SaveImportBridge_nativeHealLeftoverSession(
    JNIEnv*, jobject)
{
  // Boundary heal for a killed session's leftovers, callable from the screens
  // that read the socket saves (launcher checklist, team editor). Mirrors the
  // desktop launcher's showEvent heal; no-op unless leftovers exist, refuses
  // while a room or emulation is live.
  XDNetplay::DisposableSave::HealLeftoverSession();
}

// ---------------------------------------------------------------------------
// Format bridge (Kotlin counterpart: features/xdnetplay/FormatBridge)
// ---------------------------------------------------------------------------
//
// Everything Kotlin knows about a format comes from here, straight out of
// UICommon/XDNetplay/FormatRules: the ordered list every picker shows, names,
// lobby tags, which formats carry team rules, the fixed level, and the
// PASTE-TIME validation. The ruleset lives ONLY in FormatRules -- the same
// code the enforcing gates run (the Start gate, the guest-submission gate in
// the host's TeamInjector) -- so a note shown here and a refusal shown there
// can never disagree. The validators are advisory by contract: the Kotlin
// callers render the result as a non-blocking "note:" and still allow
// saving/pasting; only the gates block.
//
// Both validators return "" for "no complaint" (legal, or nothing
// parseable/readable to judge) and otherwise one human-readable reason from
// FormatRules, e.g. "banned species: Kyogre" / "duplicate item: Leftovers (x2)".

// The ordered format list with the MultiEnabled flag applied.
JNIEXPORT jintArray JNICALL
Java_org_dolphinemu_dolphinemu_features_xdnetplay_FormatBridge_nativeSelectableFormats(JNIEnv* env,
                                                                                    jobject)
{
  return ToJIntArray(env, XDNetplay::FormatRules::SelectableFormats(
                              Config::Get(Config::MAIN_XD_MULTI_ENABLED)));
}

// Every known format id, Multi included whatever the flag says.
JNIEXPORT jintArray JNICALL
Java_org_dolphinemu_dolphinemu_features_xdnetplay_FormatBridge_nativeKnownFormats(JNIEnv* env,
                                                                                jobject)
{
  return ToJIntArray(env, XDNetplay::FormatRules::KnownFormats());
}

JNIEXPORT jint JNICALL
Java_org_dolphinemu_dolphinemu_features_xdnetplay_FormatBridge_nativeFixedLevel(JNIEnv*, jobject,
                                                                              jint jformat)
{
  return XDNetplay::FormatRules::FormatFixedLevel(jformat);
}

JNIEXPORT jboolean JNICALL
Java_org_dolphinemu_dolphinemu_features_xdnetplay_FormatBridge_nativeHasTeamRules(JNIEnv*, jobject,
                                                                                jint jformat)
{
  return XDNetplay::FormatRules::HasTeamRules(jformat) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jstring JNICALL
Java_org_dolphinemu_dolphinemu_features_xdnetplay_FormatBridge_nativeDisplayName(JNIEnv* env,
                                                                               jobject,
                                                                               jint jformat)
{
  return ToJString(env, XDNetplay::FormatRules::FormatListLabel(jformat));
}

JNIEXPORT jstring JNICALL
Java_org_dolphinemu_dolphinemu_features_xdnetplay_FormatBridge_nativeSessionTag(JNIEnv* env,
                                                                              jobject,
                                                                              jint jformat)
{
  return ToJString(env, XDNetplay::FormatRules::FormatSessionTag(jformat));
}

// Showdown-text form (the Submit Team sheet's draft), judged under jformat
// (the room's format in a room, else this device's pick). Shared core's own
// parser + Gen3Data resolution, so names resolve exactly as MonFactory will
// resolve them at build time. A pokepast.es LINK parses to no sets and gets no
// note -- it cannot be inspected without fetching; the host's gate still
// enforces on the fetched text.
JNIEXPORT jstring JNICALL
Java_org_dolphinemu_dolphinemu_features_xdnetplay_FormatBridge_nativeValidateShowdown(
    JNIEnv* env, jobject, jstring jtext, jint jformat)
{
  if (!XDNetplay::FormatRules::HasTeamRules(jformat))
    return ToJString(env, "");
  const XDNetplay::Gen3Data* data = CachedGen3Data();
  if (data == nullptr)
    return ToJString(env, "");

  const XDNetplay::FormatRules::Verdict verdict = XDNetplay::FormatRules::ValidateSets(
      jformat, XDNetplay::ShowdownParser::ParseTeam(GetJString(env, jtext)), *data);
  return ToJString(env, verdict.ok ? std::string{} : verdict.reason);
}

// Built-mon form (the team editor's in-memory party): parallel arrays of
// INTERNAL (Hoenn) species ids, held-item ids and levels, plus four internal
// move ids per mon, exactly as Kotlin's Gen3Mon carries them; FormatRules maps
// internal ids to National dex numbers before the ban list applies, and
// display names in the reason come from Gen3Data or the fixed ban tables.
JNIEXPORT jstring JNICALL
Java_org_dolphinemu_dolphinemu_features_xdnetplay_FormatBridge_nativeValidateParty(
    JNIEnv* env, jobject, jint jformat, jintArray jspecies, jintArray jitems, jintArray jlevels,
    jintArray jmoves)
{
  if (!XDNetplay::FormatRules::HasTeamRules(jformat))
    return ToJString(env, "");
  const XDNetplay::Gen3Data* data = CachedGen3Data();
  if (data == nullptr)
    return ToJString(env, "");

  const jsize species_len = env->GetArrayLength(jspecies);
  const jsize items_len = env->GetArrayLength(jitems);
  const jsize count = std::min(species_len, items_len);
  std::vector<jint> species(static_cast<size_t>(std::max<jsize>(count, 0)));
  std::vector<jint> items(species.size());
  if (count > 0)
  {
    env->GetIntArrayRegion(jspecies, 0, count, species.data());
    env->GetIntArrayRegion(jitems, 0, count, items.data());
  }

  // Only the FormatRules inputs are populated; pid stays 0, so a species-0
  // entry reads as an empty slot (Gen3Mon::IsEmpty) and is skipped rather
  // than misjudged.
  // Levels ride a third parallel array (0 = unknown, skipped by the level
  // rule) so the Limited formats can warn about over-level mons at paste time.
  std::vector<jint> levels(species.size());
  if (count > 0 && jlevels != nullptr && env->GetArrayLength(jlevels) >= count)
    env->GetIntArrayRegion(jlevels, 0, count, levels.data());
  // Moves: four per mon, 0 = empty slot, for the Doubles OU and Phenac move bans.
  std::vector<jint> moves(species.size() * 4);
  if (count > 0 && jmoves != nullptr && env->GetArrayLength(jmoves) >= count * 4)
    env->GetIntArrayRegion(jmoves, 0, count * 4, moves.data());

  std::vector<XDNetplay::Gen3Mon> party(species.size());
  for (size_t i = 0; i < species.size(); i++)
  {
    party[i].species = static_cast<u32>(species[i]);
    party[i].held_item = static_cast<u32>(items[i]);
    party[i].level = static_cast<u32>(std::max<jint>(levels[i], 0));
    for (size_t m = 0; m < 4; m++)
      party[i].moves[m] = static_cast<u32>(std::max<jint>(moves[i * 4 + m], 0));
  }

  const XDNetplay::FormatRules::Verdict verdict =
      XDNetplay::FormatRules::ValidateParty(jformat, party, *data);
  return ToJString(env, verdict.ok ? std::string{} : verdict.reason);
}

}  // extern "C"

// ---------------------------------------------------------------------------
// Team screens. Kotlin counterpart: features/xdnetplay/TeamsBridge.

namespace
{
std::string JoinStrings(const std::vector<std::string>& values, char separator)
{
  std::string out;
  for (size_t i = 0; i < values.size(); ++i)
  {
    if (i != 0)
      out += separator;
    out += values[i];
  }
  return out;
}

// Pictures come from the ROM set for the player's own GBA; another ROM starts over.
std::optional<XDNetplay::Gen3Sprites::Image> ReadSprite(int species, bool icon)
{
  static std::mutex s_mutex;
  static std::string s_path;
  static std::optional<XDNetplay::Gen3Sprites> s_sprites;
  std::lock_guard lock(s_mutex);
  std::string path = Config::Get(Config::MAIN_GBA_ROM_PATHS[1]);
  if (path.empty() || !File::Exists(path))
    path = Config::Get(Config::MAIN_GBA_ROM_PATHS[2]);
  if (path != s_path)
  {
    s_path = path;
    s_sprites = XDNetplay::Gen3Sprites::OpenFile(path);
  }
  if (!s_sprites)
    return std::nullopt;
  return icon ? s_sprites->Icon(species) : s_sprites->FrontPicture(species);
}
}  // namespace

extern "C" {

// The sample teams of the list for a format key value. Five strings a team: name, group, author,
// source link, Showdown text.
JNIEXPORT jobjectArray JNICALL
Java_org_dolphinemu_dolphinemu_features_xdnetplay_TeamsBridge_nativeSampleTeams(JNIEnv* env,
                                                                                jobject,
                                                                                jint format)
{
  std::vector<std::string> flat;
  for (const XDNetplay::SampleTeam& team : XDNetplay::GetSampleTeams(format))
    flat.insert(flat.end(), {team.name, team.group, team.author, team.source, team.text});
  return SpanToJStringArray(env, std::span<const std::string>(flat));
}

// The thread of that list, "" when it names none.
JNIEXPORT jstring JNICALL
Java_org_dolphinemu_dolphinemu_features_xdnetplay_TeamsBridge_nativeSampleTeamsThread(JNIEnv* env,
                                                                                      jobject,
                                                                                      jint format)
{
  return ToJString(env, XDNetplay::SampleTeamsThreadUrl(format));
}

// The format whose list a format key value shows.
JNIEXPORT jint JNICALL
Java_org_dolphinemu_dolphinemu_features_xdnetplay_TeamsBridge_nativeSampleTeamsFormat(JNIEnv*,
                                                                                      jobject,
                                                                                      jint format)
{
  return XDNetplay::SampleTeamsFormat(format);
}

// The formats that have a list of their own, in picker order.
JNIEXPORT jintArray JNICALL
Java_org_dolphinemu_dolphinemu_features_xdnetplay_TeamsBridge_nativeSampleTeamFormats(JNIEnv* env,
                                                                                      jobject)
{
  return ToJIntArray(env, XDNetplay::SampleTeamFormats());
}

// [0] has rules, [1] allowed, [2] reason, then one string a Pokemon with its fields on separate
// lines: species id, name, types, item, ability, nature, raised stat, lowered stat, level, moves,
// stats. Lists inside a field are separated by tabs.
JNIEXPORT jobjectArray JNICALL
Java_org_dolphinemu_dolphinemu_features_xdnetplay_TeamsBridge_nativeDescribeTeam(JNIEnv* env,
                                                                                 jobject,
                                                                                 jstring text,
                                                                                 jint format)
{
  static const std::optional<XDNetplay::Gen3Data> s_data = XDNetplay::Gen3Data::LoadBundled();
  std::vector<std::string> flat{"0", "1", ""};
  if (s_data)
  {
    const XDNetplay::TeamView view =
        XDNetplay::MakeTeamView(GetJString(env, text), format, *s_data);
    flat = {view.has_rules ? "1" : "0", view.ok ? "1" : "0", view.reason};
    for (const XDNetplay::TeamMonView& mon : view.mons)
    {
      std::vector<std::string> stats;
      for (const int stat : mon.stats)
        stats.push_back(std::to_string(stat));
      flat.push_back(
          JoinStrings({std::to_string(mon.species), mon.name, JoinStrings(mon.types, '\t'),
                       mon.item, mon.ability, mon.nature, std::to_string(mon.nature_plus),
                       std::to_string(mon.nature_minus), std::to_string(mon.level),
                       JoinStrings(mon.moves, '\t'), JoinStrings(stats, '\t')},
                      '\n'));
    }
  }
  return SpanToJStringArray(env, std::span<const std::string>(flat));
}

// The pixels (ARGB, a square) with the lowest visible row's number after them, or null.
JNIEXPORT jintArray JNICALL
Java_org_dolphinemu_dolphinemu_features_xdnetplay_TeamsBridge_nativeSprite(JNIEnv* env, jobject,
                                                                           jint species,
                                                                           jboolean icon)
{
  const auto image = ReadSprite(species, icon == JNI_TRUE);
  if (!image)
    return nullptr;
  std::vector<jint> values(image->argb.begin(), image->argb.end());
  values.push_back(image->bottom);
  const jintArray array = env->NewIntArray(static_cast<jsize>(values.size()));
  if (array)
    env->SetIntArrayRegion(array, 0, static_cast<jsize>(values.size()), values.data());
  return array;
}

// A trainer's picture (ARGB, TrainerFaces::WIDTH x HEIGHT) from the XD disc at `path`, or null.
JNIEXPORT jintArray JNICALL
Java_org_dolphinemu_dolphinemu_features_xdnetplay_TeamsBridge_nativeTrainerFace(JNIEnv* env,
                                                                                jobject,
                                                                                jstring path,
                                                                                jint model_id)
{
  static std::mutex s_mutex;
  static std::string s_path;
  static std::optional<XDNetplay::TrainerFaces> s_faces;
  std::lock_guard lock(s_mutex);
  const std::string disc_path = GetJString(env, path);
  if (disc_path != s_path)
  {
    s_path = disc_path;
    s_faces = XDNetplay::TrainerFaces::OpenDisc(disc_path);
  }
  const auto image = s_faces ? s_faces->Face(model_id) : std::nullopt;
  if (!image)
    return nullptr;
  return ToJIntArray(env, std::vector<int>(image->argb.begin(), image->argb.end()));
}

}  // extern "C"
