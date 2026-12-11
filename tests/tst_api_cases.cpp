// cases.*: every method of the cases service through the dispatcher, with
// its answers and events checked against what the API declares
// (apitest.h): cases by hand and from the catalogue, reference dates, the
// study's inputs, the waveform folders and their scan, the disk and the
// coverage. Runs without a QGuiApplication: the API must not need one.
#include <QDataStream>
#include <QDir>
#include <QFile>
#include <QTimeZone>
#include <QtTest>

#include "api/backend.h"
#include "api/casesservice.h"
#include "apitest.h"
#include "study/store.h"
#include "tdvms/http.h"

using namespace skg;

// The built-in station and earthquake lists (a resource of a static library).
static void initResources() { Q_INIT_RESOURCE(data); }

namespace {

QString str(const char *s) { return QString::fromUtf8(s); }

// A service that answers nothing: downloads fail at once, and no test goes
// out on the network.
class DeadHttp : public tdvms::Http {
public:
  tdvms::HttpResult get(const QUrl &, int) override { return dead(); }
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
};

// One 512-byte miniSEED 2 record of 12 hours at 1 Hz (the header is what
// the scan reads).
QByteArray halfDay(const QDateTime &start, const QByteArray &sta,
                   const QByteArray &cha) {
  QByteArray r;
  QDataStream s(&r, QIODevice::WriteOnly);
  s.setByteOrder(QDataStream::BigEndian);
  s.writeRawData("000001D ", 8);
  s.writeRawData(sta.leftJustified(5, ' ').constData(), 5);
  s.writeRawData("  ", 2);
  s.writeRawData(cha.constData(), 3);
  s.writeRawData("TU", 2);
  s << quint16(start.date().year()) << quint16(start.date().dayOfYear())
    << quint8(start.time().hour()) << quint8(0) << quint8(0) << quint8(0)
    << quint16(0);
  s << quint16(43200) << qint16(1) << qint16(1);
  s << quint8(0) << quint8(0) << quint8(0) << quint8(1);
  s << qint32(0) << quint16(64) << quint16(48);
  s << quint16(1000) << quint16(0) << quint8(11) << quint8(1) << quint8(9)
    << quint8(0);
  return r.leftJustified(512, '\0');
}

// `count` days of E, N and Z of a station from `first` on.
bool writeDays(const QString &path, const QString &station,
               const QDateTime &first, int count) {
  QDir().mkpath(QFileInfo(path).absolutePath());
  QFile f(path);
  if (!f.open(QIODevice::WriteOnly))
    return false;
  for (int d = 0; d < count; ++d)
    for (const char *cha : {"HHE", "HHN", "HHZ"})
      for (int half = 0; half < 2; ++half)
        f.write(halfDay(first.addDays(d).addSecs(half * 43200),
                        station.toLatin1(), cha));
  return true;
}

QStringList strings(const QJsonValue &v) {
  QStringList out;
  for (const QJsonValue &x : v.toArray())
    out << x.toString();
  return out;
}

} // namespace

class TstApiCases : public QObject {
  Q_OBJECT

private:
  // A study with the synthetic catalogue as its own.
  static QString makeStudy(ApiFixture &fx) {
    const QString dir = fx.tmp.filePath(QStringLiteral("study"));
    if (!fx.call(str("study.create"), {{"dir", dir}, {"name", "Cases"}}).ok())
      return {};
    const QString csv = QDir(dir).filePath(QStringLiteral("catalog.csv"));
    if (!QFile::copy(str(SKG_TEST_DATA "/cbi/synthetic_catalog.csv"), csv))
      return {};
    if (!fx.call(str("cases.inputs.setCatalog"), {{"path", csv}}).ok())
      return {};
    return dir;
  }

  // The largest earthquake of the catalogue as a case; its id.
  static QString addLargest(ApiFixture &fx) {
    const api::Result found = fx.call(str("cases.pick.search"),
                                      {{"minMagnitude", 5.0}, {"limit", 1}});
    if (!found.ok())
      return {};
    const int index =
        found.value()["events"].toArray().first()["index"].toInt();
    const api::Result added = fx.call(
        str("cases.pick.add"),
        {{"events", QJsonArray{index}}, {"spanDays", 270}, {"nearestN", 0}});
    return added.ok() ? added.value().toArray().first().toString() : QString();
  }

