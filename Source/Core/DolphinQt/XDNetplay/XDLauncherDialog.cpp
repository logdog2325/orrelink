// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "DolphinQt/XDNetplay/XDLauncherDialog.h"

#include <array>
#include <algorithm>
#include <initializer_list>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <QAbstractItemModel>
#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QUrl>
#include <QVBoxLayout>
#include <QWidget>

#include "Common/Config/Config.h"
#include "Common/FileUtil.h"
#include "Common/IniFile.h"
#include "Common/IOFile.h"
#include "Common/StringUtil.h"
#include "Common/Version.h"

#include "Core/Config/MainSettings.h"
#ifdef HAS_LIBMGBA
#include "Core/HW/GBADetectLog.h"
#endif
#include "Core/Core.h"
#include "Core/System.h"
#include "Core/Config/NetplaySettings.h"
#include "Core/HW/GBACore.h"

#include "Core/HW/GBAPad.h"
#include "Core/HW/SI/SI_Device.h"
#include "DolphinQt/Config/Mapping/MappingWindow.h"
#include "DolphinQt/QtUtils/ModalMessageBox.h"
#include "DolphinQt/QtUtils/NonDefaultQPushButton.h"
#include "DolphinQt/QtUtils/QueueOnObject.h"
#include "DolphinQt/Settings.h"
#include "DolphinQt/XDNetplay/OrreStyle.h"
#include "DolphinQt/XDNetplay/TeamEditorDialog.h"
#include "DolphinQt/XDNetplay/TeamsPage.h"
#include "DolphinQt/XDNetplay/XDNetplayConfig.h"
#include "DolphinQt/XDNetplay/XDStyleCombo.h"
#include "InputCommon/ControllerEmu/ControllerEmu.h"
#include "InputCommon/ControllerInterface/ControllerInterface.h"
#include "InputCommon/InputConfig.h"
#include "UICommon/XDNetplay/TeamInjector.h"

#include "UICommon/GameFile.h"
#include "UICommon/NetPlayIndex.h"
#include "UICommon/XDNetplay/BattleCustomizer.h"
#include "UICommon/XDNetplay/DisposableSave.h"
#include "UICommon/XDNetplay/FormatRules.h"
#include "UICommon/XDNetplay/Gen3Save.h"
#include "UICommon/XDNetplay/PracticeBattle.h"
#include "UICommon/XDNetplay/SampleTeams.h"
#include "UICommon/XDNetplay/SaveImport.h"
#include "UICommon/XDNetplay/Version.h"
#include "UICommon/XDNetplay/WatchBattle.h"

using OrreStyle::MenuRow;

// Frameless, vertical-only scroll area whose size hints come from its content:
// preferred = content + one scrollbar width (so the bar never steals width from
// the wrapped notes), minimum WIDTH = content minimum + scrollbar (the horizontal
// bar is off, so a narrower viewport would clip), minimum HEIGHT stays tiny so
// the window can always be shrunk to fit a short screen (the field report: a
// 768-px laptop could not show the bottom of the launcher, and Windows will not
// let a title bar be dragged above the screen edge).
class LauncherScrollArea final : public QScrollArea
{
public:
  LauncherScrollArea()
  {
    setWidgetResizable(true);
    setFrameStyle(QFrame::NoFrame);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Expanding);
    // Paint the dialog's Window colour, not QPalette::Base (white on Windows).
    viewport()->setAutoFillBackground(false);
  }

  QSize sizeHint() const override
  {
    if (!widget())
      return QScrollArea::sizeHint();
    return widget()->sizeHint() + QSize(verticalScrollBar()->sizeHint().width(), 0) +
           QSize(2 * frameWidth(), 2 * frameWidth());
  }

  QSize minimumSizeHint() const override
  {
    const QSize base = QScrollArea::minimumSizeHint();
    if (!widget())
      return base;
    return QSize(widget()->minimumSizeHint().width() + verticalScrollBar()->sizeHint().width() +
                     2 * frameWidth(),
                 base.height());
  }
};

// Windows 11 frame: ~31-39 px title bar + 8 px bottom border (logical px);
// macOS/Linux are smaller. Pre-show, frameGeometry() is unreliable, so reserve.
constexpr int WINDOW_CHROME_HEIGHT = 48;

constexpr size_t GBA_HEADER_TITLE_OFFSET = 0xA0;
constexpr size_t GBA_HEADER_FIXED_OFFSET = 0xB2;
constexpr u8 GBA_HEADER_FIXED_VALUE = 0x96;
constexpr std::string_view EMERALD_TITLE_PREFIX = "POKEMON EMER";

// Cheap header check used by the manual picker: any GBA ROM will do there,
// the user explicitly chose the file.
bool HasGbaHeader(const std::string& path)
{
  File::IOFile rom(path, "rb");
  u8 fixed_value = 0;
  return rom && rom.Seek(GBA_HEADER_FIXED_OFFSET, File::SeekOrigin::Begin) &&
         rom.ReadBytes(&fixed_value, sizeof(fixed_value)) && fixed_value == GBA_HEADER_FIXED_VALUE;
}

// Strict check used by auto-discovery so a random GBA ROM sitting next to the
// ISO is not grabbed: valid header byte plus a "POKEMON EMER" internal title.
bool IsEmeraldRom(const std::string& path)
{
  File::IOFile rom(path, "rb");
  std::array<char, 12> title{};
  if (!rom || !rom.Seek(GBA_HEADER_TITLE_OFFSET, File::SeekOrigin::Begin) ||
      !rom.ReadBytes(title.data(), title.size()))
  {
    return false;
  }
  if (!std::string_view(title.data(), title.size()).starts_with(EMERALD_TITLE_PREFIX))
    return false;

  u8 fixed_value = 0;
  return rom.Seek(GBA_HEADER_FIXED_OFFSET, File::SeekOrigin::Begin) &&
         rom.ReadBytes(&fixed_value, sizeof(fixed_value)) && fixed_value == GBA_HEADER_FIXED_VALUE;
}

bool EmeraldRomConfigured()
{
  const std::string rom_path = Config::Get(Config::MAIN_GBA_ROM_PATHS[1]);
  return !rom_path.empty() && File::Exists(rom_path);
}

// Import an Emerald dump: copy it into the GBA user directory and point both
// GBA ports at the copy. Shared by the manual picker and auto-discovery.
bool ImportEmeraldRom(const std::string& source)
{
  const std::string destination = File::GetUserPath(D_GBAUSER_IDX) + "EMERALD.gba";
  if (source != destination)
  {
    File::CreateFullPath(destination);
    if (!File::CopyRegularFile(source, destination))
      return false;
  }
  Config::SetBaseOrCurrent(Config::MAIN_GBA_ROM_PATHS[1], destination);
  Config::SetBaseOrCurrent(Config::MAIN_GBA_ROM_PATHS[2], destination);
  Config::Save();
  return true;
}

bool TeamSavesInstalled()
{
#ifdef HAS_LIBMGBA
  const std::string rom2 = Config::Get(Config::MAIN_GBA_ROM_PATHS[1]);
  const std::string rom3 = Config::Get(Config::MAIN_GBA_ROM_PATHS[2]);
  return !rom2.empty() && !rom3.empty() && File::Exists(HW::GBA::Core::GetSavePath(rom2, 1)) &&
         File::Exists(HW::GBA::Core::GetSavePath(rom3, 2));
#else
  return false;
#endif
}

#ifdef HAS_LIBMGBA
// The save file GBA socket |device| (1 = port 2, 2 = port 3) boots from, or
// empty while no ROM is configured. Same ROM fallback as the team editor and
// TeamInjector: the socket's own ROM, then the other socket's (a
// launcher-made setup points both ports at one Emerald dump).
std::string SaveSlotPath(int device)
{
  std::string rom = Config::Get(Config::MAIN_GBA_ROM_PATHS[device]);
  if (rom.empty() || !File::Exists(rom))
    rom = Config::Get(Config::MAIN_GBA_ROM_PATHS[device == 1 ? 2 : 1]);
  if (rom.empty() || !File::Exists(rom))
    return {};
  return HW::GBA::Core::GetSavePath(rom, device);
}
#endif

bool VsSaveInstalled()
{
  return File::Exists(File::GetUserPath(D_GCUSER_IDX) + "USA/Card A/01-GXXE-PokemonXD.gci");
}

// The Teams row counts the sample teams of the current format's own list, which may be empty.
QString TeamsRowDetail()
{
  const size_t samples = XDNetplay::GetSampleTeams(Config::Get(Config::MAIN_XD_FORMAT)).size();
  return samples ? QObject::tr("Your teams and %1 sample teams").arg(samples) :
                   QObject::tr("Your teams");
}

// The teams a bot can play. Item data is the team's name as the setting stores it; empty for a
// random one.
QComboBox* MakeTeamCombo(const std::string& stored_team)
{
  auto* combo = new QComboBox;
  combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
  combo->setMinimumContentsLength(16);
  combo->setToolTip(QObject::tr("Sample teams, then your saved teams. Random picks a sample team "
                                "that the current format allows, anew for each battle."));
  combo->addItem(QObject::tr("Random sample team"), QString());
  // Only the sample teams of the current format; its list may be empty.
  const int sample_format = XDNetplay::SampleTeamsFormat(Config::Get(Config::MAIN_XD_FORMAT));
  const std::vector<XDNetplay::SampleTeam>& samples = XDNetplay::GetSampleTeams(sample_format);
  if (!samples.empty())
    combo->insertSeparator(combo->count());
  for (const XDNetplay::SampleTeam& team : samples)
  {
    const QString team_name = QString::fromStdString(team.name);
    combo->addItem(team_name, team_name);
  }
  bool first_saved = true;
  for (const std::string& saved : XDNetplay::ListSavedTeams())
  {
    // A sample team of the same name in this list would be the one that plays.
    if (XDNetplay::FindSampleTeam(saved, sample_format))
      continue;
    if (first_saved)
      combo->insertSeparator(combo->count());
    first_saved = false;
    const QString team_name = QString::fromStdString(saved);
    combo->addItem(team_name, team_name);
  }
  // A team that is gone shows as random, which is also what then plays.
  const int index =
      stored_team.empty() ? 0 : combo->findData(QString::fromStdString(stored_team));
  combo->setCurrentIndex(std::max(index, 0));
  return combo;
}

// A sample team of another format shows as random in the list above. It is kept for when its
// format is back, unless the player picks a team.
bool IsForAnotherFormat(const std::string& stored_team, const QComboBox* combo)
{
  return XDNetplay::FindSampleTeam(stored_team) &&
         combo->findData(QString::fromStdString(stored_team)) < 0;
}

QComboBox* MakeStyleCombo(XDNetplay::StyleCombo::Table table, int id)
{
  auto* combo = new QComboBox;
  combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
  combo->setMinimumContentsLength(16);
  XDNetplay::StyleCombo::Populate(combo, table);
  XDNetplay::StyleCombo::SelectId(combo, id);
  return combo;
}

// Shows the saved ports again that a practice or watched battle covered for its own run.
void UncoverMultiPorts()
{
  for (const int port : {0, 3})
    Config::DeleteKey(Config::LayerType::CurrentRun, Config::GetInfoForSIDevice(port));
}

// For every boot that is not a practice battle. A practice battle that is running is left alone:
// the netplay buttons get here before the main window refuses them.
void CancelPractice()
{
  if (Core::IsUninitialized(Core::System::GetInstance()))
    XDNetplay::PracticeBattle::Cancel();
}

void PrepareNetplayConfig()
{
  CancelPractice();
  XDNetplay::EnsureGbaConfig();
  Config::SetBaseOrCurrent(Config::NETPLAY_TRAVERSAL_CHOICE, "traversal");
  if (Config::Get(Config::NETPLAY_NICKNAME).empty())
    Config::SetBaseOrCurrent(Config::NETPLAY_NICKNAME, "Player");
}

