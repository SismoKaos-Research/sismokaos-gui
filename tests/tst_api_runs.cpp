// The Runs service through the dispatcher: the recipes, the matrix and its
// filter, the queue with its questions and its runs, the logs and what ran.
// Every answer and event is checked against its declared shape (apitest.h).
#include <QDataStream>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QTimeZone>
#include <QtTest>

#include "miniz.h"

#include "api/backend.h"
#include "api/runsservice.h"
#include "apitest.h"
#include "core/defaults.h"
#include "jobs/jobmodel.h"
#include "study/runs.h"
#include "study/store.h"
#include "study/waveindex.h"

using namespace skg;

namespace {

QString s(const char *t) { return QString::fromUtf8(t); }

QJsonObject ref(const QString &caseId, const QString &station,
                const QString &recipeId) {
  return {{"caseId", caseId}, {"station", station}, {"recipeId", recipeId}};
}

// One 512-byte miniSEED 2 record of 12 hours at 1 Hz (the header matters).
QByteArray halfDay(const QDateTime &start, const QByteArray &sta,
                   const QByteArray &cha) {
  QByteArray r;
  QDataStream st(&r, QIODevice::WriteOnly);
  st.setByteOrder(QDataStream::BigEndian);
  st.writeRawData("000001D ", 8);
  st.writeRawData(sta.leftJustified(5, ' ').constData(), 5);
  st.writeRawData("  ", 2);
  st.writeRawData(cha.constData(), 3);
  st.writeRawData("TU", 2);
  st << quint16(start.date().year()) << quint16(start.date().dayOfYear())
     << quint8(start.time().hour()) << quint8(0) << quint8(0) << quint8(0)
     << quint16(0);
  st << quint16(43200) << qint16(1) << qint16(1);
  st << quint8(0) << quint8(0) << quint8(0) << quint8(1);
  st << qint32(0) << quint16(64) << quint16(48);
  st << quint16(1000) << quint16(0) << quint8(11) << quint8(1) << quint8(9)
     << quint8(0);
  return r.leftJustified(512, '\0');
}

QByteArray days(const QByteArray &sta, const QDateTime &first, int count) {
  QByteArray out;
  for (int d = 0; d < count; ++d)
    for (const char *cha : {"HHE", "HHN", "HHZ"})
      for (int half = 0; half < 2; ++half)
        out += halfDay(first.addDays(d).addSecs(half * 43200), sta, cha);
  return out;
}

bool writeZip(const QString &path, const QByteArray &member,
              const QByteArray &content) {
  QDir().mkpath(QFileInfo(path).absolutePath());
  mz_zip_archive zip{};
  if (!mz_zip_writer_init_heap(&zip, 0, 0) ||
      !mz_zip_writer_add_mem(&zip, member.constData(), content.constData(),
                             size_t(content.size()), MZ_BEST_SPEED))
    return false;
  void *buffer = nullptr;
  size_t size = 0;
  if (!mz_zip_writer_finalize_heap_archive(&zip, &buffer, &size))
    return false;
  QFile f(path);
  const bool ok =
      f.open(QIODevice::WriteOnly) &&
      f.write(static_cast<const char *>(buffer), qint64(size)) == qint64(size);
  mz_free(buffer);
  mz_zip_writer_end(&zip);
  return ok;
}

} // namespace

