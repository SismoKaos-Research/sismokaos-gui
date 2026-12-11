// tdvms.*: every method of the waveform downloads through the dispatcher,
// with its answers and events checked against what the API declares
// (apitest.h): campaigns, ledgers, planning, the run, the mailbox (whose
// password never comes back), FDSN pulls, coverage, the catalogues and the
// guide that gets what a case needs. Nothing touches a network: the HTTP
// layer, the portal run and the mailbox login are stand-ins (setHooks), and
// the config and state folders are temporary. Runs without a
// QGuiApplication: the API must not need one.
#include <QDataStream>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QTimeZone>
#include <QUrlQuery>
#include <QtTest>

#include <memory>

#include "api/backend.h"
#include "api/tdvmsservice.h"
#include "apitest.h"
#include "study/store.h"
#include "study/waveindex.h"
#include "tdvms/fdsn.h"
#include "tdvms/ledger.h"
#include "tdvms/settings.h"
#include "tdvms/stationdates.h"

using namespace skg;

// The built-in station lists (a resource of a static library).
static void initResources() { Q_INIT_RESOURCE(data); }

namespace {

QString str(const char *s) { return QString::fromUtf8(s); }

QDateTime utc(const QDate &d) {
  return QDateTime(d, QTime(0, 0), QTimeZone::utc());
}

// One 512-byte miniSEED 2 data record of an hour at 1 Hz.
QByteArray record(const QDateTime &start, const QByteArray &sta,
                  const QByteArray &net, const QByteArray &cha = "BHZ") {
  QByteArray r;
  QDataStream s(&r, QIODevice::WriteOnly);
  s.setByteOrder(QDataStream::BigEndian);
  s.writeRawData("000001D ", 8);
  s.writeRawData(sta.leftJustified(5, ' ').constData(), 5);
  s.writeRawData("  ", 2);
  s.writeRawData(cha.constData(), 3);
  s.writeRawData(net.constData(), 2);
  s << quint16(start.date().year()) << quint16(start.date().dayOfYear())
    << quint8(start.time().hour()) << quint8(start.time().minute())
    << quint8(start.time().second()) << quint8(0) << quint16(0);
  s << quint16(3600) << qint16(1) << qint16(1);
  s << quint8(0) << quint8(0) << quint8(0) << quint8(1);
  s << qint32(0) << quint16(64) << quint16(48);
  s << quint16(1000) << quint16(0) << quint8(11) << quint8(1) << quint8(9)
    << quint8(0);
  return r.leftJustified(512, '\0');
}

// An FDSN service in memory: a record of the day asked for; everything
// else answers nothing.
class FakeHttp : public tdvms::Http {
public:
  explicit FakeHttp(std::shared_ptr<int> asked) : asked_(std::move(asked)) {}
  tdvms::HttpResult get(const QUrl &url, int) override {
    ++*asked_;
    const QUrlQuery q(url);
    const QString day = q.queryItemValue("starttime").left(10);
    tdvms::HttpResult r;
    if (day.isEmpty()) {
      r.error = QStringLiteral("no route to host");
      return r;
    }
    r.status = 200;
    r.body = record(utc(QDate::fromString(day, Qt::ISODate)),
                    q.queryItemValue("station").toLatin1(),
                    q.queryItemValue("network").toLatin1());
    return r;
  }
  tdvms::HttpResult postJson(const QUrl &, const QByteArray &, int,
                             const QMap<QString, QString> &) override {
    return dead();
  }
  tdvms::HttpResult postBody(const QUrl &, const QByteArray &, int,
                             const QMap<QString, QString> &) override {
    return dead();
  }
  tdvms::HttpResult getToDevice(const QUrl &, QIODevice *, int,
                                const std::function<bool()> &) override {
    return dead();
  }

private:
  static tdvms::HttpResult dead() {
    tdvms::HttpResult r;
    r.error = QStringLiteral("no route to host");
    return r;
  }
  std::shared_ptr<int> asked_;
};

QStringList strings(const QJsonValue &v) {
  QStringList out;
  for (const QJsonValue &x : v.toArray())
    out << x.toString();
  return out;
}

QList<tdvms::CatalogStation> portalList() {
  tdvms::CatalogStation a;
  a.code = QStringLiteral("AAA");
  a.network = QStringLiteral("TU");
  a.latitude = 38.2;
  a.longitude = 38.7;
  a.devices = QStringLiteral("H");
  return {a};
}

} // namespace

