// Copyright 2017 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "DolphinQt/NetPlay/NetPlayDialog.h"

#include <QAbstractItemView>
#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QSplitter>
#include <QTableWidget>
#include <QTextBrowser>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <memory>
#include <optional>
#include <thread>
#include <utility>

#include "Common/HttpRequest.h"

#ifdef HAS_LIBMGBA
#include <fmt/ranges.h>
#endif

#include "Common/Config/Config.h"
#include "Common/FileUtil.h"
#include "Common/Logging/Log.h"
#include "Common/TraversalClient.h"
#include "Core/NetPlayCommon.h"

#include "Core/AchievementManager.h"
#include "Core/Boot/Boot.h"
#include "Core/Config/GraphicsSettings.h"
#include "Core/Config/MainSettings.h"
#include "Core/Config/NetplaySettings.h"
#include "Core/ConfigManager.h"
#include "Core/Core.h"
#ifdef HAS_LIBMGBA
#include "Core/HW/GBACore.h"
#endif
#include "Core/IOS/FS/FileSystem.h"
#include "Core/NetPlayServer.h"
#include "Core/SyncIdentifier.h"
#include "Core/System.h"

#include "DolphinQt/NetPlay/ChunkedProgressDialog.h"
#include "DolphinQt/NetPlay/ClickBlurLabel.h"
#include "DolphinQt/NetPlay/GameDigestDialog.h"
#include "DolphinQt/NetPlay/GameListDialog.h"
#include "DolphinQt/NetPlay/PadMappingDialog.h"
#include "DolphinQt/QtUtils/ModalMessageBox.h"
#include "DolphinQt/QtUtils/QueueOnObject.h"
#include "DolphinQt/QtUtils/RunOnObject.h"
#include "DolphinQt/Resources.h"
#include "DolphinQt/Settings.h"
#include "DolphinQt/Settings/GameCubePane.h"
#include "DolphinQt/XDNetplay/XDNetplayConfig.h"
#include "DolphinQt/XDNetplay/XDStyleCombo.h"

#include "UICommon/DiscordPresence.h"
#include "UICommon/GameFile.h"
#include "UICommon/UICommon.h"
#include "UICommon/XDNetplay/BattleCustomizer.h"
#include "UICommon/XDNetplay/DisposableSave.h"
#include "UICommon/XDNetplay/FormatRules.h"
#include "UICommon/XDNetplay/Gen3Data.h"
#include "UICommon/XDNetplay/Gen3Save.h"
#include "UICommon/XDNetplay/MultiStart.h"
#include "UICommon/XDNetplay/PartyBundle.h"
#include "UICommon/XDNetplay/PracticeBattle.h"
#include "UICommon/XDNetplay/SampleTeams.h"
#include "UICommon/XDNetplay/ShowdownParser.h"
#include "UICommon/XDNetplay/TeamInjector.h"

#include "VideoCommon/NetPlayChatUI.h"
#include "VideoCommon/NetPlayGolfUI.h"

namespace
{
QString InetAddressToString(const Common::TraversalInetAddress& addr)
{
  QString ip;

  if (addr.isIPV6)
  {
    ip = QStringLiteral("IPv6-Not-Implemented");
  }
  else
  {
    const auto ipv4 = reinterpret_cast<const u8*>(addr.address);
    ip = QString::number(ipv4[0]);
    for (u32 i = 1; i != 4; ++i)
    {
      ip += QStringLiteral(".");
      ip += QString::number(ipv4[i]);
    }
  }

  return QStringLiteral("%1:%2").arg(ip, QString::number(ntohs(addr.port)));
}

// The pokepast.es link a Submit Team box starts with, or an empty string when
// the text is not such a link (then it is the team itself). One definition for
// the joiner's and the host's sheet, so both accept exactly the same links.
QString PokepasteLink(const QString& text)
{
  static const QRegularExpression pokepaste_re(
      QStringLiteral("^https?://pokepast\\.es/[A-Za-z0-9]+"));
  const QRegularExpressionMatch match = pokepaste_re.match(text);
  return match.hasMatch() ? match.captured(0) : QString();
}
}  // namespace

// The player's own XD disc, for the trainer pictures; empty without one.
static std::string FindXdDiscPath(const GameListModel& games)
{
  for (int i = 0; i < games.rowCount(QModelIndex()); ++i)
  {
    const auto game = games.GetGameFile(i);
    if (game && XDNetplay::IsXdGameId(game->GetGameID()))
      return game->GetFilePath();
  }
  return {};
}

NetPlayDialog::NetPlayDialog(const GameListModel& game_list_model,
                             StartGameCallback start_game_callback, QWidget* parent)
    : QDialog(parent), m_game_list_model(game_list_model),
      m_start_game_callback(std::move(start_game_callback))
{
  setWindowTitle(tr("NetPlay"));
  setWindowIcon(Resources::GetAppIcon());

  m_pad_mapping = new PadMappingDialog(this);
  m_game_digest_dialog = new GameDigestDialog(this);
  m_chunked_progress_dialog = new ChunkedProgressDialog(this);

  ResetExternalIP();
  CreateChatLayout();
  CreatePlayersLayout();
  CreateMainLayout();
  LoadSettings();
  ConnectWidgets();

  const auto& settings = Settings::Instance().GetQSettings();

  restoreGeometry(settings.value(QStringLiteral("netplaydialog/geometry")).toByteArray());
  m_splitter->restoreState(settings.value(QStringLiteral("netplaydialog/splitter")).toByteArray());
}

NetPlayDialog::~NetPlayDialog()
{
  auto& settings = Settings::Instance().GetQSettings();

  settings.setValue(QStringLiteral("netplaydialog/geometry"), saveGeometry());
  settings.setValue(QStringLiteral("netplaydialog/splitter"), m_splitter->saveState());
}

void NetPlayDialog::CreateMainLayout()
{
  m_main_layout = new QGridLayout;
  m_game_button = new QPushButton;
  m_start_button = new QPushButton(tr("Start"));
  m_buffer_size_box = new QSpinBox;
  m_buffer_label = new QLabel(tr("Buffer:"));
  m_auto_buffer_box = new QCheckBox(tr("Auto"));
  m_auto_buffer_box->setToolTip(
      tr("Size the netplay buffer automatically from the measured ping, and keep it sized as the "
         "connection changes.\nA 200 ms connection needs about 12 frames of buffer; the old fixed "
         "default of 5 stutters badly on anything transatlantic.\nTyping a buffer value by hand "
         "turns this off, and your value is kept."));
  m_quit_button = new QPushButton(tr("Quit"));
  m_splitter = new QSplitter(Qt::Horizontal);
  m_menu_bar = new QMenuBar(this);

  m_data_menu = m_menu_bar->addMenu(tr("Data"));
  m_data_menu->setToolTipsVisible(true);

  m_savedata_none_action = m_data_menu->addAction(tr("No Save Data"));
  m_savedata_none_action->setToolTip(
      tr("Netplay will start without any save data, and any created save data will be discarded at "
         "the end of the Netplay session."));
  m_savedata_none_action->setCheckable(true);
  m_savedata_load_only_action = m_data_menu->addAction(tr("Load Host's Save Data Only"));
  m_savedata_load_only_action->setToolTip(tr(
      "Netplay will start using the Host's save data, but any save data created or modified during "
      "the Netplay session will be discarded at the end of the session."));
  m_savedata_load_only_action->setCheckable(true);
  m_savedata_load_and_write_action = m_data_menu->addAction(tr("Load and Write Host's Save Data"));
  m_savedata_load_and_write_action->setToolTip(
      tr("Netplay will start using the Host's save data, and any save data created or modified "
         "during the Netplay session will remain in the Host's local saves."));
  m_savedata_load_and_write_action->setCheckable(true);

  m_savedata_style_group = new QActionGroup(this);
  m_savedata_style_group->setExclusive(true);
  m_savedata_style_group->addAction(m_savedata_none_action);
  m_savedata_style_group->addAction(m_savedata_load_only_action);
  m_savedata_style_group->addAction(m_savedata_load_and_write_action);

  m_data_menu->addSeparator();

  m_savedata_all_wii_saves_action = m_data_menu->addAction(tr("Use All Wii Save Data"));
  m_savedata_all_wii_saves_action->setToolTip(tr(
      "If checked, all Wii saves will be used instead of only the save of the game being started. "
      "Useful when switching games mid-session. Has no effect if No Save Data is selected."));
  m_savedata_all_wii_saves_action->setCheckable(true);

  m_data_menu->addSeparator();

  m_sync_codes_action = m_data_menu->addAction(tr("Sync AR/Gecko Codes"));
  m_sync_codes_action->setCheckable(true);
  m_strict_settings_sync_action = m_data_menu->addAction(tr("Strict Settings Sync"));
  m_strict_settings_sync_action->setToolTip(
      tr("This will sync additional graphics settings, and force everyone to the same internal "
         "resolution.\nMay prevent desync in some games that use EFB reads. Please ensure everyone "
         "uses the same video backend."));
  m_strict_settings_sync_action->setCheckable(true);

  m_network_menu = m_menu_bar->addMenu(tr("Network"));
  m_network_menu->setToolTipsVisible(true);
  m_fixed_delay_action = m_network_menu->addAction(tr("Fair Input Delay"));
  m_fixed_delay_action->setToolTip(
      tr("Each player sends their own inputs to the game, with equal buffer size for all players, "
         "configured by the host.\nSuitable for competitive games where fairness and minimal "
         "latency are most important."));
  m_fixed_delay_action->setCheckable(true);
  m_host_input_authority_action = m_network_menu->addAction(tr("Host Input Authority"));
  m_host_input_authority_action->setToolTip(
      tr("Host has control of sending all inputs to the game, as received from other players, "
         "giving the host zero latency but increasing latency for others.\nSuitable for casual "
         "games with 3+ players, possibly on unstable or high latency connections."));
  m_host_input_authority_action->setCheckable(true);
  m_golf_mode_action = m_network_menu->addAction(tr("Golf Mode"));
  m_golf_mode_action->setToolTip(
      tr("Identical to Host Input Authority, except the \"Host\" (who has zero latency) can be "
         "switched at any time.\nSuitable for turn-based games with timing-sensitive controls, "
         "such as golf."));
  m_golf_mode_action->setCheckable(true);

  m_network_mode_group = new QActionGroup(this);
  m_network_mode_group->setExclusive(true);
  m_network_mode_group->addAction(m_fixed_delay_action);
  m_network_mode_group->addAction(m_host_input_authority_action);
  m_network_mode_group->addAction(m_golf_mode_action);
  m_fixed_delay_action->setChecked(true);

  m_game_digest_menu = m_menu_bar->addMenu(tr("Checksum"));
  m_game_digest_menu->addAction(tr("Current game"), this, [this] {
    Settings::Instance().GetNetPlayServer()->ComputeGameDigest(m_current_game_identifier);
  });
  m_game_digest_menu->addAction(tr("Other game..."), this, [this] {
    GameListDialog gld(m_game_list_model, this);

    if (gld.exec() != QDialog::Accepted)
      return;
    Settings::Instance().GetNetPlayServer()->ComputeGameDigest(
        gld.GetSelectedGame().GetSyncIdentifier());
  });
  m_game_digest_menu->addAction(tr("SD Card"), this, [] {
    Settings::Instance().GetNetPlayServer()->ComputeGameDigest(
        NetPlay::NetPlayClient::GetSDCardIdentifier());
  });

  m_other_menu = m_menu_bar->addMenu(tr("Other"));
  m_record_input_action = m_other_menu->addAction(tr("Record Inputs"));
  m_record_input_action->setCheckable(true);
  m_golf_mode_overlay_action = m_other_menu->addAction(tr("Show Golf Mode Overlay"));
  m_golf_mode_overlay_action->setCheckable(true);
  m_hide_remote_gbas_action = m_other_menu->addAction(tr("Hide Remote GBAs"));
  m_hide_remote_gbas_action->setCheckable(true);

  m_game_button->setDefault(false);
  m_game_button->setAutoDefault(false);

  m_savedata_load_only_action->setChecked(true);
  m_sync_codes_action->setChecked(true);

  m_main_layout->setMenuBar(m_menu_bar);

  m_main_layout->addWidget(m_game_button, 0, 0, 1, -1);
  m_main_layout->addWidget(m_splitter, 1, 0, 1, -1);

  m_splitter->addWidget(m_chat_box);
  m_splitter->addWidget(m_players_box);

  auto* options_widget = new QGridLayout;

  options_widget->addWidget(m_start_button, 0, 0, Qt::AlignVCenter);
  options_widget->addWidget(m_buffer_label, 0, 1, Qt::AlignVCenter);
  options_widget->addWidget(m_buffer_size_box, 0, 2, Qt::AlignVCenter);
  options_widget->addWidget(m_auto_buffer_box, 0, 3, Qt::AlignVCenter);
  options_widget->addWidget(m_quit_button, 0, 4, Qt::AlignVCenter | Qt::AlignRight);
  options_widget->setColumnStretch(4, 1000);

  m_main_layout->addLayout(options_widget, 2, 0, 1, -1, Qt::AlignRight);
  m_main_layout->setRowStretch(1, 1000);

  setLayout(m_main_layout);
}

