// The Map page and the catalog steps: the Map page's rules (the rectangle,
// the slider's window, stations operating at a date, the stations within
// 100 km of an earthquake on its day), its drawing speed with a dense
// catalog, and what it hands on (contract 1: "cases" {"addEvents"},
// contract 2: "analysis.catalog" {"area"}); the Analysis module's three
// steps and the old id; the Catalog step's filter and its answer to an
// area; the Indicators step's answer to an area, a region and the study's
// run buttons (contract 3: "runs" {"runRecipe"[, "case"]}).
#include <QAbstractButton>
#include <QCheckBox>
#include <QLabel>
#include <QListWidget>
#include <QVBoxLayout>
#include <QApplication>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QFile>
#include <QFrame>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QRadioButton>
#include <QSettings>
#include <QSignalSpy>
#include <QTableView>
#include <QTemporaryDir>
#include <QTimeZone>
#include <QTimer>
#include <QtTest>

#include <cmath>
#include <memory>
#include <random>

#include "analysis/events.h"
#include "analysis/provinces.h"
#include "cbi/catalog.h"
#include "cbi/table.h"
#include "core/module.h"
#include "core/theme.h"
#include "jobs/jobmodel.h"
#include "modules/analysis/analysismodule.h"
#include "modules/analysis/catalogstep.h"
#include "modules/indicators/indicatorsmodule.h"
#include "modules/indicators/resultspane.h"
#include "api/backend.h"
#include "api/catalogservice.h"
#include "api/mapservice.h"
#include "modules/map/mappage.h"
#include "modules/map/quakemap.h"
#include "study/runs.h"
#include "study/store.h"
#include "studyui/studyinputs.h"
#include "tdvms/catalog.h"
#include "tdvms/http.h"
#include "tdvms/stationdates.h"
#include "tools/toolregistry.h"

using namespace skg;
using namespace skg::mapdata;

static void initResources() { Q_INIT_RESOURCE(data); }

namespace {

double epochOf(const char *iso) {
  return double(QDateTime::fromString(QLatin1String(iso), Qt::ISODate)
                    .toSecsSinceEpoch());
}

analysis::Event quake(const char *iso, double lat, double lon, double m,
                      double depth = 10, const QString &id = {}) {
  analysis::Event e;
  e.epoch = epochOf(iso);
  e.lat = lat;
  e.lon = lon;
  e.mag = m;
  e.depthKm = depth;
  e.id = id;
  e.place = QStringLiteral("Place %1").arg(id);
  return e;
}

MapStation station(double lat, double lon, const char *opened,
                   const char *closed) {
  MapStation s;
  s.code = QStringLiteral("S");
  s.lat = lat;
  s.lon = lon;
  if (opened || closed)
    s.periods.emplace_back(
        opened ? QDate::fromString(QLatin1String(opened), Qt::ISODate)
                     .toJulianDay()
               : std::numeric_limits<qint64>::min(),
        closed ? QDate::fromString(QLatin1String(closed), Qt::ISODate)
                     .toJulianDay()
               : std::numeric_limits<qint64>::max());
  return s;
}

// Every option the user can set has hover help (as tst_help asks of the
// other pages).
QStringList withoutHelp(const QWidget *root) {
  QStringList out;
  for (const QWidget *w : root->findChildren<QWidget *>()) {
    bool inner = false;
    for (const QWidget *p = w->parentWidget(); p; p = p->parentWidget())
      if (qobject_cast<const QAbstractSpinBox *>(p) ||
          qobject_cast<const QComboBox *>(p) ||
          qobject_cast<const QAbstractItemView *>(p))
        inner = true;
    if (inner)
      continue;
    bool option = qobject_cast<const QAbstractSpinBox *>(w) ||
                  qobject_cast<const QComboBox *>(w) ||
                  qobject_cast<const QCheckBox *>(w) ||
                  qobject_cast<const QRadioButton *>(w);
    if (auto *le = qobject_cast<const QLineEdit *>(w))
      option = !le->isReadOnly();
    if (option && w->toolTip().trimmed().isEmpty())
      out << QStringLiteral("%1 '%2'").arg(
                 QString::fromLatin1(w->metaObject()->className()),
                 w->objectName());
  }
  return out;
}


// An FDSN event service that answers every request with three earthquakes.
class ThreeQuakes : public tdvms::Http {
public:
  tdvms::HttpResult get(const QUrl &, int) override {
    tdvms::HttpResult r;
    r.status = 200;
    r.body = "#EventID|Time|Latitude|Longitude|Depth/km|Author|Catalog|"
             "Contributor|ContributorID|MagType|Magnitude|MagAuthor|"
             "EventLocationName\n"
             "a1|2019-01-05T01:02:03|38.1|38.6|10.5|us|us|us|x|mb|2.4|us|One\n"
             "a2|2019-01-20T04:05:06|38.2|38.7|7|us|us|us|x|ml|4.1|us|Two\n"
             "a3|2019-02-11T07:08:09|38.0|38.0|5|us|us|us|x|mw|5.5|us|Three\n";
    return r;
  }
  tdvms::HttpResult postJson(const QUrl &, const QByteArray &, int,
                             const QMap<QString, QString> &) override {
    return {};
  }
  tdvms::HttpResult postBody(const QUrl &, const QByteArray &, int,
                             const QMap<QString, QString> &) override {
    return {};
  }
  tdvms::HttpResult getToDevice(const QUrl &, QIODevice *, int,
                                const std::function<bool()> &) override {
    return {};
  }
};

study::CatalogQuery twoMonths() {
  study::CatalogQuery q;
  q.serviceUrl = QStringLiteral("https://example.invalid/fdsnws/event/1/query");
  q.from = QDateTime(QDate(2019, 1, 1), QTime(0, 0), QTimeZone::UTC);
  q.to = QDateTime(QDate(2019, 3, 1), QTime(0, 0), QTimeZone::UTC);
  q.minLat = 36;
  q.maxLat = 40;
  q.minLon = 36;
  q.maxLon = 41;
  q.minMagnitude = 1.0;
  return q;
}
} // namespace

class TstMapCatalog : public QObject {
  Q_OBJECT
private slots:
  void initTestCase();
  void init();
  void cleanup();