class TstApiTdvms : public QObject {
  Q_OBJECT

private:
  QTemporaryDir env_;
  std::shared_ptr<int> asked_ = std::make_shared<int>(0);
  std::shared_ptr<int> portalRuns_ = std::make_shared<int>(0);
  std::shared_ptr<int> logins_ = std::make_shared<int>(0);

  // What reaches outside, replaced: an FDSN service in memory, a portal
  // run that answers every open request, a mailbox that logs in.
  api::TdvmsHooks hooks(bool mailbox) const {
    api::TdvmsHooks h;
    const auto asked = asked_;
    h.http = [asked] { return std::make_unique<FakeHttp>(asked); };
    h.credentials = [mailbox] {
      tdvms::Credentials c;
      if (mailbox) {
        c.host = QStringLiteral("imap.example.org");
        c.user = QStringLiteral("someone@example.org");
        c.password = QStringLiteral("x");
      }
      return c;
    };
    h.address = [mailbox] {
      return mailbox ? QStringLiteral("someone@example.org") : QString();
    };
    h.addressBusy = [](const QString &) { return false; };
    const auto runs = portalRuns_;
    h.portalRun = [runs](const tdvms::Campaign &c, const tdvms::RunOptions &,
                         const tdvms::Notify &) -> TaskJob::Work {
      const QString ledgerPath = c.ledgerPath;
      return [ledgerPath, runs](TaskContext &ctx) -> int {
        ++*runs;
        tdvms::Ledger ledger(ledgerPath);
        for (const tdvms::Row &r : ledger.inState({QStringLiteral("pending")}))
          ledger.update(tdvms::chunkId(r),
                        {{"state", "fetched"}, {"bytes", 1000.0}});
        ctx.log(QStringLiteral("answered"));
        return 0;
      };
    };
    const auto logins = logins_;
    h.mailboxLogin = [logins](const QString &, const QString &,
                              const QString &password, int *messages) {
      ++*logins;
      if (password != QLatin1String("secret"))
        return QStringLiteral("login refused");
      *messages = 3;
      return QString();
    };
    h.fdsn.retries = 1;
    h.fdsn.pauseMs = 0;
    return h;
  }

  static bool jobEnded(ApiFixture &fx, double id, const QString &state = {}) {
    const auto ended =
        fx.waitEvent(str("job.finished"), 30000, [id](const QJsonObject &p) {
          return p["job"].toObject()["id"].toDouble() == id;
        });
    return ended && (state.isEmpty() ||
                     ended->value("job")["state"].toString() == state);
  }

  // A study with one case, 2019-03-20 to 2019-04-02 (14 whole days), and a
  // waveform folder that holds five of those days for station AAA.
  static bool makeStudy(ApiFixture &fx) {
    const QString folder = fx.tmp.filePath(QStringLiteral("study"));
    if (!fx.call(str("study.create"), {{"dir", folder}, {"name", "Guided"}})
             .ok())
      return false;
    const QString root = QDir(folder).filePath("mseed");
    QDir().mkpath(root + "/AAA");
    for (int d : {0, 1, 2, 7, 13}) {
      const QDate day = QDate(2019, 3, 20).addDays(d);
      QFile f(root + "/AAA/" + day.toString(Qt::ISODate) + ".mseed");
      if (!f.open(QIODevice::WriteOnly))
        return false;
      f.write(record(utc(day), "AAA", "TU", "HHZ"));
    }
    QString id;
    if (!fx.backend->store()->update([&](study::Study &s) {
          id = s.addWaveRoot(root);
          study::Case c;
          c.id = QStringLiteral("a");
          c.name = QStringLiteral("Case A");
          c.time = QDateTime::fromString(QStringLiteral("2019-04-02T14:00:00Z"),
                                         Qt::ISODate);
          c.lat = 38.1;
          c.lon = 38.5;
          c.magnitude = 6.0;
          c.spanDays = 13;
          study::StationRef st;
          st.code = QStringLiteral("AAA");
          st.lat = 38.2;
          st.lon = 38.7;
          c.stations << st;
          s.cases << c;
        }))
      return false;
    study::WaveIndex index = study::WaveIndex::load(folder);
    study::scanRoot(index, id, root, study::ScanPass::Coverage);
    return index.save(folder) && index.hasStation(QStringLiteral("AAA"));
  }

private slots:
  void initTestCase() {
    initResources();
    // The mailbox file and the run locks of whoever runs the tests are not
    // this test's business: both folders are temporary.
    QVERIFY(env_.isValid());
    qputenv("XDG_CONFIG_HOME", env_.filePath("config").toLocal8Bit());
    qputenv("XDG_STATE_HOME", env_.filePath("state").toLocal8Bit());
    qputenv("APPDATA", env_.filePath("config").toLocal8Bit());
    qputenv("LOCALAPPDATA", env_.filePath("state").toLocal8Bit());
    for (const char *v : {"TDVMS_IMAP_HOST", "TDVMS_IMAP_USER",
                          "TDVMS_IMAP_PASS", "AFAD_IMAP_HOST", "AFAD_IMAP_USER",
                          "AFAD_IMAP_PASS", "TDVMS_SLOTS", "TDVMS_NOTIFY"})
      qunsetenv(v);
    QVERIFY(tdvms::configDir().startsWith(env_.path()));
  }

