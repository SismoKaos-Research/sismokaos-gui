// indicators.*: the settings (remembered), what other steps hand on, the
// study's catalogue and a case's zone, the recipe form; describe, estimate,
// calibrate and run as jobs; a run folder's table and figures; the study's
// recipes, their cells and the active case's finished run. Every method
// through the dispatcher, its answers and events checked.
#include <QFile>
#include <QtTest>

#include "api/backend.h"
#include "api/dispatcher.h"
#include "api/indicatorsservice.h"
#include "apitest.h"
#include "study/runs.h"
#include "study/store.h"

using namespace skg;

static void initResources() { Q_INIT_RESOURCE(data); }

namespace {

const QString kSynthetic =
    QStringLiteral(SKG_TEST_DATA "/cbi/synthetic_catalog.csv");

std::optional<QJsonObject> jobEnd(ApiFixture &fx, double id,
                                  int timeoutMs = 120000) {
  return fx.waitEvent(
      QStringLiteral("job.finished"), timeoutMs,
      [id](const QJsonObject &e) { return at(e, "job.id").toDouble() == id; });
}

// A study with the synthetic catalogue, one case (a circle) and, with
// `recipe`, an indicators recipe.
bool makeStudy(ApiFixture &fx, bool recipe) {
  const QString dir = fx.tmp.filePath(QStringLiteral("study"));
  const api::Result r = fx.call(
      QStringLiteral("study.create"),
      {{QStringLiteral("dir"), dir}, {QStringLiteral("name"), "Indicators"}});
  if (!r.ok() || !QFile::copy(kSynthetic, QDir(dir).filePath("catalog.csv")))
    return false;
  return fx.backend->store()->update([recipe](study::Study &s) {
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
    if (recipe) {
      study::Recipe r = study::defaultRecipe(study::kToolIndicators);
      r.id = s.freeRecipeId(r.name);
      s.recipes << r;
    }
  });
}

} // namespace

class TstApiIndicators : public QObject {
  Q_OBJECT

private slots:
  void initTestCase() { initResources(); }