class TstApiRuns : public QObject {
  Q_OBJECT

private:
  // Three reference dates on the synthetic catalog, the first with two
  // stations, and an indicators recipe without figures.
  static QString makeStudy(ApiFixture &fx, bool figures = false) {
    const QString dir = fx.tmp.filePath(QStringLiteral("study"));
    const api::Result r = fx.call(
        QStringLiteral("study.create"),
        {{QStringLiteral("dir"), dir}, {QStringLiteral("name"), s("Runs")}});
    if (!r.ok() ||
        !QFile::copy(QStringLiteral(SKG_TEST_DATA "/cbi/synthetic_catalog.csv"),
                     QDir(dir).filePath("catalog.csv")))
      return {};
    QString error;
    fx.backend->store()->update(
        [figures](study::Study &st) {
          st.catalog = QStringLiteral("catalog.csv");
          const char *names[] = {"One", "Two", "Three"};
          for (int i = 0; i < 3; ++i) {
            study::Case c =
                study::referenceCase(QString::fromLatin1(names[i]),
                                     QDateTime(QDate(2019 + i % 2, 3 + i, 1),
                                               QTime(0, 0), QTimeZone::UTC),
                                     38.1228, 38.5626);
            c.id = st.freeCaseId(c.name);
            c.spanDays = 270;
            if (i == 0)
              c.stations << study::StationRef{s("SYN1"), 38.3, 38.7, 20, 30, {}}
                         << study::StationRef{s("SYN2"), 38.0, 38.4,
                                              25,        200,  {}};
            st.cases << c;
          }
          study::Recipe ind = study::defaultRecipe(study::kToolIndicators);
          ind.name = s("Indicators");
          ind.id = st.freeRecipeId(ind.name);
          ind.settings.insert(s("window_months"), 6);
          ind.settings.insert(s("figures"), figures);
          st.recipes << ind;
        },
        &error);
    return error.isEmpty() ? dir : QString();
  }

  // Waits until nothing runs or waits, as the service says.
  static bool idle(ApiFixture &fx, int timeoutMs = 120000) {
    QDeadlineTimer deadline(timeoutMs);
    while (!deadline.hasExpired()) {
      const api::Result r = fx.call(s("runs.status"));
      if (r.ok() && r.value()["running"].toInt() == 0 &&
          r.value()["queued"].toInt() == 0 &&
          fx.backend->jobModel()->runningCount() == 0)
        return true;
      QTest::qWait(50);
    }
    return false;
  }