  void campaignsAndPlanning() {
    ApiFixture fx;
    fx.backend->tdvms().setHooks(hooks(false));
    const QString root = fx.tmp.filePath(QStringLiteral("dl"));
    QDir().mkpath(root);
    API_CALL(none, fx, "tdvms.campaigns", {{"root", root}});
    QVERIFY(none.value()["campaigns"].toArray().isEmpty());
    API_CALL(set, fx, "tdvms.setRoot", {{"root", root}});
    API_CALL(listed, fx, "tdvms.campaigns", {});
    QCOMPARE(listed.value()["root"].toString(), root);
    API_FAILS(fx, "params.invalid", "tdvms.setRoot", {});

    // A campaign starts with an empty ledger, so it is found.
    API_CALL(made, fx, "tdvms.newCampaign", {{"root", root}, {"name", "c1"}});
    const QString ledger = made.value()["ledger"].toString();
    QVERIFY(QFileInfo::exists(ledger));
    API_CALL(found, fx, "tdvms.campaigns", {});
    QCOMPARE(found.value()["campaigns"].toArray().size(), 1);
    API_FAILS(fx, "tdvms.campaignFailed", "tdvms.newCampaign",
              {{"root", root}, {"name", "c1"}});
    API_FAILS(fx, "tdvms.campaignFailed", "tdvms.newCampaign",
              {{"root", root}, {"name", "Not A Name"}});
    API_CALL(empty, fx, "tdvms.status", {{"ledger", ledger}});
    QVERIFY(empty.value().toArray().isEmpty());

    // The plan: what it would add, then the job that adds it.
    API_CALL(blocked, fx, "tdvms.planCheck",
             {{"ledger", ledger},
              {"station", ""},
              {"start", "2019-01-01"},
              {"end", "2019-02-12"}});
    QVERIFY(!blocked.value()["problem"].toString().isEmpty());
    API_CALL(check, fx, "tdvms.planCheck",
             {{"ledger", ledger},
              {"station", "AAA"},
              {"start", "2019-01-01"},
              {"end", "2019-02-12"}});
    QVERIFY(check.value()["problem"].toString().isEmpty());
    QCOMPARE(check.value()["windows"].toInt(), 2);
    API_CALL(planned, fx, "tdvms.plan",
             {{"ledger", ledger},
              {"station", "AAA"},
              {"start", "2019-01-01"},
              {"end", "2019-02-12"},
              {"verify", false}});
    QVERIFY(jobEnded(fx, planned.value()["jobId"].toDouble(), str("done")));
    QVERIFY(fx.waitEvent(str("tdvms.ledgerChanged")));
    API_FAILS(fx, "tdvms.planInvalid", "tdvms.plan",
              {{"ledger", ledger},
               {"station", "AAA"},
               {"start", "2019-02-12"},
               {"end", "2019-01-01"}});
    API_FAILS(fx, "params.invalid", "tdvms.plan",
              {{"ledger", ledger}, {"station", "AAA"}, {"start", "soon"}});

    // The ledger: two windows waiting; the slot is masked, never the
    // address.
    API_CALL(rows, fx, "tdvms.ledger", {{"ledger", ledger}});
    const QJsonArray chunks = rows.value()["rows"].toArray();
    QCOMPARE(chunks.size(), 2);
    QCOMPARE(chunks[0]["state"].toString(), QStringLiteral("pending"));
    QCOMPARE(chunks[0]["start"].toString(),
             QStringLiteral("2019-01-01T00:00:00.000Z"));
    const QString id = chunks[0]["id"].toString();
    API_CALL(
        status, fx, "tdvms.status",
        {{"ledger", ledger}, {"address", "someone@example.org"}, {"slots", 2}});
    QVERIFY(!status.value().toArray().isEmpty());
    QVERIFY(
        !QJsonDocument(status.value().toArray()).toJson().contains("someone"));
    API_CALL(reset, fx, "tdvms.resetChunks",
             {{"ledger", ledger}, {"ids", QJsonArray{id}}});
    QCOMPARE(reset.value()["reset"].toInt(), 1);
    API_FAILS(
        fx, "notFound", "tdvms.resetChunks",
        {{"ledger", fx.tmp.filePath("none.jsonl")}, {"ids", QJsonArray{}}});
    API_FAILS(fx, "tdvms.ingestFailed", "tdvms.ingest",
              {{"ledger", ledger}, {"file", fx.tmp.filePath("none.zip")}});

    // The run: an address and a mailbox are asked for first.
    API_FAILS(fx, "tdvms.noAddress", "tdvms.run",
              {{"ledger", ledger}, {"address", ""}});
    API_FAILS(
        fx, "tdvms.badSlots", "tdvms.run",
        {{"ledger", ledger}, {"address", "someone@example.org"}, {"slots", 0}});
    API_FAILS(fx, "tdvms.noMailbox", "tdvms.run",
              {{"ledger", ledger}, {"address", "someone@example.org"}});
    API_CALL(ran, fx, "tdvms.run",
             {{"ledger", ledger},
              {"address", "someone@example.org"},
              {"slots", 2},
              {"exitWhenDone", true},
              {"allowNoMailbox", true}});
    QVERIFY(fx.waitEvent(str("tdvms.runChanged")));
    QVERIFY(jobEnded(fx, ran.value()["jobId"].toDouble(), str("done")));
    QCOMPARE(*portalRuns_, 1);
    API_CALL(state, fx, "tdvms.runState", {});
    QVERIFY(state.value()["run"].isNull());
    API_CALL(stopped, fx, "tdvms.stopRun", {});
    QCOMPARE(stopped.value()["stopped"].toBool(), false);
    API_CALL(after, fx, "tdvms.ledger", {{"ledger", ledger}});
    QCOMPARE(after.value()["rows"][0]["state"].toString(),
             QStringLiteral("fetched"));

    // Coverage of the (empty) archives.
    API_CALL(cov, fx, "tdvms.coverage",
             {{"ledger", ledger}, {"ignoreCache", true}});
    QVERIFY(jobEnded(fx, cov.value()["jobId"].toDouble(), str("done")));
    const auto ready = fx.waitEvent(str("tdvms.coverageReady"));
    QVERIFY(ready);
    QCOMPARE(ready->value("coverage")["ledger"].toString(), ledger);
    QCOMPARE(ready->value("coverage")["stations"].toArray().size(), 1);
    API_FAILS(fx, "params.invalid", "tdvms.coverage", {{"ledger", ""}});

    // Without a study nothing is registered and no case is followed.
    API_CALL(reg, fx, "tdvms.registerFolder", {{"dir", root}});
    QCOMPARE(reg.value()["added"].toBool(), false);
    API_CALL(cs, fx, "tdvms.caseStatus", {});
    QCOMPARE(cs.value()["kind"].toString(), QStringLiteral("none"));
    API_CLEAN(fx);
  }