void NetPlayDialog::CreateChatLayout()
{
  m_chat_box = new QGroupBox(tr("Chat"));
  m_chat_edit = new QTextBrowser;
  m_chat_type_edit = new QLineEdit;
  m_chat_send_button = new QPushButton(tr("Send"));

  // This button will get re-enabled when something gets entered into the chat box
  m_chat_send_button->setEnabled(false);
  m_chat_send_button->setDefault(false);
  m_chat_send_button->setAutoDefault(false);

  m_chat_edit->setReadOnly(true);

  auto* layout = new QGridLayout;

  // XD Netplay: a joiner can hand their own team to the host, which writes it
  // into the save it syncs at start. The host has the same button for its own
  // team, written straight into its GBA port 2 save (OnSubmitHostTeam). The
  // tooltip differs per role, so show() sets it.
  m_submit_team_button = new QPushButton(tr("Submit Team..."));
  m_submit_team_button->setDefault(false);
  m_submit_team_button->setAutoDefault(false);
  m_submit_team_button->hide();
  // A seated joiner's Ready: the host's Start waits for every one, once per battle.
  m_ready_button = new QPushButton(tr("Ready"));
  m_ready_button->setDefault(false);
  m_ready_button->setAutoDefault(false);
  m_ready_button->setToolTip(tr("Tell the host you are ready. Start waits for every player's "
                                "Ready, and asks again before each battle."));
  m_ready_button->hide();

  // XD Netplay, host side: battle music and location without a trip back to
  // the launcher. Same config keys as the launcher's Battle Style group.
  // Shown only while hosting.
  m_style_button = new QPushButton(tr("Music && Location..."));
  m_style_button->setToolTip(tr("Change the battle music and the battle location.\n"
                                "Works while XD is running too. Applies from the next battle."));
  m_style_button->setDefault(false);
  m_style_button->setAutoDefault(false);
  m_style_button->hide();

  // XD Netplay, host side: the room's battle format, picked from a short list
  // (OnChangeFormat). UpdateGUI shows it to the host of an XD room.
  m_format_button = new QPushButton(tr("Change Format..."));
  m_format_button->setToolTip(tr("Change the room's battle format. Applies at the next Start."));
  m_format_button->setDefault(false);
  m_format_button->setAutoDefault(false);
  m_format_button->hide();

  // XD Netplay: the room's format, for everyone in an XD room once the server
  // has said it (late joiners too). UpdateGUI fills and shows it.
  m_format_label = new QLabel;
  m_format_label->hide();

  // XD Netplay, joiner side: sit out as a spectator. The server seats the next
  // player in line as the opponent, and the Role column shows who that is.
  // UpdateGUI shows it to joiners in an XD room.
  m_watch_box = new QCheckBox(tr("Watch only"));
  m_watch_box->setToolTip(WatchOnlyToolTip(false, false));
  m_watch_box->hide();

  // XD Netplay, host side: the joiner sets its in-game name in the Submit Team
  // sheet; the host sets its own here (written into the GBA port 2 save the
  // room syncs). Shown only while hosting.
  m_host_name_edit = new QLineEdit;
  m_host_name_edit->setPlaceholderText(tr("Your trainer name (what other players see)"));
  m_host_name_edit->setMaxLength(7);
  m_host_name_edit->setToolTip(tr("Up to 7 characters. Other players see this name in battle."));
  m_host_name_edit->hide();
  m_host_name_button = new QPushButton(tr("Set Name"));
  m_host_name_button->setDefault(false);
  m_host_name_button->setAutoDefault(false);
  m_host_name_button->hide();

  layout->addWidget(m_chat_edit, 0, 0, 1, -1);
  layout->addWidget(m_chat_type_edit, 1, 0);
  layout->addWidget(m_chat_send_button, 1, 1);
  // One row for both buttons. A hidden widget takes no room in a box layout,
  // so a joiner (no Music & Location button) gets [Submit Team...][Watch only].
  auto* team_row = new QHBoxLayout;
  team_row->addWidget(m_ready_button, 1);
  team_row->addWidget(m_submit_team_button, 1);
  team_row->addWidget(m_style_button, 1);
  team_row->addWidget(m_format_button, 1);
  team_row->addWidget(m_watch_box);
  team_row->addWidget(m_format_label);
  layout->addLayout(team_row, 2, 0, 1, -1);
  layout->addWidget(m_host_name_edit, 3, 0);
  layout->addWidget(m_host_name_button, 3, 1);

  m_chat_box->setLayout(layout);
}

void NetPlayDialog::CreatePlayersLayout()
{
  m_players_box = new QGroupBox(tr("Players"));
  m_room_box = new QComboBox;
  m_hostcode_label = new ClickBlurLabel;
  m_hostcode_action_button = new QPushButton(tr("Copy"));
  m_players_list = new QTableWidget;
  m_kick_button = new QPushButton(tr("Kick Player"));
  m_assign_ports_button = new QPushButton(tr("Assign Controller Ports"));

  m_players_list->setTabKeyNavigation(false);
  m_players_list->setColumnCount(5);
  m_players_list->verticalHeader()->hide();
  m_players_list->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_players_list->horizontalHeader()->setStretchLastSection(true);
  m_players_list->horizontalHeader()->setHighlightSections(false);

  for (int i = 0; i < 4; i++)
    m_players_list->horizontalHeader()->setSectionResizeMode(i, QHeaderView::ResizeToContents);

  auto* layout = new QGridLayout;

  layout->addWidget(m_room_box, 0, 0);
  layout->addWidget(m_hostcode_label, 0, 1);
  layout->addWidget(m_hostcode_action_button, 0, 2);
  layout->addWidget(m_players_list, 1, 0, 1, -1);
  layout->addWidget(m_kick_button, 2, 0, 1, -1);
  layout->addWidget(m_assign_ports_button, 3, 0, 1, -1);

  m_players_box->setLayout(layout);
}

void NetPlayDialog::ConnectWidgets()
{
  // Players
  connect(m_room_box, &QComboBox::currentIndexChanged, this, &NetPlayDialog::UpdateGUI);
  connect(m_hostcode_action_button, &QPushButton::clicked, [this] {
    if (m_is_copy_button_retry)
      Common::g_TraversalClient->ReconnectToServer();
    else
      QApplication::clipboard()->setText(m_hostcode_label->text());
  });
  connect(m_players_list, &QTableWidget::itemSelectionChanged, [this] {
    const int row = m_players_list->currentRow();
    m_kick_button->setEnabled(row > 0 &&
                              !m_players_list->currentItem()->data(Qt::UserRole).isNull());
  });
  connect(m_kick_button, &QPushButton::clicked, [this] {
    const auto id = m_players_list->currentItem()->data(Qt::UserRole).toInt();
    Settings::Instance().GetNetPlayServer()->KickPlayer(id);
  });
  connect(m_assign_ports_button, &QPushButton::clicked, [this] {
    m_pad_mapping->exec();

    Settings::Instance().GetNetPlayServer()->SetPadMapping(m_pad_mapping->GetGCPadArray());
    Settings::Instance().GetNetPlayServer()->SetGBAConfig(m_pad_mapping->GetGBAArray(), true);
    Settings::Instance().GetNetPlayServer()->SetWiimoteMapping(m_pad_mapping->GetWiimoteArray());
  });

  // Chat
  connect(m_chat_send_button, &QPushButton::clicked, this, &NetPlayDialog::OnChat);
  connect(m_chat_type_edit, &QLineEdit::returnPressed, this, &NetPlayDialog::OnChat);
  connect(m_submit_team_button, &QPushButton::clicked, this, &NetPlayDialog::OnSubmitTeam);
  connect(m_ready_button, &QPushButton::clicked, this, [] {
    if (const auto client = Settings::Instance().GetNetPlayClient())
      client->SendXdReady();
  });
  connect(m_style_button, &QPushButton::clicked, this, &NetPlayDialog::OnStyleSettings);
  connect(m_format_button, &QPushButton::clicked, this, &NetPlayDialog::OnChangeFormat);
  connect(m_watch_box, &QCheckBox::toggled, this, [](bool checked) {
    if (const auto client = Settings::Instance().GetNetPlayClient())
      client->SendXdWatch(checked);
  });
  connect(m_host_name_button, &QPushButton::clicked, this, &NetPlayDialog::OnSetHostName);
  connect(m_host_name_edit, &QLineEdit::returnPressed, this, &NetPlayDialog::OnSetHostName);
  connect(m_chat_type_edit, &QLineEdit::textChanged, this,
          [this] { m_chat_send_button->setEnabled(!m_chat_type_edit->text().isEmpty()); });

  // Other
  connect(m_buffer_size_box, &QSpinBox::valueChanged, [this](int value) {
    if (value == m_buffer_size)
      return;

    const auto client = Settings::Instance().GetNetPlayClient();
    const auto server = Settings::Instance().GetNetPlayServer();
    if (server && !m_host_input_authority)
    {
      // A hand-typed value always wins over the automatic sizer, which would
      // otherwise overwrite it within a few seconds. Untick the box first so
      // the host can SEE why auto stopped -- SetPadBufferSizeManual would turn
      // it off silently otherwise.
      if (m_auto_buffer_box->isChecked())
        m_auto_buffer_box->setChecked(false);
      server->SetPadBufferSizeManual(value);
    }
    else
    {
      client->AdjustPadBufferSize(value);
    }
  });

  connect(m_auto_buffer_box, &QCheckBox::toggled, this, [this](bool checked) {
    if (const auto server = Settings::Instance().GetNetPlayServer())
      server->SetAutoPadBufferEnabled(checked);
  });

  const auto hia_function = [this](bool enable) {
    if (m_host_input_authority != enable)
    {
      const auto server = Settings::Instance().GetNetPlayServer();
      if (server)
        server->SetHostInputAuthority(enable);
    }
  };

  connect(m_host_input_authority_action, &QAction::toggled, this,
          [hia_function] { hia_function(true); });
  connect(m_golf_mode_action, &QAction::toggled, this, [hia_function] { hia_function(true); });
  connect(m_fixed_delay_action, &QAction::toggled, this, [hia_function] { hia_function(false); });

  connect(m_start_button, &QPushButton::clicked, this, &NetPlayDialog::OnStart);
  connect(m_quit_button, &QPushButton::clicked, this, &NetPlayDialog::reject);

  connect(m_game_button, &QPushButton::clicked, [this] {
    GameListDialog gld(m_game_list_model, this);
    if (gld.exec() == QDialog::Accepted)
    {
      Settings& settings = Settings::Instance();

      const UICommon::GameFile& game = gld.GetSelectedGame();
      const std::string netplay_name = m_game_list_model.GetNetPlayName(game);

      settings.GetNetPlayServer()->ChangeGame(game.GetSyncIdentifier(), netplay_name);
      Settings::GetQSettings().setValue(QStringLiteral("netplay/hostgame"),
                                        QString::fromStdString(netplay_name));
    }
  });

  connect(&Settings::Instance(), &Settings::EmulationStateChanged, this, [this](Core::State state) {
    if (isVisible())
    {
      GameStatusChanged(state != Core::State::Uninitialized);
      // A core announces Starting first and Uninitialized last, even when its boot fails, and
      // events arrive here in the order they were posted. So a Stopping or Uninitialized seen
      // before this game's Starting belongs to the previous game's core, still closing after
      // Start was pressed; stopping on it would end the new game for every player.
      if (state != Core::State::Uninitialized && state != Core::State::Stopping)
        m_game_core_seen = true;
      if ((state == Core::State::Uninitialized || state == Core::State::Stopping) &&
          !m_got_stop_request && m_game_core_seen)
      {
        Settings::Instance().GetNetPlayClient()->RequestStopGame();
      }
      if (state == Core::State::Uninitialized)
        DisplayMessage(tr("Stopped game"), "red");
    }
  });

  // SaveSettings() - Save Hosting-Dialog Settings

  connect(m_buffer_size_box, &QSpinBox::valueChanged, this, &NetPlayDialog::SaveSettings);
  connect(m_auto_buffer_box, &QCheckBox::toggled, this, &NetPlayDialog::SaveSettings);
  connect(m_savedata_none_action, &QAction::toggled, this, &NetPlayDialog::SaveSettings);
  connect(m_savedata_load_only_action, &QAction::toggled, this, &NetPlayDialog::SaveSettings);
  connect(m_savedata_load_and_write_action, &QAction::toggled, this, &NetPlayDialog::SaveSettings);
  connect(m_savedata_all_wii_saves_action, &QAction::toggled, this, &NetPlayDialog::SaveSettings);
  connect(m_sync_codes_action, &QAction::toggled, this, &NetPlayDialog::SaveSettings);
  connect(m_record_input_action, &QAction::toggled, this, &NetPlayDialog::SaveSettings);
  connect(m_strict_settings_sync_action, &QAction::toggled, this, &NetPlayDialog::SaveSettings);
  connect(m_host_input_authority_action, &QAction::toggled, this, &NetPlayDialog::SaveSettings);
  connect(m_golf_mode_action, &QAction::toggled, this, &NetPlayDialog::SaveSettings);
  connect(m_golf_mode_overlay_action, &QAction::toggled, this, &NetPlayDialog::SaveSettings);
  connect(m_fixed_delay_action, &QAction::toggled, this, &NetPlayDialog::SaveSettings);
  connect(m_hide_remote_gbas_action, &QAction::toggled, this, &NetPlayDialog::SaveSettings);
}

void NetPlayDialog::SendMessage(const std::string& msg)
{
  Settings::Instance().GetNetPlayClient()->SendChatMessage(msg);

  DisplayMessage(
      QStringLiteral("%1: %2").arg(QString::fromStdString(m_nickname), QString::fromStdString(msg)),
      "");
}

void NetPlayDialog::OnChat()
{
  QueueOnObject(this, [this] {
    const auto msg = m_chat_type_edit->text().toStdString();

    if (msg.empty())
      return;

    m_chat_type_edit->clear();

    SendMessage(msg);
  });
}

void NetPlayDialog::OnIndexAdded(bool success, const std::string error)
{
  DisplayMessage(success ? tr("Successfully added to the NetPlay index") :
                           tr("Failed to add this session to the NetPlay index: %1")
                               .arg(QString::fromStdString(error)),
                 success ? "green" : "red");
}

void NetPlayDialog::OnIndexRefreshFailed(const std::string error)
{
  DisplayMessage(QString::fromStdString(error), "red");
}