// Hosting only: publish the room to Dolphin's public session index.
//
// This closes a hole that made the whole desktop lobby look empty. The XD
// launcher's Host button used to write nothing but the traversal settings, and
// NETPLAY_USE_INDEX defaults to false -- so NetPlayServer::SetupIndex()
// early-returned and every desktop host was invisible both in the session
// browser and to the auto-matcher, while Android hosts (which do set the key,
// in FindBattlesActivity.hostPublicBattle) showed up fine. Desktop now matches
// Android.
//
// SetupIndex() also refuses to publish with an empty region, so fall back to
// "NA" when the user has never picked one. The region is only ever a browser
// filter and the matcher deliberately ignores it: a player base this small,
// split seven ways by continent, would never find each other.
//
// |open_challenge| clears any index password. The launcher has no password UI,
// so a leftover password could only come from the NetPlay Browser's publish
// panel -- worth respecting for a deliberate Host click, but an auto-matched
// room must be joinable by a stranger (and the matcher skips password rooms
// anyway, so leaving one set would make the host unmatchable by its own
// opponents).
//
// Timing worth knowing when debugging "my room is not findable": SetupIndex()
// runs from the NetPlayServer constructor, BEFORE MainWindow::NetPlayHost gets
// to ChangeGame(), so the very first publish carries game_id "UNKNOWN" and
// LooksLikeXdSession rejects it. NetPlayServer's ping loop pushes the real
// name through NetPlayIndex::SetGame() within ~1s and the index's own
// notification loop uploads it every 5s, so a room becomes matchable a few
// seconds after it opens -- irrelevant when waiting minutes for an opponent,
// but it does mean two clients searching in the same instant can both end up
// hosting. Searching again resolves it.
void PreparePublishConfig(bool open_challenge)
{
  Config::SetBaseOrCurrent(Config::NETPLAY_USE_INDEX, true);
  // The "[Orre] " / "[OU] " room tags ride the published name from the host's
  // Format pick -- labels only, no matchmaking filter change; with Format =
  // Free the name is byte-identical to before the feature.
  Config::SetBaseOrCurrent(
      Config::NETPLAY_INDEX_NAME,
      XDNetplay::MakeOpenSessionName(Config::Get(Config::NETPLAY_NICKNAME),
                                     Config::Get(Config::MAIN_XD_FORMAT)));
  if (Config::Get(Config::NETPLAY_INDEX_REGION).empty())
    Config::SetBaseOrCurrent(Config::NETPLAY_INDEX_REGION, "NA");
  if (open_challenge)
    Config::SetBaseOrCurrent(Config::NETPLAY_INDEX_PASSWORD, "");
}

// Pick the room "Search for Match" should join, or nothing to host instead.
//
// The rules are deliberately dumb so that both platforms reach the same answer
// and a failed match is explainable:
//   * same build -- netplay only connects between identical git hashes
//     (GetScmRevGitStr), and the index keys on GetScmDescStr, so a foreign
//     build's room is unjoinable by construction. The server-side filter
//     already asks for this; re-checking costs nothing and the index is a
//     third-party service we do not control.
//   * looks like Pokemon XD (see XDNetplay::LooksLikeXdSession -- the index's
//     "game" field is a display name, not a game id).
//   * exactly one player waiting. Zero would be a room mid-teardown; two is a
//     battle already under way, and XD's link is strictly two-player.
//   * not in game, not password protected.
//   * first hit in index order wins. The index returns rooms in the order they
//     registered, so this is "join whoever has been waiting longest" -- and,
//     more importantly, it is deterministic, which makes a bad match
//     reproducible instead of a coin flip.
std::optional<NetPlaySession> PickMatch(const std::vector<NetPlaySession>& sessions)
{
  for (const NetPlaySession& session : sessions)
  {
    if (session.version != Common::GetScmDescStr())
      continue;
    if (!XDNetplay::LooksLikeXdSession(session.game_id))
      continue;
    if (session.player_count != 1 || session.in_game || session.has_password)
      continue;
    // A Multi room is a tester's, waiting for three more players, not a 1v1 opponent.
    if (session.name.starts_with(
            XDNetplay::FormatRules::FormatSessionTag(XDNetplay::FormatRules::FORMAT_MULTI)))
    {
      continue;
    }
    return session;
  }
  return std::nullopt;
}


XDLauncherDialog::XDLauncherDialog(const GameListModel& game_list_model, QWidget* parent)
    : QDialog(parent), m_game_list_model(game_list_model)
{
  setWindowTitle(tr("OrreLink Launcher"));

  // Old "Use defaults" mappings (T/G/F/H) become the current WASD ones here,
  // before the checklist reads them.
  XDNetplay::MigrateLegacyGbaDefaults();

  CreateMainLayout();
  ConnectWidgets();
}

void XDLauncherDialog::ChecklistRow::SetOk(bool ok) const
{
  status->SetOk(ok);
  home_mark->SetOk(ok);
}

void XDLauncherDialog::CreateMainLayout()
{
  m_pages = new QStackedWidget;
  m_pages->addWidget(CreateHomePage());
  m_pages->addWidget(CreateSettingsPage());
  m_pages->addWidget(CreateSetupPage());
  m_teams_page = new TeamsPage;
  m_pages->addWidget(m_teams_page);

  // The style sheet sits on the backdrop, so windows opened from here (controller mapping,
  // message boxes) keep Dolphin's own look.
  auto* backdrop = new OrreStyle::Backdrop;
  auto* backdrop_layout = new QVBoxLayout(backdrop);
  backdrop_layout->setContentsMargins(0, 0, 0, 0);
  backdrop_layout->addWidget(m_pages);

  auto* outer = new QVBoxLayout(this);
  outer->setContentsMargins(0, 0, 0, 0);
  outer->addWidget(backdrop);
}

QWidget* XDLauncherDialog::CreateHomePage()
{
  auto* host = new MenuRow(tr("Host battle"), tr("Open a room and send the code to your opponent"));
  m_host_button = host;

  auto* join = new MenuRow(tr("Join battle"), tr("Enter your opponent's code"));
  m_join_button = join;
  m_join_code_edit = new QLineEdit;
  m_join_code_edit->setPlaceholderText(tr("Host code"));
  m_join_code_edit->setAccessibleName(tr("Host code"));
  m_join_code_edit->setFixedWidth(OrreStyle::Px(190));
  join->SetControl(m_join_code_edit);

  // The headline action: one button, no codes to trade.
  auto* search =
      new MenuRow(tr("Search for match"), tr("Find someone who is waiting for a battle"));
  m_search_button = search;
  m_search_button->setToolTip(tr("Looks for someone already waiting and joins them. "
                                 "If nobody is waiting, hosts a public room and waits "
                                 "for an opponent."));
  m_browse_button = new NonDefaultQPushButton(tr("Browse rooms"));
  search->SetControl(m_browse_button);
  // Empty until a search runs, so there is no permanently blank line.
  m_match_status = OrreStyle::MakeNote(QString());
  m_match_status->hide();

  m_practice_row = new MenuRow(tr("Practice battle"));
  m_practice_row->setToolTip(tr("Plays Pokémon XD offline against a bot on the second GBA. "
                                "The bot has its own save, so yours are not changed."));
  m_practice_opponent_button = new NonDefaultQPushButton(tr("Change opponent..."));
  m_practice_opponent_button->setToolTip(tr("The bot's name, trainer and team."));
  m_practice_row->SetControl(m_practice_opponent_button);
  RefreshPracticeRow();

  const QString bot_name = QString::fromUtf8(XDNetplay::PracticeBattle::DEFAULT_NAME);
  m_watch_row = new MenuRow(tr("Watch a battle"), tr("%1 against %1").arg(bot_name));
  m_watch_row->setToolTip(tr("The bot plays both sides offline. Each battle's log goes to "
                             "Battle records. Your saves are not used."));
  m_end_battle_button = new NonDefaultQPushButton(tr("End battle"));
  m_end_battle_button->setToolTip(tr("Stops the game and keeps the log."));
  m_watch_row->SetControl(m_end_battle_button);
  m_end_battle_button->hide();

  // RefreshHome writes the detail: the count is that of the format's own sample teams.
  m_teams_row = new MenuRow(tr("Teams"));
  m_settings_row =
      new MenuRow(tr("Battle settings"), tr("Format, timer, trainers, music, location"));

  m_stage = new OrreStyle::TeamStage;
  auto* left = new QWidget;
  auto* left_layout = new QVBoxLayout(left);
  left_layout->setContentsMargins(0, 0, 0, 0);
  left_layout->setSpacing(OrreStyle::Px(7));
  for (QWidget* row : std::initializer_list<QWidget*>{host, join, search, m_match_status,
                                                      m_practice_row, m_watch_row, m_teams_row,
                                                      m_settings_row})
  {
    left_layout->addWidget(row);
  }
  left_layout->addWidget(m_stage, 1);

  QVBoxLayout* panel_layout;
  QFrame* const panel = OrreStyle::MakePanel(tr("Next battle"), &panel_layout);
  auto* team_row = new QHBoxLayout;
  m_team_name = new QLabel;
  m_team_name->setProperty("tone", QStringLiteral("name"));
  m_team_name->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  m_change_team_button = new NonDefaultQPushButton(tr("Change team"));
  team_row->addWidget(m_team_name, 1);
  team_row->addWidget(m_change_team_button);
  m_team_verdict = new QLabel;
  m_team_verdict->setWordWrap(true);
  panel_layout->addLayout(team_row);
  panel_layout->addWidget(m_team_verdict);
  auto* facts = new QGridLayout;
  facts->setVerticalSpacing(OrreStyle::Px(6));
  facts->setHorizontalSpacing(OrreStyle::Px(16));
  facts->setColumnStretch(1, 1);
  int fact_row = 0;
  const auto add_fact = [&](const QString& label) {
    auto* value = new QLabel;
    value->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    facts->addWidget(OrreStyle::MakeNote(label), fact_row, 0);
    facts->addWidget(value, fact_row++, 1);
    return value;
  };
  m_home_format = add_fact(tr("Format"));
  m_home_model = add_fact(tr("Trainer"));
  m_home_music = add_fact(tr("Music"));
  m_home_venue = add_fact(tr("Location"));
  panel_layout->addLayout(facts);

  auto* setup_heading = new QHBoxLayout;
  setup_heading->addWidget(OrreStyle::MakeHeading(tr("Set-up check")), 1);
  m_setup_button = new NonDefaultQPushButton(tr("Open"));
  m_setup_button->setAccessibleName(tr("Open set-up"));
  setup_heading->addWidget(m_setup_button);
  panel_layout->addSpacing(OrreStyle::Px(8));
  panel_layout->addLayout(setup_heading);
  auto* checks = new QGridLayout;
  checks->setVerticalSpacing(OrreStyle::Px(8));
  checks->setHorizontalSpacing(OrreStyle::Px(10));
  checks->setColumnStretch(1, 1);
  checks->setColumnStretch(3, 1);
  int check = 0;
  const auto add_check = [&](ChecklistRow* row, const QString& label) {
    row->home_mark = new OrreStyle::Mark;
    checks->addWidget(row->home_mark, check / 2, check % 2 * 2);
    checks->addWidget(new QLabel(label), check / 2, check % 2 * 2 + 1);
    check++;
  };
  add_check(&m_game_row, tr("Pokémon XD"));
  add_check(&m_rom_row, tr("Emerald ROM"));
  add_check(&m_bios_row, tr("GBA BIOS"));
  add_check(&m_gba_input_row, tr("GBA controls"));
  add_check(&m_team_saves_row, tr("Team saves"));
  add_check(&m_vs_save_row, tr("XD save"));
  panel_layout->addLayout(checks);
  panel_layout->addStretch(1);

  m_boot_button = new NonDefaultQPushButton(tr("Play solo"));
  m_last_battle_button = new NonDefaultQPushButton(tr("Battle records"));
  m_last_battle_button->setToolTip(tr("Open the folder of battle transcripts: each turn's moves "
                                      "and HP changes, written when the game stops."));
  // Share Log: the desktop counterpart of Android's Share button. Every session
  // writes GBA/gba_detect_<date>.log under the user folder -- on Windows that is
  // %APPDATA%\Dolphin Emulator, a hidden folder people cannot find -- so this
  // saves the newest one where the player picks (Desktop by default) and opens
  // that folder, ready to drop into Discord.
  m_share_log_button = new NonDefaultQPushButton(tr("Share log..."));
  m_share_log_button->setToolTip(
      tr("Save the newest session log (gba_detect_*.log) to a place of your choice and open "
         "that folder, so you can send it. Send the newest one after a problem."));
  auto* version = OrreStyle::MakeNote(tr("OrreLink %1").arg(QString::fromUtf8(XDNetplay::VERSION)));

  auto* split = new QWidget;
  auto* split_layout = new QHBoxLayout(split);
  split_layout->setContentsMargins(0, 0, 0, 0);
  split_layout->setSpacing(OrreStyle::Px(22));
  split_layout->addWidget(left, 8);
  split_layout->addWidget(panel, 5);
  QLabel* context;
  auto* page = OrreStyle::MakePage(
      tr("OrreLink"), split,
      {m_boot_button, m_last_battle_button, m_share_log_button, nullptr, version}, nullptr,
      &context);
  context->setText(tr("Pokémon XD with Game Boy Advances"));
  return page;
}

