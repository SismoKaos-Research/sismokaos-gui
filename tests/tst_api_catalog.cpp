// catalog.*: reading a catalogue as a job (once per file), the filter and
// what it keeps, the Map page's area as a call, the export and the hand-on
// to the Indicators; a station's feature table with the earthquakes around
// it, the figures drawn into files, the labels and the comparison grid; the
// sub-regions run. Every method through the dispatcher, its answers and
// events checked against their declared shapes.
#include <QFile>
#include <QJsonDocument>
#include <QTimeZone>
#include <QtTest>

#include "analysis/events.h"
#include "api/backend.h"
#include "api/catalogservice.h"
#include "api/dispatcher.h"
#include "apitest.h"
#include "fx/npy.h"
#include "tdvms/catalog.h"

using namespace skg;

static void initResources() { Q_INIT_RESOURCE(data); }

namespace {

const QString kSynthetic =
    QStringLiteral(SKG_TEST_DATA "/cbi/synthetic_catalog.csv");
const QString kEvents = QStringLiteral(SKG_TEST_DATA "/analysis/events.csv");
const QString kStations =
    QStringLiteral(SKG_TEST_DATA "/analysis/stations.csv");
const QString kFaults = QStringLiteral(SKG_TEST_DATA "/analysis/faults.shp");

// The first job.finished from event `from` on, whose job is `id`.
std::optional<QJsonObject> jobEnd(ApiFixture &fx, double id,
                                  int timeoutMs = 60000) {
  return fx.waitEvent(
      QStringLiteral("job.finished"), timeoutMs,
      [id](const QJsonObject &e) { return at(e, "job.id").toDouble() == id; });
}

// An fx-style feature table of ELZG over two days around the Sivrice
// earthquake (24 January 2020), a window an hour, with its run metadata.
QString writeTable(const QString &dir) {
  fx::NpyTable t;
  t.fields.append(
      fx::NpyField{QStringLiteral("Pencere_ID"), QStringLiteral("<U50")});
  t.fields.append(
      fx::NpyField{QStringLiteral("Zaman_Dk"), QStringLiteral("<f8")});
  t.fields.append(fx::NpyField{QStringLiteral("Z_RMS"), QStringLiteral("<f8")});
  const double start =
      double(QDateTime(QDate(2020, 1, 24), QTime(1, 0), QTimeZone::UTC)
                 .toSecsSinceEpoch());
  QStringList ids;
  std::vector<double> minutes, rms;
  for (int h = 0; h < 46; ++h) {
    ids << QStringLiteral("w%1").arg(h);
    minutes.push_back((start + h * 3600.0) / 60.0);
    rms.push_back(std::sin(h / 3.0));
  }
  t.rows = int(ids.size());
  t.strings.append(ids);
  t.strings.append(QStringList());
  t.strings.append(QStringList());
  t.numeric.append(std::vector<double>());
  t.numeric.append(minutes);
  t.numeric.append(rms);
  const QString path = QDir(dir).filePath(QStringLiteral("ELZG_features.npy"));
  if (!fx::writeNpy(path, t))
    return {};
  QFile meta(QDir(dir).filePath(QStringLiteral("ELZG_run_metadata.json")));
  if (!meta.open(QIODevice::WriteOnly))
    return {};
  meta.write(QJsonDocument(QJsonObject{{"station", "ELZG"}, {"win_sec", 200}})
                 .toJson());
  return path;
}

} // namespace

class TstApiCatalog : public QObject {
  Q_OBJECT

private slots:
  void initTestCase() { initResources(); }