  static QString recipeId(ApiFixture &fx, int i) {
    return fx.backend->store()->study().recipes.value(i).id;
  }

private slots:
  void recipes() {
    ApiFixture fx;
    API_FAILS(fx, "study.notOpen", "recipes.list", {});
    API_FAILS(fx, "study.notOpen", "recipes.draft", {{"tool", "features"}});
    QVERIFY(!makeStudy(fx).isEmpty());
    const QString ind = recipeId(fx, 0);
    {
      API_CALL(r, fx, "recipes.list", {});
      QCOMPARE(r.value().toArray().size(), 1);
      QCOMPARE(r.value()[0]["id"].toString(), ind);
    }
    // A classification needs a features recipe to read.
    {
      API_CALL(r, fx, "recipes.draft", {{"tool", "classification"}});
      QVERIFY(r.value()["needsFeatures"].toBool());
      QCOMPARE(r.value()["recipe"]["tool"].toString(), s("classification"));
    }
    API_FAILS(fx, "recipes.unknownTool", "recipes.draft", {{"tool", "magic"}});
    API_FAILS(fx, "params.invalid", "recipes.draft", {});
    QString features;
    {
      API_CALL(r, fx, "recipes.add", {{"tool", "features"}});
      features = r.value()["id"].toString();
      QCOMPARE(r.value()["revision"].toInt(), 1);
    }
    QVERIFY(fx.waitEvent(s("study.changed")));
    {
      API_CALL(r, fx, "recipes.draft", {{"tool", "classification"}});
      QVERIFY(!r.value()["needsFeatures"].toBool());
      QCOMPARE(r.value()["recipe"]["settings"]["features_recipe"].toString(),
               features);
    }
    QString cls;
    {
      API_CALL(r, fx, "recipes.add",
               {{"tool", "classification"}, {"name", "Classes"}});
      cls = r.value()["id"].toString();
      QCOMPARE(r.value()["name"].toString(), s("Classes"));
      QCOMPARE(r.value()["settings"]["features_recipe"].toString(), features);
    }
    // Settings keep their kind; a whole number is taken for an integer one.
    {
      API_CALL(r, fx, "recipes.add",
               {{"tool", "indicators"},
                {"name", "Nine months"},
                {"settings", QJsonObject{{"window_months", 9}}}});
      QCOMPARE(r.value()["settings"]["window_months"].toInt(), 9);
    }
    API_FAILS(fx, "recipes.invalidSetting", "recipes.add",
              {{"tool", "indicators"},
               {"settings", QJsonObject{{"window_months", "many"}}}});
    API_FAILS(fx, "recipes.invalidSetting", "recipes.add",
              {{"tool", "indicators"},
               {"settings", QJsonObject{{"no_such_setting", 1}}}});
    API_FAILS(fx, "recipes.unknownTool", "recipes.add", {{"tool", "magic"}});
    {
      API_CALL(r, fx, "recipes.dependants", {{"id", features}});
      QCOMPARE(r.value().toArray(), (QJsonArray{"Classes"}));
    }
    API_FAILS(fx, "params.invalid", "recipes.dependants", {});
    // The settings in words: which catalog the calibration reads, and what
    // is fitted per case.
    {
      API_CALL(r, fx, "recipes.lines", {{"id", features}});
      bool calibration = false;
      for (const QJsonValue &l : r.value().toArray())
        calibration =
            calibration || (l["key"].toString() == s("calibration catalog") &&
                            l["value"].toString() == s("the study's"));
      QVERIFY(calibration);
    }
    {
      API_CALL(r, fx, "recipes.lines", {{"id", cls}});
      bool named = false;
      for (const QJsonValue &l : r.value().toArray())
        named = named ||
                (l["key"].toString() == s("features_recipe") &&
                 l["value"].toString() ==
                     fx.backend->store()->study().findRecipe(features)->name);
      QVERIFY(named);
    }
    API_FAILS(fx, "notFound", "recipes.lines", {{"id", "nope"}});
    {
      API_CALL(r, fx, "recipes.sensorChoices", {});
      QVERIFY(r.value().isArray());
    }
    // A new name alone keeps the revision; a changed setting raises it.
    {
      API_CALL(r, fx, "recipes.update", {{"id", ind}, {"name", "Renamed"}});
      QCOMPARE(r.value()["recipe"]["name"].toString(), s("Renamed"));
      QCOMPARE(r.value()["recipe"]["revision"].toInt(), 1);
      QCOMPARE(r.value()["madeStale"].toInt(), 0);
    }
    {
      API_CALL(r, fx, "recipes.update",
               {{"id", ind},
                {"settings",
                 QJsonObject{{"window_months", 3}, {"bollinger", true}}}});
      QCOMPARE(r.value()["recipe"]["revision"].toInt(), 2);
      QCOMPARE(r.value()["recipe"]["settings"]["window_months"].toInt(), 3);
    }
    API_FAILS(fx, "recipes.invalidSetting", "recipes.update",
              {{"id", ind}, {"settings", QJsonObject{{"bollinger", 3}}}});
    API_FAILS(fx, "notFound", "recipes.update", {{"id", "nope"}});
    {
      API_CALL(r, fx, "recipes.rename", {{"id", ind}, {"name", " Short "}});
      QCOMPARE(r.value()["name"].toString(), s("Short"));
    }
    API_FAILS(fx, "params.invalid", "recipes.rename",
              {{"id", ind}, {"name", " "}});
    API_FAILS(fx, "notFound", "recipes.rename",
              {{"id", "nope"}, {"name", "x"}});
    QString copy;
    {
      API_CALL(r, fx, "recipes.duplicate", {{"id", ind}, {"name", "Copy"}});
      copy = r.value()["id"].toString();
      QVERIFY(copy != ind);
      QCOMPARE(r.value()["revision"].toInt(), 1);
      QCOMPARE(r.value()["settings"]["window_months"].toInt(), 3);
    }
    API_FAILS(fx, "notFound", "recipes.duplicate",
              {{"id", "nope"}, {"name", "x"}});
    API_FAILS(fx, "params.invalid", "recipes.duplicate",
              {{"id", ind}, {"name", ""}});
    API_CALL(removed, fx, "recipes.remove", {{"id", copy}});
    QVERIFY(!fx.backend->store()->study().findRecipe(copy));
    API_FAILS(fx, "notFound", "recipes.remove", {{"id", copy}});
    // The C++ side's forms of a value, which the recipe dialog uses.
    bool ok = false;
    QCOMPARE(api::RunsService::parseSetting(QVariant(true), s("no"), &ok),
             QVariant(false));
    QVERIFY(ok);
    api::RunsService::parseSetting(QVariant(1), s("x"), &ok);
    QVERIFY(!ok);
    QCOMPARE(api::RunsService::settingText(QVariantList{1, 2}), s("1, 2"));
    QVERIFY(!api::RunsService::withStudyCatalog(
                 s("{\"chaos_calibration\": {\"catalog\": \"/x.csv\"}}"))
                 .contains(s("x.csv")));
    API_CLEAN(fx);
  }

