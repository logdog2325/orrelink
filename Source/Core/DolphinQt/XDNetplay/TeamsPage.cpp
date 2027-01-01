// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "DolphinQt/XDNetplay/TeamsPage.h"

#include <algorithm>
#include <memory>
#include <thread>
#include <utility>

#include <QButtonGroup>
#include <QClipboard>
#include <QComboBox>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QStackedWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <QWheelEvent>

#include "Common/Config/Config.h"
#include "Common/HttpRequest.h"

#include "Core/Config/MainSettings.h"

#include "DolphinQt/QtUtils/ModalMessageBox.h"
#include "DolphinQt/QtUtils/QueueOnObject.h"
#include "DolphinQt/Settings.h"
#include "DolphinQt/XDNetplay/OrreStyle.h"

#include "UICommon/XDNetplay/FormatRules.h"
#include "UICommon/XDNetplay/SampleTeams.h"
#include "UICommon/XDNetplay/TeamInjector.h"

using OrreStyle::MenuRow;
using OrreStyle::Px;
using XDNetplay::TeamView;
namespace FormatRules = XDNetplay::FormatRules;

namespace
{
const QString IN_USE_KEY = QStringLiteral("xdnetplay/teaminuse");
constexpr int FULL_TEAM = 6;
constexpr int NO_FORMAT = -1;

int CurrentFormat()
{
  return Config::Get(Config::MAIN_XD_FORMAT);
}

QString FormatName(int format)
{
  return QString::fromUtf8(FormatRules::FormatDisplayName(format));
}

TeamView ViewOf(const std::string& text, int format)
{
  const XDNetplay::Gen3Data* const data = OrreStyle::GameData();
  return data ? XDNetplay::MakeTeamView(text, format, *data) : TeamView{};
}

// Sits in a list that scrolls: the wheel moves the list and leaves the pick alone.
class NoWheelComboBox final : public QComboBox
{
protected:
  void wheelEvent(QWheelEvent* event) override { event->ignore(); }
};

std::vector<int> SpeciesOf(const TeamView& view)
{
  std::vector<int> species;
  for (const XDNetplay::TeamMonView& mon : view.mons)
    species.push_back(mon.species);
  return species;
}

QString CountText(const TeamView& view)
{
  return QObject::tr("%1 of %2 Pokémon").arg(view.mons.size()).arg(FULL_TEAM);
}

// What the rules say, as one sentence. Plain when there are no rules to check.
std::pair<QString, MenuRow::Tone> VerdictText(const TeamView& view, int format)
{
  if (view.mons.empty())
    return {QObject::tr("No Pokémon yet"), MenuRow::Tone::Plain};
  if (!view.has_rules)
    return {QObject::tr("%1 has no team rules").arg(FormatName(format)), MenuRow::Tone::Plain};
  if (view.ok)
    return {QObject::tr("Allowed in %1").arg(FormatName(format)), MenuRow::Tone::Good};
  return {QString::fromStdString(view.reason), MenuRow::Tone::Bad};
}

QScrollArea* MakeScroll(QWidget* content)
{
  auto* scroll = new QScrollArea;
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  scroll->viewport()->setAutoFillBackground(false);
  scroll->setWidget(content);
  content->setAutoFillBackground(false);
  return scroll;
}

void ClearLayout(QLayout* layout)
{
  while (QLayoutItem* item = layout->takeAt(0))
  {
    if (QWidget* widget = item->widget())
    {
      widget->hide();
      widget->deleteLater();
    }
    delete item;
  }
}

QWidget* MakeSplit(QWidget* left, QWidget* right)
{
  auto* split = new QWidget;
  auto* layout = new QHBoxLayout(split);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(Px(22));
  layout->addWidget(left, 8);
  layout->addWidget(right, 5);
  return split;
}
}  // namespace

std::string FindPokepasteLink(const QString& text)
{
  static const QRegularExpression s_link(QStringLiteral("^https?://pokepast\\.es/[A-Za-z0-9]+"));
  return s_link.match(text.trimmed()).captured(0).toStdString();
}