  static bool waitScan(ApiFixture &fx) {
    return QTest::qWaitFor(
        [&fx] {
          const api::Result r = fx.call(str("cases.scan.state"));
          return r.ok() && !r.value()["running"].toBool();
        },
        30000);
  }

private slots:
  void initTestCase() { initResources(); }

  void needsAStudy() {
    ApiFixture fx;
    API_FAILS(fx, "study.notOpen", "cases.list", {});
    API_FAILS(fx, "study.notOpen", "cases.inputs.get", {});
    API_FAILS(fx, "study.notOpen", "cases.pick.search", {});
    API_FAILS(fx, "study.notOpen", "cases.inputs.waveStations", {});
    API_FAILS(fx, "study.notOpen", "cases.inputs.skippedFiles", {});
    API_FAILS(fx, "study.notOpen", "cases.remove", {{"ids", QJsonArray{"x"}}});
    API_FAILS(fx, "study.notOpen", "cases.disk.list", {});
    API_FAILS(fx, "params.invalid", "cases.detail", {});
    API_CLEAN(fx);
  }

  void casesByHand() {
    ApiFixture fx;
    QVERIFY(!makeStudy(fx).isEmpty());
    API_CALL(free, fx, "cases.freeId", {{"name", "Sivrice (Elazığ) 2020"}});
    QCOMPARE(free.value()["id"].toString(),
             QStringLiteral("sivrice-elazig-2020"));

    // Added by hand: the id is made from the name.
    const QJsonObject quake{{"name", "Sivrice (Elazığ) 2020"},
                            {"time", "2020-01-24T17:55:11Z"},
                            {"lat", 38.36},
                            {"lon", 39.06},
                            {"depthKm", 8.0},
                            {"magnitude", 6.8},
                            {"spanDays", 365}};
    API_CALL(added, fx, "cases.add", {{"cases", QJsonArray{quake}}});
    QCOMPARE(strings(added.value()), QStringList{"sivrice-elazig-2020"});
    QVERIFY(fx.waitEvent("study.changed"));
    API_FAILS(fx, "params.invalid", "cases.add", {{"cases", QJsonArray{}}});
    API_FAILS(fx, "params.invalid", "cases.add",
              {{"cases", QJsonArray{QJsonObject{{"lat", "north"}}}}});

    API_CALL(list, fx, "cases.list", {});
    QCOMPARE(list.value().toArray().size(), 1);
    QCOMPARE(list.value()[0]["stations"].toInt(), 0);
    QCOMPARE(list.value()[0]["runsTotal"].toInt(), 0);

    // The stations round the epicentre, nearest first, none ticked.
    const QString id = QStringLiteral("sivrice-elazig-2020");
    API_CALL(detail, fx, "cases.detail", {{"id", id}});
    const QJsonArray candidates = detail.value()["candidates"].toArray();
    QVERIFY(candidates.size() >= 3);
    QVERIFY(candidates.size() <= study::kStationCandidates);
    QVERIFY(!candidates[0]["ticked"].toBool());
    QVERIFY(candidates[0]["coverage"].isNull());
    const QString near0 = candidates[0]["station"]["code"].toString();
    const QString near1 = candidates[1]["station"]["code"].toString();
    QVERIFY(candidates[0]["station"]["distanceKm"].toDouble() <=
            candidates[1]["station"]["distanceKm"].toDouble());
    API_CALL(byDistance, fx, "cases.detail",
             {{"id", id}, {"order", "distance"}});
    QCOMPARE(byDistance.value()["candidates"].toArray().size(),
             candidates.size());
    API_FAILS(fx, "notFound", "cases.detail", {{"id", "nowhere"}});

    // Edited: a name, a zone, a span, two stations.
    API_CALL(edited, fx, "cases.edit",
             {{"id", id},
              {"name", "Sivrice"},
              {"zone", "fault"},
              {"zoneKm", 25.0},
              {"spanDays", 200},
              {"stations", QJsonArray{near1, near0}}});
    QCOMPARE(edited.value()["name"].toString(), QStringLiteral("Sivrice"));
    QCOMPARE(edited.value()["zone"]["kind"].toString(),
             QStringLiteral("fault"));
    QCOMPARE(edited.value()["zone"]["bufferKm"].toDouble(), 25.0);
    QCOMPARE(edited.value()["spanDays"].toInt(), 200);
    const QJsonArray ticked = edited.value()["stations"].toArray();
    QCOMPARE(ticked.size(), 2);
    QCOMPARE(ticked[0]["code"].toString(), near1); // in the order given
    API_FAILS(fx, "notFound", "cases.edit", {{"id", "nowhere"}, {"name", "x"}});
    API_FAILS(fx, "params.invalid", "cases.edit",
              {{"id", id}, {"zone", "square"}});
    API_FAILS(fx, "params.invalid", "cases.edit",
              {{"id", id}, {"spanDays", 0}});

    // A folder of its own for a ticked station, and back.
    API_CALL(
        own, fx, "cases.setStationFolder",
        {{"id", id}, {"station", near0}, {"path", fx.tmp.filePath("own")}});
    QVERIFY(!fx.backend->store()
                 ->study()
                 .findCase(id)
                 ->stations[1]
                 .dataDir.isEmpty());
    API_CALL(back, fx, "cases.setStationFolder",
             {{"id", id}, {"station", near0}, {"path", ""}});
    QVERIFY(fx.backend->store()
                ->study()
                .findCase(id)
                ->stations[1]
                .dataDir.isEmpty());
    API_FAILS(fx, "notFound", "cases.setStationFolder",
              {{"id", id}, {"station", "NOPE"}, {"path", ""}});

    // What the Data page would be sent.
    API_CALL(request, fx, "cases.waveformRequest", {{"ids", QJsonArray{id}}});
    const QJsonObject args = request.value()["args"].toObject();
    QCOMPARE(strings(args["stations"]), (QStringList{near1, near0}));
    QCOMPARE(args["requests"].toArray().size(), 1);
    QCOMPARE(args["lat"].toDouble(), 38.36);
    API_FAILS(fx, "notFound", "cases.waveformRequest",
              {{"ids", QJsonArray{"nowhere"}}});

    // Copies, spans and the station rule for several at once.
    API_CALL(copy, fx, "cases.duplicate", {{"id", id}});
    const QString copyId = copy.value()["id"].toString();
    QVERIFY(copyId != id);
    QCOMPARE(fx.backend->store()->study().cases[1].id, copyId);
    API_FAILS(fx, "notFound", "cases.duplicate", {{"id", "nowhere"}});
    API_CALL(span, fx, "cases.setSpan",
             {{"ids", QJsonArray{id, copyId}}, {"days", 100}});
    QCOMPARE(fx.backend->store()->study().cases[1].spanDays, 100);
    API_FAILS(fx, "params.invalid", "cases.setSpan",
              {{"ids", QJsonArray{id}}, {"days", 0}});
    API_CALL(rule, fx, "cases.applyStationRule",
             {{"ids", QJsonArray{copyId}}, {"n", 2}, {"km", 150.0}});
    QVERIFY(fx.backend->store()->study().findCase(copyId)->stations.size() <=
            2);
    API_FAILS(fx, "params.invalid", "cases.applyStationRule",
              {{"ids", QJsonArray{}}, {"n", 2}, {"km", 150.0}});
    // No station near it has waveforms: nothing to tick.
    API_FAILS(fx, "cases.noStationWithData", "cases.tickNearest", {{"id", id}});

    // Removed, listed, put back with its own id.
    API_CALL(runs, fx, "cases.finishedRuns", {{"ids", QJsonArray{id, copyId}}});
    QCOMPARE(runs.value()["count"].toInt(), 0);
    QCOMPARE(runs.value()["names"].toArray().size(), 2);
    const qsizetype before = fx.events.size();
    API_CALL(gone, fx, "cases.remove", {{"ids", QJsonArray{id}}});
    QVERIFY(fx.waitEvent("cases.removedChanged", 1000, {}, before));
    QVERIFY(!fx.backend->store()->study().findCase(id));
    API_CALL(removed, fx, "cases.removed", {});
    QCOMPARE(removed.value().toArray().size(), 1);
    QCOMPARE(removed.value()[0]["id"].toString(), id);
    QCOMPARE(removed.value()[0]["position"].toInt(), 0);
    API_FAILS(fx, "notFound", "cases.remove", {{"ids", QJsonArray{"nowhere"}}});
    API_CALL(restored, fx, "cases.restore", {{"index", 0}});
    QCOMPARE(restored.value()["id"].toString(), id);
    QCOMPARE(fx.backend->store()->study().cases[0].id, id);
    API_FAILS(fx, "notFound", "cases.restore", {{"index", 0}});
    API_CLEAN(fx);
  }

