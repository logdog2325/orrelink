// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <QDialog>

#include "DolphinQt/GameList/GameListModel.h"
#include "UICommon/NetPlayIndex.h"
#include "UICommon/XDNetplay/Gen3Mon.h"

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;
class QShowEvent;
class QStackedWidget;
class TeamEditorDialog;
class TeamsPage;

namespace OrreStyle
{
class Mark;
class MenuRow;
class TeamStage;
}  // namespace OrreStyle

namespace UICommon
{
class GameFile;
}

// One-stop launcher for Pokemon XD GBA-link battles: a setup checklist with
// fix-it buttons (XD ISO, Emerald ROM, bundled saves) plus one-click solo
// boot, host, join, and public-session browsing. Also auto-discovers an
// Emerald ROM dropped next to the XD ISO. The GBA BIOS never appears in the
// UI: the bundled open-source BIOS is sufficient, and an official dump found
// next to the ISO is silently verified and imported.
class XDLauncherDialog : public QDialog
{
  Q_OBJECT
public:
  explicit XDLauncherDialog(const GameListModel& game_list_model, QWidget* parent);

  // Whether a launcher screen should open automatically in front of the main
  // window at startup (QSettings xdnetplay/showlauncheronstartup, default
  // true). The screen that actually opens is the Pokémon Hub, not this dialog
  // -- see PokemonHubDialog::ShowOnStartup, which reads the same key. This
  // accessor stays because this dialog carries a second copy of the checkbox.
  static bool ShowOnStartup();

signals:
  void BootXD(const QString& path);
  void HostXD(const UICommon::GameFile& game);
  void JoinXD();
  void BrowsePublic();

protected:
  void showEvent(QShowEvent* event) override;
  void changeEvent(QEvent* event) override;

private:
  struct ChecklistRow
  {
    OrreStyle::Mark* status = nullptr;     // on the set-up page
    OrreStyle::Mark* home_mark = nullptr;  // on the home page
    QLabel* description = nullptr;
    QPushButton* fix_button = nullptr;

    void SetOk(bool ok) const;
  };

  // One GBA socket's row in the "Save Files" box: which save source is active
  // (bundled team save vs a user import, plus game and trainer read from the
  // file itself), an import picker and a restore-default action.
  struct SaveSlotRow
  {
    QLabel* state = nullptr;
    QPushButton* import_button = nullptr;
    QPushButton* restore_button = nullptr;
  };

  void CreateMainLayout();
  QWidget* CreateHomePage();
  QWidget* CreateSettingsPage();
  QWidget* CreateSetupPage();
  QPushButton* MakeBackButton();
  void ShowHome();
  void ShowTeams();
  void RefreshHome();
  static std::vector<int> ReadOwnParty(std::vector<XDNetplay::Gen3Mon>* party_out = nullptr);
  void ConnectWidgets();
  void RefreshChecklist();
  void RefreshTimerRow();
  void RefreshFormatCombo();
  void RefreshFaces();
  void RefreshSaveSlots();
  void AutoDiscoverFromGameFolder();
  void FitToScreen();
  void OnShareLog();
  void OnBattleRecords();
  void OnCustomizeGbaInput();

  std::shared_ptr<const UICommon::GameFile> FindXdGame() const;

  void OnFixGamePath();
  void OnFixEmeraldRom();
  void OnFixBios();
  void OnFixGbaInput();
  void OnFixTeamSaves();
  void OnFixVsSave();

  // |device| is the GBA device number: 1 = port 2 (your side), 2 = port 3
  // (the guest slot).
  void OnImportSave(int device);
  void OnRestoreDefaultSave(int device);

  void OnBootSolo();
  void OnBootPractice();
  // The page of "Watch a battle", and the boot behind its button.
  void OnWatchBattle();
  // Practice and watched battles: checks that one can start, lets `prepare` arm it and boots XD.
  // The two messages are for a game or a room that is in the way.
  void BootBotBattle(bool (*prepare)(std::string* error), const QString& game_running,
                     const QString& room_open);
  std::string DiscPath() const;
  void OnEndBattle();
  void SetWatching(bool watching);
  void OnChangePracticeOpponent();
  void RefreshPracticeRow();
  void OnHost();
  void OnJoin();
  void OnSearchForMatch();
  void OnTeamEditor();

