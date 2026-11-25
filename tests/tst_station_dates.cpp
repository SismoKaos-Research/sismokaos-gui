// Operating dates of stations (src/tdvms/stationdates.*): reading them,
// what they say of a span, the wording, and the refresh from AFAD's station
// page against a stand-in for it.
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest>

#include "modules/study/casedialogs.h"
#include "study/study.h"
#include "tdvms/catalog.h"
#include "tdvms/settings.h"
#include "tdvms/stationdates.h"

using namespace skg;
using namespace skg::tdvms;

static void initResources() { Q_INIT_RESOURCE(data); }

namespace {

QDate d(int y, int m, int day) { return QDate(y, m, day); }

// The station page: a session cookie first, then the list, then one detail
// per id. `fail` ids answer 500; without a visit everything answers 401.
class Page : public Http {
public:
  int visits = 0, lists = 0;
  QList<int> details;
  QList<int> fail;
  bool expireOnce = false;

  HttpResult get(const QUrl &url, int) override {
    HttpResult r;
    if (url.path() == QLatin1String("/Session/Init")) {
      ++visits;
      visited_ = true;
      r.status = 204;
    } else {
      r.status = 404;
    }
    return r;
  }
  HttpResult postJson(const QUrl &url, const QByteArray &json, int,
                      const QMap<QString, QString> &) override {
    HttpResult r;
    if (!visited_) {
      r.status = 401;
      return r;
    }
    if (url.path() == QLatin1String("/Station/GetStations")) {
      ++lists;
      r.status = 200;
      r.body = R"({"stations":[
        {"id":1,"code":"AAA","fdsn":"TU","startDate":null,"stopDate":null},
        {"id":2,"code":"BBB","fdsn":"TU","startDate":null,"stopDate":null},
        {"id":3,"code":"BBB","fdsn":"TU","startDate":null,"stopDate":null},
        {"id":4,"code":"509","fdsn":"TK","startDate":null,"stopDate":null},
        {"id":5,"code":"ZZZ","fdsn":"IU","startDate":null,"stopDate":null},
        {"id":6,"code":"CCC","fdsn":"KO","startDate":null,"stopDate":null}
      ],"cql":null})";
      return r;
    }
    if (url.path() == QLatin1String("/Station/GetStationDetailFromId")) {
      const int id = json.trimmed().toInt();
      if (expireOnce) {
        expireOnce = false;
        visited_ = false;
        r.status = 401;
        return r;
      }
      details << id;
      if (fail.contains(id)) {
        r.status = 500;
        return r;
      }
      static const QHash<int, QPair<QString, QString>> when = {
          {1, {"2008-06-13T00:00:00", "9999-12-31T00:00:00"}},
          {2, {"1995-01-01T00:00:00", "2001-03-04T10:00:00"}},
          {3, {"2010-05-06T00:00:00", "9999-12-31T00:00:00"}},
          {4, {"2015-02-03T00:00:00", "2020-01-01T00:00:00"}},
          {6, {"", ""}}};
      QJsonObject o;
      o["id"] = id;
      o["sensorTypeEng"] = id == 4 ? "Acceleration" : "Velocity";
      const auto w = when.value(id);
      o["startDate"] = w.first.isEmpty() ? QJsonValue() : QJsonValue(w.first);
      o["stopDate"] = w.second.isEmpty() ? QJsonValue() : QJsonValue(w.second);
      r.status = 200;
      r.body = QJsonDocument(o).toJson();
      return r;
    }
    r.status = 404;
    return r;
  }
  HttpResult postBody(const QUrl &, const QByteArray &, int,
                      const QMap<QString, QString> &) override {
    return {};
  }
  HttpResult getToDevice(const QUrl &, QIODevice *, int,
                         const std::function<bool()> &) override {
    return {};
  }

private:
  bool visited_ = false;
};

void write(const QString &path, const QByteArray &data) {
  QDir().mkpath(QFileInfo(path).absolutePath());
  QFile f(path);
  QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
  f.write(data);
}