// Battle Style: picks the HOST makes. All but the first are purely cosmetic:
// BattleCustomizer turns them into one synced AR code at Start, so both
// players always see the same thing; "Game default" genuinely emits nothing
// and an all-default session stays byte-for-byte stock. Music and venue
// entries after each list's separator are valid but untested in battle --
// their labels say so; venues whose terrain changes a few moves carry that
// in the label too, no extra dialogs. MODELS are field-proven, so their
// lists carry no tier presentation at all: instead, models without a
// pre-rendered bust say "(no portrait)" in their label.
//
// The first row is the battle FORMAT (v1.4.0) -- the one pick that is not
// cosmetic. It is persisted in MAIN_XD_FORMAT exactly like the style keys;
// FormatRules' gates (the Start check, the guest-submission check on
// arrival) do the enforcing, never this dropdown.
QWidget* XDLauncherDialog::CreateSettingsPage()
{
  QVBoxLayout* style_box;
  QFrame* const left = OrreStyle::MakePanel(tr("When you host"), &style_box);
  auto* style_layout = new QGridLayout;
  style_layout->setVerticalSpacing(OrreStyle::Px(12));
  style_layout->setHorizontalSpacing(OrreStyle::Px(16));
  int style_row = 0;
  const auto add_style_combo = [&](const QString& label, const QString& tooltip) {
    auto* description = new QLabel(label);
    auto* combo = new QComboBox;
    // Long entries must not squeeze the rules beside them.
    combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    combo->setMinimumContentsLength(12);
    combo->setAccessibleName(label);
    // The longest entries would otherwise set the width of the whole window.
    combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    combo->setMinimumContentsLength(16);
    if (!tooltip.isEmpty())
    {
      description->setToolTip(tooltip);
      combo->setToolTip(tooltip);
    }
    style_layout->addWidget(description, style_row, 0);
    style_layout->addWidget(combo, style_row, 1);
    style_row++;
    return combo;
  };
  m_format_tip =
      tr("Applies when you host. The host can change it in the room too.\n\n"
         "Orre Colosseum and Hoenn Stadium: the canon ruleset, Lv 100.\n"
         "  No Mewtwo, Mew, Lugia, Ho-Oh, Celebi, Kyogre, Groudon, Rayquaza,\n"
         "  Jirachi or Deoxys. Species Clause and Item Clause. Soul Dew banned.\n"
         "Unlimited: everything allowed, Soul Dew included. The clauses still\n"
         "  apply. Lv 100.\n"
         "Limited: Lv 50, and every legendary banned, the birds, beasts, Regis\n"
         "  and Latis included.\n"
         "Realgam: Orre Colosseum, but a team may bring up to two of those ten.\n"
         "  Realgam Classic: up to one.\n"
         "Pyrite: Lv 50. Only Pokémon that can evolve within their own\n"
         "  generation (Ivysaur yes; Scyther, Onix and Golbat no).\n"
         "Phenac: Pyrite, but only the first stage in that generation (Pikachu\n"
         "  and Marill count), plus Metapod, Kakuna, Silcoon and Cascoon.\n"
         "  Pikachu, Clefairy, Jigglypuff and Marill lose some moves.\n"
         "Realgam, Realgam Classic, Pyrite and Phenac are Orre shapes and keep\n"
         "  Orre Colosseum's clauses and Soul Dew ban.\n"
         "Orre shapes: bring 6, pick 4, doubles. Hoenn shapes: bring 6, pick 3,\n"
         "  singles. The game itself enforces the Sleep, Freeze, Self-KO,\n"
         "  Species and Item clauses.\n\n"
         "OU: the community $XD OU Fixes patches for both players. No team\n"
         "  rules. XD's rules screen starts at singles with all six.\n"
         "Doubles OU: Smogon ADV Doubles OU. Lv 100 doubles, all six battle.\n"
         "  No Mewtwo, Mew, Lugia, Ho-Oh, Latias, Latios, Kyogre, Groudon,\n"
         "  Rayquaza, Deoxys or Ninjask. No Double Team, Minimize, Fissure,\n"
         "  Guillotine, Horn Drill, Sheer Cold, Self-Destruct or Explosion.\n"
         "  Species Clause. Items are unrestricted.\n"
         "Free: no patches, no rules.\n\n"
         "Teams are checked at Start and on every guest submission. When you\n"
         "join a room, the host's format applies.");
  m_format_combo = add_style_combo(tr("Format"), m_format_tip);
  // The entries come from FormatRules (SelectableFormats, FormatDisplayName)
  // so both launchers, both room pickers and the room-chat messages list and
  // name the formats identically. RefreshFormatCombo fills it on every show.
  RefreshFormatCombo();
  {
    // Battle timer: the other non-cosmetic pick. It is one word of the same
    // Custom-1 record the Format pins, so it only exists where a record is
    // pinned; RefreshTimerRow greys it for Free/OU.
    const QString timer_tip =
        tr("Host only. XD's per-turn and per-game timer, pinned for both players like the "
           "format. Needs a format other than Free or OU. Off by default.");
    m_timer_check = new QCheckBox(tr("Battle timer"));
    m_timer_turn_spin = new QSpinBox;
    m_timer_turn_spin->setRange(10, 99);
    m_timer_turn_spin->setSuffix(tr(" s per turn"));
    m_timer_game_spin = new QSpinBox;
    m_timer_game_spin->setRange(1, 99);
    m_timer_game_spin->setSuffix(tr(" min per game"));
    for (QWidget* w : {static_cast<QWidget*>(m_timer_check),
                       static_cast<QWidget*>(m_timer_turn_spin),
                       static_cast<QWidget*>(m_timer_game_spin)})
    {
      w->setToolTip(timer_tip);
    }
    auto* timer_fields = new QHBoxLayout;
    timer_fields->setSpacing(OrreStyle::Px(10));
    timer_fields->addWidget(m_timer_turn_spin);
    timer_fields->addWidget(m_timer_game_spin);
    timer_fields->addStretch(1);
    style_layout->addWidget(m_timer_check, style_row, 0);
    style_layout->addLayout(timer_fields, style_row, 1);
    style_row++;
  }
  m_style_host_model_combo = add_style_combo(
      tr("Your trainer"), tr("The trainer model you appear as. Applies when you host;\n"
                             "both players see the same battle."));
  m_style_guest_model_combo = add_style_combo(
      tr("Guest's trainer, if they don't pick"),
      tr("Fallback only: a model the guest picks when submitting\n"
         "their team always wins over this. Not used in Multi or while you watch."));
  m_style_music_combo = add_style_combo(tr("Music"), QString());
  m_style_venue_combo = add_style_combo(
      tr("Location"), tr("Locations that alter Nature Power, Camouflage or Secret Power\n"
                         "say so in their name -- everything else is purely cosmetic."));
  // Entries, labels and the experimental-tier separator come from the shared
  // StyleCombo helper, so the netplay room's host dialogs list the same things.
  using XDNetplay::StyleCombo::Table;
  XDNetplay::StyleCombo::Populate(m_style_host_model_combo, Table::Model);
  XDNetplay::StyleCombo::Populate(m_style_guest_model_combo, Table::Model);
  XDNetplay::StyleCombo::Populate(m_style_music_combo, Table::Music);
  XDNetplay::StyleCombo::Populate(m_style_venue_combo, Table::Venue);
  style_layout->setColumnStretch(1, 1);
  style_box->addLayout(style_layout);
  // Who controls what is a recurring question: music/location are HOST
  // picks (they ship in the host-assembled session code both players run);
  // models are PER PLAYER (a joiner picks theirs in the Submit Team
  // sheet, and that pick beats the host's fallback dropdown).
  style_box->addWidget(OrreStyle::MakeNote(
      tr("Each player sets team, name and trainer in the room's Submit Team.")));
  // The highlighted trainers, from the player's disc (RefreshFaces).
  auto* faces = new QHBoxLayout;
  faces->setSpacing(OrreStyle::Px(10));
  m_host_face = XDNetplay::StyleCombo::MakeFacePreview(132);
  m_guest_face = XDNetplay::StyleCombo::MakeFacePreview(132);
  faces->addWidget(OrreStyle::MakeNote(tr("You")));
  faces->addWidget(m_host_face);
  faces->addWidget(OrreStyle::MakeNote(tr("Guest")));
  faces->addWidget(m_guest_face);
  faces->addStretch(1);
  style_box->addLayout(faces);
  style_box->addStretch(1);

  QVBoxLayout* rules_layout;
  QFrame* const right = OrreStyle::MakePanel(tr("Format rules"), &rules_layout);
  // The tooltip's text without its hand-made line breaks, so it wraps to the panel.
  QString rules = m_format_tip;
  rules.replace(QRegularExpression(QStringLiteral("\n +")), QStringLiteral(" "));
  auto* rules_text =
      OrreStyle::MakeNote(rules.replace(QStringLiteral("\n"), QStringLiteral("\n\n"))
                              .replace(QStringLiteral("\n\n\n\n"), QStringLiteral("\n\n")));
  // Wrap to the panel, whatever its width.
  rules_text->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Minimum);
  auto* rules_scroll = new LauncherScrollArea;
  rules_scroll->setWidget(rules_text);
  rules_layout->addWidget(rules_scroll, 1);
  right->setMinimumWidth(OrreStyle::Px(280));

  auto* split = new QWidget;
  auto* split_layout = new QHBoxLayout(split);
  split_layout->setContentsMargins(0, 0, 0, 0);
  split_layout->setSpacing(OrreStyle::Px(22));
  split_layout->addWidget(left, 7);
  split_layout->addWidget(right, 6);
  return OrreStyle::MakePage(tr("Battle settings"), split, {nullptr, MakeBackButton()});
}