  void readsAndFilters() {
    ApiFixture fx;
    API_CALL(st0, fx, "catalog.state", {});
    QCOMPARE(st0.value()["eventCount"].toInt(), 0);
    QCOMPARE(st0.value()["wanted"].toBool(), false);
    API_CALL(saved0, fx, "catalog.saved", {});
    QCOMPARE(saved0.value()["source"].toString(), QStringLiteral("file"));
    API_FAILS(fx, "params.invalid", "catalog.open", {{"source", "nowhere"}});
    API_FAILS(fx, "params.invalid", "catalog.open", {});

    // A file of one's own: a job, then the catalogue and what is kept.
    const QString own = fx.tmp.filePath("own.csv");
    QVERIFY(QFile::copy(kSynthetic, own));
    API_CALL(opened, fx, "catalog.open",
             {{"source", "file"}, {"path", own}, {"remember", true}});
    const double job = opened.value()["jobId"].toDouble();
    QVERIFY(job > 0);
    QVERIFY(jobEnd(fx, job));
    QVERIFY(fx.waitEvent("catalog.changed", 10000, [](const QJsonObject &e) {
      return at(e, "state.eventCount").toInt() == 2506 &&
             at(e, "state.selectionReady").toBool();
    }));
    API_CALL(st1, fx, "catalog.state", {});
    QCOMPARE(st1.value()["keptCount"].toInt(), 2506);
    QCOMPARE(st1.value()["path"].toString(), own);
    QCOMPARE(st1.value()["canHandOn"].toBool(), true);
    QVERIFY(!st1.value()["messageIsWarning"].toBool());
    API_CALL(saved, fx, "catalog.saved", {});
    QCOMPARE(saved.value()["path"].toString(), own);
    // The same file is not read again: unchanged, nothing; forced, from
    // what was read (no job).
    API_CALL(again, fx, "catalog.open", {{"source", "file"}, {"path", own}});
    QVERIFY(again.value()["jobId"].isNull());
    API_CALL(forced, fx, "catalog.open",
             {{"source", "file"}, {"path", own}, {"force", true}});
    QVERIFY(forced.value()["jobId"].isNull());

    // The filter.
    API_CALL(f1, fx, "catalog.setFilter",
             {{"filter", QJsonObject{{"minMag", 2.0},
                                     {"from", "2019-01-01"},
                                     {"to", QJsonValue()}}}});
    QVERIFY(f1.value()["jobId"].isNull()); // small: at once
    API_CALL(st2, fx, "catalog.state", {});
    const int kept2 = st2.value()["keptCount"].toInt();
    QVERIFY(kept2 > 0 && kept2 < 2506);
    QCOMPARE(at(st2.value().toObject(), "filter.from").toString(),
             QStringLiteral("2019-01-01"));
    QVERIFY(st2.value()["filterText"].toString().contains("2019-01-01"));
    API_FAILS(fx, "catalog.zoneFileMissing", "catalog.setFilter",
              {{"filter", QJsonObject{{"zone", "geojson"}, {"zoneFile", ""}}}});
    API_FAILS(fx, "params.invalid", "catalog.setFilter",
              {{"filter", QJsonObject{{"zone", "square"}}}});
    API_FAILS(fx, "params.invalid", "catalog.setFilter",
              {{"filter", QJsonObject{{"from", "someday"}}}});
    API_FAILS(fx, "params.invalid", "catalog.setFilter", {});
    // Unapplied: remembered, the kept events stay.
    API_CALL(f2, fx, "catalog.setFilter",
             {{"filter", QJsonObject{{"zone", "none"},
                                     {"from", QJsonValue()},
                                     {"minMag", 0.0}}},
              {"apply", false}});
    API_CALL(st3, fx, "catalog.state", {});
    QCOMPARE(st3.value()["keptCount"].toInt(), kept2);

    // The Map page's area.
    API_CALL(a1, fx, "catalog.applyArea",
             {{"area", QJsonArray{38.6, 38.3, 39.0, 39.4}}});
    API_CALL(st4, fx, "catalog.state", {});
    QCOMPARE(at(st4.value().toObject(), "filter.zone").toString(),
             QStringLiteral("rect"));
    QCOMPARE(at(st4.value().toObject(), "filter.latMin").toDouble(), 38.3);
    const int inArea = st4.value()["keptCount"].toInt();
    QVERIFY(inArea > 0 && inArea < 2506);
    API_FAILS(fx, "params.invalid", "catalog.applyArea",
              {{"area", QJsonArray{1, 2}}});
    API_FAILS(fx, "params.invalid", "catalog.applyArea",
              {{"area", QJsonArray{1, 2, "x", 4}}});

    // What is kept, as rows, as columns, at a glance.
    API_CALL(rows, fx, "catalog.kept", {{"first", 1}, {"count", 3}});
    QCOMPARE(rows.value()["total"].toInt(), inArea);
    QCOMPARE(rows.value()["rows"].toArray().size(), 3);
    const QJsonObject row0 = rows.value()["rows"].toArray()[0].toObject();
    QVERIFY(row0["lat"].toDouble() >= 38.3 && row0["lat"].toDouble() <= 38.6);
    QVERIFY(!row0["time"].toString().isEmpty());
    API_CALL(none, fx, "catalog.kept", {{"first", inArea + 5}});
    QCOMPARE(none.value()["rows"].toArray().size(), 0);
    API_FAILS(fx, "params.invalid", "catalog.kept", {{"first", -1}});
    API_CALL(cols, fx, "catalog.columns", {});
    QCOMPARE(cols.value()["epoch"].toArray().size(), inArea);
    QCOMPARE(cols.value()["place"].toArray().size(), inArea);
    API_CALL(all, fx, "catalog.columns", {{"all", true}});
    QCOMPARE(all.value()["mag"].toArray().size(), 2506);
    API_CALL(sum, fx, "catalog.summary", {});
    QCOMPARE(sum.value()["kept"].toInt(), inArea);
    QVERIFY(!sum.value()["mc"].isNull());
    QVERIFY(sum.value()["first"].toString() <= sum.value()["last"].toString());

    // The export reads back.
    const QString out = fx.tmp.filePath("kept.csv");
    API_CALL(ex, fx, "catalog.exportCsv", {{"path", out}});
    QCOMPARE(ex.value()["count"].toInt(), inArea);
    QCOMPARE(int(analysis::loadEvents(out).size()), inArea);
    API_FAILS(fx, "catalog.writeFailed", "catalog.exportCsv",
              {{"path", fx.tmp.filePath("no/such/folder/x.csv")}});
    API_FAILS(fx, "params.invalid", "catalog.exportCsv", {});

    // What goes on to the Indicators, and they take it.
    API_CALL(in, fx, "catalog.indicatorsInput", {});
    QCOMPARE(in.value()["catalog"].toString(), own);
    QCOMPARE(in.value()["zone"].toString(), QStringLiteral("rect"));
    QCOMPARE(in.value()["area"].toArray().size(), 4);
    API_CALL(took, fx, "indicators.take", {{"input", in.value().toObject()}});
    QCOMPARE(took.value()["zone"].toString(), QStringLiteral("rect"));
    QCOMPARE(took.value()["latMax"].toDouble(), 38.6);

    // Nothing kept: nothing to write.
    API_CALL(f3, fx, "catalog.setFilter",
             {{"filter", QJsonObject{{"minMag", 9.5}}}});
    API_FAILS(fx, "catalog.nothingKept", "catalog.exportCsv", {{"path", out}});

    // The built-in list: read at once, nothing to hand on.
    API_CALL(b, fx, "catalog.open", {{"source", "builtIn"}});
    QVERIFY(b.value()["jobId"].isNull());
    API_CALL(st5, fx, "catalog.state", {});
    QCOMPARE(st5.value()["source"].toString(), QStringLiteral("builtIn"));
    QCOMPARE(st5.value()["eventCount"].toInt(),
             int(tdvms::loadEvents().size()));
    QCOMPARE(st5.value()["canHandOn"].toBool(), false);
    // A file that is not there says so.
    API_CALL(m, fx, "catalog.open",
             {{"source", "file"}, {"path", fx.tmp.filePath("gone.csv")}});
    API_CALL(st6, fx, "catalog.state", {});
    QVERIFY(st6.value()["messageIsWarning"].toBool());
    QCOMPARE(st6.value()["eventCount"].toInt(), 0);
    // The study's, without a study: nothing read.
    API_CALL(sd, fx, "catalog.open", {{"source", "study"}});
    QCOMPARE(fx.backend->catalog().events()->size(), size_t(0));
    API_CLEAN(fx);
  }

