// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <optional>
#include <string>
#include <vector>

#include <QColor>
#include <QImage>
#include <QLabel>
#include <QString>
#include <QStringList>
#include <QWidget>

#include "DolphinQt/QtUtils/NonDefaultQPushButton.h"

class QFrame;
class QVBoxLayout;

namespace XDNetplay
{
class Gen3Data;
struct TeamMonView;
}  // namespace XDNetplay

// The look of OrreLink's own windows: one set of colours and sizes, and the few widgets they
// share. Dolphin's windows keep their own look, because the style sheet sits on the Backdrop
// inside a window and never on the window itself.
namespace OrreStyle
{
namespace Colors
{
inline const QColor TOP{0x0E, 0x0A, 0x26};
inline const QColor BOTTOM{0x2C, 0x1E, 0x70};
inline const QColor INDIGO{0x6C, 0x52, 0xE8};
inline const QColor LILAC{0xC4, 0xB8, 0xFF};
inline const QColor LILAC_ON_SELECTED{0xE4, 0xDD, 0xFF};
inline const QColor ROW{58, 47, 140, 133};
inline const QColor ROW_SELECTED{108, 82, 232, 184};
inline const QColor ROW_SELECTED_BORDER{0xCF, 0xC6, 0xFF};
inline const QColor PANEL{8, 6, 24, 168};
inline const QColor LINE{196, 184, 255, 66};
inline const QColor GOOD{0x6F, 0xE0, 0x8C};
inline const QColor BAD{0xFF, 0x8C, 0x8C};
inline const QColor WARN{0xFF, 0xD0, 0x70};
inline const QColor OK_MARK{0x25, 0x8F, 0x46};
inline const QColor BAD_MARK{0xC2, 0x3B, 0x41};
inline const QColor TAG{0x2F, 0x74, 0xCC};
inline const QColor TYPE_PLATE{0x12, 0x0C, 0x33};
inline const QColor BAR{0x9D, 0x8B, 0xF5};
}  // namespace Colors

// A design size in pixels, grown or shrunk with the system's text size.
int Px(double size);
QFont Font(double size, bool strong = false);

// Game data and pictures, loaded once. Pictures come from the configured Emerald ROM; a null
// image means there is none, and the screens then show names only.
const XDNetplay::Gen3Data* GameData();
QImage FrontPicture(int species, int* bottom = nullptr);
QImage Icon(int species);

// Paints the gradient, glows and floor grid, and carries the style sheet for what is on it.
class Backdrop final : public QWidget
{
public:
  explicit Backdrop(QWidget* parent = nullptr);

protected:
  void paintEvent(QPaintEvent* event) override;

private:
  QImage m_image;
};

// A list row: a title, a line of detail and optional extras. Also a real button, so keyboard,
// focus and screen readers work as usual.
class MenuRow final : public NonDefaultQPushButton
{
public:
  explicit MenuRow(const QString& title, const QString& detail = {}, QWidget* parent = nullptr);

  enum class Tone
  {
    Plain,
    Good,
    Bad,
  };
  void SetDetail(const QString& detail, Tone tone = Tone::Plain);
  void SetMark(std::optional<bool> ok);
  void SetTag(const QString& tag);
  void SetIcons(const std::vector<int>& species);
  void SetPicture(int species);
  void SetTypes(const QStringList& types);
  void SetRightText(const QString& text);
  // Puts a control at the right end of the row.
  void SetControl(QWidget* control);

  QSize sizeHint() const override;
  QSize minimumSizeHint() const override;

protected:
  void paintEvent(QPaintEvent* event) override;

private:
  int RowHeight() const;

  QString m_detail;
  Tone m_tone = Tone::Plain;
  std::optional<bool> m_mark;
  QString m_tag;
  std::vector<int> m_icons;
  int m_picture = 0;
  QStringList m_types;
  QString m_right_text;
  QWidget* m_control = nullptr;
};

// The team on the floor grid, each with a shadow under its feet.
class TeamStage final : public QWidget
{
public:
  explicit TeamStage(QWidget* parent = nullptr);
  void SetTeam(std::vector<int> species);
  QSize minimumSizeHint() const override { return {0, 0}; }

protected:
  void paintEvent(QPaintEvent* event) override;

private:
  std::vector<int> m_species;
};

// Six lines with picture, name, types and item.
class TeamLines final : public QWidget
{
public:
  explicit TeamLines(QWidget* parent = nullptr);
  void SetTeam(const std::vector<XDNetplay::TeamMonView>& mons);
  QSize sizeHint() const override;
  QSize minimumSizeHint() const override;

protected:
  void paintEvent(QPaintEvent* event) override;

private:
  struct Line
  {
    int species;
    QString name;
    QStringList types;
    QString item;
  };
  int LineHeight() const;
  std::vector<Line> m_lines;
};

// One Pokemon in full: picture, types, item, ability, nature, moves and stats.
class MonDetails final : public QWidget
{
public:
  explicit MonDetails(QWidget* parent = nullptr);
  void SetMon(const XDNetplay::TeamMonView* mon);
  QSize sizeHint() const override;
  QSize minimumSizeHint() const override;

protected:
  void paintEvent(QPaintEvent* event) override;

private:
  int m_species = 0;
  QString m_name;
  QString m_level;
  QStringList m_types;
  std::vector<std::pair<QString, QString>> m_facts;
  std::array<int, 6> m_stats{};
};

// A tick or a cross in a circle.
class Mark final : public QWidget
{
public:
  explicit Mark(QWidget* parent = nullptr);
  void SetOk(bool ok);

protected:
  void paintEvent(QPaintEvent* event) override;

private:
  bool m_ok = false;
};

// A dark rounded panel with a heading and a line under it.
QFrame* MakePanel(const QString& title, QVBoxLayout** content, QLabel** heading = nullptr);
QLabel* MakeHeading(const QString& text);
// Small lilac text that wraps.
QLabel* MakeNote(const QString& text);
// Gives a label one of the status colours.
void SetTone(QLabel* label, MenuRow::Tone tone);
// The big indigo button; use one per area.
void MakePrimary(QPushButton* button);

// A page: title and short context on top, `content` in the middle, a footer bar below.
// `footer` widgets sit left; nullptr adds the stretch.
QWidget* MakePage(const QString& title, QWidget* content, const std::vector<QWidget*>& footer,
                  QLabel** title_label = nullptr, QLabel** context_label = nullptr);
}  // namespace OrreStyle
