// features.*: every method of the feature extraction through the
// dispatcher, with its answers and events checked against what the API
// declares (apitest.h): the configuration the two steps share and its
// bands, the folders, loading and saving a config, a case's inputs, the
// checks before a run, a run here (the preprocessing of the synthetic
// station), the preview of an hour, and the output folder's files. Runs
// without a QGuiApplication: the API must not need one.
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QtTest>

#include "api/backend.h"
#include "api/featuresservice.h"
#include "apitest.h"
#include "study/store.h"

using namespace skg;

// The built-in station list (a resource of a static library).
static void initResources() { Q_INIT_RESOURCE(data); }

namespace {

QString str(const char *s) { return QString::fromUtf8(s); }

QStringList strings(const QJsonValue &v) {
  QStringList out;
  for (const QJsonValue &x : v.toArray())
    out << x.toString();
  return out;
}

bool jobEnded(ApiFixture &fx, double id, const QString &state = {}) {
  const auto ended =
      fx.waitEvent(str("job.finished"), 120000, [id](const QJsonObject &p) {
        return p["job"].toObject()["id"].toDouble() == id;
      });
  return ended &&
         (state.isEmpty() || ended->value("job")["state"].toString() == state);
}

} // namespace

class TstApiFeatures : public QObject {
  Q_OBJECT

private slots:
  void initTestCase() { initResources(); }

  void theConfigurationAndItsBands() {
    ApiFixture fx;
    API_CALL(start, fx, "features.state", {});
    QCOMPARE(start.value()["config"]["win_sec"].toInt(), 200);
    QVERIFY(start.value()["running"].isNull());

    // One configuration: what one step sets, the other reads.
    QJsonObject cfg = start.value()["config"].toObject();
    cfg.insert(QStringLiteral("win_sec"), 321);
    cfg.insert(QStringLiteral("chaos_tau"), 9);
    API_CALL(set, fx, "features.setConfig", {{"config", cfg}});
    QCOMPARE(set.value()["config"]["win_sec"].toInt(), 321);
    QVERIFY(fx.waitEvent(str("features.changed")));
    QCOMPARE(fx.backend->features().config().chaosTau, 9);
    API_FAILS(fx, "params.invalid", "features.setConfig", {});

    // The bands: one copying the single-band settings, edited, removed.
    API_CALL(added, fx, "features.addBand", {});
    const QJsonArray bands = added.value()["config"]["bands"].toArray();
    QCOMPARE(bands.size(), 1);
    QCOMPARE(bands[0]["win_sec"].toInt(), 321);
    API_CALL(named, fx, "features.setBand",
             {{"index", 0},
              {"band", QJsonObject{{"name", "low"}, {"freqmin", 0.2}}}});
    QCOMPARE(named.value()["config"]["bands"][0]["name"].toString(),
             QStringLiteral("low"));
    QCOMPARE(named.value()["config"]["bands"][0]["freqmin"].toDouble(), 0.2);
    QCOMPARE(named.value()["config"]["bands"][0]["win_sec"].toInt(), 321);
    API_FAILS(fx, "params.invalid", "features.setBand",
              {{"index", 5}, {"band", QJsonObject{}}});
    API_CALL(removed, fx, "features.removeBands", {{"indices", QJsonArray{0}}});
    QVERIFY(removed.value()["config"]["bands"].isUndefined() ||
            removed.value()["config"]["bands"].toArray().isEmpty());

    // The rules the editor shows.
    API_CALL(count, fx, "features.windowCount",
             {{"winSec", 200},
              {"stepSec", 50},
              {"from", "2020-01-01"},
              {"to", "2020-01-03"}});
    QCOMPARE(count.value()["perDay"].toInt(), (86400 - 200) / 50 + 1);
    QCOMPARE(count.value()["days"].toInt(), 2);
    API_CALL(unbounded, fx, "features.windowCount",
             {{"winSec", 200}, {"stepSec", 50}});
    QCOMPARE(unbounded.value()["days"].toInt(), 0);
    API_CALL(cols, fx, "features.columns", {});
    QVERIFY(strings(cols.value()["chaos"]).contains("SAMP_ENT"));
    QVERIFY(!strings(cols.value()["stats"]).isEmpty());
    API_CALL(chaosOnly, fx, "features.columns", {{"chaosOnly", true}});
    QVERIFY(strings(chaosOnly.value()["chaos"]).contains("SAMP_ENT"));

    // As a recipe: the settings, without what belongs to a station, a case
    // or the study.
    API_CALL(recipe, fx, "features.recipeSettings", {});
    const QJsonObject json =
        QJsonDocument::fromJson(
            recipe.value()["config_json"].toString().toUtf8())
            .object();
    QCOMPARE(json["win_sec"].toInt(), 321);
    QVERIFY(!json.contains("from"));
    API_CALL(none, fx, "features.recipeState", {});
    QVERIFY(none.value()["recipeId"].toString().isEmpty());
    QVERIFY(none.value()["cell"].isNull());
    API_CLEAN(fx);
  }