void NetPlayDialog::OnStart()
{
  if (!Settings::Instance().GetNetPlayClient()->DoAllPlayersHaveGame())
  {
    if (ModalMessageBox::question(
            this, tr("Warning"),
            tr("Not all players have the game. Do you really want to start?")) == QMessageBox::No)
      return;
  }

  if (m_strict_settings_sync_action->isChecked() && Config::Get(Config::GFX_EFB_SCALE) == 0)
  {
    ModalMessageBox::critical(
        this, tr("Error"),
        tr("Auto internal resolution is not allowed in strict sync mode, as it depends on window "
           "size.\n\nPlease select a specific internal resolution."));
    return;
  }

  const auto game = FindGameFile(m_current_game_identifier);
  if (!game)
  {
    PanicAlertFmtT("Selected game doesn't exist in game list!");
    return;
  }

  // When hosting Pokemon XD, force the fixed two-player GBA layout (host pad +
  // host GBA + opponent's GBA) and the session settings the link needs before
  // the start request. Non-XD sessions are completely untouched.
  if (const auto server = Settings::Instance().GetNetPlayServer();
      server && XDNetplay::IsXdGameId(game->GetGameID()))
  {
    // Picks the opponent and keeps TeamData and new joins out until
    // RequestStartGame has returned, so the saves it reads are the ones the
    // pad map was built for.
    NetPlay::NetPlayServer::XdStartFreeze freeze(*server);
    const NetPlay::XdStartClaim& claim = freeze.Claim();
    if (claim.starting)
    {
      DisplayMessage(tr("A battle is starting. Try again after it ends."), "red");
      return;
    }
    // A 1v1 room whose host watches: two joiners on GBA 1 and GBA 2, staged teams, boot copies
    // (UICommon/XDNetplay/MultiStart.h); the host keeps XD's menus.
    if (claim.host_watching)
    {
      const XDNetplay::MultiStartOutcome outcome = XDNetplay::PrepareWatchStart(*server, claim);
      for (const auto& [pid, note] : outcome.notes)
        server->SendXdNote(pid, note);
      if (!outcome.refusal.empty())
      {
        DisplayMessage(QString::fromStdString(outcome.refusal), "red");
        return;
      }
      if (server->RequestStartGame())
        SetOptionsEnabled(false);
      else
        XDNetplay::AbortMultiStart();
      return;
    }
    // A Multi room: four seats, staged teams, boot copies (UICommon/XDNetplay/MultiStart.h). The
    // claim already cleared anything a 1v1 start sets.
    if (claim.multi)
    {
      const XDNetplay::MultiStartOutcome outcome = XDNetplay::PrepareMultiStart(*server, claim);
      for (const auto& [pid, note] : outcome.notes)
        server->SendXdNote(pid, note);
      if (!outcome.refusal.empty())
      {
        DisplayMessage(QString::fromStdString(outcome.refusal), "red");
        return;
      }
      server->SendChatMessage(XDNetplay::MultiStartChatLine());
      if (server->RequestStartGame())
        SetOptionsEnabled(false);
      else
        XDNetplay::AbortMultiStart();
      return;
    }
    if (claim.opponent == 0)
    {
      DisplayMessage(tr("Can't start: no opponent yet."), "red");
      return;
    }
    if (claim.slot_busy)
    {
      DisplayMessage(tr("Can't start: the last battle is still closing."), "red");
      return;
    }
    // The previous game's GBA cores write their saves back as they shut down, which can land
    // after this Start has read and sent them: wait until emulation is fully down.
    if (!Core::IsUninitialized(Core::System::GetInstance()))
    {
      DisplayMessage(tr("Can't start: the last battle is still closing."), "red");
      return;
    }
    // Hardcore mode filters this machine's Action Replay codes, not the synced copy the other
    // player runs, so the two would play different rules.
    if (AchievementManager::GetInstance().IsHardcoreModeActive())
    {
      DisplayMessage(tr("Can't start: RetroAchievements hardcore mode is on."), "red");
      return;
    }
    // The room's format is what every player was shown. The non-modal
    // launcher can write the key while a room is open, so put it back before
    // PrepareForStart reads it.
    const int room_format = server->GetXdRoomFormat();
    if (Config::Get(Config::MAIN_XD_FORMAT) != room_format)
      Config::SetBaseOrCurrent(Config::MAIN_XD_FORMAT, room_format);
    // The format's legality gate. The freeze keeps TeamData out, so the slot
    // judged here is the one the start sends. Free/OU: one int compare.
    if (const std::string not_ready = server->XdNotReadyRefusal(); !not_ready.empty())
    {
      DisplayMessage(QString::fromStdString(not_ready), "red");
      return;
    }
    std::string guest_note;
    const std::string refusal = XDNetplay::StartFormatRefusal(
        room_format, XDNetplay::CheckRoomTeams(room_format, /*judge_slot=*/true),
        claim.slot_is_guest, claim.slot_owner_name, &guest_note);
    if (!refusal.empty())
    {
      if (!guest_note.empty())
        server->SendXdNote(claim.opponent, guest_note);
      DisplayMessage(QString::fromStdString(refusal), "red");
      return;
    }
    XDNetplay::ApplyStartForcing(server.get(), claim.opponent);
    if (server->RequestStartGame())
      SetOptionsEnabled(false);
    return;
  }

  if (Settings::Instance().GetNetPlayServer()->RequestStartGame())
    SetOptionsEnabled(false);
}

QString NetPlayDialog::WatchOnlyToolTip(bool multi, bool host_watching)
{
  if (multi)
  {
    return tr("Watch without playing. The next player in line takes your seat.\nA change made "
              "in a game applies after the host stops it.");
  }
  if (host_watching)
  {
    return tr("Watch without playing. The next player in line takes your seat.\nA change made "
              "during a battle applies to the next one.");
  }
  return tr("Watch without playing. The next player in line becomes the opponent.\nA change made "
            "during a battle applies to the next one.");
}

// Item data of a sample team in the saved-teams list: its name.
static constexpr int SAMPLE_TEAM_ROLE = Qt::UserRole + 1;

// The format whose sample teams the room's team pickers list: the room's own, which for a
// joiner is the host's pick and not the local setting. The local one until the room's is known.
static int SampleTeamsRoomFormat()
{
  int format = Config::Get(Config::MAIN_XD_FORMAT);
  if (const auto server = Settings::Instance().GetNetPlayServer())
    format = server->GetXdRoomFormat();
  else if (const auto client = Settings::Instance().GetNetPlayClient())
    format = client->GetXdRoomFormat().value_or(format);
  return XDNetplay::SampleTeamsFormat(format);
}

QHBoxLayout* NetPlayDialog::MakeSavedTeamsRow(QDialog* dialog, QPlainTextEdit* team_edit)
{
  auto* row = new QHBoxLayout;
  auto* combo = new QComboBox(dialog);
  combo->setToolTip(
      tr("Your saved teams, then the format's sample teams. Picking one only fills the box."));
  auto* save_button = new QPushButton(tr("Save Team As..."), dialog);
  save_button->setAutoDefault(false);
  save_button->setToolTip(tr("Keep the team in the box on this device, under a name."));
  auto* delete_button = new QPushButton(tr("Delete Saved Team"), dialog);
  delete_button->setAutoDefault(false);
  const auto refill = [combo, delete_button](const QString& select) {
    const QSignalBlocker blocker(combo);
    combo->clear();
    combo->addItem(tr("Saved teams..."), QString());
    for (const std::string& name : XDNetplay::ListSavedTeams())
      combo->addItem(QString::fromStdString(name), QString::fromStdString(name));
    // The sample teams of the room's format follow under their own line. They carry no name
    // as data, so nothing here can replace or delete them.
    const std::vector<XDNetplay::SampleTeam>& samples =
        XDNetplay::GetSampleTeams(SampleTeamsRoomFormat());
    if (!samples.empty())
      combo->insertSeparator(combo->count());
    for (const XDNetplay::SampleTeam& team : samples)
    {
      combo->addItem(
          tr("%1 (sample, by %2)")
              .arg(QString::fromStdString(team.name), QString::fromStdString(team.author)));
      combo->setItemData(combo->count() - 1, QString::fromStdString(team.name), SAMPLE_TEAM_ROLE);
    }
    const int index = select.isEmpty() ? 0 : combo->findData(select);
    combo->setCurrentIndex(index > 0 ? index : 0);
    delete_button->setEnabled(!combo->currentData().toString().isEmpty());
  };
  refill(QString());
  // The host can change the format while this is open. The sample teams then follow; the box
  // keeps its text.
  auto* const format_timer = new QTimer(dialog);
  format_timer->setInterval(1000);
  connect(format_timer, &QTimer::timeout, dialog,
          [combo, refill, shown = SampleTeamsRoomFormat()]() mutable {
            const int format = SampleTeamsRoomFormat();
            if (format == shown || combo->view()->isVisible())
              return;
            shown = format;
            refill(combo->currentData().toString());
          });
  format_timer->start();
  connect(combo, &QComboBox::activated, dialog, [combo, team_edit, delete_button](int index) {
    delete_button->setEnabled(!combo->itemData(index).toString().isEmpty());
    if (index <= 0)
      return;
    if (const XDNetplay::SampleTeam* const sample = XDNetplay::FindSampleTeam(
            combo->itemData(index, SAMPLE_TEAM_ROLE).toString().toStdString()))
    {
      team_edit->setPlainText(QString::fromStdString(sample->text));
      return;
    }
    if (const auto text = XDNetplay::LoadSavedTeam(combo->itemData(index).toString().toStdString()))
      team_edit->setPlainText(QString::fromStdString(*text));
  });
  connect(save_button, &QPushButton::clicked, dialog, [dialog, combo, team_edit, refill] {
    const QString text = team_edit->toPlainText().trimmed();
    if (text.isEmpty())
    {
      ModalMessageBox::information(dialog, tr("Save Team"), tr("Paste a team first."));
      return;
    }
    bool ok = false;
    const QString name =
        QInputDialog::getText(dialog, tr("Save Team"), tr("Name:"), QLineEdit::Normal,
                              combo->currentIndex() > 0 ? combo->currentData().toString() :
                                                          QString(),
                              &ok)
            .trimmed();
    if (!ok || name.isEmpty())
      return;
    const std::string stored = XDNetplay::SaveTeamText(name.toStdString(), text.toStdString());
    if (stored.empty())
    {
      ModalMessageBox::warning(dialog, tr("Save Team"), tr("Could not save that team."));
      return;
    }
    refill(QString::fromStdString(stored));
  });
  connect(delete_button, &QPushButton::clicked, dialog, [dialog, combo, refill] {
    const QString name = combo->currentData().toString();
    if (name.isEmpty())
      return;
    if (ModalMessageBox::question(dialog, tr("Delete Saved Team"),
                                  tr("Delete the saved team \"%1\"?").arg(name)) !=
        QMessageBox::Yes)
    {
      return;
    }
    XDNetplay::DeleteSavedTeam(name.toStdString());
    refill(QString());
  });
  row->addWidget(combo, 1);
  row->addWidget(save_button);
  row->addWidget(delete_button);
  return row;
}

QString NetPlayDialog::JoinerSubmitTeamToolTip()
{
  return tr("Send your own Showdown team to the host, so you play your own Pokémon.\n"
            "Applies to the next battle the host starts.");
}

void NetPlayDialog::reject()
{
  if (ModalMessageBox::question(this, tr("Confirmation"),
                                tr("Are you sure you want to quit NetPlay?")) == QMessageBox::Yes)
  {
    QDialog::reject();
  }
}

void NetPlayDialog::show(std::string nickname, bool use_traversal)
{
  // The room is open from here (host and joiner alike; the one call site is
  // MainWindow's room creation): mark the netplay session active so boundary
  // heals (launcher showEvent, team editor open) know the guest-team stashes
  // and the disposable-save swap now belong to a LIVE room. OnRoomClosed's
  // EndSession is the matching clear.
  XDNetplay::BattleCustomizer::BeginSession();
  // No bot in a room, whichever window opened it.
  XDNetplay::PracticeBattle::Cancel();

  m_nickname = std::move(nickname);
  m_use_traversal = use_traversal;
  m_buffer_size = 0;
  m_old_player_count = 0;

  m_room_box->clear();
  m_chat_edit->clear();
  m_chat_type_edit->clear();

  const bool is_hosting = Settings::Instance().GetNetPlayServer() != nullptr;

  if (is_hosting)
  {
    if (use_traversal)
      m_room_box->addItem(tr("Room ID"));
    m_room_box->addItem(tr("External"));

    for (const auto& iface : Settings::Instance().GetNetPlayServer()->GetInterfaceSet())
    {
      const auto interface = QString::fromStdString(iface);
      m_room_box->addItem(iface == "!local!" ? tr("Local") : interface, interface);
    }
  }

  m_data_menu->menuAction()->setVisible(is_hosting);
  m_network_menu->menuAction()->setVisible(is_hosting);
  m_game_digest_menu->menuAction()->setVisible(is_hosting);
#ifdef HAS_LIBMGBA
  m_hide_remote_gbas_action->setVisible(is_hosting);
#else
  m_hide_remote_gbas_action->setVisible(false);
#endif
  // Both roles submit a team: a joiner sends it to the host, the host writes
  // its own into its GBA port 2 save. Music and location are host picks. This
  // dialog is reused across rooms, so put back the enabled state a previous
  // hosted game may have left off; SetOptionsEnabled below only manages these
  // two for a host.
  m_submit_team_button->setHidden(false);
  m_submit_team_button->setEnabled(true);
  m_submit_team_button->setToolTip(
      is_hosting ? tr("Set your own team from a Showdown paste. Written to your GBA port 2 save "
                      "for the next battle you start.") :
                   JoinerSubmitTeamToolTip());
  // Every connection starts out playing on the server, so the box does too.
  // UpdateGUI shows it to a joiner once the room's game is known to be XD.
  {
    const QSignalBlocker blocker(m_watch_box);
    m_watch_box->setChecked(false);
  }
  m_watch_box->hide();
  m_style_button->setHidden(!is_hosting);
  m_style_button->setEnabled(true);
  // UpdateGUI shows these once the room's game is known to be XD.
  m_format_button->hide();
  m_format_button->setEnabled(true);
  m_format_label->hide();
  m_host_name_edit->setHidden(!is_hosting);
  m_host_name_button->setHidden(!is_hosting);
  if (is_hosting)
    m_host_name_edit->setText(QString::fromStdString(XDNetplay::HostTrainerName()));
  m_start_button->setHidden(!is_hosting);
  // Only the host owns the session buffer, so only the host gets the Auto box.
  // OnHostInputAuthorityChanged refines this once the mode is known.
  m_auto_buffer_box->setHidden(!is_hosting);
  m_kick_button->setHidden(!is_hosting);
  m_assign_ports_button->setHidden(!is_hosting);
  m_room_box->setHidden(!is_hosting);
  m_hostcode_label->setHidden(!is_hosting);
  m_hostcode_action_button->setHidden(!is_hosting);
  m_game_button->setEnabled(is_hosting);
  m_kick_button->setEnabled(false);

  SetOptionsEnabled(true);

  QDialog::show();
  UpdateGUI();
}

void NetPlayDialog::ResetExternalIP()
{
  m_external_ip_address =
      Common::Lazy<std::string>([]() -> std::string { return NetPlay::GetExternalIPAddress(); });
}

void NetPlayDialog::UpdateDiscordPresence()
{
#ifdef USE_DISCORD_PRESENCE
  // both m_current_game and m_player_count need to be set for the status to be displayed correctly
  if (m_player_count == 0 || m_current_game_name.empty())
    return;

  const auto use_default = [this] {
    Discord::UpdateDiscordPresence(m_player_count, Discord::SecretType::Empty, "",
                                   m_current_game_name);
  };

  if (Core::IsRunning(Core::System::GetInstance()))
    return use_default();

  if (IsHosting())
  {
    if (Common::g_TraversalClient)
    {
      const auto host_id = Common::g_TraversalClient->GetHostID();
      if (host_id[0] == '\0')
        return use_default();

      Discord::UpdateDiscordPresence(m_player_count, Discord::SecretType::RoomID,
                                     std::string(host_id.begin(), host_id.end()),
                                     m_current_game_name);
    }
    else
    {
      if (m_external_ip_address->empty())
        return use_default();
      const int port = Settings::Instance().GetNetPlayServer()->GetPort();

      Discord::UpdateDiscordPresence(
          m_player_count, Discord::SecretType::IPAddress,
          Discord::CreateSecretFromIPAddress(*m_external_ip_address, port), m_current_game_name);
    }
  }
  else
  {
    use_default();
  }
#endif
}