QWidget* XDLauncherDialog::CreateSetupPage()
{
  QVBoxLayout* checklist_box;
  QFrame* const checklist = OrreStyle::MakePanel(tr("Set-up check"), &checklist_box);
  auto* checklist_layout = new QGridLayout;
  checklist_layout->setVerticalSpacing(OrreStyle::Px(8));
  checklist_layout->setHorizontalSpacing(OrreStyle::Px(12));
  int row = 0;
  const auto add_row = [&](ChecklistRow* target, const QString& description,
                           const QString& fix_label) {
    target->status = new OrreStyle::Mark;
    target->description = new QLabel(description);
    target->description->setWordWrap(true);
    target->description->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Minimum);
    target->fix_button = new NonDefaultQPushButton(fix_label);
    checklist_layout->addWidget(target->status, row, 0);
    checklist_layout->addWidget(target->description, row, 1);
    checklist_layout->addWidget(target->fix_button, row, 2);
    row++;
  };
  add_row(&m_game_row, tr("Pokémon XD (USA)"), tr("Choose ISO..."));
  add_row(&m_rom_row, tr("Emerald ROM"), tr("Choose ROM..."));
  add_row(&m_bios_row, tr("Official GBA BIOS"), tr("Choose BIOS..."));
  add_row(&m_team_saves_row, tr("Team saves"), tr("Install"));
  add_row(&m_vs_save_row, tr("XD VS-mode save (memory card)"), tr("Install"));
  add_row(&m_gba_input_row, tr("GBA controls"), tr("Use defaults"));
  // A real remap for the GBA slot you actually play on. Dolphin's own Controllers window
  // only exposes a GBA mapping for ports set to "GBA (Integrated)", and the joiner's slot
  // (GBA 1) sits on port 1, which the launcher keeps as a Standard Controller -- so from
  // there the mapping was unreachable. This opens the GBA mapping window directly and
  // then copies the result to every GBA slot, so it holds whether you join or host.
  m_gba_customize_button = new NonDefaultQPushButton(tr("Change GBA controls..."));
  m_gba_customize_button->setToolTip(tr("Remap the GBA buttons. Applies to every GBA slot, so it "
                                        "works whether you join or host."));
  checklist_layout->addWidget(m_gba_customize_button, row++, 1, 1, 2, Qt::AlignRight);
  checklist_layout->setColumnStretch(1, 1);
  checklist_box->addLayout(checklist_layout);
  {
    // The one phase every first-timer has called a freeze: XD draws a still
    // screen while each player picks a team on their GBA.
    auto* pick_note = OrreStyle::MakeNote(
        tr("Pick your team on the GBA screen: A adds a Pokémon, B removes one. The GameCube "
           "screen stays still until both players have confirmed."));
    pick_note->setToolTip(
        tr("Keys reach the game only while an OrreLink window (game or GBA) is the active "
           "window. Pressing B while the GBAs are still connecting cancels the link."));
    checklist_box->addWidget(pick_note);
  }

  // Save Files: which Gen 3 save each GBA socket boots from. The bundled
  // team-editor save stays the default; importing your own cartridge save is
  // opt-in and per port (SaveImport does the validation and the no-destruction
  // bookkeeping). The caption is a permanent fixture rather than a popup
  // because it is the two facts every importer must know BEFORE picking a
  // file: netplay syncs the HOST's saves (so a joiner's import never reaches
  // the room -- joiners submit their team instead), and a hosting session
  // never syncs the import itself, only the rebuilt party-and-identity save
  // DisposableSave swaps in for the room's duration.
  QVBoxLayout* saves_box;
  QFrame* const saves = OrreStyle::MakePanel(tr("GBA saves"), &saves_box);
  const auto add_save_row = [&](SaveSlotRow* target, const QString& label) {
    target->state = OrreStyle::MakeNote(QString());
    target->import_button = new NonDefaultQPushButton(tr("Import my save..."));
    target->restore_button = new NonDefaultQPushButton(tr("Restore default"));
    target->restore_button->setToolTip(
        tr("Puts the bundled team-editor save back. The replaced save is kept next to it as a "
           ".bak file."));
    auto* buttons = new QHBoxLayout;
    buttons->setSpacing(OrreStyle::Px(8));
    buttons->addWidget(target->import_button);
    buttons->addWidget(target->restore_button);
    buttons->addStretch(1);
    saves_box->addWidget(new QLabel(label));
    saves_box->addWidget(target->state);
    saves_box->addLayout(buttons);
    saves_box->addSpacing(OrreStyle::Px(6));
  };
  add_save_row(&m_save_row_port2, tr("Your save (GBA port 2)"));
  add_save_row(&m_save_row_port3, tr("Guest-slot save (GBA port 3)"));
  saves_box->addWidget(OrreStyle::MakeNote(
      tr("Solo play uses an imported save exactly as it is. Hosting a netplay room does NOT "
         "share the file: the session runs on a rebuilt save carrying only your party and "
         "trainer identity, and your own save returns when the room closes. When you join "
         "someone else's room, use Submit Team instead.")));

  // Same setting the hub's own checkbox writes. Reworded because the hub, not
  // this launcher, is what actually opens at startup now -- a checkbox that
  // names the wrong window is worse than no checkbox.
  m_show_on_startup_check = new QCheckBox(tr("Show the Pokémon Hub at startup"));
  m_show_on_startup_check->setChecked(ShowOnStartup());
  // Tester switch: every message between XD and the GBAs goes to a linktrace_ file next to the
  // session log (for the battle transcript); Share Log saves the newest one with the log.
  auto* record_link_check = new QCheckBox(tr("Record link traffic"));
  record_link_check->setToolTip(
      tr("For testers: save every message between XD and the GBAs next to the session log.\n"
         "Share log sends it too. The files are large, so turn it off afterwards."));
  record_link_check->setChecked(Config::Get(Config::MAIN_XD_RECORD_LINK_TRAFFIC));
  connect(record_link_check, &QCheckBox::toggled, this, [](bool on) {
    Config::SetBaseOrCurrent(Config::MAIN_XD_RECORD_LINK_TRAFFIC, on);
    Config::Save();
  });
  checklist_box->addStretch(1);
  saves_box->addStretch(1);

  auto* split = new QWidget;
  auto* split_layout = new QHBoxLayout(split);
  split_layout->setContentsMargins(0, 0, OrreStyle::Px(8), 0);
  split_layout->setSpacing(OrreStyle::Px(22));
  split_layout->addWidget(checklist, 7);
  split_layout->addWidget(saves, 6);
  auto* scroll = new LauncherScrollArea;
  scroll->setWidget(split);
  return OrreStyle::MakePage(
      tr("Set-up"), scroll,
      {m_show_on_startup_check, record_link_check, nullptr, MakeBackButton()});
}

QPushButton* XDLauncherDialog::MakeBackButton()
{
  auto* back = new NonDefaultQPushButton(tr("Back"));
  connect(back, &QPushButton::clicked, this, &XDLauncherDialog::ShowHome);
  return back;
}

void XDLauncherDialog::ShowHome()
{
  m_pages->setCurrentIndex(0);
  RefreshHome();
}

void XDLauncherDialog::ShowTeams()
{
  m_teams_page->SetParty(ReadOwnParty());
  m_teams_page->ShowCurrentSamples();
  m_teams_page->Refresh();
  m_pages->setCurrentWidget(m_teams_page);
}

// The species on the player's own save (GBA port 2), in order; empty when there is none.
std::vector<int> XDLauncherDialog::ReadOwnParty(std::vector<XDNetplay::Gen3Mon>* party_out)
{
  std::vector<int> species;
#ifdef HAS_LIBMGBA
  const std::string path = SaveSlotPath(1);
  if (path.empty() || !File::Exists(path))
    return species;
  const auto save = XDNetplay::LoadSaveFile(path);
  // FireRed and LeafGreen keep the party elsewhere; see TeamEditorDialog.
  if (!save || XDNetplay::EmeraldSave::DetectGame(*save) == XDNetplay::Gen3Game::FireRedLeafGreen)
  {
    return species;
  }
  const auto party = save->ReadParty();
  if (!party)
    return species;
  for (const XDNetplay::Gen3Mon& mon : *party)
  {
    if (mon.IsEmpty())
      continue;
    species.push_back(static_cast<int>(mon.species));
    if (party_out)
      party_out->push_back(mon);
  }
#endif
  return species;
}

void XDLauncherDialog::RefreshHome()
{
  namespace FormatRules = XDNetplay::FormatRules;
  std::vector<XDNetplay::Gen3Mon> party;
  const std::vector<int> species = ReadOwnParty(&party);
  const QString team = TeamsPage::TeamInUse(species);
  m_team_name->setText(!species.empty() && team.isEmpty() ? tr("Team on your save") :
                       species.empty()                    ? tr("No team yet") :
                                                            team);
  m_change_team_button->setText(species.empty() ? tr("Choose team") : tr("Change team"));
  m_stage->SetTeam(species);

  const int format = Config::Get(Config::MAIN_XD_FORMAT);
  const QString format_name = QString::fromUtf8(FormatRules::FormatDisplayName(format));
  m_teams_row->SetDetail(TeamsRowDetail());
  const XDNetplay::Gen3Data* const gen3 = OrreStyle::GameData();
  m_team_verdict->setVisible(!species.empty());
  if (!FormatRules::HasTeamRules(format) || !gen3)
  {
    m_team_verdict->setText(tr("%1 has no team rules").arg(format_name));
    OrreStyle::SetTone(m_team_verdict, MenuRow::Tone::Plain);
  }
  else if (!party.empty())
  {
    const FormatRules::Verdict verdict = FormatRules::ValidateParty(format, party, *gen3);
    m_team_verdict->setText(verdict.ok ? tr("Allowed in %1").arg(format_name) :
                                         QString::fromStdString(verdict.reason));
    OrreStyle::SetTone(m_team_verdict, verdict.ok ? MenuRow::Tone::Good : MenuRow::Tone::Bad);
  }

  m_home_format->setText(format_name);
  m_home_model->setText(m_style_host_model_combo->currentText());
  m_home_music->setText(m_style_music_combo->currentText());
  m_home_venue->setText(m_style_venue_combo->currentText());
}

// First-show sizing: preferred width, preferred height capped to the screen's
// working area minus window chrome, recentred on the main window and clamped
// on-screen. On a large screen this is exactly the layout's own size (no
// scrollbar); on a short one the content scrolls. showEvent precedes the
// system show, so there is no flicker, and resize() sets WA_Resized so later
// opens keep the user's size.
void XDLauncherDialog::FitToScreen()
{
  QScreen* scr = screen();
  if (scr == nullptr)
    scr = QGuiApplication::primaryScreen();
  const QRect avail = scr->availableGeometry();

  const QSize preferred =
      sizeHint().expandedTo(QSize(OrreStyle::Px(1120), OrreStyle::Px(740))).boundedTo(avail.size());
  const int max_height =
      std::max(minimumSizeHint().height(), avail.height() - WINDOW_CHROME_HEIGHT);
  resize(preferred.width(), std::min(preferred.height(), max_height));

  QRect r(QPoint(), size());
  r.moveCenter(parentWidget() ? parentWidget()->frameGeometry().center() : avail.center());
  const int top_min = avail.top() + (WINDOW_CHROME_HEIGHT - 8);
  r.moveLeft(std::clamp(r.left(), avail.left(), std::max(avail.left(), avail.right() - r.width())));
  r.moveTop(std::clamp(r.top(), top_min, std::max(top_min, avail.bottom() - 8 - r.height())));
  move(r.topLeft());
}

void XDLauncherDialog::OnBattleRecords()
{
  // Battle transcripts (GBADetectLog): GBA/Battle Records/battle_<date>.txt.
  const QString dir =
      QString::fromStdString(File::GetUserPath(D_GBAUSER_IDX)) + QStringLiteral("Battle Records");
  QDir().mkpath(dir);
  QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
}

void XDLauncherDialog::OnShareLog()
{
#ifdef HAS_LIBMGBA
  // A game may still be running: write out what the live log holds before copying it.
  GBADetectLog::Flush();
#endif
  const QString dir = QString::fromStdString(File::GetUserPath(D_GBAUSER_IDX));
  const QDir logs(dir);
  // QDir::Time lists the most recently modified first.
  const QStringList files =
      logs.entryList({QStringLiteral("gba_detect_*.log")}, QDir::Files, QDir::Time);
  if (files.isEmpty())
  {
    ModalMessageBox::information(
        this, tr("Share Log"),
        tr("No session log yet. One is written every time a game with GBAs runs, under:\n%1")
            .arg(QDir::toNativeSeparators(dir)));
    QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
    return;
  }
  const QString newest = logs.filePath(files.first());
  const QString desktop = QStandardPaths::writableLocation(QStandardPaths::DesktopLocation);
  const QString suggested = QDir(desktop).filePath(files.first());
  const QString target = QFileDialog::getSaveFileName(this, tr("Save the newest session log as..."),
                                                      suggested, tr("Log files (*.log)"));
  if (target.isEmpty())
    return;
  // canonicalFilePath resolves symlinks and case (empty for a file that does not exist
  // yet, which then compares unequal as it should).
  const QString canonical_target = QFileInfo(target).canonicalFilePath();
  if (!canonical_target.isEmpty() && canonical_target == QFileInfo(newest).canonicalFilePath())
  {
    // They picked the log itself: nothing to copy, just show it.
    QDesktopServices::openUrl(QUrl::fromLocalFile(logs.absolutePath()));
    return;
  }
  // Copy to a sibling first, then swap it in, so a failed copy never removes anything
  // and the source log is never touched.
  const QString staging = target + QStringLiteral(".tmp");
  QFile::remove(staging);
  if (!QFile::copy(newest, staging))
  {
    QFile::remove(staging);
    ModalMessageBox::critical(this, tr("Share Log"),
                              tr("Could not copy the log to %1").arg(target));
    return;
  }
  if ((QFile::exists(target) && !QFile::remove(target)) || !QFile::rename(staging, target))
  {
    QFile::remove(staging);
    ModalMessageBox::critical(this, tr("Share Log"), tr("Could not replace %1").arg(target));
    return;
  }
  // The newest link recording (Record link traffic) and battle transcript, saved beside the log
  // under their own names.
  const QDir records(logs.filePath(QStringLiteral("Battle Records")));
  QStringList extras;
  const QStringList traces =
      logs.entryList({QStringLiteral("linktrace_*.txt")}, QDir::Files, QDir::Time);
  if (!traces.isEmpty())
    extras.push_back(logs.filePath(traces.first()));
  // Every battle of the newest session (battle_<session>_<n>), so a whole set comes along.
  const QStringList battles =
      records.entryList({QStringLiteral("battle_*")}, QDir::Files, QDir::Time);
  if (!battles.isEmpty())
  {
    const QString session = battles.first().section(QLatin1Char('_'), 0, 2);
    for (const QString& name : battles)
    {
      if (name.section(QLatin1Char('_'), 0, 2) == session)
        extras.push_back(records.filePath(name));
    }
  }
  for (const QString& extra : extras)
  {
    const QString extra_target =
        QFileInfo(target).absoluteDir().filePath(QFileInfo(extra).fileName());
    if (QFileInfo(extra_target).canonicalFilePath() != QFileInfo(extra).canonicalFilePath())
    {
      QFile::remove(extra_target);
      QFile::copy(extra, extra_target);
    }
  }
  QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(target).absolutePath()));
}