QByteArray shipped() {
  QFile res(":/tdvms/data/station_dates.csv");
  return res.open(QIODevice::ReadOnly) ? res.readAll() : QByteArray();
}

} // namespace

class TstStationDates : public QObject {
  Q_OBJECT
private slots:
  void initTestCase();
  void init();
  void readsTheList();
  void againstASpan();
  void twoPeriods();
  void wording();
  void shippedListIsThere();
  void refreshAsksOncePerStation();
  void refreshKeepsWhatItHas();
  void refreshSurvivesFailuresAndAStop();
  void aSessionThatRanOutIsStartedAgain();
  void anAnswerWithoutStationsIsAnError();
  void aCaseDoesNotStartWithAStationThatWasNotThere();

private:
  QTemporaryDir env_;
};

void TstStationDates::initTestCase() {
  initResources();
  QVERIFY(env_.isValid());
  qputenv("XDG_CONFIG_HOME", env_.filePath("config").toUtf8());
  qputenv("APPDATA", env_.filePath("config").toUtf8());
  QVERIFY(configDir().startsWith(env_.path()));
}

void TstStationDates::init() {
  // The list in use: four stations, one of them not on the page.
  write(stationsPath(), "code,network,latitude,longitude,devices\n"
                        "AAA,TU,39,35,H\nBBB,TU,39,36,H\n0509,TK,39,37,N\n"
                        "QQQ,KO,40,29,H\nCCC,KO,40,30,H\n");
  QFile::remove(stationDatesPath());
  StationDates::reload();
}

void TstStationDates::readsTheList() {
  const StationDates s = StationDates::parse(
      "network,code,opened,closed,sensor\n"
      "TU,FRT,2008-06-13,2026-07-27,Velocity\r\n"
      "TU,NEW,2019-08-01,,Velocity\n"
      "KO,NEW,2001-01-01,2005-01-01,\n"
      "TU,BAD,,,Velocity\n"
      "short,line\n");
  QCOMPARE(s.stations(), 3);
  QCOMPARE(s.periods("FRT", "TU").size(), 1);
  QCOMPARE(s.periods("FRT", "TU").first().opened, d(2008, 6, 13));
  QCOMPARE(s.periods("FRT", "TU").first().closed, d(2026, 7, 27));
  QCOMPARE(s.periods("FRT", "TU").first().sensor, QStringLiteral("Velocity"));
  QVERIFY(!s.periods("NEW", "TU").first().closed.isValid());
  // Without a network: every network that has the code, oldest first.
  QCOMPARE(s.periods("NEW").size(), 2);
  QCOMPARE(s.periods("NEW").first().opened, d(2001, 1, 1));
  QVERIFY(!s.known("BAD"));
  QVERIFY(!s.known("FRT", "KO"));
  // Not a list at all.
  QVERIFY(StationDates::parse("code,latitude\nFRT,38\n").isEmpty());
  QVERIFY(StationDates::parse({}).isEmpty());
}

void TstStationDates::againstASpan() {
  const StationDates s = StationDates::parse(
      "network,code,opened,closed,sensor\n"
      "TU,OLD,1995-01-01,2001-03-04,\n"
      "TU,NEW,2019-08-01,,\n");
  QCOMPARE(s.during("XXX", d(2020, 1, 1), d(2020, 2, 1)), Operating::Unknown);
  QCOMPARE(s.during("NEW", d(2020, 1, 1), d(2020, 2, 1)), Operating::Whole);
  QCOMPARE(s.during("NEW", d(2019, 8, 1), d(2019, 8, 1)), Operating::Whole);
  QCOMPARE(s.during("NEW", d(2019, 1, 1), d(2019, 12, 1)), Operating::Part);
  QCOMPARE(s.during("NEW", d(2019, 1, 1), d(2019, 7, 31)), Operating::None);
  QCOMPARE(s.during("OLD", d(2001, 3, 4), d(2001, 3, 4)), Operating::Whole);
  QCOMPARE(s.during("OLD", d(2001, 3, 5), d(2001, 4, 1)), Operating::None);
  QCOMPARE(s.during("OLD", d(2001, 1, 1), d(2001, 4, 1)), Operating::Part);
  QCOMPARE(s.during("OLD", d(1990, 1, 1), d(1994, 12, 31)), Operating::None);
  QVERIFY(s.mayHaveData("XXX", d(2000, 1, 1))); // nothing known: not ruled out
  QVERIFY(s.mayHaveData("OLD", d(2000, 1, 1)));
  QVERIFY(!s.mayHaveData("OLD", d(2010, 1, 1)));
  QCOMPARE(s.during("OLD", QDate(), d(2001, 1, 1)), Operating::Unknown);
}

