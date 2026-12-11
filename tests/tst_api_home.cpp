// The home service through the dispatcher: the summary of the open study,
// the next step and what it asks of the Data page, the first steps of a new
// user, and the event that says the summary has news. Every answer and event
// is checked against its declared shape (apitest.h).
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QTimeZone>
#include <QtTest>

#include "api/backend.h"
#include "api/homeservice.h"
#include "apitest.h"
#include "study/runs.h"
#include "study/store.h"

using namespace skg;

namespace {

QString str(const char *s) { return QString::fromUtf8(s); }

study::Case sampleCase() {
  study::Case c;
  c.id = str("case-a");
  c.name = str("Şırnak 2020");
  c.time = QDateTime(QDate(2020, 1, 24), QTime(17, 55, 14), QTimeZone::UTC);
  c.lat = 38.3593;
  c.lon = 39.0630;
  c.depthKm = 8.06;
  c.magnitude = 6.75;
  c.spanDays = 270;
  c.zone.radiusKm = 112.5;
  return c;
}

} // namespace

class TstApiHome : public QObject {
  Q_OBJECT
private slots:
  void nextStepIsTheFirstThingMissing();
  void summaryWithoutAStudy();
  void summaryCountsTheStudy();
};

// The rule of the next step, on summaries made by hand.
void TstApiHome::nextStepIsTheFirstThingMissing() {
  using api::HomeNext;
  using api::HomeService;
  api::HomeSummary s;
  QCOMPARE(HomeService::nextStep(s), HomeNext::OpenStudy);
  s.open = true;
  QCOMPARE(HomeService::nextStep(s), HomeNext::AddCases);
  s.cases = 2;
  s.stationRows = 3;
  s.rowsWithData = 2;
  s.caseMissingData = str("elbistan");
  s.stationsMissingData = {str("4631")};
  QCOMPARE(HomeService::nextStep(s), HomeNext::GetData);
  s.caseMissingData.clear();
  s.stationsMissingData.clear();
  s.rowsWithData = 3;
  // No recipe yet, or cells to run.
  QCOMPARE(HomeService::nextStep(s), HomeNext::Run);
  s.recipes = 1;
  s.cellsTotal = 4;
  s.cellsDone = 3;
  s.cellsStale = 1;
  QCOMPARE(HomeService::nextStep(s), HomeNext::Run);
  s.cellsStale = 0;
  s.cellsFailed = 1;
  QCOMPARE(HomeService::nextStep(s), HomeNext::Run);
  s.cellsFailed = 0;
  s.cellsMissing = 1;
  QCOMPARE(HomeService::nextStep(s), HomeNext::Run);
  // Everything run (cells that wait for an input are the Runs page's to
  // explain): the comparison.
  s.cellsMissing = 0;
  s.cellsBlocked = 1;
  QCOMPARE(HomeService::nextStep(s), HomeNext::Compare);
  QCOMPARE(HomeService::nextName(HomeNext::Compare), str("compare"));
}

void TstApiHome::summaryWithoutAStudy() {
  ApiFixture fx;
  API_CALL(r, fx, "home.summary", {});
  const QJsonObject o = r.value().toObject();
  QCOMPARE(o["open"].toBool(), false);
  QCOMPARE(o["next"].toString(), str("openStudy"));
  QVERIFY(o["nextText"].toString().contains(str("No study is open")));
  QVERIFY(o["dataRequest"].isNull());
  QVERIFY(o["showFirstSteps"].toBool());
  // The first steps, dismissed for good.
  const qsizetype before = fx.events.size();
  API_CALL(dismissed, fx, "home.dismissFirstSteps", {});
  QVERIFY(fx.waitEvent(str("home.changed"), 5000, {}, before));
  API_CALL(after, fx, "home.summary", {});
  QCOMPARE(after.value()["showFirstSteps"].toBool(), false);
  API_CLEAN(fx);
}