void FetchPokepaste(QObject* receiver, const std::string& link,
                    std::function<void(std::optional<std::string>)> done)
{
  // The worker can outlive the window, hence the QPointer.
  QPointer<QObject> self(receiver);
  std::thread([self, link, done = std::move(done)] {
    Common::HttpRequest request;
    // pokepast.es answers the bare paste URL with a 301 to its canonical form.
    request.FollowRedirects();
    const Common::HttpRequest::Response response = request.Get(link + "/raw");
    std::optional<std::string> text;
    if (response)
      text.emplace(response->begin(), response->end());
    if (!self)
      return;
    QueueOnObject(self.data(), [self, done, text = std::move(text)] {
      if (self)
        done(text);
    });
  }).detach();
}

TeamsPage::TeamsPage(QWidget* parent) : QWidget(parent)
{
  m_pages = new QStackedWidget;
  m_pages->addWidget(CreateListPage());
  m_pages->addWidget(CreateTeamPage());
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->addWidget(m_pages);

  // The format can change while the screen is up, from the room this machine hosts.
  connect(&Settings::Instance(), &Settings::ConfigChanged, this, [this] {
    if (!isVisible() || m_seen_format == CurrentFormat())
      return;
    Refresh();
    if (m_pages->currentIndex() == 1)
      UpdateTextPreview();
  });
}

QWidget* TeamsPage::CreateListPage()
{
  auto* list = new QWidget;
  m_list = new QVBoxLayout(list);
  m_list->setContentsMargins(0, 0, Px(8), 0);
  m_list->setSpacing(Px(7));

  QVBoxLayout* panel_layout;
  QFrame* const panel = OrreStyle::MakePanel(QString(), &panel_layout, &m_panel_name);
  m_panel_verdict = new QLabel;
  m_panel_verdict->setWordWrap(true);
  m_panel_author = OrreStyle::MakeNote(QString());
  m_panel_author->setTextFormat(Qt::RichText);
  m_panel_author->setTextInteractionFlags(Qt::TextBrowserInteraction);
  m_panel_author->setOpenExternalLinks(true);
  m_panel_team = new OrreStyle::TeamLines;
  auto* team_holder = new QWidget;
  auto* team_layout = new QVBoxLayout(team_holder);
  team_layout->setContentsMargins(0, 0, 0, 0);
  team_layout->addWidget(m_panel_team);
  team_layout->addStretch(1);
  m_list_message = OrreStyle::MakeNote(QString());
  m_list_message->hide();
  m_use_button = new NonDefaultQPushButton(tr("Use this team"));
  m_use_button->setToolTip(tr("Put it on your GBA save, for when you host or play solo. When you "
                              "join a room, pick it in Submit Team."));
  OrreStyle::MakePrimary(m_use_button);
  m_edit_button = new NonDefaultQPushButton(tr("Edit"));
  m_copy_button = new NonDefaultQPushButton(tr("Copy text"));
  m_copy_button->setToolTip(tr("Copy the team in Showdown format."));
  panel_layout->addWidget(m_panel_verdict);
  panel_layout->addWidget(m_panel_author);
  panel_layout->addWidget(MakeScroll(team_holder), 1);
  panel_layout->addWidget(m_list_message);
  auto* actions = new QHBoxLayout;
  actions->setSpacing(Px(8));
  actions->addWidget(m_use_button, 1);
  actions->addWidget(m_edit_button);
  actions->addWidget(m_copy_button);
  panel_layout->addLayout(actions);

  auto* new_button = new NonDefaultQPushButton(tr("New team"));
  m_delete_button = new NonDefaultQPushButton(tr("Delete"));
  auto* save_editor = new NonDefaultQPushButton(tr("GBA saves..."));
  save_editor->setToolTip(tr("The team and trainer name on each GBA save."));
  auto* back = new NonDefaultQPushButton(tr("Back"));

  connect(new_button, &QPushButton::clicked, this, &TeamsPage::OnNewTeam);
  connect(m_delete_button, &QPushButton::clicked, this, &TeamsPage::OnDelete);
  connect(save_editor, &QPushButton::clicked, this, &TeamsPage::OpenSaveEditor);
  connect(back, &QPushButton::clicked, this, &TeamsPage::Back);
  connect(m_use_button, &QPushButton::clicked, this, &TeamsPage::OnUse);
  connect(m_edit_button, &QPushButton::clicked, this, [this] { ShowTeam(m_selected, false); });
  connect(m_copy_button, &QPushButton::clicked, this, &TeamsPage::OnCopy);

  return OrreStyle::MakePage(tr("Teams"), MakeSplit(MakeScroll(list), panel),
                             {new_button, m_delete_button, save_editor, nullptr, back}, nullptr,
                             &m_context);
}

