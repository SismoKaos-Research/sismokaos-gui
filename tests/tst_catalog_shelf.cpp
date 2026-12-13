// The shelf of added catalogs (analysis/catalogshelf.h) and what it relies
// on in the reader (analysis/events.h): which catalog a file is poured
// into, a file in Turkey time merged once and not three hours off, a
// catalog chosen by the user, and the span of a catalog's events.
#include <QDateTime>
#include <QFile>
#include <QTemporaryDir>
#include <QTimeZone>
#include <QtTest>

#include <vector>

#include "analysis/catalogshelf.h"
#include "analysis/events.h"

using namespace skg;
using namespace skg::analysis;

namespace {

double utc(int y, int mo, int d, int h = 0, int mi = 0, int s = 0) {
  return double(QDateTime(QDate(y, mo, d), QTime(h, mi, s), QTimeZone::UTC)
                    .toSecsSinceEpoch());
}

// Earthquakes six hours apart from 2023-02-06, with AFAD-like numeric ids.
std::vector<Event> quakes(int count) {
  std::vector<Event> out;
  for (int i = 0; i < count; ++i) {
    Event e;
    e.epoch = utc(2023, 2, 6, 1, 17, 34) + i * 6 * 3600.0;
    e.lat = 37.0 + 0.2 * i;
    e.lon = 37.0 + 0.1 * i;
    e.depthKm = 7.0;
    e.mag = 4.0 + 0.1 * (i % 10);
    e.type = QStringLiteral("MW");
    e.place = QStringLiteral("Pazarcık (Kahramanmaraş)");
    e.id = QString::number(550000 + i);
    out.push_back(e);
  }
  return out;
}

void write(const QString &path, const QByteArray &text) {
  QFile f(path);
  QVERIFY(f.open(QIODevice::WriteOnly));
  f.write(text);
}

} // namespace

class TstCatalogShelf : public QObject {
  Q_OBJECT
private slots:
  void theAfadLayoutNeedsEveryAfadColumn();
  void aFileSavedFromKoeriGoesToKoeri();
  void turkeyTimeIsMergedOnce();
  void theUserChoosesTheCatalog();
  void theSpanOfACatalog();
};

void TstCatalogShelf::theAfadLayoutNeedsEveryAfadColumn() {
  QCOMPARE(catalogLayout({"Date", "Latitude", "Longitude", "Depth", "Type",
                          "Magnitude", "Location", "EventID"}),
           CatalogLayout::Afad);
  // AFAD's website export: the same columns in another order, with Rms.
  QCOMPARE(catalogLayout({"Date", "Longitude", "Latitude", "Depth", "Rms",
                          "Type", "Magnitude", "Location", "EventID"}),
           CatalogLayout::Afad);
  // Any table with a date, a latitude and a magnitude is not AFAD's.
  QCOMPARE(catalogLayout({"Date", "Latitude", "Longitude", "Magnitude"}),
           CatalogLayout::Other);
  QCOMPARE(catalogLayout({"tarih_saat", "deprem_kodu", "enlem", "boylam",
                          "xM"}),
           CatalogLayout::Koeri);

  QTemporaryDir dir;
  const QString file = dir.filePath("usgs-2023.csv");
  write(file, "Date,Latitude,Longitude,Magnitude\n"
              "06/02/2023 01:17:34,37.2,37.0,7.7\n");
  const ShelfTarget t = CatalogShelf::targetFor(file);
  QCOMPARE(t.layout, CatalogLayout::Other);
  QCOMPARE(t.id, QStringLiteral("file_usgs_2023"));
}

void TstCatalogShelf::aFileSavedFromKoeriGoesToKoeri() {
  QTemporaryDir dir;
  // What the shelf writes for KOERI, and what "Save CSV" writes of a
  // selection read from it: the AFAD layout, KOERI's ids (the origin time).
  std::vector<Event> koeri = quakes(8);
  for (Event &e : koeri)
    e.id = QDateTime::fromSecsSinceEpoch(qint64(e.epoch), QTimeZone::UTC)
               .toString(QStringLiteral("yyyyMMddHHmmss"));
  const QString saved = dir.filePath("selection.csv");
  writeAfadCsv(koeri, saved);
  const ShelfTarget t = CatalogShelf::targetFor(saved);
  QCOMPARE(t.layout, CatalogLayout::Afad);
  QCOMPARE(t.id, QStringLiteral("koeri"));

  const QString afad = dir.filePath("afad.csv");
  writeAfadCsv(quakes(8), afad);
  QCOMPARE(CatalogShelf::targetFor(afad).id, QStringLiteral("afad"));

  // Added without a word from the user, it lands in KOERI's catalog and
  // AFAD's is not touched.
  const CatalogShelf shelf(dir.filePath("shelf"));
  QCOMPARE(shelf.add(afad).entry.id, QStringLiteral("afad"));
  const ShelfAdded added = shelf.add(saved);
  QCOMPARE(added.entry.id, QStringLiteral("koeri"));
  QCOMPARE(added.added, 8);
  QCOMPARE(shelf.entry(QStringLiteral("afad"))->count, 8);
}