  void matrixAndFilter() {
    ApiFixture fx;
    API_FAILS(fx, "study.notOpen", "runs.matrix", {});
    QVERIFY(!makeStudy(fx).isEmpty());
    const QString ind = recipeId(fx, 0);
    API_CALL(added, fx, "recipes.add", {{"tool", "features"}});
    const QString features = added.value()["id"].toString();
    QVERIFY(fx.waitEvent(s("runs.changed")));
    {
      // Case One has two stations, the others none: four rows.
      API_CALL(r, fx, "runs.matrix", {});
      QCOMPARE(r.value()["rows"].toArray().size(), 4);
      QCOMPARE(r.value()["allRows"].toInt(), 4);
      QCOMPARE(r.value()["recipes"].toArray(), (QJsonArray{ind, features}));
      const QJsonArray cells = r.value()["cells"].toArray();
      QCOMPARE(cells[0][0]["state"].toString(), s("missing"));
      // Features on a station without waveforms waits, and says for what.
      QCOMPARE(cells[0][1]["state"].toString(), s("blocked"));
      QVERIFY(!cells[0][1]["why"].toString().isEmpty());
      // A case without stations: its per-station cell waits on Cases.
      QCOMPARE(cells[2][1]["fix"].toString(), s("cases"));
    }
    {
      const qsizetype from = fx.events.size();
      API_CALL(r, fx, "runs.setFilter", {{"text", "two"}});
      QCOMPARE(r.value()["rows"].toArray().size(), 1);
      QCOMPARE(r.value()["allRows"].toInt(), 4);
      QCOMPARE(r.value()["filter"]["text"].toString(), s("two"));
      QVERIFY(fx.waitEvent(s("runs.changed"), 1000, {}, from));
    }
    {
      API_CALL(r, fx, "runs.setFilter", {{"text", ""}, {"show", "attention"}});
      QCOMPARE(r.value()["rows"].toArray().size(), 4); // every row waits
      QCOMPARE(r.value()["filter"]["show"].toString(), s("attention"));
    }
    {
      API_CALL(r, fx, "runs.setFilter", {{"show", "going"}});
      QCOMPARE(r.value()["rows"].toArray().size(), 0);
    }
    API_FAILS(fx, "params.invalid", "runs.setFilter", {{"show", "some"}});
    API_CALL(all, fx, "runs.setFilter", {{"show", "all"}});
    {
      const qsizetype from = fx.events.size();
      API_CALL(r, fx, "runs.refresh", {});
      QVERIFY(fx.waitEvent(s("runs.changed"), 1000, {}, from));
    }
    // One cell, with what can be done with it.
    {
      API_CALL(r, fx, "runs.cell",
               ref(fx.backend->store()->study().cases[0].id, s("SYN2"), ind));
      QCOMPARE(r.value()["cell"]["state"].toString(), s("missing"));
      QVERIFY(r.value()["runnable"].toBool());
      QVERIFY(r.value()["canRun"].toBool());
      QVERIFY(!r.value()["recalibrate"].toBool());
      QCOMPARE(r.value()["live"]["running"].toBool(), false);
      QCOMPARE(r.value()["folder"].toString(), QString()); // nothing yet
      // A per-case tool: one cell for every station of the case.
      QCOMPARE(r.value()["key"].toString(),
               fx.backend->store()->study().cases[0].id + s("||") + ind);
    }
    {
      API_CALL(
          r, fx, "runs.cell",
          ref(fx.backend->store()->study().cases[0].id, s("SYN1"), features));
      QCOMPARE(r.value()["cell"]["state"].toString(), s("blocked"));
      QVERIFY(!r.value()["runnable"].toBool());
      QVERIFY(!r.value()["canRun"].toBool());
    }
    API_FAILS(fx, "notFound", "runs.cell", ref(s("nope"), {}, ind));
    API_FAILS(fx, "params.invalid", "runs.cell", {{"recipeId", ind}});
    {
      API_CALL(r, fx, "runs.status", {});
      QVERIFY(r.value()["open"].toBool());
      QCOMPARE(r.value()["locked"].toString(), QString());
      QCOMPARE(r.value()["runnable"].toInt(), 3); // the three indicators cells
      QCOMPARE(r.value()["running"].toInt(), 0);
      QCOMPARE(r.value()["atOnce"].toInt(), defaults::kRunsAtOnce);
    }
    {
      API_CALL(r, fx, "runs.activity", {});
      QCOMPARE(r.value().toArray().size(), 0);
    }
    API_FAILS(fx, "notFound", "runs.log",
              ref(fx.backend->store()->study().cases[1].id, {}, ind));
    // Nothing that can run: said, and for a group also on the guide line.
    API_FAILS(
        fx, "runs.nothingToRun", "runs.queue",
        {{"cells", QJsonArray{ref(fx.backend->store()->study().cases[0].id,
                                  s("SYN1"), features)}},
         {"bulk", true}});
    {
      API_CALL(r, fx, "runs.status", {});
      QVERIFY(!r.value()["note"].toString().isEmpty());
    }
    API_FAILS(fx, "params.invalid", "runs.queue", {{"cells", QJsonArray{1}}});
    API_FAILS(fx, "params.invalid", "runs.queue", {});
    API_FAILS(fx, "notFound", "runs.queueRecipe", {{"recipeId", "nope"}});
    // Every features cell waits: nothing to run, and no question.
    {
      API_CALL(r, fx, "runs.queueRecipe", {{"recipeId", features}});
      QCOMPARE(r.value()["queued"].toInt(), 0);
    }
    // After the study closes there is nothing to look at.
    fx.backend->store()->close();
    API_FAILS(fx, "study.notOpen", "runs.cell", ref(s("a"), {}, ind));
    API_FAILS(fx, "study.notOpen", "runs.queue", {{"cells", QJsonArray{}}});
    API_FAILS(fx, "study.notOpen", "runs.queueMissing", {});
    API_FAILS(fx, "study.notOpen", "runs.activity", {});
    API_CLEAN(fx);
  }