  void fdsnPulls() {
    ApiFixture fx;
    fx.backend->tdvms().setHooks(hooks(false));
    const QString root = fx.tmp.filePath(QStringLiteral("dl"));
    API_CALL(made, fx, "tdvms.newCampaign", {{"root", root}, {"name", "f1"}});
    const QString ledger = made.value()["ledger"].toString();
    API_CALL(defaults, fx, "tdvms.fdsnDefaults", {});
    QCOMPARE(defaults.value()["service"].toString(), tdvms::kKoeri);
    QCOMPARE(defaults.value()["channels"].toString(), QStringLiteral("BH?"));
    API_CALL(set, fx, "tdvms.setFdsnDefaults",
             {{"service", "http://fdsn.invalid"}, {"channels", "HH?"}});
    API_CALL(changed, fx, "tdvms.fdsnDefaults", {});
    QCOMPARE(changed.value()["channels"].toString(), QStringLiteral("HH?"));

    API_CALL(bad, fx, "tdvms.fdsnCheck",
             {{"ledger", ""},
              {"station", "BBB"},
              {"first", "2019-01-01"},
              {"dayAfterLast", "2019-01-04"}});
    QVERIFY(!bad.value()["problem"].toString().isEmpty());
    API_CALL(good, fx, "tdvms.fdsnCheck",
             {{"ledger", ledger},
              {"station", "BBB"},
              {"first", "2019-01-01"},
              {"dayAfterLast", "2019-01-04"}});
    QVERIFY(good.value()["problem"].toString().isEmpty());
    API_FAILS(fx, "tdvms.fdsnInvalid", "tdvms.fdsnFetch",
              {{"ledger", ledger},
               {"station", "BBB"},
               {"first", "2019-01-04"},
               {"dayAfterLast", "2019-01-01"}});

    // Three days pulled from the service in memory.
    API_CALL(pulled, fx, "tdvms.fdsnFetch",
             {{"ledger", ledger},
              {"station", "BBB"},
              {"network", "KO"},
              {"first", "2019-01-01"},
              {"dayAfterLast", "2019-01-04"},
              {"retries", 1}});
    QVERIFY(!pulled.value()["outDir"].toString().isEmpty());
    QVERIFY(jobEnded(fx, pulled.value()["jobId"].toDouble(), str("done")));
    QCOMPARE(*asked_ >= 3, true);
    API_CALL(days, fx, "tdvms.ledger", {{"ledger", ledger}, {"fdsn", true}});
    const QJsonArray rows = days.value()["rows"].toArray();
    QCOMPARE(rows.size(), 3);
    for (const QJsonValue &r : rows)
      QCOMPARE(r["state"].toString(), QStringLiteral("fetched"));
    API_CALL(stopped, fx, "tdvms.stopFdsn", {});
    QCOMPARE(stopped.value()["stopped"].toBool(), false);
    API_CLEAN(fx);
  }