  // GUI-thread tail of OnSearchForMatch(), invoked via QueueOnObject once the
  // worker thread has finished talking to the session index. |listed| is false
  // when the index could not be reached at all (which is NOT the same as "no
  // rooms"); |match| holds the room to join, or nothing to host instead.
  void FinishSearch(bool listed, const std::optional<NetPlaySession>& match);
  void SetMatchStatus(const QString& text);

  const GameListModel& m_game_list_model;

  QStackedWidget* m_pages;
  TeamsPage* m_teams_page;
  OrreStyle::MenuRow* m_teams_row;
  OrreStyle::MenuRow* m_settings_row;
  OrreStyle::MenuRow* m_practice_row;
  QPushButton* m_practice_opponent_button;
  OrreStyle::MenuRow* m_watch_row;
  // "End battle", on the row and in a small window that stays over the game. Both are only there
  // while a watched battle runs.
  QPushButton* m_end_battle_button;
  std::unique_ptr<QWidget> m_end_battle_window;
  // Whether the launcher comes back to the front when the game has stopped.
  bool m_ended_battle = false;
  OrreStyle::TeamStage* m_stage;
  QLabel* m_team_name;
  QLabel* m_team_verdict;
  QPushButton* m_change_team_button;
  QPushButton* m_setup_button;
  QLabel* m_home_format;
  QLabel* m_home_model;
  QLabel* m_home_music;
  QLabel* m_home_venue;

  ChecklistRow m_game_row;
  ChecklistRow m_rom_row;
  ChecklistRow m_bios_row;
  ChecklistRow m_team_saves_row;
  ChecklistRow m_vs_save_row;
  ChecklistRow m_gba_input_row;

  SaveSlotRow m_save_row_port2;
  SaveSlotRow m_save_row_port3;

  // Battle Style: the host's cosmetic picks (own trainer model, guest-model
  // fallback, music, location), persisted in the MAIN_XD_STYLE_* keys and
  // assembled into the synced "$OrreLink Battle Style" AR block by
  // BattleCustomizer when a session starts. Every combo's first entry is
  // "Game default", which genuinely emits nothing.
  //
  // m_format_combo is the one non-cosmetic pick in that group: the battle
  // FORMAT (FormatRules::SelectableFormats), persisted in MAIN_XD_FORMAT and
  // enforced by FormatRules' gates -- see the tooltip built in
  // CreateMainLayout. Locked while this machine hosts a room: the room owns
  // the format then (NetPlayDialog's Change Format).
  QComboBox* m_format_combo;
  QString m_format_tip;
  // Battle timer row: a host pick folded into the format rules pin by
  // BattleCustomizer::FormatRuleLines. Greyed while the Format pins no record
  // (Free/OU); the fields follow the checkbox.
  QCheckBox* m_timer_check = nullptr;
  QSpinBox* m_timer_turn_spin = nullptr;
  QSpinBox* m_timer_game_spin = nullptr;
  QComboBox* m_style_host_model_combo;
  QComboBox* m_style_guest_model_combo;
  QComboBox* m_style_music_combo;
  QComboBox* m_style_venue_combo;
  QLabel* m_host_face;
  QLabel* m_guest_face;

  QCheckBox* m_show_on_startup_check;
  QPushButton* m_boot_button;
  QPushButton* m_host_button;
  QLineEdit* m_join_code_edit;
  QPushButton* m_join_button;
  QPushButton* m_search_button;
  QPushButton* m_browse_button;
  QLabel* m_match_status;
  // Guards against a second search being kicked off while one is in flight.
  // The worker thread is detached and only ever touches the GUI through
  // QueueOnObject, so this flag lives on the GUI thread alone.
  bool m_searching = false;
  bool m_first_show_sized = false;
  QPushButton* m_share_log_button = nullptr;
  QPushButton* m_last_battle_button = nullptr;
  QPushButton* m_gba_customize_button = nullptr;
  TeamEditorDialog* m_team_editor = nullptr;
};
