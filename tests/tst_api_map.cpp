// map.*: the map's earthquakes as time-sorted columns and its stations with
// their dates, counts by year and at a time, what lies in an area or near
// an earthquake, the picks and the area the page hands on, the remembered
// view; the study's catalogue read once for the map and the Catalog step,
// and followed when the study changes. Every method through the dispatcher.
#include <QFile>
#include <QtTest>

#include "api/backend.h"
#include "api/catalogservice.h"
#include "api/dispatcher.h"
#include "api/mapservice.h"
#include "apitest.h"
#include "study/store.h"
#include "tdvms/catalog.h"

using namespace skg;

static void initResources() { Q_INIT_RESOURCE(data); }

namespace {

const QString kSynthetic =
    QStringLiteral(SKG_TEST_DATA "/cbi/synthetic_catalog.csv");

std::optional<QJsonObject> jobEnd(ApiFixture &fx, double id) {
  return fx.waitEvent(
      QStringLiteral("job.finished"), 60000,
      [id](const QJsonObject &e) { return at(e, "job.id").toDouble() == id; });
}

// A study in `fx`'s folder whose catalogue is the synthetic one.
bool makeStudy(ApiFixture &fx) {
  const QString dir = fx.tmp.filePath(QStringLiteral("study"));
  const api::Result r =
      fx.call(QStringLiteral("study.create"),
              {{QStringLiteral("dir"), dir}, {QStringLiteral("name"), "Map"}});
  if (!r.ok() || !QFile::copy(kSynthetic, QDir(dir).filePath("catalog.csv")))
    return false;
  return fx.backend->store()->update(
      [](study::Study &s) { s.catalog = QStringLiteral("catalog.csv"); });
}

} // namespace

class TstApiMap : public QObject {
  Q_OBJECT

private slots:
  void initTestCase() { initResources(); }

  void builtInListPicksAndArea() {
    ApiFixture fx;
    API_CALL(s0, fx, "map.state", {});
    QCOMPARE(s0.value()["started"].toBool(), false);
    QCOMPARE(s0.value()["quakeCount"].toInt(), 0);
    QVERIFY(s0.value()["firstYear"].isNull());
    API_CALL(l, fx, "map.load", {});
    QVERIFY(l.value()["jobId"].isNull()); // the built-in list: at once
    QVERIFY(fx.waitEvent("map.changed", 1000, [](const QJsonObject &e) {
      return at(e, "state.quakeCount").toInt() > 400;
    }));
    API_CALL(s1, fx, "map.state", {});
    const int n = s1.value()["quakeCount"].toInt();
    QCOMPARE(n, int(tdvms::loadEvents().size()));
    QVERIFY(s1.value()["stationCount"].toInt() > 1000);
    QVERIFY(s1.value()["source"].toString().contains("built-in"));

    // The columns, sorted by time, with the years indexed.
    API_CALL(q, fx, "map.quakes", {});
    const QJsonArray epoch = q.value()["epoch"].toArray();
    QCOMPARE(epoch.size(), n);
    QCOMPARE(q.value()["mag"].toArray().size(), n);
    for (int i = 1; i < epoch.size(); ++i)
      QVERIFY(epoch[i - 1].toDouble() <= epoch[i].toDouble());
    const int years =
        s1.value()["lastYear"].toInt() - s1.value()["firstYear"].toInt() + 1;
    QCOMPARE(q.value()["yearStart"].toArray().size(), years + 1);
    QCOMPARE(q.value()["yearStart"].toArray().last().toInt(), n);
    API_CALL(st, fx, "map.stations", {});
    int dated = 0;
    for (const QJsonValue &v : st.value().toArray())
      dated += v.toObject()["periods"].toArray().isEmpty() ? 0 : 1;
    QVERIFY(dated > 500);

    // Counts by year and at a time.
    API_CALL(yc, fx, "map.yearCounts", {{"minMag", 0.0}});
    int total = 0;
    for (const QJsonValue &c : yc.value()["counts"].toArray())
      total += c.toInt();
    QCOMPARE(total, n);
    QCOMPARE(yc.value()["counts"].toArray().size(), years);
    const QString last = s1.value()["last"].toString();
    API_CALL(sh, fx, "map.shown",
             {{"time", last}, {"window", "all"}, {"minMag", 0.0}});
    QCOMPARE(sh.value()["quakes"].toInt(), n);
    QVERIFY(sh.value()["stations"].toInt() > 100);
    API_CALL(sh5, fx, "map.shown", {{"time", last}, {"window", "lastYear"}});
    QVERIFY(sh5.value()["quakes"].toInt() < n);
    API_FAILS(fx, "params.invalid", "map.shown", {{"time", "never"}});
    API_FAILS(fx, "params.invalid", "map.shown",
              {{"time", last}, {"window", "decade"}});

    // Picks.
    API_CALL(p1, fx, "map.pick", {{"index", 0}});
    QCOMPARE(p1.value().toArray(), (QJsonArray{0}));
    API_CALL(p2, fx, "map.pick", {{"index", 5}});
    API_CALL(p3, fx, "map.pick", {{"index", 0}});
    QCOMPARE(p3.value().toArray(), (QJsonArray{5}));
    API_FAILS(fx, "params.invalid", "map.pick", {{"index", -1}});
    API_FAILS(fx, "params.invalid", "map.pick", {{"index", n}});
    API_CALL(p4, fx, "map.setPicks",
             {{"indices", QJsonArray{3, 2, 3, n + 10}}});
    QCOMPARE(p4.value().toArray(), (QJsonArray{3, 2}));
    API_CALL(picks, fx, "map.picks", {});
    QCOMPARE(picks.value().toArray().size(), 2);
    QCOMPARE(at(picks.value().toArray()[0].toObject(), "index").toInt(), 3);
    API_CALL(near, fx, "map.near", {{"index", 3}});
    QVERIFY(!near.value()["text"].toString().isEmpty());
    API_FAILS(fx, "params.invalid", "map.near", {{"index", n}});
    // Cases belong to a study.
    API_FAILS(fx, "study.notOpen", "map.casesArgs", {});

    // The area.
    API_CALL(a, fx, "map.setArea", {{"area", QJsonArray{42, 36, 26, 45}}});
    API_CALL(s2, fx, "map.state", {});
    QCOMPARE(s2.value()["area"].toArray(),
             (QJsonArray{36.0, 42.0, 26.0, 45.0}));
    API_CALL(
        in, fx, "map.inArea",
        {{"time", last}, {"window", "all"}, {"minMag", 0.0}, {"limit", 5}});
    QCOMPARE(in.value()["quakes"].toArray().size(), 5);
    QVERIFY(in.value()["total"].toInt() >= 5);
    QVERIFY(in.value()["stations"].toInt() > 100);
    const QJsonArray largest = in.value()["quakes"].toArray();
    API_CALL(other, fx, "map.inArea",
             {{"time", last}, {"area", QJsonArray{0, 1, 0, 1}}});
    QCOMPARE(other.value()["total"].toInt(), 0);
    API_FAILS(fx, "params.invalid", "map.inArea",
              {{"time", last}, {"area", QJsonArray{1, 2}}});
    API_FAILS(fx, "params.invalid", "map.setArea", {});
    API_FAILS(fx, "params.invalid", "map.setArea",
              {{"area", QJsonArray{1, 1, 2, 2}}});
    API_CALL(c, fx, "map.clear", {});
    API_CALL(s3, fx, "map.state", {});
    QVERIFY(s3.value()["area"].isNull());
    QCOMPARE(s3.value()["picks"].toArray().size(), 0);
    API_FAILS(fx, "params.invalid", "map.inArea", {{"time", last}});
    API_FAILS(fx, "map.noPicks", "map.casesArgs", {});

    // The view, remembered.
    API_CALL(v, fx, "map.setView",
             {{"view", QJsonObject{{"minMag", 3.5}, {"window", "lastYear"}}}});
    QCOMPARE(v.value()["minMag"].toDouble(), 3.5);
    QCOMPARE(v.value()["window"].toString(), QStringLiteral("lastYear"));
    QCOMPARE(v.value()["layers"].toString(), QStringLiteral("qsfc"));
    QCOMPARE(fx.settings->value("map/minMagnitude").toDouble(), 3.5);
    API_FAILS(fx, "params.invalid", "map.setView",
              {{"view", QJsonObject{{"window", "decade"}}}});
    API_FAILS(fx, "params.invalid", "map.setView", {});
    API_CLEAN(fx);
  }