  // The Map page's rules.
  void boxCornersAndArgs();
  void quakesInTimeOrderWithYears();
  void windowOfTheSlider();
  void stationOperatingOnADay();
  void stationsWithin100KmOnTheDay();
  void quakesOfAnArea();
  void howAQuakeIsDrawn();
  void eventArgsAreTheContract();
  // The Map page.
  void mapShowsTheBuiltInListWithoutAStudy();
  void mapReadsTheStudysCatalog();
  void pickAndDrawOnTheMap();
  void denseCatalogStaysQuick();
  void selectedQuakesBecomeCases();
  void withoutAStudyCasesAskForOne();
  void areaBecomesACatalogFilter();
  void provincesComeBackFromTheCatalog();
  void mapOptionsHaveHelp();
  // The catalog steps.
  void rectangleZoneOfTheIndicators();
  void catalogFilterKeepsWhatItSays();
  void afadCsvReadsBack();
  void analysisIsThreeSteps();
  void figuresFindATableWrittenLater();
  void catalogStepTakesAnArea();
  void catalogStepDownloads();
  void indicatorsTakeAnAreaAndARegion();
  void indicatorsRunTheRecipeOfTheStudy();
  void indicatorsShowTheCasesFinishedRun();

private:
  bool makeStudy(bool recipe);

  std::unique_ptr<QTemporaryDir> dir_;
  std::unique_ptr<QSettings> settings_;
  std::unique_ptr<Theme> theme_;
  std::unique_ptr<JobModel> jobs_;
  std::unique_ptr<ToolRegistry> tools_;
  std::unique_ptr<study::StudyStore> store_;
  std::unique_ptr<Navigator> nav_;
  std::unique_ptr<api::Backend> backend_;
  AppContext ctx_;
};

void TstMapCatalog::initTestCase() { initResources(); }

void TstMapCatalog::init() {
  dir_ = std::make_unique<QTemporaryDir>();
  settings_ = std::make_unique<QSettings>(dir_->filePath("s.ini"),
                                          QSettings::IniFormat);
  theme_ = std::make_unique<Theme>(settings_.get());
  jobs_ = std::make_unique<JobModel>();
  tools_ = std::make_unique<ToolRegistry>(settings_.get());
  store_ = std::make_unique<study::StudyStore>(settings_.get());
  nav_ = std::make_unique<Navigator>();
  backend_ = std::make_unique<api::Backend>(
      api::Backend::Parts{settings_.get(), jobs_.get(), store_.get(), nullptr});
  // The pages ask the services; the tests read in this thread where they
  // can (reload(true), want(true)).
  ctx_ = AppContext{jobs_.get(), tools_.get(), settings_.get(), theme_.get(),
                    store_.get(), nav_.get()};
  ctx_.api = backend_.get();
}

void TstMapCatalog::cleanup() {
  QTRY_COMPARE_WITH_TIMEOUT(jobs_->runningCount(), 0, 30000);
  backend_.reset();
  store_.reset();
  jobs_.reset();
}

bool TstMapCatalog::makeStudy(bool recipe) {
  const QString folder = dir_->filePath("study");
  if (!store_->create(folder, QStringLiteral("Study")))
    return false;
  if (!QFile::copy(QStringLiteral(SKG_TEST_DATA "/cbi/synthetic_catalog.csv"),
                   QDir(folder).filePath("catalog.csv")))
    return false;
  const bool ok = store_->update([](study::Study &s) {
    s.catalog = QStringLiteral("catalog.csv");
    study::Case c;
    c.id = QStringLiteral("a");
    c.name = QStringLiteral("A");
    c.time = QDateTime::fromString(QStringLiteral("2019-04-02T14:00:00Z"),
                                   Qt::ISODate);
    c.lat = 38.1;
    c.lon = 38.5;
    c.zone.radiusKm = 80;
    s.cases << c;
  });
  if (!ok || !recipe)
    return ok;
  return !StudyInputsBar::addRecipe(store_.get(), study::kToolIndicators,
                                    QStringLiteral("Twelve months"), {})
              .isEmpty();
}

// ---- rules ----

void TstMapCatalog::boxCornersAndArgs() {
  const GeoBox b = GeoBox::fromCorners(39.1, 40.1, 36.8, 36.2);
  QCOMPARE(b.latMin, 36.8);
  QCOMPARE(b.latMax, 39.1);
  QCOMPARE(b.lonMin, 36.2);
  QCOMPARE(b.lonMax, 40.1);
  QVERIFY(b.valid());
  QVERIFY(b.contains(38.0, 37.0));
  QVERIFY(b.contains(36.8, 36.2)); // the bounds belong to it
  QVERIFY(!b.contains(39.2, 37.0));
  QVERIFY(!b.contains(38.0, 40.2));
  // The contract's form: {latMin, latMax, lonMin, lonMax}.
  const QVariantList args = b.toArgs();
  QCOMPARE(args.size(), 4);
  QCOMPARE(args[0].toDouble(), 36.8);
  QCOMPARE(args[3].toDouble(), 40.1);
  QCOMPARE(GeoBox::fromArgs(args), std::optional<GeoBox>(b));
  QVERIFY(!GeoBox::fromArgs(QVariantList{1, 2, 3}));
  QVERIFY(!GeoBox::fromArgs(QVariantList{2, 1, 3, 4})); // inside out
  QVERIFY(!GeoBox::fromArgs(QVariant()));
}

void TstMapCatalog::quakesInTimeOrderWithYears() {
  const QuakeSet q = QuakeSet::from(
      {quake("2021-05-01T00:00:00Z", 38, 38, 5.0, 10, "c"),
       quake("2019-12-31T23:59:59Z", 38, 38, 5.5, 10, "a"),
       quake("2021-01-01T00:00:00Z", 38, 38, 6.0, 10, "b")});
  QCOMPARE(q.size(), 3);
  QCOMPARE(q.id[0], QStringLiteral("a"));
  QCOMPARE(q.id[2], QStringLiteral("c"));
  QCOMPARE(q.firstYear, 2019);
  QCOMPARE(q.lastYear, 2021);
  // 2019: [0, 1), 2020: none, 2021: [1, 3).
  QCOMPARE(q.yearStart, (std::vector<int>{0, 1, 1, 3}));
  QCOMPARE(yearHistogram(q, 0), (std::vector<int>{1, 0, 2}));
  QCOMPARE(yearHistogram(q, 5.6), (std::vector<int>{0, 0, 1}));
  // (from, to]
  const auto [b, e] = q.range(epochOf("2019-12-31T23:59:59Z"),
                              epochOf("2021-01-01T00:00:00Z"));
  QCOMPARE(b, 1);
  QCOMPARE(e, 2);
  QCOMPARE(q.indexOf(QStringLiteral("b")), 1);
  QCOMPARE(q.indexOf(QStringLiteral("x")), -1);
}