  void referenceDates() {
    ApiFixture fx;
    QVERIFY(!makeStudy(fx).isEmpty());
    const QString quake = addLargest(fx);
    QVERIFY(!quake.isEmpty());
    // At coordinates of its own: the nearest stations offered.
    API_CALL(plan, fx, "cases.reference.plan",
             {{"time", "2016-06-01T00:00:00Z"},
              {"lat", 38.4},
              {"lon", 39.0},
              {"spanDays", 200}});
    QCOMPARE(plan.value()["case"]["reference"].toBool(), true);
    QCOMPARE(plan.value()["case"]["name"].toString(),
             QStringLiteral("Reference"));
    QVERIFY(!plan.value()["candidates"].toArray().isEmpty());
    // Borrowing an earthquake's place: inside its span it is no quiet
    // reference, and that is said.
    const QDateTime t =
        fx.backend->store()->study().findCase(quake)->time.addDays(-10);
    API_CALL(overlap, fx, "cases.reference.plan",
             {{"name", "Too close"},
              {"time", t.toString(Qt::ISODate)},
              {"placeOf", quake},
              {"ticked", QJsonArray{}}});
    bool said = false;
    for (const QString &n : strings(overlap.value()["notes"]))
      said = said || n.contains(QStringLiteral("overlaps"));
    QVERIFY2(said, qPrintable(strings(overlap.value()["notes"]).join('\n')));
    QVERIFY(strings(overlap.value()["notes"]).first().contains("No station"));

    const QString code = plan.value()["candidates"][0]["code"].toString();
    API_CALL(added, fx, "cases.reference.add",
             {{"name", "Quiet 2016"},
              {"time", "2016-06-01T00:00:00Z"},
              {"lat", 38.4},
              {"lon", 39.0},
              {"spanDays", 200},
              {"ticked", QJsonArray{code}}});
    const study::Case *c =
        fx.backend->store()->study().findCase(added.value()["id"].toString());
    QVERIFY(c && c->reference);
    QCOMPARE(c->spanDays, 200);
    QCOMPARE(c->stations.size(), 1);
    QCOMPARE(c->stations.first().code, code);
    API_FAILS(fx, "params.invalid", "cases.reference.add",
              {{"time", "yesterday"}, {"ticked", QJsonArray{}}});
    API_CLEAN(fx);
  }

