// The classification service through the dispatcher: the settings and their
// TOML, the models and grids, a hand-made project with its dataset, split
// and run (a job), the experiments it leaves, the study's inputs and its
// classification cell. Every answer and event is checked against its
// declared shape (apitest.h).
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QTimeZone>
#include <QtTest>

#include <cmath>

#include "api/backend.h"
#include "api/classificationservice.h"
#include "api/jobsservice.h"
#include "apitest.h"
#include "jobs/job.h"
#include "jobs/jobmodel.h"
#include "sfc/dataset.h"
#include "sfc/settings.h"
#include "study/runs.h"
#include "study/store.h"

using namespace skg;

namespace {

QString s(const char *t) { return QString::fromUtf8(t); }

// Three labels of ten days each, thirty windows a day, in three clusters
// (as tst_sfc_run's), written as sfc's labelled table.
bool writeBlobs(const QString &path, const sfc::Settings &st) {
  sfc::Dataset d;
  d.featureNames = {"a", "b", "c"};
  sfc::Rng rng(5);
  auto gauss = [&] {
    const double u = std::max(1e-12, rng.uniform()), v = rng.uniform();
    return std::sqrt(-2 * std::log(u)) * std::cos(2 * M_PI * v);
  };
  const double centers[3][3] = {{0, 0, 0}, {3, 0, 1}, {0, 3, -1}};
  const int days = 30;
  for (int day = 0; day < days; ++day) {
    const int daysToEq = days - day;
    const int label = daysToEq <= 10 ? 0 : daysToEq <= 20 ? 1 : 2;
    for (int w = 0; w < 30; ++w) {
      for (int f = 0; f < 3; ++f)
        d.X.push_back(centers[label][f] + gauss());
      d.label.push_back(label);
      d.cls.push_back(label);
      d.date.push_back(st.eqDate.addDays(-daysToEq));
      d.daysToEq.push_back(daysToEq);
      d.windowStart.push_back(QString());
    }
  }
  QDir().mkpath(QFileInfo(path).absolutePath());
  return sfc::saveSfcCsv(path, d, st);
}

// A quick project: three classes of ten days, two small models.
QJsonObject quickSettings() {
  return {{"station", "syn"},
          {"eventName", "test_event"},
          {"eventTime", "2020-02-15T12:00:00Z"},
          {"classTable", QJsonArray{QJsonObject{{"label", 0},
                                                {"firstDay", 1},
                                                {"lastDay", 10},
                                                {"step", 1},
                                                {"days", 10}},
                                    QJsonObject{{"label", 1},
                                                {"firstDay", 11},
                                                {"lastDay", 20},
                                                {"step", 1},
                                                {"days", 10}},
                                    QJsonObject{{"label", 2},
                                                {"firstDay", 21},
                                                {"lastDay", 30},
                                                {"step", 1},
                                                {"days", 10}}}},
          {"labelMerge", QJsonValue()},
          {"featureColumns", QJsonArray{"a", "b", "c"}},
          {"models", QJsonArray{"logistic"}},
          {"cvFolds", QJsonValue()},
          {"scaler", "standard"},
          {"runName", "quick"}};
}

} // namespace