void XDLauncherDialog::ConnectWidgets()
{
  // The game scan is asynchronous: without this the XD row stays red until the
  // user reopens the dialog, even though the pick succeeded.
  connect(&m_game_list_model, &QAbstractItemModel::rowsInserted, this,
          [this] { RefreshChecklist(); });
  connect(&m_game_list_model, &QAbstractItemModel::modelReset, this,
          [this] { RefreshChecklist(); });

  connect(m_game_row.fix_button, &QPushButton::clicked, this, &XDLauncherDialog::OnFixGamePath);
  connect(m_rom_row.fix_button, &QPushButton::clicked, this, &XDLauncherDialog::OnFixEmeraldRom);
  connect(m_bios_row.fix_button, &QPushButton::clicked, this, &XDLauncherDialog::OnFixBios);
  connect(m_gba_input_row.fix_button, &QPushButton::clicked, this,
          &XDLauncherDialog::OnFixGbaInput);
  connect(m_team_saves_row.fix_button, &QPushButton::clicked, this,
          &XDLauncherDialog::OnFixTeamSaves);
  connect(m_vs_save_row.fix_button, &QPushButton::clicked, this, &XDLauncherDialog::OnFixVsSave);

  connect(m_save_row_port2.import_button, &QPushButton::clicked, this,
          [this] { OnImportSave(1); });
  connect(m_save_row_port3.import_button, &QPushButton::clicked, this,
          [this] { OnImportSave(2); });
  connect(m_save_row_port2.restore_button, &QPushButton::clicked, this,
          [this] { OnRestoreDefaultSave(1); });
  connect(m_save_row_port3.restore_button, &QPushButton::clicked, this,
          [this] { OnRestoreDefaultSave(2); });

  connect(m_boot_button, &QPushButton::clicked, this, &XDLauncherDialog::OnBootSolo);
  connect(m_practice_row, &QPushButton::clicked, this, &XDLauncherDialog::OnBootPractice);
  connect(m_practice_opponent_button, &QPushButton::clicked, this,
          &XDLauncherDialog::OnChangePracticeOpponent);
  connect(&Settings::Instance(), &Settings::EmulationStateChanged, this,
          [this](Core::State state) {
            const bool is_over = state == Core::State::Uninitialized;
            SetWatching(!is_over && state != Core::State::Stopping &&
                        XDNetplay::WatchBattle::IsRunning());
            if (!is_over)
              return;
            if (std::exchange(m_ended_battle, false))
            {
              show();
              raise();
              activateWindow();
            }
          });
  connect(m_watch_row, &QPushButton::clicked, this, &XDLauncherDialog::OnWatchBattle);
  connect(m_end_battle_button, &QPushButton::clicked, this, &XDLauncherDialog::OnEndBattle);
  connect(m_search_button, &QPushButton::clicked, this, &XDLauncherDialog::OnSearchForMatch);
  connect(m_host_button, &QPushButton::clicked, this, &XDLauncherDialog::OnHost);
  connect(m_join_button, &QPushButton::clicked, this, &XDLauncherDialog::OnJoin);
  connect(m_browse_button, &QPushButton::clicked, this, [this] {
    // The browser's join path skips this dialog, so gate at the door: joining
    // without the dump or the official BIOS produces exactly the silent
    // GBA-not-detected session the checklist exists to prevent.
    if (!FindXdGame())
    {
      ModalMessageBox::warning(
          this, tr("OrreLink"),
          tr("Pokémon XD (USA) was not found in your game list. Add its folder first."));
      return;
    }
    if (!XDNetplay::CheckOfficialBios(nullptr))
    {
      ModalMessageBox::warning(
          this, tr("OrreLink"),
          tr("The official GBA BIOS is required. XD cannot detect the GBA without it. "
             "Add it with \"Choose BIOS...\" first."));
      return;
    }
    CancelPractice();
    emit BrowsePublic();
  });

  // Persist a Battle Style pick the moment it is made -- same idiom as the
  // checkboxes above. Only the config key is written here: the AR block is
  // assembled from these keys by BattleCustomizer's lifecycle hooks (start
  // forcing / team submission), never from the launcher directly.
  const auto connect_style_combo = [this](QComboBox* combo, const Config::Info<int>& setting) {
    connect(combo, &QComboBox::currentIndexChanged, this, [combo, &setting](int index) {
      Config::SetBaseOrCurrent(setting, combo->itemData(index).toInt());
      Config::Save();
    });
  };
  // The Format pick persists through the same idiom: only the config key is
  // written here. Everything that enforces a format (the Start gate, the
  // guest-submission gates, the "[Orre] " session tag) reads MAIN_XD_FORMAT
  // for itself at its own moment -- the dropdown never enforces anything.
  // While this machine hosts a room the room owns the format, so a pick that
  // slipped past the lock is put back instead of written.
  connect(m_format_combo, &QComboBox::currentIndexChanged, this, [this](int index) {
    if (Settings::Instance().GetNetPlayServer())
    {
      QueueOnObject(this, [this] {
        RefreshFormatCombo();
        RefreshTimerRow();
      });
      return;
    }
    Config::SetBaseOrCurrent(Config::MAIN_XD_FORMAT, m_format_combo->itemData(index).toInt());
    Config::Save();
  });
  connect_style_combo(m_style_host_model_combo, Config::MAIN_XD_STYLE_HOST_MODEL);
  connect_style_combo(m_style_guest_model_combo, Config::MAIN_XD_STYLE_GUEST_MODEL);
  connect_style_combo(m_style_music_combo, Config::MAIN_XD_STYLE_MUSIC);
  connect_style_combo(m_style_venue_combo, Config::MAIN_XD_STYLE_VENUE);
  connect(m_timer_check, &QCheckBox::toggled, this, [this](bool checked) {
    Config::SetBaseOrCurrent(Config::MAIN_XD_TIMER_ENABLED, checked);
    Config::Save();
    RefreshTimerRow();
  });
  connect(m_timer_turn_spin, &QSpinBox::valueChanged, this, [](int value) {
    Config::SetBaseOrCurrent(Config::MAIN_XD_TIMER_TURN_SECONDS, value);
    Config::Save();
  });
  connect(m_timer_game_spin, &QSpinBox::valueChanged, this, [](int value) {
    Config::SetBaseOrCurrent(Config::MAIN_XD_TIMER_GAME_MINUTES, value);
    Config::Save();
  });
  // The Format decides whether a record is pinned at all, so it gates the row.
  connect(m_format_combo, &QComboBox::currentIndexChanged, this,
          [this](int) { RefreshTimerRow(); });

  connect(m_share_log_button, &QPushButton::clicked, this, &XDLauncherDialog::OnShareLog);
  connect(m_last_battle_button, &QPushButton::clicked, this, &XDLauncherDialog::OnBattleRecords);
  connect(m_teams_row, &QPushButton::clicked, this, &XDLauncherDialog::ShowTeams);
  // The room this machine hosts can change the format while the launcher is up.
  connect(&Settings::Instance(), &Settings::ConfigChanged, this,
          [this] { m_teams_row->SetDetail(TeamsRowDetail()); });
  connect(m_change_team_button, &QPushButton::clicked, this, &XDLauncherDialog::ShowTeams);
  connect(m_settings_row, &QPushButton::clicked, this, [this] { m_pages->setCurrentIndex(1); });
  connect(m_setup_button, &QPushButton::clicked, this, [this] { m_pages->setCurrentIndex(2); });
  connect(m_join_code_edit, &QLineEdit::returnPressed, this, &XDLauncherDialog::OnJoin);
  connect(m_teams_page, &TeamsPage::Back, this, &XDLauncherDialog::ShowHome);
  connect(m_teams_page, &TeamsPage::OpenSaveEditor, this, &XDLauncherDialog::OnTeamEditor);
  connect(m_teams_page, &TeamsPage::UseTeam, this, [this](const QString& text) {
    if (!m_team_editor)
      m_team_editor = new TeamEditorDialog(this);
    QString message;
    const bool ok = m_team_editor->UseTeam(text.toStdString(), &message);
    m_teams_page->TeamWasUsed(ok, message);
  });
  connect(m_gba_customize_button, &QPushButton::clicked, this,
          &XDLauncherDialog::OnCustomizeGbaInput);
  connect(m_show_on_startup_check, &QCheckBox::toggled, this, [](bool checked) {
    Settings::GetQSettings().setValue(QStringLiteral("xdnetplay/showlauncheronstartup"), checked);
  });
}

bool XDLauncherDialog::ShowOnStartup()
{
  return Settings::GetQSettings()
      .value(QStringLiteral("xdnetplay/showlauncheronstartup"), true)
      .toBool();
}

void XDLauncherDialog::showEvent(QShowEvent* event)
{
  QDialog::showEvent(event);
  if (!m_first_show_sized)
  {
    m_first_show_sized = true;
    FitToScreen();
  }
  // Boundary heal for a killed session's leftovers (an opponent's team in a
  // socket save, a disposable over an import): the launcher opening is the
  // first thing a player does after a crash, and everything it leads to --
  // solo boot, the team editor, hosting -- reads the socket saves. No-op
  // unless leftovers exist; refuses to run while a room or emulation is live.
  XDNetplay::DisposableSave::HealLeftoverSession();
  {
    // The hub carries the same toggle, so this one can be stale by the time the
    // launcher is opened from it.
    const QSignalBlocker blocker(m_show_on_startup_check);
    m_show_on_startup_check->setChecked(ShowOnStartup());
  }
  // Battle Style combos re-read their keys on every show. An id the tables no
  // longer carry displays as "Game default" -- which is also exactly what
  // BattleCustomizer will generate for it (invalid ids are treated as absent,
  // never clamped), so the UI and the code block cannot disagree.
  const auto refresh_style_combo = [](QComboBox* combo, const Config::Info<int>& setting) {
    const QSignalBlocker blocker(combo);
    const int index = combo->findData(Config::Get(setting));
    combo->setCurrentIndex(index >= 0 ? index : 0);
  };
  RefreshFormatCombo();
  refresh_style_combo(m_style_host_model_combo, Config::MAIN_XD_STYLE_HOST_MODEL);
  refresh_style_combo(m_style_guest_model_combo, Config::MAIN_XD_STYLE_GUEST_MODEL);
  refresh_style_combo(m_style_music_combo, Config::MAIN_XD_STYLE_MUSIC);
  refresh_style_combo(m_style_venue_combo, Config::MAIN_XD_STYLE_VENUE);
  RefreshFaces();
  {
    const QSignalBlocker b1(m_timer_check), b2(m_timer_turn_spin), b3(m_timer_game_spin);
    m_timer_check->setChecked(Config::Get(Config::MAIN_XD_TIMER_ENABLED));
    m_timer_turn_spin->setValue(Config::Get(Config::MAIN_XD_TIMER_TURN_SECONDS));
    m_timer_game_spin->setValue(Config::Get(Config::MAIN_XD_TIMER_GAME_MINUTES));
  }
  RefreshTimerRow();
  RefreshChecklist();
  // The format may have changed while the launcher was closed on this page.
  if (m_pages->currentWidget() == m_teams_page)
    m_teams_page->Refresh();
}

void XDLauncherDialog::changeEvent(QEvent* event)
{
  QDialog::changeEvent(event);
  // The launcher is non-modal, so a room can open or close while it stays up.
  if (event->type() == QEvent::ActivationChange && isActiveWindow())
  {
    RefreshFormatCombo();
    RefreshTimerRow();
    RefreshFaces();
    RefreshHome();
  }
}

void XDLauncherDialog::RefreshFaces()
{
  const auto game = FindXdGame();
  const std::string path = game ? game->GetFilePath() : std::string();
  XDNetplay::StyleCombo::ShowFaces(m_style_host_model_combo, m_host_face, path);
  XDNetplay::StyleCombo::ShowFaces(m_style_guest_model_combo, m_guest_face, path);
}

