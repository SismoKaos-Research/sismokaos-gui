// The API's foundation: the dispatcher and its contract, the study and the
// active case, the jobs, the JSON-RPC session and the headless host. Runs
// without a QGuiApplication: the API must not need one.
#include <QProcess>
#include <QRegularExpression>
#include <QSet>
#include <QtTest>

#include "api/backend.h"
#include "api/convert.h"
#include "api/dispatcher.h"
#include "api/jobsservice.h"
#include "api/rpc.h"
#include "apitest.h"
#include "jobs/taskjob.h"
#include "study/store.h"

using namespace skg;

class TstApiCore : public QObject {
  Q_OBJECT

private:
  // A study in `fx`'s folder with two cases, the first with two stations.
  static QString makeStudy(ApiFixture &fx) {
    const QString dir = fx.tmp.filePath(QStringLiteral("study"));
    const api::Result r =
        fx.call(QStringLiteral("study.create"),
                {{QStringLiteral("dir"), dir},
                 {QStringLiteral("name"), QStringLiteral("Test")}});
    if (!r.ok())
      return {};
    QString error;
    fx.backend->store()->update(
        [](study::Study &s) {
          study::Case a;
          a.id = QStringLiteral("a");
          a.name = QStringLiteral("Quake A");
          a.time =
              QDateTime(QDate(2023, 2, 6), QTime(1, 17, 34), QTimeZone::UTC);
          a.lat = 37.2;
          a.lon = 37.0;
          a.magnitude = 7.7;
          a.stations
              << study::StationRef{QStringLiteral("ANTB"),
                                   37.1,
                                   37.4,
                                   40.0,
                                   80.0,
                                   {}}
              << study::StationRef{
                     QStringLiteral("KHMN"), 37.4, 36.9, 25.0, 300.0, {}};
          study::Case b;
          b.id = QStringLiteral("b");
          b.name = QStringLiteral("Quiet B");
          b.reference = true;
          b.time = QDateTime(QDate(2021, 6, 1), QTime(0, 0), QTimeZone::UTC);
          s.cases << a << b;
        },
        &error);
    return error.isEmpty() ? dir : QString();
  }

private slots:
  void contractIsWhole() {
    ApiFixture fx;
    const api::Dispatcher &d = fx.d();
    QSet<QString> types;
    for (const api::TypeInfo &t : d.types()) {
      QVERIFY2(!types.contains(t.name), qPrintable(t.name + " twice"));
      types.insert(t.name);
    }
    // Every name a declaration uses is a declared type or TypeScript's own.
    const QSet<QString> builtin{QStringLiteral("Record"),
                                QStringLiteral("Array"),
                                QStringLiteral("Partial")};
    static const QRegularExpression typeName(
        QStringLiteral("(?<![\"\\w])([A-Z][A-Za-z0-9]*)\\b(?![\"])"));
    auto check = [&](const QString &where, const QString &text) {
      for (const auto &m : typeName.globalMatch(text)) {
        const QString n = m.captured(1);
        QVERIFY2(types.contains(n) || builtin.contains(n),
                 qPrintable(QStringLiteral("%1 uses %2, which is not declared")
                                .arg(where, n)));
      }
    };
    static const QRegularExpression dotted(
        QStringLiteral("^[a-z][A-Za-z]*(\\.[a-z][A-Za-z]*)+$"));
    for (const api::MethodInfo &m : d.methods()) {
      QVERIFY2(dotted.match(m.name).hasMatch(), qPrintable(m.name));
      QVERIFY2(!m.summary.isEmpty(), qPrintable(m.name + " has no summary"));
      check(m.name, m.params);
      check(m.name, m.result);
    }
    for (const api::EventInfo &e : d.events()) {
      QVERIFY2(dotted.match(e.name).hasMatch(), qPrintable(e.name));
      check(e.name, e.payload);
    }
    for (const api::TypeInfo &t : d.types())
      check(t.name, t.definition);

    const QString ts = d.typescript();
    QVERIFY(ts.contains(QStringLiteral("export interface Methods {")));
    QVERIFY(ts.contains(
        QStringLiteral("\"study.open\": { params: { dir: string; "
                       "breakLock?: boolean }; result: StudyState };")));
    QVERIFY(ts.contains(QStringLiteral("export interface Case {")));
    QVERIFY(ts.contains(QStringLiteral("export type CellState =")));
    API_CALL(r, fx, "rpc.describe", {});
    QVERIFY(r.value()[QStringLiteral("methods")].toArray().size() >= 10);
  }