  void stationFiguresLabelsGrid() {
    ApiFixture fx;
    API_CALL(o, fx, "catalog.open", {{"source", "file"}, {"path", kEvents}});
    if (const double id = o.value()["jobId"].toDouble())
      QVERIFY(jobEnd(fx, id));
    QTRY_COMPARE(fx.backend->catalog().events()->size(), size_t(5));

    // Nothing yet.
    API_FAILS(fx, "catalog.noTable", "catalog.labelWindows", {});
    API_FAILS(fx, "catalog.noTable", "catalog.figure",
              {{"figure", QJsonObject{{"kind", "daily"},
                                      {"column", "Z_RMS"},
                                      {"day", "2020-01-24"}}}});
    API_FAILS(fx, "catalog.noStation", "catalog.figure",
              {{"figure", QJsonObject{{"kind", "stationMap"}}}});
    API_FAILS(fx, "catalog.noStationEvents", "catalog.exportStationEvents",
              {{"path", fx.tmp.filePath("ev.csv")}});
    API_FAILS(fx, "catalog.noTable", "catalog.exportDailyFigures",
              {{"figure", QJsonObject{{"kind", "daily"}, {"column", "Z_RMS"}}},
               {"dir", fx.tmp.path()}});
    API_CALL(g0, fx, "catalog.grid", {});
    QVERIFY(g0.value()["grid"].isNull());
    API_FAILS(fx, "catalog.noGrid", "catalog.saveGrid",
              {{"path", fx.tmp.filePath("g.png")}});

    // The table, read as a job; its metadata names the station.
    const QString table = writeTable(fx.tmp.path());
    QVERIFY(!table.isEmpty());
    API_CALL(t, fx, "catalog.setTable", {{"path", table}, {"remember", true}});
    QVERIFY(t.value()["jobId"].toDouble() > 0);
    QVERIFY(
        fx.waitEvent("catalog.stationChanged", 20000, [](const QJsonObject &e) {
          return at(e, "station.rows").toInt() == 46;
        }));
    API_CALL(s1, fx, "catalog.station", {});
    QCOMPARE(s1.value()["tableStation"].toString(), QStringLiteral("ELZG"));
    QCOMPARE(s1.value()["winSec"].toDouble(), 200.0);
    QVERIFY(s1.value()["columns"].toArray().contains("Z_RMS"));
    QVERIFY(!s1.value()["spanStart"].isNull());
    QCOMPARE(fx.settings->value("analysis/table").toString(), table);
    API_FAILS(fx, "params.invalid", "catalog.setTable", {});

    // The station: looked up, not found, or given.
    API_CALL(s2, fx, "catalog.setStation",
             {{"code", "elzg"}, {"stationList", kStations}});
    QCOMPARE(at(s2.value().toObject(), "position.code").toString(),
             QStringLiteral("ELZG"));
    QCOMPARE(at(s2.value().toObject(), "position.lat").toDouble(), 38.68);
    QVERIFY(s2.value()["eventCount"].toInt() > 0);
    QCOMPARE(at(s2.value().toObject(), "mainEvent.mag").toDouble(), 6.8);
    API_CALL(s3, fx, "catalog.setStation",
             {{"code", "NOPE"}, {"stationList", kStations}});
    QVERIFY(s3.value()["position"].isNull());
    QVERIFY(s3.value()["messageIsWarning"].toBool());
    API_CALL(s4, fx, "catalog.setStation",
             {{"code", "ELZG"}, {"lat", 38.68}, {"lon", 39.26}});
    QCOMPARE(at(s4.value().toObject(), "position.lon").toDouble(), 39.26);
    API_FAILS(fx, "params.invalid", "catalog.setStation", {});

    // The fault lines: a job; the events then name their nearest fault.
    API_CALL(fl, fx, "catalog.setFaults", {{"path", kFaults}});
    QVERIFY(fx.waitEvent("catalog.changed", 20000, [](const QJsonObject &e) {
      return at(e, "state.faultSegments").toInt() > 0;
    }));
    QTRY_VERIFY(!fx.backend->catalog().stationEvents().empty());
    API_CALL(ev, fx, "catalog.stationEvents", {});
    QVERIFY(!ev.value().toArray().isEmpty());
    QVERIFY(
        !ev.value().toArray()[0].toObject()["faultName"].toString().isEmpty());
    API_CALL(s5, fx, "catalog.station", {});
    QVERIFY(!s5.value()["nearestFault"].isNull());
    const QString evCsv = fx.tmp.filePath("ev.csv");
    API_CALL(evx, fx, "catalog.exportStationEvents", {{"path", evCsv}});
    QCOMPARE(evx.value()["count"].toInt(), ev.value().toArray().size());
    QVERIFY(QFileInfo(evCsv).size() > 0);

    // Figures into files: the service's own, or a path given.
    API_CALL(
        map, fx, "catalog.figure",
        {{"figure", QJsonObject{{"kind", "stationMap"}, {"extentKm", 200.0}}},
         {"scale", 0.5}});
    QVERIFY(QImage(map.value()["path"].toString()).width() == 400);
    API_CALL(day, fx, "catalog.figure",
             {{"figure", QJsonObject{{"kind", "daily"},
                                     {"column", "Z_RMS"},
                                     {"day", "2020-01-24"},
                                     {"yMin", -1.0},
                                     {"yMax", 1.0}}}});
    QVERIFY(!QImage(day.value()["path"].toString()).isNull());
    QVERIFY(day.value()["note"].toString().contains("2020-01-24"));
    const QString svg = fx.tmp.filePath("all.svg");
    API_CALL(
        comb, fx, "catalog.figure",
        {{"figure", QJsonObject{{"kind", "combined"}, {"column", "Z_RMS"}}},
         {"path", svg},
         {"format", "svg"}});
    QCOMPARE(comb.value()["path"].toString(), svg);
    QVERIFY(QFileInfo(svg).size() > 0);
    API_CALL(cen, fx, "catalog.figure",
             {{"figure", QJsonObject{{"kind", "centred"},
                                     {"column", "Z_RMS"},
                                     {"windowDays", 3}}}});
    QVERIFY(!cen.value()["path"].toString().isEmpty());
    API_FAILS(fx, "params.invalid", "catalog.figure",
              {{"figure", QJsonObject{{"kind", "pie"}}}});
    API_FAILS(
        fx, "params.invalid", "catalog.figure",
        {{"figure", QJsonObject{{"kind", "daily"}, {"column", "Z_RMS"}}}});
    API_FAILS(
        fx, "params.invalid", "catalog.figure",
        {{"figure", QJsonObject{{"kind", "stationMap"}}}, {"format", "gif"}});
    API_FAILS(
        fx, "catalog.badColumn", "catalog.figure",
        {{"figure", QJsonObject{{"kind", "combined"}, {"column", "NOPE"}}}});
    API_FAILS(fx, "catalog.noRegions", "catalog.figure",
              {{"figure", QJsonObject{{"kind", "region"}}}});

    // Every daily figure, as a job.
    const QString dailyDir = fx.tmp.filePath("daily");
    QVERIFY(QDir().mkpath(dailyDir));
    API_CALL(dx, fx, "catalog.exportDailyFigures",
             {{"figure", QJsonObject{{"kind", "daily"}, {"column", "Z_RMS"}}},
              {"dir", dailyDir},
              {"scale", 0.3}});
    const auto dEnd = jobEnd(fx, dx.value()["jobId"].toDouble());
    QVERIFY(dEnd);
    QCOMPARE(at(*dEnd, "job.state").toString(), QStringLiteral("done"));
    QVERIFY(QFileInfo::exists(
        QDir(dailyDir).filePath("ELZG_Z_RMS_2020_01_24.png")));
    QVERIFY(
        QFileInfo::exists(QDir(dailyDir).filePath("ELZG_Z_RMS_all_days.png")));

    // Labels beside the table.
    API_CALL(lab, fx, "catalog.labelWindows", {{"winSec", 3600.0}});
    QCOMPARE(lab.value()["windows"].toInt(), 46);
    QVERIFY(lab.value()["withEvents"].toInt() >= 1);
    QVERIFY(QFileInfo::exists(lab.value()["npyPath"].toString()));

    // The comparison grid, as a job.
    API_FAILS(fx, "params.invalid", "catalog.buildGrid",
              {{"tables", QJsonArray{}}, {"column", "Z_RMS"}});
    API_CALL(
        gr, fx, "catalog.buildGrid",
        {{"tables", QJsonArray{table}}, {"column", "Z_RMS"}, {"maxDays", 1}});
    QVERIFY(fx.waitEvent("catalog.gridChanged", 60000));
    API_CALL(g1, fx, "catalog.grid", {});
    QCOMPARE(at(g1.value().toObject(), "grid.stations").toInt(), 1);
    QCOMPARE(at(g1.value().toObject(), "grid.days").toInt(), 1);
    const QString gridPng = fx.tmp.filePath("grid.png");
    API_CALL(gs, fx, "catalog.saveGrid", {{"path", gridPng}});
    QVERIFY(!QImage(gridPng).isNull());

    // No table again.
    API_CALL(t0, fx, "catalog.setTable", {{"path", ""}});
    QVERIFY(t0.value()["jobId"].isNull());
    API_CALL(s6, fx, "catalog.station", {});
    QCOMPARE(s6.value()["rows"].toInt(), 0);
    API_FAILS(fx, "catalog.noTable", "catalog.labelWindows", {});
    API_CLEAN(fx);
  }