void TstStationDates::twoPeriods() {
  // Closed, and opened again years later.
  const StationDates s = StationDates::parse(
      "network,code,opened,closed,sensor\n"
      "TU,ERZM,2010-05-06,,Velocity\n"
      "TU,ERZM,1995-01-01,2001-03-04,Velocity\n");
  QCOMPARE(s.periods("ERZM").size(), 2);
  QCOMPARE(s.periods("ERZM").first().opened, d(1995, 1, 1));
  QCOMPARE(s.during("ERZM", d(2005, 1, 1), d(2005, 12, 31)), Operating::None);
  QCOMPARE(s.during("ERZM", d(2000, 1, 1), d(2000, 12, 31)), Operating::Whole);
  QCOMPARE(s.during("ERZM", d(2000, 1, 1), d(2011, 1, 1)), Operating::Part);
  const OperatingPeriod e = s.extent("ERZM");
  QCOMPARE(e.opened, d(1995, 1, 1));
  QVERIFY(!e.closed.isValid()); // still operating
  QVERIFY(!s.extent("XXX").opened.isValid());
}

void TstStationDates::wording() {
  write(stationDatesPath(), "network,code,opened,closed,sensor\n"
                            "TU,OLD,1995-01-01,2001-03-04,\n"
                            "TU,NEW,2019-08-01,,\n"
                            "TU,ERZM,2010-05-06,,\n"
                            "TU,ERZM,1995-01-01,2001-03-04,\n");
  StationDates::reload();
  QCOMPARE(operatingNote("NEW", d(2020, 1, 1), d(2020, 2, 1)), QString());
  QCOMPARE(operatingNote("XXX", d(2020, 1, 1), d(2020, 2, 1)), QString());
  QCOMPARE(operatingNote("NEW", d(2011, 1, 1), d(2011, 10, 23)),
           QStringLiteral("not operating in the span: opened 2019-08-01"));
  QCOMPARE(operatingNote("OLD", d(2011, 1, 1), d(2011, 10, 23)),
           QStringLiteral("not operating in the span: closed 2001-03-04"));
  QCOMPARE(operatingNote("ERZM", d(2005, 1, 1), d(2005, 2, 1)),
           QStringLiteral("not operating in the span"));
  QCOMPARE(operatingNote("NEW", d(2019, 1, 1), d(2019, 12, 1)),
           QStringLiteral("opened 2019-08-01, part way into the span"));
  QCOMPARE(operatingNote("OLD", d(2001, 1, 1), d(2001, 12, 1)),
           QStringLiteral("closed 2001-03-04, before the span ends"));
  QCOMPARE(operatingRange("OLD"), QStringLiteral("1995-01-01 – 2001-03-04"));
  QCOMPARE(operatingRange("NEW"), QStringLiteral("since 2019-08-01"));
  QCOMPARE(operatingRange("XXX"), QString());
  QCOMPARE(afadCode("509"), QStringLiteral("0509"));
  QCOMPARE(afadCode("0509"), QStringLiteral("0509"));
  QCOMPARE(afadCode("FRT"), QStringLiteral("FRT"));
}

void TstStationDates::shippedListIsThere() {
  // No copy of the user's: the list that comes with the application.
  const StationDates s = StationDates::load();
  QVERIFY2(s.stations() > 500, qPrintable(QString::number(s.stations())));
  // Every row is of a station the shipped list has.
  QFile res(":/tdvms/data/stations.csv");
  QVERIFY(res.open(QIODevice::ReadOnly));
  int dated = 0;
  for (const CatalogStation &st : parseStations(res.readAll()))
    dated += s.known(st.code, st.network) ? 1 : 0;
  QCOMPARE(dated, s.stations());
}