  void shapesAreChecked() {
    ApiFixture fx;
    const api::Dispatcher &d = fx.d();
    QJsonObject job{
        {"id", 1},
        {"name", "x"},
        {"tool", "t"},
        {"description", ""},
        {"state", "done"},
        {"exitCode", 0},
        {"startedAt", QJsonValue()},
        {"elapsedMs", 0},
        {"logLines", 0},
        {"progress",
         QJsonObject{{"fraction", QJsonValue()}, {"text", ""}, {"stage", ""}}}};
    QCOMPARE(d.shapeProblems(QStringLiteral("Job"), job), QStringList());
    QJsonObject bad = job;
    bad.remove(QStringLiteral("tool"));
    bad.insert(QStringLiteral("extra"), 1);
    bad.insert(QStringLiteral("progress"),
               QJsonObject{{"text", ""}, {"stage", ""}});
    const QStringList p = d.shapeProblems(QStringLiteral("Job"), bad);
    QVERIFY2(p.contains(QStringLiteral("Job.tool: missing")),
             qPrintable(p.join('\n')));
    QVERIFY(p.contains(QStringLiteral("Job.extra: not declared")));
    QVERIFY(p.contains(QStringLiteral("Job.progress.fraction: missing")));
    QCOMPARE(d.shapeProblems(QStringLiteral("Job[]"), QJsonArray{job}),
             QStringList());
    QVERIFY(!d.shapeProblems(QStringLiteral("Job[]"), job).isEmpty());
    QCOMPARE(d.shapeProblems(QStringLiteral("NoSuchType"), job).size(), 1);
    // Primitives, "X | null" and Record<…> are fine as a whole result.
    QCOMPARE(d.shapeProblems(QStringLiteral("string"),
                             QJsonValue(QStringLiteral("x"))),
             QStringList());
    QCOMPARE(d.shapeProblems(QStringLiteral("Job | null"), QJsonValue()),
             QStringList());
    QCOMPARE(d.shapeProblems(QStringLiteral("Job | null"), job), QStringList());
    QVERIFY(!d.shapeProblems(QStringLiteral("Job | null"), bad).isEmpty());
    QCOMPARE(d.shapeProblems(QStringLiteral("Record<string, unknown>"), job),
             QStringList());
  }

  void paramsAndErrors() {
    ApiFixture fx;
    API_FAILS(fx, "rpc.unknownMethod", "no.suchMethod", {});
    {
      const api::Result r = fx.call(QStringLiteral("study.open"), {});
      QVERIFY(!r.ok());
      QCOMPARE(r.error().code, api::errors::kInvalidParams);
      QCOMPARE(r.error().details[QStringLiteral("param")].toString(),
               QStringLiteral("dir"));
    }
    API_FAILS(fx, "params.invalid", "study.open", {{"dir", 3}});
    API_FAILS(fx, "params.invalid", "study.open",
              {{"dir", "/x"}, {"breakLock", "yes"}});
    API_FAILS(fx, "study.notOpen", "study.get", {});
    API_FAILS(fx, "study.openFailed", "study.open",
              {{"dir", fx.tmp.filePath(QStringLiteral("nothing-here"))}});

    api::Params p(QJsonObject{{"t", "2023-02-06T01:17:34Z"},
                              {"local", "2023-02-06T04:17:34+03:00"},
                              {"bare", "2023-02-06T01:17:34"},
                              {"depth", QJsonValue()}});
    const QDateTime t = p.time("t");
    QCOMPARE(p.time("local"), t);
    QCOMPARE(p.time("bare"), t);
    QCOMPARE(p.number("depth", 5.0), 5.0);
    QVERIFY(p.ok());
    QCOMPARE(api::jsonTime(t).toString(),
             QStringLiteral("2023-02-06T01:17:34.000Z"));
    QVERIFY(api::jsonNumber(std::nan("")).isNull());
    API_CLEAN(fx);
  }