void NetPlayDialog::UpdateGUI()
{
  const auto client = Settings::Instance().GetNetPlayClient();
  const auto server = Settings::Instance().GetNetPlayServer();
  if (!client)
    return;

  // Update Player List
  const auto players = client->GetPlayers();

  if (static_cast<int>(players.size()) != m_player_count && m_player_count != 0)
    QApplication::alert(this);

  m_player_count = static_cast<int>(players.size());

  const int selection_pid = m_players_list->currentItem() ?
                                m_players_list->currentItem()->data(Qt::UserRole).toInt() :
                                -1;

  // XD rooms show each player's part in the next battle where the port mapping
  // was; the mapping stays in the cell tooltip.
  const bool is_xd = XDNetplay::IsXdGameId(m_current_game_identifier.game_id);
  const bool host_watching = client->IsXdHostWatching();

  m_players_list->clear();
  m_players_list->setHorizontalHeaderLabels({tr("Player"), tr("Game Status"), tr("Ping"),
                                             is_xd ? tr("Role") : tr("Mapping"), tr("Revision")});
  m_players_list->setRowCount(m_player_count);

  static const std::map<NetPlay::SyncIdentifierComparison, std::pair<QString, QString>>
      player_status{
          {NetPlay::SyncIdentifierComparison::SameGame, {tr("OK"), tr("OK")}},
          {NetPlay::SyncIdentifierComparison::DifferentHash,
           {tr("Wrong hash"),
            tr("Game file has a different hash; right-click it, select Properties, switch to the "
               "Verify tab, and select Verify Integrity to check the hash")}},
          {NetPlay::SyncIdentifierComparison::DifferentDiscNumber,
           {tr("Wrong disc number"), tr("Game has a different disc number")}},
          {NetPlay::SyncIdentifierComparison::DifferentRevision,
           {tr("Wrong revision"), tr("Game has a different revision")}},
          {NetPlay::SyncIdentifierComparison::DifferentRegion,
           {tr("Wrong region"), tr("Game region does not match")}},
          {NetPlay::SyncIdentifierComparison::DifferentGame,
           {tr("Not found"), tr("No matching game was found")}},
      };

  for (int i = 0; i < m_player_count; i++)
  {
    const auto* p = players[i];

    auto* name_item = new QTableWidgetItem(QString::fromStdString(p->name));
    name_item->setToolTip(name_item->text());
    const auto it = player_status.find(p->game_status);
    const auto& status_info = it != player_status.end() ?
                                  it->second :
                                  std::make_pair(QStringLiteral("?"), QStringLiteral("?"));
    auto* status_item = new QTableWidgetItem(status_info.first);
    status_item->setToolTip(status_info.second);
    auto* ping_item = new QTableWidgetItem(QStringLiteral("%1 ms").arg(p->ping));
    ping_item->setToolTip(ping_item->text());
    const QString mapping = QString::fromStdString(NetPlay::GetPlayerMappingString(
        p->pid, client->GetPadMapping(), client->GetGBAConfig(), client->GetWiimoteMapping()));
    QString role;
    const NetPlay::XdSeatInfo seat = client->GetXdSeatInfo(p->pid);
    switch (seat.role)
    {
    case NetPlay::XdRole::Host:
      role = seat.watching  ? tr("Host, watching") :
             seat.seat != 0 ? tr("Seat %1").arg(seat.seat) :
                              tr("Host");
      break;
    case NetPlay::XdRole::Opponent:
      role = tr("Opponent");
      break;
    case NetPlay::XdRole::Seated:
      // A 1v1 room whose host watches seats GBA 1 (port 2) and GBA 2 (port 3).
      role = host_watching ? tr("GBA %1").arg(seat.seat - 1) : tr("Seat %1").arg(seat.seat);
      break;
    case NetPlay::XdRole::Waiting:
      role = tr("Waiting");
      break;
    case NetPlay::XdRole::Watching:
      role = tr("Watching");
      break;
    case NetPlay::XdRole::Unknown:
      break;
    }
    auto* mapping_item = new QTableWidgetItem(is_xd ? role : mapping);
    mapping_item->setToolTip(mapping);
    auto* revision_item = new QTableWidgetItem(QString::fromStdString(p->revision));
    revision_item->setToolTip(revision_item->text());

    for (auto* item : {name_item, status_item, ping_item, mapping_item, revision_item})
    {
      item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
      item->setData(Qt::UserRole, static_cast<int>(p->pid));
    }

    m_players_list->setItem(i, 0, name_item);
    m_players_list->setItem(i, 1, status_item);
    m_players_list->setItem(i, 2, ping_item);
    m_players_list->setItem(i, 3, mapping_item);
    m_players_list->setItem(i, 4, revision_item);

    if (p->pid == selection_pid)
      m_players_list->selectRow(i);
  }

  if (m_old_player_count != m_player_count)
  {
    UpdateDiscordPresence();
    m_old_player_count = m_player_count;
  }

  // The room's format, for everyone in an XD room once known. The host reads
  // the server's copy, which changes at once; its own client's copy follows a
  // loopback round trip later.
  const std::optional<int> room_format =
      server ? std::optional<int>(server->GetXdRoomFormat()) : client->GetXdRoomFormat();
  m_format_label->setVisible(is_xd && room_format.has_value());
  if (room_format)
  {
    m_format_label->setText(
        tr("Format: %1")
            .arg(QString::fromStdString(XDNetplay::FormatRules::FormatListLabel(*room_format))));
  }
  m_format_button->setVisible(server && is_xd);

  const bool multi_seats = client->IsXdMultiSeats();
  if (!server)
  {
    // Only the opponent (a seated player in Multi or a room the host watches) can submit a team;
    // the server refuses anyone else. Unknown (no seat broadcast yet) stays allowed, as before.
    m_watch_box->setVisible(is_xd);
    m_watch_box->setToolTip(WatchOnlyToolTip(multi_seats, host_watching));
    // Watch only means nothing outside XD, but the server would still leave this player out of
    // the index count and the lobby buffer. Unticking sends the change.
    if (!is_xd && m_watch_box->isChecked())
      m_watch_box->setChecked(false);
    const NetPlay::XdRole local_role = client->GetXdRole(client->GetLocalPlayerId());
    const bool may_submit = local_role == NetPlay::XdRole::Opponent ||
                            local_role == NetPlay::XdRole::Seated ||
                            local_role == NetPlay::XdRole::Unknown;
    m_submit_team_button->setEnabled(may_submit);
    m_ready_button->setVisible(is_xd && may_submit);
    m_submit_team_button->setToolTip(
        may_submit                    ? JoinerSubmitTeamToolTip() :
        multi_seats || host_watching ? tr("Only seated players can submit a team.") :
                                       tr("Only the opponent can submit a team."));
    return;
  }

  // The host's own Watch only (1v1 rooms): two joiners play GBA 1 and GBA 2 and the host keeps
  // XD's menus. A Multi room seats the host on Seat 1, so the box is hidden there and the server
  // drops the flag. The box follows the server's seat broadcast.
  {
    const bool host_can_watch = is_xd && !server->IsXdMultiRoom();
    m_watch_box->setVisible(host_can_watch);
    m_watch_box->setToolTip(
        tr("Watch instead of playing: the next two players in line play GBA 1 and GBA 2.\n"
           "You still start each battle and drive XD's menus."));
    const bool watching = client->GetXdSeatInfo(client->GetLocalPlayerId()).watching;
    // Watching means nothing outside XD, but the server would still leave the host out of the
    // index count. Repeats until the server's broadcast says it took (a duplicate is ignored).
    if (!is_xd && watching)
      client->SendXdWatch(false);
    if (m_watch_box->isChecked() != watching)
    {
      const QSignalBlocker blocker(m_watch_box);
      m_watch_box->setChecked(watching);
    }
    // While watching, the host's own team and model play no part.
    m_submit_team_button->setToolTip(
        watching ? tr("Not used while you watch: GBA 1 and GBA 2 play their own teams.") :
                   tr("Set your own team from a Showdown paste. Written to your GBA port 2 save "
                      "for the next battle you start."));
  }

  const bool is_local_ip_selected = m_room_box->currentIndex() > (m_use_traversal ? 1 : 0);
  if (is_local_ip_selected)
  {
    m_hostcode_label->setText(QString::fromStdString(
        server->GetInterfaceHost(m_room_box->currentData().toString().toStdString())));
    m_hostcode_action_button->setEnabled(true);
    m_hostcode_action_button->setText(tr("Copy"));
    m_is_copy_button_retry = false;
  }
  else if (m_use_traversal)
  {
    switch (Common::g_TraversalClient->GetState())
    {
    case Common::TraversalClient::State::Connecting:
      m_hostcode_label->setText(tr("Connecting"));
      m_hostcode_action_button->setEnabled(false);
      m_hostcode_action_button->setText(tr("..."));
      break;
    case Common::TraversalClient::State::Connected:
    {
      if (m_room_box->currentIndex() == 0)
      {
        // Display Room ID.
        const auto host_id = Common::g_TraversalClient->GetHostID();
        m_hostcode_label->setText(
            QString::fromStdString(std::string(host_id.begin(), host_id.end())));
      }
      else
      {
        // Externally mapped IP and port are known when using the traversal server.
        m_hostcode_label->setText(
            InetAddressToString(Common::g_TraversalClient->GetExternalAddress()));
      }

      m_hostcode_action_button->setEnabled(true);
      m_hostcode_action_button->setText(tr("Copy"));
      m_is_copy_button_retry = false;
      break;
    }
    case Common::TraversalClient::State::Failure:
      m_hostcode_label->setText(tr("Error"));
      m_hostcode_action_button->setText(tr("Retry"));
      m_hostcode_action_button->setEnabled(true);
      m_is_copy_button_retry = true;
      break;
    }
  }
  else
  {
    // Display External IP.
    if (!m_external_ip_address->empty())
    {
      const int port = Settings::Instance().GetNetPlayServer()->GetPort();
      m_hostcode_label->setText(QStringLiteral("%1:%2").arg(
          QString::fromStdString(*m_external_ip_address), QString::number(port)));
      m_hostcode_action_button->setEnabled(true);
    }
    else
    {
      m_hostcode_label->setText(tr("Unknown"));
      m_hostcode_action_button->setEnabled(false);
    }

    m_hostcode_action_button->setText(tr("Copy"));
    m_is_copy_button_retry = false;
  }
}

// NetPlayUI methods

void NetPlayDialog::BootGame(const std::string& filename,
                             std::unique_ptr<BootSessionData> boot_session_data)
{
  m_got_stop_request = false;
  m_game_core_seen = false;
  m_start_game_callback(filename, std::move(boot_session_data));
}

void NetPlayDialog::StopGame()
{
  if (m_got_stop_request)
    return;

  m_got_stop_request = true;
  emit Stop();
}

bool NetPlayDialog::IsHosting() const
{
  return Settings::Instance().GetNetPlayServer() != nullptr;
}

void NetPlayDialog::Update()
{
  QueueOnObject(this, &NetPlayDialog::UpdateGUI);
}

void NetPlayDialog::DisplayMessage(const QString& msg, const std::string& color, int duration)
{
  QueueOnObject(m_chat_edit, [this, color, msg] {
    m_chat_edit->append(QStringLiteral("<font color='%1'>%2</font>")
                            .arg(QString::fromStdString(color), msg.toHtmlEscaped()));
  });

  const QColor c(color.empty() ? QStringLiteral("white") : QString::fromStdString(color));

  if (Config::Get(Config::GFX_SHOW_NETPLAY_MESSAGES) &&
      Core::IsRunning(Core::System::GetInstance()))
  {
    g_netplay_chat_ui->AppendChat(msg.toStdString(),
                                  {static_cast<float>(c.redF()), static_cast<float>(c.greenF()),
                                   static_cast<float>(c.blueF())});
  }
}

void NetPlayDialog::AppendChat(const std::string& msg)
{
  DisplayMessage(QString::fromStdString(msg), "");
  QApplication::alert(this);
}

// The room chat only: DisplayMessage would also draw the line over the running game, and XD
// Netplay's in-battle notices must not appear on screen during the GBA link.
void NetPlayDialog::AppendChatQuiet(const std::string& msg)
{
  const QString text = QString::fromStdString(msg);
  QueueOnObject(m_chat_edit, [this, text] {
    m_chat_edit->append(QStringLiteral("<font color='%1'>%2</font>")
                            .arg(QStringLiteral("darkorange"), text.toHtmlEscaped()));
    QApplication::alert(this);
  });
}

NetPlay::XdTeamResult NetPlayDialog::OnTeamSubmission(const std::string& player,
                                                      const std::string& text,
                                                      const NetPlay::XdTeamTarget& target)
{
  // Host side, NETPLAY thread, under the server's seat mutex. The write must finish before we
  // return: the caller acks only afterwards, so the file is on disk before any Start can read it.
  // Touches no widgets: the caller relays the line into chat. Shared with Android
  // (UICommon/XDNetplay/MultiStart.h).
  return XDNetplay::HandleTeamSubmission(player, text, target);
}

bool NetPlayDialog::OnXdGuestSlotReset()
{
  // Host side, NETPLAY or GUI thread, under the server's seat lock: touches no
  // widgets and never waits on the GUI thread.
  return XDNetplay::ResetGuestSlot(2);
}

void NetPlayDialog::OnRoomClosed()
{
  // Restores the host's own team AND erases every remaining copy of the
  // opponent's party (.bak/.tmp beside the save, netplay's NetPlayTemp GBA
  // saves). May defer itself until emulation has fully stopped -- the mGBA
  // core rewrites the save at teardown, so anything done sooner is undone.
  XDNetplay::RestoreHostTeam(2);
  // Multi: every seat's staged team, and the boot copies now if no game runs (otherwise the purge
  // armed at Start takes them once the cores have stopped).
  XDNetplay::DropAllMultiStages();
  if (Core::IsUninitialized(Core::System::GetInstance()))
    XDNetplay::ScrubMultiBootSaves();
  // And retire the session's cosmetic battle-style state: drop the guest's
  // stashed model, strip the generated "$OrreLink Battle Style" block from the
  // local GXXE01.ini, and give the cheats flag back if the pre-start hook
  // forced it on for a cosmetics-only session.
  XDNetplay::BattleCustomizer::EndSession();
  // Finally, give a hosting machine its imported saves back: the session ran
  // on disposables (party + trainer identity only) that MainWindow::
  // NetPlayHost swapped in so the full imports never entered the synced save
  // path. MUST stay after RestoreHostTeam -- the ordering is what guarantees
  // the outer import restore runs after the inner .hostteam restore on the
  // same deferred-until-Uninitialized event (DisposableSave.h). Idempotent
  // and harmless on joiners and non-imported hosts.
  XDNetplay::DisposableSave::EndNetplaySession();
}