  void configFilesAndFolders() {
    ApiFixture fx;
    API_FAILS(fx, "features.noPath", "features.saveConfig", {});
    const QString path = fx.tmp.filePath(QStringLiteral("config.json"));
    QJsonObject cfg =
        fx.call(str("features.state")).value()["config"].toObject();
    cfg.insert(QStringLiteral("step_sec"), 25);
    API_CALL(set, fx, "features.setConfig", {{"config", cfg}});
    API_CALL(saved, fx, "features.saveConfig", {{"path", path}});
    QCOMPARE(saved.value()["path"].toString(), path);
    QVERIFY(QFileInfo::exists(path));
    // Saved again where it was.
    API_CALL(again, fx, "features.saveConfig", {});
    QCOMPARE(again.value()["path"].toString(), path);

    cfg.insert(QStringLiteral("step_sec"), 99);
    API_CALL(changed, fx, "features.setConfig", {{"config", cfg}});
    API_CALL(loaded, fx, "features.loadConfig", {{"path", path}});
    QCOMPARE(loaded.value()["config"]["step_sec"].toInt(), 25);
    QCOMPARE(loaded.value()["configPath"].toString(), path);
    API_FAILS(fx, "features.unreadable", "features.loadConfig",
              {{"path", fx.tmp.filePath("none.json")}});
    const QString junk = fx.tmp.filePath(QStringLiteral("junk.json"));
    {
      QFile f(junk);
      QVERIFY(f.open(QIODevice::WriteOnly));
      f.write("[1, 2]");
    }
    API_FAILS(fx, "features.notObject", "features.loadConfig",
              {{"path", junk}});

    // The folders: an output folder is made up when there is none.
    const QString data = str(SKG_TEST_DATA "/fx/enz");
    API_CALL(paths, fx, "features.setPaths",
             {{"dataDir", data}, {"bandFilter", "low, high"}});
    QCOMPARE(paths.value()["dataDir"].toString(), data);
    QCOMPARE(paths.value()["outDir"].toString(),
             QDir(data).filePath("results"));
    QCOMPARE(paths.value()["bandFilter"].toString(),
             QStringLiteral("low, high"));
    API_CALL(out, fx, "features.setPaths",
             {{"outDir", fx.tmp.filePath("out")},
              {"calibrationFile", fx.tmp.filePath("x_calibration.json")},
              {"reuseCalibration", true},
              {"bandFilter", ""}});
    QCOMPARE(out.value()["reuseCalibration"].toBool(), true);
    QVERIFY(fx.waitEvent(str("features.resultsChanged")));
    API_FAILS(fx, "params.invalid", "features.setPaths", {{"dataDir", 3}});
    API_CLEAN(fx);
  }