  void studyAndActiveCase() {
    ApiFixture fx;
    API_CALL(closed, fx, "study.state", {});
    QCOMPARE(closed.value()[QStringLiteral("open")].toBool(), false);

    const QString dir = makeStudy(fx);
    QVERIFY(!dir.isEmpty());
    QVERIFY(fx.waitEvent(QStringLiteral("study.changed")));

    API_CALL(state, fx, "study.state", {});
    QCOMPARE(state.value()[QStringLiteral("open")].toBool(), true);
    QCOMPARE(state.value()[QStringLiteral("caseCount")].toInt(), 2);
    QCOMPARE(state.value()[QStringLiteral("holdsLock")].toBool(), true);

    API_CALL(st, fx, "study.get", {});
    const QJsonArray cases = st.value()[QStringLiteral("cases")].toArray();
    QCOMPARE(cases.size(), 2);
    const QJsonObject a = cases[0].toObject();
    QCOMPARE(a[QStringLiteral("time")].toString(),
             QStringLiteral("2023-02-06T01:17:34.000Z"));
    QCOMPARE(a[QStringLiteral("spanStart")].toString(),
             QStringLiteral("2022-02-06T01:17:34.000Z"));
    QVERIFY(a[QStringLiteral("depthKm")].isNull()); // unknown
    QCOMPARE(a[QStringLiteral("magnitude")].toDouble(), 7.7);
    QCOMPARE(a[QStringLiteral("stations")].toArray().size(), 2);
    QCOMPARE(cases[1].toObject()[QStringLiteral("reference")].toBool(), true);

    // A case round-trips through JSON.
    study::Case back;
    api::Error e;
    QVERIFY(api::fromJson(a, &back, &e));
    QCOMPARE(back.time, fx.backend->store()->study().cases[0].time);
    QCOMPARE(back.stations.size(), 2);
    QVERIFY(std::isnan(back.depthKm));

    // The active case follows the study, and is set through the API.
    API_CALL(act0, fx, "active.get", {});
    QCOMPARE(act0.value()[QStringLiteral("caseId")].toString(),
             QStringLiteral("a"));
    QCOMPARE(act0.value()[QStringLiteral("station")].toString(),
             QStringLiteral("ANTB"));
    const qsizetype mark = fx.events.size();
    API_CALL(act, fx, "active.set", {{"caseId", "a"}, {"station", "KHMN"}});
    QCOMPARE(act.value()[QStringLiteral("station")].toString(),
             QStringLiteral("KHMN"));
    const auto ev =
        fx.waitEvent(QStringLiteral("active.changed"), 1000, {}, mark);
    QVERIFY(ev);
    QCOMPARE((*ev)[QStringLiteral("station")].toString(),
             QStringLiteral("KHMN"));
    API_FAILS(fx, "notFound", "active.set", {{"caseId", "zzz"}});

    API_CALL(closeIt, fx, "study.close", {});
    API_CALL(after, fx, "study.state", {});
    QCOMPARE(after.value()[QStringLiteral("open")].toBool(), false);
    API_FAILS(fx, "study.notOpen", "active.set", {{"caseId", "a"}});
    API_CALL(recent, fx, "study.recent", {});
    QCOMPARE(
        recent.value().toArray().first()[QStringLiteral("name")].toString(),
        QStringLiteral("Test"));
    API_CALL(reopened, fx, "study.open", {{"dir", dir}});
    QCOMPARE(reopened.value()[QStringLiteral("name")].toString(),
             QStringLiteral("Test"));
    API_CLEAN(fx);
  }

  void lockedStudy() {
    ApiFixture fx;
    const QString dir = makeStudy(fx);
    QVERIFY(!dir.isEmpty());
    // A second backend (another window) is refused, and told who holds it.
    ApiFixture other;
    const api::Result r = other.call(QStringLiteral("study.open"),
                                     {{QStringLiteral("dir"), dir}});
    QVERIFY(!r.ok());
    QCOMPARE(r.error().code, QStringLiteral("study.locked"));
    const QJsonObject holder =
        r.error().details[QStringLiteral("holder")].toObject();
    QCOMPARE(other.d().shapeProblems(QStringLiteral("LockHolder"), holder),
             QStringList());
    QCOMPARE(qint64(holder[QStringLiteral("pid")].toDouble()),
             QCoreApplication::applicationPid());
  }