void NetPlayDialog::OnSetHostName()
{
  // Rewrites the GBA port 2 save, like the host's Submit Team.
  if (!HostWriteAllowed())
    return;

  std::string status;
  const bool ok =
      XDNetplay::RenameHostTrainer(m_host_name_edit->text().trimmed().toStdString(), &status);
  DisplayMessage(QString::fromStdString(status), ok ? "green" : "red");
  if (ok)
    m_host_name_edit->setText(QString::fromStdString(XDNetplay::HostTrainerName()));
}

void NetPlayDialog::OnSubmitTeam()
{
  // The host's button opens the host's own sheet: its team goes straight into
  // its GBA port 2 save, nothing travels over netplay.
  if (IsHosting())
  {
    OnSubmitHostTeam();
    return;
  }

  // Joiner side. A pokepast.es link is resolved HERE, on the submitting
  // client, so the host only ever parses plain text it was handed -- it never
  // fetches a URL a stranger chose.
  QDialog dialog(this);
  dialog.setWindowTitle(tr("Submit Team"));

  auto* dialog_layout = new QVBoxLayout(&dialog);
  dialog_layout->addWidget(new QLabel(
      tr("Paste a Showdown team export, or a pokepast.es link.\n"
         "The host writes it into the save you'll play with."),
      &dialog));

  // In-game name, pre-filled with the netplay nickname so the common case is
  // zero typing. Sanitized to what a Gen 3 save can actually hold (7
  // characters from its own charset) BEFORE it is shown, so what the field
  // says is what the opponent will see -- no silent surprise later.
  auto* name_layout = new QHBoxLayout;
  auto* name_edit = new QLineEdit(
      QString::fromStdString(XDNetplay::EmeraldSave::SanitizeTrainerName(
          Config::Get(Config::NETPLAY_NICKNAME))),
      &dialog);
  name_edit->setMaxLength(
      static_cast<int>(XDNetplay::EmeraldSave::TRAINER_NAME_LEN));
  name_edit->setPlaceholderText(tr("In-game name"));
  name_layout->addWidget(new QLabel(tr("In-game name (max 7):"), &dialog));
  name_layout->addWidget(name_edit, 1);
  dialog_layout->addLayout(name_layout);

  // Cosmetic trainer-model pick (battle style feature). It rides the same
  // payload as the team, as a "Model:" header line, and the HOST validates it
  // against its own copy of this table before assembling the synced AR block.
  // "No preference" sends no header at all -- the host's "Guest model"
  // fallback dropdown then decides. Every model is field-proven in battle, so
  // no tier presentation here; the one caveat a pick can carry is having no
  // pre-rendered bust, said in the label as "(no portrait)" and explained by
  // the caption under the combo.
  auto* model_layout = new QHBoxLayout;
  auto* model_combo = new QComboBox(&dialog);
  model_combo->setToolTip(tr("How you appear in battle. Your pick here overrides the host's "
                             "Guest model choice."));
  model_combo->addItem(tr("No preference"), 0);
  for (const XDNetplay::BattleCustomizer::StyleOption& option :
       XDNetplay::BattleCustomizer::ModelTable())
  {
    const QString name = QString::fromUtf8(option.name);
    model_combo->addItem(XDNetplay::BattleCustomizer::ModelHasPortrait(option.id) ?
                             name :
                             tr("%1 (no portrait)").arg(name),
                         option.id);
  }
  model_layout->addWidget(new QLabel(tr("Trainer model:"), &dialog));
  model_layout->addWidget(model_combo, 1);
  dialog_layout->addLayout(model_layout);
  auto* face_preview = XDNetplay::StyleCombo::MakeFacePreview();
  XDNetplay::StyleCombo::ShowFaces(model_combo, face_preview, FindXdDiscPath(m_game_list_model));
  dialog_layout->addWidget(face_preview, 0, Qt::AlignHCenter);

  // "Use my save": submit the party from the player's OWN local save (the
  // port-2 slot the Team Editor's "Host" role edits -- their slot regardless
  // of which side of a room they join) instead of a Showdown paste. Community
  // design by the community, adapted. The real mon bytes travel as-is and the save's
  // trainer identity travels with them; that identity match is what keeps the
  // party obedient (see PartyBundle.h), so the in-game name field above is
  // IGNORED in this mode and greyed out below to say so. The model pick stays
  // meaningful either way: it rides the payload as its own header.
  auto* use_save_check =
      new QCheckBox(tr("Use my save (send the party from my own save file — the Team Editor's "
                       "\"Host — GBA port 2\" team)"),
                    &dialog);
  dialog_layout->addWidget(use_save_check);

  // Opt-in level-100 convenience: asks the HOST to raise every under-level mon
  // to Lv. 100 before injecting. The host applies it only when its format is
  // a level-100 format, and it only ever raises (never lowers -- legality).
  // "Level 100 or lower" is legal, so this is never automatic.
  auto* raise_check =
      new QCheckBox(tr("Raise my team to Lv. 100 (Lv. 100 formats only, never lowers)"), &dialog);
  raise_check->setToolTip(
      tr("Only in Lv. 100 formats. The host applies it and never lowers a Pokémon."));
  dialog_layout->addWidget(raise_check);

  // Shown only while the box is ticked. The disclosure list is deliberately
  // exhaustive (community review): the bundle carries the real party bytes and
  // the save's trainer identity, so everything in them lands on the host's
  // machine -- including the secret trainer ID, which nothing in a battle ever
  // shows. Saying "nicknames, OT, IDs" and stopping there would undersell it.
  // The host syncs that save to every machine in the room at Start, watchers
  // included, so the note names them too.
  auto* privacy_note = new QLabel(
      tr("Your save's party is sent exactly as it is, under the save's own trainer "
         "identity. The in-game name field above is ignored. Everyone in the room, "
         "watchers included, receives everything in those party bytes: exact moves, "
         "held items, stats, EVs, IVs, natures, nicknames, met information, ribbons, "
         "and your OT name and BOTH trainer IDs, including the secret one. A battle "
         "shows most of this, but never the secret ID, so only send your save to rooms "
         "you trust."),
      &dialog);
  privacy_note->setWordWrap(true);
  dialog_layout->addWidget(privacy_note);

  auto* team_edit = new QPlainTextEdit(&dialog);
  team_edit->setPlaceholderText(tr("Showdown export or pokepast.es link"));
  dialog_layout->addWidget(team_edit, 1);
  dialog_layout->addLayout(MakeSavedTeamsRow(&dialog, team_edit));

  // Paste-time FORMAT feedback (FormatRules.h): under the ROOM's format (the
  // host's, from the server's XdFormat; the local pick until that arrives), a
  // live note under the paste box says when the team about to be sent breaks
  // that ruleset -- the same wording the Team Editor uses -- so a violation is
  // learned here, not from the host's refusal arriving in room chat. NEVER
  // blocking: Send stays enabled whatever the note says; the host's gate is
  // the judge. A pokepast.es link parses to no sets, so it draws no note
  // (checking it would mean fetching it -- the send path resolves links later
  // anyway). With a format without team rules none of this exists: no label
  // in the layout, no parse, no validation call, ever.
  std::optional<int> sheet_room_format;
  if (const auto room_client = Settings::Instance().GetNetPlayClient())
    sheet_room_format = room_client->GetXdRoomFormat();
  if (const int local_format = sheet_room_format.value_or(Config::Get(Config::MAIN_XD_FORMAT));
      XDNetplay::FormatRules::HasTeamRules(local_format))
  {
    // Game data loads once per dialog open; on failure (broken install) the
    // note simply never appears -- feedback is a courtesy, never a judge.
    std::shared_ptr<const XDNetplay::Gen3Data> format_data;
    if (auto loaded = XDNetplay::Gen3Data::LoadBundled())
      format_data = std::make_shared<const XDNetplay::Gen3Data>(std::move(*loaded));
    if (format_data)
    {
      auto* format_note = new QLabel(&dialog);
      format_note->setWordWrap(true);
      format_note->hide();
      dialog_layout->addWidget(format_note);

      // Everything is captured by value (widget pointers parented to the
      // stack dialog, plus the shared_ptr); the connections die with the
      // dialog, so nothing here outlives what it touches.
      const auto update_format_note = [format_note, team_edit, use_save_check, format_data,
                                       local_format] {
        QString reason;
        if (use_save_check->isChecked())
        {
#ifdef HAS_LIBMGBA
          // Bundle mode sends the port-2 save's party: validate those actual
          // bytes, resolved exactly as the send path below resolves them.
          // Any read problem stays silent here -- the send path owns those
          // errors and words them better.
          std::string rom = Config::Get(Config::MAIN_GBA_ROM_PATHS[1]);
          if (rom.empty() || !File::Exists(rom))
            rom = Config::Get(Config::MAIN_GBA_ROM_PATHS[2]);
          if (!rom.empty() && File::Exists(rom))
          {
            const std::string save_path = HW::GBA::Core::GetSavePath(rom, 1);
            if (File::Exists(save_path))
            {
              if (const auto save = XDNetplay::LoadSaveFile(save_path))
              {
                if (const auto party = save->ReadParty())
                {
                  const XDNetplay::FormatRules::Verdict verdict =
                      XDNetplay::FormatRules::ValidateParty(local_format, *party, *format_data);
                  if (!verdict.ok)
                    reason = QString::fromStdString(verdict.reason);
                }
              }
            }
          }
#endif
        }
        else
        {
          const XDNetplay::FormatRules::Verdict verdict = XDNetplay::FormatRules::ValidateSets(
              local_format,
              XDNetplay::ShowdownParser::ParseTeam(team_edit->toPlainText().toStdString()),
              *format_data);
          if (!verdict.ok)
            reason = QString::fromStdString(verdict.reason);
        }
        if (!reason.isEmpty())
        {
          format_note->setText(
              tr("note: this team is not %1 legal - %2")
                  .arg(QString::fromUtf8(
                      XDNetplay::FormatRules::FormatDisplayName(local_format)))
                  .arg(reason));
        }
        format_note->setVisible(!reason.isEmpty());
      };
      // No initial call needed: right now the box is empty and unchecked (the
      // no-note state), and the prefill below fires these same signals for
      // anything it restores -- textChanged on the stored paste, toggled on a
      // stored bundle preference.
      connect(team_edit, &QPlainTextEdit::textChanged, &dialog, update_format_note);
      connect(use_save_check, &QCheckBox::toggled, &dialog, update_format_note);
    }
  }

  auto* buttons =
      new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
  buttons->button(QDialogButtonBox::Ok)->setText(tr("Send"));
  connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
  dialog_layout->addWidget(buttons);

  // Bundle mode repurposes the dialog: the save supplies both party and
  // identity, so the paste box and the name field would be dead text. Grey
  // them out rather than let the user type something that will not be sent.
  const auto apply_bundle_mode = [name_edit, team_edit, privacy_note](bool bundle_mode) {
    name_edit->setEnabled(!bundle_mode);
    team_edit->setEnabled(!bundle_mode);
    privacy_note->setVisible(bundle_mode);
  };
  connect(use_save_check, &QCheckBox::toggled, &dialog, apply_bundle_mode);

  // Prefill every field from the previous successful submission (stored on
  // send, below) so a returning player clicks Send instead of retyping. The
  // team text is stored base64-encoded -- Dolphin's INI config layer is
  // line-based and a Showdown export is multi-line -- and the strict decoder
  // rejects the never-stored "" cleanly, leaving the box empty. A stored name
  // is re-sanitized on the way in, preserving this dialog's invariant that
  // the field shows exactly what the opponent will see; when nothing is
  // stored the netplay-nickname default seeded above stays. A stored model id
  // the table no longer carries falls back to "No preference", the same idiom
  // as the launcher's Battle Style combos.
  if (const auto stored_team = XDNetplay::PartyBundle::Base64Decode(
          Config::Get(Config::MAIN_XD_SUBMIT_TEAM_B64)))
  {
    team_edit->setPlainText(QString::fromUtf8(
        reinterpret_cast<const char*>(stored_team->data()), static_cast<int>(stored_team->size())));
  }
  const std::string stored_name = Config::Get(Config::MAIN_XD_SUBMIT_NAME);
  if (!stored_name.empty())
  {
    name_edit->setText(
        QString::fromStdString(XDNetplay::EmeraldSave::SanitizeTrainerName(stored_name)));
  }
  const int stored_model_index = model_combo->findData(Config::Get(Config::MAIN_XD_SUBMIT_MODEL));
  model_combo->setCurrentIndex(stored_model_index >= 0 ? stored_model_index : 0);
  // Multi: each seat's own pick (the host has no fallback for it). Unpicked = the save's trainer.
  if (const auto client = Settings::Instance().GetNetPlayClient();
      client && (client->IsXdMultiSeats() || client->IsXdHostWatching()))
  {
    model_combo->setItemText(0, tr("Game default"));
    model_combo->setToolTip(tr("How you appear in battle."));
  }
  use_save_check->setChecked(Config::Get(Config::MAIN_XD_SUBMIT_USE_SAVE));
#ifndef HAS_LIBMGBA
  // Extracting a bundle means reading the local GBA save, and everything that
  // knows where that lives is compiled out with libmgba. Overrides the stored
  // preference on purpose: a checked-but-unusable box could not be honored.
  use_save_check->setChecked(false);
  use_save_check->setEnabled(false);
  use_save_check->setToolTip(tr("GBA support (libmgba) is not compiled into this build."));
#endif
  // setChecked only signals on a CHANGE, so a false-to-false prefill would
  // leave the privacy note visible; normalize explicitly once.
  apply_bundle_mode(use_save_check->isChecked());

  // Sized for the (longer, deliberately exhaustive) privacy note when bundle
  // mode is on; the note is hidden otherwise and the paste box absorbs the
  // extra height.
  dialog.resize(500, 520);
  if (dialog.exec() != QDialog::Accepted)
    return;

  const bool use_save = use_save_check->isChecked();
  const QString text = team_edit->toPlainText().trimmed();
  if (text.isEmpty() && !use_save)
    return;

  // Sanitize again on the way out: the field is a QLineEdit, so the user can
  // still have typed something the Gen 3 charset has no byte for. An empty
  // result simply means "no rename" -- the host keeps its own save's name.
  const std::string trainer_name = XDNetplay::EmeraldSave::SanitizeTrainerName(
      name_edit->text().toStdString());
  // The warning is meaningless in bundle mode -- the field is ignored there
  // (and was greyed out saying so), not "sent without".
  if (!use_save && trainer_name.empty() && !name_edit->text().trimmed().isEmpty())
  {
    DisplayMessage(
        tr("That in-game name has no Gen 3 equivalent — sending the team without it."), "");
  }

  // 0 is the "No preference" entry: BuildTeamSubmissionPayload emits no
  // "Model:" header for nullopt, which is byte-identical to the pre-feature
  // payload. Snapshot the value now -- the pokepaste path's deferred lambdas
  // below run after this function (and the stack dialog) are gone, so they
  // must capture the plain int, never the combo.
  const int model_id = model_combo->currentData().toInt();
  const std::optional<int> model =
      model_id > 0 ? std::optional<int>(model_id) : std::nullopt;
  const bool raise = raise_check->isChecked();

  // Persist what was submitted so the next open prefills (read back above).
  // Called only once a submission actually goes out -- an empty paste or a
  // save that would not extract leaves the previous session's values alone.
  // Everything is captured by value: the pokepaste path calls this after the
  // dialog's locals would otherwise be gone. Same SetBaseOrCurrent + Save()
  // idiom as the launcher's Battle Style keys.
  const std::string team_text = text.toStdString();
  const auto persist_submission = [team_text, trainer_name, model_id, use_save] {
    Config::SetBaseOrCurrent(
        Config::MAIN_XD_SUBMIT_TEAM_B64,
        XDNetplay::PartyBundle::Base64Encode(std::vector<u8>(team_text.begin(), team_text.end())));
    Config::SetBaseOrCurrent(Config::MAIN_XD_SUBMIT_NAME, trainer_name);
    Config::SetBaseOrCurrent(Config::MAIN_XD_SUBMIT_MODEL, model_id);
    Config::SetBaseOrCurrent(Config::MAIN_XD_SUBMIT_USE_SAVE, use_save);
    Config::Save();
  };

  if (use_save)
  {
#ifdef HAS_LIBMGBA
    // Read the same save the Team Editor's "Host — GBA port 2" role edits:
    // the player's own local slot (imported or editor-built), resolved with
    // the editor's exact ROM-then-fallback logic. No template fallback here,
    // unlike the editor: a fresh template holds an empty party, and Extract
    // would only refuse it with a less helpful message than ours.
    std::string rom = Config::Get(Config::MAIN_GBA_ROM_PATHS[1]);
    if (rom.empty() || !File::Exists(rom))
      rom = Config::Get(Config::MAIN_GBA_ROM_PATHS[2]);
    if (rom.empty() || !File::Exists(rom))
    {
      DisplayMessage(tr("No Emerald ROM configured — run the launcher checklist first."), "");
      return;
    }
    const std::string save_path = HW::GBA::Core::GetSavePath(rom, 1);
    if (!File::Exists(save_path))
    {
      DisplayMessage(tr("No save to send — import one or build a team in the Team Editor first."),
                     "");
      return;
    }
    std::string error;
    const std::optional<XDNetplay::EmeraldSave> save = XDNetplay::LoadSaveFile(save_path, &error);
    if (!save)
    {
      DisplayMessage(tr("Could not open your save: %1").arg(QString::fromStdString(error)), "");
      return;
    }
    // Extract refuses FRLG saves and empty parties itself, with reasons meant
    // for exactly this status line.
    const std::optional<std::vector<u8>> bundle = XDNetplay::PartyBundle::Extract(*save, &error);
    if (!bundle)
    {
      DisplayMessage(tr("Could not use your save: %1").arg(QString::fromStdString(error)), "");
      return;
    }
    // No Name header rides with a bundle -- the save's own identity wins
    // (BuildBundleSubmissionPayload never emits one). Model still does.
    Settings::Instance().GetNetPlayClient()->SendTeamSubmission(
        XDNetplay::BuildBundleSubmissionPayload(*bundle, model, raise));
    persist_submission();
    DisplayMessage(tr("Your save's team was sent to the host."), "");
#endif
    return;
  }

  const QString paste_link = PokepasteLink(text);
  if (paste_link.isEmpty())
  {
    Settings::Instance().GetNetPlayClient()->SendTeamSubmission(
        XDNetplay::BuildTeamSubmissionPayload(text.toStdString(), trainer_name, model, raise));
    XDNetplay::RememberSentTeam(text.toStdString());
    persist_submission();
    DisplayMessage(tr("Team sent to the host."), "");
    return;
  }

  const std::string url = paste_link.toStdString() + "/raw";
  DisplayMessage(tr("Fetching %1…").arg(paste_link), "");
  // The fetch is asynchronous and the submission is committed from the user's
  // point of view, so persist NOW rather than in the deferred lambda: if a
  // flaky network fails the fetch, the link prefilling on the next open is
  // exactly what the retry wants.
  persist_submission();
  QPointer<NetPlayDialog> self(this);
  std::thread([self, url, trainer_name, model, raise] {
    Common::HttpRequest request;
    request.FollowRedirects();
    Common::HttpRequest::Response response = request.Get(url);
    if (!self)
      return;
    QueueOnObject(self.data(), [self, trainer_name, model, raise, response = std::move(response)] {
      if (!self)
        return;
      if (!response)
      {
        self->DisplayMessage(tr("Could not fetch that paste (network error)."), "");
        return;
      }
      if (auto client = Settings::Instance().GetNetPlayClient())
      {
        const std::string fetched(response->begin(), response->end());
        client->SendTeamSubmission(
            XDNetplay::BuildTeamSubmissionPayload(fetched, trainer_name, model, raise));
        XDNetplay::RememberSentTeam(fetched);
        self->DisplayMessage(tr("Team sent to the host."), "");
      }
    });
  }).detach();
}