  void theMailboxPasswordNeverComesBack() {
    ApiFixture fx;
    fx.backend->tdvms().setHooks(hooks(false));
    API_CALL(none, fx, "tdvms.mailbox", {});
    QCOMPARE(none.value()["passwordSet"].toBool(), false);
    QCOMPARE(none.value()["complete"].toBool(), false);
    API_CALL(saved, fx, "tdvms.setMailbox",
             {{"host", "imap.example.org"},
              {"user", "someone@example.org"},
              {"password", "secret"},
              {"slots", 3},
              {"notify", "desktop"}});
    QCOMPARE(saved.value()["passwordSet"].toBool(), true);
    QCOMPARE(saved.value()["slots"].toInt(), 3);
    QCOMPARE(strings(saved.value()["notify"]), QStringList{"desktop"});
    QCOMPARE(tdvms::credentials().password, QStringLiteral("secret"));
    // Saved again without a password: the one saved stays.
    API_CALL(again, fx, "tdvms.setMailbox",
             {{"host", "imap.example.org"},
              {"user", "someone@example.org"},
              {"slots", 4},
              {"notify", ""}});
    QCOMPARE(tdvms::credentials().password, QStringLiteral("secret"));
    API_CALL(read, fx, "tdvms.mailbox", {});
    QCOMPARE(read.value()["passwordSet"].toBool(), true);
    QCOMPARE(read.value()["complete"].toBool(), true);
    API_FAILS(fx, "params.invalid", "tdvms.setMailbox", {{"host", "x"}});

    // The login check uses the saved password when none is typed.
    API_FAILS(fx, "tdvms.mailboxIncomplete", "tdvms.checkMailbox",
              {{"host", ""}, {"user", "someone@example.org"}});
    API_CALL(checked, fx, "tdvms.checkMailbox",
             {{"host", "imap.example.org"}, {"user", "someone@example.org"}});
    QVERIFY(jobEnded(fx, checked.value()["jobId"].toDouble(), str("done")));
    API_CALL(wrong, fx, "tdvms.checkMailbox",
             {{"host", "imap.example.org"},
              {"user", "someone@example.org"},
              {"password", "guess"}});
    QVERIFY(jobEnded(fx, wrong.value()["jobId"].toDouble(), str("failed")));
    QCOMPARE(*logins_ >= 2, true);

    // Nothing the API said, answer or event, holds the password.
    for (const auto &e : fx.events)
      QVERIFY2(!QJsonDocument(e.second).toJson().contains("secret"),
               qPrintable(e.first));
    for (const char *m : {"tdvms.mailbox", "tdvms.runState", "tdvms.guide"}) {
      const api::Result r = fx.call(str(m));
      QVERIFY(r.ok());
      QVERIFY(!QJsonDocument(r.value().toObject()).toJson().contains("secret"));
    }
    QVERIFY(QFile::remove(tdvms::credentialsPath()));
    QFile::remove(tdvms::settingsPath());
    API_CLEAN(fx);
  }