class TstApiClassification : public QObject {
  Q_OBJECT

private slots:
  // The settings, their TOML, the steps of a run, the models and grids.
  void settings() {
    ApiFixture fx;
    {
      API_CALL(r, fx, "classification.state", {});
      QCOMPARE(r.value()["allSteps"].toArray().size(),
               r.value()["steps"].toArray().size());
      QCOMPARE(r.value()["usingStudy"].toBool(), false);
      QVERIFY(r.value()["runJob"].isNull());
    }
    {
      API_CALL(r, fx, "classification.settings", {});
      QCOMPARE(r.value()["classTable"].toArray().size(), 4);
      QVERIFY(r.value()["labelMerge"].isNull());
    }
    // A patch is laid over the settings; the rest stays.
    qsizetype from = fx.events.size();
    {
      API_CALL(r, fx, "classification.setSettings",
               {{"settings",
                 QJsonObject{{"selectBy", "accuracy"},
                             {"labelMerge", QJsonArray{0, 1, 1, 2}},
                             {"models", QJsonArray{"xgboost", "logistic"}}}}});
      QCOMPARE(r.value()["selectBy"].toString(), s("accuracy"));
      QCOMPARE(r.value()["models"].toArray(),
               (QJsonArray{"logistic", "xgboost"})); // sfc's order
      QCOMPARE(r.value()["labelMerge"].toArray().size(), 4);
      QCOMPARE(r.value()["scaler"].toString(), s("robust"));
    }
    QVERIFY(fx.waitEvent(s("classification.settingsChanged"), 1000, {}, from));
    QVERIFY(fx.waitEvent(s("classification.datasetChanged"), 1000, {}, from));
    // A merge that does not cover the labels is refused, and so is a field
    // of the wrong kind.
    API_FAILS(
        fx, "classification.invalidSettings", "classification.setSettings",
        {{"settings",
          QJsonObject{{"classTable", QJsonArray{QJsonObject{{"label", 7},
                                                            {"firstDay", 1},
                                                            {"lastDay", 9},
                                                            {"days", 9}}}}}}});
    API_FAILS(fx, "params.invalid", "classification.setSettings",
              {{"settings", QJsonObject{{"trainShare", "half"}}}});
    API_FAILS(fx, "params.invalid", "classification.setSettings",
              {{"settings", QJsonObject{{"labelMerge", QJsonArray{0}}}}});
    API_FAILS(fx, "params.invalid", "classification.setSettings", {});
    {
      API_CALL(r, fx, "classification.settings", {});
      QCOMPARE(r.value()["classTable"].toArray().size(), 4); // unchanged
    }
    // The whole of it as TOML, and back.
    QString toml;
    {
      API_CALL(r, fx, "classification.toml", {});
      toml = r.value()["toml"].toString();
      QVERIFY(toml.contains(s("select_by")));
    }
    {
      QVERIFY(toml.contains(s("accuracy")));
      API_CALL(r, fx, "classification.setToml",
               {{"toml", QString(toml).replace(s("accuracy"), s("f1_macro"))}});
      QCOMPARE(r.value()["selectBy"].toString(), s("f1_macro"));
    }
    API_FAILS(fx, "classification.badToml", "classification.setToml",
              {{"toml", "this is [not toml"}});
    // The steps of a run, and the network's step is its model.
    from = fx.events.size();
    {
      API_CALL(r, fx, "classification.setStep",
               {{"step", "ann"}, {"on", false}});
      QVERIFY(!r.value()["steps"].toArray().contains(QJsonValue("ann")));
    }
    QVERIFY(fx.waitEvent(s("classification.stepsChanged"), 1000, {}, from));
    API_FAILS(fx, "params.invalid", "classification.setStep",
              {{"step", "nope"}, {"on", true}});
    {
      API_CALL(r, fx, "classification.models", {});
      const QJsonArray models = r.value().toArray();
      QCOMPARE(models.size(), 8);
      for (const QJsonValue &m : models) {
        QVERIFY(!m["name"].toString().isEmpty());
        if (m["id"].toString() == s("ann"))
          QCOMPARE(m["on"].toBool(), false);
        if (m["id"].toString() == s("xgboost"))
          QCOMPARE(m["on"].toBool(), true);
        if (m["id"].toString() == s("svm_rbf"))
          QCOMPARE(m["on"].toBool(), false);
      }
    }
    int full = 0;
    {
      API_CALL(r, fx, "classification.grids", {});
      QCOMPARE(r.value()["grids"].toArray().size(), 8);
      full = r.value()["candidates"].toInt();
      QVERIFY(full > 2);
    }
    {
      API_CALL(r, fx, "classification.setQuick", {{"on", true}});
      QCOMPARE(r.value()["quick"].toBool(), true);
      API_CALL(g, fx, "classification.grids", {});
      QVERIFY(g.value()["candidates"].toInt() < full);
    }
    // A recipe made of these settings has every ticked model.
    {
      API_CALL(r, fx, "classification.recipeSettings", {});
      QCOMPARE(r.value()["settings"]["models"].toArray(),
               (QJsonArray{"logistic", "xgboost"}));
      QCOMPARE(r.value()["settings"]["quick"].toBool(), true);
    }
    // No project: no experiments, no report.
    {
      API_CALL(r, fx, "classification.experiments", {});
      QVERIFY(r.value()["runs"].toArray().isEmpty());
    }
    API_FAILS(fx, "classification.reportFailed", "classification.writeReport",
              {});
    // The dataset before there is any: planned days.
    {
      API_CALL(r, fx, "classification.dataset",
               {{"trainShare", 0.5}, {"valShare", 0.5}});
      QCOMPARE(r.value()["summary"]["read"].toBool(), false);
      QCOMPARE(r.value()["split"]["fromData"].toBool(), false);
      QCOMPARE(r.value()["split"]["all"]["test"].toInt(), 0);
      QCOMPARE(r.value()["split"]["testShare"].toDouble(), 0.0);
    }
    API_CLEAN(fx);
  }