void NetPlayDialog::OnSubmitHostTeam()
{
  // Host side. The joiner's sheet minus "Use my save": the host's save already
  // is the source, so there is nothing to bundle and no privacy note to show.
  // Nothing here goes over netplay. The team is written into the GBA port 2
  // save the room syncs at Start (XDNetplay::SubmitHostTeam), and the model
  // pick is the launcher's "Your model" key.
  QDialog dialog(this);
  dialog.setWindowTitle(tr("Submit Team"));

  auto* dialog_layout = new QVBoxLayout(&dialog);
  dialog_layout->addWidget(new QLabel(
      tr("Paste a Showdown team export or a pokepast.es link to replace your team.\n"
         "With an imported save, the change lasts for this room only."),
      &dialog));

  // In-game name, prefilled with what the port 2 save says right now. It comes
  // from the save, so it is already something a Gen 3 save can hold.
  const std::string current_name = XDNetplay::HostTrainerName();
  auto* name_layout = new QHBoxLayout;
  auto* name_edit = new QLineEdit(QString::fromStdString(current_name), &dialog);
  name_edit->setMaxLength(static_cast<int>(XDNetplay::EmeraldSave::TRAINER_NAME_LEN));
  name_edit->setPlaceholderText(tr("In-game name"));
  name_layout->addWidget(new QLabel(tr("In-game name (max 7):"), &dialog));
  name_layout->addWidget(name_edit, 1);
  dialog_layout->addLayout(name_layout);

  // The HOST model: the same key and the same list as "Your model" in the
  // launcher, "Game default" first. A stored id the table no longer carries
  // shows as "Game default", which is also what BattleCustomizer makes of it.
  auto* model_layout = new QHBoxLayout;
  auto* model_combo = new QComboBox(&dialog);
  model_combo->setToolTip(
      tr("How you appear in battle. The same setting as \"Your model\" in the launcher."));
  XDNetplay::StyleCombo::Populate(model_combo, XDNetplay::StyleCombo::Table::Model);
  XDNetplay::StyleCombo::SelectId(model_combo, Config::Get(Config::MAIN_XD_STYLE_HOST_MODEL));
  const int shown_model = model_combo->currentData().toInt();
  model_layout->addWidget(new QLabel(tr("Trainer model:"), &dialog));
  model_layout->addWidget(model_combo, 1);
  dialog_layout->addLayout(model_layout);
  auto* face_preview = XDNetplay::StyleCombo::MakeFacePreview();
  XDNetplay::StyleCombo::ShowFaces(model_combo, face_preview, FindXdDiscPath(m_game_list_model));
  dialog_layout->addWidget(face_preview, 0, Qt::AlignHCenter);

  // Same opt-in as the joiner's sheet: applied only when the room's format is
  // a Lv. 100 format, and it only ever raises.
  auto* raise_check =
      new QCheckBox(tr("Raise my team to Lv. 100 (Lv. 100 formats only, never lowers)"), &dialog);
  raise_check->setToolTip(tr("Only in Lv. 100 formats. It never lowers a Pokémon."));
  dialog_layout->addWidget(raise_check);

  // Starts EMPTY on purpose, unlike the joiner's sheet. This write is permanent
  // and the port 2 team may have been edited in the Team Editor since the last
  // paste, so a prefilled old paste would overwrite that on a plain Apply.
  // Empty means "keep my team": only a changed name or model is applied then.
  auto* team_edit = new QPlainTextEdit(&dialog);
  team_edit->setPlaceholderText(
      tr("Showdown export or pokepast.es link. Leave empty to keep your current team."));
  dialog_layout->addWidget(team_edit, 1);
  dialog_layout->addLayout(MakeSavedTeamsRow(&dialog, team_edit));

  // The same live "not <format> legal" note as the joiner's sheet. Here the
  // format is the room's own (the key the host's format change writes), and
  // SubmitHostTeam refuses what the note flags. A pokepast.es link parses to
  // no sets and draws no note. With the format on Free none of this exists.
  if (const int format = Config::Get(Config::MAIN_XD_FORMAT);
      XDNetplay::FormatRules::HasTeamRules(format))
  {
    std::shared_ptr<const XDNetplay::Gen3Data> format_data;
    if (auto loaded = XDNetplay::Gen3Data::LoadBundled())
      format_data = std::make_shared<const XDNetplay::Gen3Data>(std::move(*loaded));
    if (format_data)
    {
      auto* format_note = new QLabel(&dialog);
      format_note->setWordWrap(true);
      format_note->hide();
      dialog_layout->addWidget(format_note);
      // Captured by value; the connection dies with the stack dialog.
      connect(team_edit, &QPlainTextEdit::textChanged, &dialog,
              [format_note, team_edit, format_data, format] {
                const XDNetplay::FormatRules::Verdict verdict =
                    XDNetplay::FormatRules::ValidateSets(
                        format,
                        XDNetplay::ShowdownParser::ParseTeam(
                            team_edit->toPlainText().toStdString()),
                        *format_data);
                if (!verdict.ok)
                {
                  format_note->setText(
                      tr("note: this team is not %1 legal - %2")
                          .arg(QString::fromUtf8(
                              XDNetplay::FormatRules::FormatDisplayName(format)))
                          .arg(QString::fromStdString(verdict.reason)));
                }
                format_note->setVisible(!verdict.ok);
              });
    }
  }

  auto* buttons =
      new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
  buttons->button(QDialogButtonBox::Ok)->setText(tr("Apply"));
  connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
  dialog_layout->addWidget(buttons);

  dialog.resize(500, 420);
  if (dialog.exec() != QDialog::Accepted)
    return;
  // The room can close, or a battle can start, while the dialog is open.
  if (!HostWriteAllowed())
    return;

  // The model is its own setting, independent of the team: apply it first so a
  // refused team does not take the model pick down with it. Same idiom as the
  // launcher's Battle Style keys, plus the rebuild of the synced block that
  // OnTeamSubmission does for the guest's model.
  if (const int model_id = model_combo->currentData().toInt(); model_id != shown_model)
  {
    Config::SetBaseOrCurrent(Config::MAIN_XD_STYLE_HOST_MODEL, model_id);
    Config::Save();
    XDNetplay::BattleCustomizer::RegenerateFromConfig(nullptr);
    DisplayMessage(tr("Trainer model set to %1.").arg(model_combo->currentText()), "green");
  }

  const QString text = team_edit->toPlainText().trimmed();
  const std::string typed_name = name_edit->text().trimmed().toStdString();
  const bool raise = raise_check->isChecked();

  if (text.isEmpty())
  {
    // No team: at most a rename, through the same call as the Set Name button.
    const std::string new_name = XDNetplay::EmeraldSave::SanitizeTrainerName(typed_name);
    if (new_name.empty())
    {
      if (!typed_name.empty())
      {
        DisplayMessage(tr("That in-game name has no Gen 3 equivalent. Name not changed."),
                       "red");
      }
      return;
    }
    if (new_name == current_name)
      return;
    std::string status;
    const bool ok = XDNetplay::RenameHostTrainer(new_name, &status);
    DisplayMessage(QString::fromStdString(status), ok ? "green" : "red");
    if (ok)
      m_host_name_edit->setText(QString::fromStdString(XDNetplay::HostTrainerName()));
    return;
  }

  const QString paste_link = PokepasteLink(text);
  if (paste_link.isEmpty())
  {
    ApplyHostTeam(text.toStdString(), typed_name, raise);
    return;
  }

  // Same fetch as the joiner's sheet: off the UI thread, and back onto it
  // before anything touches a widget or the save. Everything the deferred
  // lambdas need is captured by value; the stack dialog is gone by then.
  const std::string url = paste_link.toStdString() + "/raw";
  DisplayMessage(tr("Fetching %1…").arg(paste_link), "");
  QPointer<NetPlayDialog> self(this);
  std::thread([self, url, typed_name, raise] {
    Common::HttpRequest request;
    request.FollowRedirects();
    Common::HttpRequest::Response response = request.Get(url);
    if (!self)
      return;
    QueueOnObject(self.data(), [self, typed_name, raise, response = std::move(response)] {
      if (!self)
        return;
      if (!response)
      {
        self->DisplayMessage(tr("Could not fetch that paste (network error)."), "red");
        return;
      }
      self->ApplyHostTeam(std::string(response->begin(), response->end()), typed_name, raise);
    });
  }).detach();
}