QWidget* TeamsPage::CreateTeamPage()
{
  auto* mons = new QWidget;
  m_mon_list = new QVBoxLayout(mons);
  m_mon_list->setContentsMargins(0, 0, Px(8), 0);
  m_mon_list->setSpacing(Px(7));

  auto* text_page = new QWidget;
  auto* text_layout = new QVBoxLayout(text_page);
  text_layout->setContentsMargins(0, 0, 0, 0);
  text_layout->setSpacing(Px(8));
  m_name_edit = new QLineEdit;
  m_name_edit->setPlaceholderText(tr("Team name"));
  m_name_edit->setMaxLength(40);
  m_text_edit = new QPlainTextEdit;
  m_text_edit->setPlaceholderText(
      tr("Paste a team in Showdown format, or a pokepast.es link, or type one."));
  m_text_edit->setTabChangesFocus(true);
  text_layout->addWidget(m_name_edit);
  text_layout->addWidget(m_text_edit, 1);

  m_team_views = new QStackedWidget;
  m_team_views->addWidget(MakeScroll(mons));
  m_team_views->addWidget(text_page);

  QVBoxLayout* panel_layout;
  auto* const panel = new QFrame;
  panel->setObjectName(QStringLiteral("panel"));
  panel_layout = new QVBoxLayout(panel);
  panel_layout->setContentsMargins(Px(22), Px(14), Px(22), Px(18));
  panel_layout->setSpacing(Px(10));
  const auto holder = [](QWidget* content) {
    auto* widget = new QWidget;
    auto* layout = new QVBoxLayout(widget);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(content);
    layout->addStretch(1);
    return MakeScroll(widget);
  };
  m_mon_details = new OrreStyle::MonDetails;
  m_text_preview = new OrreStyle::TeamLines;
  m_side_views = new QStackedWidget;
  m_side_views->addWidget(holder(m_mon_details));
  m_side_views->addWidget(holder(m_text_preview));
  panel_layout->addWidget(m_side_views, 1);
  auto* line = new QFrame;
  line->setObjectName(QStringLiteral("line"));
  line->setFixedHeight(1);
  panel_layout->addWidget(line);
  m_rules_mark = new OrreStyle::Mark;
  m_rules_text = new QLabel;
  m_rules_text->setWordWrap(true);
  auto* rules = new QHBoxLayout;
  rules->setSpacing(Px(10));
  rules->addWidget(m_rules_mark);
  rules->addWidget(m_rules_text, 1);
  panel_layout->addLayout(rules);
  m_team_message = OrreStyle::MakeNote(QString());
  m_team_message->hide();
  panel_layout->addWidget(m_team_message);

  auto* save = new NonDefaultQPushButton(tr("Save team"));
  OrreStyle::MakePrimary(save);
  m_view_button = new NonDefaultQPushButton;
  m_fetch_button = new NonDefaultQPushButton(tr("Get team from link"));
  auto* back = new NonDefaultQPushButton(tr("Back"));

  m_preview_timer = new QTimer(this);
  m_preview_timer->setSingleShot(true);
  m_preview_timer->setInterval(250);
  connect(m_preview_timer, &QTimer::timeout, this, &TeamsPage::UpdateTextPreview);
  connect(m_text_edit, &QPlainTextEdit::textChanged, this, [this] {
    m_fetch_button->setVisible(!FindPokepasteLink(m_text_edit->toPlainText()).empty());
    m_preview_timer->start();
  });
  connect(save, &QPushButton::clicked, this, &TeamsPage::OnSave);
  connect(m_view_button, &QPushButton::clicked, this, [this] {
    if (m_team_views->currentIndex() == 0)
    {
      m_team_views->setCurrentIndex(1);
      m_side_views->setCurrentIndex(1);
      m_view_button->setText(tr("Show Pokémon"));
      m_text_edit->setFocus();
    }
    else
    {
      ShowMons();
    }
  });
  connect(m_fetch_button, &QPushButton::clicked, this, [this] {
    const std::string link = FindPokepasteLink(m_text_edit->toPlainText());
    if (link.empty() || m_fetching)
      return;
    m_fetching = true;
    m_fetch_button->setEnabled(false);
    m_team_message->setText(tr("Getting the team…"));
    m_team_message->show();
    FetchPokepaste(this, link, [this, link](const std::optional<std::string>& text) {
      m_fetching = false;
      m_fetch_button->setEnabled(true);
      // The player may have typed something else, or left, in the meantime.
      if (FindPokepasteLink(m_text_edit->toPlainText()) != link)
        return;
      m_team_message->setVisible(!text);
      m_team_message->setText(text ? QString() : tr("Could not get the team. Try again."));
      if (text)
        m_text_edit->setPlainText(QString::fromStdString(*text));
    });
  });
  connect(back, &QPushButton::clicked, this, [this] {
    if (LeaveTeam())
      m_pages->setCurrentIndex(0);
  });

  return OrreStyle::MakePage(QString(), MakeSplit(m_team_views, panel),
                             {save, m_view_button, m_fetch_button, nullptr, back}, &m_team_title,
                             &m_team_context);
}