void XDLauncherDialog::RefreshFormatCombo()
{
  const QSignalBlocker blocker(m_format_combo);
  m_format_combo->clear();
  for (const int format_id :
       XDNetplay::FormatRules::SelectableFormats(Config::Get(Config::MAIN_XD_MULTI_ENABLED)))
  {
    m_format_combo->addItem(
        QString::fromStdString(XDNetplay::FormatRules::FormatListLabel(format_id)), format_id);
  }
  // A value the list does not carry (an unknown id, or Multi while it is
  // hidden) shows as Free, which is how FormatRules treats it: no
  // enforcement, never a surprise lockout. So the UI and the code agree.
  const int index = m_format_combo->findData(Config::Get(Config::MAIN_XD_FORMAT));
  m_format_combo->setCurrentIndex(
      index >= 0 ? index : m_format_combo->findData(XDNetplay::FormatRules::FORMAT_FREE));
  const bool hosting = Settings::Instance().GetNetPlayServer() != nullptr;
  m_format_combo->setEnabled(!hosting);
  m_format_combo->setToolTip(hosting ? tr("Change the format in the room.") : m_format_tip);
}

void XDLauncherDialog::RefreshTimerRow()
{
  const bool pinned =
      XDNetplay::FormatRules::HasTeamRules(m_format_combo->currentData().toInt());
  m_timer_check->setEnabled(pinned);
  const bool fields_on = pinned && m_timer_check->isChecked();
  m_timer_turn_spin->setEnabled(fields_on);
  m_timer_game_spin->setEnabled(fields_on);
}

void XDLauncherDialog::RefreshChecklist()
{
  AutoDiscoverFromGameFolder();

  m_game_row.SetOk(FindXdGame() != nullptr);
  m_rom_row.SetOk(EmeraldRomConfigured());
  // Not required. The bundled open-source BIOS links fine now that the
  // auto-reset no longer races Emerald's connection handshake (the reset was
  // the real problem, never the BIOS). An official dump is still used if the
  // user has one; otherwise the bundled BIOS boots the GBA.
  // Required, and settled the hard way: the official dump is the only BIOS the
  // game will accept. Its boot code contains Nintendo's own JoyBus listener,
  // which is what answers the GameCube's handshake -- no open-source BIOS
  // reimplements it, and mGBA's HLE BIOS does not either. Tested on device:
  // the bundled build, a current Cult-of-GBA build and HLE all leave the link
  // window opening while the handshake never starts.
  const bool official_bios = XDNetplay::CheckOfficialBios(nullptr);
  m_bios_row.SetOk(official_bios);
  m_bios_row.description->setText(
      official_bios ? tr("Official GBA BIOS configured") :
                      tr("Official GBA BIOS required. The game cannot detect the GBA without it"));
  m_team_saves_row.SetOk(TeamSavesInstalled());
  m_vs_save_row.SetOk(VsSaveInstalled());
  const bool input_mapped = XDNetplay::GbaInputMapped();
  m_gba_input_row.SetOk(input_mapped);
  m_gba_input_row.description->setText(
      input_mapped ?
          tr("GBA controls mapped (you are \"GBA 1\" when joining, \"GBA 2\" when hosting)") :
          tr("GBA controls not mapped. Your GBA will not respond."));
  RefreshSaveSlots();
  RefreshHome();
}

void XDLauncherDialog::RefreshSaveSlots()
{
  const auto refresh_row = [](SaveSlotRow* row, int device,
                              const Config::Info<std::string>& imported_key) {
#ifdef HAS_LIBMGBA
    // The config key only remembers the picked file's NAME for display; the
    // authoritative "an import happened" signal is the .preimport backup, so
    // the restore action also unlocks when the key was lost but the backup
    // proves an import occurred.
    const std::string imported_name = Config::Get(imported_key);
    const std::string save_path = SaveSlotPath(device);

    QString text;
    if (save_path.empty())
    {
      text = tr("No GBA ROM configured yet");
    }
    else if (!File::Exists(save_path))
    {
      text = tr("Not installed yet. Press Install in the set-up check.");
    }
    else
    {
      text = imported_name.empty() ?
                 tr("Team editor save (default)") :
                 tr("Imported: %1").arg(QString::fromStdString(imported_name));
      // Game and trainer come from the save file itself, so the row cannot
      // disagree with what would actually boot. A parse failure (hand-edited
      // file, mid-write crash) is worth surfacing here instead of hiding.
      if (const auto save = XDNetplay::LoadSaveFile(save_path))
      {
        text += tr(": %1, trainer %2")
                    .arg(QString::fromUtf8(
                        XDNetplay::GameDisplayName(XDNetplay::EmeraldSave::DetectGame(*save))))
                    .arg(QString::fromStdString(save->GetTrainerName()));
      }
      else
      {
        text += tr(": unreadable save file");
      }
    }
    row->state->setText(text);
    row->import_button->setEnabled(true);
    row->restore_button->setEnabled(XDNetplay::SaveImport::HasImportBackup(device) ||
                                    !imported_name.empty());
#else
    static_cast<void>(device);
    static_cast<void>(imported_key);
    row->state->setText(tr("GBA support (libmgba) is not compiled into this build"));
    row->import_button->setEnabled(false);
    row->restore_button->setEnabled(false);
#endif
  };
  refresh_row(&m_save_row_port2, 1, Config::MAIN_XD_IMPORTED_SAVE_2);
  refresh_row(&m_save_row_port3, 2, Config::MAIN_XD_IMPORTED_SAVE_3);
}

void XDLauncherDialog::OnImportSave(int device)
{
  const QString path =
      QFileDialog::getOpenFileName(this, tr("Select a Gen 3 save file"), QString(),
                                   tr("Gen 3 save files (*.sav *.sa2 *.srm);;All files (*)"));
  if (path.isEmpty())
    return;

  // All validation (size, structure, checksums, save-game vs port-ROM match)
  // and the no-destruction bookkeeping (.preimport backup, tmp/readback/
  // rename) live in SaveImport; the picked file is only ever read. |error| and
  // |status| arrive user-displayable, refusal reasons included.
  std::string status;
  std::string error;
  if (!XDNetplay::SaveImport::ImportUserSave(path.toStdString(), device, &status, &error))
  {
    ModalMessageBox::warning(this, tr("OrreLink"), QString::fromStdString(error));
  }
  else
  {
    ModalMessageBox::information(this, tr("OrreLink"), QString::fromStdString(status));
  }
  RefreshChecklist();
}

void XDLauncherDialog::OnRestoreDefaultSave(int device)
{
  std::string error;
  if (!XDNetplay::SaveImport::RestoreDefaultSave(device, &error))
  {
    ModalMessageBox::warning(this, tr("OrreLink"), QString::fromStdString(error));
  }
  else
  {
    ModalMessageBox::information(
        this, tr("OrreLink"),
        tr("The bundled team-editor save is back in place. If it replaced another save, that one "
           "was kept next to it as a .bak file."));
  }
  RefreshChecklist();
}

void XDLauncherDialog::AutoDiscoverFromGameFolder()
{
  // A user can drop EMERALD.gba next to the XD ISO (or in a GBA/ subfolder)
  // and the launcher configures itself. Only runs while something is still
  // unconfigured and never overwrites a valid configuration.
  const auto game = FindXdGame();
  if (!game)
    return;

  std::string game_dir;
  SplitPath(game->GetFilePath(), &game_dir, nullptr, nullptr);
  if (game_dir.empty())
    return;

  bool rom_ok = EmeraldRomConfigured();
  bool bios_ok = false;
  for (const std::string& dir : {game_dir, game_dir + "GBA/"})
  {
    // Invisible quality-of-life pass: adopt an official BIOS dump lying here.
    // The bundled open-source BIOS already works without it, so this has no
    // checklist row and no UI of any kind.
    if (!bios_ok)
      bios_ok = XDNetplay::AutoImportOfficialBios(dir);

    if (rom_ok || !File::IsDirectory(dir))
      continue;

    const File::FSTEntry entry = File::ScanDirectoryTree(dir, false);
    for (const File::FSTEntry& child : entry.children)
    {
      if (child.isDirectory)
        continue;

      std::string name = child.virtualName;
      Common::ToLower(&name);

      if (name.ends_with(".gba") && IsEmeraldRom(child.physicalName))
      {
        rom_ok = ImportEmeraldRom(child.physicalName);
        if (rom_ok)
          break;
      }
    }
  }
}

std::shared_ptr<const UICommon::GameFile> XDLauncherDialog::FindXdGame() const
{
  for (int i = 0; i < m_game_list_model.rowCount(QModelIndex()); i++)
  {
    auto game = m_game_list_model.GetGameFile(i);
    if (game && XDNetplay::IsXdGameId(game->GetGameID()))
      return game;
  }
  return nullptr;
}

void XDLauncherDialog::OnFixGamePath()
{
  // A file picker, not a folder picker: users know where their ISO is, not
  // what a "game folder" means. The game list still works on directories, so
  // register the file's parent directory.
  const QString path = QFileDialog::getOpenFileName(
      this, tr("Select your Pokémon XD ISO"), QString(),
      tr("GameCube disc images (*.iso *.ciso *.rvz *.gcm *.gcz *.wia)"));
  if (!path.isEmpty())
  {
    std::string parent_dir;
    SplitPath(path.toStdString(), &parent_dir, nullptr, nullptr);
    if (!parent_dir.empty())
      Settings::Instance().AddPath(QString::fromStdString(parent_dir));
  }
  RefreshChecklist();
}


void XDLauncherDialog::OnFixGbaInput()
{
  if (!XDNetplay::ApplyDefaultGbaInput())
  {
    ModalMessageBox::warning(
        this, tr("OrreLink"),
        tr("Could not set default GBA controls. Map them under Controllers > GBA Ports: GBA 1 "
           "(joining) and GBA 2 (hosting)."));
    return;
  }
  ModalMessageBox::information(
      this, tr("OrreLink"),
      tr("Default GBA controls applied to every GBA slot (you are GBA 1 when joining, GBA 2 "
         "when hosting):\n\n"
         "D-Pad = W / A / S / D,  A = X,  B = Z\n"
         "L = Q,  R = E,  Start = Enter,  Select = Backspace\n\n"
         "To remap them press Change GBA controls... (the mapping applies whether you join or host)."));
  RefreshChecklist();
}

void XDLauncherDialog::OnCustomizeGbaInput()
{
  if (!Pad::IsGBAInitialized())
    return;
  // Slot 0 ("GBA 1") is what a joiner plays on; map it here, then mirror it.
  MappingWindow window(this, MappingWindow::Type::MAPPING_GC_GBA, 0);
  window.exec();

  InputConfig* const config = Pad::GetGBAConfig();
  ControllerEmu::EmulatedController* const source = config->GetController(0);
  if (source)
  {
    Common::IniFile::Section section;
    source->SaveConfig(&section);
    for (int slot = 1; slot < 4; ++slot)
    {
      ControllerEmu::EmulatedController* const target = config->GetController(slot);
      if (!target)
        continue;
      target->LoadConfig(&section);
      target->UpdateReferences(g_controller_interface);
    }
    config->SaveConfig();
  }
  RefreshChecklist();
}

void XDLauncherDialog::OnFixBios()
{
  const QString path = QFileDialog::getOpenFileName(this, tr("Select the official GBA BIOS"),
                                                    QString(), tr("GBA BIOS (*.bin)"));
  if (path.isEmpty())
    return;

  if (!XDNetplay::ImportOfficialBios(path.toStdString()))
  {
    ModalMessageBox::warning(
        this, tr("OrreLink"),
        tr("That file is not the official GBA BIOS (16 KB, must match the known hash). "
           "XD cannot detect the GBA without the official dump."));
    return;
  }
  RefreshChecklist();
}

void XDLauncherDialog::OnFixEmeraldRom()
{
  const QString path = QFileDialog::getOpenFileName(this, tr("Select an Emerald ROM"), QString(),
                                                    tr("GBA ROMs (*.gba)"));
  if (path.isEmpty())
    return;

  if (!HasGbaHeader(path.toStdString()))
  {
    ModalMessageBox::warning(this, tr("OrreLink"),
                             tr("This file does not look like a GBA ROM."));
    return;
  }

  if (!ImportEmeraldRom(path.toStdString()))
  {
    ModalMessageBox::warning(this, tr("OrreLink"),
                             tr("Failed to copy the ROM into Dolphin's GBA folder."));
    return;
  }
  RefreshChecklist();
}

void XDLauncherDialog::OnFixTeamSaves()
{
  if (!EmeraldRomConfigured())
  {
    ModalMessageBox::warning(this, tr("OrreLink"), tr("Configure the Emerald ROM first."));
    return;
  }
  if (!XDNetplay::SeedTeamSaves())
  {
    ModalMessageBox::warning(this, tr("OrreLink"),
                             tr("Could not install the bundled team saves."));
  }
  RefreshChecklist();
}