  void catalogsAndStationDates() {
    ApiFixture fx;
    fx.backend->tdvms().setHooks(hooks(false));
    API_CALL(stations, fx, "tdvms.stations", {});
    QVERIFY(stations.value().toArray().size() > 100);
    API_CALL(spanned, fx, "tdvms.stations",
             {{"from", "2019-01-01"}, {"to", "2019-01-31"}});
    QCOMPARE(spanned.value().toArray().size(),
             stations.value().toArray().size());
    API_CALL(info, fx, "tdvms.stationDatesInfo", {});
    QVERIFY(info.value()["total"].toInt() > 0);
    QVERIFY(info.value()["known"].toInt() <= info.value()["total"].toInt());

    // The station list from nowhere: the job fails, nothing is replaced.
    API_CALL(cat, fx, "tdvms.refreshCatalogs", {});
    QVERIFY(jobEnded(fx, cat.value()["jobId"].toDouble(), str("failed")));
    // The dates: stopped at once; what was learnt (nothing) is kept.
    API_CALL(dates, fx, "tdvms.refreshStationDates", {{"everything", false}});
    const double id = dates.value()["jobId"].toDouble();
    API_CALL(cancel, fx, "jobs.cancel", {{"id", id}});
    QVERIFY(jobEnded(fx, id));
    QVERIFY(fx.waitEvent(str("tdvms.stationsChanged")));
    QFile::remove(tdvms::stationDatesPath());
    API_CLEAN(fx);
  }