std::string TeamsPage::LoadText(const Key& key)
{
  const std::string name = key.name.toStdString();
  if (!key.sample)
    return XDNetplay::LoadSavedTeam(name).value_or("");
  const XDNetplay::SampleTeam* const team = XDNetplay::FindSampleTeam(name);
  return team ? team->text : std::string{};
}

// A sample team from the list of another format is judged by the format it was made for.
int TeamsPage::RulesFormat(const Key& key)
{
  const int current = CurrentFormat();
  const XDNetplay::SampleTeam* const team =
      key.sample ? XDNetplay::FindSampleTeam(key.name.toStdString()) : nullptr;
  return team && team->format != XDNetplay::SampleTeamsFormat(current) ? team->format : current;
}

QString TeamsPage::StoredKey(const Key& key)
{
  return (key.sample ? QStringLiteral("sample:") : QStringLiteral("own:")) + key.name;
}

QString TeamsPage::TeamInUse(const std::vector<int>& party)
{
  const QString stored = Settings::GetQSettings().value(IN_USE_KEY).toString();
  const qsizetype colon = stored.indexOf(QLatin1Char(':'));
  if (party.empty() || colon < 0)
    return {};
  const Key key{stored.mid(colon + 1), stored.startsWith(QStringLiteral("sample:"))};
  // The save may have been changed elsewhere since.
  return SpeciesOf(ViewOf(LoadText(key), CurrentFormat())) == party ? key.name : QString();
}

void TeamsPage::SetParty(std::vector<int> party)
{
  m_party = std::move(party);
}

void TeamsPage::ShowCurrentSamples()
{
  m_seen_format = NO_FORMAT;
}