void XDLauncherDialog::OnFixVsSave()
{
  if (!XDNetplay::SeedVsModeGci())
  {
    ModalMessageBox::warning(this, tr("OrreLink"),
                             tr("Could not install the bundled VS-mode save."));
  }
  RefreshChecklist();
}

void XDLauncherDialog::OnTeamEditor()
{
  if (!m_team_editor)
    m_team_editor = new TeamEditorDialog(this);
  m_team_editor->show();
  m_team_editor->raise();
  m_team_editor->activateWindow();
}

void XDLauncherDialog::OnBootSolo()
{
  // The launcher stays open beside a room it hosted, so this can be pressed during a netplay game.
  // PrepareForStart below would rewrite GXXE01.ini and could set the cheats flag on this machine
  // alone mid-game, so refuse while any game runs.
  if (!Core::IsUninitialized(Core::System::GetInstance()))
  {
    ModalMessageBox::information(this, tr("OrreLink"),
                                 tr("A game is running. Boot solo after it ends."));
    return;
  }
  // Nor while a room is open: between games, and while a Start is still sending the saves and
  // codes, no game runs, yet the rewrite below would change what this machine boots.
  if (XDNetplay::BattleCustomizer::IsNetplaySessionActive() ||
      Settings::Instance().GetNetPlayClient() || Settings::Instance().GetNetPlayServer())
  {
    ModalMessageBox::information(this, tr("OrreLink"),
                                 tr("A netplay room is open. Close it to boot solo."));
    return;
  }

  const auto game = FindXdGame();
  if (!game)
  {
    ModalMessageBox::warning(
        this, tr("OrreLink"),
        tr("Pokémon XD (USA) was not found in your game list. Add its folder first."));
    return;
  }

  if (!XDNetplay::CheckOfficialBios(nullptr))
  {
    ModalMessageBox::warning(
        this, tr("OrreLink"),
        tr("The official GBA BIOS is required. XD cannot detect the GBA without it. "
           "Add it with \"Choose BIOS...\" first."));
    return;
  }

  // A solo multi battle only when SI port 1 is the XD Multi device and the format is Multi; every
  // other solo boot resets port 1 to a controller and generates a 1v1 block.
  const bool multi_solo = XDNetplay::IsSoloMultiLaunch();
  XDNetplay::PracticeBattle::Cancel();
  XDNetplay::EnsureGbaConfig(multi_solo);
  // Battle Style applies to solo boots too -- the generator was originally
  // wired only into the netplay host path, and the first field test ran solo,
  // picked a model and a venue, and correctly concluded nothing worked.
  XDNetplay::BattleCustomizer::PrepareForStart(
      multi_solo ? XDNetplay::BattleCustomizer::StartKind::Multi :
                   XDNetplay::BattleCustomizer::StartKind::OneVsOne);
  emit BootXD(QString::fromStdString(game->GetFilePath()));
}

void XDLauncherDialog::RefreshPracticeRow()
{
  const std::string name = XDNetplay::EmeraldSave::SanitizeTrainerName(
      Config::Get(Config::MAIN_XD_PRACTICE_NAME));
  m_practice_row->SetDetail(tr("Offline against %1")
                                .arg(QString::fromStdString(
                                    name.empty() ? XDNetplay::PracticeBattle::DEFAULT_NAME : name)));
}

void XDLauncherDialog::OnBootPractice()
{
  BootBotBattle(&XDNetplay::PracticeBattle::Prepare,
                tr("A game is running. Start a practice battle after it ends."),
                tr("A netplay room is open. Close it to start a practice battle."));
}

void XDLauncherDialog::BootBotBattle(bool (*prepare)(std::string* error),
                                     const QString& game_running, const QString& room_open)
{
  // Same refusals as OnBootSolo, for the same reasons.
  if (!Core::IsUninitialized(Core::System::GetInstance()))
  {
    ModalMessageBox::information(this, tr("OrreLink"), game_running);
    return;
  }
  if (XDNetplay::BattleCustomizer::IsNetplaySessionActive() ||
      Settings::Instance().GetNetPlayClient() || Settings::Instance().GetNetPlayServer())
  {
    ModalMessageBox::information(this, tr("OrreLink"), room_open);
    return;
  }

  const auto game = FindXdGame();
  if (!game)
  {
    ModalMessageBox::warning(
        this, tr("OrreLink"),
        tr("Pokémon XD (USA) was not found in your game list. Add its folder first."));
    return;
  }

  if (!XDNetplay::CheckOfficialBios(nullptr))
  {
    ModalMessageBox::warning(
        this, tr("OrreLink"),
        tr("The official GBA BIOS is required. XD cannot detect the GBA without it. "
           "Add it with \"Choose BIOS...\" first."));
    return;
  }

  if (!EmeraldRomConfigured())
  {
    ModalMessageBox::warning(this, tr("OrreLink"),
                             tr("Choose your Emerald ROM in the set-up check first."));
    return;
  }

  // These are one against one: a controller on port 1, GBAs on ports 2 and 3, which is what a
  // plain solo boot sets. A solo Multi set-up keeps its ports: this run's own layer covers them,
  // which is never saved and goes when the game ends.
  const bool multi_solo = XDNetplay::IsSoloMultiLaunch();
  XDNetplay::EnsureGbaConfig(multi_solo);
  if (multi_solo)
  {
    Config::SetCurrent(Config::GetInfoForSIDevice(0), SerialInterface::SIDEVICE_GC_CONTROLLER);
    Config::SetCurrent(Config::GetInfoForSIDevice(3), SerialInterface::SIDEVICE_NONE);
  }

  std::string error;
  if (!prepare(&error))
  {
    UncoverMultiPorts();
    ModalMessageBox::warning(this, tr("OrreLink"), QString::fromStdString(error));
    return;
  }
  XDNetplay::BattleCustomizer::PrepareForStart(XDNetplay::BattleCustomizer::StartKind::OneVsOne);
  emit BootXD(QString::fromStdString(game->GetFilePath()));
  // The boot was refused or failed: the next boot is not one of these.
  if (Core::IsUninitialized(Core::System::GetInstance()))
  {
    XDNetplay::PracticeBattle::Cancel();
    UncoverMultiPorts();
  }
}

void XDLauncherDialog::OnEndBattle()
{
  m_ended_battle = XDNetplay::WatchBattle::End();
}

void XDLauncherDialog::SetWatching(bool watching)
{
  m_end_battle_button->setVisible(watching);
  m_watch_row->update();
  if (!watching)
  {
    m_end_battle_window.reset();
    return;
  }
  if (m_end_battle_window)
    return;
  // The game's picture cannot carry a button, so a small window floats over it. It takes no focus:
  // the controller keeps working.
  m_end_battle_window = std::make_unique<QWidget>(
      nullptr, Qt::Tool | Qt::CustomizeWindowHint | Qt::WindowTitleHint |
                   Qt::WindowStaysOnTopHint | Qt::WindowDoesNotAcceptFocus);
  m_end_battle_window->setWindowTitle(tr("Watching"));
  m_end_battle_window->setAttribute(Qt::WA_ShowWithoutActivating);
  auto* button = new NonDefaultQPushButton(tr("End battle"));
  button->setToolTip(m_end_battle_button->toolTip());
  // Ends with the window gone, so not from within the click itself.
  connect(button, &QPushButton::clicked, this, &XDLauncherDialog::OnEndBattle,
          Qt::QueuedConnection);
  auto* layout = new QVBoxLayout(m_end_battle_window.get());
  layout->addWidget(button);
  m_end_battle_window->adjustSize();
  if (const QScreen* const on = screen())
  {
    const QRect area = on->availableGeometry();
    m_end_battle_window->move(area.right() - m_end_battle_window->width() - OrreStyle::Px(24),
                              area.top() + OrreStyle::Px(24));
  }
  m_end_battle_window->show();
}

std::string XDLauncherDialog::DiscPath() const
{
  const auto game = FindXdGame();
  return game ? game->GetFilePath() : std::string();
}

void XDLauncherDialog::OnWatchBattle()
{
  namespace StyleCombo = XDNetplay::StyleCombo;
  namespace WatchBattle = XDNetplay::WatchBattle;
  const QString game_running = tr("A game is running. Watch a battle after it ends.");
  if (!Core::IsUninitialized(Core::System::GetInstance()))
  {
    ModalMessageBox::information(this, tr("OrreLink"), game_running);
    return;
  }

  QDialog dialog(this);
  dialog.setWindowTitle(tr("Watch a battle"));

  struct Player
  {
    const Config::Info<std::string>* team_setting;
    const Config::Info<int>* model_setting;
    QComboBox* team = nullptr;
    QComboBox* model = nullptr;
    bool keep_team = false;
  };
  std::array<Player, 2> players{{{&Config::MAIN_XD_WATCH_TEAM_1, &Config::MAIN_XD_WATCH_MODEL_1},
                                 {&Config::MAIN_XD_WATCH_TEAM_2, &Config::MAIN_XD_WATCH_MODEL_2}}};
  const std::string disc_path = DiscPath();
  auto* content = new QWidget;
  auto* grid = new QGridLayout(content);
  grid->setContentsMargins(0, 0, 0, 0);
  grid->setVerticalSpacing(OrreStyle::Px(12));
  grid->setHorizontalSpacing(OrreStyle::Px(16));
  grid->setColumnStretch(1, 1);
  grid->setColumnStretch(2, 1);
  grid->addWidget(new QLabel(tr("Trainer")), 1, 0);
  grid->addWidget(new QLabel(tr("Team")), 3, 0);
  for (size_t i = 0; i < players.size(); ++i)
  {
    Player& player = players[i];
    const int column = static_cast<int>(i) + 1;
    const QString name = QString::fromUtf8(WatchBattle::NAMES[i]);
    player.model = MakeStyleCombo(StyleCombo::Table::Model, Config::Get(*player.model_setting));
    player.model->setAccessibleName(tr("Trainer of %1").arg(name));
    QLabel* const face = StyleCombo::MakeFacePreview(132);
    face->setWordWrap(true);  // for the note that a trainer has no picture
    StyleCombo::ShowFaces(player.model, face, disc_path);
    const std::string stored_team = Config::Get(*player.team_setting);
    player.team = MakeTeamCombo(stored_team);
    player.team->setAccessibleName(tr("Team of %1").arg(name));
    player.keep_team = IsForAnotherFormat(stored_team, player.team);
    connect(player.team, &QComboBox::activated, &dialog,
            [&player] { player.keep_team = false; });
    grid->addWidget(OrreStyle::MakeHeading(name), 0, column);
    grid->addWidget(player.model, 1, column);
    grid->addWidget(face, 2, column, Qt::AlignLeft);
    grid->addWidget(player.team, 3, column);
  }
  auto* const music =
      MakeStyleCombo(StyleCombo::Table::Music, Config::Get(Config::MAIN_XD_WATCH_MUSIC));
  auto* const venue =
      MakeStyleCombo(StyleCombo::Table::Venue, Config::Get(Config::MAIN_XD_WATCH_VENUE));
  auto* const format = new QLabel(QString::fromUtf8(
      XDNetplay::FormatRules::FormatDisplayName(Config::Get(Config::MAIN_XD_FORMAT))));
  format->setToolTip(tr("Change it in Battle settings."));
  int grid_row = 4;
  const auto add_field = [&](const QString& label, QWidget* field) {
    field->setAccessibleName(label);
    grid->addWidget(new QLabel(label), grid_row, 0);
    grid->addWidget(field, grid_row++, 1, 1, 2);
  };
  add_field(tr("Music"), music);
  add_field(tr("Location"), venue);
  add_field(tr("Format"), format);
  QLabel* const note =
      OrreStyle::MakeNote(tr("Go through XD's menus with your controller, the bots do the rest."));
  note->setToolTip(tr("Pick a GBA battle for two players as you would with a friend. "
                      "The result screen waits for your controller too."));
  grid->addWidget(note, grid_row++, 0, 1, 3);
  grid->setRowStretch(grid_row, 1);

  auto* cancel_button = new NonDefaultQPushButton(tr("Cancel"));
  auto* watch_button = new NonDefaultQPushButton(tr("Watch battle"));
  OrreStyle::MakePrimary(watch_button);
  connect(cancel_button, &QPushButton::clicked, &dialog, &QDialog::reject);
  connect(watch_button, &QPushButton::clicked, &dialog, &QDialog::accept);

  auto* backdrop = new OrreStyle::Backdrop;
  auto* backdrop_layout = new QVBoxLayout(backdrop);
  backdrop_layout->setContentsMargins(0, 0, 0, 0);
  backdrop_layout->addWidget(OrreStyle::MakePage(tr("Watch a battle"), content,
                                                 {nullptr, cancel_button, watch_button}));
  auto* dialog_layout = new QVBoxLayout(&dialog);
  dialog_layout->setContentsMargins(0, 0, 0, 0);
  dialog_layout->addWidget(backdrop);

  if (dialog.exec() != QDialog::Accepted)
    return;

  for (const Player& player : players)
  {
    Config::SetBaseOrCurrent(*player.model_setting, player.model->currentData().toInt());
    if (!player.keep_team)
    {
      Config::SetBaseOrCurrent(*player.team_setting,
                               player.team->currentData().toString().toStdString());
    }
  }
  Config::SetBaseOrCurrent(Config::MAIN_XD_WATCH_MUSIC, music->currentData().toInt());
  Config::SetBaseOrCurrent(Config::MAIN_XD_WATCH_VENUE, venue->currentData().toInt());
  Config::Save();
  BootBotBattle(&WatchBattle::Prepare, game_running,
                tr("A netplay room is open. Close it to watch a battle."));
}

