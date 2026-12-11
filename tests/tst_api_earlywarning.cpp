// The early-warning service through the dispatcher: where ayzek is, the form
// of a run and what it is checked for, a run as a job with the events it
// prints and its final counts, and stopping one. ayzek is played by the test
// helper (helper.cpp), told through SKG_HELPER_ARGS what to print. Every
// answer and event is checked against its declared shape (apitest.h).
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QtTest>

#include "api/backend.h"
#include "api/earlywarningservice.h"
#include "apitest.h"

using namespace skg;

namespace {

QString str(const char *s) { return QString::fromUtf8(s); }

QString touch(const QString &path) {
  QDir().mkpath(QFileInfo(path).absolutePath());
  QFile f(path);
  if (f.open(QIODevice::WriteOnly))
    f.write(QByteArray(512, '\0'));
  return path;
}

bool ended(const QJsonObject &e) {
  return !at(e, "state.running").toBool() && at(e, "state.result").isObject();
}

} // namespace

class TstApiEarlyWarning : public QObject {
  Q_OBJECT
private slots:
  void cleanup() { qunsetenv("SKG_HELPER_ARGS"); }
  void installation();
  void formIsCheckedAndRemembered();
  void runReportsItsEvents();
  void stopEndsTheRun();
};

void TstApiEarlyWarning::installation() {
  ApiFixture fx;
  // A chosen executable that is not there: not found, and it can be
  // forgotten.
  const QString missing = fx.tmp.filePath(str("nowhere/ayzek"));
  qsizetype before = fx.events.size();
  API_CALL(none, fx, "earlyWarning.setExecutable", {{"path", missing}});
  QCOMPARE(none.value()["found"].toBool(), false);
  QCOMPARE(none.value()["source"].toString(), str("none"));
  QCOMPARE(none.value()["executable"].toString(), missing);
  QVERIFY(none.value()["canReset"].toBool());
  QVERIFY(fx.waitEvent(
      str("settings.toolChanged"), 5000,
      [](const QJsonObject &e) {
        return at(e, "tool.id").toString() == str("ayzek");
      },
      before));
  // Another copy: found, as the chosen one.
  API_CALL(chosen, fx, "earlyWarning.setExecutable",
           {{"path", str(SKG_TEST_HELPER)}});
  QCOMPARE(chosen.value()["found"].toBool(), true);
  QCOMPARE(chosen.value()["source"].toString(), str("explicit"));
  QCOMPARE(chosen.value()["program"].toString(), str(SKG_TEST_HELPER));
  QVERIFY(chosen.value()["canReset"].toBool());
  API_CALL(same, fx, "earlyWarning.install", {});
  QCOMPARE(same.value()["program"].toString(), str(SKG_TEST_HELPER));
  // Back to the shipped copy (found or not, depending on the build).
  API_CALL(shipped, fx, "earlyWarning.setExecutable", {{"path", ""}});
  QVERIFY(shipped.value()["executable"].toString().isEmpty());
  QVERIFY(shipped.value()["source"].toString() != str("explicit"));
  API_FAILS(fx, "params.invalid", "earlyWarning.setExecutable", {});
  API_CLEAN(fx);
}

void TstApiEarlyWarning::formIsCheckedAndRemembered() {
  ApiFixture fx;
  // As the page starts: ayzek's defaults.
  API_CALL(first, fx, "earlyWarning.form", {});
  QCOMPARE(first.value()["mode"].toString(), str("replay"));
  QVERIFY(first.value()["threshold"].isNull());
  QCOMPARE(first.value()["speed"].toDouble(), 1.0);
  API_CALL(state, fx, "earlyWarning.state", {});
  QCOMPARE(state.value()["running"].toBool(), false);
  QVERIFY(state.value()["result"].isNull());

  // Not there: said before anything else.
  API_CALL(gone, fx, "earlyWarning.setExecutable",
           {{"path", fx.tmp.filePath(str("nowhere/ayzek"))}});
  API_FAILS(fx, "earlyWarning.notFound", "earlyWarning.run", {});
  API_CALL(helper, fx, "earlyWarning.setExecutable",
           {{"path", str(SKG_TEST_HELPER)}});

  // What the form is checked for.
  API_FAILS(fx, "earlyWarning.invalid", "earlyWarning.run", {}); // no files
  API_FAILS(fx, "earlyWarning.invalid", "earlyWarning.run",
            {{"form", QJsonObject{{"files", QJsonArray{"/no/such.mseed"}}}}});
  const QString file = touch(fx.tmp.filePath(str("data/KULA.mseed")));
  API_FAILS(fx, "earlyWarning.badFrom", "earlyWarning.run",
            {{"form", QJsonObject{{"files", QJsonArray{file}},
                                  {"from", "yesterday"}}}});
  API_FAILS(fx, "params.invalid", "earlyWarning.run",
            {{"form", QJsonObject{{"speed", "fast"}}}});
  API_FAILS(fx, "params.invalid", "earlyWarning.run",
            {{"form", QJsonObject{{"detector", "crystal ball"}}}});
  API_FAILS(fx, "params.invalid", "earlyWarning.arguments",
            {{"form", QJsonObject{{"threshold", 3}}}});
  QCOMPARE(fx.d()
               .callAndWait(str("earlyWarning.run"),
                            {{"form", QJsonObject{{"speed", "fast"}}}})
               .error()
               .details["param"]
               .toString(),
           str("form.speed"));

  // The command line, from the form.
  API_CALL(args, fx, "earlyWarning.arguments",
           {{"form", QJsonObject{{"detector", "staLta"},
                                 {"threshold", 0.5},
                                 {"sites", "Istanbul,41.0082,28.9784"}}}});
  const QStringList line = api::stringsFromJson(args.value());
  QCOMPARE(line.first(), str("--no-color"));
  QVERIFY2(line.contains(str("--detector")) &&
               line.contains(str("--threshold")),
           qPrintable(line.join(' ')));
  // Nothing was remembered by asking.
  API_CALL(still, fx, "earlyWarning.form", {});
  QCOMPARE(still.value()["detector"].toString(), str("model"));
  API_CLEAN(fx);
}

