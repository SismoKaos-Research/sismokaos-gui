// The theme: every token of the style sheet is substituted, the icons
// render, the mode is remembered, both schemes have the reference palette
// and readable text.
#include <QApplication>
#include <QSettings>
#include <QTemporaryDir>
#include <QtTest>

#include <cmath>
#include <initializer_list>
#include <utility>

#include "core/theme.h"

using namespace skg;

class TstTheme : public QObject {
  Q_OBJECT
private slots:
  void styleSheetHasNoTokensLeft();
  void modeIsRemembered();
  void iconsRender();
  void seriesColorsAreDistinct();
  void bothSchemesHaveTheSameTokens();
  void textIsReadableOnItsBackground();
};

void TstTheme::styleSheetHasNoTokensLeft() {
  QTemporaryDir dir;
  QSettings s(dir.filePath("s.ini"), QSettings::IniFormat);
  Theme t(&s);
  for (Theme::Mode m : {Theme::Mode::Light, Theme::Mode::Dark}) {
    t.setMode(m);
    t.apply();
    const QString qss = qApp->styleSheet();
    QVERIFY(qss.size() > 1000);
    QVERIFY2(!qss.contains(QLatin1Char('@')), "an unknown @token is left");
    QCOMPARE(t.dark(), m == Theme::Mode::Dark);
    QVERIFY(
        qss.contains(m == Theme::Mode::Dark ? "up-dark.svg" : "up-light.svg"));
  }
  QVERIFY(t.color("text") != t.color("bg"));
}

void TstTheme::modeIsRemembered() {
  QTemporaryDir dir;
  const QString path = dir.filePath("s.ini");
  {
    QSettings s(path, QSettings::IniFormat);
    Theme t(&s);
    QCOMPARE(t.mode(), Theme::Mode::System);
    t.setMode(Theme::Mode::Dark);
  }
  QSettings s(path, QSettings::IniFormat);
  Theme t(&s);
  QCOMPARE(t.mode(), Theme::Mode::Dark);
}

void TstTheme::iconsRender() {
  QTemporaryDir dir;
  QSettings s(dir.filePath("s.ini"), QSettings::IniFormat);
  Theme t(&s);
  for (const char *id : {"tdvms", "features", "classification", "analysis",
                         "indicators", "earlywarning", "settings", "cases",
                         "runs", "compare", "home", "catalog", "waveform",
                         "ml", "map", "info", "station", "done",
                         "no-such-icon"}) {
    const QImage img =
        t.icon(QLatin1String(id), Qt::red).pixmap(32, 32).toImage();
    QVERIFY(!img.isNull());
    bool painted = false;
    for (int y = 0; y < img.height() && !painted; ++y)
      for (int x = 0; x < img.width() && !painted; ++x)
        painted = qAlpha(img.pixel(x, y)) > 0;
    QVERIFY2(painted, id);
  }
}

namespace {

// WCAG 2 relative luminance and contrast ratio.
double luminance(const QColor &c) {
  const auto lin = [](double v) {
    return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
  };
  return 0.2126 * lin(c.redF()) + 0.7152 * lin(c.greenF()) +
         0.0722 * lin(c.blueF());
}

double contrast(const QColor &a, const QColor &b) {
  double x = luminance(a), y = luminance(b);
  if (x < y)
    std::swap(x, y);
  return (x + 0.05) / (y + 0.05);
}

} // namespace

void TstTheme::bothSchemesHaveTheSameTokens() {
  QTemporaryDir dir;
  QSettings s(dir.filePath("s.ini"), QSettings::IniFormat);
  Theme t(&s);
  t.setMode(Theme::Mode::Light);
  QStringList light = t.tokenNames();
  t.setMode(Theme::Mode::Dark);
  QStringList dark = t.tokenNames();
  light.sort();
  dark.sort();
  QCOMPARE(light, dark);
  // The reference palette, as the lab's pages have it.
  for (const auto &[token, hex] :
       std::initializer_list<std::pair<const char *, const char *>>{
           {"side", "#0f172a"},
           {"sideHover", "#1e293b"},
           {"bg", "#f4f7f9"},
           {"surface", "#ffffff"},
           {"surface2", "#f8fafc"},
           {"border", "#e2e8f0"},
           {"fieldBorder", "#cbd5e1"},
           {"text", "#334155"},
           {"strong", "#0f172a"},
           {"accent", "#2563eb"},
           {"accentHover", "#1d4ed8"},
           {"indigo", "#4f46e5"},
           {"okText", "#047857"},
           {"okBg", "#ecfdf5"},
           {"warnText", "#9a3412"},
           {"warnBg", "#fff7ed"},
           {"dangerText", "#b91c1c"},
           {"dangerBg", "#fef2f2"},
           {"infoText", "#1d4ed8"},
           {"infoBg", "#eff6ff"}})
    QCOMPARE(Theme::schemeColor(false, QLatin1String(token)),
             QColor(QLatin1String(hex)));
}