void TstMapCatalog::windowOfTheSlider() {
  const double t = epochOf("2023-02-06T12:00:00Z");
  const double day = 86400;
  QVERIFY(inWindow(t, t, Window::LastYear));
  QVERIFY(!inWindow(t + 1, t, Window::LastYear)); // after the date
  QVERIFY(inWindow(t - 300 * day, t, Window::LastYear));
  QVERIFY(!inWindow(t - 400 * day, t, Window::LastYear));
  QVERIFY(inWindow(t - 400 * day, t, Window::LastFiveYears));
  QVERIFY(!inWindow(t - 6 * 366 * day, t, Window::LastFiveYears));
  QVERIFY(inWindow(t - 50 * 366 * day, t, Window::All));
  QVERIFY(std::isinf(windowStart(t, Window::All)));
}

void TstMapCatalog::stationOperatingOnADay() {
  const auto jd = [](const char *d) {
    return QDate::fromString(QLatin1String(d), Qt::ISODate).toJulianDay();
  };
  const MapStation undated = station(0, 0, nullptr, nullptr);
  QCOMPARE(undated.at(jd("2020-01-01")), Operating::Unknown);
  QVERIFY(!undated.dated());
  const MapStation open = station(0, 0, "2010-05-01", nullptr);
  QCOMPARE(open.at(jd("2010-04-30")), Operating::No);
  QCOMPARE(open.at(jd("2010-05-01")), Operating::Yes);
  QCOMPARE(open.at(jd("2030-01-01")), Operating::Yes);
  const MapStation closed = station(0, 0, "2010-05-01", "2015-01-01");
  QCOMPARE(closed.at(jd("2015-01-01")), Operating::Yes);
  QCOMPARE(closed.at(jd("2015-01-02")), Operating::No);
  // Moved: two periods.
  MapStation moved = closed;
  moved.periods.emplace_back(jd("2018-01-01"), jd("2019-01-01"));
  QCOMPARE(moved.at(jd("2016-06-01")), Operating::No);
  QCOMPARE(moved.at(jd("2018-06-01")), Operating::Yes);
}

void TstMapCatalog::stationsWithin100KmOnTheDay() {
  // A degree of latitude is about 111 km.
  const std::vector<MapStation> stations = {
      station(38.45, 38.0, "2010-01-01", nullptr),     // 50 km, operating
      station(38.0, 38.45, "2010-01-01", "2019-12-31"), // 40 km, closed
      station(38.0, 38.30, "2021-01-01", nullptr),     // 26 km, not yet
      station(38.27, 38.0, nullptr, nullptr),          // 30 km, undated
      station(39.40, 38.0, "2000-01-01", nullptr),     // 155 km
      station(38.0, 38.0, "2000-01-01", nullptr),      // here
  };
  const NearCount n =
      stationsNear(stations, 38.0, 38.0, epochOf("2020-06-01T10:00:00Z"));
  QCOMPARE(n.operating, 2);
  QCOMPARE(n.undated, 1);
  QVERIFY(n.text().startsWith(QStringLiteral("2 ")));
  QVERIFY(n.text().contains(QStringLiteral("+1")));
  const NearCount early =
      stationsNear(stations, 38.0, 38.0, epochOf("2005-06-01T10:00:00Z"));
  QCOMPARE(early.operating, 1); // only the one here was operating
  QCOMPARE((NearCount{3, 0}).text(), QStringLiteral("3"));
  // A wider circle takes the far one in.
  QCOMPARE(stationsNear(stations, 38.0, 38.0,
                        epochOf("2020-06-01T10:00:00Z"), 200)
               .operating,
           3);
}

void TstMapCatalog::quakesOfAnArea() {
  const QuakeSet q = QuakeSet::from(
      {quake("2020-01-01T00:00:00Z", 38.0, 38.0, 5.0, 10, "in-small"),
       quake("2020-06-01T00:00:00Z", 38.5, 38.5, 6.5, 10, "in-big"),
       quake("2020-07-01T00:00:00Z", 41.0, 38.5, 7.0, 10, "out"),
       quake("2010-07-01T00:00:00Z", 38.2, 38.2, 6.0, 10, "in-old"),
       quake("2022-07-01T00:00:00Z", 38.2, 38.2, 6.0, 10, "in-later")});
  const GeoBox box{37.5, 39.0, 37.5, 39.0};
  const double t = epochOf("2020-12-15T00:00:00Z");
  std::vector<int> in = quakesInBox(q, box, t, Window::LastYear, 0);
  QCOMPARE(in.size(), size_t(2));
  QCOMPARE(q.id[size_t(in[0])], QStringLiteral("in-big")); // largest first
  QCOMPARE(q.id[size_t(in[1])], QStringLiteral("in-small"));
  in = quakesInBox(q, box, t, Window::All, 0);
  QCOMPARE(in.size(), size_t(3)); // the old one too, not the later one
  in = quakesInBox(q, box, t, Window::All, 6.0);
  QCOMPARE(in.size(), size_t(2));
  const std::vector<MapStation> stations = {station(38, 38, nullptr, nullptr),
                                            station(40, 38, nullptr, nullptr)};
  QCOMPARE(stationsInBox(stations, box), 1);
}

void TstMapCatalog::howAQuakeIsDrawn() {
  const Look fresh = quakeLook(0.01, Window::LastFiveYears, 1.0);
  QVERIFY(fresh.recent);
  QVERIFY(fresh.ringOpacity > 0.5);
  QVERIFY(fresh.ring > 5);
  const Look recent = quakeLook(0.2, Window::LastFiveYears, 1.0);
  QVERIFY(recent.recent);
  QCOMPARE(recent.ringOpacity, 0.0);
  const Look older = quakeLook(1.0, Window::LastFiveYears, 1.0);
  QVERIFY(!older.recent);
  const Look oldest = quakeLook(4.9, Window::LastFiveYears, 1.0);
  QVERIFY(oldest.opacity < older.opacity); // older ones fade
  QVERIFY(oldest.opacity >= 0.25);
  // A faster play keeps the ring longer.
  QVERIFY(quakeLook(0.2, Window::LastFiveYears, 3.0).ringOpacity > 0);
  QVERIFY(quakeRadius(7.8) > quakeRadius(6.0));
  QVERIFY(quakeRadius(6.0) > quakeRadius(2.0));
  QVERIFY(quakeRadius(9.5) <= 14.0);
}