  void fromTheCatalogue() {
    ApiFixture fx;
    QVERIFY(!makeStudy(fx).isEmpty());
    // The synthetic catalogue has six hand-placed events of M >= 5.
    API_CALL(found, fx, "cases.pick.search", {{"minMagnitude", 5.0}});
    QCOMPARE(found.value()["passing"].toInt(), 6);
    QCOMPARE(found.value()["builtIn"].toBool(), false);
    const QJsonArray events = found.value()["events"].toArray();
    QCOMPARE(events[0]["magnitude"].toDouble(), 6.4);
    API_CALL(byTime, fx, "cases.pick.search",
             {{"minMagnitude", 5.0},
              {"sortBy", "time"},
              {"descending", false},
              {"limit", 2}});
    QCOMPARE(byTime.value()["events"].toArray().size(), 2);
    QVERIFY(byTime.value()["events"][0]["time"].toString() <
            byTime.value()["events"][1]["time"].toString());
    API_CALL(unknown, fx, "cases.pick.search",
             {{"nearStations", QJsonArray{"NOSUCH"}}});
    QCOMPARE(unknown.value()["passing"].toInt(), 0);
    QCOMPARE(strings(unknown.value()["unknownStations"]),
             QStringList{"NOSUCH"});
    API_FAILS(fx, "params.invalid", "cases.pick.search", {{"sortBy", "size"}});

    // Two of them: named, one with stations typed.
    const int a = events[0]["index"].toInt(), b = events[1]["index"].toInt();
    API_CALL(
        plan, fx, "cases.pick.plan",
        {{"events", QJsonArray{a, b}},
         {"names", QJsonObject{{QString::number(a), "First"}}},
         {"stations", QJsonObject{{QString::number(b), QJsonArray{"NOSUCH"}}}},
         {"spanDays", 300}});
    const QJsonArray items = plan.value()["items"].toArray();
    QCOMPARE(items.size(), 2);
    QCOMPARE(items[0]["case"]["name"].toString(), QStringLiteral("First"));
    QCOMPARE(items[0]["case"]["spanDays"].toInt(), 300);
    QCOMPARE(strings(items[1]["unknown"]), QStringList{"NOSUCH"});
    QCOMPARE(plan.value()["toAdd"].toArray().size(), 2);
    API_FAILS(fx, "params.invalid", "cases.pick.plan",
              {{"events", QJsonArray{9999}}});
    API_FAILS(fx, "params.invalid", "cases.pick.plan",
              {{"events", QJsonArray{a}}, {"duplicates", "merge"}});

    API_CALL(added, fx, "cases.pick.add", {{"events", QJsonArray{a, b}}});
    QCOMPARE(added.value().toArray().size(), 2);
    // Again: already cases, left out; or replaced in place.
    API_FAILS(fx, "cases.allPresent", "cases.pick.add",
              {{"events", QJsonArray{a}}});
    API_CALL(again, fx, "cases.pick.plan", {{"events", QJsonArray{a}}});
    QCOMPARE(again.value()["already"].toInt(), 1);
    QVERIFY(again.value()["toAdd"].toArray().isEmpty());
    API_CALL(replaced, fx, "cases.pick.add",
             {{"events", QJsonArray{a}},
              {"duplicates", "replace"},
              {"spanDays", 120}});
    QCOMPARE(strings(replaced.value()), QStringList{strings(added.value())[0]});
    QCOMPARE(fx.backend->store()->study().cases.size(), 2);
    QCOMPARE(fx.backend->store()->study().cases[0].spanDays, 120);

    // Earthquakes from elsewhere (the map's picks).
    const QJsonObject picked{{"time", "2021-03-01T10:00:00Z"},
                             {"lat", 38.0},
                             {"lon", 38.5},
                             {"depthKm", 7.0},
                             {"magnitude", 5.1},
                             {"place", "Somewhere (Malatya)"}};
    API_CALL(given, fx, "cases.pick.plan", {{"given", QJsonArray{picked}}});
    QCOMPARE(given.value()["items"].toArray().size(), 1);
    API_CALL(fromMap, fx, "cases.addEvents", {{"events", QJsonArray{picked}}});
    QCOMPARE(fromMap.value().toArray().size(), 1);
    QCOMPARE(fx.backend->store()->study().cases.size(), 3);
    API_FAILS(fx, "cases.allPresent", "cases.addEvents",
              {{"events", QJsonArray{picked}}});
    API_FAILS(fx, "params.invalid", "cases.addEvents",
              {{"events", QJsonArray{QJsonObject{{"time", "never"}}}}});
    API_CALL(more, fx, "cases.pick.add",
             {{"given", QJsonArray{QJsonObject{{"time", "2022-01-01T00:00:00Z"},
                                               {"lat", 38.2},
                                               {"lon", 38.9}}}}});
    QCOMPARE(fx.backend->store()->study().cases.size(), 4);
    API_CLEAN(fx);
  }