void TstStationDates::refreshAsksOncePerStation() {
  write(stationDatesPath(), "network,code,opened,closed,sensor\n"
                            "KO,QQQ,2000-01-01,,Velocity\n");
  StationDates::reload();
  Page page;
  QStringList seen;
  const DatesRefresh r = refreshStationDates(
      page, true, 0,
      [&](int, int of, const QString &st) {
        QCOMPARE(of, 5);
        if (!st.isEmpty())
          seen << st;
      });
  QCOMPARE(page.visits, 1);
  QCOMPARE(page.lists, 1);
  // The four of ours the page lists (BBB twice), not the IU one.
  QCOMPARE(page.details, (QList<int>{1, 2, 3, 4, 6}));
  QCOMPARE(seen.size(), 5);
  QCOMPARE(r.asked, 5);
  QCOMPARE(r.failed, 0);
  QCOMPARE(r.notListed, 1); // QQQ
  QCOMPARE(r.learned, 3);   // AAA, BBB, 0509; CCC has no dates on the page
  const StationDates &s = StationDates::shared();
  QCOMPARE(s.periods("AAA", "TU").size(), 1);
  QCOMPARE(s.periods("AAA", "TU").first().opened, d(2008, 6, 13));
  QVERIFY(!s.periods("AAA", "TU").first().closed.isValid()); // 9999: open
  QCOMPARE(s.periods("BBB", "TU").size(), 2);
  QCOMPARE(s.periods("BBB", "TU").first().closed, d(2001, 3, 4));
  // Under our spelling of the code.
  QCOMPARE(s.periods("0509", "TK").first().sensor,
           QStringLiteral("Acceleration"));
  QVERIFY(!s.known("CCC"));
  // What the page does not list keeps the dates it had.
  QCOMPARE(s.periods("QQQ", "KO").first().opened, d(2000, 1, 1));
  QVERIFY(QFile::exists(stationDatesPath()));
}

void TstStationDates::refreshKeepsWhatItHas() {
  write(stationDatesPath(), "network,code,opened,closed,sensor\n"
                            "TU,AAA,1990-01-01,,Velocity\n");
  StationDates::reload();
  Page page;
  const DatesRefresh r = refreshStationDates(page, false, 0);
  // AAA is known: not asked for again, and not changed.
  QCOMPARE(page.details, (QList<int>{2, 3, 4, 6}));
  QCOMPARE(r.learned, 2);
  QCOMPARE(StationDates::shared().periods("AAA", "TU").first().opened,
           d(1990, 1, 1));
  // A second run asks only for the one that still has none.
  Page again;
  refreshStationDates(again, false, 0);
  QCOMPARE(again.details, (QList<int>{6}));
}

void TstStationDates::refreshSurvivesFailuresAndAStop() {
  Page page;
  page.fail = {2};
  DatesRefresh r = refreshStationDates(page, true, 0);
  QCOMPARE(r.failed, 1);
  QVERIFY(StationDates::shared().known("AAA"));
  // BBB's other record answered.
  QCOMPARE(StationDates::shared().periods("BBB", "TU").size(), 1);
  QVERIFY(StationDates::shared().known("0509"));

  QFile::remove(stationDatesPath());
  StationDates::reload();
  Page stopped;
  int calls = 0;
  r = refreshStationDates(stopped, true, 0, {}, [&] { return ++calls > 2; });
  QVERIFY(r.stopped);
  QCOMPARE(r.asked, 2);
  QCOMPARE(stopped.details, (QList<int>{1, 2}));
  QVERIFY(StationDates::shared().known("AAA"));
  // What was not reached keeps the dates it came with, if any.
  QCOMPARE(StationDates::shared().periods("0509", "TK").size(),
           StationDates::parse(shipped()).periods("0509", "TK").size());
}