void TeamsPage::Refresh()
{
  const int current_format = CurrentFormat();
  if (m_seen_format != current_format)
  {
    m_seen_format = current_format;
    m_sample_format = XDNetplay::SampleTeamsFormat(current_format);
  }
  m_context->setText(FormatName(current_format));
  ClearLayout(m_list);
  delete m_rows;
  m_rows = new QButtonGroup(this);
  m_keys.clear();

  const QString in_use = TeamInUse(m_party).isEmpty() ?
                             QString() :
                             Settings::GetQSettings().value(IN_USE_KEY).toString();

  const auto add_heading = [this](const QString& text) {
    auto* const label = OrreStyle::MakeNote(text);
    label->setContentsMargins(Px(4), m_list->count() ? Px(12) : 0, 0, Px(2));
    m_list->addWidget(label);
  };
  const auto add_row = [&](const Key& key, const QString& author) {
    const TeamView view = ViewOf(LoadText(key), RulesFormat(key));
    auto* const row = new MenuRow(key.name);
    row->setCheckable(true);
    row->SetIcons(SpeciesOf(view));
    const bool refused = view.has_rules && !view.ok;
    if (refused)
      row->SetDetail(QString::fromStdString(view.reason), MenuRow::Tone::Bad);
    else if (!author.isEmpty())
      row->SetDetail(tr("by %1").arg(author));
    else
      row->SetDetail(view.mons.size() < FULL_TEAM || !view.has_rules ? CountText(view) :
                                                                       tr("Allowed"));
    if (view.has_rules && !view.mons.empty())
      row->SetMark(view.ok);
    if (!in_use.isEmpty() && in_use == StoredKey(key))
      row->SetTag(tr("In use"));
    m_rows->addButton(row, static_cast<int>(m_keys.size()));
    m_keys.push_back(key);
    m_list->addWidget(row);
  };

  add_heading(tr("My teams"));
  const std::vector<std::string> saved = XDNetplay::ListSavedTeams();
  for (const std::string& name : saved)
    add_row({QString::fromStdString(name), false}, QString());
  if (saved.empty())
    m_list->addWidget(OrreStyle::MakeNote(tr("None yet. Press New team, or edit a sample team.")));

  // One list of sample teams at a time. The others that hold teams are a pick away.
  const std::vector<XDNetplay::SampleTeam>& samples = XDNetplay::GetSampleTeams(m_sample_format);
  std::vector<int> lists;
  for (const int format : XDNetplay::SampleTeamFormats())
  {
    if (format == m_sample_format || !XDNetplay::GetSampleTeams(format).empty())
      lists.push_back(format);
  }
  if (lists.size() > 1)
  {
    auto* const heading = new QWidget;
    auto* const heading_layout = new QHBoxLayout(heading);
    heading_layout->setContentsMargins(Px(4), Px(12), 0, Px(2));
    heading_layout->setSpacing(Px(8));
    auto* const combo = new NoWheelComboBox;
    combo->setAccessibleName(tr("Sample teams for"));
    combo->setToolTip(tr("Each format has its own sample teams."));
    for (const int format : lists)
      combo->addItem(FormatName(format), format);
    combo->setCurrentIndex(combo->findData(m_sample_format));
    heading_layout->addWidget(OrreStyle::MakeNote(tr("Sample teams for")));
    heading_layout->addWidget(combo);
    heading_layout->addStretch(1);
    m_list->addWidget(heading);
    // Queued: the list, this box included, is built anew.
    connect(combo, &QComboBox::activated, this, [this, combo](int index) {
      const int format = combo->itemData(index).toInt();
      if (format == m_sample_format)
        return;
      m_sample_format = format;
      QueueOnObject(this, [this] { Refresh(); });
    });
    if (samples.empty())
      m_list->addWidget(OrreStyle::MakeNote(tr("None for %1.").arg(FormatName(m_sample_format))));
  }
  else if (!samples.empty())
  {
    add_heading(tr("Sample teams for %1").arg(FormatName(m_sample_format)));
  }
  for (const XDNetplay::SampleTeam& team : samples)
    add_row({QString::fromStdString(team.name), true}, QString::fromStdString(team.author));
  m_list->addStretch(1);

  connect(m_rows, &QButtonGroup::idToggled, this, [this](int id, bool checked) {
    if (checked)
      Select(m_keys[id]);
  });

  auto it = std::ranges::find(m_keys, m_selected);
  if (it == m_keys.end())
  {
    it = std::ranges::find_if(m_keys,
                              [&in_use](const Key& key) { return in_use == StoredKey(key); });
  }
  if (it == m_keys.end())
    it = m_keys.begin();
  if (it != m_keys.end())
    m_rows->button(static_cast<int>(it - m_keys.begin()))->setChecked(true);
  else
    Select({});
}