  void jobs() {
    ApiFixture fx;
    auto *job =
        new TaskJob(QStringLiteral("count"), QStringLiteral("test"),
                    QStringLiteral("counts to three"), [](TaskContext &c) {
                      for (int i = 1; i <= 3; ++i) {
                        c.log(QStringLiteral("line %1").arg(i));
                        c.progress(i / 3.0, QStringLiteral("%1/3").arg(i));
                      }
                      return 0;
                    });
    const quint64 id = fx.backend->jobs().start(job);
    QVERIFY(id > 0);
    QVERIFY(fx.waitEvent(QStringLiteral("job.added")));
    const auto done = fx.waitEvent(QStringLiteral("job.finished"));
    QVERIFY(done);
    QCOMPARE((*done)[QStringLiteral("job")][QStringLiteral("state")].toString(),
             QStringLiteral("done"));
    QStringList lines;
    for (const QJsonObject &o : fx.eventsNamed(QStringLiteral("job.output")))
      lines << api::stringsFromJson(o[QStringLiteral("lines")]);
    QVERIFY2(lines.contains(QStringLiteral("line 3")),
             qPrintable(lines.join('|')));

    API_CALL(list, fx, "jobs.list", {});
    QCOMPARE(list.value().toArray().size(), 1);
    API_CALL(got, fx, "jobs.get", {{"id", double(id)}, {"log", true}});
    QVERIFY(api::stringsFromJson(got.value()[QStringLiteral("log")])
                .contains(QStringLiteral("line 2")));
    API_FAILS(fx, "notFound", "jobs.cancel", {{"id", double(id)}});
    API_FAILS(fx, "notFound", "jobs.get", {{"id", 999}});
    API_CALL(cleared, fx, "jobs.clearFinished", {});
    API_CALL(empty, fx, "jobs.list", {});
    QCOMPARE(empty.value().toArray().size(), 0);
    API_CALL(still, fx, "jobs.get", {{"id", double(id)}}); // cleared, not gone
    API_CLEAN(fx);
  }

  void rpcSession() {
    ApiFixture fx;
    api::RpcSession session(&fx.d());
    QList<QJsonObject> sent;
    connect(&session, &api::RpcSession::send, this, [&](const QByteArray &l) {
      QVERIFY(!l.contains('\n'));
      sent << QJsonDocument::fromJson(l).object();
    });
    session.receive("{not json");
    QCOMPARE(at(sent.last(), "error.code").toInt(), -32700);
    session.receive("[1,2]");
    QCOMPARE(at(sent.last(), "error.code").toInt(), -32600);
    session.receive(R"({"jsonrpc":"2.0","id":1,"method":"no.such"})");
    QCOMPARE(sent.last()["id"].toInt(), 1);
    QCOMPARE(at(sent.last(), "error.code").toInt(), -32601);
    session.receive(
        R"({"jsonrpc":"2.0","id":"x","method":"study.open","params":{}})");
    QCOMPARE(sent.last()["id"].toString(), QStringLiteral("x"));
    QCOMPARE(at(sent.last(), "error.code").toInt(), -32602);
    QCOMPARE(at(sent.last(), "error.data.code").toString(),
             QStringLiteral("params.invalid"));
    session.receive(R"({"jsonrpc":"2.0","id":2,"method":"study.get"})");
    QCOMPARE(at(sent.last(), "error.code").toInt(), -32000);
    QCOMPARE(at(sent.last(), "error.data.code").toString(),
             QStringLiteral("study.notOpen"));

    const qsizetype before = sent.size();
    session.receive(
        R"({"jsonrpc":"2.0","method":"study.state"})"); // notification
    QCOMPARE(sent.size(), before);

    const QString dir = fx.tmp.filePath(QStringLiteral("rpc-study"));
    session.receive(
        QJsonDocument(
            QJsonObject{{"jsonrpc", "2.0"},
                        {"id", 3},
                        {"method", "study.create"},
                        {"params", QJsonObject{{"dir", dir}, {"name", "R"}}}})
            .toJson(QJsonDocument::Compact));
    bool event = false, answer = false;
    for (const QJsonObject &m : sent.mid(before)) {
      if (m["method"] == QStringLiteral("event") &&
          at(m, "params.name") == QStringLiteral("study.changed"))
        event = true;
      if (m["id"] == 3) {
        answer = true;
        QCOMPARE(at(m, "result.open").toBool(), true);
      }
    }
    QVERIFY(event);
    QVERIFY(answer);
    session.receive(R"({"jsonrpc":"2.0","id":4,"method":"study.close"})");
    QVERIFY(sent.last().contains("result"));
    QVERIFY(sent.last()["result"].isNull());
  }