  void queueRunsAndStops() {
    ApiFixture fx;
    fx.settings->setValue(QLatin1String(defaults::kRunsAtOnceSetting), 1);
    QVERIFY(!makeStudy(fx, true).isEmpty());
    const study::Study &st = fx.backend->store()->study();
    const QString ind = recipeId(fx, 0);
    const QString one = st.cases[0].id, two = st.cases[1].id,
                  three = st.cases[2].id;
    // One cell: no question, it runs as a job.
    {
      API_CALL(r, fx, "runs.queue",
               {{"cells", QJsonArray{ref(one, s("SYN1"), ind)}}});
      QCOMPARE(r.value()["queued"].toInt(), 1);
    }
    QVERIFY(fx.waitEvent(s("job.added")));
    QVERIFY(
        fx.waitEvent(s("runs.queueChanged"), 1000, [](const QJsonObject &e) {
          return e["status"]["running"].toInt() == 1;
        }));
    // Two as a group: asked first, with the count.
    {
      const api::Result r = fx.call(
          s("runs.queue"),
          {{"cells", QJsonArray{ref(two, {}, ind), ref(three, {}, ind)}},
           {"bulk", true}});
      QVERIFY(!r.ok());
      QCOMPARE(r.error().code, s("runs.confirm"));
      QVERIFY2(r.error().message.contains(s("Run 2 cell(s)?")),
               qPrintable(r.error().message));
      QCOMPARE(r.error().details["count"].toInt(), 2);
    }
    {
      API_CALL(r, fx, "runs.queue",
               {{"cells", QJsonArray{ref(two, {}, ind), ref(three, {}, ind)}},
                {"bulk", true},
                {"confirmed", true}});
      QCOMPARE(r.value()["queued"].toInt(), 2);
    }
    // While one runs at a time the others wait, in order; one is taken out.
    {
      API_CALL(r, fx, "runs.queued", {});
      const QJsonArray q = r.value().toArray();
      QVERIFY(q.size() >= 1 && q.size() <= 2);
      QCOMPARE(q.last()["caseId"].toString(), three);
    }
    API_CALL(stopped, fx, "runs.stop",
             {{"cells", QJsonArray{ref(three, {}, ind)}}});
    QVERIFY(!fx.backend->runs().queued().contains(
        api::RunsService::key(three, {}, ind)));
    API_FAILS(fx, "params.invalid", "runs.stop", {{"cells", QJsonArray{"x"}}});
    QVERIFY(idle(fx));
    QVERIFY(fx.waitEvent(s("job.finished")));
    // The finished cells are done, after the disk was read again.
    QTRY_VERIFY_WITH_TIMEOUT(fx.call(s("runs.cell"), ref(two, {}, ind))
                                     .value()["cell"]["state"]
                                     .toString() == s("done"),
                             10000);
    {
      API_CALL(r, fx, "runs.cell", ref(one, s("SYN2"), ind));
      QCOMPARE(r.value()["cell"]["state"].toString(), s("done"));
      QVERIFY(!r.value()["folder"].toString().isEmpty());
      QVERIFY(QFileInfo::exists(r.value()["folder"].toString()));
    }
    {
      API_CALL(r, fx, "runs.cell", ref(three, {}, ind));
      QCOMPARE(r.value()["cell"]["state"].toString(), s("missing"));
    }
    {
      API_CALL(r, fx, "runs.activity", {});
      QCOMPARE(r.value().toArray().size(), 2);
      QVERIFY(r.value()[0]["ok"].toBool());
    }
    // The log of a finished run, read on from where the reader was.
    qint64 next = 0;
    {
      API_CALL(r, fx, "runs.log", ref(one, {}, ind));
      QVERIFY(r.value()["readable"].toBool());
      QVERIFY(!r.value()["text"].toString().isEmpty());
      next = qint64(r.value()["next"].toDouble());
      QVERIFY(next > 0);
    }
    {
      QJsonObject p = ref(one, {}, ind);
      p.insert("from", double(next));
      API_CALL(r, fx, "runs.log", p);
      QCOMPARE(r.value()["text"].toString(), QString());
      QCOMPARE(qint64(r.value()["next"].toDouble()), next);
    }
    // A cell with a finished run is run again only after a yes.
    {
      const api::Result r =
          fx.call(s("runs.queue"), {{"cells", QJsonArray{ref(one, {}, ind)}}});
      QVERIFY(!r.ok());
      QCOMPARE(r.error().code, s("runs.confirmAgain"));
      QVERIFY(r.error().message.contains(s("finished run")));
    }
    // "Run for this recipe": what is missing of it; one cell, no question.
    {
      API_CALL(r, fx, "runs.queueRecipe", {{"recipeId", ind}});
      QCOMPARE(r.value()["queued"].toInt(), 1);
    }
    QVERIFY(idle(fx));
    {
      API_CALL(r, fx, "runs.queueRecipe",
               {{"recipeId", ind}, {"caseId", three}});
      QCOMPARE(r.value()["queued"].toInt(), 0); // done now
    }
    // An edit that makes finished runs stale asks first, with the count.
    {
      const api::Result r = fx.call(
          s("recipes.update"),
          {{"id", ind},
           {"settings", QJsonObject{{"window_months", 4}, {"figures", true}}}});
      QVERIFY(!r.ok());
      QCOMPARE(r.error().code, s("recipes.makesStale"));
      QCOMPARE(r.error().details["count"].toInt(), 3);
      QCOMPARE(fx.backend->store()->study().findRecipe(ind)->revision, 1);
    }
    {
      API_CALL(
          r, fx, "recipes.update",
          {{"id", ind},
           {"settings", QJsonObject{{"window_months", 4}, {"figures", true}}},
           {"confirmStale", true}});
      QCOMPARE(r.value()["madeStale"].toInt(), 3);
      QCOMPARE(r.value()["recipe"]["revision"].toInt(), 2);
    }
    // "Run missing and stale", stopped: the queue empties, the batch ends.
    {
      API_CALL(r, fx, "runs.status", {});
      QCOMPARE(r.value()["runnable"].toInt(), 3);
    }
    {
      API_CALL(r, fx, "runs.queueMissing", {});
      QVERIFY(r.value()["batch"].toBool());
      QCOMPARE(r.value()["running"].toInt(), 1);
      QCOMPARE(r.value()["queued"].toInt(), 2);
      QVERIFY(r.value()["batchStarted"].isString());
    }
    API_CALL(all, fx, "runs.stopAll", {});
    {
      API_CALL(r, fx, "runs.status", {});
      QVERIFY(!r.value()["batch"].toBool());
      QCOMPARE(r.value()["queueLength"].toInt(), 0);
    }
    QVERIFY(idle(fx));
    QVERIFY(fx.waitEvent(s("job.finished"), 10000, [](const QJsonObject &e) {
      return e["job"]["state"].toString() == s("cancelled") ||
             e["job"]["state"].toString() == s("done");
    }));
    // The window counts what waits: nothing now.
    QCOMPARE(fx.backend->runs().waiting(), 0);
    API_CLEAN(fx);
  }