  void settingsAndWhatIsHandedOn() {
    ApiFixture fx;
    API_CALL(s0, fx, "indicators.settings", {});
    QCOMPARE(s0.value()["zone"].toString(), QStringLiteral("eafz"));
    QCOMPARE(s0.value()["window"].toInt(), 12);
    QCOMPARE(s0.value()["windowUnit"].toString(), QStringLiteral("months"));
    API_CALL(rec, fx, "indicators.recipeSettings", {});
    QCOMPARE(at(rec.value().toObject(), "settings.window_months").toInt(), 12);
    API_CALL(s1, fx, "indicators.setSettings",
             {{"settings", QJsonObject{{"mc", 2.0}, {"windowUnit", "weeks"}}}});
    QCOMPARE(s1.value()["mc"].toDouble(), 2.0);
    QCOMPARE(fx.settings->value("indicators/mc").toDouble(), 2.0);
    QVERIFY(fx.waitEvent("indicators.settingsChanged"));
    API_FAILS(fx, "indicators.notMonths", "indicators.recipeSettings", {});
    API_FAILS(fx, "params.invalid", "indicators.setSettings",
              {{"settings", QJsonObject{{"zone", "square"}}}});
    API_FAILS(fx, "params.invalid", "indicators.setSettings",
              {{"settings", QJsonObject{{"stepUnit", "fortnights"}}}});
    API_FAILS(fx, "params.invalid", "indicators.setSettings",
              {{"settings", QJsonObject{{"start", "someday"}}}});
    API_FAILS(fx, "params.invalid", "indicators.setSettings", {});

    // The Map page's area.
    API_CALL(
        t1, fx, "indicators.take",
        {{"input", QJsonObject{{"area", QJsonArray{39.1, 36.8, 36.2, 40.1}}}}});
    QCOMPARE(t1.value()["zone"].toString(), QStringLiteral("rect"));
    QCOMPARE(t1.value()["latMin"].toDouble(), 36.8);
    QCOMPARE(t1.value()["latMax"].toDouble(), 39.1);
    // The Catalog step's choice.
    API_CALL(t2, fx, "indicators.take",
             {{"input", QJsonObject{{"catalog", kSynthetic},
                                    {"zone", "circle"},
                                    {"lat", 37.25},
                                    {"radiusKm", 123.0},
                                    {"start", "2015-01-01"},
                                    {"strands", QJsonArray{"main", "north"}},
                                    {"decluster", true}}}});
    QCOMPARE(t2.value()["zone"].toString(), QStringLiteral("circle"));
    QCOMPARE(t2.value()["catalog"].toString(), kSynthetic);
    QCOMPARE(t2.value()["useStart"].toBool(), true);
    QCOMPARE(t2.value()["start"].toString(), QStringLiteral("2015-01-01"));
    QCOMPARE(t2.value()["strands"].toString(), QStringLiteral("main, north"));
    QCOMPARE(t2.value()["decluster"].toBool(), true);
    // A region's own catalogue, read instead of the setting.
    API_CALL(t3, fx, "indicators.take",
             {{"input", QJsonObject{{"regionCatalog", "/r/som_region_3.csv"},
                                    {"regionName", "SOM, region 3"}}}});
    QCOMPARE(t3.value()["zone"].toString(), QStringLiteral("none"));
    API_CALL(st1, fx, "indicators.state", {});
    QCOMPARE(st1.value()["regionName"].toString(),
             QStringLiteral("SOM, region 3"));
    API_CALL(cr, fx, "indicators.clearRegion", {});
    API_CALL(st2, fx, "indicators.state", {});
    QVERIFY(st2.value()["regionCatalog"].toString().isEmpty());
    API_FAILS(fx, "params.invalid", "indicators.take", {});

    // The study's catalogue and the case's zone.
    API_FAILS(fx, "study.notOpen", "indicators.followCase", {{"caseId", "a"}});
    QVERIFY(makeStudy(fx, false));
    API_FAILS(fx, "notFound", "indicators.followCase", {{"caseId", "zz"}});
    API_FAILS(fx, "params.invalid", "indicators.followCase", {});
    API_CALL(fc, fx, "indicators.followCase", {{"caseId", "a"}});
    QCOMPARE(fc.value()["zone"].toString(), QStringLiteral("circle"));
    QCOMPARE(fc.value()["lat"].toDouble(), 38.1);
    QCOMPARE(fc.value()["radiusKm"].toDouble(), 80.0);
    QCOMPARE(fc.value()["catalog"].toString(),
             fx.backend->store()->study().catalogPath());
    API_CALL(st3, fx, "indicators.state", {});
    QCOMPARE(st3.value()["catalogHeld"].toBool(), true);
    // Not the user's own: not remembered (the last taken stays).
    QCOMPARE(fx.settings->value("indicators/radiusKm").toDouble(), 123.0);
    API_CLEAN(fx);
  }