  void checksAndARunHere() {
    ApiFixture fx;
    API_FAILS(fx, "features.noDataDir", "features.dryRun", {});
    API_FAILS(fx, "features.noDataDir", "features.run", {});
    const QString out = fx.tmp.filePath(QStringLiteral("out"));
    API_CALL(paths, fx, "features.setPaths",
             {{"dataDir", str(SKG_TEST_DATA "/fx/enz")}, {"outDir", out}});
    QJsonObject cfg =
        fx.call(str("features.state")).value()["config"].toObject();
    cfg.insert(QStringLiteral("station"), QStringLiteral("SYN1"));
    API_CALL(set, fx, "features.setConfig", {{"config", cfg}});

    API_CALL(dry, fx, "features.dryRun", {});
    QVERIFY2(strings(dry.value()).join('\n').contains("Dry run: 1 run"),
             qPrintable(strings(dry.value()).join('\n')));
    // A full run needs a catalogue or a calibration to reuse.
    API_FAILS(fx, "features.noCalibration", "features.run", {});
    // Settings that cannot run say why, all of them.
    QJsonObject wrong = cfg;
    wrong.insert(QStringLiteral("freqmax"), 100.0);
    API_CALL(bad, fx, "features.setConfig", {{"config", wrong}});
    {
      const api::Result r = fx.call(str("features.run"), {});
      QVERIFY(!r.ok());
      QCOMPARE(r.error().code, QStringLiteral("features.invalid"));
      QVERIFY(!r.error().details["problems"].toArray().isEmpty());
    }
    API_CALL(good, fx, "features.setConfig", {{"config", cfg}});

    // The preprocessing only: a job, and its stream in the output folder.
    API_CALL(ran, fx, "features.run", {{"preprocessOnly", true}});
    QVERIFY(ran.value()["warnings"].isArray());
    QVERIFY(fx.waitEvent(str("features.runChanged")));
    QVERIFY(jobEnded(fx, ran.value()["jobId"].toDouble(), str("done")));
    QVERIFY(fx.waitEvent(str("features.resultsChanged")));
    API_CALL(stopped, fx, "features.stop", {});
    QCOMPARE(stopped.value()["stopped"].toBool(), false);
    API_CALL(files, fx, "features.results", {});
    QCOMPARE(files.value()["dir"].toString(), out);
    QString stream, side;
    for (const QJsonValue &f : files.value()["files"].toArray()) {
      if (f["name"].toString().endsWith(".f32"))
        stream = f["path"].toString();
      if (f["name"].toString().endsWith(".f32.json"))
        side = f["path"].toString();
    }
    QVERIFY(!stream.isEmpty() && !side.isEmpty());
    API_CALL(shown, fx, "features.readResult", {{"path", stream}});
    QCOMPARE(shown.value()["kind"].toString(), QStringLiteral("text"));
    QVERIFY(shown.value()["text"].toString().contains("Hz"));
    API_CALL(raw, fx, "features.readResult", {{"path", side}});
    QVERIFY(!raw.value()["text"].toString().isEmpty());
    API_CALL(missing, fx, "features.readResult",
             {{"path", fx.tmp.filePath("none_features.npy")}, {"maxRows", 5}});
    QVERIFY(missing.value()["text"].toString().startsWith("Cannot preview"));
    API_CALL(elsewhere, fx, "features.results",
             {{"dir", fx.tmp.filePath("nowhere")}});
    QVERIFY(elsewhere.value()["files"].toArray().isEmpty());
    API_CLEAN(fx);
  }

  void aPreviewOfAnHour() {
    ApiFixture fx;
    // Nothing to read: said so at once.
    API_FAILS(fx, "features.previewNothing", "features.preview", {});
    API_CALL(paths, fx, "features.setPaths",
             {{"dataDir", str(SKG_TEST_DATA "/fx/enz")},
              {"outDir", fx.tmp.filePath("out")}});
    const api::Result r = fx.call(str("features.preview"), {}, 120000);
    QVERIFY2(r.ok(), qPrintable(apiErrorText(r)));
    QCOMPARE(r.value()["fs"].toDouble(), 5.0);
    QVERIFY(!r.value()["z"].toArray().isEmpty());
    QCOMPARE(r.value()["e"].toArray().size(), r.value()["z"].toArray().size());
    API_CALL(stop, fx, "features.stopPreview", {});
    API_CLEAN(fx);
  }

  void aCaseOfTheStudy() {
    ApiFixture fx;
    API_FAILS(fx, "study.notOpen", "features.applyCase", {{"caseId", "a"}});
    const QString dir = fx.tmp.filePath(QStringLiteral("study"));
    API_CALL(made, fx, "study.create", {{"dir", dir}, {"name", "Features"}});
    QVERIFY(fx.backend->store()->update([](study::Study &s) {
      study::Case c;
      c.id = QStringLiteral("a");
      c.name = QStringLiteral("Case A");
      c.time = QDateTime::fromString(QStringLiteral("2020-01-24T17:55:00Z"),
                                     Qt::ISODate);
      c.lat = 38.4;
      c.lon = 39.1;
      c.spanDays = 30;
      study::StationRef st;
      st.code = QStringLiteral("SYN1");
      st.lat = 38.0;
      st.lon = 39.0;
      c.stations << st;
      s.cases << c;
    }));
    API_FAILS(fx, "notFound", "features.applyCase", {{"caseId", "nowhere"}});
    API_FAILS(fx, "params.invalid", "features.applyCase", {});
    API_CALL(held, fx, "features.applyCase",
             {{"caseId", "a"}, {"station", "SYN1"}});
    const QJsonObject cfg = held.value()["config"].toObject();
    QCOMPARE(cfg["station"].toString(), QStringLiteral("SYN1"));
    QCOMPARE(cfg["to"].toString(), QStringLiteral("2020-01-24T17:55:00Z"));
    QCOMPARE(cfg["chaos_calibration"]["station_lat"].toDouble(), 38.0);
    // No features recipe yet; the cell is not asked about then.
    API_CALL(state, fx, "features.recipeState",
             {{"caseId", "a"}, {"station", "SYN1"}});
    QVERIFY(state.value()["recipeId"].toString().isEmpty());
    QCOMPARE(state.value()["toRun"].toInt(), 0);
    API_CLEAN(fx);
  }
};

QTEST_GUILESS_MAIN(TstApiFeatures)
#include "tst_api_features.moc"