  void studyCatalogReadOnceAndFollowed() {
    ApiFixture fx;
    QVERIFY(makeStudy(fx));
    // The map reads the study's catalogue as a job.
    API_CALL(l, fx, "map.load", {});
    const double job = l.value()["jobId"].toDouble();
    QVERIFY(job > 0);
    QVERIFY(fx.waitEvent("map.changed", 1000, [](const QJsonObject &e) {
      return at(e, "state.loading").toBool();
    }));
    QVERIFY(jobEnd(fx, job));
    QVERIFY(fx.waitEvent("map.changed", 10000, [](const QJsonObject &e) {
      return at(e, "state.quakeCount").toInt() == 2506 &&
             !at(e, "state.loading").toBool();
    }));
    API_CALL(s1, fx, "map.state", {});
    QVERIFY(s1.value()["source"].toString().contains("catalog.csv"));
    // The Catalog step reads the same file: what the map read, no job.
    API_CALL(c, fx, "catalog.open", {{"source", "study"}});
    QVERIFY(c.value()["jobId"].isNull());
    QCOMPARE(fx.backend->catalog().events()->size(), size_t(2506));

    // Picks become cases, in time order, in the contract's form.
    API_CALL(p, fx, "map.setPicks", {{"indices", QJsonArray{2505, 0}}});
    API_CALL(args, fx, "map.casesArgs", {});
    const QJsonArray events = args.value()["addEvents"].toArray();
    QCOMPARE(events.size(), 2);
    QVERIFY(events[0].toObject()["time"].toString() <
            events[1].toObject()["time"].toString());
    QCOMPARE(events[0].toObject()["id"].toString(), QStringLiteral("100000"));

    // The study changes: the map follows (the catalogue from what was read,
    // the new station added), the picks kept.
    const int stations = s1.value()["stationCount"].toInt();
    QVERIFY(fx.backend->store()->update([](study::Study &s) {
      study::ExtraStation x;
      x.code = QStringLiteral("XTRA");
      x.network = QStringLiteral("ZZ");
      x.lat = 38.0;
      x.lon = 38.0;
      s.extraStations << x;
    }));
    QVERIFY(fx.waitEvent("map.changed", 5000, [stations](const QJsonObject &e) {
      return at(e, "state.stationCount").toInt() == stations + 1;
    }));
    API_CALL(s2, fx, "map.state", {});
    QCOMPARE(s2.value()["picks"].toArray().size(), 2);
    QCOMPARE(fx.backend->map().stations()->back().code, QStringLiteral("XTRA"));
    API_CLEAN(fx);
  }
};

QTEST_GUILESS_MAIN(TstApiMap)
#include "tst_api_map.moc"