  // A hand-made project: the folder, the table, the dataset and its split,
  // a run as a job, and what it leaves.
  void handProject() {
    ApiFixture fx;
    // Nothing can be saved or run before there is a project.
    API_FAILS(fx, "classification.noProject", "classification.saveProject", {});
    API_FAILS(fx, "classification.noProject", "classification.run", {});
    {
      API_CALL(r, fx, "classification.setSettings",
               {{"settings", quickSettings()}});
      QCOMPARE(r.value()["station"].toString(), s("SYN"));
    }
    for (const char *step : {"split_visualization", "ann", "trees",
                             "error_timeline", "data_understanding"}) {
      API_CALL(r, fx, "classification.setStep",
               {{"step", step}, {"on", false}});
    }
    const QString project = fx.tmp.filePath("project");
    qsizetype from = fx.events.size();
    {
      API_CALL(r, fx, "classification.setProject", {{"dir", project}});
      QCOMPARE(r.value()["projectDir"].toString(), project);
      QCOMPARE(r.value()["canRun"].toBool(), false);
      QVERIFY(r.value()["message"].toString().startsWith(s("New project")));
    }
    QVERIFY(fx.waitEvent(s("classification.projectChanged"), 1000, {}, from));
    QVERIFY(fx.waitEvent(s("classification.messageChanged"), 1000, {}, from));
    QVERIFY(
        fx.waitEvent(s("classification.experimentsChanged"), 1000, {}, from));
    {
      API_CALL(r, fx, "classification.saveProject", {});
      QVERIFY(QFileInfo::exists(r.value()["path"].toString()));
    }
    API_FAILS(fx, "classification.noData", "classification.run", {});

    // The labelled windows.
    const QString csv = fx.tmp.filePath("table/SYN_N_features_labeled.csv");
    QVERIFY(writeBlobs(csv, fx.backend->classification().settings()));
    {
      API_CALL(r, fx, "classification.setSource", {{"path", csv}});
      QCOMPARE(r.value()["sourceRead"].toString(), csv);
      QCOMPARE(r.value()["canRun"].toBool(), true);
    }
    {
      API_CALL(r, fx, "classification.dataset", {});
      const QJsonObject sum = r.value()["summary"].toObject();
      QVERIFY(sum["read"].toBool());
      QCOMPARE(sum["windowCount"].toInt(), 900);
      QCOMPARE(sum["features"].toInt(), 3);
      QCOMPARE(sum["days"].toInt(), 30);
      QCOMPARE(sum["daysPerClass"].toArray().size(), 3);
      QVERIFY(sum["balanced"].toBool());
      const QJsonObject split = r.value()["split"].toObject();
      QVERIFY(split["fromData"].toBool());
      // Ten days a label: six, two and two.
      QCOMPARE(split["all"]["train"].toInt(), 18);
      QCOMPARE(split["all"]["val"].toInt(), 6);
      QCOMPARE(split["all"]["test"].toInt(), 6);
      QVERIFY(r.value()["candidates"].toArray().contains(QJsonValue("a")));
      QVERIFY(r.value()["info"].toString().contains(s("900")));
    }

    // No step ticked: nothing to run.
    {
      API_CALL(st, fx, "classification.state", {});
      const QJsonArray steps = st.value()["steps"].toArray();
      for (const QJsonValue &step : steps) {
        API_CALL(r, fx, "classification.setStep",
                 {{"step", step.toString()}, {"on", false}});
      }
      API_FAILS(fx, "classification.noSteps", "classification.run", {});
      for (const QJsonValue &step : steps) {
        API_CALL(r, fx, "classification.setStep",
                 {{"step", step.toString()}, {"on", true}});
      }
    }

    // A run: a job, its log, its end.
    from = fx.events.size();
    double jobId = 0;
    {
      API_CALL(r, fx, "classification.run", {});
      jobId = r.value()["jobId"].toDouble();
      QVERIFY(jobId > 0);
    }
    API_FAILS(fx, "classification.running", "classification.run", {});
    {
      const auto e = fx.waitEvent(s("classification.log"), 1000, {}, from);
      QVERIFY(e);
      QVERIFY((*e)["cleared"].toBool());
    }
    QVERIFY(fx.waitEvent(
        s("job.finished"), 180000,
        [jobId](const QJsonObject &e) {
          return at(e, "job.id").toDouble() == jobId;
        },
        from));
    QVERIFY(fx.waitEvent(
        s("classification.runningChanged"), 5000,
        [](const QJsonObject &e) { return !at(e, "state.running").toBool(); },
        from));
    QCOMPARE(fx.backend->jobs().find(quint64(jobId))->state(),
             Job::State::Done);
    {
      API_CALL(r, fx, "classification.runLog", {});
      QVERIFY(r.value()["lines"].toArray().size() > 1);
    }
    {
      API_CALL(r, fx, "classification.stop", {}); // nothing runs: nothing to do
    }

    // The experiments it left.
    QString run;
    {
      API_CALL(r, fx, "classification.experiments", {});
      QCOMPARE(r.value()["readOnly"].toBool(), false);
      const QJsonArray runs = r.value()["runs"].toArray();
      QCOMPARE(runs.size(), 1);
      run = runs[0]["run"].toString();
      QCOMPARE(run, s("quick"));
      QCOMPARE(runs[0]["bestModel"].toString(), s("logistic"));
      QVERIFY(runs[0]["testF1"].toDouble() > 0.5);
    }
    {
      API_CALL(r, fx, "classification.trials", {{"run", run}});
      QVERIFY(!r.value().toArray().isEmpty());
      QCOMPARE(r.value().toArray()[0].toObject()["model"].toString(),
               s("logistic"));
    }
    QString text;
    {
      API_CALL(r, fx, "classification.runFiles", {{"run", run}});
      bool png = false;
      for (const QJsonValue &f : r.value().toArray()) {
        png = png || f.toString().endsWith(s(".png"));
        if (text.isEmpty() && (f.toString().endsWith(s(".csv")) ||
                               f.toString().endsWith(s(".toml"))))
          text = f.toString();
      }
      QVERIFY(png); // figures drawn by sfc into files
      QVERIFY(!text.isEmpty());
    }
    {
      API_CALL(r, fx, "classification.fileText", {{"path", text}});
      QVERIFY(!r.value()["text"].toString().isEmpty());
    }
    API_FAILS(fx, "notFound", "classification.fileText", {{"path", csv}});
    {
      API_CALL(r, fx, "classification.writeReport", {});
      QVERIFY(QFileInfo::exists(r.value()["path"].toString()));
    }
    API_FAILS(fx, "notFound", "classification.removeExperiment",
              {{"run", "nope"}});
    from = fx.events.size();
    {
      API_CALL(r, fx, "classification.removeExperiment", {{"run", run}});
    }
    QVERIFY(
        fx.waitEvent(s("classification.experimentsChanged"), 1000, {}, from));
    {
      API_CALL(r, fx, "classification.experiments", {});
      QVERIFY(r.value()["runs"].toArray().isEmpty());
    }
    API_CLEAN(fx);
  }