  void spaceIsLookedAtFirst() {
    // A features cell whose waveforms are a zip archive: its run unpacks it.
    ApiFixture fx;
    QVERIFY(!makeStudy(fx).isEmpty());
    const QString root = fx.tmp.filePath(s("data"));
    const QDateTime event(QDate(2019, 4, 2), QTime(14, 0), QTimeZone::UTC);
    const QByteArray content = days("SYN1", event.addDays(-40), 30);
    QVERIFY(
        writeZip(root + s("/SYN1/SYN1_2019-02-21.zip"), "SYN1.mseed", content));
    study::StudyStore *store = fx.backend->store();
    QVERIFY(store->update([&](study::Study &st) {
      study::Case c;
      c.name = s("Quake");
      c.id = st.freeCaseId(c.name);
      c.time = event;
      c.lat = 38.1228;
      c.lon = 38.5626;
      c.magnitude = 6.1;
      c.spanDays = 60;
      c.stations << study::StationRef{s("SYN1"), 38.3, 38.7, 20, 30, {}};
      st.cases << c;
      st.addWaveRoot(root);
      study::Recipe f = study::defaultRecipe(study::kToolFeatures);
      f.id = st.freeRecipeId(f.name);
      st.recipes << f;
    }));
    {
      study::WaveIndex index;
      QList<study::ScanFolder> folders;
      for (const study::WaveRoot &w : store->study().waveRoots)
        folders << study::ScanFolder{w.id, store->study().resolved(w.path)};
      study::scanRoots(index, folders, study::ScanPass::Identity);
      study::scanRoots(index, folders, study::ScanPass::Coverage);
      QVERIFY(index.save(store->study().dir));
    }
    API_CALL(refreshed, fx, "runs.refresh", {});
    const QString quake = store->study().cases.last().id;
    const QString features = store->study().recipes.last().id;
    const QJsonObject cell = ref(quake, s("SYN1"), features);
    {
      API_CALL(r, fx, "runs.cell", cell);
      QVERIFY2(r.value()["runnable"].toBool(),
               qPrintable(r.value()["cell"]["why"].toString()));
    }
    const int jobs = fx.backend->jobModel()->rowCount();
    // Clearly too little: nothing starts, and the figures are said.
    qint64 freeNow = content.size() / 2;
    fx.backend->runs().freeSpace = [&freeNow](const QString &) {
      return freeNow;
    };
    API_FAILS(fx, "runs.noSpace", "runs.queue", {{"cells", QJsonArray{cell}}});
    {
      API_CALL(r, fx, "runs.status", {});
      QVERIFY(r.value()["note"].toString().contains(s("Not started")));
    }
    API_FAILS(fx, "runs.noSpace", "runs.queueMissing", {});
    // Just enough: asked first.
    freeNow = content.size() + content.size() / 10;
    {
      const api::Result r =
          fx.call(s("runs.queue"), {{"cells", QJsonArray{cell}}});
      QVERIFY(!r.ok());
      QCOMPARE(r.error().code, s("runs.littleSpace"));
      QCOMPARE(qint64(r.error().details["needBytes"].toDouble()),
               qint64(content.size()));
    }
    // The batch counts every cell it would run at once, which may be more
    // than this one: with room for those just so, it asks too.
    {
      const api::Result r = fx.call(s("runs.queueMissing"));
      QVERIFY(!r.ok());
      const qint64 need = qint64(r.error().details["needBytes"].toDouble());
      QVERIFY(need >= content.size());
      freeNow = need + need / 10;
      API_FAILS(fx, "runs.littleSpace", "runs.queueMissing", {});
    }
    QCOMPARE(fx.backend->jobModel()->rowCount(), jobs);
    QVERIFY(fx.backend->runs().queued().isEmpty());
    API_CLEAN(fx);
  }