void TeamsPage::Select(const Key& key)
{
  m_selected = key;
  const bool any = !key.name.isEmpty();
  const int format = RulesFormat(key);
  const TeamView view = any ? ViewOf(LoadText(key), format) : TeamView{};
  m_panel_name->setText(any ? key.name : tr("No team"));
  const auto [verdict, tone] = VerdictText(view, format);
  m_panel_verdict->setText(verdict);
  OrreStyle::SetTone(m_panel_verdict, tone);
  m_panel_team->SetTeam(view.mons);
  m_list_message->hide();

  const XDNetplay::SampleTeam* const sample =
      key.sample ? XDNetplay::FindSampleTeam(key.name.toStdString()) : nullptr;
  m_panel_author->setVisible(sample != nullptr);
  if (sample)
  {
    const auto link = [](const std::string& url, const QString& text) {
      return QStringLiteral("<a style=\"color:#FFFFFF\" href=\"%1\">%2</a>")
          .arg(QString::fromStdString(url).toHtmlEscaped(), text.toHtmlEscaped());
    };
    // The thread of the list the team is in, when its index names one.
    const std::string thread_url = XDNetplay::SampleTeamsThreadUrl(sample->format);
    m_panel_author->setText(
        tr("by %1").arg(QString::fromStdString(sample->author)).toHtmlEscaped() +
        (thread_url.empty() ?
             QString() :
             QStringLiteral(" &nbsp; ") + link(thread_url, thread_url.find("smogon.com") != std::string::npos ?
                                                        tr("Smogon thread") :
                                                        tr("Source page"))) +
        (sample->source.empty() ?
             QString() :
             QStringLiteral(" &nbsp; ") + link(sample->source, tr("Original"))));
  }

  m_use_button->setEnabled(!view.mons.empty());
  m_edit_button->setEnabled(any);
  m_copy_button->setEnabled(any);
  m_delete_button->setEnabled(any && !key.sample);
  m_delete_button->setToolTip(key.sample ? tr("Sample teams stay.") : QString());
}

void TeamsPage::ShowTeam(const Key& key, bool as_text)
{
  m_open = key;
  m_saved_text = QString::fromStdString(LoadText(key));
  m_name_edit->setText(key.name);
  m_text_edit->setPlainText(m_saved_text);
  m_preview_timer->stop();
  m_fetch_button->setVisible(!FindPokepasteLink(m_saved_text).empty());
  m_team_message->setVisible(key.sample);
  m_team_message->setText(key.sample ? tr("Saving makes your own copy.") : QString());
  UpdateTextPreview();
  ShowMons();
  if (as_text || m_view.mons.empty())
    m_view_button->click();
  m_pages->setCurrentIndex(1);
  if (key.name.isEmpty())
    m_name_edit->setFocus();
}

void TeamsPage::UpdateTextPreview()
{
  const int format = RulesFormat(m_open);
  m_view = ViewOf(m_text_edit->toPlainText().toStdString(), format);
  m_text_preview->SetTeam(m_view.mons);
  m_team_title->setText(m_open.name.isEmpty() ? tr("New team") : m_open.name);
  m_team_context->setText(CountText(m_view));
  const auto [verdict, tone] = VerdictText(m_view, format);
  m_rules_text->setText(verdict);
  OrreStyle::SetTone(m_rules_text, tone);
  m_rules_mark->setVisible(m_view.has_rules && !m_view.mons.empty());
  m_rules_mark->SetOk(m_view.ok);
}