  // docs/api.d.ts (for a front end written in TypeScript to compile
  // against) and docs/api-reference.md (for people) are what the services
  // declare.
  void generatedDocsAreCurrent_data() {
    QTest::addColumn<QString>("file");
    QTest::newRow("api.d.ts") << QStringLiteral("api.d.ts");
    QTest::newRow("api-reference.md") << QStringLiteral("api-reference.md");
  }
  void generatedDocsAreCurrent() {
    QFETCH(QString, file);
    ApiFixture fx;
    QFile f(QStringLiteral(SKG_SOURCE_DIR "/docs/") + file);
    QVERIFY2(f.open(QIODevice::ReadOnly),
             qPrintable(QStringLiteral("docs/%1 is missing: cmake --build "
                                       "<build dir> --target api_docs")
                            .arg(file)));
    const QString now = file.endsWith(QStringLiteral(".md"))
                            ? fx.d().markdown()
                            : fx.d().typescript();
    QVERIFY2(QString::fromUtf8(f.readAll()) == now,
             qPrintable(QStringLiteral("docs/%1 is out of date: cmake --build "
                                       "<build dir> --target api_docs")
                            .arg(file)));
  }

  // Every method and event is in an area the reference lists.
  void everythingHasAnArea() {
    ApiFixture fx;
    for (const api::MethodInfo &m : fx.d().methods())
      QVERIFY2(!fx.d().areaOf(m.name).isEmpty(),
               qPrintable(m.name + QStringLiteral(": no area (Backend's "
                                                  "declareAreas)")));
    for (const api::EventInfo &e : fx.d().events())
      QVERIFY2(!fx.d().areaOf(e.name).isEmpty(),
               qPrintable(e.name + QStringLiteral(": no area")));
  }

  void headlessHost() {
    QTemporaryDir tmp;
    QProcess core;
    core.setProgram(QStringLiteral(SKG_CORE));
    core.setArguments(
        {QStringLiteral("--settings"), tmp.filePath(QStringLiteral("s.ini"))});
    core.start();
    QVERIFY(core.waitForStarted());
    const QString dir = tmp.filePath(QStringLiteral("study"));
    core.write(R"({"jsonrpc":"2.0","id":1,"method":"rpc.describe"})"
               "\n");
    core.write(
        QJsonDocument(
            QJsonObject{{"jsonrpc", "2.0"},
                        {"id", 2},
                        {"method", "study.create"},
                        {"params", QJsonObject{{"dir", dir}, {"name", "H"}}}})
            .toJson(QJsonDocument::Compact) +
        "\n");
    QHash<int, QJsonObject> answers;
    bool event = false;
    QByteArray buffer;
    QDeadlineTimer deadline(20000);
    while (answers.size() < 2 && !deadline.hasExpired()) {
      core.waitForReadyRead(200);
      buffer += core.readAllStandardOutput();
      qsizetype nl;
      while ((nl = buffer.indexOf('\n')) >= 0) {
        const QJsonObject m = QJsonDocument::fromJson(buffer.left(nl)).object();
        buffer.remove(0, nl + 1);
        if (m.contains("id"))
          answers.insert(m["id"].toInt(), m);
        else if (at(m, "params.name") == QStringLiteral("study.changed"))
          event = true;
      }
    }
    QVERIFY2(answers.size() == 2, core.readAllStandardError().constData());
    QVERIFY(at(answers[1], "result.methods").toArray().size() >= 10);
    QCOMPARE(at(answers[2], "result.open").toBool(), true);
    QVERIFY(event);
    QVERIFY(QFile::exists(dir + QStringLiteral("/study.toml")));
    core.closeWriteChannel(); // stdin closes: the host ends
    QVERIFY(core.waitForFinished(10000));
    QCOMPARE(core.exitCode(), 0);

    QProcess ts;
    ts.start(QStringLiteral(SKG_CORE), {QStringLiteral("--typescript")});
    QVERIFY(ts.waitForFinished(20000));
    QCOMPARE(ts.exitCode(), 0);
    QVERIFY(ts.readAllStandardOutput().contains("export interface Methods {"));
  }
};

QTEST_GUILESS_MAIN(TstApiCore)
#include "tst_api_core.moc"