  void theInputs() {
    ApiFixture fx;
    const QString dir = makeStudy(fx);
    QVERIFY(!dir.isEmpty());
    fx.backend->cases().setHttp(
        [] { return std::unique_ptr<tdvms::Http>(new DeadHttp); });
    API_CALL(in, fx, "cases.inputs.get", {});
    QCOMPARE(in.value()["builtIn"].toBool(), false);
    QCOMPARE(in.value()["facts"]["ok"].toBool(), true);
    QVERIFY(in.value()["facts"]["events"].toInt() > 100);
    QCOMPARE(in.value()["waveRoots"].toArray().size(), 0);
    API_CALL(facts, fx, "cases.inputs.catalogFacts",
             {{"path", QDir(dir).filePath("catalog.csv")}});
    QCOMPARE(facts.value()["ok"].toBool(), true);
    API_CALL(none, fx, "cases.inputs.catalogFacts",
             {{"path", fx.tmp.filePath("missing.csv")}});
    QCOMPARE(none.value()["ok"].toBool(), false);

    // The offset: nothing to move without cases; with one, a question.
    API_CALL(plain, fx, "cases.inputs.setUtcOffset", {{"hours", 1.0}});
    QCOMPARE(plain.value()["lost"].toInt(), 0);
    QVERIFY(!addLargest(fx).isEmpty());
    const QDateTime was = fx.backend->store()->study().cases[0].time;
    API_FAILS(fx, "cases.inputs.shiftsCases", "cases.inputs.setUtcOffset",
              {{"hours", 3.0}});
    API_CALL(moved, fx, "cases.inputs.setUtcOffset",
             {{"hours", 3.0}, {"allowShift", true}});
    QCOMPARE(moved.value()["lost"].toInt(), 0);
    QCOMPARE(fx.backend->store()->study().cases[0].time, was.addSecs(-7200));

    // Back to the built-in list, then the setup dialog's choices at once.
    API_CALL(builtIn, fx, "cases.inputs.setCatalog", {{"path", ""}});
    QVERIFY(fx.backend->store()->study().catalog.isEmpty());
    const QString data = fx.tmp.filePath("waves");
    QVERIFY(QDir().mkpath(data + "/a"));
    API_CALL(setup, fx, "cases.inputs.setup",
             {{"catalog", QDir(dir).filePath("catalog.csv")},
              {"utcOffsetHours", 0.0},
              {"folders", QJsonArray{data, data + "/a"}}});
    QCOMPARE(fx.backend->store()->study().waveRoots.size(), 1);
    QCOMPARE(fx.backend->store()->study().catalog,
             QStringLiteral("catalog.csv"));

    // Stations: the list, typed coordinates, StationXML.
    API_CALL(list, fx, "cases.inputs.setStationList", {{"path", ""}});
    API_CALL(
        typed, fx, "cases.inputs.setStationCoordinates",
        {{"code", "XYZ"}, {"network", "KO"}, {"lat", 38.1}, {"lon", 38.6}});
    QCOMPARE(fx.backend->store()->study().extraStations.size(), 1);
    API_FAILS(fx, "params.invalid", "cases.inputs.setStationCoordinates",
              {{"code", "XYZ"}, {"lat", 99.0}, {"lon", 38.6}});
    const QString xml = fx.tmp.filePath("stations.xml");
    {
      QFile f(xml);
      QVERIFY(f.open(QIODevice::WriteOnly));
      f.write("<?xml version=\"1.0\"?><FDSNStationXML><Network code=\"KO\">"
              "<Station code=\"QQQ\"><Latitude>38.2</Latitude>"
              "<Longitude>38.7</Longitude></Station></Network>"
              "</FDSNStationXML>");
    }
    API_CALL(fromXml, fx, "cases.inputs.addStationXml", {{"path", xml}});
    QCOMPARE(fromXml.value()["taken"].toInt(), 1);
    QCOMPARE(fromXml.value()["read"].toInt(), 1);
    API_CALL(onlyIndexed, fx, "cases.inputs.addStationXml",
             {{"path", xml}, {"onlyIndexed", true}});
    QCOMPARE(onlyIndexed.value()["taken"].toInt(), 0);
    API_FAILS(fx, "cases.inputs.unreadable", "cases.inputs.addStationXml",
              {{"path", fx.tmp.filePath("nothing.xml")}});

    // A catalogue that moved: one answer finds it.
    const QString elsewhere = fx.tmp.filePath("moved");
    QVERIFY(QDir().mkpath(elsewhere));
    QVERIFY(QFile::rename(QDir(dir).filePath("catalog.csv"),
                          QDir(elsewhere).filePath("catalog.csv")));
    API_CALL(lost, fx, "study.state", {});
    QCOMPARE(lost.value()["missingInputs"].toArray().size(), 1);
    API_CALL(relocated, fx, "cases.inputs.relocate",
             {{"oldPath", QDir(dir).filePath("catalog.csv")},
              {"newPath", QDir(elsewhere).filePath("catalog.csv")}});
    QCOMPARE(relocated.value()["changed"].toInt(), 1);

    // Downloads: proposed for the cases, refused when incomplete, and a
    // service that does not answer ends the job with a word.
    API_CALL(proposal, fx, "cases.inputs.fetchProposal", {});
    QVERIFY(!proposal.value()["services"].toArray().isEmpty());
    QJsonObject query = proposal.value()["query"].toObject();
    QVERIFY(query["from"].toString() < query["to"].toString());
    QCOMPARE(query["minMagnitude"].toDouble(), 1.0);
    QJsonObject empty = query;
    empty.insert("minLat", 50.0);
    API_FAILS(fx, "params.invalid", "cases.inputs.fetchCatalog",
              {{"query", empty}});
    qsizetype mark = fx.events.size();
    API_CALL(fetch, fx, "cases.inputs.fetchCatalog",
             {{"query", query}, {"serviceId", "usgs"}});
    QVERIFY(fetch.value()["jobId"].toDouble() > 0);
    const auto fetched =
        fx.waitEvent("cases.inputs.catalogFetched", 30000, {}, mark);
    QVERIFY(fetched);
    QCOMPARE(fetched->value("ok").toBool(), false);
    QVERIFY(fx.waitEvent("job.finished", 5000, {}, mark));
    mark = fx.events.size();
    API_CALL(refresh, fx, "cases.inputs.refreshBuiltIn", {});
    const auto refreshed =
        fx.waitEvent("cases.inputs.builtInRefreshed", 30000, {}, mark);
    QVERIFY(refreshed);
    QCOMPARE(refreshed->value("ok").toBool(), false);
    QCOMPARE(refreshed->value("jobId").toDouble(),
             refresh.value()["jobId"].toDouble());
    API_CLEAN(fx);
  }

