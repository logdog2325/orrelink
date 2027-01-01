// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "DolphinQt/XDNetplay/XDStyleCombo.h"

#include <map>
#include <optional>
#include <span>

#include <QAbstractItemView>
#include <QComboBox>
#include <QCoreApplication>
#include <QEvent>
#include <QIcon>
#include <QLabel>
#include <QPixmap>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QStyledItemDelegate>

#include "DolphinQt/XDNetplay/OrreStyle.h"
#include "UICommon/XDNetplay/BattleCustomizer.h"
#include "UICommon/XDNetplay/TrainerFaces.h"

namespace XDNetplay::StyleCombo
{
namespace
{
using BattleCustomizer::StyleOption;
using BattleCustomizer::Tier;

// These labels lived in the launcher before they were shared; keeping its
// translation context means an existing translation of them still applies.
QString Translate(const char* text)
{
  return QCoreApplication::translate("XDLauncherDialog", text);
}

// Battlefield indices whose rooms are outdoor / cave / water rather than a
// colosseum floor. Terrain is the one way the location pick is not purely
// cosmetic: Nature Power's move, Camouflage's type and Secret Power's side
// effect all resolve from it (and Secret Power is a common Gen 3 TM). Per the
// venue research these entries get a suffix in their dropdown label -- no
// separate warning dialog. Keep in sync with BattleCustomizer's VenueTable.
constexpr int TERRAIN_VENUES[] = {5,  7,  10, 12, 14, 15, 16, 17, 19, 21, 22, 23, 39,
                                  42, 44, 45, 49, 50, 53, 54, 55, 56, 57, 58, 59};

bool VenueAltersTerrain(int id)
{
  for (const int terrain_id : TERRAIN_VENUES)
  {
    if (terrain_id == id)
      return true;
  }
  return false;
}

std::span<const StyleOption> TableEntries(Table table)
{
  switch (table)
  {
  case Table::Model:
    return BattleCustomizer::ModelTable();
  case Table::Music:
    return BattleCustomizer::MusicTable();
  case Table::Venue:
    return BattleCustomizer::VenueTable();
  }
  return {};
}

QString OptionLabel(Table table, const StyleOption& option)
{
  const bool model_table = table == Table::Model;
  const QString name = QString::fromUtf8(option.name);
  // Model lists get no tier presentation (the field has disproven "untested"
  // there): their one distinction is whether the pick has a pre-rendered
  // bust, said in the label as "(no portrait)".
  const bool untested = !model_table && option.tier == Tier::Experimental;
  const bool no_portrait = model_table && !BattleCustomizer::ModelHasPortrait(option.id);
  const bool terrain = table == Table::Venue && VenueAltersTerrain(option.id);
  if (untested && terrain)
    return Translate("%1 (untested, alters Nature Power etc.)").arg(name);
  if (untested)
    return Translate("%1 (untested)").arg(name);
  if (terrain)
    return Translate("%1 (alters Nature Power etc.)").arg(name);
  if (no_portrait)
    return Translate("%1 (no portrait)").arg(name);
  return name;
}

// The lists' rows, with the face larger than in the closed box.
class FaceDelegate final : public QStyledItemDelegate
{
public:
  using QStyledItemDelegate::QStyledItemDelegate;

  QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override
  {
    return QStyledItemDelegate::sizeHint(option, index) + QSize(0, OrreStyle::Px(6));
  }

protected:
  void initStyleOption(QStyleOptionViewItem* option, const QModelIndex& index) const override
  {
    QStyledItemDelegate::initStyleOption(option, index);
    if (!option->icon.isNull())
      option->decorationSize = QSize(OrreStyle::Px(64), OrreStyle::Px(48));
  }
};

// Makes a combo's list as wide as its longest entry; the closed box may be narrower.
void WidenList(QComboBox* combo)
{
  QAbstractItemView* const view = combo->view();
  view->ensurePolished();
  view->setMinimumWidth(view->sizeHintForColumn(0) + view->verticalScrollBar()->sizeHint().width() +
                        OrreStyle::Px(12));
}

// The font that counts is known once the combo shows.
class ListWidener final : public QObject
{
public:
  explicit ListWidener(QComboBox* combo) : QObject(combo), m_combo(combo)
  {
    combo->installEventFilter(this);
  }

protected:
  bool eventFilter(QObject* object, QEvent* event) override
  {
    if (object == m_combo && event->type() == QEvent::Show)
      WidenList(m_combo);
    return QObject::eventFilter(object, event);
  }

private:
  QComboBox* m_combo;
};

const std::map<int, QPixmap>& Faces(const std::string& disc_path)
{
  static std::string s_path;
  static std::map<int, QPixmap> s_faces;
  if (s_path != disc_path)
  {
    s_path = disc_path;
    s_faces.clear();
    const auto faces = TrainerFaces::OpenDisc(disc_path);
    for (const StyleOption& option : BattleCustomizer::ModelTable())
    {
      const auto image = faces ? faces->Face(option.id) : std::nullopt;
      if (!image)
        continue;
      const QImage view(reinterpret_cast<const uchar*>(image->argb.data()), image->width,
                        image->height, QImage::Format_ARGB32);
      s_faces.emplace(option.id, QPixmap::fromImage(view));
    }
  }
  return s_faces;
}
}  // namespace

void Populate(QComboBox* combo, Table table)
{
  combo->addItem(Translate("Game default"), 0);
  bool past_tested = false;
  for (const StyleOption& option : TableEntries(table))
  {
    // Music/venue tables list tested-safe entries first; the tier change is
    // where the "here be dragons" separator goes.
    if (table != Table::Model && !past_tested && option.tier == Tier::Experimental)
    {
      combo->insertSeparator(combo->count());
      past_tested = true;
    }
    combo->addItem(OptionLabel(table, option), option.id);
  }
}

void SelectId(QComboBox* combo, int id)
{
  const QSignalBlocker blocker(combo);
  const int index = combo->findData(id);
  combo->setCurrentIndex(index >= 0 ? index : 0);
}

QLabel* MakeFacePreview(int width)
{
  auto* const label = new QLabel;
  label->setFixedSize(OrreStyle::Px(width), OrreStyle::Px(width * 3 / 4));
  label->setAlignment(Qt::AlignCenter);
  label->setWordWrap(true);  // for the note that a trainer has no picture
  return label;
}

void ShowFaces(QComboBox* combo, QLabel* preview, const std::string& disc_path)
{
  const std::map<int, QPixmap>& faces = Faces(disc_path);
  for (int i = 0; i < combo->count(); ++i)
  {
    const auto face = faces.find(combo->itemData(i).toInt());
    combo->setItemIcon(i, face == faces.end() ? QIcon() : QIcon(face->second));
  }
  // Small in the closed box, which keeps its height, and larger in the list.
  combo->setIconSize(faces.empty() ? QSize(0, 0) : QSize(OrreStyle::Px(28), OrreStyle::Px(21)));
  if (!dynamic_cast<FaceDelegate*>(combo->itemDelegate()))
  {
    combo->setItemDelegate(new FaceDelegate(combo));
    new ListWidener(combo);
  }
  if (combo->isVisible())
    WidenList(combo);

  const auto show = [combo, preview](int index) {
    const int id = combo->itemData(index).toInt();
    const qreal ratio = preview->devicePixelRatioF();
    const QPixmap face = combo->itemIcon(index).pixmap(QSize(200, 150));
    if (!face.isNull())
    {
      QPixmap scaled =
          face.scaled(preview->size() * ratio, Qt::KeepAspectRatio, Qt::SmoothTransformation);
      scaled.setDevicePixelRatio(ratio);
      preview->setPixmap(scaled);
    }
    else
    {
      preview->setText(id == 0 ? QString() : Translate("No picture on the disc"));
    }
  };
  QObject::disconnect(combo, nullptr, preview, nullptr);
  QObject::connect(combo, &QComboBox::highlighted, preview, show);
  QObject::connect(combo, &QComboBox::currentIndexChanged, preview, show);
  show(combo->currentIndex());
}
}  // namespace XDNetplay::StyleCombo