  void logsAreReadOn() {
    QTemporaryDir dir;
    const QString path = dir.filePath(s("run.log"));
    api::RunsLogChunk c = api::RunsService::readLog(path, 0);
    QVERIFY(!c.exists && !c.readable);
    {
      QFile f(path);
      QVERIFY(f.open(QIODevice::WriteOnly));
      f.write("one\ntwo\nhalf");
    }
    c = api::RunsService::readLog(path, 0);
    QVERIFY(c.readable);
    QCOMPARE(c.text, s("one\ntwo"));
    QCOMPARE(c.next, qint64(8));
    {
      QFile f(path);
      QVERIFY(f.open(QIODevice::Append));
      f.write(" a line\n");
    }
    c = api::RunsService::readLog(path, c.next);
    QCOMPARE(c.text, s("half a line"));
    // Only a line not yet ended: nothing to show yet.
    {
      QFile f(path);
      QVERIFY(f.open(QIODevice::Append));
      f.write("more");
    }
    const qint64 at = c.next;
    c = api::RunsService::readLog(path, at);
    QVERIFY(c.partial);
    QCOMPARE(c.next, at);
    // A new run starts the file again.
    {
      QFile f(path);
      QVERIFY(f.open(QIODevice::WriteOnly));
      f.write("new\n");
    }
    c = api::RunsService::readLog(path, at);
    QVERIFY(c.restarted);
    QCOMPARE(c.text, s("new"));
    // A very long log: its end, said to be cut.
    {
      QFile f(path);
      QVERIFY(f.open(QIODevice::WriteOnly));
      const QByteArray line(99, 'x');
      for (int i = 0; i < 30000; ++i)
        f.write(line + '\n');
      f.write("last\n");
    }
    c = api::RunsService::readLog(path, 0);
    QVERIFY(c.cut);
    QVERIFY(c.text.endsWith(s("last")));
    QVERIFY(c.text.size() < 2 * 1024 * 1024 + 10);
  }
};

QTEST_MAIN(TstApiRuns) // indicators runs draw their figures
#include "tst_api_runs.moc"