void TstApiHome::summaryCountsTheStudy() {
  ApiFixture fx;
  const QString dir = fx.tmp.filePath(str("study"));
  API_CALL(created, fx, "study.create", {{"dir", dir}, {"name", "Mine"}});
  API_CALL(empty, fx, "home.summary", {});
  QCOMPARE(empty.value()["next"].toString(), str("addCases"));
  QCOMPARE(empty.value()["showFirstSteps"].toBool(), false);

  // An earthquake without stations and a reference date whose station has
  // no waveforms.
  study::StudyStore *store = fx.backend->store();
  qsizetype before = fx.events.size();
  QVERIFY(store->update([](study::Study &st) {
    st.cases << sampleCase();
    study::Case quiet = study::referenceCase(
        str("Quiet"), QDateTime(QDate(2021, 6, 1), QTime(0, 0), QTimeZone::UTC),
        38.3, 39.0);
    quiet.id = str("quiet");
    study::StationRef elzg;
    elzg.code = str("ELZG");
    elzg.lat = 38.6;
    elzg.lon = 39.2;
    quiet.stations << elzg;
    st.cases << quiet;
  }));
  QVERIFY(fx.waitEvent(str("home.changed"), 5000, {}, before));
  API_CALL(r, fx, "home.summary", {});
  QJsonObject o = r.value().toObject();
  QCOMPARE(o["open"].toBool(), true);
  QCOMPARE(o["name"].toString(), str("Mine"));
  QCOMPARE(o["cases"].toInt(), 2);
  QCOMPARE(o["earthquakes"].toInt(), 1);
  QCOMPARE(o["references"].toInt(), 1);
  QCOMPARE(o["stationRows"].toInt(), 1);
  QCOMPARE(o["rowsWithData"].toInt(), 0);
  QCOMPARE(o["caseMissingData"].toString(), str("quiet"));
  QCOMPARE(o["caseMissingDataName"].toString(), str("Quiet"));
  QCOMPARE(api::stringsFromJson(o["stationsMissingData"]),
           QStringList{str("ELZG")});
  QCOMPARE(o["next"].toString(), str("getData"));
  QVERIFY2(o["nextText"].toString().contains(str("Quiet")) &&
               o["nextText"].toString().contains(str("ELZG")),
           qPrintable(o["nextText"].toString()));
  // What the Data page is asked for: the missing stations over the span.
  const QJsonObject request = o["dataRequest"].toObject();
  QCOMPARE(api::stringsFromJson(request["stations"]), QStringList{str("ELZG")});
  QCOMPARE(request["case"].toString(), str("Quiet"));
  QCOMPARE(request["end"].toString(), str("2021-06-01T00:00:00Z"));
  QCOMPARE(request["requests"].toArray().size(), 1);

  // A station with a folder of its own, with a file in it, has data.
  const QString own = fx.tmp.filePath(str("own/ELZG"));
  QVERIFY(QDir().mkpath(own));
  QFile file(QDir(own).filePath(str("ELZG.mseed")));
  QVERIFY(file.open(QIODevice::WriteOnly));
  file.write(QByteArray(512, '\0'));
  file.close();
  QVERIFY(store->update(
      [&own](study::Study &st) { st.cases[1].stations[0].dataDir = own; }));
  API_CALL(withData, fx, "home.summary", {});
  o = withData.value().toObject();
  QCOMPARE(o["rowsWithData"].toInt(), 1);
  QVERIFY(o["caseMissingData"].toString().isEmpty());
  QCOMPARE(o["next"].toString(), str("run")); // no recipe yet
  QVERIFY(o["dataRequest"].isNull());

  // A recipe per case and one per station: one cell per case, one per
  // ticked station (a case without stations waits for one).
  before = fx.events.size();
  QVERIFY(store->update([](study::Study &st) {
    st.recipes << study::defaultRecipe(study::kToolIndicators)
               << study::defaultRecipe(study::kToolFeatures);
    st.recipes[0].id = str("ind");
    st.recipes[1].id = str("fx");
  }));
  QVERIFY(fx.waitEvent(str("home.changed"), 5000, {}, before));
  API_CALL(cells, fx, "home.summary", {});
  o = cells.value().toObject();
  QCOMPARE(o["recipes"].toInt(), 2);
  const QJsonObject tools = o["tools"].toObject();
  QCOMPARE(tools[study::kToolIndicators].toObject()["total"].toInt(), 2);
  QCOMPARE(tools[study::kToolFeatures].toObject()["total"].toInt(), 2);
  QCOMPARE(o["cellsTotal"].toInt(), 4);
  QCOMPARE(o["cellsDone"].toInt(), 0);
  QCOMPARE(o["cellsMissing"].toInt() + o["cellsStale"].toInt() +
               o["cellsFailed"].toInt() + o["cellsBlocked"].toInt(),
           4);
  // The cells wait for inputs here (a catalog, waveforms): they are the
  // Runs page's to explain, and nothing is left to run.
  QCOMPARE(o["cellsBlocked"].toInt(), 4);
  QCOMPARE(o["next"].toString(), str("compare"));

  // Closed: nothing to count, and the first steps stay dismissed only when
  // they were.
  API_CALL(closed, fx, "study.close", {});
  API_CALL(none, fx, "home.summary", {});
  QCOMPARE(none.value()["open"].toBool(), false);
  QCOMPARE(none.value()["cases"].toInt(), 0);
  API_CLEAN(fx);
}

QTEST_GUILESS_MAIN(TstApiHome)
#include "tst_api_home.moc"