  void theGuideGetsWhatACaseNeeds() {
    ApiFixture fx;
    api::TdvmsService &svc = fx.backend->tdvms();
    svc.setHooks(hooks(true));
    svc.setPortalStations(portalList());
    API_CALL(off, fx, "tdvms.guide", {});
    QCOMPARE(off.value()["mode"].toString(), QStringLiteral("off"));
    QVERIFY(makeStudy(fx));
    API_CALL(idle, fx, "tdvms.guide", {});
    QCOMPARE(idle.value()["mode"].toString(), QStringLiteral("idle"));
    QVERIFY(!idle.value()["hint"].toString().isEmpty());

    // What the Cases page sends for the case.
    API_CALL(request, fx, "cases.waveformRequest", {{"ids", QJsonArray{"a"}}});
    QJsonObject args = request.value()["args"].toObject();
    args.insert(QStringLiteral("stations"), QJsonArray{"AAA", "BBB"});
    API_CALL(guided, fx, "tdvms.setWanted", {{"args", args}});
    QCOMPARE(guided.value()["mode"].toString(), QStringLiteral("case"));
    QVERIFY(guided.value()["title"].toString().contains("Case A"));
    const QJsonArray rows = guided.value()["rows"].toArray();
    QCOMPARE(rows.size(), 2);
    QCOMPARE(rows[0]["code"].toString(), QStringLiteral("AAA"));
    QCOMPARE(rows[0]["source"].toString(), QStringLiteral("portal"));
    QCOMPARE(rows[1]["source"].toString(), QStringLiteral("fdsn"));
    QVERIFY(rows[0]["haveText"].toString().startsWith("4 of 14"));
    QCOMPARE(rows[1]["fdsnDays"].toArray().size(), 14);
    QVERIFY(guided.value()["blocked"].toString().isEmpty());
    QVERIFY(fx.waitEvent(str("tdvms.guideChanged")));
    API_FAILS(fx, "params.invalid", "tdvms.setWanted", {});
    API_CALL(wanted, fx, "tdvms.wanted", {});
    QCOMPARE(strings(wanted.value()["stations"]), (QStringList{"AAA", "BBB"}));
    QCOMPARE(wanted.value()["first"].toString(), QStringLiteral("2019-03-20"));
    QCOMPARE(wanted.value()["caseName"].toString(), QStringLiteral("Case A"));

    // The user knows better, and changes it back.
    API_CALL(leftOut, fx, "tdvms.setSource",
             {{"station", "AAA"}, {"source", "none"}});
    QCOMPARE(leftOut.value()["rows"][0]["state"].toString(),
             QStringLiteral("left out"));
    API_FAILS(fx, "params.invalid", "tdvms.setSource",
              {{"station", "AAA"}, {"source", "pigeon"}});
    API_CALL(back, fx, "tdvms.setSource",
             {{"station", "AAA"}, {"source", "portal"}});
    // A station clicked on the map joins, and leaves again.
    API_CALL(joined, fx, "tdvms.toggleWanted", {{"code", "CCC"}});
    QCOMPARE(joined.value()["added"].toBool(), true);
    API_CALL(three, fx, "tdvms.guide", {});
    QCOMPARE(three.value()["rows"].toArray().size(), 3);
    API_CALL(left, fx, "tdvms.toggleWanted", {{"code", "CCC"}});
    QCOMPARE(left.value()["added"].toBool(), false);
    API_CALL(two, fx, "tdvms.setStations",
             {{"stations", QJsonArray{"AAA", "BBB"}}});
    QCOMPARE(two.value()["rows"].toArray().size(), 2);

    // One step: the requests written, the folders registered, the
    // transfers run.
    API_CALL(went, fx, "tdvms.download", {});
    QCOMPARE(went.value()["portalRequests"].toInt(), 1);
    QCOMPARE(went.value()["fdsnDays"].toInt(), 14);
    QVERIFY(fx.waitEvent(str("tdvms.downloadChanged")));
    QVERIFY(QTest::qWaitFor([&svc] { return !svc.guideRunning(); }, 30000));
    API_CALL(done, fx, "tdvms.guide", {});
    QVERIFY2(done.value()["finished"].toString().startsWith("Finished"),
             qPrintable(done.value()["finished"].toString()));
    QVERIFY(!done.value()["download"].toString().isEmpty());
    QCOMPARE(*portalRuns_ >= 1, true);
    // Nothing more to ask for: the same step says so.
    API_FAILS(fx, "tdvms.blocked", "tdvms.download", {});
    API_CALL(retry, fx, "tdvms.retry", {});
    QVERIFY(QTest::qWaitFor([&svc] { return !svc.guideRunning(); }, 30000));
    API_CALL(stop, fx, "tdvms.stop", {});
    API_CALL(status, fx, "tdvms.caseStatus", {});
    QVERIFY(!status.value()["kind"].toString().isEmpty());

    // The active case, as the Cases page would send it.
    API_CALL(follow, fx, "tdvms.followActive", {});
    if (follow.value()["followed"].toBool()) {
      API_CALL(followed, fx, "tdvms.guide", {});
      QCOMPARE(followed.value()["caseName"].toString(),
               QStringLiteral("Case A"));
    }
    API_CALL(clear, fx, "tdvms.clearWanted", {});
    API_CALL(emptyWanted, fx, "tdvms.wanted", {});
    QVERIFY(emptyWanted.value()["stations"].toArray().isEmpty());
    API_CALL(dismissed, fx, "tdvms.dismiss", {});
    API_CALL(after, fx, "tdvms.guide", {});
    QCOMPARE(after.value()["mode"].toString(), QStringLiteral("idle"));

    // A download folder of the study's.
    API_CALL(reg, fx, "tdvms.registerFolder",
             {{"dir", fx.tmp.filePath(QStringLiteral("elsewhere"))}});
    QCOMPARE(reg.value()["added"].toBool(), true);
    API_CLEAN(fx);
  }
};

QTEST_GUILESS_MAIN(TstApiTdvms)
#include "tst_api_tdvms.moc"