bool NetPlayDialog::HostWriteAllowed()
{
  // UI thread only. Start reads the host's GBA saves and the Battle Style block
  // on this same thread and sends them to the other player, so a write that
  // passes this check cannot land in the middle of that read. Anything later
  // would leave the two players booting different data.
  const auto server = Settings::Instance().GetNetPlayServer();
  if (!server)
  {
    DisplayMessage(tr("The room has closed. Nothing was changed."), "red");
    return false;
  }
  if (server->IsStartingOrRunning())
  {
    DisplayMessage(tr("A battle is starting. Try again after it ends."), "red");
    return false;
  }
  return true;
}

void NetPlayDialog::ApplyHostTeam(const std::string& showdown_text,
                                  const std::string& trainer_name, bool raise_to_level_100)
{
  // UI thread only. A pokepast.es fetch can outlive the room: once the room
  // has closed, the port 2 save may be the host's imported personal save again
  // (DisposableSave), and that one is not this button's to rewrite. The host
  // can also have pressed Start while the fetch ran.
  if (!HostWriteAllowed())
    return;

  // trainer_name goes in as typed: SubmitHostTeam sanitizes it and says in the
  // status line when a name could not be used.
  std::string status;
  const bool ok =
      XDNetplay::SubmitHostTeam(showdown_text, trainer_name, &status, raise_to_level_100);
  if (ok)
    XDNetplay::RememberSentTeam(showdown_text);
  DisplayMessage(ok ? QString::fromStdString(status) :
                      tr("Team not applied: %1").arg(QString::fromStdString(status)),
                 ok ? "green" : "red");
  // The write may have renamed the trainer; keep the room's name field in step.
  if (ok)
    m_host_name_edit->setText(QString::fromStdString(XDNetplay::HostTrainerName()));
}

void NetPlayDialog::OnStyleSettings()
{
  // Host only. The launcher's Battle Style music and location picks, reachable
  // from the room: same keys, same lists, same labels (StyleCombo). Both ride
  // the "$OrreLink Battle Style" block that netplay syncs at Start, so the
  // block is rebuilt right away, the way OnTeamSubmission does it for the
  // guest's model.
  QDialog dialog(this);
  dialog.setWindowTitle(tr("Music & Location"));

  auto* dialog_layout = new QVBoxLayout(&dialog);
  auto* grid = new QGridLayout;

  auto* music_combo = new QComboBox(&dialog);
  XDNetplay::StyleCombo::Populate(music_combo, XDNetplay::StyleCombo::Table::Music);
  XDNetplay::StyleCombo::SelectId(music_combo, Config::Get(Config::MAIN_XD_STYLE_MUSIC));
  grid->addWidget(new QLabel(tr("Battle music:"), &dialog), 0, 0);
  grid->addWidget(music_combo, 0, 1);

  auto* venue_combo = new QComboBox(&dialog);
  venue_combo->setToolTip(
      tr("Locations that alter Nature Power, Camouflage or Secret Power say so in their name.\n"
         "Everything else is purely cosmetic."));
  XDNetplay::StyleCombo::Populate(venue_combo, XDNetplay::StyleCombo::Table::Venue);
  XDNetplay::StyleCombo::SelectId(venue_combo, Config::Get(Config::MAIN_XD_STYLE_VENUE));
  grid->addWidget(new QLabel(tr("Battle location:"), &dialog), 1, 0);
  grid->addWidget(venue_combo, 1, 1);

  grid->setColumnStretch(1, 1);
  dialog_layout->addLayout(grid);
  dialog_layout->addWidget(
      new QLabel(tr("Applies from the next battle, for both players."), &dialog));

  auto* buttons =
      new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
  buttons->button(QDialogButtonBox::Ok)->setText(tr("Apply"));
  connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
  dialog_layout->addWidget(buttons);

  if (dialog.exec() != QDialog::Accepted)
    return;

  const int music = music_combo->currentData().toInt();
  const int venue = venue_combo->currentData().toInt();
  const auto server = Settings::Instance().GetNetPlayServer();
  const auto client = Settings::Instance().GetNetPlayClient();
  if (!server || !client)
  {
    DisplayMessage(tr("The room has closed. Nothing was changed."), "red");
    return;
  }
  // Pending first: StartGame raises running before it clears pending, so this order never sees a
  // start in flight as "neither".
  if (server->IsStartPending())
  {
    DisplayMessage(tr("A battle is starting. Try again after it has loaded."), "red");
    return;
  }

  if (server->IsGameRunning())
  {
    // Live: numbered and applied on both machines at the same moment. The saved picks are for
    // the next Start; the INI is NOT regenerated here, because nothing may change what this
    // machine would boot while a game that was started from it is still running.
    XDNetplay::BattleCustomizer::LiveStyle live =
        XDNetplay::BattleCustomizer::MakeLiveStyle(music, venue);
    std::string reason;
    if (!client->RequestLiveStyle(std::move(live.ops), &reason))
    {
      DisplayMessage(tr("Music and location not changed: %1").arg(QString::fromStdString(reason)),
                     "red");
      return;
    }
    // Only now: a refused set must not become what the next one builds on.
    XDNetplay::BattleCustomizer::CommitLiveStyle(live);
    Config::SetBaseOrCurrent(Config::MAIN_XD_STYLE_MUSIC, music);
    Config::SetBaseOrCurrent(Config::MAIN_XD_STYLE_VENUE, venue);
    Config::Save();
    DisplayMessage(
        live.location_waits_for_next_start ?
            tr("Music: %1. Applies from the next battle. Game default location applies from the "
               "next Start.")
                .arg(music_combo->currentText()) :
            tr("Music: %1. Location: %2. Applies from the next battle, for both players.")
                .arg(music_combo->currentText(), venue_combo->currentText()),
        "green");
    return;
  }

  Config::SetBaseOrCurrent(Config::MAIN_XD_STYLE_MUSIC, music);
  Config::SetBaseOrCurrent(Config::MAIN_XD_STYLE_VENUE, venue);
  Config::Save();
  XDNetplay::BattleCustomizer::RegenerateFromConfig(nullptr);
  DisplayMessage(tr("Music: %1. Location: %2. Applies to the next battle you start.")
                     .arg(music_combo->currentText(), venue_combo->currentText()),
                 "green");
}

void NetPlayDialog::ShowHostNote(const std::string& line)
{
  DisplayMessage(QString::fromStdString(line), "red");
}

void NetPlayDialog::OnChangeFormat()
{
  // Host only. The format decides the rules pin in the Battle Style block and
  // the team checks, all read at Start, so it follows the host-write rule:
  // never while a battle starts or runs.
  if (!HostWriteAllowed())
    return;

  const std::vector<int> formats =
      XDNetplay::FormatRules::SelectableFormats(Config::Get(Config::MAIN_XD_MULTI_ENABLED));
  int current = XDNetplay::FormatRules::FORMAT_FREE;
  if (const auto server = Settings::Instance().GetNetPlayServer())
    current = server->GetXdRoomFormat();
  // An id the list does not carry acts as Free everywhere, so it shows as Free.
  if (std::ranges::find(formats, current) == formats.end())
    current = XDNetplay::FormatRules::FORMAT_FREE;

  QDialog dialog(this);
  dialog.setWindowTitle(tr("Format"));
  auto* dialog_layout = new QVBoxLayout(&dialog);
  auto* list = new QListWidget(&dialog);
  for (const int format : formats)
  {
    auto* item =
        new QListWidgetItem(QString::fromStdString(XDNetplay::FormatRules::FormatListLabel(format)));
    item->setData(Qt::UserRole, format);
    list->addItem(item);
    if (format == current)
      list->setCurrentItem(item);
  }
  dialog_layout->addWidget(list);
  dialog_layout->addWidget(new QLabel(tr("Applies at the next Start, for both players."), &dialog));

  auto* buttons =
      new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
  buttons->button(QDialogButtonBox::Ok)->setText(tr("Apply"));
  connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
  connect(list, &QListWidget::itemDoubleClicked, &dialog, &QDialog::accept);
  dialog_layout->addWidget(buttons);

  if (dialog.exec() != QDialog::Accepted || list->currentItem() == nullptr)
    return;
  const int format = list->currentItem()->data(Qt::UserRole).toInt();

  // The room can have closed while the list was open.
  if (!HostWriteAllowed())
    return;
  const auto server = Settings::Instance().GetNetPlayServer();
  if (std::ranges::find(formats, format) == formats.end() || format == server->GetXdRoomFormat())
    return;

  // Outside every netplay lock: Config::Set runs its callbacks right here. From
  // this write on, a guest's submission is checked against the new format.
  Config::SetBaseOrCurrent(Config::MAIN_XD_FORMAT, format);
  XDNetplay::RoomTeamCheck check;
  // A watching host's own team and the GBA 2 slot play no part: GBA 1's and GBA 2's staged teams
  // are judged at Start. (A switch to Multi ends the watching, and judges the host's team.)
  const bool watching =
      server->IsXdHostWatching() && format != XDNetplay::FormatRules::FORMAT_MULTI;
  const NetPlay::XdFormatChange change = server->SetXdFormat(
      format,
      [&check, format, watching](const NetPlay::XdSlotView& slot) {
        if (watching)
          return;
        // A departed player's team is reset before any Start reads it: not judged. Multi judges
        // only the host's team here: the seats' teams are staged per player and judged at Start.
        check = XDNetplay::CheckRoomTeams(format,
                                          slot.state != NetPlay::XdSlotState::Orphan &&
                                              format != XDNetplay::FormatRules::FORMAT_MULTI);
      },
      std::string("Format: ") + XDNetplay::FormatRules::FormatDisplayName(format) + ".");
  if (change.busy)
  {
    Config::SetBaseOrCurrent(Config::MAIN_XD_FORMAT, server->GetXdRoomFormat());
    DisplayMessage(tr("A battle is starting. Try again after it ends."), "red");
    return;
  }

  const XDNetplay::FormatChangeNotes notes = XDNetplay::DescribeFormatChange(
      format, check, change.slot.state == NetPlay::XdSlotState::Guest, change.slot.owner_name);
  if (!notes.guest_note.empty())
    server->SendXdNote(change.slot.owner_pid, notes.guest_note);
  for (const std::string& line : notes.host_lines)
    DisplayMessage(QString::fromStdString(line), "red");
  Config::Save();
  UpdateGUI();
}

void NetPlayDialog::OnMsgChangeGame(const NetPlay::SyncIdentifier& sync_identifier,
                                    const std::string& netplay_name)
{
  QString qname = QString::fromStdString(netplay_name);
  QueueOnObject(this, [this, qname, netplay_name, &sync_identifier] {
    m_game_button->setText(qname);
    m_current_game_identifier = sync_identifier;
    m_current_game_name = netplay_name;
    UpdateDiscordPresence();
    // The Role column and the Watch only box depend on whether the game is XD.
    UpdateGUI();
  });
  DisplayMessage(tr("Game changed to \"%1\"").arg(qname), "magenta");
}

void NetPlayDialog::OnMsgChangeGBARom(int pad, const NetPlay::GBAConfig& config)
{
  if (config.has_rom)
  {
    DisplayMessage(
        tr("GBA%1 ROM changed to \"%2\"").arg(pad + 1).arg(QString::fromStdString(config.title)),
        "magenta");
  }
  else
  {
    DisplayMessage(tr("GBA%1 ROM disabled").arg(pad + 1), "magenta");
  }
}

void NetPlayDialog::GameStatusChanged(bool running)
{
  QueueOnObject(this, [this, running] { SetOptionsEnabled(!running); });
}

void NetPlayDialog::SetOptionsEnabled(bool enabled)
{
  if (Settings::Instance().GetNetPlayServer())
  {
    m_start_button->setEnabled(enabled);
    m_game_button->setEnabled(enabled);
    m_savedata_none_action->setEnabled(enabled);
    m_savedata_load_only_action->setEnabled(enabled);
    m_savedata_load_and_write_action->setEnabled(enabled);
    m_savedata_all_wii_saves_action->setEnabled(enabled);
    m_sync_codes_action->setEnabled(enabled);
    m_assign_ports_button->setEnabled(enabled);
    m_strict_settings_sync_action->setEnabled(enabled);
    m_host_input_authority_action->setEnabled(enabled);
    m_golf_mode_action->setEnabled(enabled);
    m_fixed_delay_action->setEnabled(enabled);
    // The host's team only changes between games: the live GBA core owns the port 2 save while
    // one runs. Music & Location stays available, because a running game takes it live (see
    // OnStyleSettings); it refuses by itself while a start is in flight. A joiner's Submit Team
    // button is left alone here, as before.
    m_submit_team_button->setEnabled(enabled);
    // The format is read at Start, so it only changes between games.
    m_format_button->setEnabled(enabled);
  }

  // A joiner's Watch only box greys while its game runs; a change then would
  // only apply to the next battle anyway.
  m_watch_box->setEnabled(enabled);
  m_record_input_action->setEnabled(enabled);
}

void NetPlayDialog::OnMsgStartGame()
{
  DisplayMessage(tr("Started game"), "green");

  g_netplay_chat_ui =
      std::make_unique<NetPlayChatUI>([this](const std::string& message) { SendMessage(message); });

  if (m_host_input_authority && Settings::Instance().GetNetPlayClient()->GetNetSettings().golf_mode)
  {
    g_netplay_golf_ui = std::make_unique<NetPlayGolfUI>(Settings::Instance().GetNetPlayClient());
  }

  QueueOnObject(this, [this] {
    const auto client = Settings::Instance().GetNetPlayClient();

    if (client)
    {
      if (const auto game = FindGameFile(m_current_game_identifier))
        client->StartGame(game->GetFilePath());
      else
        PanicAlertFmtT("Selected game doesn't exist in game list!");
    }
    UpdateDiscordPresence();
  });
}

void NetPlayDialog::OnMsgStopGame()
{
  g_netplay_chat_ui.reset();
  g_netplay_golf_ui.reset();
  QueueOnObject(this, [this] { UpdateDiscordPresence(); });
}

void NetPlayDialog::OnMsgPowerButton()
{
  if (!Core::IsRunning(Core::System::GetInstance()))
    return;
  QueueOnObject(this, [] { UICommon::TriggerSTMPowerEvent(); });
}

void NetPlayDialog::OnPlayerConnect(const std::string& player)
{
  DisplayMessage(tr("%1 has joined").arg(QString::fromStdString(player)), "darkcyan");
}

void NetPlayDialog::OnPlayerDisconnect(const std::string& player)
{
  DisplayMessage(tr("%1 has left").arg(QString::fromStdString(player)), "darkcyan");
}