void XDLauncherDialog::OnChangePracticeOpponent()
{
  namespace PracticeBattle = XDNetplay::PracticeBattle;
  namespace StyleCombo = XDNetplay::StyleCombo;

  QDialog dialog(this);
  dialog.setWindowTitle(tr("Practice opponent"));

  auto* name_edit = new QLineEdit;
  name_edit->setMaxLength(static_cast<int>(XDNetplay::EmeraldSave::TRAINER_NAME_LEN));
  name_edit->setPlaceholderText(QString::fromUtf8(PracticeBattle::DEFAULT_NAME));
  name_edit->setToolTip(
      tr("Up to 7 characters. Characters that the GBA games cannot show are dropped."));

  auto* model_combo = new QComboBox;
  model_combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
  model_combo->setMinimumContentsLength(16);
  model_combo->setToolTip(tr("The trainer the bot appears as in battle."));
  StyleCombo::Populate(model_combo, StyleCombo::Table::Model);
  QLabel* const face = StyleCombo::MakeFacePreview(132);

  const std::string stored_team = Config::Get(Config::MAIN_XD_PRACTICE_TEAM);
  auto* team_combo = MakeTeamCombo(stored_team);

  const std::string disc_path = DiscPath();
  const auto fill = [=](const std::string& bot_name, int model) {
    name_edit->setText(QString::fromStdString(bot_name));
    StyleCombo::SelectId(model_combo, model);
    StyleCombo::ShowFaces(model_combo, face, disc_path);
  };
  fill(XDNetplay::EmeraldSave::SanitizeTrainerName(Config::Get(Config::MAIN_XD_PRACTICE_NAME)),
       Config::Get(Config::MAIN_XD_PRACTICE_MODEL));
  bool keep_team = IsForAnotherFormat(stored_team, team_combo);
  connect(team_combo, &QComboBox::activated, &dialog, [&keep_team] { keep_team = false; });

  auto* content = new QWidget;
  auto* grid = new QGridLayout(content);
  grid->setContentsMargins(0, 0, 0, 0);
  grid->setVerticalSpacing(OrreStyle::Px(12));
  grid->setHorizontalSpacing(OrreStyle::Px(16));
  grid->setColumnStretch(1, 1);
  int grid_row = 0;
  const auto add_field = [&](const QString& label, QWidget* field) {
    field->setAccessibleName(label);
    grid->addWidget(new QLabel(label), grid_row, 0);
    grid->addWidget(field, grid_row++, 1);
  };
  add_field(tr("Name"), name_edit);
  add_field(tr("Trainer"), model_combo);
  grid->addWidget(face, grid_row++, 1, Qt::AlignLeft);
  add_field(tr("Team"), team_combo);
  grid->setRowStretch(grid_row, 1);

  auto* reset_button = new NonDefaultQPushButton(
      tr("Reset to %1").arg(QString::fromUtf8(PracticeBattle::DEFAULT_NAME)));
  reset_button->setToolTip(tr("Default name and trainer, and a random sample team. "
                              "Kept only when you press Save."));
  auto* cancel_button = new NonDefaultQPushButton(tr("Cancel"));
  auto* save_button = new NonDefaultQPushButton(tr("Save"));
  OrreStyle::MakePrimary(save_button);
  connect(reset_button, &QPushButton::clicked, &dialog, [fill, team_combo, &keep_team] {
    keep_team = false;
    fill(PracticeBattle::DEFAULT_NAME, PracticeBattle::DEFAULT_MODEL);
    team_combo->setCurrentIndex(0);
  });
  connect(cancel_button, &QPushButton::clicked, &dialog, &QDialog::reject);
  connect(save_button, &QPushButton::clicked, &dialog, &QDialog::accept);
  connect(name_edit, &QLineEdit::returnPressed, &dialog, &QDialog::accept);

  auto* backdrop = new OrreStyle::Backdrop;
  auto* backdrop_layout = new QVBoxLayout(backdrop);
  backdrop_layout->setContentsMargins(0, 0, 0, 0);
  backdrop_layout->addWidget(OrreStyle::MakePage(
      tr("Practice opponent"), content, {reset_button, nullptr, cancel_button, save_button}));
  auto* dialog_layout = new QVBoxLayout(&dialog);
  dialog_layout->setContentsMargins(0, 0, 0, 0);
  dialog_layout->addWidget(backdrop);

  if (dialog.exec() != QDialog::Accepted)
    return;

  const std::string bot_name =
      XDNetplay::EmeraldSave::SanitizeTrainerName(name_edit->text().toStdString());
  Config::SetBaseOrCurrent(Config::MAIN_XD_PRACTICE_NAME,
                           bot_name.empty() ? std::string(PracticeBattle::DEFAULT_NAME) : bot_name);
  Config::SetBaseOrCurrent(Config::MAIN_XD_PRACTICE_MODEL, model_combo->currentData().toInt());
  if (!keep_team)
  {
    Config::SetBaseOrCurrent(Config::MAIN_XD_PRACTICE_TEAM,
                             team_combo->currentData().toString().toStdString());
  }
  Config::Save();
  RefreshPracticeRow();
}

void XDLauncherDialog::OnHost()
{
  const auto game = FindXdGame();
  if (!game)
  {
    ModalMessageBox::warning(
        this, tr("OrreLink"),
        tr("Pokémon XD (USA) was not found in your game list. Add its folder first."));
    return;
  }

  if (!XDNetplay::CheckOfficialBios(nullptr))
  {
    ModalMessageBox::warning(
        this, tr("OrreLink"),
        tr("The official GBA BIOS is required. XD cannot detect the GBA without it. "
           "Add it with \"Choose BIOS...\" first."));
    return;
  }

  PrepareNetplayConfig();
  // A manually hosted room is published too -- otherwise nobody can find it
  // except by the host reading their code aloud, which is exactly the workflow
  // "Search for Match" exists to retire. |false|: a password the user set in
  // the NetPlay Browser's publish panel is honoured here.
  PreparePublishConfig(false);
  Config::Save();
  emit HostXD(*game);
}

void XDLauncherDialog::SetMatchStatus(const QString& text)
{
  m_match_status->setText(text);
  m_match_status->setVisible(!text.isEmpty());
}

void XDLauncherDialog::OnSearchForMatch()
{
  if (m_searching)
    return;

  const auto game = FindXdGame();
  if (!game)
  {
    ModalMessageBox::warning(
        this, tr("OrreLink"),
        tr("Pokémon XD (USA) was not found in your game list. Add its folder first."));
    return;
  }

  if (!XDNetplay::CheckOfficialBios(nullptr))
  {
    ModalMessageBox::warning(
        this, tr("OrreLink"),
        tr("The official GBA BIOS is required. XD cannot detect the GBA without it. "
           "Add it with \"Choose BIOS...\" first."));
    return;
  }

  // Do the local setup up front: whichever way the search lands, joining and
  // hosting both need the GBA config and a nickname in place.
  PrepareNetplayConfig();
  Config::Save();

  m_searching = true;
  m_search_button->setEnabled(false);
  SetMatchStatus(tr("Searching for an open battle…"));

  // NetPlayIndex::List() is a blocking HTTP round trip. Running it on the GUI
  // thread would freeze the whole launcher for however long the index server
  // takes to answer (and it can time out), so it goes to a worker and comes
  // back through QueueOnObject -- same shape as TeamEditorDialog's paste
  // fetch. QPointer, not a raw this: Dolphin can be quit mid-search, and
  // QueueOnObject on a destroyed receiver is undefined.
  QPointer<XDLauncherDialog> self(this);
  std::thread([self] {
    NetPlayIndex client;

    // Coarse server-side cut; PickMatch re-checks all of it locally.
    // Deliberately no "game" filter: the index matches that field literally
    // and hosts publish differently shaped display names (see
    // XDNetplay::LooksLikeXdSession), so a server-side game filter would drop
    // valid rooms. No region filter either -- we want any opponent, anywhere.
    std::map<std::string, std::string> filters;
    filters["version"] = Common::GetScmDescStr();
    filters["in_game"] = "0";
    filters["password"] = "0";

    const auto entries = client.List(filters);
    const bool listed = entries.has_value();
    std::optional<NetPlaySession> match;
    if (listed)
      match = PickMatch(*entries);

    if (!self)
      return;
    // QueueOnObject takes a raw receiver; the QPointer copy inside the lambda
    // is what guards the deferred call.
    QueueOnObject(self.data(), [self, listed, match = std::move(match)] {
      if (!self)
        return;
      self->FinishSearch(listed, match);
    });
  }).detach();
}

void XDLauncherDialog::FinishSearch(bool listed, const std::optional<NetPlaySession>& match)
{
  m_searching = false;
  m_search_button->setEnabled(true);

  // "Could not reach the index" is not "nobody is playing". Silently hosting
  // on a network error would strand the user in a room no one can see.
  if (!listed)
  {
    SetMatchStatus(tr("Could not reach the session list. Check your connection, then try again."));
    return;
  }

  if (match)
  {
    SetMatchStatus(tr("Found \"%1\". Joining...").arg(QString::fromStdString(match->name)));

    // Exactly the handoff NetPlayBrowser::accept() performs. Password rooms
    // never get this far (PickMatch drops them), so there is no server_id to
    // decrypt here.
    Config::SetBaseOrCurrent(Config::NETPLAY_TRAVERSAL_CHOICE, match->method);
    Config::SetBaseOrCurrent(Config::NETPLAY_CONNECT_PORT, static_cast<u16>(match->port));
    if (match->method == "traversal")
      Config::SetBaseOrCurrent(Config::NETPLAY_HOST_CODE, match->server_id);
    else
      Config::SetBaseOrCurrent(Config::NETPLAY_ADDRESS, match->server_id);
    Config::Save();

    emit JoinXD();
    return;
  }

  // Nobody waiting: become the room everyone else's search will find. Re-look
  // up the game rather than capturing it -- the game list rescans on its own
  // thread and could have dropped the entry while the search was in flight.
  const auto game = FindXdGame();
  if (!game)
  {
    SetMatchStatus(
        tr("No open battles found, and Pokémon XD is no longer in your game list."));
    return;
  }

  SetMatchStatus(tr("No open battles found, so you are hosting one. Your room is listed publicly; "
                    "leave the NetPlay window open and wait for an opponent."));
  PreparePublishConfig(true);
  Config::Save();
  emit HostXD(*game);
}

void XDLauncherDialog::OnJoin()
{
  const std::string code = m_join_code_edit->text().trimmed().toStdString();
  if (code.empty())
  {
    m_join_code_edit->setFocus();
    return;
  }

  // Netplay never downloads the game: a joiner without the XD dump in their
  // game list connects and then dies at start with a generic "game not found"
  // far from the checklist that explains the fix. Same gate as Boot/Host.
  if (!FindXdGame())
  {
    ModalMessageBox::warning(
        this, tr("OrreLink"),
        tr("Pokémon XD (USA) was not found in your game list. Add its folder first."));
    return;
  }

  if (!XDNetplay::CheckOfficialBios(nullptr))
  {
    ModalMessageBox::warning(
        this, tr("OrreLink"),
        tr("The official GBA BIOS is required. XD cannot detect the GBA without it. "
           "Add it with \"Choose BIOS...\" first."));
    return;
  }

  PrepareNetplayConfig();
  Config::SetBaseOrCurrent(Config::NETPLAY_HOST_CODE, code);
  Config::Save();
  emit JoinXD();
}
