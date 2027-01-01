// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "DolphinQt/XDNetplay/OrreStyle.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <utility>

#include <QApplication>
#include <QFontDatabase>
#include <QFontInfo>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QLinearGradient>
#include <QPaintEvent>
#include <QPainter>
#include <QPainterPath>
#include <QRadialGradient>
#include <QStyle>
#include <QVBoxLayout>

#include "Common/Config/Config.h"
#include "Common/FileUtil.h"

#include "Core/Config/MainSettings.h"

#include "UICommon/XDNetplay/Gen3Data.h"
#include "UICommon/XDNetplay/Gen3Sprites.h"
#include "UICommon/XDNetplay/TeamView.h"

namespace OrreStyle
{
namespace
{
constexpr int PICTURE_SIZE = 64;
constexpr int ICON_SIZE = 32;
// No stat bar needs more; the highest stats in play are around 450.
constexpr double STAT_BAR_FULL = 450.0;

const char* const STYLE_SHEET = R"(
QWidget { color: #FFFFFF; font-family: "ORRE_FONT"; font-size: %15px; }
QLabel { background: transparent; }
QLabel[tone="note"], QLabel[tone="context"] { color: #C4B8FF; }
QLabel[tone="note"] { font-size: %14px; }
QLabel[tone="good"] { color: #6FE08C; }
QLabel[tone="bad"] { color: #FF8C8C; }
QLabel[tone="title"] { font-size: %33px; font-weight: 700; }
QLabel[tone="name"] { font-size: %22px; font-weight: 700; }
QLabel[tone="heading"] { font-size: %19px; font-weight: 700; }
QFrame#panel { background: rgba(8, 6, 24, 168); border: 1px solid rgba(196, 184, 255, 66);
  border-radius: %16px; }
QFrame#footer { background: rgba(8, 6, 24, 168); border: none;
  border-top: 1px solid rgba(196, 184, 255, 66); }
QFrame#line { background: rgba(196, 184, 255, 66); border: none; }
QPushButton { background: rgba(58, 47, 140, 140); border: 1px solid rgba(196, 184, 255, 66);
  border-radius: %11px; padding: %8px %16px; font-weight: 700; }
QPushButton:hover { background: rgba(84, 68, 190, 170); }
QPushButton:focus { border-color: #CFC6FF; }
QPushButton:pressed { background: rgba(108, 82, 232, 184); }
QPushButton:disabled { color: rgba(196, 184, 255, 120); background: rgba(58, 47, 140, 60); }
QPushButton[primary="true"] { background: #6C52E8; border-color: #9D8BF5; }
QPushButton[primary="true"]:hover { background: #7A61F0; }
QPushButton[primary="true"]:focus { border-color: #FFFFFF; }
QPushButton[primary="true"]:disabled { background: rgba(108, 82, 232, 70); }
QLineEdit, QPlainTextEdit, QSpinBox, QComboBox { background: #120C33;
  border: 1px solid rgba(196, 184, 255, 110); border-radius: %9px; padding: %6px %10px;
  selection-background-color: #6C52E8; selection-color: #FFFFFF; }
QLineEdit:focus, QPlainTextEdit:focus, QSpinBox:focus, QComboBox:focus
  { border-color: #CFC6FF; }
QLineEdit:disabled, QSpinBox:disabled, QComboBox:disabled { color: rgba(196, 184, 255, 120); }
QComboBox QAbstractItemView { background: #1A1240; color: #FFFFFF;
  border: 1px solid rgba(196, 184, 255, 110); selection-background-color: #6C52E8;
  selection-color: #FFFFFF; outline: none; }
QComboBox::drop-down { border: none; width: %26px; }
QComboBox::down-arrow { image: url(ORRE_DOWN); width: %12px; height: %12px; }
QSpinBox { padding-right: %24px; }
QSpinBox::up-button { subcontrol-origin: padding; subcontrol-position: top right;
  border: none; background: transparent; width: %22px; height: %14px; }
QSpinBox::down-button { subcontrol-origin: padding; subcontrol-position: bottom right;
  border: none; background: transparent; width: %22px; height: %14px; }
QSpinBox::up-arrow { image: url(ORRE_UP); width: %10px; height: %10px; }
QSpinBox::down-arrow { image: url(ORRE_DOWN); width: %10px; height: %10px; }
QCheckBox { spacing: %8px; }
QCheckBox::indicator { width: %18px; height: %18px; border-radius: %5px; background: #120C33;
  border: 1px solid rgba(196, 184, 255, 170); }
QCheckBox::indicator:checked { background: #6C52E8; border-color: #CFC6FF;
  image: url(ORRE_TICK); }
QCheckBox::indicator:focus { border-color: #FFFFFF; }
QCheckBox::indicator:disabled { border-color: rgba(196, 184, 255, 70); }
QCheckBox:disabled { color: rgba(196, 184, 255, 120); }
QScrollArea, QScrollArea > QWidget > QWidget { background: transparent; border: none; }
QScrollBar:vertical { background: transparent; width: %10px; margin: 0; }
QScrollBar::handle:vertical { background: rgba(196, 184, 255, 90); border-radius: %5px;
  min-height: %30px; }
QScrollBar::add-line, QScrollBar::sub-line, QScrollBar::add-page, QScrollBar::sub-page
  { background: none; height: 0; }
QListWidget { background: #120C33; border: 1px solid rgba(196, 184, 255, 66);
  border-radius: %9px; outline: none; }
QListWidget::item { padding: %6px; }
QListWidget::item:selected { background: #6C52E8; color: #FFFFFF; }
QToolTip { color: #FFFFFF; background: #1A1240; border: 1px solid #C4B8FF; }
)";

// The bundled Figtree, or the system's font when its files are missing. Characters it lacks come
// from the system's fonts.
QString FontFamily()
{
  static const QString s_family = [] {
    const QString folder =
        QString::fromStdString(File::GetSysDirectory()) + QStringLiteral("XDNetplay/Look/");
    const int regular =
        QFontDatabase::addApplicationFont(folder + QStringLiteral("Figtree-Regular.ttf"));
    const int bold = QFontDatabase::addApplicationFont(folder + QStringLiteral("Figtree-Bold.ttf"));
    const QStringList families = QFontDatabase::applicationFontFamilies(regular);
    return regular < 0 || bold < 0 || families.isEmpty() ? QApplication::font().family() :
                                                           families.front();
  }();
  return s_family;
}

// Fills in the font, the picture files and replaces each %N with N design pixels.
QString ScaledStyleSheet()
{
  // Style sheets can only draw small pictures from files.
  const QString folder = QString::fromStdString(File::GetSysDirectory() + "XDNetplay/Look/");
  QString source = QString::fromUtf8(STYLE_SHEET);
  source.replace(QStringLiteral("ORRE_FONT"), FontFamily());
  for (const char* const name : {"down", "up", "tick"})
  {
    source.replace(QStringLiteral("url(ORRE_%1)").arg(QString::fromUtf8(name).toUpper()),
                   QStringLiteral("url(\"%1%2.png\")").arg(folder, QString::fromUtf8(name)));
  }
  QString out;
  out.reserve(source.size());
  for (qsizetype i = 0; i < source.size(); ++i)
  {
    if (source[i] != QLatin1Char('%'))
    {
      out += source[i];
      continue;
    }
    int value = 0;
    while (i + 1 < source.size() && source[i + 1].isDigit())
      value = value * 10 + source[++i].digitValue();
    out += QString::number(Px(value));
  }
  return out;
}

QColor TypeColor(const QString& type)
{
  static const std::map<QString, QColor> s_colors{
      {QStringLiteral("Normal"), {0xDD, 0xD8, 0xC4}},
      {QStringLiteral("Fighting"), {0xFF, 0x9A, 0x82}},
      {QStringLiteral("Flying"), {0xB5, 0xC4, 0xFF}},
      {QStringLiteral("Poison"), {0xE2, 0x9A, 0xF0}},
      {QStringLiteral("Ground"), {0xEB, 0xC9, 0x7C}},
      {QStringLiteral("Rock"), {0xD9, 0xC4, 0x8A}},
      {QStringLiteral("Bug"), {0xC3, 0xDB, 0x5E}},
      {QStringLiteral("Ghost"), {0xBE, 0xA6, 0xF0}},
      {QStringLiteral("Steel"), {0xC9, 0xCC, 0xE0}},
      {QStringLiteral("Fire"), {0xFF, 0xA6, 0x5C}},
      {QStringLiteral("Water"), {0x7D, 0xB4, 0xFF}},
      {QStringLiteral("Grass"), {0x86, 0xDD, 0x84}},
      {QStringLiteral("Electric"), {0xFF, 0xD9, 0x5A}},
      {QStringLiteral("Psychic"), {0xFF, 0x8F, 0xB6}},
      {QStringLiteral("Ice"), {0x9F, 0xE3, 0xEE}},
      {QStringLiteral("Dragon"), {0xA9, 0x9B, 0xFF}},
      {QStringLiteral("Dark"), {0xD3, 0xBD, 0xAD}},
  };
  const auto it = s_colors.find(type);
  return it != s_colors.end() ? it->second : Colors::LILAC;
}

QStringList ToStringList(const std::vector<std::string>& values)
{
  QStringList out;
  for (const std::string& value : values)
    out << QString::fromStdString(value);
  return out;
}

QImage ToQImage(const XDNetplay::Gen3Sprites::Image& image)
{
  QImage out(image.width, image.height, QImage::Format_ARGB32);
  for (int y = 0; y < image.height; ++y)
  {
    std::memcpy(out.scanLine(y), &image.argb[static_cast<size_t>(y) * image.width],
                static_cast<size_t>(image.width) * sizeof(u32));
  }
  return out;
}

struct Picture
{
  QImage image;
  int bottom = 0;
};

// Everything read from one ROM. Choosing another ROM starts over. GUI thread only.
struct PictureCache
{
  std::string path;
  std::optional<XDNetplay::Gen3Sprites> sprites;
  std::map<int, Picture> front;
  std::map<int, QImage> icons;
};

PictureCache& Pictures()
{
  static PictureCache s_cache;
  std::string path = Config::Get(Config::MAIN_GBA_ROM_PATHS[1]);
  if (path.empty() || !File::Exists(path))
    path = Config::Get(Config::MAIN_GBA_ROM_PATHS[2]);
  if (path != s_cache.path)
  {
    s_cache = {};
    s_cache.path = path;
    s_cache.sprites = XDNetplay::Gen3Sprites::OpenFile(path);
  }
  return s_cache;
}

// Draws one line of type names on dark plates and returns the x after the last one.
int DrawTypes(QPainter& p, int x, int center_y, const QStringList& types)
{
  const QFont font = Font(12.5, true);
  const QFontMetrics metrics(font);
  p.setFont(font);
  for (const QString& type : types)
  {
    const int width = metrics.horizontalAdvance(type) + Px(16);
    const int height = metrics.height() + Px(4);
    const QRect plate(x, center_y - height / 2, width, height);
    p.setPen(Qt::NoPen);
    p.setBrush(Colors::TYPE_PLATE);
    p.drawRoundedRect(plate, Px(7), Px(7));
    p.setPen(TypeColor(type));
    p.drawText(plate, Qt::AlignCenter, type);
    x += width + Px(5);
  }
  return x;
}

int TypesWidth(const QStringList& types)
{
  const QFontMetrics metrics(Font(12.5, true));
  int width = 0;
  for (const QString& type : types)
    width += metrics.horizontalAdvance(type) + Px(21);
  return width;
}

void DrawMark(QPainter& p, const QRect& rect, bool ok)
{
  p.setPen(Qt::NoPen);
  p.setBrush(ok ? Colors::OK_MARK : Colors::BAD_MARK);
  p.drawEllipse(rect);
  QPainterPath path;
  const auto at = [&rect](double x, double y) {
    return QPointF(rect.left() + rect.width() * x, rect.top() + rect.height() * y);
  };
  if (ok)
  {
    path.moveTo(at(0.30, 0.52));
    path.lineTo(at(0.44, 0.66));
    path.lineTo(at(0.71, 0.36));
  }
  else
  {
    path.moveTo(at(0.35, 0.35));
    path.lineTo(at(0.65, 0.65));
    path.moveTo(at(0.65, 0.35));
    path.lineTo(at(0.35, 0.65));
  }
  p.setBrush(Qt::NoBrush);
  p.setPen(QPen(Qt::white, rect.width() * 0.1, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
  p.drawPath(path);
}

// The picture with its feet on `feet`, over a shadow.
void DrawOnFloor(QPainter& p, int species, const QPoint& feet, int size)
{
  int bottom = 0;
  const QImage image = FrontPicture(species, &bottom);
  if (image.isNull())
    return;
  p.setPen(Qt::NoPen);
  p.setBrush(QColor(5, 3, 18, 158));
  p.drawEllipse(QPointF(feet), size * 0.33, size * 0.06);
  const int top = feet.y() + size / 32 - size * bottom / PICTURE_SIZE;
  p.drawImage(QRect(feet.x() - size / 2, top, size, size), image);
}

QFrame* MakeLine()
{
  auto* line = new QFrame;
  line->setObjectName(QStringLiteral("line"));
  line->setFixedHeight(1);
  return line;
}
}  // namespace

int Px(double size)
{
  // Against the 13 px standard text of the system the sizes were drawn on.
  static const double s_scale =
      std::clamp(QFontInfo(QApplication::font()).pixelSize() / 13.0, 0.92, 2.0);
  return std::max(1, static_cast<int>(std::lround(size * s_scale)));
}

QFont Font(double size, bool strong)
{
  QFont font = QApplication::font();
  font.setFamily(FontFamily());
  font.setPixelSize(Px(size));
  font.setWeight(strong ? QFont::Bold : QFont::Normal);
  return font;
}

const XDNetplay::Gen3Data* GameData()
{
  static const std::optional<XDNetplay::Gen3Data> s_data = XDNetplay::Gen3Data::LoadBundled();
  return s_data ? &*s_data : nullptr;
}

QImage FrontPicture(int species, int* bottom)
{
  PictureCache& cache = Pictures();
  if (!cache.sprites || species <= 0)
    return {};
  const auto [it, added] = cache.front.try_emplace(species);
  if (added)
  {
    if (const auto image = cache.sprites->FrontPicture(species))
      it->second = {ToQImage(*image), image->bottom};
  }
  if (bottom)
    *bottom = it->second.bottom;
  return it->second.image;
}

QImage Icon(int species)
{
  PictureCache& cache = Pictures();
  if (!cache.sprites || species <= 0)
    return {};
  const auto [it, added] = cache.icons.try_emplace(species);
  if (added)
  {
    if (const auto image = cache.sprites->Icon(species))
      it->second = ToQImage(*image);
  }
  return it->second;
}

Backdrop::Backdrop(QWidget* parent) : QWidget(parent)
{
  setStyleSheet(ScaledStyleSheet());
}

void Backdrop::paintEvent(QPaintEvent*)
{
  const qreal ratio = devicePixelRatioF();
  const QSize pixels = size() * ratio;
  if (m_image.size() != pixels)
  {
    m_image = QImage(pixels, QImage::Format_RGB32);
    m_image.setDevicePixelRatio(ratio);
    QPainter p(&m_image);
    p.setRenderHint(QPainter::Antialiasing);
    const double w = width();
    const double h = height();

    QLinearGradient base(0, 0, 0, h);
    base.setColorAt(0, Colors::TOP);
    base.setColorAt(1, Colors::BOTTOM);
    p.fillRect(rect(), base);
    const auto glow = [&](double x, double y, double radius, int alpha) {
      QRadialGradient gradient(QPointF(w * x, h * y), radius);
      QColor color = Colors::INDIGO;
      color.setAlpha(alpha);
      gradient.setColorAt(0, color);
      color.setAlpha(0);
      gradient.setColorAt(1, color);
      p.fillRect(rect(), gradient);
    };
    glow(0.30, 0.58, std::max(w, h) * 0.38, 76);
    glow(0.80, 0.06, std::max(w, h) * 0.32, 51);

    // The floor: lines fan out from the horizon and fade toward it.
    const double horizon = h * 0.64;
    const double floor = h - horizon;
    QLinearGradient fade(0, horizon, 0, h);
    QColor line = Colors::LILAC;
    line.setAlpha(0);
    fade.setColorAt(0, line);
    line.setAlpha(33);
    fade.setColorAt(0.35, line);
    fade.setColorAt(1, line);
    p.setPen(QPen(QBrush(fade), 1.0));
    for (int i = -14; i <= 14; ++i)
      p.drawLine(QPointF(w * (0.5 + i * 0.042), horizon), QPointF(w * (0.5 + i * 0.21), h));
    for (int i = 0; i < 9; ++i)
    {
      const double y = horizon + floor * std::pow(i / 8.5, 2.1);
      p.drawLine(QPointF(0, y), QPointF(w, y));
    }
  }
  QPainter p(this);
  p.drawImage(QPoint(0, 0), m_image);
}

MenuRow::MenuRow(const QString& title, const QString& detail, QWidget* parent)
    : NonDefaultQPushButton(title, parent)
{
  setCursor(Qt::PointingHandCursor);
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  setAttribute(Qt::WA_Hover);
  SetDetail(detail);
}

void MenuRow::SetDetail(const QString& detail, Tone tone)
{
  m_detail = detail;
  m_tone = tone;
  setAccessibleDescription(detail);
  update();
}

void MenuRow::SetMark(std::optional<bool> ok)
{
  m_mark = ok;
  update();
}

void MenuRow::SetTag(const QString& tag)
{
  m_tag = tag;
  update();
}

void MenuRow::SetIcons(const std::vector<int>& species)
{
  m_icons = species;
  update();
}

void MenuRow::SetPicture(int species)
{
  m_picture = species;
  updateGeometry();
  update();
}

void MenuRow::SetTypes(const QStringList& types)
{
  m_types = types;
  update();
}

void MenuRow::SetRightText(const QString& text)
{
  m_right_text = text;
  update();
}

void MenuRow::SetControl(QWidget* control)
{
  m_control = control;
  auto* layout = new QHBoxLayout(this);
  layout->setContentsMargins(0, 0, Px(14), 0);
  layout->addStretch(1);
  layout->addWidget(control, 0, Qt::AlignVCenter);
}

int MenuRow::RowHeight() const
{
  const int text = QFontMetrics(Font(17, true)).height() + QFontMetrics(Font(14)).height();
  return std::max(text + Px(20), m_picture != 0 ? Px(76) : 0);
}

QSize MenuRow::sizeHint() const
{
  return {Px(480), RowHeight()};
}

QSize MenuRow::minimumSizeHint() const
{
  return {Px(300), RowHeight()};
}

void MenuRow::paintEvent(QPaintEvent*)
{
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  const bool enabled = isEnabled();
  const bool selected =
      enabled && (isChecked() || isDown() || hasFocus() || (!isCheckable() && underMouse()));
  const QRectF body = QRectF(rect()).adjusted(0.75, 0.75, -0.75, -0.75);
  QColor fill = selected ? Colors::ROW_SELECTED : Colors::ROW;
  if (!selected && underMouse() && enabled)
    fill.setAlpha(190);
  p.setBrush(fill);
  p.setPen(selected ? QPen(Colors::ROW_SELECTED_BORDER, 1.5) : QPen(Qt::NoPen));
  p.drawRoundedRect(body, Px(13), Px(13));
  if (!enabled)
    p.setOpacity(0.5);

  int left = Px(18);
  int right = width() - Px(18);
  const int middle = height() / 2;

  if (m_picture != 0)
  {
    const int size = std::min(height() - Px(6), Px(72));
    left = Px(10);
    p.drawImage(QRect(left, middle - size / 2, size, size), FrontPicture(m_picture));
    left += size + Px(12);
  }
  if (m_control && !m_control->isHidden())
    right = m_control->x() - Px(12);
  if (m_mark)
  {
    const int size = Px(24);
    DrawMark(p, QRect(right - size, middle - size / 2, size, size), *m_mark);
    right -= size + Px(14);
  }
  if (!m_icons.empty())
  {
    // Smaller icons before the name is squeezed out.
    const int count = static_cast<int>(m_icons.size());
    const int size = std::min(Px(46), (right - left) * 6 / 10 / std::max(count, 6));
    for (int i = count - 1; i >= 0; --i)
    {
      right -= size;
      p.drawImage(QRect(right, middle - size / 2 - Px(2), size, size), OrreStyle::Icon(m_icons[i]));
    }
    right -= Px(10);
  }
  if (!m_right_text.isEmpty())
  {
    const QFont font = Font(15);
    const int width =
        std::min(QFontMetrics(font).horizontalAdvance(m_right_text) + Px(4), (right - left) / 3);
    p.setFont(font);
    p.setPen(Qt::white);
    p.drawText(QRect(right - width, 0, width, height()), Qt::AlignVCenter | Qt::AlignRight,
               QFontMetrics(font).elidedText(m_right_text, Qt::ElideRight, width));
    right -= width + Px(12);
  }

  const QFont title_font = Font(17, true);
  const QFont detail_font = Font(14);
  const QFontMetrics title_metrics(title_font);
  const QFontMetrics detail_metrics(detail_font);
  const int detail_height = m_detail.isEmpty() ? 0 : detail_metrics.height() + Px(1);
  const int top = middle - (title_metrics.height() + detail_height) / 2;

  const QFont tag_font = Font(12.5, true);
  const int tag_width =
      m_tag.isEmpty() ? 0 : QFontMetrics(tag_font).horizontalAdvance(m_tag) + Px(18);
  const int extras =
      (tag_width ? tag_width + Px(9) : 0) + (m_types.isEmpty() ? 0 : TypesWidth(m_types) + Px(9));
  const QString title =
      title_metrics.elidedText(text(), Qt::ElideRight, std::max(Px(60), right - left - extras));
  p.setFont(title_font);
  p.setPen(Qt::white);
  p.drawText(left, top + title_metrics.ascent(), title);
  int after = left + title_metrics.horizontalAdvance(title) + Px(9);
  const int title_middle = top + title_metrics.height() / 2;
  if (tag_width)
  {
    const int tag_height = QFontMetrics(tag_font).height() + Px(4);
    const QRect tag(after, title_middle - tag_height / 2, tag_width, tag_height);
    p.setPen(Qt::NoPen);
    p.setBrush(Colors::TAG);
    p.drawRoundedRect(tag, Px(8), Px(8));
    p.setPen(Qt::white);
    p.setFont(tag_font);
    p.drawText(tag, Qt::AlignCenter, m_tag);
    after += tag_width + Px(9);
  }
  DrawTypes(p, after, title_middle, m_types);

  if (!m_detail.isEmpty())
  {
    p.setFont(detail_font);
    // Red and green are too weak on the selected row; the mark still shows the result there.
    if (selected)
      p.setPen(Colors::LILAC_ON_SELECTED);
    else
      p.setPen(m_tone == Tone::Bad  ? Colors::BAD :
               m_tone == Tone::Good ? Colors::GOOD :
                                      Colors::LILAC);
    p.drawText(left, top + title_metrics.height() + Px(1) + detail_metrics.ascent(),
               detail_metrics.elidedText(m_detail, Qt::ElideRight, right - left));
  }
}

TeamStage::TeamStage(QWidget* parent) : QWidget(parent)
{
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}

void TeamStage::SetTeam(std::vector<int> species)
{
  m_species = std::move(species);
  update();
}

void TeamStage::paintEvent(QPaintEvent*)
{
  if (m_species.empty())
    return;
  const int slot = width() / std::max<int>(6, static_cast<int>(m_species.size()));
  const int size = std::min({slot, height() - Px(8), PICTURE_SIZE * 2});
  // Too little room left under the rows: no stage rather than a tiny one.
  if (size < 48)
    return;
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  for (size_t i = 0; i < m_species.size(); ++i)
  {
    DrawOnFloor(p, m_species[i],
                QPoint(static_cast<int>(i) * slot + slot / 2, height() - Px(4) - size / 16), size);
  }
}

TeamLines::TeamLines(QWidget* parent) : QWidget(parent)
{
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
}

int TeamLines::LineHeight() const
{
  return std::max(QFontMetrics(Font(16, true)).height() + QFontMetrics(Font(14)).height() + Px(10),
                  Px(56));
}

void TeamLines::SetTeam(const std::vector<XDNetplay::TeamMonView>& mons)
{
  m_lines.clear();
  QStringList spoken;
  for (const XDNetplay::TeamMonView& mon : mons)
  {
    m_lines.push_back({mon.species, QString::fromStdString(mon.name), ToStringList(mon.types),
                       QString::fromStdString(mon.item)});
    spoken << m_lines.back().name + QStringLiteral(", ") + m_lines.back().item;
  }
  setAccessibleName(spoken.join(QStringLiteral("; ")));
  updateGeometry();
  update();
}

QSize TeamLines::sizeHint() const
{
  return {Px(360), LineHeight() * static_cast<int>(m_lines.size())};
}

QSize TeamLines::minimumSizeHint() const
{
  return {Px(260), sizeHint().height()};
}

void TeamLines::paintEvent(QPaintEvent*)
{
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  const int line_height = LineHeight();
  const QFont name_font = Font(16, true);
  const QFont item_font = Font(14);
  const QFontMetrics name_metrics(name_font);
  const QFontMetrics item_metrics(item_font);
  int y = 0;
  for (const Line& line : m_lines)
  {
    const int size = line_height;
    const QImage image = FrontPicture(line.species);
    const int left = image.isNull() ? 0 : size + Px(10);
    p.drawImage(QRect(0, y, size, size), image);
    const int top = y + (line_height - name_metrics.height() - item_metrics.height()) / 2;
    const QString name =
        name_metrics.elidedText(line.name, Qt::ElideRight,
                                std::max(Px(60), width() - left - TypesWidth(line.types) - Px(9)));
    p.setFont(name_font);
    p.setPen(Qt::white);
    p.drawText(left, top + name_metrics.ascent(), name);
    DrawTypes(p, left + name_metrics.horizontalAdvance(name) + Px(9),
              top + name_metrics.height() / 2, line.types);
    p.setFont(item_font);
    p.setPen(Colors::LILAC);
    p.drawText(left, top + name_metrics.height() + item_metrics.ascent(), line.item);
    y += line_height;
  }
}

MonDetails::MonDetails(QWidget* parent) : QWidget(parent)
{
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
}

void MonDetails::SetMon(const XDNetplay::TeamMonView* mon)
{
  m_species = mon ? mon->species : 0;
  m_name.clear();
  m_level.clear();
  m_types.clear();
  m_facts.clear();
  m_stats = {};
  if (mon)
  {
    m_name = QString::fromStdString(mon->name);
    m_level = tr("Level %1").arg(mon->level);
    m_types = ToStringList(mon->types);
    m_stats = mon->stats;
    const std::array<QString, 6> stat_names{tr("HP"),      tr("Attack"),  tr("Defense"),
                                            tr("Sp. Atk"), tr("Sp. Def"), tr("Speed")};
    QString nature = QString::fromStdString(mon->nature);
    if (mon->nature_plus >= 0 && mon->nature_minus >= 0)
    {
      nature += QStringLiteral(" (+%1, -%2)")
                    .arg(stat_names[mon->nature_plus], stat_names[mon->nature_minus]);
    }
    m_facts = {{tr("Item"), QString::fromStdString(mon->item)},
               {tr("Ability"), QString::fromStdString(mon->ability)},
               {tr("Nature"), nature}};
    for (size_t i = 0; i < mon->moves.size(); ++i)
      m_facts.emplace_back(i == 0 ? tr("Moves") : QString{}, QString::fromStdString(mon->moves[i]));
  }
  setAccessibleName(m_name);
  updateGeometry();
  update();
}

QSize MonDetails::sizeHint() const
{
  const int line = QFontMetrics(Font(14)).height() + Px(4);
  return {Px(360), Px(128) + Px(10) + line * static_cast<int>(m_facts.size() + 6) + Px(12)};
}

QSize MonDetails::minimumSizeHint() const
{
  return {Px(220), sizeHint().height()};
}

void MonDetails::paintEvent(QPaintEvent*)
{
  if (m_name.isEmpty())
    return;
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);

  int left = 0;
  if (!FrontPicture(m_species).isNull())
  {
    // Smaller when large text needs the room.
    const int name_width = QFontMetrics(Font(23, true)).horizontalAdvance(m_name) + Px(4);
    const int size = std::clamp(width() - name_width - Px(16), Px(72), Px(128));
    DrawOnFloor(p, m_species, QPoint(size / 2, Px(118)), size);
    left = size + Px(16);
  }
  const QFontMetrics name_metrics(Font(23, true));
  p.setFont(Font(23, true));
  p.setPen(Qt::white);
  p.drawText(left, Px(28) + name_metrics.ascent(),
             name_metrics.elidedText(m_name, Qt::ElideRight, width() - left));
  const int types_y = Px(28) + name_metrics.height() + Px(14);
  DrawTypes(p, left, types_y, m_types);
  p.setFont(Font(14));
  p.setPen(Colors::LILAC);
  const QFontMetrics metrics(Font(14));
  p.drawText(left, types_y + Px(14) + metrics.ascent(), m_level);

  const int line = metrics.height() + Px(4);
  const int value_x = Px(76);
  int y = Px(138);
  for (const auto& [label, value] : m_facts)
  {
    p.setPen(Colors::LILAC);
    p.drawText(0, y + metrics.ascent(), label);
    p.setPen(Qt::white);
    p.drawText(value_x, y + metrics.ascent(),
               metrics.elidedText(value, Qt::ElideRight, width() - value_x));
    y += line;
  }
  y += Px(12);
  const std::array<QString, 6> stat_names{tr("HP"),      tr("Attack"),  tr("Defense"),
                                          tr("Sp. Atk"), tr("Sp. Def"), tr("Speed")};
  const int number_right = value_x + metrics.horizontalAdvance(QStringLiteral("000"));
  for (size_t i = 0; i < m_stats.size(); ++i)
  {
    p.setPen(Colors::LILAC);
    p.drawText(0, y + metrics.ascent(), stat_names[i]);
    p.setPen(Qt::white);
    const QString number = QString::number(m_stats[i]);
    p.drawText(number_right - metrics.horizontalAdvance(number), y + metrics.ascent(), number);
    const QRectF track(number_right + Px(12), y + metrics.height() / 2.0 - Px(3),
                       width() - number_right - Px(12), Px(7));
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(196, 184, 255, 41));
    p.drawRoundedRect(track, track.height() / 2, track.height() / 2);
    QRectF bar = track;
    bar.setWidth(track.width() * std::min(1.0, m_stats[i] / STAT_BAR_FULL));
    p.setBrush(Colors::BAR);
    p.drawRoundedRect(bar, track.height() / 2, track.height() / 2);
    y += line;
  }
}

Mark::Mark(QWidget* parent) : QWidget(parent)
{
  setFixedSize(Px(24), Px(24));
}

void Mark::SetOk(bool ok)
{
  m_ok = ok;
  setAccessibleName(ok ? tr("Ready") : tr("Missing"));
  update();
}

void Mark::paintEvent(QPaintEvent*)
{
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  DrawMark(p, rect().adjusted(0, 0, -1, -1), m_ok);
}

QLabel* MakeHeading(const QString& text)
{
  auto* label = new QLabel(text);
  label->setProperty("tone", QStringLiteral("heading"));
  return label;
}

QFrame* MakePanel(const QString& title, QVBoxLayout** content, QLabel** heading)
{
  auto* panel = new QFrame;
  panel->setObjectName(QStringLiteral("panel"));
  auto* layout = new QVBoxLayout(panel);
  layout->setContentsMargins(Px(22), Px(18), Px(22), Px(18));
  layout->setSpacing(Px(10));
  auto* label = MakeHeading(title);
  layout->addWidget(label);
  layout->addWidget(MakeLine());
  if (heading)
    *heading = label;
  *content = layout;
  return panel;
}

QLabel* MakeNote(const QString& text)
{
  auto* label = new QLabel(text);
  label->setProperty("tone", QStringLiteral("note"));
  label->setWordWrap(true);
  // With the default policy a tight layout clips the last lines of wrapped text. Minimum makes the
  // size hint binding.
  label->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Minimum);
  return label;
}

void SetTone(QLabel* label, MenuRow::Tone tone)
{
  label->setProperty("tone", tone == MenuRow::Tone::Good ? QStringLiteral("good") :
                             tone == MenuRow::Tone::Bad  ? QStringLiteral("bad") :
                                                           QStringLiteral("context"));
  label->style()->unpolish(label);
  label->style()->polish(label);
}

void MakePrimary(QPushButton* button)
{
  button->setProperty("primary", true);
}

QWidget* MakePage(const QString& title, QWidget* content, const std::vector<QWidget*>& footer,
                  QLabel** title_label, QLabel** context_label)
{
  auto* page = new QWidget;
  auto* layout = new QVBoxLayout(page);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(0);
  const int side = Px(36);

  auto* header = new QHBoxLayout;
  header->setContentsMargins(side, Px(22), side, Px(14));
  auto* title_widget = new QLabel(title);
  title_widget->setProperty("tone", QStringLiteral("title"));
  auto* context = new QLabel;
  context->setProperty("tone", QStringLiteral("context"));
  header->addWidget(title_widget);
  header->addStretch(1);
  header->addWidget(context, 0, Qt::AlignBottom);
  layout->addLayout(header);

  auto* middle = new QVBoxLayout;
  middle->setContentsMargins(side, 0, side, Px(16));
  middle->addWidget(content);
  layout->addLayout(middle, 1);

  auto* bar = new QFrame;
  bar->setObjectName(QStringLiteral("footer"));
  auto* bar_layout = new QHBoxLayout(bar);
  bar_layout->setContentsMargins(side, Px(14), side, Px(14));
  bar_layout->setSpacing(Px(10));
  for (QWidget* widget : footer)
  {
    if (widget)
      bar_layout->addWidget(widget);
    else
      bar_layout->addStretch(1);
  }
  layout->addWidget(bar);

  if (title_label)
    *title_label = title_widget;
  if (context_label)
    *context_label = context;
  return page;
}
}  // namespace OrreStyle