void TstMapCatalog::eventArgsAreTheContract() {
  const QuakeSet q = QuakeSet::from(
      {quake("2023-02-06T01:17:34Z", 37.226, 37.014, 7.8, 10.0, "us7000"),
       quake("2023-02-06T10:24:49Z", 38.011, 37.196, 7.5, 7.4)});
  const QVariantMap a = q.eventArgs(0);
  QCOMPARE(a.keys(), (QStringList{"depth", "id", "lat", "lon", "m", "place",
                                  "time"}));
  QCOMPARE(a.value("id").toString(), QStringLiteral("us7000"));
  QCOMPARE(a.value("time").typeId(), QMetaType::QDateTime);
  const QDateTime t = a.value("time").toDateTime();
  QCOMPARE(t.timeSpec(), Qt::UTC);
  QCOMPARE(t, QDateTime::fromString(QStringLiteral("2023-02-06T01:17:34Z"),
                                    Qt::ISODate));
  QCOMPARE(a.value("lat").typeId(), QMetaType::Double);
  QVERIFY(std::abs(a.value("lat").toDouble() - 37.226) < 1e-4);
  QVERIFY(std::abs(a.value("depth").toDouble() - 10.0) < 1e-6);
  QVERIFY(std::abs(a.value("m").toDouble() - 7.8) < 1e-5);
  // A catalog without ids still names its events.
  QCOMPARE(q.eventArgs(1).value("id").toString(),
           QStringLiteral("20230206102449"));
}

// ---- the Map page ----

void TstMapCatalog::mapShowsTheBuiltInListWithoutAStudy() {
  MapPage page(ctx_);
  page.reload(true);
  QCOMPARE(page.quakes().size(), int(tdvms::loadEvents().size()));
  QVERIFY(page.quakes().size() > 400);
  QVERIFY(page.stations().size() > 1000);
  QVERIFY(page.source().contains(QStringLiteral("built-in")));
  // Some stations have dates, some do not.
  int dated = 0;
  for (const MapStation &s : page.stations())
    dated += s.dated() ? 1 : 0;
  QVERIFY(dated > 500);
  QVERIFY(dated < int(page.stations().size()));
  // The slider stands at the last earthquake.
  QCOMPARE(std::floor(page.time() / 86400),
           std::floor(page.quakes().epoch.back() / 86400));
}

void TstMapCatalog::mapReadsTheStudysCatalog() {
  QVERIFY(makeStudy(false));
  QVERIFY(store_->update([](study::Study &s) {
    study::ExtraStation x;
    x.code = QStringLiteral("XTRA");
    x.network = QStringLiteral("ZZ");
    x.lat = 38.0;
    x.lon = 38.0;
    s.extraStations << x;
  }));
  MapPage page(ctx_);
  page.reload(true);
  QCOMPARE(page.quakes().size(), 2506);
  QVERIFY(page.source().contains(QStringLiteral("catalog.csv")));
  QCOMPARE(page.stations().back().code, QStringLiteral("XTRA"));
  QVERIFY(!page.stations().back().dated());
}

