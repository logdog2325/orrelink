// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <functional>
#include <optional>
#include <string>

#include <QWidget>

#include "UICommon/XDNetplay/TeamView.h"

class QButtonGroup;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QStackedWidget;
class QTimer;
class QVBoxLayout;

namespace OrreStyle
{
class Mark;
class MonDetails;
class TeamLines;
}  // namespace OrreStyle

// Fetches the plain text of a pokepast.es link in the background and hands it to `done` on
// `receiver`'s thread; nothing is called once the receiver is gone.
void FetchPokepaste(QObject* receiver, const std::string& link,
                    std::function<void(std::optional<std::string>)> done);
// The link at the start of `text`, or "".
std::string FindPokepasteLink(const QString& text);

// The Teams screen: the player's saved teams and the bundled sample teams in one list, and a
// screen for looking at and editing one team. Sample teams are never changed; saving an edited
// one makes a team of the player's own.
class TeamsPage final : public QWidget
{
  Q_OBJECT
public:
  explicit TeamsPage(QWidget* parent = nullptr);

  // Reads the lists again and selects the team in use, or keeps the selection.
  void Refresh();

  // The saved or sample team the player put on their GBA last; "" when the save holds another
  // party. `party` is the save's species in order.
  static QString TeamInUse(const std::vector<int>& party);
  void SetParty(std::vector<int> party);
  // The next Refresh shows the sample teams of the current format again.
  void ShowCurrentSamples();

signals:
  void Back();
  void OpenSaveEditor();
  // Put this team on the player's GBA save. The receiver answers with TeamWasUsed.
  void UseTeam(const QString& text);

public slots:
  void TeamWasUsed(bool ok, const QString& message);

private:
  // A team's place in the list. Sample teams are a separate set, so names may repeat.
  struct Key
  {
    QString name;
    bool sample = false;
    bool operator==(const Key&) const = default;
  };

  QWidget* CreateListPage();
  QWidget* CreateTeamPage();

  void Select(const Key& key);
  void ShowTeam(const Key& key, bool as_text);
  void ShowMons();
  void ShowMon(int index);
  void UpdateTextPreview();
  void OnNewTeam();
  void OnUse();
  void OnDelete();
  void OnSave();
  void OnCopy();
  bool LeaveTeam();

  static std::string LoadText(const Key& key);
  static QString StoredKey(const Key& key);
  static int RulesFormat(const Key& key);

  QStackedWidget* m_pages;

  // The list
  QLabel* m_context;
  QVBoxLayout* m_list;
  QButtonGroup* m_rows = nullptr;
  QLabel* m_panel_name;
  QLabel* m_panel_verdict;
  QLabel* m_panel_author;
  OrreStyle::TeamLines* m_panel_team;
  QPushButton* m_use_button;
  QPushButton* m_edit_button;
  QPushButton* m_copy_button;
  QPushButton* m_delete_button;
  QLabel* m_list_message;
  std::vector<Key> m_keys;
  Key m_selected;
  std::vector<int> m_party;
  // The format the list was last built for, and the format whose sample teams it shows. The
  // player can look at another list; a change of format goes back to its own.
  int m_seen_format = -1;
  int m_sample_format = 0;

  // One team
  QLabel* m_team_title;
  QLabel* m_team_context;
  QStackedWidget* m_team_views;  // 0 = the Pokemon, 1 = text
  QVBoxLayout* m_mon_list;
  QButtonGroup* m_mon_rows = nullptr;
  QLineEdit* m_name_edit;
  QPlainTextEdit* m_text_edit;
  QStackedWidget* m_side_views;  // 0 = one Pokemon, 1 = preview of the text
  OrreStyle::MonDetails* m_mon_details;
  OrreStyle::TeamLines* m_text_preview;
  OrreStyle::Mark* m_rules_mark;
  QLabel* m_rules_text;
  QPushButton* m_view_button;
  QPushButton* m_fetch_button;
  QLabel* m_team_message;
  QTimer* m_preview_timer;
  XDNetplay::TeamView m_view;
  Key m_open;
  QString m_saved_text;  // what the open team holds on disk
  bool m_fetching = false;
};