  void regions() {
    ApiFixture fx;
    API_CALL(rs, fx, "catalog.regionsSettings", {});
    QCOMPARE(rs.value()["regions"].toInt(), 5);
    API_CALL(r0, fx, "catalog.regions", {});
    QCOMPARE(r0.value()["done"].toBool(), false);
    QCOMPARE(r0.value()["canRun"].toBool(), false);
    API_CALL(o, fx, "catalog.open", {{"source", "file"}, {"path", kSynthetic}});
    QVERIFY(jobEnd(fx, o.value()["jobId"].toDouble()));
    QTRY_VERIFY(fx.backend->catalog().selectionReady() &&
                !fx.backend->catalog().kept()->empty());
    // A filter: the kept events are written beside the results.
    API_CALL(f, fx, "catalog.setFilter",
             {{"filter", QJsonObject{{"minMag", 1.5}}}});
    API_FAILS(fx, "catalog.regionsInvalid", "catalog.runRegions",
              {{"settings", QJsonObject{{"outDir", ""}}}});
    const QString out = fx.tmp.filePath("regions");
    API_CALL(run, fx, "catalog.runRegions",
             {{"settings", QJsonObject{{"methods", 1},
                                       {"regions", 3},
                                       {"iterations", 300},
                                       {"maps", false},
                                       {"showFaults", false},
                                       {"showCities", false},
                                       {"outDir", out}}}});
    const double job = run.value()["jobId"].toDouble();
    QVERIFY(job > 0);
    API_FAILS(fx, "catalog.busy", "catalog.runRegions", {});
    API_CALL(r1, fx, "catalog.regions", {});
    QCOMPARE(r1.value()["running"].toBool(), true);
    QCOMPARE(r1.value()["jobId"].toDouble(), job);
    QVERIFY(jobEnd(fx, job, 120000));
    QVERIFY(
        fx.waitEvent("catalog.regionsChanged", 10000, [](const QJsonObject &e) {
          return at(e, "regions.done").toBool() &&
                 !at(e, "regions.running").toBool();
        }));
    API_CALL(r2, fx, "catalog.regions", {});
    QCOMPARE(r2.value()["outDir"].toString(), out);
    const QJsonArray rows = r2.value()["rows"].toArray();
    QVERIFY(!rows.isEmpty() && rows.size() <= 3);
    QVERIFY(QFileInfo::exists(rows[0].toObject()["path"].toString()));
    QVERIFY(QFileInfo::exists(QDir(out).filePath("catalog_selection.csv")));
    QCOMPARE(r2.value()["maps"].toArray().size(), 3); // SOM, two study maps
    API_CALL(fig, fx, "catalog.figure",
             {{"figure", QJsonObject{{"kind", "region"}, {"map", 0}}},
              {"scale", 0.3}});
    QVERIFY(!QImage(fig.value()["path"].toString()).isNull());
    // Remembered for the next session.
    API_CALL(rs2, fx, "catalog.regionsSettings", {});
    QCOMPARE(rs2.value()["regions"].toInt(), 3);
    QCOMPARE(rs2.value()["outDir"].toString(), out);
    API_CALL(stop, fx, "catalog.stopRegions", {});
    API_FAILS(fx, "params.invalid", "catalog.runRegions",
              {{"settings", QJsonObject{{"regions", "many"}}}});
    API_CLEAN(fx);
  }
};

QTEST_MAIN(TstApiCatalog)
#include "tst_api_catalog.moc"