  // The project chosen last is read on the first look, not before.
  void begin() {
    ApiFixture fx;
    const QString project = fx.tmp.filePath("last");
    QVERIFY(QDir().mkpath(project));
    sfc::Settings st;
    st.station = s("LAST");
    QVERIFY(st.save(QDir(project).filePath("project.toml")));
    fx.settings->setValue(s("classification/project"), project);
    {
      API_CALL(r, fx, "classification.state", {});
      QCOMPARE(r.value()["projectDir"].toString(), QString());
    }
    const qsizetype from = fx.events.size();
    {
      API_CALL(r, fx, "classification.begin", {});
    }
    QVERIFY(fx.waitEvent(
        s("classification.projectChanged"), 5000,
        [&](const QJsonObject &e) {
          return at(e, "state.projectDir").toString() == project;
        },
        from));
    {
      API_CALL(r, fx, "classification.settings", {});
      QCOMPARE(r.value()["station"].toString(), s("LAST"));
    }
    API_CLEAN(fx);
  }

  // With the study: its case's event and station, its classification cell,
  // where its tables come from, and its experiments (read-only).
  void withStudy() {
    ApiFixture fx;
    API_FAILS(fx, "study.notOpen", "classification.useStudy",
              {{"use", true}, {"caseId", "x"}});
    {
      API_CALL(r, fx, "classification.cell", {});
      QCOMPARE(r.value()["study"].toBool(), false);
    }
    const QString dir = fx.tmp.filePath("study");
    {
      API_CALL(r, fx, "study.create", {{"dir", dir}, {"name", "Ml"}});
    }
    QString error;
    QVERIFY(fx.backend->store()->update(
        [](study::Study &st) {
          study::Case c;
          c.name = s("Synthetic A");
          c.id = st.freeCaseId(c.name);
          c.time = QDateTime(QDate(2019, 4, 2), QTime(14, 0), QTimeZone::UTC);
          c.lat = 38.1;
          c.lon = 38.5;
          c.magnitude = 6.1;
          c.spanDays = 270;
          c.stations << study::StationRef{s("SYN1"), 38.3, 38.7, 20, 30, {}};
          st.cases << c;
          study::Recipe f = study::defaultRecipe(study::kToolFeatures);
          f.id = st.freeRecipeId(f.name);
          st.recipes << f;
          study::Recipe cls = study::defaultRecipe(study::kToolClassification);
          cls.id = st.freeRecipeId(cls.name);
          cls.settings.insert(s("features_recipe"), f.id);
          st.recipes << cls;
        },
        &error));
    const study::Study &st = fx.backend->store()->study();
    const QString caseId = st.cases[0].id;
    API_FAILS(fx, "params.invalid", "classification.useStudy",
              {{"use", true}, {"caseId", "nope"}});
    qsizetype from = fx.events.size();
    {
      API_CALL(r, fx, "classification.useStudy",
               {{"use", true}, {"caseId", caseId}, {"station", "SYN1"}});
      QCOMPARE(r.value()["usingStudy"].toBool(), true);
      QCOMPARE(r.value()["station"].toString(), s("SYN1"));
    }
    QVERIFY(fx.waitEvent(s("classification.cellChanged"), 1000, {}, from));
    {
      // The event and the station are the case's.
      API_CALL(r, fx, "classification.settings", {});
      QCOMPARE(r.value()["station"].toString(), s("SYN1"));
      QCOMPARE(r.value()["eventName"].toString(), caseId);
      QCOMPARE(r.value()["eventTime"].toString(),
               s("2019-04-02T14:00:00.000Z"));
    }
    {
      // The active case's station: the classification waits for its
      // features.
      API_CALL(a, fx, "active.set", {{"caseId", caseId}, {"station", "SYN1"}});
      API_CALL(r, fx, "classification.cell", {});
      QCOMPARE(r.value()["study"].toBool(), true);
      QCOMPARE(r.value()["recipeId"].toString(), st.recipes[1].id);
      QCOMPARE(r.value()["state"].toString(), s("blocked"));
      QVERIFY2(r.value()["text"].toString().contains(s("waiting")),
               qPrintable(r.value()["text"].toString()));
      QCOMPARE(r.value()["toRun"].toInt(), 0);
    }
    {
      API_CALL(r, fx, "classification.studySource", {});
      QCOMPARE(r.value()["featuresRecipe"].toString(), st.recipes[0].id);
      QCOMPARE(r.value()["caseStations"].toInt(), 1);
      QCOMPARE(r.value()["withTables"].toInt(), 0);
    }
    {
      API_CALL(r, fx, "classification.setBand", {{"band", "low"}});
      QCOMPARE(r.value()["band"].toString(), s("low"));
      API_CALL(src, fx, "classification.studySource", {});
      QVERIFY(src.value()["bands"].toArray().contains(QJsonValue("low")));
    }
    {
      API_CALL(r, fx, "classification.recipeSettings", {});
      QCOMPARE(r.value()["settings"]["features_recipe"].toString(),
               st.recipes[0].id);
      QCOMPARE(r.value()["settings"]["band"].toString(), s("low"));
    }
    {
      API_CALL(r, fx, "classification.noteQueued", {{"added", 0}});
      QVERIFY(
          r.value()["message"].toString().contains(s("nothing was started")));
      API_CALL(two, fx, "classification.noteQueued", {{"added", 2}});
      QVERIFY(two.value()["message"].toString().contains(s("2 cell")));
    }
    {
      API_CALL(r, fx, "classification.experiments", {});
      QCOMPARE(r.value()["readOnly"].toBool(), true);
      QVERIFY(r.value()["label"].toString().contains(s("SYN1")));
    }
    API_FAILS(fx, "classification.readOnly", "classification.removeExperiment",
              {{"run", "run"}});
    {
      // No table yet: the dataset says where one comes from.
      API_CALL(r, fx, "classification.dataset", {});
      QVERIFY(r.value()["info"].toString().contains(s("features recipe")) ||
              r.value()["info"].toString().isEmpty());
    }
    {
      API_CALL(r, fx, "classification.useStudy", {{"use", false}});
      QCOMPARE(r.value()["usingStudy"].toBool(), false);
    }
    API_CLEAN(fx);
  }
};

QTEST_MAIN(TstApiClassification)
#include "tst_api_classification.moc"