  void waveformsAndTheScan() {
    ApiFixture fx;
    QVERIFY(!makeStudy(fx).isEmpty());
    const QString id = addLargest(fx);
    QVERIFY(!id.isEmpty());
    const study::Case c = *fx.backend->store()->study().findCase(id);
    API_CALL(detail, fx, "cases.detail", {{"id", id}});
    const QString a =
        detail.value()["candidates"][0]["station"]["code"].toString();
    const QString b =
        detail.value()["candidates"][1]["station"]["code"].toString();
    API_CALL(tick, fx, "cases.edit", {{"id", id}, {"stations", QJsonArray{a}}});

    // Waveforms of both stations in the span, of one also outside it, and a
    // file that is not miniSEED.
    const QString data = fx.tmp.filePath("waves");
    const QDateTime from = c.spanStart().addDays(10);
    QVERIFY(writeDays(data + "/x/a.mseed", a, from, 5));
    QVERIFY(writeDays(data + "/y/b.mseed", b, from, 5));
    {
      QFile note(data + "/y/readme.txt");
      QVERIFY(note.open(QIODevice::WriteOnly));
      note.write("not a waveform");
    }
    qsizetype mark = fx.events.size();
    API_CALL(added, fx, "cases.inputs.addWaveRoots",
             {{"paths", QJsonArray{data, data + "/x"}}});
    QCOMPARE(added.value()["added"].toArray().size(), 1);
    QCOMPARE(added.value()["covered"].toArray().size(), 1);
    QVERIFY(fx.waitEvent("cases.scanChanged", 5000, {}, mark));
    QVERIFY(waitScan(fx));
    API_FAILS(fx, "params.invalid", "cases.inputs.addWaveRoots",
              {{"paths", QJsonArray{}}});

    API_CALL(stations, fx, "cases.inputs.waveStations", {});
    QCOMPARE(stations.value().toArray().size(), 2);
    QCOMPARE(stations.value()[0]["coordinates"].toString(),
             QStringLiteral("list"));
    QVERIFY(stations.value()[0]["days"].toInt() >= 5); // 5 days from mid-day
    API_CALL(skipped, fx, "cases.inputs.skippedFiles", {});
    QCOMPARE(skipped.value().toArray().size(), 1);
    QVERIFY(skipped.value()[0]["path"].toString().endsWith("readme.txt"));
    API_CALL(in, fx, "cases.inputs.get", {});
    QCOMPARE(in.value()["stationsFound"].toInt(), 2);
    QCOMPARE(in.value()["skippedFiles"].toInt(), 1);

    // What the folders hold shows on the case's stations.
    API_CALL(seen, fx, "cases.detail", {{"id", id}});
    const QJsonObject first = seen.value()["candidates"][0].toObject();
    QCOMPARE(first["station"]["code"].toString(), a);
    QVERIFY(first["dataInSpan"].toBool());
    QVERIFY(first["threeComponents"].toBool());
    QVERIFY(first["coverage"].toDouble() > 0);
    QVERIFY2(first["waveforms"].toString().startsWith(QStringLiteral("found:")),
             qPrintable(first["waveforms"].toString()));
    API_CALL(rows, fx, "cases.list", {});
    QCOMPARE(rows.value()[0]["withData"].toInt(), 1);
    // The next station with data is ticked.
    API_CALL(nearest, fx, "cases.tickNearest", {{"id", id}});
    QCOMPARE(nearest.value()["stations"].toArray().size(), 2);

    // The scan: nothing new to read, started anyway, stopped.
    API_CALL(state, fx, "cases.scan.state", {});
    QCOMPARE(state.value()["running"].toBool(), false);
    API_CALL(ifChanged, fx, "cases.scan.startIfChanged", {});
    QVERIFY(waitScan(fx));
    API_CALL(started, fx, "cases.scan.start", {});
    QVERIFY(started.value()["jobId"].toDouble() > 0);
    API_CALL(stopped, fx, "cases.scan.stop", {});
    QVERIFY(waitScan(fx));

    // The folder moves; then it leaves the study and the index.
    const QString rootId = fx.backend->store()->study().waveRoots.first().id;
    const QString moved = fx.tmp.filePath("waves-moved");
    QVERIFY(QDir().rename(data, moved));
    API_CALL(move, fx, "cases.inputs.moveWaveRoot",
             {{"id", rootId}, {"path", moved}});
    QCOMPARE(fx.backend->store()->study().waveRootPath(rootId),
             QDir(moved).absolutePath());
    QVERIFY(waitScan(fx));
    API_FAILS(fx, "notFound", "cases.inputs.moveWaveRoot",
              {{"id", "w99"}, {"path", moved}});
    API_CALL(removed, fx, "cases.inputs.removeWaveRoot", {{"id", rootId}});
    QVERIFY(fx.backend->store()->study().waveRoots.isEmpty());
    API_CALL(after, fx, "cases.inputs.waveStations", {});
    QVERIFY(after.value().toArray().isEmpty());
    API_FAILS(fx, "notFound", "cases.inputs.removeWaveRoot", {{"id", rootId}});
    API_CLEAN(fx);
  }

