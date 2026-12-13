#include "analysis/catalogshelf.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QMultiHash>
#include <QStandardPaths>
#include <QStringList>

#include <algorithm>
#include <stdexcept>

#include "analysis/geo.h"
#include "fx/catalog.h"
#include "fx/csv.h"

namespace skg::analysis {

namespace {

QJsonObject toJson(const ShelfEntry &e) {
  return QJsonObject{{QStringLiteral("id"), e.id},
                     {QStringLiteral("name"), e.name},
                     {QStringLiteral("file"), QFileInfo(e.path).fileName()},
                     {QStringLiteral("count"), e.count},
                     {QStringLiteral("first"), e.first},
                     {QStringLiteral("last"), e.last},
                     {QStringLiteral("minMag"), e.minMag},
                     {QStringLiteral("maxMag"), e.maxMag}};
}

void describe(ShelfEntry &e, const std::vector<Event> &events) {
  e.count = int(events.size());
  e.first = events.empty() ? 0 : events.front().epoch;
  e.last = events.empty() ? 0 : events.back().epoch;
  e.minMag = e.maxMag = 0;
  for (size_t i = 0; i < events.size(); ++i) {
    if (i == 0 || events[i].mag < e.minMag)
      e.minMag = events[i].mag;
    if (i == 0 || events[i].mag > e.maxMag)
      e.maxMag = events[i].mag;
  }
}

} // namespace

std::vector<Event> newEvents(const std::vector<Event> &held,
                             const std::vector<Event> &incoming,
                             double seconds, double km) {
  // An id is not always unique: KOERI's deprem_kodu is the second of the
  // origin time, which two earthquakes far apart can share. The same id
  // counts as the same event when the two are within kSameIdKm (an agency
  // may move a revised epicentre some way).
  constexpr double kSameIdKm = 20.0;
  QMultiHash<QString, const Event *> byId;
  for (const Event &e : held)
    if (!e.id.isEmpty())
      byId.insert(e.id, &e);
  const auto sameId = [&](const QMultiHash<QString, const Event *> &ids,
                          const Event &e) {
    if (e.id.isEmpty())
      return false;
    for (auto it = ids.constFind(e.id); it != ids.constEnd() && it.key() == e.id; ++it)
      if (haversineKm(e.lat, e.lon, it.value()->lat, it.value()->lon) <= kSameIdKm)
        return true;
    return false;
  };
  std::vector<Event> out;
  out.reserve(incoming.size());
  // A file that lists an event twice adds it once.
  QMultiHash<QString, const Event *> taken;
  for (const Event &e : incoming) {
    if (sameId(byId, e) || sameId(taken, e))
      continue;
    const auto lo = std::lower_bound(
        held.begin(), held.end(), e.epoch - seconds,
        [](const Event &a, double t) { return a.epoch < t; });
    bool near = false;
    for (auto it = lo; it != held.end() && it->epoch <= e.epoch + seconds; ++it)
      if (haversineKm(e.lat, e.lon, it->lat, it->lon) <= km) {
        near = true;
        break;
      }
    if (near)
      continue;
    out.push_back(e);
    if (!e.id.isEmpty())
      taken.insert(e.id, &e);
  }
  return out;
}

CatalogShelf::CatalogShelf(QString dir)
    : dir_(dir.isEmpty() ? defaultDir() : std::move(dir)) {}

QString CatalogShelf::defaultDir() {
  return QStandardPaths::writableLocation(
             QStandardPaths::AppLocalDataLocation) +
         QStringLiteral("/catalogs");
}

QString CatalogShelf::indexPath() const {
  return dir_ + QStringLiteral("/index.json");
}

std::vector<ShelfEntry> CatalogShelf::entries() const {
  std::vector<ShelfEntry> out;
  QFile f(indexPath());
  if (!f.open(QIODevice::ReadOnly))
    return out;
  const QJsonArray list = QJsonDocument::fromJson(f.readAll())
                              .object()
                              .value(QLatin1String("catalogs"))
                              .toArray();
  for (const QJsonValue &v : list) {
    const QJsonObject o = v.toObject();
    ShelfEntry e;
    e.id = o.value(QLatin1String("id")).toString();
    e.name = o.value(QLatin1String("name")).toString();
    e.path = dir_ + QLatin1Char('/') + o.value(QLatin1String("file")).toString();
    e.count = o.value(QLatin1String("count")).toInt();
    e.first = o.value(QLatin1String("first")).toDouble();
    e.last = o.value(QLatin1String("last")).toDouble();
    e.minMag = o.value(QLatin1String("minMag")).toDouble();
    e.maxMag = o.value(QLatin1String("maxMag")).toDouble();
    if (!e.id.isEmpty() && QFileInfo::exists(e.path))
      out.push_back(e);
  }
  return out;
}

std::optional<ShelfEntry> CatalogShelf::entry(const QString &id) const {
  for (const ShelfEntry &e : entries())
    if (e.id == id)
      return e;
  return std::nullopt;
}

void CatalogShelf::writeIndex(const std::vector<ShelfEntry> &entries) const {
  QJsonArray list;
  for (const ShelfEntry &e : entries)
    list.append(toJson(e));
  QSaveFile f(indexPath());
  if (!f.open(QIODevice::WriteOnly))
    throw std::runtime_error(
        QStringLiteral("cannot write %1").arg(indexPath()).toStdString());
  f.write(QJsonDocument(QJsonObject{{QStringLiteral("catalogs"), list}})
              .toJson(QJsonDocument::Indented));
  if (!f.commit())
    throw std::runtime_error(
        QStringLiteral("cannot write %1").arg(indexPath()).toStdString());
}

QString CatalogShelf::idFor(CatalogLayout layout, const QString &file) {
  switch (layout) {
  case CatalogLayout::Koeri:
    return QStringLiteral("koeri");
  case CatalogLayout::Afad:
    return QStringLiteral("afad");
  case CatalogLayout::Other:
    break;
  }
  QString stem = QFileInfo(file).completeBaseName().toLower();
  if (stem.endsWith(QLatin1String(".csv")))
    stem.chop(4);
  static const QRegularExpression bad(QStringLiteral("[^a-z0-9]+"));
  stem.replace(bad, QStringLiteral("_"));
  return QStringLiteral("file_") + (stem.isEmpty() ? QStringLiteral("catalog")
                                                   : stem.left(40));
}

QString CatalogShelf::nameFor(const QString &id, const QString &file) {
  if (id == QLatin1String("afad"))
    return QStringLiteral("AFAD");
  if (id == QLatin1String("koeri"))
    return QStringLiteral("Boğaziçi (KOERI)");
  return QFileInfo(file).fileName();
}

namespace {

// The header and the first data rows of a catalog file.
QStringList firstRows(const QString &file, int count) {
  QByteArray head;
  if (file.endsWith(QLatin1String(".gz"), Qt::CaseInsensitive)) {
    head = fx::readMaybeGz(file);
  } else {
    QFile f(file);
    if (!f.open(QIODevice::ReadOnly))
      throw std::runtime_error(
          QStringLiteral("cannot open %1: %2")
              .arg(file, f.errorString())
              .toStdString());
    for (int i = 0; i <= count && !f.atEnd(); ++i)
      head += f.readLine(64 * 1024);
  }
  QStringList rows = fx::lines(head);
  if (rows.isEmpty())
    throw std::runtime_error((file + " is empty").toStdString());
  if (rows.size() > count + 1)
    rows.resize(count + 1);
  return rows;
}

// Rows in the AFAD layout whose ids are KOERI's: deprem_kodu is the origin
// time as yyyyMMddHHmmss, and the files this application writes keep it as
// the EventID beside the time as dd/MM/yyyy HH:mm:ss. Such a file is a
// KOERI catalog the application saved (the shelf's own koeri.csv, "Save
// CSV" of a selection read from it), not AFAD's.
bool hasKoeriIds(const QStringList &rows) {
  const QStringList h = fx::splitCsv(rows.first());
  const int t = fx::column(h, {"Date"}), id = fx::column(h, {"EventID"});
  if (t < 0 || id < 0)
    return false;
  static const QRegularExpression stamp(QStringLiteral(
      "^(\\d{2})/(\\d{2})/(\\d{4}) (\\d{2}):(\\d{2}):(\\d{2})"));
  int with = 0, koeri = 0;
  for (int i = 1; i < rows.size(); ++i) {
    const QStringList r = fx::splitCsv(rows[i]);
    if (t >= r.size() || id >= r.size() || r[id].trimmed().isEmpty())
      continue;
    ++with;
    const QRegularExpressionMatch m = stamp.match(r[t].trimmed());
    if (m.hasMatch() &&
        r[id].trimmed() == m.captured(3) + m.captured(2) + m.captured(1) +
                               m.captured(4) + m.captured(5) + m.captured(6))
      ++koeri;
  }
  return with > 0 && koeri * 10 >= with * 9;
}

} // namespace

ShelfTarget CatalogShelf::targetFor(const QString &file) {
  const QStringList rows = firstRows(file, 200);
  ShelfTarget t;
  t.layout = catalogLayout(fx::splitCsv(rows.first()));
  t.id = t.layout == CatalogLayout::Afad && hasKoeriIds(rows)
             ? idFor(CatalogLayout::Koeri, file)
             : idFor(t.layout, file);
  t.name = nameFor(t.id, file);
  return t;
}

ShelfAdded CatalogShelf::add(const QString &file,
                             const std::function<bool()> &stop,
                             const ShelfAddOptions &options) const {
  // The catalog it belongs to from its first rows, then the events.
  const QString id = options.id.isEmpty() ? targetFor(file).id : options.id;
  ShelfAdded r;
  const std::vector<Event> incoming =
      loadEvents(file, options.utcOffsetHours, &r.blasts);
  r.read = int(incoming.size());
  r.fileFirst = incoming.front().epoch;
  r.fileLast = incoming.back().epoch;
  if (stop && stop())
    throw std::runtime_error("stopped");

  std::vector<ShelfEntry> all = entries();
  auto it = std::find_if(all.begin(), all.end(),
                         [&](const ShelfEntry &e) { return e.id == id; });
  std::vector<Event> held;
  if (it != all.end())
    held = loadEvents(it->path);
  const std::vector<Event> fresh = newEvents(held, incoming);
  r.added = int(fresh.size());
  r.already = r.read - r.added;
  if (stop && stop())
    throw std::runtime_error("stopped");

  if (!QDir().mkpath(dir_))
    throw std::runtime_error(
        QStringLiteral("cannot make %1").arg(dir_).toStdString());
  ShelfEntry e = it != all.end() ? *it : ShelfEntry{};
  if (it == all.end()) {
    e.id = id;
    e.name = nameFor(id, file);
    e.path = dir_ + QLatin1Char('/') + id + QStringLiteral(".csv");
  }
  if (!fresh.empty() || it == all.end()) {
    if (it != all.end()) {
      r.backup = dir_ + QLatin1Char('/') + id + QStringLiteral(".previous.csv");
      QFile::remove(r.backup);
      if (!QFile::copy(e.path, r.backup))
        throw std::runtime_error(
            QStringLiteral("cannot copy %1 to %2")
                .arg(e.path, r.backup)
                .toStdString());
    }
    std::vector<Event> merged;
    merged.reserve(held.size() + fresh.size());
    std::merge(held.begin(), held.end(), fresh.begin(), fresh.end(),
               std::back_inserter(merged),
               [](const Event &a, const Event &b) { return a.epoch < b.epoch; });
    writeAfadCsv(merged, e.path);
    describe(e, merged);
  }
  if (it != all.end())
    *it = e;
  else
    all.push_back(e);
  writeIndex(all);
  r.entry = e;
  return r;
}

bool CatalogShelf::remove(const QString &id, QString *error) const {
  std::vector<ShelfEntry> all = entries();
  auto it = std::find_if(all.begin(), all.end(),
                         [&](const ShelfEntry &e) { return e.id == id; });
  if (it == all.end())
    return true;
  QFile::remove(it->path);
  QFile::remove(dir_ + QLatin1Char('/') + id + QStringLiteral(".previous.csv"));
  all.erase(it);
  try {
    writeIndex(all);
  } catch (const std::exception &ex) {
    if (error)
      *error = QString::fromUtf8(ex.what());
    return false;
  }
  return true;
}

} // namespace skg::analysis