void TstApiEarlyWarning::runReportsItsEvents() {
  ApiFixture fx;
  API_CALL(helper, fx, "earlyWarning.setExecutable",
           {{"path", str(SKG_TEST_HELPER)}});
  const QString file = touch(fx.tmp.filePath(str("data/KULA.mseed")));
  const QString out = fx.tmp.filePath(str("out"));
  qputenv("SKG_HELPER_ARGS",
          "--out\nALARM    #1   18:21:09.00  earthquake detected by KULA, "
          "SIMA\n--out\nPLOC     #1   18:21:10.50  38.10 37.20\n--out\n"
          "nothing to see\n--sleep\n200");
  const qsizetype before = fx.events.size();
  API_CALL(run, fx, "earlyWarning.run",
           {{"form", QJsonObject{{"files", QJsonArray{file}},
                                 {"output", out},
                                 {"threshold", 0.7},
                                 {"scores", true}}}});
  const double jobId = run.value()["jobId"].toDouble();
  QVERIFY(jobId > 0);
  QVERIFY(run.value()["started"].toString().contains(str(SKG_TEST_HELPER)));
  QVERIFY(QDir(out).exists());
  QVERIFY(QDir(out + str("/scores")).exists());
  QVERIFY(fx.waitEvent(str("job.added"), 5000, {}, before));
  const auto end =
      fx.waitEvent(str("earlyWarning.changed"), 20000, ended, before);
  QVERIFY(end);
  QCOMPARE(at(*end, "state.result.state").toString(), str("done"));
  QCOMPARE(at(*end, "state.result.alarms").toInt(), 1);
  QVERIFY(at(*end, "state.result.events").isNull()); // no catalog
  QVERIFY(at(*end, "state.result.text").toString().contains(str("1 alarm")));
  // The tagged lines came as events before the end, the others did not.
  const auto events =
      fx.waitEvent(str("earlyWarning.events"), 1000, {}, before);
  QVERIFY(events);
  QCOMPARE((*events)["from"].toInt(), 0);
  API_CALL(state, fx, "earlyWarning.state", {});
  const QJsonArray list = state.value()["events"].toArray();
  QCOMPARE(list.size(), 2);
  QCOMPARE(list[0].toObject()["tag"].toString(), str("ALARM"));
  QCOMPARE(list[0].toObject()["id"].toInt(), 1);
  QCOMPARE(list[1].toObject()["time"].toString(), str("18:21:10.50"));
  QVERIFY(state.value()["jobId"].isNull());
  // The form was remembered for the next time.
  API_CALL(form, fx, "earlyWarning.form", {});
  QCOMPARE(api::stringsFromJson(form.value()["files"]), QStringList{file});
  QCOMPARE(form.value()["threshold"].toDouble(), 0.7);
  QCOMPARE(form.value()["output"].toString(), out);
  QCOMPARE(fx.settings->value(str("earlywarning/files")).toStringList(),
           QStringList{file});
  API_CLEAN(fx);
}

void TstApiEarlyWarning::stopEndsTheRun() {
  ApiFixture fx;
  API_CALL(helper, fx, "earlyWarning.setExecutable",
           {{"path", str(SKG_TEST_HELPER)}});
  const QString file = touch(fx.tmp.filePath(str("data/KULA.mseed")));
  API_FAILS(fx, "earlyWarning.notRunning", "earlyWarning.stop", {});
  qputenv("SKG_HELPER_ARGS", "--sleep\n20000");
  const qsizetype before = fx.events.size();
  API_CALL(run, fx, "earlyWarning.run",
           {{"form", QJsonObject{{"files", QJsonArray{file}}}}});
  API_CALL(state, fx, "earlyWarning.state", {});
  QCOMPARE(state.value()["running"].toBool(), true);
  QCOMPARE(state.value()["jobId"].toDouble(), run.value()["jobId"].toDouble());
  // One at a time.
  API_FAILS(fx, "earlyWarning.running", "earlyWarning.run", {});
  API_CALL(stop, fx, "earlyWarning.stop", {});
  const auto end =
      fx.waitEvent(str("earlyWarning.changed"), 20000, ended, before);
  QVERIFY(end);
  QCOMPARE(at(*end, "state.result.state").toString(), str("cancelled"));
  QVERIFY(fx.waitEvent(str("job.finished"), 5000, {}, before));
  API_CLEAN(fx);
}

QTEST_GUILESS_MAIN(TstApiEarlyWarning)
#include "tst_api_earlywarning.moc"
