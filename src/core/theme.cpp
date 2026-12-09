#include "core/theme.h"

#include "core/ui.h"

#include <QApplication>
#include <QFile>
#include <QGuiApplication>
#include <QPainter>
#include <QPalette>
#include <QPixmap>
#include <QStyle>
#include <QStyleFactory>
#include <QStyleHints>
#include <QSvgRenderer>

#include <algorithm>

namespace skg {

const QString Theme::kSettingMode = QStringLiteral("ui/theme");

namespace {

// The tokens. Every text colour is at least 4.5:1 on the backgrounds it is
// drawn on (tests/tst_theme.cpp lists the pairs and checks them).
//
//   bg, surface, surface2    the window, a card, a card's header row
//   border, fieldBorder      lines; the frame of a field or an outline button
//   text, strong, muted      body text, headings, secondary text
//   accent, accentHover      filled controls (with onAccent text on them)
//   accentText               the accent as text or a line on a surface
//   indigo                   Home's sidebar entry when it is the current one
//   side, sideHover, sideLine, sideText, sideMuted, sideCard   the sidebar
//   field, disabledBg, grid, link, tip, tipText, tipBorder
//   tabStrip, tabStripBorder, tab, tabText    the step tabs of a page
//   okBg/okText, warnBg/warnText, dangerBg/dangerText, infoBg/infoText,
//   neutralBg/neutralText    pills, banners and tiles of each state
//   success                  the "Next" button's fill (white text)
//   bannerBg, bannerText, bannerBorder        Home's next-step line
//   heroFrom, heroTo, heroText, heroMuted     Home's study band
//   inverse, onInverse       the dark button (light on the dark scheme)
//   orange                   the stripe of the waveform module on Home
const QHash<QString, QString> &lightTokens() {
  static const QHash<QString, QString> t = {
      {"bg", "#f4f7f9"},           {"surface", "#ffffff"},
      {"surface2", "#f8fafc"},     {"border", "#e2e8f0"},
      {"fieldBorder", "#cbd5e1"},  {"text", "#334155"},
      {"strong", "#0f172a"},       {"muted", "#5e6e82"},
      {"accent", "#2563eb"},       {"accentHover", "#1d4ed8"},
      {"accentText", "#2563eb"},   {"onAccent", "#ffffff"},
      {"indigo", "#4f46e5"},       {"side", "#0f172a"},
      {"sideHover", "#1e293b"},    {"sideLine", "#1e293b"},
      {"sideText", "#cbd5e1"},     {"sideMuted", "#94a3b8"},
      {"sideCard", "#1e293b"},     {"field", "#ffffff"},
      {"disabledBg", "#f1f5f9"},   {"grid", "#e2e8f0"},
      {"link", "#2563eb"},         {"mode", "light"},
      {"tip", "#0f172a"},          {"tipText", "#f8fafc"},
      {"tipBorder", "#0f172a"},    {"tabStrip", "#e2e8f0"},
      {"tabStripBorder", "#cbd5e1"}, {"tab", "#cbd5e1"},
      {"tabText", "#475569"},      {"okBg", "#ecfdf5"},
      {"okText", "#047857"},       {"warnBg", "#fff7ed"},
      {"warnText", "#9a3412"},     {"dangerBg", "#fef2f2"},
      {"dangerText", "#b91c1c"},   {"infoBg", "#eff6ff"},
      {"infoText", "#1d4ed8"},     {"neutralBg", "#f1f5f9"},
      {"neutralText", "#475569"},  {"success", "#047857"},
      {"bannerBg", "#e0e7ff"},     {"bannerText", "#3730a3"},
      {"bannerBorder", "#c7d2fe"}, {"heroFrom", "#1e3a8a"},
      {"heroTo", "#4f46e5"},       {"heroText", "#ffffff"},
      {"heroMuted", "#e0e7ff"},    {"inverse", "#0f172a"},
      {"onInverse", "#ffffff"},    {"orange", "#ea580c"}};
  return t;
}

const QHash<QString, QString> &darkTokens() {
  static const QHash<QString, QString> t = {
      {"bg", "#0f172a"},           {"surface", "#162032"},
      {"surface2", "#1b263a"},     {"border", "#273449"},
      {"fieldBorder", "#3b4b63"},  {"text", "#cbd5e1"},
      {"strong", "#f1f5f9"},       {"muted", "#94a3b8"},
      {"accent", "#2563eb"},       {"accentHover", "#1d4ed8"},
      {"accentText", "#60a5fa"},   {"onAccent", "#ffffff"},
      {"indigo", "#4f46e5"},       {"side", "#070b14"},
      {"sideHover", "#1a2333"},    {"sideLine", "#1a2333"},
      {"sideText", "#cbd5e1"},     {"sideMuted", "#94a3b8"},
      {"sideCard", "#1a2333"},     {"field", "#111a2b"},
      {"disabledBg", "#1a2436"},   {"grid", "#273449"},
      {"link", "#60a5fa"},         {"mode", "dark"},
      {"tip", "#1e293b"},          {"tipText", "#e2e8f0"},
      {"tipBorder", "#3b4b63"},    {"tabStrip", "#111a2b"},
      {"tabStripBorder", "#273449"}, {"tab", "#1e293b"},
      {"tabText", "#94a3b8"},      {"okBg", "#052e1f"},
      {"okText", "#34d399"},       {"warnBg", "#3b1d0a"},
      {"warnText", "#fdba74"},     {"dangerBg", "#3f1212"},
      {"dangerText", "#fca5a5"},   {"infoBg", "#172554"},
      {"infoText", "#93c5fd"},     {"neutralBg", "#1e293b"},
      {"neutralText", "#cbd5e1"},  {"success", "#047857"},
      {"bannerBg", "#1e1b4b"},     {"bannerText", "#c7d2fe"},
      {"bannerBorder", "#312e81"}, {"heroFrom", "#1e3a8a"},
      {"heroTo", "#3730a3"},       {"heroText", "#ffffff"},
      {"heroMuted", "#c7d2fe"},    {"inverse", "#e2e8f0"},
      {"onInverse", "#0f172a"},    {"orange", "#f97316"}};
  return t;
}

QString modeName(Theme::Mode m) {
  switch (m) {
  case Theme::Mode::Light:
    return QStringLiteral("light");
  case Theme::Mode::Dark:
    return QStringLiteral("dark");
  case Theme::Mode::System:
    break;
  }
  return QStringLiteral("system");
}

QPixmap renderIcon(const QString &id, const QColor &color) {
  QFile f(QStringLiteral(":/theme/icons/%1.svg").arg(id));
  if (!f.open(QIODevice::ReadOnly)) {
    f.setFileName(QStringLiteral(":/theme/icons/module.svg"));
    if (!f.open(QIODevice::ReadOnly))
      return {};
  }
  QByteArray svg = f.readAll();
  svg.replace("#000", color.name().toLatin1());
  QPixmap pm(72, 72);
  pm.fill(Qt::transparent);
  QPainter p(&pm);
  QSvgRenderer r(svg);
  r.render(&p);
  return pm;
}

} // namespace

namespace {
Theme *g_current = nullptr;
}

Theme *Theme::current() { return g_current; }

Theme::~Theme() {
  if (g_current == this)
    g_current = nullptr;
}

Theme::Theme(QSettings *settings, QObject *parent)
    : QObject(parent), settings_(settings) {
  g_current = this;
  const QString saved = settings_->value(kSettingMode).toString();
  if (saved == QLatin1String("light"))
    mode_ = Mode::Light;
  else if (saved == QLatin1String("dark"))
    mode_ = Mode::Dark;
  connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this,
          [this] {
            if (mode_ == Mode::System)
              apply();
          });
}