void TstCatalogShelf::turkeyTimeIsMergedOnce() {
  QTemporaryDir dir;
  const std::vector<Event> events = quakes(12);
  const QString utcFile = dir.filePath("afad-utc.csv");
  writeAfadCsv(events, utcFile);
  // The same earthquakes as AFAD's site saves them in Turkey time, without
  // ids to match by: only time and place can tell they are the same.
  std::vector<Event> local = events;
  for (Event &e : local) {
    e.epoch += 3 * 3600.0;
    e.id.clear();
  }
  const QString localFile = dir.filePath("afad-turkey.csv");
  writeAfadCsv(local, localFile);

  {
    const CatalogShelf shelf(dir.filePath("with-zone"));
    QCOMPARE(shelf.add(utcFile).added, 12);
    ShelfAddOptions o;
    o.id = QStringLiteral("afad");
    o.utcOffsetHours = 3;
    const ShelfAdded again = shelf.add(localFile, {}, o);
    QCOMPARE(again.added, 0);
    QCOMPARE(again.already, 12);
    QCOMPARE(again.entry.count, 12);
    // The file's span is said in UTC.
    QCOMPARE(again.fileFirst, events.front().epoch);
  }
  {
    // Read as UTC, every earthquake would be held twice, three hours apart.
    const CatalogShelf shelf(dir.filePath("without"));
    QCOMPARE(shelf.add(utcFile).added, 12);
    ShelfAddOptions o;
    o.id = QStringLiteral("afad");
    QCOMPARE(shelf.add(localFile, {}, o).entry.count, 24);
  }
}

void TstCatalogShelf::theUserChoosesTheCatalog() {
  QTemporaryDir dir;
  const QString file = dir.filePath("download.csv");
  writeAfadCsv(quakes(5), file);
  const CatalogShelf shelf(dir.filePath("shelf"));
  // The catalog download writes the AFAD layout for any service: the file
  // says "afad", the user knows it is another agency's.
  QCOMPARE(CatalogShelf::targetFor(file).id, QStringLiteral("afad"));
  ShelfAddOptions o;
  o.id = CatalogShelf::idFor(CatalogLayout::Other, file);
  const ShelfAdded added = shelf.add(file, {}, o);
  QCOMPARE(added.entry.id, QStringLiteral("file_download"));
  QCOMPARE(added.entry.name, QStringLiteral("download.csv"));
  QVERIFY(!shelf.entry(QStringLiteral("afad")));

  // A stop before anything is written leaves the shelf as it was.
  ShelfAddOptions afad;
  afad.id = QStringLiteral("afad");
  QVERIFY_THROWS_EXCEPTION(std::runtime_error,
                           shelf.add(file, [] { return true; }, afad));
  QVERIFY(!shelf.entry(QStringLiteral("afad")));
}

void TstCatalogShelf::theSpanOfACatalog() {
  QCOMPARE(eventSpan({}).longestGap, 0.0);
  std::vector<Event> events(4);
  // Not in order: a file may list its newest event first.
  events[0].epoch = utc(2023, 1, 20);
  events[1].epoch = utc(2023, 1, 1);
  events[2].epoch = utc(2023, 1, 2);
  events[3].epoch = utc(2023, 1, 12);
  const EventSpan s = eventSpan(events);
  QCOMPARE(s.first, utc(2023, 1, 1));
  QCOMPARE(s.last, utc(2023, 1, 20));
  QCOMPARE(s.longestGap, 10 * 86400.0);
}

QTEST_GUILESS_MAIN(TstCatalogShelf)
#include "tst_catalog_shelf.moc"