  void jobsAndResults() {
    ApiFixture fx;
    // Nothing to read yet.
    API_CALL(
        s0, fx, "indicators.setSettings",
        {{"settings", QJsonObject{{"catalog", fx.tmp.filePath("no.csv")}}}});
    API_FAILS(fx, "indicators.invalid", "indicators.describe", {});
    API_FAILS(fx, "indicators.invalid", "indicators.estimateMc", {});
    API_FAILS(fx, "indicators.invalid", "indicators.run", {});
    QVERIFY(fx.waitEvent("indicators.said", 1000, [](const QJsonObject &e) {
      return e["warning"].toBool();
    }));
    API_CALL(r0, fx, "indicators.result", {});
    QVERIFY(r0.value()["result"].isNull());

    const QString out = fx.tmp.filePath("out");
    API_CALL(s1, fx, "indicators.setSettings",
             {{"settings", QJsonObject{{"catalog", kSynthetic},
                                       {"zone", "none"},
                                       {"window", 6},
                                       {"windowUnit", "months"},
                                       {"step", 1},
                                       {"stepUnit", "months"},
                                       {"ma", "3"},
                                       {"outRoot", out},
                                       {"dpi", 40},
                                       {"mc", 0.5}}}});

    // Describe: its lines come with indicators.said.
    qsizetype from = fx.events.size();
    API_CALL(d, fx, "indicators.describe", {});
    QVERIFY(jobEnd(fx, d.value()["jobId"].toDouble()));
    const auto said = fx.waitEvent(
        "indicators.said", 5000,
        [](const QJsonObject &e) { return !e["lines"].toArray().isEmpty(); },
        from);
    QVERIFY(said);
    QVERIFY(!(*said)["warning"].toBool());

    // Estimate Mc: the setting follows.
    from = fx.events.size();
    API_CALL(m, fx, "indicators.estimateMc", {});
    const auto mEnd = jobEnd(fx, m.value()["jobId"].toDouble());
    QVERIFY(mEnd);
    QCOMPARE(at(*mEnd, "job.state").toString(), QStringLiteral("done"));
    QVERIFY(fx.waitEvent("indicators.settingsChanged", 5000, {}, from));
    API_CALL(s2, fx, "indicators.settings", {});
    QVERIFY(s2.value()["mc"].toDouble() != 0.5);
    API_CALL(s3, fx, "indicators.setSettings",
             {{"settings", QJsonObject{{"mc", 1.3}}}});

    // The run: a job, then its folder shown.
    API_CALL(run, fx, "indicators.run", {});
    const double job = run.value()["jobId"].toDouble();
    QVERIFY(job > 0);
    API_FAILS(fx, "indicators.busy", "indicators.run", {});
    API_FAILS(fx, "indicators.busy", "indicators.fitConversion",
              {{"national", kSynthetic}, {"out", fx.tmp.filePath("c.json")}});
    API_CALL(st1, fx, "indicators.state", {});
    QCOMPARE(st1.value()["running"].toBool(), true);
    QCOMPARE(st1.value()["jobId"].toDouble(), job);
    const auto end = jobEnd(fx, job);
    QVERIFY(end);
    QCOMPARE(at(*end, "job.state").toString(), QStringLiteral("done"));
    QVERIFY(fx.waitEvent("indicators.changed", 5000, [](const QJsonObject &e) {
      return at(e, "state.hasResult").toBool() &&
             !at(e, "state.running").toBool();
    }));
    QVERIFY(fx.waitEvent("indicators.shown"));
    API_CALL(resw, fx, "indicators.result", {});
    const QJsonObject res = resw.value()["result"].toObject();
    const QString dir = res["dir"].toString();
    QVERIFY(dir.startsWith(out));
    const int rows = res["rows"].toInt();
    QVERIFY(rows > 0);
    QVERIFY(!res["figures"].toArray().isEmpty());
    API_CALL(tab, fx, "indicators.table", {});
    QCOMPARE(tab.value()["start"].toArray().size(), rows);
    const QJsonArray columns = tab.value()["columns"].toArray();
    QVERIFY(columns.contains("b_value"));
    QCOMPARE(tab.value()["values"].toArray().size(), columns.size());
    QCOMPARE(tab.value()["values"].toArray()[0].toArray().size(), rows);
    API_CALL(keys, fx, "indicators.keys", {});
    QCOMPARE(keys.value().toArray().size(), 8);
    QCOMPARE(keys.value().toArray()[0].toString(), QStringLiteral("b_value"));
    API_CALL(b, fx, "indicators.figuresOf", {{"indicator", 0}});
    QVERIFY(!b.value().toArray().isEmpty());
    for (const QJsonValue &f : b.value().toArray())
      QVERIFY(f.toObject()["key"].toString().startsWith("b_value"));
    API_FAILS(fx, "params.invalid", "indicators.figuresOf", {});
    API_CALL(stop, fx, "indicators.stop", {});

    // Shown by hand, or nothing.
    API_CALL(c, fx, "indicators.clear", {});
    API_CALL(r1, fx, "indicators.result", {});
    QVERIFY(r1.value()["result"].isNull());
    API_CALL(o, fx, "indicators.open", {{"dir", dir}});
    QCOMPARE(o.value()["rows"].toInt(), rows);
    API_FAILS(fx, "params.invalid", "indicators.open",
              {{"dir", fx.tmp.filePath("nowhere")}});

    // A calibration: a job, the settings use its file when it is written.
    const QString conv = fx.tmp.filePath("conversion.json");
    API_CALL(fit, fx, "indicators.fitConversion",
             {{"national", kSynthetic}, {"out", conv}});
    const auto fEnd = jobEnd(fx, fit.value()["jobId"].toDouble());
    QVERIFY(fEnd);
    QTRY_VERIFY(!fx.backend->indicators().running());
    API_CALL(s4, fx, "indicators.settings", {});
    if (at(*fEnd, "job.state").toString() == QLatin1String("done")) {
      QCOMPARE(s4.value()["conversion"].toString(), conv);
      QVERIFY(s4.value()["homogenize"].toBool());
    } else {
      QVERIFY(s4.value()["conversion"].toString() != conv);
    }
    API_FAILS(fx, "params.invalid", "indicators.fitConversion", {});
    API_CLEAN(fx);
  }