void Theme::setMode(Mode m) {
  if (m == mode_)
    return;
  mode_ = m;
  settings_->setValue(kSettingMode, modeName(m));
  apply();
}

bool Theme::dark() const {
  if (mode_ == Mode::System)
    return QGuiApplication::styleHints()->colorScheme() ==
           Qt::ColorScheme::Dark;
  return mode_ == Mode::Dark;
}

const QHash<QString, QString> &Theme::tokens() const {
  return dark() ? darkTokens() : lightTokens();
}

QColor Theme::color(const QString &token) const {
  return QColor(tokens().value(token, QStringLiteral("#FF00FF")));
}

QIcon Theme::icon(const QString &id, const QColor &color) const {
  return QIcon(renderIcon(id, color));
}

QIcon Theme::navIcon(const QString &id) const {
  QIcon ic;
  ic.addPixmap(renderIcon(id, color(QStringLiteral("sideText"))), QIcon::Normal,
               QIcon::Off);
  ic.addPixmap(renderIcon(id, Qt::white), QIcon::Normal, QIcon::On);
  return ic;
}

QColor Theme::lightColor(const QString &token) {
  return QColor(lightTokens().value(token, QStringLiteral("#FF00FF")));
}

QStringList Theme::tokenNames() const { return tokens().keys(); }