  void diskAndCoverage() {
    ApiFixture fx;
    QVERIFY(!makeStudy(fx).isEmpty());
    QVERIFY(!addLargest(fx).isEmpty());
    // No run folders yet.
    API_CALL(disk, fx, "cases.disk.list", {});
    QVERIFY(disk.value()["items"].toArray().isEmpty());
    API_CALL(clean, fx, "cases.disk.cleanUp", {{"paths", QJsonArray{}}});
    QCOMPARE(clean.value()["freed"].toDouble(), 0.0);
    // A run folder of a case that is no longer there is a leftover.
    const QString orphan = QDir(fx.backend->store()->study().dir)
                               .filePath("gone-case/STA/indicators/r1");
    QVERIFY(QDir().mkpath(orphan));
    {
      QFile f(orphan + "/run.json");
      QVERIFY(f.open(QIODevice::WriteOnly));
      f.write("{}");
    }
    API_CALL(measured, fx, "cases.disk.list", {});
    const QJsonArray items = measured.value()["items"].toArray();
    QJsonArray leftovers;
    for (const QJsonValue &v : items)
      if (v["leftover"].toBool() && !v["live"].toBool())
        leftovers.append(v["path"]);
    if (!leftovers.isEmpty()) {
      API_CALL(freed, fx, "cases.disk.cleanUp", {{"paths", leftovers}});
      QVERIFY(freed.value()["failed"].toArray().isEmpty());
    }

    // The stations of the cases cover the earthquakes round them.
    API_CALL(cover, fx, "cases.coverage",
             {{"which", "cases"}, {"radiusKm", 200.0}, {"minMagnitude", 5.0}});
    QCOMPARE(cover.value()["source"].toString(),
             QStringLiteral("the study's catalog"));
    QCOMPARE(cover.value()["considered"].toInt(), 6);
    QCOMPARE(cover.value()["time"].toArray().size(), 6);
    API_CALL(waves, fx, "cases.coverage", {});
    QVERIFY(waves.value()["stations"].toArray().isEmpty());
    QCOMPARE(waves.value()["covered"].toInt(), 0);
    API_CLEAN(fx);
  }
};

QTEST_GUILESS_MAIN(TstApiCases)
#include "tst_api_cases.moc"