void NetPlayDialog::OnPadBufferChanged(u32 buffer)
{
  QueueOnObject(this, [this, buffer] {
    const QSignalBlocker blocker(m_buffer_size_box);
    m_buffer_size_box->setValue(buffer);

    // Say WHY the number moved. A host with Auto on did not touch the spinbox,
    // so an unexplained jump would read as a glitch. (Ask the server rather
    // than the checkbox: only the host runs the sizer, and only in fixed
    // delay, which is exactly what IsAutoPadBufferEnabled reports.)
    const auto server = Settings::Instance().GetNetPlayServer();
    if (server && !m_host_input_authority && server->IsAutoPadBufferEnabled())
    {
      DisplayMessage(tr("Buffer size changed to %1 (automatic, from ping)").arg(buffer),
                     "darkcyan");
      return;
    }

    DisplayMessage(m_host_input_authority ? tr("Max buffer size changed to %1").arg(buffer) :
                                            tr("Buffer size changed to %1").arg(buffer),
                   "darkcyan");
  });

  m_buffer_size = static_cast<int>(buffer);
}

void NetPlayDialog::OnHostInputAuthorityChanged(bool enabled)
{
  m_host_input_authority = enabled;
  DisplayMessage(enabled ? tr("Host input authority enabled") : tr("Host input authority disabled"),
                 "");

  QueueOnObject(this, [this, enabled] {
    const bool is_hosting = IsHosting();
    const bool enable_buffer = is_hosting != enabled;

    if (is_hosting)
    {
      m_buffer_size_box->setEnabled(enable_buffer);
      m_buffer_label->setEnabled(enable_buffer);
      m_buffer_size_box->setHidden(false);
      m_buffer_label->setHidden(false);
    }
    else
    {
      m_buffer_size_box->setEnabled(true);
      m_buffer_label->setEnabled(true);
      m_buffer_size_box->setHidden(!enable_buffer);
      m_buffer_label->setHidden(!enable_buffer);
    }

    // The automatic sizer is host-side and fixed-delay only: under host input
    // authority each client owns its own buffer, so there is no single
    // host-owned value to size and the server deliberately leaves it alone.
    const bool show_auto_buffer = is_hosting && !enabled;
    m_auto_buffer_box->setHidden(!show_auto_buffer);
    m_auto_buffer_box->setEnabled(show_auto_buffer);

    m_buffer_label->setText(enabled ? tr("Max Buffer:") : tr("Buffer:"));
    if (enabled)
    {
      const QSignalBlocker blocker(m_buffer_size_box);
      m_buffer_size_box->setValue(Config::Get(Config::NETPLAY_CLIENT_BUFFER_SIZE));
    }
  });
}

void NetPlayDialog::OnDesync(u32 frame, const std::string& player)
{
  DisplayMessage(tr("Possible desync detected: %1 might have desynced at frame %2")
                     .arg(QString::fromStdString(player), QString::number(frame)),
                 "red", OSD::Duration::VERY_LONG);
}

void NetPlayDialog::OnConnectionLost()
{
  DisplayMessage(tr("Lost connection to NetPlay server..."), "red");
}

void NetPlayDialog::OnConnectionError(const std::string& message)
{
  QueueOnObject(this, [this, message] {
    ModalMessageBox::critical(this, tr("Error"),
                              tr("Failed to connect to server: %1").arg(tr(message.c_str())));
  });
}

void NetPlayDialog::OnTraversalError(Common::TraversalClient::FailureReason error)
{
  QueueOnObject(this, [this, error] {
    switch (error)
    {
    case Common::TraversalClient::FailureReason::BadHost:
      ModalMessageBox::critical(this, tr("Traversal Error"), tr("Couldn't look up central server"));
      QDialog::reject();
      break;
    case Common::TraversalClient::FailureReason::VersionTooOld:
      ModalMessageBox::critical(this, tr("Traversal Error"),
                                tr("Dolphin is too old for traversal server"));
      QDialog::reject();
      break;
    case Common::TraversalClient::FailureReason::ServerForgotAboutUs:
    case Common::TraversalClient::FailureReason::SocketSendError:
    case Common::TraversalClient::FailureReason::ResendTimeout:
      UpdateGUI();
      break;
    }
  });
}

void NetPlayDialog::OnTraversalStateChanged(Common::TraversalClient::State state)
{
  switch (state)
  {
  case Common::TraversalClient::State::Connected:
  case Common::TraversalClient::State::Failure:
    UpdateDiscordPresence();
    break;
  default:
    break;
  }
}

void NetPlayDialog::OnGameStartAborted()
{
  // A Multi start's boot copies (touches no widgets).
  XDNetplay::OnStartAborted();
  QueueOnObject(this, [this] { SetOptionsEnabled(true); });
}

void NetPlayDialog::OnGolferChanged(const bool is_golfer, const std::string& golfer_name)
{
  if (m_host_input_authority)
  {
    QueueOnObject(this, [this, is_golfer] {
      m_buffer_size_box->setEnabled(!is_golfer);
      m_buffer_label->setEnabled(!is_golfer);
    });
  }

  if (!golfer_name.empty())
    DisplayMessage(tr("%1 is now golfing").arg(QString::fromStdString(golfer_name)), "");
}

void NetPlayDialog::OnTtlDetermined(u8 ttl)
{
  DisplayMessage(tr("Using TTL %1 for probe packet").arg(QString::number(ttl)), "");
}

bool NetPlayDialog::IsRecording()
{
  const std::optional<bool> is_recording = RunOnObject(m_record_input_action, &QAction::isChecked);
  if (is_recording)
    return *is_recording;
  return false;
}

std::shared_ptr<const UICommon::GameFile>
NetPlayDialog::FindGameFile(const NetPlay::SyncIdentifier& sync_identifier,
                            NetPlay::SyncIdentifierComparison* found)
{
  NetPlay::SyncIdentifierComparison temp;
  if (!found)
    found = &temp;

  *found = NetPlay::SyncIdentifierComparison::DifferentGame;

  const std::optional<std::shared_ptr<const UICommon::GameFile>> game_file =
      RunOnObject(this, [this, &sync_identifier, found] {
        for (int i = 0; i < m_game_list_model.rowCount(QModelIndex()); i++)
        {
          auto file = m_game_list_model.GetGameFile(i);
          *found = std::min(*found, file->CompareSyncIdentifier(sync_identifier));
          if (*found == NetPlay::SyncIdentifierComparison::SameGame)
            return file;
        }
        return static_cast<std::shared_ptr<const UICommon::GameFile>>(nullptr);
      });
  if (game_file)
    return *game_file;
  return nullptr;
}

std::string NetPlayDialog::FindGBARomPath(const std::array<u8, 20>& hash, std::string_view title,
                                          int device_number)
{
#ifdef HAS_LIBMGBA
  const auto result = RunOnObject(this, [&, this] {
    std::string rom_path;
    std::array<u8, 20> rom_hash;
    std::string rom_title;
    for (size_t i = device_number; i < static_cast<size_t>(device_number) + 4; ++i)
    {
      rom_path = Config::Get(Config::MAIN_GBA_ROM_PATHS[i % 4]);
      if (!rom_path.empty() && HW::GBA::Core::GetRomInfo(rom_path.c_str(), rom_hash, rom_title) &&
          rom_hash == hash && rom_title == title)
      {
        return rom_path;
      }
    }
    while (!(rom_path = GameCubePane::GetOpenGBARom(title)).empty())
    {
      if (HW::GBA::Core::GetRomInfo(rom_path.c_str(), rom_hash, rom_title))
      {
        if (rom_hash == hash && rom_title == title)
          return rom_path;
        ModalMessageBox::critical(
            this, tr("Error"),
            QString::fromStdString(Common::FmtFormatT(
                "Mismatched ROMs\n"
                "Selected: {0}\n- Title: {1}\n- Hash: {2:02X}\n"
                "Expected:\n- Title: {3}\n- Hash: {4:02X}",
                rom_path, rom_title, fmt::join(rom_hash, ""), title, fmt::join(hash, ""))));
      }
      else
      {
        ModalMessageBox::critical(
            this, tr("Error"), tr("%1 is not a valid ROM").arg(QString::fromStdString(rom_path)));
      }
    }
    return std::string();
  });
  if (result)
    return *result;
#endif
  return {};
}

void NetPlayDialog::LoadSettings()
{
  const int buffer_size = Config::Get(Config::NETPLAY_BUFFER_SIZE);
  const bool auto_buffer = Config::Get(Config::NETPLAY_AUTO_BUFFER);
  const bool savedata_load = Config::Get(Config::NETPLAY_SAVEDATA_LOAD);
  const bool savedata_write = Config::Get(Config::NETPLAY_SAVEDATA_WRITE);
  const bool sync_all_wii_saves = Config::Get(Config::NETPLAY_SAVEDATA_SYNC_ALL_WII);
  const bool sync_codes = Config::Get(Config::NETPLAY_SYNC_CODES);
  const bool record_inputs = Config::Get(Config::NETPLAY_RECORD_INPUTS);
  const bool strict_settings_sync = Config::Get(Config::NETPLAY_STRICT_SETTINGS_SYNC);
  const bool golf_mode_overlay = Config::Get(Config::NETPLAY_GOLF_MODE_OVERLAY);
  const bool hide_remote_gbas = Config::Get(Config::NETPLAY_HIDE_REMOTE_GBAS);

  m_buffer_size_box->setValue(buffer_size);
  m_auto_buffer_box->setChecked(auto_buffer);

  if (!savedata_load)
    m_savedata_none_action->setChecked(true);
  else if (!savedata_write)
    m_savedata_load_only_action->setChecked(true);
  else
    m_savedata_load_and_write_action->setChecked(true);
  m_savedata_all_wii_saves_action->setChecked(sync_all_wii_saves);

  m_sync_codes_action->setChecked(sync_codes);
  m_record_input_action->setChecked(record_inputs);
  m_strict_settings_sync_action->setChecked(strict_settings_sync);
  m_golf_mode_overlay_action->setChecked(golf_mode_overlay);
  m_hide_remote_gbas_action->setChecked(hide_remote_gbas);

  const std::string network_mode = Config::Get(Config::NETPLAY_NETWORK_MODE);

  if (network_mode == "fixeddelay")
  {
    m_fixed_delay_action->setChecked(true);
  }
  else if (network_mode == "hostinputauthority")
  {
    m_host_input_authority_action->setChecked(true);
  }
  else if (network_mode == "golf")
  {
    m_golf_mode_action->setChecked(true);
  }
  else
  {
    WARN_LOG_FMT(NETPLAY, "Unknown network mode '{}', using 'fixeddelay'", network_mode);
    m_fixed_delay_action->setChecked(true);
  }
}

void NetPlayDialog::SaveSettings()
{
  Config::ConfigChangeCallbackGuard config_guard;

  if (m_host_input_authority)
    Config::SetBase(Config::NETPLAY_CLIENT_BUFFER_SIZE, m_buffer_size_box->value());
  else
    Config::SetBase(Config::NETPLAY_BUFFER_SIZE, m_buffer_size_box->value());

  Config::SetBase(Config::NETPLAY_AUTO_BUFFER, m_auto_buffer_box->isChecked());

  const bool write_savedata = m_savedata_load_and_write_action->isChecked();
  const bool load_savedata = write_savedata || m_savedata_load_only_action->isChecked();
  Config::SetBase(Config::NETPLAY_SAVEDATA_LOAD, load_savedata);
  Config::SetBase(Config::NETPLAY_SAVEDATA_WRITE, write_savedata);

  Config::SetBase(Config::NETPLAY_SAVEDATA_SYNC_ALL_WII,
                  m_savedata_all_wii_saves_action->isChecked());
  Config::SetBase(Config::NETPLAY_SYNC_CODES, m_sync_codes_action->isChecked());
  Config::SetBase(Config::NETPLAY_RECORD_INPUTS, m_record_input_action->isChecked());
  Config::SetBase(Config::NETPLAY_STRICT_SETTINGS_SYNC, m_strict_settings_sync_action->isChecked());
  Config::SetBase(Config::NETPLAY_GOLF_MODE_OVERLAY, m_golf_mode_overlay_action->isChecked());
  Config::SetBase(Config::NETPLAY_HIDE_REMOTE_GBAS, m_hide_remote_gbas_action->isChecked());

  std::string network_mode;
  if (m_fixed_delay_action->isChecked())
  {
    network_mode = "fixeddelay";
  }
  else if (m_host_input_authority_action->isChecked())
  {
    network_mode = "hostinputauthority";
  }
  else if (m_golf_mode_action->isChecked())
  {
    network_mode = "golf";
  }

  Config::SetBase(Config::NETPLAY_NETWORK_MODE, network_mode);
}

void NetPlayDialog::ShowGameDigestDialog(const std::string& title)
{
  QueueOnObject(this, [this, title] {
    m_game_digest_menu->setEnabled(false);

    if (m_game_digest_dialog->isVisible())
      m_game_digest_dialog->close();

    m_game_digest_dialog->show(QString::fromStdString(title));
  });
}

void NetPlayDialog::SetGameDigestProgress(int pid, int progress)
{
  QueueOnObject(this, [this, pid, progress] {
    if (m_game_digest_dialog->isVisible())
      m_game_digest_dialog->SetProgress(pid, progress);
  });
}

void NetPlayDialog::SetGameDigestResult(int pid, const std::string& result)
{
  QueueOnObject(this, [this, pid, result] {
    m_game_digest_dialog->SetResult(pid, result);
    m_game_digest_menu->setEnabled(true);
  });
}

void NetPlayDialog::AbortGameDigest()
{
  QueueOnObject(this, [this] {
    m_game_digest_dialog->close();
    m_game_digest_menu->setEnabled(true);
  });
}

void NetPlayDialog::ShowChunkedProgressDialog(const std::string& title, const u64 data_size,
                                              std::span<const int> players)
{
  QueueOnObject(this, [this, title, data_size, players] {
    if (m_chunked_progress_dialog->isVisible())
      m_chunked_progress_dialog->done(QDialog::Accepted);

    m_chunked_progress_dialog->show(QString::fromStdString(title), data_size, players);
  });
}

void NetPlayDialog::HideChunkedProgressDialog()
{
  QueueOnObject(this, [this] { m_chunked_progress_dialog->done(QDialog::Accepted); });
}

void NetPlayDialog::SetChunkedProgress(const int pid, const u64 progress)
{
  QueueOnObject(this, [this, pid, progress] {
    if (m_chunked_progress_dialog->isVisible())
      m_chunked_progress_dialog->SetProgress(pid, progress);
  });
}

void NetPlayDialog::SetHostWiiSyncData(std::vector<u64> titles, std::string redirect_folder)
{
  const auto client = Settings::Instance().GetNetPlayClient();
  if (client)
    client->SetWiiSyncData(nullptr, std::move(titles), std::move(redirect_folder));
}