QColor Theme::schemeColor(bool dark, const QString &token) {
  return QColor((dark ? darkTokens() : lightTokens())
                    .value(token, QStringLiteral("#FF00FF")));
}

QList<QColor> Theme::lightSeriesColors() { return seriesPalette(false); }

QList<QColor> Theme::seriesColors() const { return seriesPalette(dark()); }

QList<QColor> Theme::seriesPalette(bool dark) {
  // Validated per mode against the chart surface (lightness band, chroma,
  // colour-vision separation); fixed order, never cycled.
  static const char *const light[] = {"#2a78d6", "#eb6834", "#1baf7a",
                                      "#eda100", "#e87ba4", "#008300",
                                      "#6250d6", "#e34948"};
  static const char *const darkc[] = {"#3987e5", "#d95926", "#199e70",
                                      "#c98500", "#d55181", "#008300",
                                      "#9085e9", "#e66767"};
  QList<QColor> out;
  for (const char *c : dark ? darkc : light)
    out << QColor(QLatin1String(c));
  return out;
}

QColor Theme::statusColor(const QString &name) const {
  if (name == QLatin1String("good"))
    return QColor(QStringLiteral("#0ca30c"));
  if (name == QLatin1String("warning"))
    return QColor(QStringLiteral("#fab219"));
  if (name == QLatin1String("serious"))
    return QColor(QStringLiteral("#ec835a"));
  return color(QStringLiteral("muted"));
}

void Theme::apply() {
  auto *app = qobject_cast<QApplication *>(QCoreApplication::instance());
  if (!app)
    return;
  // One style on every platform, so the style sheet means the same thing.
  if (!app->style() || app->style()->objectName().compare(
                           QLatin1String("fusion"), Qt::CaseInsensitive) != 0)
    app->setStyle(QStyleFactory::create(QStringLiteral("Fusion")));

  const auto c = [this](const char *t) { return color(QLatin1String(t)); };
  QPalette pal;
  pal.setColor(QPalette::Window, c("bg"));
  pal.setColor(QPalette::WindowText, c("text"));
  pal.setColor(QPalette::Base, c("surface"));
  pal.setColor(QPalette::AlternateBase, c("surface2"));
  pal.setColor(QPalette::Text, c("text"));
  pal.setColor(QPalette::Button, c("surface"));
  pal.setColor(QPalette::ButtonText, c("text"));
  pal.setColor(QPalette::BrightText, Qt::white);
  pal.setColor(QPalette::PlaceholderText, c("muted"));
  pal.setColor(QPalette::Highlight, c("accent"));
  pal.setColor(QPalette::HighlightedText, c("onAccent"));
  pal.setColor(QPalette::Link, c("link"));
  pal.setColor(QPalette::LinkVisited, c("link"));
  pal.setColor(QPalette::ToolTipBase, c("tip"));
  pal.setColor(QPalette::ToolTipText, c("tipText"));
  pal.setColor(QPalette::Light, c("surface"));
  pal.setColor(QPalette::Midlight, c("surface2"));
  pal.setColor(QPalette::Mid, c("border"));
  pal.setColor(QPalette::Dark, c("border"));
  pal.setColor(QPalette::Shadow, c("side"));
  for (QPalette::ColorRole role :
       {QPalette::Text, QPalette::WindowText, QPalette::ButtonText})
    pal.setColor(QPalette::Disabled, role, c("muted"));
  app->setPalette(pal);

  QFile f(QStringLiteral(":/theme/theme.qss"));
  QString qss;
  if (f.open(QIODevice::ReadOnly))
    qss = QString::fromUtf8(f.readAll());
  // Longest names first, so "@surface2" is not cut by "@surface".
  QStringList names = tokens().keys();
  std::sort(names.begin(), names.end(), [](const QString &a, const QString &b) {
    return a.size() > b.size();
  });
  for (const QString &name : names)
    qss.replace(QLatin1Char('@') + name, tokens().value(name));
  app->setStyleSheet(qss);
  emit changed();
}

} // namespace skg