void TstStationDates::aSessionThatRanOutIsStartedAgain() {
  Page page;
  page.expireOnce = true;
  const DatesRefresh r = refreshStationDates(page, true, 0);
  QCOMPARE(page.visits, 2);
  QCOMPARE(r.failed, 0);
  QVERIFY(StationDates::shared().known("AAA"));
}

void TstStationDates::anAnswerWithoutStationsIsAnError() {
  class Empty : public Page {
  public:
    HttpResult postJson(const QUrl &, const QByteArray &, int,
                        const QMap<QString, QString> &) override {
      HttpResult r;
      r.status = 200;
      r.body = "<html>maintenance</html>";
      return r;
    }
  } page;
  QVERIFY_EXCEPTION_THROWN(refreshStationDates(page, true, 0),
                           std::runtime_error);
  QVERIFY(!QFile::exists(stationDatesPath()));
}

void TstStationDates::aCaseDoesNotStartWithAStationThatWasNotThere() {
  write(stationDatesPath(), "network,code,opened,closed,sensor\n"
                            "TU,NEW,2019-08-01,,Velocity\n"
                            "TU,OLD,1995-01-01,2001-03-04,Velocity\n");
  StationDates::reload();
  study::Study s;
  s.dir = env_.filePath("study");
  QVERIFY(QDir().mkpath(s.dir));
  QList<study::StationRef> near;
  for (const char *code : {"NEW", "OLD", "ANY", "TOO"}) {
    study::StationRef r;
    r.code = QString::fromLatin1(code);
    near << r;
  }
  const auto t = [](int y, int m, int day) {
    return QDateTime(QDate(y, m, day), QTime(12, 0), QTimeZone::UTC);
  };
  // 2011: one not yet opened, one long closed. Nothing is here of any of
  // them, so the nearest that can have data are offered.
  QCOMPARE(skg::stationsToStartWith(s, near, t(2011, 1, 1), t(2011, 10, 23), 3),
           (QStringList{QStringLiteral("ANY"), QStringLiteral("TOO")}));
  QVERIFY(!skg::operatingIn(near[0], t(2011, 1, 1), t(2011, 10, 23)));
  QVERIFY(skg::operatingIn(near[2], t(2011, 1, 1), t(2011, 10, 23)));
  QCOMPARE(skg::waveformNote(s, near[0], t(2011, 1, 1), t(2011, 10, 23)),
           QStringLiteral("⚠ not operating in the span: opened 2019-08-01"));
  QCOMPARE(skg::waveformNote(s, near[1], t(2011, 1, 1), t(2011, 10, 23)),
           QStringLiteral("⚠ not operating in the span: closed 2001-03-04"));
  QCOMPARE(skg::waveformNote(s, near[2], t(2011, 1, 1), t(2011, 10, 23)),
           QStringLiteral("not found"));
  // 2020: NEW is there throughout and comes first again.
  QCOMPARE(skg::stationsToStartWith(s, near, t(2020, 1, 1), t(2020, 6, 1), 2),
           (QStringList{QStringLiteral("NEW"), QStringLiteral("ANY")}));
  QCOMPARE(skg::waveformNote(s, near[0], t(2020, 1, 1), t(2020, 6, 1)),
           QStringLiteral("not found"));
  // Opened part way: offered, and the row says from when.
  QCOMPARE(skg::waveformNote(s, near[0], t(2019, 1, 1), t(2019, 12, 1)),
           QStringLiteral("not found — opened 2019-08-01, part way into the "
                          "span"));
  // The span ends where the earthquake is: a station opened that very day
  // at midnight has the hours before it.
  QVERIFY(skg::operatingIn(near[0], t(2019, 1, 1), t(2019, 8, 1)));
  QVERIFY(!skg::operatingIn(near[0], t(2019, 1, 1),
                            QDateTime(QDate(2019, 8, 1), QTime(0, 0),
                                      QTimeZone::UTC)));
}

QTEST_MAIN(TstStationDates)
#include "tst_station_dates.moc"