void TstTheme::textIsReadableOnItsBackground() {
  // Every text colour on every background it is drawn on (theme.qss and the
  // widgets that paint with the tokens), at least 4.5:1 in both schemes.
  const std::pair<const char *, const char *> pairs[] = {
      {"text", "bg"},
      {"text", "surface"},
      {"text", "surface2"},
      {"text", "field"},
      {"strong", "bg"},
      {"strong", "surface"},
      {"strong", "surface2"},
      {"muted", "bg"},
      {"muted", "surface"},
      {"muted", "surface2"},
      {"muted", "disabledBg"},
      {"muted", "field"},
      {"accentText", "bg"},
      {"accentText", "surface"},
      {"accentText", "surface2"},
      {"link", "bg"},
      {"link", "surface"},
      {"onAccent", "accent"},
      {"onAccent", "accentHover"},
      {"onInverse", "inverse"},
      {"sideText", "side"},
      {"sideText", "sideHover"},
      {"sideText", "sideCard"},
      {"sideMuted", "side"},
      {"sideMuted", "sideCard"},
      {"tabText", "tab"},
      {"tabText", "tabStrip"},
      {"okText", "okBg"},
      {"warnText", "warnBg"},
      {"dangerText", "dangerBg"},
      {"infoText", "infoBg"},
      {"neutralText", "neutralBg"},
      {"okText", "surface"},
      {"warnText", "surface"},
      {"dangerText", "surface"},
      {"infoText", "surface"},
      {"bannerText", "bannerBg"},
      {"heroText", "heroFrom"},
      {"heroText", "heroTo"},
      {"heroMuted", "heroFrom"},
      {"heroMuted", "heroTo"},
      {"tipText", "tip"},
  };
  // Fixed white text: on the current sidebar entry, Home's, the "Next"
  // button, the study card's name, the brand.
  const char *onWhite[] = {"accent", "indigo", "success", "sideCard", "side",
                           "heroFrom"};
  QStringList failures;
  for (bool dark : {false, true}) {
    const auto c = [dark](const char *t) {
      return Theme::schemeColor(dark, QLatin1String(t));
    };
    for (const auto &[fg, bg] : pairs) {
      const double r = contrast(c(fg), c(bg));
      if (r < 4.5)
        failures << QStringLiteral("%1: %2 on %3 is %4:1")
                        .arg(dark ? "dark" : "light", fg, bg)
                        .arg(r, 0, 'f', 2);
    }
    for (const char *bg : onWhite) {
      const double r = contrast(Qt::white, c(bg));
      if (r < 4.5)
        failures << QStringLiteral("%1: white on %2 is %3:1")
                        .arg(dark ? "dark" : "light", bg)
                        .arg(r, 0, 'f', 2);
    }
    // The hero button: the band's first colour on white.
    if (contrast(c("heroFrom"), Qt::white) < 4.5)
      failures << QStringLiteral("heroFrom on white");
  }
  QVERIFY2(failures.isEmpty(), qPrintable(failures.join('\n')));
}

void TstTheme::seriesColorsAreDistinct() {
  QTemporaryDir dir;
  QSettings s(dir.filePath("s.ini"), QSettings::IniFormat);
  Theme t(&s);
  for (Theme::Mode m : {Theme::Mode::Light, Theme::Mode::Dark}) {
    t.setMode(m);
    const QList<QColor> c = t.seriesColors();
    QCOMPARE(c.size(), 8);
    QSet<QRgb> seen;
    for (const QColor &x : c)
      seen.insert(x.rgb());
    QCOMPARE(seen.size(), 8);
  }
}

QTEST_MAIN(TstTheme)
#include "tst_theme.moc"
