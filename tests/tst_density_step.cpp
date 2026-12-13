// The Density maps step's handling of its selection (modules/density): the
// box the maps are counted on loses no event of an area that is not a
// rectangle, a selection that changes drops the maps of the one before, a
// catalog that could not be read is read again and leaves no period behind.
#include <QDateTime>
#include <QSettings>
#include <QTemporaryDir>
#include <QTimeZone>
#include <QtTest>

#include <memory>
#include <vector>

#include "analysis/events.h"
#include "core/module.h"
#include "core/theme.h"
#include "density/density.h"
#include "modules/density/densitymodule.h"
#include "modules/density/selection.h"

using namespace skg;

static void initResources() { Q_INIT_RESOURCE(data); }

namespace {

qint64 ms(int y, int mo, int d) {
  return QDateTime(QDate(y, mo, d), QTime(12, 0), QTimeZone::UTC)
      .toMSecsSinceEpoch();
}

density::Result oneMap() {
  density::Result r;
  r.box = {36, 40, 36, 40};
  density::Window w;
  w.number = 1;
  w.start = QDate(2023, 1, 1);
  w.end = QDate(2023, 4, 1);
  w.events = 10;
  w.filledCells = 5;
  w.cellMax = 3;
  w.grid.assign(size_t(density::kN) * density::kN, 1.0);
  r.windows.push_back(w);
  return r;
}

} // namespace

class TstDensityStep : public QObject {
  Q_OBJECT
private slots:
  void initTestCase() { initResources(); }
  void init();
  void theBoxKeepsTheEventsOnItsEdges();
  void anotherSelectionDropsTheMaps();
  void aCatalogThatFailedIsReadAgain();

private:
  std::unique_ptr<QTemporaryDir> dir_;
  std::unique_ptr<QSettings> settings_;
  std::unique_ptr<Theme> theme_;
  AppContext ctx_;
};

void TstDensityStep::init() {
  dir_ = std::make_unique<QTemporaryDir>();
  settings_ = std::make_unique<QSettings>(dir_->filePath("s.ini"),
                                          QSettings::IniFormat);
  theme_ = std::make_unique<Theme>(settings_.get());
  // No jobs model: the step reads in this thread.
  ctx_ = AppContext{nullptr, nullptr, settings_.get(), theme_.get()};
}

void TstDensityStep::theBoxKeepsTheEventsOnItsEdges() {
  using Zone = cbi::CatalogSelection::Zone;
  // The whole catalog: the box is the events' own, 36.03-39.98 N.
  std::vector<density::Event> events;
  for (const auto &[lat, lon] : {std::pair{36.03, 36.03}, {37.5, 37.5},
                                 {39.98, 39.98}, {39.95, 38.0}})
    events.push_back({ms(2023, 1, 1), lat, lon, 4.0});
  DensityArea area;
  area.events = events;
  area.zone = Zone::None;
  area.box = {36.03, 39.98, 36.03, 39.98};
  const std::vector<int> all{0, 1, 2, 3};
  const auto counted = [&](const density::Box &b) {
    int n = 0;
    for (const density::Cell &c : density::countCells(events, all, b, 0.1))
      n += c.count;
    return n;
  };
  // On the events' own box the southernmost event (on the lowest edge) and
  // those past the last cell edge fall in no cell.
  QVERIFY(counted(area.box) < 4);
  const density::Box run = runBox(area, 0.1);
  QCOMPARE(counted(run), 4);
  QCOMPARE(run.latMin, 36.03 - 0.1);
  QCOMPARE(run.lonMax, 39.98 + 0.1);

  // A rectangle is the user's box: as typed, as SYAS counts it.
  area.zone = Zone::Rect;
  const density::Box rect = runBox(area, 0.1);
  QCOMPARE(rect.latMin, area.box.latMin);
  QCOMPARE(rect.latMax, area.box.latMax);
}

void TstDensityStep::anotherSelectionDropsTheMaps() {
  DensityStep step(ctx_);
  const QVariantMap builtIn{{"builtIn", true}};
  step.takeSelection(builtIn);
  QVERIFY(step.area().error.isEmpty());
  QVERIFY(!step.area().events.empty());
  step.setResult(oneMap());
  QVERIFY(step.hasResult());
  QCOMPARE(step.currentWindow(), 0);

  // The same selection again (the step shown again): the maps stay.
  step.takeSelection(builtIn);
  QVERIFY(step.hasResult());

  // Another area: the maps on screen are of the one before.
  step.takeSelection({{"builtIn", true},
                      {"zone", "rect"},
                      {"area", QVariantList{36.0, 40.0, 36.0, 40.0}}});
  QVERIFY(!step.hasResult());
  QCOMPARE(step.currentWindow(), -1);
}

void TstDensityStep::aCatalogThatFailedIsReadAgain() {
  const QString file = dir_->filePath("catalog.csv");
  const QVariantMap selection{{"catalog", file}};
  {
    DensityStep step(ctx_);
    step.takeSelection(selection);
    QVERIFY(!step.area().error.isEmpty());
    // The dates in the fields mean nothing: they are not the chosen period.
    settings_->sync();
    QVERIFY(!settings_->contains("density/from"));
    QVERIFY(!settings_->contains("density/to"));

    // The file is there now: the same selection reads it, and the period
    // is the events'.
    std::vector<analysis::Event> events(3);
    for (int i = 0; i < 3; ++i) {
      events[size_t(i)].epoch = double(ms(2021, 3, 10 + i)) / 1000.0;
      events[size_t(i)].lat = 38.0 + 0.3 * i;
      events[size_t(i)].lon = 38.0 + 0.3 * i;
      events[size_t(i)].mag = 4.5;
    }
    analysis::writeAfadCsv(events, file);
    step.takeSelection(selection);
    QVERIFY2(step.area().error.isEmpty(), qPrintable(step.area().error));
    QCOMPARE(int(step.area().events.size()), 3);
    QCOMPARE(step.options().from, QDate(2021, 3, 10));
    QCOMPARE(step.options().to, QDate(2021, 3, 12));
  }
  // Started again, the step has the period of the events, not a default.
  DensityStep again(ctx_);
  again.takeSelection(selection);
  QCOMPARE(again.options().from, QDate(2021, 3, 10));
  QCOMPARE(again.options().to, QDate(2021, 3, 12));
}

QTEST_MAIN(TstDensityStep)
#include "tst_density_step.moc"