void TeamsPage::ShowMons()
{
  // The text may have changed less than one timer step ago.
  m_preview_timer->stop();
  UpdateTextPreview();
  ClearLayout(m_mon_list);
  delete m_mon_rows;
  m_mon_rows = new QButtonGroup(this);
  for (size_t i = 0; i < m_view.mons.size(); ++i)
  {
    const XDNetplay::TeamMonView& mon = m_view.mons[i];
    QStringList moves;
    for (const std::string& move : mon.moves)
      moves << QString::fromStdString(move);
    QStringList types;
    for (const std::string& type : mon.types)
      types << QString::fromStdString(type);
    auto* const row =
        new MenuRow(QString::fromStdString(mon.name), moves.join(QStringLiteral(", ")));
    row->setCheckable(true);
    row->SetPicture(mon.species);
    row->SetTypes(types);
    row->SetRightText(QString::fromStdString(mon.item));
    m_mon_rows->addButton(row, static_cast<int>(i));
    m_mon_list->addWidget(row);
  }
  m_mon_list->addStretch(1);
  connect(m_mon_rows, &QButtonGroup::idToggled, this, [this](int id, bool checked) {
    if (checked)
      ShowMon(id);
  });
  if (m_view.mons.empty())
    ShowMon(-1);
  else
    m_mon_rows->button(0)->setChecked(true);
  m_team_views->setCurrentIndex(0);
  m_side_views->setCurrentIndex(0);
  m_view_button->setText(tr("Edit as text"));
}

void TeamsPage::ShowMon(int index)
{
  m_mon_details->SetMon(
      index >= 0 && index < static_cast<int>(m_view.mons.size()) ? &m_view.mons[index] : nullptr);
}

void TeamsPage::OnNewTeam()
{
  ShowTeam({}, true);
}

void TeamsPage::OnUse()
{
  m_use_button->setEnabled(false);
  emit UseTeam(QString::fromStdString(LoadText(m_selected)));
}

void TeamsPage::TeamWasUsed(bool ok, const QString& message)
{
  if (ok)
  {
    Settings::GetQSettings().setValue(IN_USE_KEY, StoredKey(m_selected));
    m_party = SpeciesOf(ViewOf(LoadText(m_selected), CurrentFormat()));
    Refresh();
  }
  m_use_button->setEnabled(true);
  m_list_message->setText(message);
  m_list_message->setVisible(!message.isEmpty());
}

void TeamsPage::OnDelete()
{
  if (m_selected.sample || m_selected.name.isEmpty())
    return;
  if (ModalMessageBox::question(this, tr("Delete team"),
                                tr("Delete the team \"%1\"?").arg(m_selected.name)) !=
      QMessageBox::Yes)
  {
    return;
  }
  XDNetplay::DeleteSavedTeam(m_selected.name.toStdString());
  Refresh();
}

void TeamsPage::OnCopy()
{
  QGuiApplication::clipboard()->setText(QString::fromStdString(LoadText(m_selected)));
  m_list_message->setText(tr("Copied."));
  m_list_message->show();
}

void TeamsPage::OnSave()
{
  const QString name = m_name_edit->text().trimmed();
  const auto complain = [this](const QString& text) {
    m_team_message->setText(text);
    m_team_message->show();
  };
  if (name.isEmpty())
  {
    if (m_team_views->currentIndex() == 0)
      m_view_button->click();
    m_name_edit->setFocus();
    complain(tr("Give the team a name first."));
    return;
  }
  const QString text = m_text_edit->toPlainText();
  if (text.trimmed().isEmpty())
  {
    complain(tr("Add a Pokémon first."));
    return;
  }
  // Another team of the player's own under this name is only replaced when they say so.
  const bool same_team = !m_open.sample && m_open.name == name;
  const std::vector<std::string> saved = XDNetplay::ListSavedTeams();
  const bool taken = std::ranges::any_of(saved, [&name](const std::string& other) {
    return QString::fromStdString(other).compare(name, Qt::CaseInsensitive) == 0;
  });
  if (!same_team && taken &&
      ModalMessageBox::question(
          this, tr("Save team"),
          tr("You already have a team named \"%1\". Replace it?").arg(name)) != QMessageBox::Yes)
  {
    return;
  }
  const std::string stored = XDNetplay::SaveTeamText(name.toStdString(), text.toStdString());
  if (stored.empty())
  {
    complain(tr("Could not save the team. Try another name."));
    return;
  }
  m_selected = {QString::fromStdString(stored), false};
  Refresh();
  m_pages->setCurrentIndex(0);
}

// False when the player wants to keep editing.
bool TeamsPage::LeaveTeam()
{
  return m_text_edit->toPlainText() == m_saved_text ||
         ModalMessageBox::question(this, tr("Teams"), tr("Leave without saving?")) ==
             QMessageBox::Yes;
}