void TstMapCatalog::pickAndDrawOnTheMap() {
  QWidget holder;
  auto *layout = new QVBoxLayout(&holder);
  QuakeMap map(theme_.get());
  layout->addWidget(&map);
  holder.resize(900, 600);
  holder.show();
  QVERIFY(QTest::qWaitForWindowExposed(&holder));
  const QuakeSet q = QuakeSet::from(
      {quake("2020-01-01T00:00:00Z", 38.0, 38.0, 6.5, 10, "a"),
       quake("2020-02-01T00:00:00Z", 39.0, 36.0, 5.0, 10, "b")});
  const std::vector<MapStation> stations;
  map.setData(&q, &stations);
  map.setWindow(Window::All);
  map.setTime(epochOf("2021-01-01T00:00:00Z"));
  map.setView(38.5, 37.0, 600);
  QSignalSpy clicked(&map, &QuakeMap::quakeClicked);
  const QPoint at = map.toPx(38.0, 38.0).toPoint();
  QCOMPARE(map.quakeAt(at), 0);
  QTest::mouseClick(&map, Qt::LeftButton, {}, at);
  QCOMPARE(clicked.count(), 1);
  QCOMPARE(clicked.first().first().toInt(), 0);
  // Not yet at the slider's date: not drawn, not picked.
  map.setTime(epochOf("2020-01-15T00:00:00Z"));
  QCOMPARE(map.quakeAt(map.toPx(39.0, 36.0).toPoint()), -1);
  // Filtered out by magnitude.
  map.setTime(epochOf("2021-01-01T00:00:00Z"));
  map.setMinMagnitude(7.0);
  QCOMPARE(map.quakeAt(at), -1);
  map.setMinMagnitude(0);

  // Draw an area: a drag from one corner to the other.
  map.setTool(QuakeMap::Tool::Area);
  QSignalSpy drawn(&map, &QuakeMap::areaDrawn);
  const QPoint from = map.toPx(39.5, 35.5).toPoint();
  const QPoint to = map.toPx(37.5, 38.5).toPoint();
  QTest::mousePress(&map, Qt::LeftButton, {}, from);
  QMouseEvent move(QEvent::MouseMove, QPointF(to), map.mapToGlobal(QPointF(to)),
                   Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
  QApplication::sendEvent(&map, &move);
  QTest::mouseRelease(&map, Qt::LeftButton, {}, to);
  QCOMPARE(drawn.count(), 1);
  const GeoBox box = drawn.first().first().value<GeoBox>();
  QVERIFY(std::abs(box.latMin - 37.5) < 0.05);
  QVERIFY(std::abs(box.latMax - 39.5) < 0.05);
  QVERIFY(std::abs(box.lonMin - 35.5) < 0.05);
  QVERIFY(std::abs(box.lonMax - 38.5) < 0.05);
  // A click is not an area.
  QTest::mouseClick(&map, Qt::LeftButton, {}, at);
  QCOMPARE(drawn.count(), 1);
  QCOMPARE(clicked.count(), 1); // and picks nothing in this tool
}

void TstMapCatalog::denseCatalogStaysQuick() {
  // A dense national catalog: 150 000 earthquakes over 20 years.
  std::mt19937 rng(7);
  std::uniform_real_distribution<double> lat(36, 42), lon(26, 45), u(0, 1);
  std::vector<analysis::Event> events;
  events.reserve(150000);
  const double t0 = epochOf("2005-01-01T00:00:00Z");
  for (int i = 0; i < 150000; ++i) {
    analysis::Event e;
    e.epoch = t0 + u(rng) * 20 * kSecondsPerYear;
    e.lat = lat(rng);
    e.lon = lon(rng);
    // Mostly small ones, as a real catalog.
    e.mag = 0.8 + -std::log(1 - u(rng) * 0.9999) / 2.3;
    events.push_back(e);
  }
  QElapsedTimer clock;
  clock.start();
  const QuakeSet q = QuakeSet::from(std::move(events));
  qInfo() << "indexing 150k:" << clock.elapsed() << "ms";
  QCOMPARE(q.years(), 20);
  QWidget holder;
  auto *layout = new QVBoxLayout(&holder);
  QuakeMap map(theme_.get());
  layout->addWidget(&map);
  holder.resize(1100, 600);
  holder.show();
  QVERIFY(QTest::qWaitForWindowExposed(&holder));
  const std::vector<MapStation> stations =
      mapStations(tdvms::loadStations(), tdvms::StationDates::shared(), {});
  map.setData(&q, &stations);
  map.fitData();
  map.setWindow(Window::All);
  map.setTime(epochOf("2025-01-01T00:00:00Z"));
  map.grab(); // the first frame projects
  QVERIFY(map.quakesDrawn() > 140000);
  // Twenty frames of play, the whole catalog in the window.
  clock.restart();
  for (int i = 0; i < 20; ++i) {
    map.setTime(epochOf("2024-01-01T00:00:00Z") + i * 0.05 * kSecondsPerYear);
    map.repaint();
  }
  const qint64 all = clock.elapsed();
  map.setWindow(Window::LastYear);
  clock.restart();
  for (int i = 0; i < 20; ++i) {
    map.setTime(epochOf("2020-01-01T00:00:00Z") + i * 0.05 * kSecondsPerYear);
    map.repaint();
  }
  const qint64 year = clock.elapsed();
  qInfo() << "20 frames, all 150k:" << all << "ms; last year:" << year << "ms";
  QVERIFY(map.quakesDrawn() > 5000 && map.quakesDrawn() < 10000);
  QVERIFY(map.stationsDrawn() > 100);
  // Generous bounds: an offscreen test machine, under load.
  QVERIFY2(year < 20 * 60, qPrintable(QString::number(year)));
  QVERIFY2(all < 20 * 150, qPrintable(QString::number(all)));
}

void TstMapCatalog::selectedQuakesBecomeCases() {
  QVERIFY(makeStudy(false));
  MapPage page(ctx_);
  page.reload(true);
  QSignalSpy nav(nav_.get(), &Navigator::requested);
  auto *add = page.findChild<QPushButton *>(QStringLiteral("addAsCases"));
  QVERIFY(add);
  QVERIFY(!add->isEnabled());
  const QuakeSet &q = page.quakes();
  page.toggleQuake(q.size() - 1);
  page.toggleQuake(0);
  page.toggleQuake(5);
  page.toggleQuake(5); // and out again
  QCOMPARE(page.selection(), (QList<int>{q.size() - 1, 0}));
  QVERIFY(add->isEnabled());
  // One row per selected earthquake, with its remove button.
  QCOMPARE(page.findChildren<QPushButton *>(QStringLiteral("removeQuake"))
               .size(),
           2);
  add->click();
  QCOMPARE(nav.count(), 1);
  QCOMPARE(nav.first().at(0).toString(), QStringLiteral("cases"));
  const QVariantList events =
      nav.first().at(1).toMap().value(QStringLiteral("addEvents")).toList();
  QCOMPARE(events.size(), 2);
  // In time order, each in the contract's form.
  const QVariantMap first = events.first().toMap();
  QCOMPARE(first.value("id").toString(), q.eventArgs(0).value("id").toString());
  QCOMPARE(first.value("time").toDateTime(),
           q.eventArgs(0).value("time").toDateTime());
  for (const char *k : {"id", "time", "lat", "lon", "depth", "m", "place"})
    QVERIFY2(first.contains(QLatin1String(k)), k);
  QVERIFY(events.last().toMap().value("time").toDateTime() >
          first.value("time").toDateTime());
}

void TstMapCatalog::withoutAStudyCasesAskForOne() {
  MapPage page(ctx_);
  page.reload(true);
  page.toggleQuake(0);
  QSignalSpy nav(nav_.get(), &Navigator::requested);
  bool asked = false;
  QTimer::singleShot(0, this, [&] {
    auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
    QVERIFY(box);
    asked = true;
    for (QAbstractButton *b : box->buttons())
      if (box->buttonRole(b) == QMessageBox::AcceptRole)
        b->click();
  });
  page.addAsCases();
  QVERIFY(asked);
  QCOMPARE(nav.count(), 1);
  QCOMPARE(nav.first().at(0).toString(), kNavNewStudy);
}

void TstMapCatalog::areaBecomesACatalogFilter() {
  MapPage page(ctx_);
  page.reload(true);
  auto *use =
      page.findChild<QPushButton *>(QStringLiteral("useAsCatalogFilter"));
  QVERIFY(use);
  QVERIFY(!use->isEnabled());
  const GeoBox box{36.8, 39.1, 36.2, 40.1};
  page.setArea(box);
  QVERIFY(use->isEnabled());
  QSignalSpy nav(nav_.get(), &Navigator::requested);
  use->click();
  QCOMPARE(nav.count(), 1);
  QCOMPARE(nav.first().at(0).toString(), QStringLiteral("analysis.catalog"));
  QCOMPARE(nav.first().at(1).toMap().value("area").toList(),
           (QVariantList{36.8, 39.1, 36.2, 40.1}));
  // The area's list ticks earthquakes into the selection.
  auto *list = page.findChild<QListWidget *>(QStringLiteral("areaQuakes"));
  QVERIFY(list);
  page.setTime(page.quakes().epoch.back());
  auto *window = page.findChild<QComboBox *>(QStringLiteral("mapWindow"));
  window->setCurrentIndex(window->findData(int(Window::All)));
  QVERIFY(list->count() > 0);
  list->item(0)->setCheckState(Qt::Checked);
  QCOMPARE(page.selection().size(), 1);
  QVERIFY(box.contains(page.quakes().lat[size_t(page.selection().first())],
                       page.quakes().lon[size_t(page.selection().first())]));
  // The Navigator brings an area to the map too.
  nav_->show(QStringLiteral("map"),
             {{QStringLiteral("area"), QVariantList{37, 38, 37, 38}}});
  QCOMPARE(page.area()->latMax, 38.0);
}

void TstMapCatalog::mapOptionsHaveHelp() {
  MapPage page(ctx_);
  const QStringList missing = withoutHelp(&page);
  QVERIFY2(missing.isEmpty(), qPrintable(missing.join(QStringLiteral("; "))));
}

// ---- the catalog steps ----

void TstMapCatalog::rectangleZoneOfTheIndicators() {
  cbi::Catalog c;
  c.events = {quake("2020-01-01T00:00:00Z", 38.0, 38.0, 3.0),
              quake("2020-01-02T00:00:00Z", 39.5, 38.0, 3.0),
              quake("2020-01-03T00:00:00Z", 38.0, 36.0, 3.0)};
  cbi::CatalogSelection sel;
  sel.zone = cbi::CatalogSelection::Zone::Rect;
  sel.latMin = 37.5;
  sel.latMax = 39.0;
  sel.lonMin = 37.0;
  sel.lonMax = 39.0;
  QStringList log;
  const cbi::Catalog kept = sel.apply(c, &log);
  QCOMPARE(kept.size(), size_t(1));
  QCOMPARE(kept.events.front().lat, 38.0);
  QVERIFY(sel.tag().startsWith(QStringLiteral("box37.50-39.00N")));
  QVERIFY(log.join(' ').contains(QStringLiteral("1 events")));
}

void TstMapCatalog::catalogFilterKeepsWhatItSays() {
  const std::vector<analysis::Event> events = {
      quake("2013-06-01T00:00:00Z", 38.0, 38.0, 2.5, 5),
      quake("2015-06-01T00:00:00Z", 38.0, 38.0, 1.5, 5),
      quake("2015-07-01T00:00:00Z", 38.0, 38.0, 3.5, 40),
      quake("2016-06-01T23:59:59Z", 38.0, 38.0, 4.0, 10),
      quake("2016-06-02T00:00:00Z", 38.0, 38.0, 4.0, 10),
      quake("2015-08-01T00:00:00Z", 41.0, 38.0, 4.0, 10)};
  CatalogFilter f;
  QVERIFY(!f.active());
  QCOMPARE(applyCatalogFilter(events, f).size(), events.size());
  f.from = QDate(2014, 1, 1);
  f.to = QDate(2016, 6, 1); // the whole day included
  f.minMag = 2.0;
  f.maxDepthKm = 30;
  f.selection.zone = cbi::CatalogSelection::Zone::Rect;
  f.selection.latMin = 37;
  f.selection.latMax = 39;
  f.selection.lonMin = 37;
  f.selection.lonMax = 39;
  QVERIFY(f.active());
  const std::vector<analysis::Event> kept = applyCatalogFilter(events, f);
  QCOMPARE(kept.size(), size_t(1));
  QCOMPARE(kept.front().epoch, epochOf("2016-06-01T23:59:59Z"));
  QVERIFY(f.text().contains(QStringLiteral("2014-01-01")));
  QVERIFY(f.text().contains(QStringLiteral("37.00")));
}

void TstMapCatalog::afadCsvReadsBack() {
  std::vector<analysis::Event> events = {
      quake("2020-01-24T17:55:11Z", 38.431, 39.061, 6.7, 10, "e1"),
      quake("2020-01-25T01:00:00Z", 38.5, 39.0, 2.1, 7.5, "e2")};
  events[0].place = QStringLiteral("Sivrice, \"Elazığ\"");
  events[0].type = QStringLiteral("Mw");
  const QString path = dir_->filePath("sel.csv");
  analysis::writeAfadCsv(events, path);
  const std::vector<analysis::Event> back = analysis::loadEvents(path);
  QCOMPARE(back.size(), size_t(2));
  QCOMPARE(back[0].epoch, events[0].epoch);
  QCOMPARE(back[0].place, events[0].place);
  QCOMPARE(back[0].id, QStringLiteral("e1"));
  QCOMPARE(back[0].type, QStringLiteral("Mw"));
  QCOMPARE(back[1].mag, 2.1);
  QCOMPARE(back[1].depthKm, 7.5);
}

// A features run that ends after the Figures step was made: the step finds
// its table when it is shown again, not only when the case or station
// changes.
void TstMapCatalog::figuresFindATableWrittenLater() {
  QVERIFY(makeStudy(false));
  QVERIFY(store_->update([](study::Study &s) {
    study::StationRef st;
    st.code = QStringLiteral("SYN1");
    st.lat = 38.2;
    st.lon = 38.6;
    s.cases[0].stations << st;
  }));
  QVERIFY(!StudyInputsBar::addRecipe(store_.get(), study::kToolFeatures,
                                     QStringLiteral("Features"), {})
               .isEmpty());
  AnalysisModule module;
  QWidget holder;
  const QList<Step> steps = module.createSteps(ctx_, &holder);
  QWidget *figures = steps[2].widget;
  auto *table = figures->findChild<QLineEdit *>(QStringLiteral("featureTable"));
  QVERIFY(table);
  holder.show(); // a step is shown on a page that is shown
  figures->show();
  QVERIFY(figures->isVisible());
  QVERIFY(table->text().isEmpty());
  figures->hide();

  const study::Study &s = store_->study();
  const study::Case &c = s.cases[0];
  const study::Recipe &r = s.recipes[0];
  const study::Cell before = study::cellOf(s, c, QStringLiteral("SYN1"), r);
  QVERIFY(QDir().mkpath(before.dir));
  QFile npy(QDir(before.dir).filePath("SYN1_features.npy"));
  QVERIFY(npy.open(QIODevice::WriteOnly));
  npy.close();
  study::RunRecord rec;
  rec.tool = study::kToolFeatures;
  rec.recipe = r.id;
  rec.caseId = c.id;
  rec.station = QStringLiteral("SYN1");
  rec.revision = r.revision;
  rec.caseSignature =
      study::runSignature(s, c, QStringLiteral("SYN1"), study::kToolFeatures);
  rec.ok = true;
  rec.started = rec.finished = QDateTime::currentDateTimeUtc();
  rec.outputs.insert(QStringLiteral("features"),
                     QStringLiteral("SYN1_features.npy"));
  QVERIFY(rec.write(before.dir));
  QCOMPARE(study::cellOf(s, c, QStringLiteral("SYN1"), r).state,
           study::CellState::Done);

  figures->show();
  QCOMPARE(table->text(), QDir(before.dir).filePath("SYN1_features.npy"));
}

void TstMapCatalog::analysisIsThreeSteps() {
  AnalysisModule module;
  QWidget holder;
  const QList<Step> steps = module.createSteps(ctx_, &holder);
  QCOMPARE(steps.size(), 3);
  QCOMPARE(steps[0].id, QStringLiteral("analysis.catalog"));
  QCOMPARE(steps[0].group, groups::kCatalog);
  QCOMPARE(steps[0].order, 10);
  QCOMPARE(steps[1].id, QStringLiteral("analysis.regions"));
  QCOMPARE(steps[1].group, groups::kCatalog);
  QCOMPARE(steps[1].order, 20);
  QCOMPARE(steps[2].id, QStringLiteral("analysis.figures"));
  QCOMPARE(steps[2].group, groups::kWaveform);
  QCOMPARE(steps[2].order, 40);
  for (const Step &s : steps) {
    QVERIFY(s.widget);
    QVERIFY(!s.title().isEmpty());
    QVERIFY(!s.description().isEmpty());
  }
  QCOMPARE(steps[2].title(), QStringLiteral("Figures"));
  // The Indicators come third in the catalog group.
  IndicatorsModule indicators;
  const QList<Step> ind = indicators.createSteps(ctx_, &holder);
  QCOMPARE(ind.size(), 1);
  QCOMPARE(ind[0].id, QStringLiteral("indicators"));
  QCOMPARE(ind[0].group, groups::kCatalog);
  QCOMPARE(ind[0].order, 30);
  // Every option of the three steps has help.
  QWidget *all = module.createWidget(ctx_, &holder);
  const QStringList missing = withoutHelp(all);
  QVERIFY2(missing.isEmpty(), qPrintable(missing.join(QStringLiteral("; "))));
}

void TstMapCatalog::catalogStepDownloads() {
  const HttpFactory three = [] {
    return std::unique_ptr<tdvms::Http>(std::make_unique<ThreeQuakes>());
  };
  api::CatalogService &cat = backend_->catalog();
  {
    // Without a study: the download is offered among the sources and on the
    // warning of a sparse catalog, goes into a folder of the user's, and the
    // file is the one read from then on.
    CatalogStep step(ctx_);
    for (const char *name : {"catalogDownload", "sparseDownload"})
      QVERIFY2(step.findChild<QPushButton *>(QLatin1String(name)), name);
    auto *file = step.findChild<QLineEdit *>(QStringLiteral("catalogFile"));
    auto *own = step.findChild<QRadioButton *>(QStringLiteral("sourceFile"));
    QVERIFY(file && own);
    // No folder, no download.
    QVERIFY(!step.startDownload(twoMonths(), QStringLiteral("usgs"), {}, three));
    const QString out = dir_->filePath("downloads");
    Job *job =
        step.startDownload(twoMonths(), QStringLiteral("usgs"), out, three);
    QVERIFY(job);
    QTRY_VERIFY_WITH_TIMEOUT(file->text().startsWith(out), 30000);
    QVERIFY(QFileInfo::exists(file->text()));
    QVERIFY(own->isChecked());
    QVERIFY(!store_->isOpen());
    cat.want(true);
    QCOMPARE(int(cat.events()->size()), 3);
    QCOMPARE(cat.source(), CatalogSource::File);
  }
  QTRY_COMPARE_WITH_TIMEOUT(jobs_->runningCount(), 0, 30000);
  {
    // With a study: into the study folder, and the study's catalog after.
    QVERIFY(makeStudy(false));
    CatalogStep step(ctx_);
    auto *get =
        step.findChild<QPushButton *>(QStringLiteral("studyCatalogDownload"));
    QVERIFY(get && !get->isHidden());
    Job *job = step.startDownload(twoMonths(), QStringLiteral("usgs"),
                                  dir_->filePath("ignored"), three);
    QVERIFY(job);
    QTRY_VERIFY_WITH_TIMEOUT(
        store_->study().catalog.startsWith(QStringLiteral("catalog/")), 30000);
    QVERIFY(!QFileInfo::exists(dir_->filePath("ignored")));
    QCOMPARE(store_->study().catalogUtcOffsetHours, 0.0);
  }
}

void TstMapCatalog::provincesComeBackFromTheCatalog() {
  // Two provinces picked on the Map, as the Map sends them.
  const auto &all = analysis::provinces();
  QVERIFY(all.size() >= 2);
  MapArea picked;
  picked.kind = MapArea::Kind::Provinces;
  for (size_t i = 0; i < 2; ++i) {
    picked.provinces << all[i].name;
    for (const QPolygonF &ring : all[i].rings)
      picked.rings.push_back(ring);
  }
  const QVariantMap sent = picked.navArgs();
  QVERIFY(sent.contains("provinces"));

  // The catalog's filter keeps the polygons and the name; "Change on the
  // map" sends those two back, and the Map has its provinces again (a
  // third one then joins them and the name, hence the file names, stay).
  QVariantMap back{{"polygons", sent.value("polygons")},
                   {"areaName", sent.value("areaName")}};
  const auto area = MapArea::fromArgs(back);
  QVERIFY(area);
  QCOMPARE(area->kind, MapArea::Kind::Provinces);
  QCOMPARE(area->provinces, picked.provinces);
  QCOMPARE(area->name(), picked.name());

  // A drawn polygon stays one, whatever it is called.
  back["areaName"] = QStringLiteral("drawn area");
  QCOMPARE(MapArea::fromArgs(back)->kind, MapArea::Kind::Polygon);
  back["areaName"] = all[0].name + QStringLiteral(" + Atlantis");
  QCOMPARE(MapArea::fromArgs(back)->kind, MapArea::Kind::Polygon);
}

void TstMapCatalog::catalogStepTakesAnArea() {
  // A catalog file of the user's own, read in this thread (no jobs).
  QVERIFY(QFile::copy(QStringLiteral(SKG_TEST_DATA "/cbi/synthetic_catalog.csv"),
                      dir_->filePath("own.csv")));
  settings_->setValue("analysis/catalogSource", int(CatalogSource::File));
  settings_->setValue("analysis/catalog", dir_->filePath("own.csv"));
  CatalogStep step(ctx_);
  api::CatalogService &cat = backend_->catalog();
  cat.want(true);
  QCOMPARE(int(cat.events()->size()), 2506);
  QVERIFY(cat.selectionReady());
  QCOMPARE(cat.kept()->size(), cat.events()->size());
  auto *table = step.findChild<QTableView *>(QStringLiteral("catalogEvents"));
  QVERIFY(table);
  QCOMPARE(table->model()->rowCount(), 2506);

  // The Map page's area, through the navigator, as the old id too.
  for (const char *id : {"analysis.catalog", "analysis"}) {
    nav_->show(QLatin1String(id),
               {{QStringLiteral("area"), QVariantList{38.3, 38.6, 39.0, 39.4}}});
    auto *zone = step.findChild<QComboBox *>(QStringLiteral("catalogZone"));
    QCOMPARE(zone->currentIndex(), 4);
    QCOMPARE(cat.filter().selection.zone, cbi::CatalogSelection::Zone::Rect);
    const auto &kept = *cat.kept();
    QVERIFY(!kept.empty());
    QVERIFY(kept.size() < cat.events()->size());
    for (const analysis::Event &e : kept)
      QVERIFY(e.lat >= 38.3 && e.lat <= 38.6 && e.lon >= 39.0 &&
              e.lon <= 39.4);
    QCOMPARE(table->model()->rowCount(), int(kept.size()));
  }
  // The real counts on the tiles.
  auto *count = step.findChild<QLabel *>(QStringLiteral("summaryCount"));
  QCOMPARE(count->text(), QString::number(cat.kept()->size()));
  // What goes on to the Indicators: the file and the area.
  const QVariantMap args = step.indicatorsArgs();
  QCOMPARE(args.value("catalog").toString(), dir_->filePath("own.csv"));
  QCOMPARE(args.value("zone").toString(), QStringLiteral("rect"));
  QCOMPARE(args.value("area").toList(), (QVariantList{38.3, 38.6, 39.0, 39.4}));
  // The built-in list: no file to hand on.
  step.findChild<QRadioButton *>(QStringLiteral("sourceBuiltIn"))->click();
  QCOMPARE(int(cat.events()->size()), int(tdvms::loadEvents().size()));
  QVERIFY(!step.findChild<QPushButton *>(QStringLiteral("toIndicators"))
               ->isEnabled());
  // Sparse: the warning says so.
  auto *sparse = step.findChild<QLabel *>(QStringLiteral("sparseWarning"));
  QVERIFY(sparse);
  auto *zone = step.findChild<QComboBox *>(QStringLiteral("catalogZone"));
  zone->setCurrentIndex(0);
  step.findChild<QPushButton *>(QStringLiteral("applyCatalog"))->click();
  QVERIFY(!sparse->parentWidget()->isHidden());
  QVERIFY(sparse->text().contains(QStringLiteral("5.")));
}

void TstMapCatalog::indicatorsTakeAnAreaAndARegion() {
  IndicatorsWidget page(ctx_);
  auto *zone = page.findChild<QComboBox *>(QStringLiteral("indicatorsZone"));
  QVERIFY(zone);
  nav_->show(QStringLiteral("indicators"),
             {{QStringLiteral("area"), QVariantList{36.8, 39.1, 36.2, 40.1}}});
  QCOMPARE(zone->currentIndex(), 4);
  QList<double> bounds;
  for (const QDoubleSpinBox *s : page.findChildren<QDoubleSpinBox *>())
    bounds << s->value();
  for (double v : {36.8, 39.1, 36.2, 40.1})
    QVERIFY2(bounds.contains(v), qPrintable(QString::number(v)));
  // The Catalog step's whole choice.
  nav_->show(QStringLiteral("indicators"),
             {{QStringLiteral("catalog"), dir_->filePath("x.csv")},
              {QStringLiteral("zone"), QStringLiteral("circle")},
              {QStringLiteral("lat"), 37.25},
              {QStringLiteral("lon"), 37.75},
              {QStringLiteral("radiusKm"), 123.0},
              {QStringLiteral("decluster"), true}});
  QCOMPARE(zone->currentIndex(), 3);
  bool sawCatalog = false;
  for (const QLineEdit *e : page.findChildren<QLineEdit *>())
    sawCatalog = sawCatalog || e->text() == dir_->filePath("x.csv");
  QVERIFY(sawCatalog);
  bounds.clear();
  for (const QDoubleSpinBox *s : page.findChildren<QDoubleSpinBox *>())
    bounds << s->value();
  QVERIFY(bounds.contains(37.25) && bounds.contains(123.0));
  // A region's own catalog.
  nav_->show(QStringLiteral("indicators"),
             {{QStringLiteral("regionCatalog"), dir_->filePath("r.csv")},
              {QStringLiteral("regionName"), QStringLiteral("SOM, region 3")}});
  QCOMPARE(zone->currentIndex(), 0);
  auto *note = page.findChild<QFrame *>(QStringLiteral("infoNote"));
  QVERIFY(note && !note->isHidden());
  page.findChild<QPushButton *>(QStringLiteral("regionClear"))->click();
  QVERIFY(note->isHidden());
  // Other pages' ids are not for it.
  nav_->show(QStringLiteral("map"),
             {{QStringLiteral("area"), QVariantList{1, 2, 3, 4}}});
  QCOMPARE(zone->currentIndex(), 0);
}

void TstMapCatalog::indicatorsRunTheRecipeOfTheStudy() {
  {
    // No study: no run buttons.
    IndicatorsWidget page(ctx_);
    QVERIFY(page.findChild<QPushButton *>(QStringLiteral("runEveryCase"))
                ->isHidden());
  }
  QVERIFY(makeStudy(true));
  IndicatorsWidget page(ctx_);
  auto *all = page.findChild<QPushButton *>(QStringLiteral("runEveryCase"));
  auto *one = page.findChild<QPushButton *>(QStringLiteral("runThisCase"));
  QVERIFY(!all->isHidden() && !one->isHidden());
  const QString recipe = page.recipeId();
  QVERIFY(!recipe.isEmpty());
  QSignalSpy nav(nav_.get(), &Navigator::requested);
  all->click();
  QCOMPARE(nav.count(), 1);
  QCOMPARE(nav.last().at(0).toString(), QStringLiteral("runs"));
  QCOMPARE(nav.last().at(1).toMap(),
           (QVariantMap{{QStringLiteral("runRecipe"), recipe},
                        {kNavShow, false}}));
  one->click();
  QCOMPARE(nav.count(), 2);
  QCOMPARE(nav.last().at(1).toMap(),
           (QVariantMap{{QStringLiteral("runRecipe"), recipe},
                        {QStringLiteral("case"), QStringLiteral("a")},
                        {kNavShow, false}}));
}

// With the study's inputs used, the results show the active case's finished
// run of the recipe, not "No run yet".
void TstMapCatalog::indicatorsShowTheCasesFinishedRun() {
  QVERIFY(makeStudy(true));
  const study::Study &s = store_->study();
  QVERIFY(study::runCell(s, s.cases[0], QString(), s.recipes[0],
                         QStringLiteral("test"), {}));
  QCOMPARE(study::cellOf(s, s.cases[0], QString(), s.recipes[0]).state,
           study::CellState::Done);
  QWidget holder;
  auto *page = new IndicatorsWidget(ctx_, &holder);
  auto *results = page->findChild<IndicatorsResultsPane *>();
  QVERIFY(results);
  QVERIFY(results->shownFolder().isEmpty());
  holder.show();
  QVERIFY(page->isVisible());
  QVERIFY(!results->shownFolder().isEmpty());
  QVERIFY(results->shownFolder().startsWith(
      study::runDir(s, s.cases[0], QString(), s.recipes[0])));
}

QTEST_MAIN(TstMapCatalog)
#include "tst_mapcatalog.moc"