  void theStudysRecipeAndTheCasesRun() {
    ApiFixture fx;
    API_CALL(none, fx, "indicators.recipes", {});
    QVERIFY(none.value().toArray().isEmpty());
    QVERIFY(makeStudy(fx, true));
    API_CALL(recipes, fx, "indicators.recipes", {});
    QCOMPARE(recipes.value().toArray().size(), 1);
    const QString recipe =
        recipes.value().toArray()[0].toObject()["id"].toString();
    API_CALL(s1, fx, "indicators.status",
             {{"recipeId", recipe}, {"caseId", "a"}});
    QCOMPARE(s1.value()["done"].toInt(), 0);
    QCOMPARE(s1.value()["all"].toInt(), 1);
    QCOMPARE(s1.value()["caseState"].toString(), QStringLiteral("missing"));
    API_CALL(s2, fx, "indicators.status",
             {{"recipeId", "nope"}, {"count", false}});
    QVERIFY(s2.value()["recipe"].isNull());
    API_FAILS(fx, "params.invalid", "indicators.status", {});
    API_CALL(c0, fx, "indicators.showCaseRun",
             {{"recipeId", recipe}, {"caseId", "a"}});
    QVERIFY(c0.value()["dir"].toString().isEmpty());

    // The case's run, made by the Runs page.
    const study::Study &s = fx.backend->store()->study();
    QVERIFY(study::runCell(s, s.cases[0], QString(), s.recipes[0],
                           QStringLiteral("test"), {}));
    API_CALL(s3, fx, "indicators.status",
             {{"recipeId", recipe}, {"caseId", "a"}});
    QCOMPARE(s3.value()["done"].toInt(), 1);
    QCOMPARE(s3.value()["caseState"].toString(), QStringLiteral("done"));
    API_CALL(c1, fx, "indicators.showCaseRun",
             {{"recipeId", recipe}, {"caseId", "a"}});
    QVERIFY(c1.value()["dir"].toString().startsWith(
        study::runDir(s, s.cases[0], QString(), s.recipes[0])));
    // A folder opened by hand stays.
    API_CALL(o, fx, "indicators.open", {{"dir", fx.tmp.path()}});
    API_CALL(c2, fx, "indicators.showCaseRun",
             {{"recipeId", recipe}, {"caseId", "a"}});
    QCOMPARE(c2.value()["dir"].toString(), fx.tmp.path());
    API_FAILS(fx, "params.invalid", "indicators.showCaseRun", {});
    API_CLEAN(fx);
  }
};

QTEST_MAIN(TstApiIndicators)
#include "tst_api_indicators.moc"
