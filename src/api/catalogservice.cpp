#include "api/catalogservice.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QPainter>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSettings>
#include <QTimeZone>

#include <algorithm>
#include <cmath>
#include <set>
#include <stdexcept>

#include "analysis/geo.h"
#include "analysis/grid.h"
#include "analysis/label.h"
#include "analysis/map.h"
#include "analysis/plot.h"
#include "analysis/regionmap.h"
#include "analysis/regions.h"
#include "analysis/series.h"
#include "analysis/shapefile.h"
#include "api/backend.h"
#include "api/dispatcher.h"
#include "api/jobsservice.h"
#include "cbi/catalog.h"
#include "cbi/magnitudes.h"
#include "cbi/zones.h"
#include "core/defaults.h"
#include "jobs/taskjob.h"
#include "study/catalogs.h"
#include "study/store.h"

namespace skg {

namespace {
struct Text {
  Q_DECLARE_TR_FUNCTIONS(skg::CatalogFilter)
};

QDateTime dayStart(const QDate &d) {
  return QDateTime(d, QTime(0, 0), QTimeZone::UTC);
}
} // namespace

// ---- the filter ----

bool CatalogFilter::active() const {
  using Zone = cbi::CatalogSelection::Zone;
  return selection.zone != Zone::None || selection.homogenize ||
         selection.decluster || from || to || minMag > 0 || maxDepthKm > 0;
}

QString CatalogFilter::text() const {
  using Zone = cbi::CatalogSelection::Zone;
  QStringList parts;
  switch (selection.zone) {
  case Zone::None:
    break;
  case Zone::Eafz:
    parts << Text::tr("within %1 km of the East Anatolian Fault Zone")
                 .arg(selection.bufferKm, 0, 'f', 0);
    break;
  case Zone::GeoJson:
    parts << Text::tr("within %1 km of %2")
                 .arg(selection.bufferKm, 0, 'f', 0)
                 .arg(QFileInfo(selection.zoneFile).fileName());
    break;
  case Zone::Circle:
    parts << Text::tr("within %1 km of %2° N, %3° E")
                 .arg(selection.radiusKm, 0, 'f', 0)
                 .arg(selection.centerLat, 0, 'f', 2)
                 .arg(selection.centerLon, 0, 'f', 2);
    break;
  case Zone::Rect:
    parts << Text::tr("%1–%2° N · %3–%4° E")
                 .arg(selection.latMin, 0, 'f', 2)
                 .arg(selection.latMax, 0, 'f', 2)
                 .arg(selection.lonMin, 0, 'f', 2)
                 .arg(selection.lonMax, 0, 'f', 2);
    break;
  case Zone::Polygon:
    parts << (selection.areaName.isEmpty()
                  ? Text::tr("inside the polygon")
                  : Text::tr("inside %1").arg(selection.areaName));
    break;
  }
  if (from)
    parts << Text::tr("from %1").arg(from->toString(Qt::ISODate));
  if (to)
    parts << Text::tr("to %1").arg(to->toString(Qt::ISODate));
  if (minMag > 0)
    parts << Text::tr("M ≥ %1").arg(minMag, 0, 'f', 1);
  if (maxDepthKm > 0)
    parts << Text::tr("depth ≤ %1 km").arg(maxDepthKm, 0, 'f', 0);
  if (selection.homogenize)
    parts << Text::tr("homogenised magnitudes");
  if (selection.decluster)
    parts << Text::tr("mainshocks only");
  return parts.isEmpty() ? Text::tr("every event")
                         : parts.join(QStringLiteral(" · "));
}

std::vector<analysis::Event>
applyCatalogFilter(const std::vector<analysis::Event> &events,
                   const CatalogFilter &filter, QStringList *log) {
  cbi::Catalog c;
  c.events = events;
  std::stable_sort(c.events.begin(), c.events.end(),
                   [](const analysis::Event &a, const analysis::Event &b) {
                     return a.epoch < b.epoch;
                   });
  cbi::CatalogSelection sel = filter.selection;
  sel.start.reset();
  if (sel.zone != cbi::CatalogSelection::Zone::None || sel.homogenize ||
      sel.decluster)
    c = sel.apply(c, log);
  const double t0 =
      filter.from ? double(dayStart(*filter.from).toSecsSinceEpoch()) : -1e300;
  const double t1 =
      filter.to ? double(dayStart(filter.to->addDays(1)).toSecsSinceEpoch())
                : 1e300;
  std::vector<analysis::Event> out;
  out.reserve(c.events.size());
  for (const analysis::Event &e : c.events) {
    if (e.epoch < t0 || e.epoch >= t1)
      continue;
    if (filter.minMag > 0 && e.mag < filter.minMag)
      continue;
    if (filter.maxDepthKm > 0 && e.depthKm > filter.maxDepthKm)
      continue;
    out.push_back(e);
  }
  if (log &&
      (filter.from || filter.to || filter.minMag > 0 || filter.maxDepthKm > 0))
    *log << QStringLiteral("Dates, magnitude and depth: %1 events")
                .arg(out.size());
  return out;
}

namespace api {

namespace {

QString s(const char *text) { return QString::fromLatin1(text); }

// The words of the pages this logic came from, under their old contexts so
// that their translations hold.
struct SharedText {
  Q_DECLARE_TR_FUNCTIONS(skg::AnalysisShared)
};
struct StepText {
  Q_DECLARE_TR_FUNCTIONS(skg::CatalogStep)
};
struct FiguresText {
  Q_DECLARE_TR_FUNCTIONS(skg::FiguresStep)
};
struct PaneText {
  Q_DECLARE_TR_FUNCTIONS(skg::CatalogPane)
};
struct EventsText {
  Q_DECLARE_TR_FUNCTIONS(skg::EventsModel)
};
struct PlotText {
  Q_DECLARE_TR_FUNCTIONS(skg::FiguresPane)
};
struct LabelsText {
  Q_DECLARE_TR_FUNCTIONS(skg::LabelsPane)
};
struct GridText {
  Q_DECLARE_TR_FUNCTIONS(skg::GridPane)
};
struct RegionsText {
  Q_DECLARE_TR_FUNCTIONS(skg::RegionsPane)
};

using Zone = cbi::CatalogSelection::Zone;

// Catalogues at least this long are filtered as a job.
constexpr size_t kFilterInBackground = 20000;
// How many catalogues read are kept for the next who asks.
constexpr size_t kCached = 3;

const QString kEmbeddedStations = QStringLiteral(":/tdvms/data/stations.csv");

QString key(const char *name) {
  return QStringLiteral("analysis/") + QLatin1String(name);
}
QString regionKey(const char *name) {
  return QStringLiteral("analysis/regions/") + QLatin1String(name);
}

const QDate kAnyDate(1900, 1, 1);

bool ended(const Job *j) {
  return j->state() == Job::State::Done || j->state() == Job::State::Failed ||
         j->state() == Job::State::Cancelled;
}

bool fail(Error *e, const QString &code, const QString &message,
          const QJsonObject &details = {}) {
  if (e)
    *e = Error{code, message, details};
  return false;
}

QJsonValue timeOf(double epoch) {
  return jsonTime(QDateTime::fromMSecsSinceEpoch(
      qint64(std::llround(epoch * 1000.0)), QTimeZone::UTC));
}

QJsonValue jsonDate(const std::optional<QDate> &d) {
  return d ? QJsonValue(d->toString(Qt::ISODate)) : QJsonValue();
}

QString sourceText(CatalogSource src) { return name(src); }

std::optional<CatalogSource> sourceFromName(const QString &n) {
  if (n == QLatin1String("study"))
    return CatalogSource::Study;
  if (n == QLatin1String("builtIn"))
    return CatalogSource::BuiltIn;
  if (n == QLatin1String("file"))
    return CatalogSource::File;
  return std::nullopt;
}

// The shipped fault layer (EFSM20 fault sources, a data file beside the
// program) as map lines. Throws when the file is not installed.
std::shared_ptr<const std::vector<analysis::FaultLine>> shippedFaultLines() {
  static std::shared_ptr<const std::vector<analysis::FaultLine>> lines;
  if (!lines) {
    auto out = std::make_shared<std::vector<analysis::FaultLine>>();
    for (const cbi::FaultZone::Segment &sg : cbi::shippedFaults().segments)
      out->push_back(
          {{QPointF(sg.lon0, sg.lat0), QPointF(sg.lon1, sg.lat1)}, QString()});
    lines = out;
  }
  return lines;
}

QString methodText(analysis::RegionMethod m) {
  return m == analysis::RegionMethod::Som ? QStringLiteral("SOM")
                                          : QStringLiteral("SOM–Mean Shift");
}

QString csvCell(QString v) {
  if (v.contains(QLatin1Char(',')) || v.contains(QLatin1Char('"')))
    v = QLatin1Char('"') + v.replace(QLatin1Char('"'), QStringLiteral("\"\"")) +
        QLatin1Char('"');
  return v;
}

QJsonObject jobAnswer(quint64 id) {
  return {{s("jobId"), id ? QJsonValue(double(id)) : QJsonValue()}};
}

} // namespace

QString name(CatalogSource src) {
  switch (src) {
  case CatalogSource::Study:
    return s("study");
  case CatalogSource::BuiltIn:
    return s("builtIn");
  case CatalogSource::File:
    break;
  }
  return s("file");
}

QString zoneName(Zone z) {
  switch (z) {
  case Zone::None:
    return s("none");
  case Zone::Eafz:
    return s("eafz");
  case Zone::GeoJson:
    return s("geojson");
  case Zone::Circle:
    return s("circle");
  case Zone::Rect:
    return s("rect");
  case Zone::Polygon:
    return s("polygon");
  }
  return s("none");
}

std::optional<Zone> zoneFromName(const QString &n) {
  for (Zone z : {Zone::None, Zone::Eafz, Zone::GeoJson, Zone::Circle,
                 Zone::Rect, Zone::Polygon})
    if (zoneName(z) == n)
      return z;
  return std::nullopt;
}

QJsonObject toJson(const CatalogFilter &f) {
  const cbi::CatalogSelection &x = f.selection;
  return {{s("zone"), zoneName(x.zone)},
          {s("zoneFile"), x.zoneFile},
          {s("strands"), jsonStrings(x.strands)},
          {s("bufferKm"), x.bufferKm},
          {s("centerLat"), x.centerLat},
          {s("centerLon"), x.centerLon},
          {s("radiusKm"), x.radiusKm},
          {s("latMin"), x.latMin},
          {s("latMax"), x.latMax},
          {s("lonMin"), x.lonMin},
          {s("lonMax"), x.lonMax},
          {s("polygons"),
           QJsonArray::fromVariantList(cbi::polygonsToArgs(x.polygons))},
          {s("areaName"), x.areaName},
          {s("from"), jsonDate(f.from)},
          {s("to"), jsonDate(f.to)},
          {s("minMag"), f.minMag},
          {s("maxDepthKm"), f.maxDepthKm},
          {s("homogenize"), x.homogenize},
          {s("decluster"), x.decluster}};
}

bool fromJson(const QJsonObject &o, CatalogFilter *out, Error *error) {
  Params p(o);
  cbi::CatalogSelection &x = out->selection;
  const QString zone = p.string("zone", zoneName(x.zone));
  x.zoneFile = p.string("zoneFile", x.zoneFile);
  x.strands = p.strings("strands", x.strands);
  x.bufferKm = p.number("bufferKm", x.bufferKm);
  x.centerLat = p.number("centerLat", x.centerLat);
  x.centerLon = p.number("centerLon", x.centerLon);
  x.radiusKm = p.number("radiusKm", x.radiusKm);
  x.latMin = p.number("latMin", x.latMin);
  x.latMax = p.number("latMax", x.latMax);
  x.lonMin = p.number("lonMin", x.lonMin);
  x.lonMax = p.number("lonMax", x.lonMax);
  if (o.contains(QLatin1String("polygons"))) {
    // Rings of [lon, lat] points; those of fewer than three are dropped.
    const QJsonArray rings = p.array("polygons");
    x.polygons = cbi::polygonsFromArgs(rings.toVariantList());
    if (p.ok() && !rings.isEmpty() && x.polygons.empty())
      p.invalid("polygons",
                QStringLiteral("rings of three or more [lon, lat] points"));
  }
  x.areaName = p.string("areaName", x.areaName);
  out->minMag = p.number("minMag", out->minMag);
  out->maxDepthKm = p.number("maxDepthKm", out->maxDepthKm);
  x.homogenize = p.boolean("homogenize", x.homogenize);
  x.decluster = p.boolean("decluster", x.decluster);
  const auto date = [&](const char *k, std::optional<QDate> *d) {
    if (!o.contains(QLatin1String(k)))
      return;
    const QJsonValue v = o.value(QLatin1String(k));
    if (v.isNull()) {
      d->reset();
      return;
    }
    const QDate day = QDate::fromString(v.toString(), Qt::ISODate);
    if (!day.isValid())
      p.invalid(k, QStringLiteral("a day as YYYY-MM-DD, or null"));
    else
      *d = day;
  };
  date("from", &out->from);
  date("to", &out->to);
  const auto z = zoneFromName(zone);
  if (!z)
    p.invalid("zone",
              QStringLiteral("none, eafz, geojson, circle, rect or polygon"));
  else
    x.zone = *z;
  if (!p.ok()) {
    if (error)
      *error = p.error();
    return false;
  }
  if (x.latMin > x.latMax)
    std::swap(x.latMin, x.latMax);
  if (x.lonMin > x.lonMax)
    std::swap(x.lonMin, x.lonMax);
  return true;
}

// ---- the service ----

CatalogService::CatalogService(Backend &backend)
    : Service(backend), faults_(std::make_shared<analysis::FaultIndex>()),
      figures_(std::make_unique<QTemporaryDir>(
          QDir::temp().filePath(QStringLiteral("skg-figures-XXXXXX")))) {
  kept_ = events_ = std::make_shared<const std::vector<analysis::Event>>();
  // The filter as last set.
  const QSettings *st = backend.qsettings();
  CatalogFilter f;
  cbi::CatalogSelection &x = f.selection;
  const Zone zones[] = {Zone::None,   Zone::Eafz, Zone::GeoJson,
                        Zone::Circle, Zone::Rect, Zone::Polygon};
  x.zone = zones[std::clamp(st->value(key("filter/zone"), 0).toInt(), 0, 5)];
  x.polygons = cbi::polygonsFromArgs(st->value(key("filter/polygons")));
  x.areaName = st->value(key("filter/areaName")).toString();
  // A polygon zone without its rings (an older or edited file): the whole
  // catalogue rather than a selection that keeps nothing.
  if (x.zone == Zone::Polygon && x.polygons.empty())
    x.zone = Zone::None;
  x.zoneFile = st->value(key("filter/zoneFile")).toString().trimmed();
  for (const QString &sx :
       st->value(key("filter/strands")).toString().split(QLatin1Char(',')))
    if (!sx.trimmed().isEmpty())
      x.strands << sx.trimmed();
  x.bufferKm =
      st->value(key("filter/bufferKm"), defaults::kFaultBufferKm).toDouble();
  x.centerLat = st->value(key("filter/lat"), defaults::kCentreLat).toDouble();
  x.centerLon = st->value(key("filter/lon"), defaults::kCentreLon).toDouble();
  x.radiusKm =
      st->value(key("filter/radiusKm"), defaults::kZoneRadiusKm).toDouble();
  const double la = st->value(key("filter/latMin"), 36.0).toDouble(),
               lb = st->value(key("filter/latMax"), 40.0).toDouble(),
               oa = st->value(key("filter/lonMin"), 36.0).toDouble(),
               ob = st->value(key("filter/lonMax"), 41.0).toDouble();
  x.latMin = std::min(la, lb);
  x.latMax = std::max(la, lb);
  x.lonMin = std::min(oa, ob);
  x.lonMax = std::max(oa, ob);
  x.decluster = st->value(key("filter/decluster"), false).toBool();
  x.homogenize = st->value(key("filter/homogenize"), false).toBool();
  const QDate from = st->value(key("filter/from"), kAnyDate).toDate();
  const QDate to = st->value(key("filter/to"), kAnyDate).toDate();
  if (from > kAnyDate)
    f.from = from;
  if (to > kAnyDate)
    f.to = to;
  f.minMag = st->value(key("filter/minMag"), 0.0).toDouble();
  f.maxDepthKm = st->value(key("filter/maxDepth"), 0.0).toDouble();
  filter_ = f;
}

CatalogService::~CatalogService() = default;

QString CatalogService::lang() const {
  return defaults::figureLanguage(backend().qsettings());
}

void CatalogService::say(const QString &message, bool warning) {
  message_ = message;
  warning_ = warning;
  emit messageChanged();
  changed();
}

void CatalogService::sayStation(const QString &message, bool warning) {
  stationMessage_ = message;
  stationWarning_ = warning;
}

void CatalogService::sayRegions(const QString &message, bool warning) {
  regionsMessage_ = message;
  regionsWarning_ = warning;
}

void CatalogService::changed() {
  emitEvent(s("catalog.changed"), {{s("state"), state()}});
}

void CatalogService::stationChangedNow() {
  emit stationChanged();
  emitEvent(s("catalog.stationChanged"), {{s("station"), stationState()}});
}

// ---- reading a file once ----

void CatalogService::remember(const QString &k, qint64 size,
                              const QDateTime &modified,
                              const CatalogEvents &events) {
  cache_.erase(std::remove_if(cache_.begin(), cache_.end(),
                              [&k](const Cached &c) { return c.key == k; }),
               cache_.end());
  cache_.insert(cache_.begin(), Cached{k, size, modified, events});
  if (cache_.size() > kCached)
    cache_.resize(kCached);
}

CatalogEvents CatalogService::cached(const QString &path,
                                     double utcOffsetHours) const {
  const QFileInfo fi(path);
  const QString k = fi.absoluteFilePath() + QLatin1Char('|') +
                    QString::number(utcOffsetHours);
  for (const Cached &c : cache_)
    if (c.key == k && c.size == fi.size() && c.modified == fi.lastModified())
      return c.events;
  return nullptr;
}

void CatalogService::keep(const QString &path, double utcOffsetHours,
                          const CatalogEvents &events) {
  const QFileInfo fi(path);
  if (!events || !fi.exists())
    return;
  remember(fi.absoluteFilePath() + QLatin1Char('|') +
               QString::number(utcOffsetHours),
           fi.size(), fi.lastModified(), events);
}

quint64 CatalogService::readEvents(const QString &path, double utcOffsetHours,
                                   bool wait, QObject *context, ReadDone done,
                                   const QString &jobName,
                                   const QString &tool) {
  const QFileInfo fi(path);
  const QString k = fi.absoluteFilePath() + QLatin1Char('|') +
                    QString::number(utcOffsetHours);
  const qint64 size = fi.size();
  const QDateTime modified = fi.lastModified();
  for (const Cached &c : cache_)
    if (c.key == k && c.size == size && c.modified == modified) {
      done(Read{c.events, {}, -1});
      return 0;
    }
  const auto read = [path, utcOffsetHours] {
    Read r;
    try {
      r.events = std::make_shared<const std::vector<analysis::Event>>(
          analysis::loadEvents(path, utcOffsetHours));
    } catch (const std::exception &e) {
      r.error = QString::fromUtf8(e.what());
      try {
        r.points = int(analysis::loadPointTable(path).size());
      } catch (const std::exception &) {
      }
    }
    return r;
  };
  if (wait) {
    const Read r = read();
    if (r.error.isEmpty())
      remember(k, size, modified, r.events);
    done(r);
    return 0;
  }
  if (const std::shared_ptr<Pending> p = pending_.value(k)) {
    p->waiters.push_back({context, context != nullptr, std::move(done)});
    return p->job;
  }
  auto pending = std::make_shared<Pending>();
  pending->waiters.push_back({context, context != nullptr, std::move(done)});
  pending_.insert(k, pending);
  auto result = std::make_shared<Read>();
  auto *job = new TaskJob(
      jobName, tool, fi.fileName(), [read, result](TaskContext &c) -> int {
        *result = read();
        c.log(result->error.isEmpty()
                  ? QStringLiteral("%1 events").arg(result->events->size())
                  : result->error);
        return result->error.isEmpty() ? 0 : 1;
      });
  QPointer<CatalogService> self(this);
  connect(job, &Job::stateChanged, this,
          [self, job, result, k, size, modified, pending] {
            if (!self || !ended(job) || self->pending_.value(k) != pending)
              return;
            self->pending_.remove(k);
            Read r = *result;
            if (job->state() == Job::State::Cancelled) {
              r.error = SharedText::tr("stopped");
              r.events.reset();
            }
            if (r.error.isEmpty() && r.events)
              self->remember(k, size, modified, r.events);
            for (const Pending::Waiter &w : pending->waiters)
              if (!w.hasContext || w.context)
                w.done(r);
          });
  pending->job = backend().jobs().start(job);
  return pending->job;
}

// ---- which catalogue ----

CatalogService::Choice CatalogService::savedChoice() const {
  const QSettings *st = backend().qsettings();
  Choice c;
  c.source = CatalogSource(std::clamp(
      st->value(key("catalogSource"), int(CatalogSource::File)).toInt(), 0, 2));
  c.path = st->value(key("catalog")).toString().trimmed();
  c.utcOffsetHours = st->value(key("catalogTz"), 0.0).toDouble();
  return c;
}

void CatalogService::saveChoice(const Choice &c) const {
  QSettings *st = backend().qsettings();
  st->setValue(key("catalogSource"), int(c.source));
  st->setValue(key("catalog"), c.path.trimmed());
  st->setValue(key("catalogTz"), c.utcOffsetHours);
}

void CatalogService::choose(const Choice &c, bool rememberIt) {
  choice_ = c;
  hasChoice_ = true;
  if (rememberIt)
    saveChoice(c);
  if (wanted_)
    load(choice_, false, false);
}

quint64 CatalogService::want(bool wait) {
  // Asked before wanted_ is set, so that the answer (choose()) does not
  // read by itself.
  if (!hasChoice_)
    emit choiceNeeded();
  if (!hasChoice_) {
    choice_ = savedChoice();
    hasChoice_ = true;
  }
  return load(choice_, wait, false);
}

quint64 CatalogService::open(const Choice &c, bool rememberIt, bool force,
                             bool wait) {
  choice_ = c;
  hasChoice_ = true;
  if (rememberIt)
    saveChoice(c);
  return load(c, wait, force);
}

quint64 CatalogService::load(const Choice &c, bool wait, bool force) {
  const bool first = !wanted_;
  wanted_ = true;
  const CatalogSource source = c.source;
  QString path =
      source == CatalogSource::BuiltIn ? QString() : c.path.trimmed();
  double offset = c.utcOffsetHours;
  if (source == CatalogSource::Study) {
    const study::StudyStore *st = backend().store();
    if (st->isOpen() && !st->study().catalog.isEmpty()) {
      path = st->study().catalogPath();
      offset = st->study().catalogUtcOffsetHours;
    } else {
      path.clear();
    }
  }
  const QString k =
      QStringLiteral("%1|%2|%3").arg(int(source)).arg(path).arg(offset);
  if (k == key_ && !force) {
    if (first)
      changed();
    return 0;
  }
  key_ = k;
  const auto take = [this, source, path, offset, k, wait](const Read &r) {
    if (k != key_)
      return; // a later choice took over
    loading_ = false;
    source_ = source;
    offset_ = offset;
    events_ = r.events ? r.events
                       : std::make_shared<const std::vector<analysis::Event>>();
    path_ = events_->empty() ? QString() : path;
    file_ = path.isEmpty() || (!r.error.isEmpty() && r.points < 0) ? QString()
                                                                   : path;
    switch (source) {
    case CatalogSource::BuiltIn:
      name_ = SharedText::tr("the built-in list");
      break;
    case CatalogSource::Study:
      name_ = SharedText::tr("the study's catalog (%1)")
                  .arg(QFileInfo(path).fileName());
      break;
    case CatalogSource::File:
      name_ = QFileInfo(path).fileName();
      break;
    }
    emit loadingChanged();
    if (source != CatalogSource::BuiltIn && path.isEmpty())
      say(QString());
    else if (r.error == QLatin1String("missing"))
      say(SharedText::tr("%1 is not there.").arg(path), true);
    else if (!r.error.isEmpty() && r.points >= 0)
      say(SharedText::tr(
              "%1 has no Date and Magnitude columns: its %n epicentre(s) "
              "can be split into regions, the other steps need those "
              "columns.",
              nullptr, r.points)
              .arg(QFileInfo(path).fileName()));
    else if (!r.error.isEmpty())
      say(SharedText::tr("Cannot read the catalog: %1").arg(r.error), true);
    else
      say(SharedText::tr("Catalog: %n event(s)", nullptr,
                         int(events_->size())));
    emit catalogChanged();
    recompute();
    applyFilter(filter_, wait);
  };
  if (source == CatalogSource::BuiltIn) {
    Read r;
    r.events = std::make_shared<const std::vector<analysis::Event>>(
        study::builtInEvents());
    take(r);
    return 0;
  }
  if (path.isEmpty() || !QFileInfo::exists(path)) {
    Read r;
    r.error = path.isEmpty() ? QString() : QStringLiteral("missing");
    take(r);
    return 0;
  }
  loading_ = true;
  emit loadingChanged();
  say(SharedText::tr("Reading %1…").arg(QFileInfo(path).fileName()));
  return readEvents(path, offset, wait, this, take,
                    SharedText::tr("Read the earthquake catalog"),
                    QStringLiteral("analysis"));
}

// ---- the filter ----

void CatalogService::saveFilter() const {
  QSettings *st = backend().qsettings();
  const cbi::CatalogSelection &x = filter_.selection;
  st->setValue(key("filter/from"), filter_.from.value_or(kAnyDate));
  st->setValue(key("filter/to"), filter_.to.value_or(kAnyDate));
  st->setValue(key("filter/minMag"), filter_.minMag);
  st->setValue(key("filter/maxDepth"), filter_.maxDepthKm);
  st->setValue(key("filter/zone"), int(x.zone));
  st->setValue(key("filter/zoneFile"), x.zoneFile);
  st->setValue(key("filter/strands"), x.strands.join(QStringLiteral(", ")));
  st->setValue(key("filter/bufferKm"), x.bufferKm);
  st->setValue(key("filter/lat"), x.centerLat);
  st->setValue(key("filter/lon"), x.centerLon);
  st->setValue(key("filter/radiusKm"), x.radiusKm);
  st->setValue(key("filter/latMin"), x.latMin);
  st->setValue(key("filter/latMax"), x.latMax);
  st->setValue(key("filter/lonMin"), x.lonMin);
  st->setValue(key("filter/lonMax"), x.lonMax);
  st->setValue(key("filter/polygons"),
               QString::fromUtf8(QJsonDocument(QJsonArray::fromVariantList(
                                                   cbi::polygonsToArgs(
                                                       x.polygons)))
                                     .toJson(QJsonDocument::Compact)));
  st->setValue(key("filter/areaName"), x.areaName);
  st->setValue(key("filter/decluster"), x.decluster);
  st->setValue(key("filter/homogenize"), x.homogenize);
}

bool CatalogService::setFilter(const CatalogFilter &f, bool apply, Error *error,
                               quint64 *jobId, bool wait) {
  if (jobId)
    *jobId = 0;
  const bool differs = toJson(f) != toJson(filter_);
  filter_ = f;
  saveFilter();
  if (differs) {
    emit filterChanged();
    changed();
  }
  if (!apply)
    return true;
  if (f.selection.zone == Zone::GeoJson && f.selection.zoneFile.isEmpty())
    return fail(error, s("catalog.zoneFileMissing"),
                StepText::tr("Choose the fault GeoJSON file."));
  if (f.selection.zone == Zone::Polygon && f.selection.polygons.empty())
    return fail(error, s("catalog.polygonMissing"),
                StepText::tr("No polygon yet: draw one on the Map page, or "
                             "pick provinces there, and use it as the catalog "
                             "filter."));
  const quint64 id = applyFilter(f, wait);
  if (jobId)
    *jobId = id;
  return true;
}

bool CatalogService::applyArea(double latMin, double latMax, double lonMin,
                               double lonMax, Error *error, quint64 *jobId,
                               bool wait) {
  if (!(std::isfinite(latMin) && std::isfinite(latMax) &&
        std::isfinite(lonMin) && std::isfinite(lonMax)))
    return fail(error, errors::kInvalidParams,
                QStringLiteral("area: four numbers"),
                {{s("param"), s("area")}});
  CatalogFilter f = filter_;
  f.selection.zone = Zone::Rect;
  f.selection.latMin = std::min(latMin, latMax);
  f.selection.latMax = std::max(latMin, latMax);
  f.selection.lonMin = std::min(lonMin, lonMax);
  f.selection.lonMax = std::max(lonMin, lonMax);
  return setFilter(f, true, error, jobId, wait);
}

quint64 CatalogService::applyFilter(const CatalogFilter &filter, bool wait) {
  filter_ = filter;
  const int serial = ++filterSerial_;
  const CatalogEvents events = events_;
  struct Out {
    std::vector<analysis::Event> selected;
    QString error;
  };
  const auto work = [events, filter] {
    Out o;
    try {
      o.selected = applyCatalogFilter(*events, filter);
    } catch (const std::exception &e) {
      o.error = QString::fromUtf8(e.what());
    }
    return o;
  };
  const auto take = [this, serial](Out o) {
    if (serial != filterSerial_)
      return;
    filtering_ = false;
    kept_ = std::make_shared<const std::vector<analysis::Event>>(
        std::move(o.selected));
    selectionReady_ = o.error.isEmpty();
    if (!o.error.isEmpty())
      say(SharedText::tr("Cannot apply the selection: %1").arg(o.error), true);
    emit selectionChanged();
    changed();
  };
  const bool heavy = events->size() >= kFilterInBackground ||
                     filter.selection.decluster || filter.selection.homogenize;
  if (wait || !heavy) {
    take(work());
    return 0;
  }
  filtering_ = true;
  emit selectionChanged();
  changed();
  auto result = std::make_shared<Out>();
  QPointer<CatalogService> self(this);
  auto *job = new TaskJob(
      SharedText::tr("Select the catalog's events"), QStringLiteral("analysis"),
      filter.text(), [work, result](TaskContext &c) -> int {
        *result = work();
        c.log(
            result->error.isEmpty()
                ? QStringLiteral("%1 events kept").arg(result->selected.size())
                : result->error);
        return result->error.isEmpty() ? 0 : 1;
      });
  connect(job, &Job::stateChanged, this, [self, job, result, take] {
    if (!self || !ended(job))
      return;
    take(std::move(*result));
  });
  return backend().jobs().start(job);
}

CatalogService::Summary CatalogService::summary() const {
  Summary sm;
  sm.kept = int(kept_->size());
  sm.total = int(events_->size());
  if (kept_->empty())
    return sm;
  std::vector<double> mags;
  mags.reserve(kept_->size());
  double lo = kept_->front().epoch, hi = lo;
  for (const analysis::Event &e : *kept_) {
    mags.push_back(e.mag);
    lo = std::min(lo, e.epoch);
    hi = std::max(hi, e.epoch);
  }
  sm.mc = cbi::maxCurvatureMc(mags);
  sm.first = lo;
  sm.last = hi;
  const study::CatalogSummary cs = study::summarize(*kept_);
  sm.sparse = cs.ok && cs.floor > defaults::kSparseCatalogMag;
  sm.floor = cs.floor;
  sm.floorEvents = cs.events;
  return sm;
}

bool CatalogService::exportCsv(const QString &path, int *count,
                               Error *error) const {
  if (kept_->empty())
    return fail(error, s("catalog.nothingKept"),
                tr("No events are kept: nothing to write."));
  try {
    analysis::writeAfadCsv(*kept_, path);
  } catch (const std::exception &e) {
    return fail(error, s("catalog.writeFailed"), QString::fromUtf8(e.what()));
  }
  if (count)
    *count = int(kept_->size());
  return true;
}

bool CatalogService::canHandOn() const {
  return choice_.source != CatalogSource::BuiltIn && !file_.isEmpty();
}

QVariantMap CatalogService::indicatorsArgs() const {
  const CatalogFilter &f = filter_;
  const cbi::CatalogSelection &x = f.selection;
  QVariantMap a;
  if (choice_.source != CatalogSource::BuiltIn && !file_.isEmpty())
    a.insert(QStringLiteral("catalog"), file_);
  a.insert(QStringLiteral("zone"), zoneName(x.zone));
  switch (x.zone) {
  case Zone::Eafz:
  case Zone::GeoJson:
    a.insert(QStringLiteral("zoneFile"), x.zoneFile);
    a.insert(QStringLiteral("strands"), x.strands);
    a.insert(QStringLiteral("bufferKm"), x.bufferKm);
    break;
  case Zone::Circle:
    a.insert(QStringLiteral("lat"), x.centerLat);
    a.insert(QStringLiteral("lon"), x.centerLon);
    a.insert(QStringLiteral("radiusKm"), x.radiusKm);
    break;
  case Zone::Rect:
    a.insert(QStringLiteral("area"),
             QVariantList{x.latMin, x.latMax, x.lonMin, x.lonMax});
    break;
  case Zone::Polygon:
    a.insert(QStringLiteral("polygons"), cbi::polygonsToArgs(x.polygons));
    a.insert(QStringLiteral("areaName"), x.areaName);
    break;
  case Zone::None:
    break;
  }
  if (f.from)
    a.insert(QStringLiteral("start"), *f.from);
  a.insert(QStringLiteral("homogenize"), x.homogenize);
  a.insert(QStringLiteral("decluster"), x.decluster);
  return a;
}

// ---- fault lines ----

QString CatalogService::savedFaultsPath() const {
  return backend().qsettings()->value(key("faults")).toString();
}

void CatalogService::setFaults(const QString &path, bool wait) {
  const QString p = path.trimmed();
  if (p == faultsPath_ && (!p.isEmpty() || faults_->empty()))
    return;
  backend().qsettings()->setValue(key("faults"), p);
  const auto take = [this, p](std::optional<analysis::FaultIndex> faults,
                              const QString &error) {
    faults_ =
        faults
            ? std::make_shared<const analysis::FaultIndex>(std::move(*faults))
            : std::make_shared<const analysis::FaultIndex>();
    faultsPath_ = faults ? p : QString();
    if (!error.isEmpty())
      say(SharedText::tr("Cannot read the shapefile: %1").arg(error), true);
    else if (faults)
      say(SharedText::tr("Faults: %n segment(s)", nullptr,
                         int(faults_->faults().size())));
    emit faultsChanged();
    changed();
    recompute();
  };
  if (p.isEmpty() || !QFileInfo::exists(p)) {
    take(std::nullopt, QString());
    return;
  }
  using Out = std::pair<std::optional<analysis::FaultIndex>, QString>;
  const auto read = [p]() -> Out {
    try {
      return {analysis::loadFaults(p), QString()};
    } catch (const std::exception &e) {
      return {std::nullopt, QString::fromUtf8(e.what())};
    }
  };
  if (wait) {
    auto [f, e] = read();
    take(std::move(f), e);
    return;
  }
  auto result = std::make_shared<Out>();
  QPointer<CatalogService> self(this);
  auto *job = new TaskJob(
      SharedText::tr("Read the fault lines"), QStringLiteral("analysis"),
      QFileInfo(p).fileName(), [read, result](TaskContext &c) -> int {
        *result = read();
        c.log(result->second.isEmpty() ? QStringLiteral("ok") : result->second);
        return result->second.isEmpty() ? 0 : 1;
      });
  connect(job, &Job::stateChanged, this, [self, job, result, take] {
    if (!self || !ended(job))
      return;
    take(std::move(result->first), result->second);
  });
  backend().jobs().start(job);
}

// ---- the station ----

QString CatalogService::savedTablePath() const {
  return backend().qsettings()->value(key("table")).toString();
}

quint64 CatalogService::setTable(const QString &path0, bool rememberIt,
                                 bool wait) {
  const QString path = path0.trimmed();
  const int serial = ++tableSerial_;
  if (path.isEmpty() || !QFileInfo::exists(path)) {
    tableLoading_ = false;
    table_.reset();
    tablePath_.clear();
    tableStation_.clear();
    folderStation_.clear();
    emit tableLoaded();
    recompute();
    return 0;
  }
  struct Out {
    std::shared_ptr<const fx::NpyTable> table;
    QString error;
  };
  const auto read = [path] {
    Out o;
    try {
      o.table = std::make_shared<const fx::NpyTable>(analysis::loadTable(path));
    } catch (const std::exception &e) {
      o.error = QString::fromUtf8(e.what());
    }
    return o;
  };
  const auto take = [this, serial, path, rememberIt](const Out &o) {
    if (serial != tableSerial_)
      return;
    tableLoading_ = false;
    tableStation_.clear();
    folderStation_.clear();
    if (!o.table) {
      table_.reset();
      tablePath_.clear();
      sayStation(FiguresText::tr("Cannot read the table: %1").arg(o.error),
                 true);
    } else {
      table_ = o.table;
      tablePath_ = path;
      if (rememberIt)
        backend().qsettings()->setValue(key("table"), path);
      // The fx run metadata beside the table carries the station and window.
      QString meta = path;
      meta.replace(QRegularExpression(QStringLiteral(
                       "_(chaos_)?features(_etiketli)?\\.(npy|csv)$")),
                   QStringLiteral("_run_metadata.json"));
      QFile f(meta);
      if (meta != path && f.open(QIODevice::ReadOnly)) {
        const QJsonObject m = QJsonDocument::fromJson(f.readAll()).object();
        tableStation_ =
            m.value(QStringLiteral("station"))
                .toString(m.value(QStringLiteral("STATION")).toString());
        const double win =
            m.value(QStringLiteral("win_sec"))
                .toDouble(m.value(QStringLiteral("WIN_SEC")).toDouble(200));
        winSec_ = win > 0 ? win : 200;
      }
      // SCAP-style tables sit under <results>/<STATION>/<event>/<channel>/.
      const QStringList parts = QFileInfo(path).absolutePath().split(
          QLatin1Char('/'), Qt::SkipEmptyParts);
      if (parts.size() >= 3 && parts.last().size() == 1)
        folderStation_ = parts[parts.size() - 3];
      sayStation(
          FiguresText::tr("%1: %n window(s), %2 columns", nullptr, table_->rows)
              .arg(QFileInfo(path).fileName())
              .arg(table_->fields.size()));
    }
    emit tableLoaded();
    recompute();
  };
  if (wait) {
    take(read());
    return 0;
  }
  tableLoading_ = true;
  sayStation(FiguresText::tr("Reading the feature table…"));
  stationChangedNow();
  auto result = std::make_shared<Out>();
  QPointer<CatalogService> self(this);
  auto *job = new TaskJob(
      FiguresText::tr("Read the feature table"), QStringLiteral("analysis"),
      QFileInfo(path).fileName(), [read, result, path](TaskContext &c) -> int {
        *result = read();
        c.log(result->error.isEmpty()
                  ? QFileInfo(path).fileName()
                  : QStringLiteral("%1: %2").arg(path, result->error));
        return 0;
      });
  connect(job, &Job::stateChanged, this, [self, job, result, take] {
    if (!self || !ended(job))
      return;
    take(*result);
  });
  return backend().jobs().start(job);
}

std::optional<analysis::Station>
CatalogService::setStation(const QString &code,
                           std::optional<analysis::Station> position,
                           const QString &stationList) {
  station_ = code.trimmed().toUpper();
  position_.reset();
  if (position) {
    analysis::Station st = *position;
    st.code = station_;
    position_ = st;
  } else if (!station_.isEmpty()) {
    const QString list = stationList.trimmed().isEmpty()
                             ? kEmbeddedStations
                             : stationList.trimmed();
    try {
      const auto stations = analysis::loadStations(list);
      position_ = analysis::findStation(stations, station_);
      if (!position_)
        sayStation(
            FiguresText::tr("Station %1 is not in %2; set its position by "
                            "hand.")
                .arg(station_, list),
            true);
    } catch (const std::exception &e) {
      sayStation(FiguresText::tr("Cannot read the station list: %1")
                     .arg(QString::fromUtf8(e.what())),
                 true);
    }
  }
  recompute();
  return position_;
}

void CatalogService::recompute() {
  spanStart_ = spanEnd_ = 0;
  eventsAtStation_.clear();
  mainEvent_.reset();
  if (hasTable()) {
    double lo = 1e18, hi = -1e18;
    for (int r = 0; r < table_->rows; ++r)
      if (const auto span = analysis::windowSpan(*table_, r, winSec_)) {
        lo = std::min(lo, span->start);
        hi = std::max(hi, span->end);
      }
    if (hi > lo) {
      spanStart_ = lo;
      spanEnd_ = hi;
    }
  }
  if (position_ && !events_->empty()) {
    std::vector<analysis::Event> inRange;
    if (spanEnd_ > spanStart_) {
      // Whole UTC days, as SCAP (the last day included).
      analysis::EventQuery q;
      q.startEpoch = std::floor(spanStart_ / 86400.0) * 86400.0;
      q.endEpoch = std::ceil(spanEnd_ / 86400.0) * 86400.0;
      inRange = analysis::selectEvents(*events_, q);
    } else
      inRange = *events_;
    eventsAtStation_ =
        analysis::eventsForStation(inRange, position_->lat, position_->lon);
    mainEvent_ = analysis::mainEvent(eventsAtStation_);
  }
  stationChangedNow();
}

std::vector<CatalogService::StationEvent>
CatalogService::stationEvents() const {
  std::vector<StationEvent> out;
  out.reserve(eventsAtStation_.size());
  const QString l = lang();
  for (const analysis::EventAtStation &e : eventsAtStation_) {
    StationEvent r{e, {}, {}, -1};
    if (!faults_->empty())
      if (const auto n = faults_->nearest(e.event.lat, e.event.lon)) {
        r.faultName = n->fault->label();
        r.faultKm = n->km;
        r.faultSide = n->direction(l);
      }
    out.push_back(std::move(r));
  }
  return out;
}

std::optional<CatalogService::FaultNear> CatalogService::stationFault() const {
  if (!position_ || faults_->empty())
    return std::nullopt;
  const auto n = faults_->nearest(position_->lat, position_->lon);
  if (!n)
    return std::nullopt;
  return FaultNear{n->fault->label(), n->direction(lang()),
                   analysis::Fault::typeName(n->fault->typeCode),
                   n->fault->slip, n->km};
}

QStringList CatalogService::plottableColumns() const {
  return hasTable() ? analysis::plottableColumns(*table_) : QStringList();
}

namespace {
QJsonObject stationEventJson(const CatalogService::StationEvent &r,
                             const QString &lang) {
  const analysis::EventAtStation &e = r.e;
  return {{s("time"), timeOf(e.event.epoch)},
          {s("mag"), jsonNumber(e.event.mag)},
          {s("depth"), jsonNumber(e.event.depthKm)},
          {s("place"), e.event.place},
          {s("km"), jsonNumber(e.km)},
          {s("bearing"), jsonNumber(e.bearing)},
          {s("direction"), analysis::compassDirection(e.bearing, lang)},
          {s("band"), e.band >= 0 ? analysis::scapBands()[size_t(e.band)].name
                                  : QString()},
          {s("faultName"), r.faultName},
          {s("faultKm"), r.faultKm < 0 ? QJsonValue() : QJsonValue(r.faultKm)},
          {s("faultSide"), r.faultSide}};
}
} // namespace

QJsonArray CatalogService::stationEventsJson() const {
  QJsonArray out;
  const QString l = lang();
  for (const StationEvent &r : stationEvents())
    out.append(stationEventJson(r, l));
  return out;
}

QJsonObject CatalogService::stationState() const {
  QJsonValue position, main, fault;
  if (position_)
    position = QJsonObject{{s("code"), position_->code},
                           {s("lat"), position_->lat},
                           {s("lon"), position_->lon}};
  if (mainEvent_)
    main = stationEventJson(StationEvent{*mainEvent_, {}, {}, -1}, lang());
  if (const auto f = stationFault())
    fault = QJsonObject{{s("name"), f->name},
                        {s("km"), f->km},
                        {s("side"), f->side},
                        {s("type"), f->type},
                        {s("slip"), f->slip}};
  const bool span = spanEnd_ > spanStart_;
  return {{s("tablePath"), tablePath_},
          {s("loading"), tableLoading_},
          {s("rows"), hasTable() ? table_->rows : 0},
          {s("columns"), jsonStrings(plottableColumns())},
          {s("winSec"), winSec_},
          {s("tableStation"), tableStation_},
          {s("folderStation"), folderStation_},
          {s("code"), station_},
          {s("position"), position},
          {s("spanStart"), span ? timeOf(spanStart_) : QJsonValue()},
          {s("spanEnd"), span ? timeOf(spanEnd_) : QJsonValue()},
          {s("eventCount"), int(eventsAtStation_.size())},
          {s("mainEvent"), main},
          {s("nearestFault"), fault},
          {s("message"), stationMessage_},
          {s("messageIsWarning"), stationWarning_}};
}

bool CatalogService::exportStationEvents(const QString &path, int *count,
                                         Error *error) const {
  if (eventsAtStation_.empty())
    return fail(error, s("catalog.noStationEvents"),
                tr("No earthquakes are listed around the station."));
  QSaveFile f(path);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
    return fail(error, s("catalog.writeFailed"),
                PaneText::tr("Could not write %1.").arg(path));
  f.write("\xEF\xBB\xBF");
  const QStringList header{
      EventsText::tr("Time (UTC)"),    EventsText::tr("M"),
      EventsText::tr("Depth (km)"),    EventsText::tr("Place"),
      EventsText::tr("Distance (km)"), EventsText::tr("Direction"),
      EventsText::tr("Band"),          EventsText::tr("Nearest fault"),
      EventsText::tr("Fault (km)"),    EventsText::tr("Side of fault")};
  f.write(header.join(QLatin1Char(',')).toUtf8() + '\n');
  const QString l = lang();
  const std::vector<StationEvent> rows = stationEvents();
  for (const StationEvent &r : rows) {
    const analysis::EventAtStation &e = r.e;
    const QStringList cells{
        QDateTime::fromMSecsSinceEpoch(qint64(e.event.epoch * 1000),
                                       QTimeZone::utc())
            .toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")),
        QString::number(e.event.mag, 'f', 1),
        QString::number(e.event.depthKm, 'f', 1),
        e.event.place,
        QString::number(e.km, 'f', 1),
        analysis::compassDirection(e.bearing, l),
        e.band >= 0 ? analysis::scapBands()[size_t(e.band)].name : QString(),
        r.faultName,
        r.faultKm < 0 ? QString() : QString::number(r.faultKm, 'f', 1),
        r.faultSide};
    QStringList quoted;
    for (const QString &c : cells)
      quoted << csvCell(c);
    f.write(quoted.join(QLatin1Char(',')).toUtf8() + '\n');
  }
  if (!f.commit())
    return fail(error, s("catalog.writeFailed"),
                PaneText::tr("Could not write %1.").arg(path));
  if (count)
    *count = int(rows.size());
  return true;
}

// ---- figures ----

QString CatalogService::figurePath(const QString &slot, bool svg) const {
  return figures_->filePath(
      slot + (svg ? QStringLiteral(".svg") : QStringLiteral(".png")));
}

bool CatalogService::renderFigure(const Figure &f, const QString &path0,
                                  bool svg, double scale, FigureFile *out,
                                  Error *error) const {
  using Kind = Figure::Kind;
  analysis::DrawFn draw;
  QSize natural;
  QString note, slot;
  const QString l = lang();
  if (f.kind == Kind::StationMap) {
    if (!position_)
      return fail(error, s("catalog.noStation"),
                  PaneText::tr("Set the station (a feature table from the "
                               "Features tab names it) to see the events "
                               "around it."));
    analysis::MapSpec spec;
    spec.lang = l;
    spec.station = *position_;
    spec.events = eventsAtStation_;
    spec.mainEvent = mainEvent_;
    spec.extentKm = f.extentKm;
    const auto faults = faults_; // alive while the drawing runs
    spec.faults = faults->empty() ? nullptr : faults.get();
    spec.showFaults = f.showFaults;
    spec.title = position_->code;
    draw = [spec, faults](QPainter &p, const QRectF &r) {
      analysis::drawMap(p, r, spec);
    };
    natural = QSize(800, 700);
    slot = QStringLiteral("station-map");
  } else if (f.kind == Kind::Region) {
    if (!regions_ || !regions_->done || !regions_->result.table)
      return fail(error, s("catalog.noRegions"),
                  tr("No regions run has finished yet."));
    const std::shared_ptr<RegionsRun> run = regions_;
    analysis::RegionRunOptions options = run->options;
    options.lang = l;
    const int which = f.map;
    draw = [run, options, which](QPainter &p, const QRectF &rect) {
      const analysis::Regions *regions =
          which >= 0 && which < int(run->result.results.size())
              ? &run->result.results[size_t(which)]
              : nullptr;
      const analysis::RegionMapSpec spec = analysis::regionMapSpec(
          options, *run->result.table, regions, which != -2);
      analysis::drawRegionMap(p, rect, spec);
    };
    natural = analysis::regionMapSize(100);
    slot = QStringLiteral("region");
  } else {
    if (!hasTable() || f.column.isEmpty())
      return fail(error, s("catalog.noTable"),
                  PlotText::tr("Load a feature table to draw its columns."));
    analysis::MetricSeries series;
    try {
      series = analysis::metricSeries(*table_, f.column, winSec_);
    } catch (const std::exception &e) {
      return fail(error, s("catalog.badColumn"), QString::fromUtf8(e.what()));
    }
    analysis::PlotStyle style;
    style.lang = l;
    style.station = station_;
    style.channel = f.channel.trimmed();
    if (f.yMin && f.yMax)
      style.yRange = analysis::YRange{*f.yMin, *f.yMax};
    const auto events = eventsAtStation_;
    const auto main = mainEvent_;
    const auto days = analysis::daysOf(series);
    if (f.kind == Kind::Daily) {
      const QDate day = f.day;
      if (!day.isValid())
        return fail(error, errors::kInvalidParams,
                    QStringLiteral("figure.day: a day as YYYY-MM-DD"),
                    {{s("param"), s("figure.day")}});
      draw = [series, day, events, style](QPainter &p, const QRectF &r) {
        analysis::drawDaily(p, r, series, day, events, style);
      };
      natural = analysis::dailySize(150);
      const analysis::Areas a =
          analysis::areasOf(analysis::daySlice(series, day));
      note =
          PlotText::tr("%1: positive area %2, negative area %3 (value·minutes)")
              .arg(day.toString(Qt::ISODate))
              .arg(a.positive, 0, 'g', 4)
              .arg(a.negative, 0, 'g', 4);
    } else if (f.kind == Kind::Combined) {
      draw = [series, days, events, main, style](QPainter &p, const QRectF &r) {
        analysis::drawCombined(p, r, series, days, events, main, style);
      };
      natural = analysis::combinedSize(150);
      note = PlotText::tr("%n day(s) end to end", nullptr, int(days.size()));
    } else {
      if (!main)
        return fail(error, s("catalog.noMainEvent"),
                    PlotText::tr("No M5+ event in the period, so there is "
                                 "nothing to centre on."));
      const QDate eventDay = QDateTime::fromSecsSinceEpoch(
                                 qint64(main->event.epoch), QTimeZone::utc())
                                 .date();
      const auto window =
          analysis::centredDays(eventDay, days, std::max(1, f.windowDays));
      const analysis::EventAtStation me = *main;
      draw = [series, window, events, me, style](QPainter &p, const QRectF &r) {
        analysis::drawCentred(p, r, series, window, events, me, style);
      };
      natural = analysis::centredSize(150);
      note = PlotText::tr("%n day(s) around the M%1 of %2", nullptr,
                          int(window.size()))
                 .arg(main->event.mag, 0, 'f', 1)
                 .arg(eventDay.toString(Qt::ISODate));
    }
    if (events_->empty())
      note += PlotText::tr(" (no catalog: no earthquakes drawn)");
    slot = QStringLiteral("metric");
  }
  const QString path = path0.isEmpty() ? figurePath(slot, svg) : path0;
  FigureFile file;
  file.path = path;
  file.note = note;
  if (svg) {
    if (!analysis::renderSvg(path, natural, draw))
      return fail(error, s("catalog.writeFailed"),
                  PaneText::tr("Could not write %1.").arg(path));
    file.size = natural;
  } else {
    const QImage img =
        analysis::renderImage(natural * std::clamp(scale, 0.1, 8.0), draw);
    // Our own files are read back at once: written fast, not small.
    const bool ok =
        !img.isNull() && img.save(path, "PNG", path0.isEmpty() ? 100 : -1);
    if (!ok)
      return fail(error, s("catalog.writeFailed"),
                  PaneText::tr("Could not write %1.").arg(path));
    file.size = img.size();
  }
  if (out)
    *out = file;
  return true;
}

quint64 CatalogService::exportDailyFigures(const Figure &f, const QString &dir,
                                           double scale, Error *error) {
  if (!hasTable() || f.column.isEmpty()) {
    fail(error, s("catalog.noTable"),
         PlotText::tr("Load a feature table to draw its columns."));
    return 0;
  }
  analysis::MetricSeries series;
  try {
    series = analysis::metricSeries(*table_, f.column, winSec_);
  } catch (const std::exception &e) {
    fail(error, s("catalog.badColumn"), QString::fromUtf8(e.what()));
    return 0;
  }
  analysis::PlotStyle style;
  style.lang = lang();
  style.station = station_;
  style.channel = f.channel.trimmed();
  if (f.yMin && f.yMax)
    style.yRange = analysis::YRange{*f.yMin, *f.yMax};
  const auto events = eventsAtStation_;
  const auto main = mainEvent_;
  const QString column = f.column;
  const QString prefix = QDir(dir).filePath(QStringLiteral("%1_%2%3").arg(
      station_.isEmpty() ? QStringLiteral("figure") : station_, column,
      style.channel.isEmpty() ? QString() : QLatin1Char('_') + style.channel));
  auto *job = new TaskJob(
      PlotText::tr("figures %1").arg(column), QStringLiteral("analysis"),
      PlotText::tr("daily figures of %1 into %2").arg(column, dir),
      [=](TaskContext &ctx) -> int {
        const auto days = analysis::daysOf(series);
        int n = 0;
        for (const QDate &d : days) {
          if (ctx.cancelled())
            return 130;
          const QImage img = analysis::renderImage(
              analysis::dailySize(150) * scale,
              [&](QPainter &p, const QRectF &r) {
                analysis::drawDaily(p, r, series, d, events, style);
              });
          const QString path = prefix + QLatin1Char('_') +
                               d.toString(QStringLiteral("yyyy_MM_dd")) +
                               QStringLiteral(".png");
          if (!img.save(path)) {
            ctx.log(PlotText::tr("could not write %1").arg(path));
            return 1;
          }
          ++n;
          ctx.progress(double(n) / double(days.size()),
                       d.toString(Qt::ISODate));
        }
        const QImage all = analysis::renderImage(
            analysis::combinedSize(150) * scale,
            [&](QPainter &p, const QRectF &r) {
              analysis::drawCombined(p, r, series, days, events, main, style);
            });
        all.save(prefix + QStringLiteral("_all_days.png"));
        ctx.log(PlotText::tr(
                    "%n daily figure(s) and the combined one written to %1",
                    nullptr, n)
                    .arg(dir));
        return 0;
      });
  return backend().jobs().start(job);
}

// ---- labels and the grid ----

bool CatalogService::labelWindows(double winSec, Labels *out, Error *error) {
  if (!hasTable())
    return fail(error, s("catalog.noTable"),
                LabelsText::tr("Load a feature table first."));
  if (events_->empty())
    return fail(error, s("catalog.noEvents"),
                LabelsText::tr("Load the earthquake catalog to label %1.")
                    .arg(QFileInfo(tablePath_).fileName()));
  fx::NpyTable table = *table_;
  analysis::LabelOptions opt;
  opt.winSec = winSec;
  opt.lang = lang();
  if (position_) {
    opt.stationLat = position_->lat;
    opt.stationLon = position_->lon;
  }
  const analysis::LabelSummary sum =
      analysis::labelWindows(table, *events_, opt);
  QString base = tablePath_;
  base.replace(QRegularExpression(QStringLiteral("(_etiketli)?\\.(npy|csv)$")),
               QString());
  const QString csv = base + QStringLiteral("_etiketli.csv"),
                npy = base + QStringLiteral("_etiketli.npy");
  bool ok = analysis::writeCsv(csv, table);
  try {
    ok = fx::writeNpy(npy, table) && ok;
  } catch (const std::exception &e) {
    return fail(error, s("catalog.writeFailed"), QString::fromUtf8(e.what()));
  }
  if (!ok)
    return fail(error, s("catalog.writeFailed"),
                LabelsText::tr("Could not write %1.").arg(csv));
  if (out)
    *out = Labels{sum.windows, sum.withEvents, csv, npy};
  return true;
}

quint64 CatalogService::buildGrid(const QStringList &paths,
                                  const QString &column0, int maxDays,
                                  Error *error) {
  const QString column = column0.trimmed();
  if (paths.isEmpty() || column.isEmpty()) {
    fail(error, errors::kInvalidParams,
         QStringLiteral("tables and column are needed"),
         {{s("param"), paths.isEmpty() ? s("tables") : s("column")}});
    return 0;
  }
  const QString l = lang();
  // The loaded station's events; the other stations get none.
  const auto events = eventsAtStation_;
  const double winSec = winSec_;
  const QString out = figurePath(QStringLiteral("grid"), false);
  struct Built {
    QSize size;
    int stations = 0, days = 0;
    bool ok = false;
  };
  auto built = std::make_shared<Built>();
  auto *job = new TaskJob(
      GridText::tr("grid %1").arg(column), QStringLiteral("analysis"),
      GridText::tr("%n station(s), column %1", nullptr, paths.size())
          .arg(column),
      [=](TaskContext &ctx) -> int {
        struct Entry {
          QString station;
          analysis::MetricSeries series;
          std::vector<QDate> days;
        };
        std::vector<Entry> entries;
        for (const QString &p : paths) {
          try {
            const fx::NpyTable t = analysis::loadTable(p);
            Entry e;
            e.series = analysis::metricSeries(t, column, winSec);
            e.days = analysis::daysOf(e.series);
            // Station from the file name's prefix.
            QString name = QFileInfo(p).completeBaseName();
            name.replace(
                QRegularExpression(QStringLiteral("_(chaos_)?features.*$")),
                QString());
            e.station = name;
            entries.push_back(std::move(e));
          } catch (const std::exception &ex) {
            ctx.log(GridText::tr("%1: %2 (skipped)")
                        .arg(p, QString::fromUtf8(ex.what())));
          }
        }
        if (entries.empty())
          return 1;
        std::set<QDate> common(entries[0].days.begin(), entries[0].days.end());
        for (size_t i = 1; i < entries.size(); ++i) {
          std::set<QDate> next;
          for (const QDate &d : entries[i].days)
            if (common.count(d))
              next.insert(d);
          common = next;
        }
        std::vector<QDate> days(common.begin(), common.end());
        if (int(days.size()) > maxDays)
          days.resize(size_t(std::max(1, maxDays)));
        if (days.empty()) {
          ctx.log(GridText::tr("the tables share no day"));
          return 1;
        }
        analysis::GridSpec spec;
        spec.title = analysis::metricTitle(column, l);
        for (const Entry &e : entries)
          spec.rowLabels << e.station;
        for (const QDate &d : days)
          spec.colLabels << d.toString(QStringLiteral("dd/MM"));
        int done = 0;
        const int total = int(entries.size() * days.size());
        const QImage grid = analysis::composeGrid(spec, [&](int row, int col) {
          if (ctx.cancelled())
            return QImage();
          analysis::PlotStyle style;
          style.lang = l;
          style.station = entries[size_t(row)].station;
          style.showDepthBar = false;
          style.showDistanceLegend = false;
          style.showAreaLegend = false;
          const QImage img = analysis::renderImage(
              analysis::dailySize(100), [&](QPainter &p, const QRectF &r) {
                analysis::drawDaily(p, r, entries[size_t(row)].series,
                                    days[size_t(col)], events, style);
              });
          ++done;
          ctx.progress(double(done) / total,
                       QStringLiteral("%1/%2").arg(done).arg(total));
          return img;
        });
        if (ctx.cancelled())
          return 130;
        if (!grid.save(out, "PNG")) {
          ctx.log(PaneText::tr("Could not write %1.").arg(out));
          return 1;
        }
        built->size = grid.size();
        built->stations = int(entries.size());
        built->days = int(days.size());
        built->ok = true;
        return 0;
      });
  QPointer<CatalogService> self(this);
  connect(job, &Job::stateChanged, this, [self, job, built, out] {
    if (!self || !ended(job) || !built->ok || job->state() != Job::State::Done)
      return;
    self->grid_ = Grid{out, built->size, built->stations, built->days};
    emit self->gridChanged();
    self->emitEvent(
        s("catalog.gridChanged"),
        {{s("grid"), QJsonObject{{s("path"), out},
                                 {s("width"), built->size.width()},
                                 {s("height"), built->size.height()},
                                 {s("stations"), built->stations},
                                 {s("days"), built->days}}}});
  });
  return backend().jobs().start(job);
}

bool CatalogService::saveGrid(const QString &path, Error *error) const {
  const QImage img = grid_.path.isEmpty() ? QImage() : QImage(grid_.path);
  if (img.isNull())
    return fail(error, s("catalog.noGrid"), tr("No grid has been built yet."));
  if (!img.save(path))
    return fail(error, s("catalog.writeFailed"),
                GridText::tr("Could not write %1.").arg(path));
  return true;
}

// ---- sub-regions ----

CatalogService::RegionsSettings CatalogService::regionsSettings() const {
  const QSettings &st = *backend().qsettings();
  RegionsSettings r;
  r.methods = std::clamp(st.value(regionKey("methods"), 0).toInt(), 0, 2);
  r.regions = st.value(regionKey("regions"), 5).toInt();
  r.gridRows = st.value(regionKey("gridRows"), 10).toInt();
  r.gridCols = st.value(regionKey("gridCols"), 10).toInt();
  r.iterations = st.value(regionKey("iterations"), 5000).toInt();
  r.quantile = st.value(regionKey("quantile"), 0.15).toDouble();
  r.seed = st.value(regionKey("seed"), 42).toInt();
  r.area = st.value(regionKey("area")).toString();
  r.marker = st.value(regionKey("marker"), false).toBool();
  r.markerLat = st.value(regionKey("markerLat"), 0.0).toDouble();
  r.markerLon = st.value(regionKey("markerLon"), 0.0).toDouble();
  r.markerLabel = st.value(regionKey("markerLabel")).toString();
  r.provinces = st.value(regionKey("provinces")).toString();
  r.cities = st.value(regionKey("cities")).toString();
  r.showCountries = st.value(regionKey("showCountries"), true).toBool();
  r.showFaults = st.value(regionKey("showFaults"), true).toBool();
  r.showCities = st.value(regionKey("showCities"), true).toBool();
  r.maps = st.value(regionKey("maps"), true).toBool();
  r.dpi = st.value(regionKey("dpi"), 200).toInt();
  r.svg = st.value(regionKey("svg"), false).toBool();
  r.outDir = st.value(regionKey("outDir"),
                      QDir::home().filePath(QStringLiteral("regions")))
                 .toString();
  return r;
}

bool CatalogService::canRunRegions() const {
  return !file_.isEmpty() || (selectionReady_ && !kept_->empty());
}

bool CatalogService::regionOptions(
    const RegionsSettings &rs, analysis::RegionRunOptions *o,
    std::shared_ptr<const std::vector<analysis::Event>> *selection,
    QString *error) {
  o->outDir = rs.outDir.trimmed();
  if (o->outDir.isEmpty()) {
    *error = RegionsText::tr("Choose an output folder.");
    return false;
  }
  // The events the Catalog step keeps, written beside the results, when
  // they are not simply the catalogue file (a filter, or the built-in list).
  selection->reset();
  if (selectionReady_ && !kept_->empty() &&
      (filter_.active() || file_.isEmpty() ||
       source_ == CatalogSource::BuiltIn)) {
    *selection = kept_;
    o->catalogPath =
        QDir(o->outDir).filePath(QStringLiteral("catalog_selection.csv"));
  } else if (!file_.isEmpty()) {
    o->catalogPath = file_;
  } else {
    *error = RegionsText::tr("Choose a catalog in the Catalog step first.");
    return false;
  }
  const int m = std::clamp(rs.methods, 0, 2);
  o->som = m != 2;
  o->somMeanShift = m != 1;
  o->regions = rs.regions;
  o->gridRows = rs.gridRows;
  o->gridCols = rs.gridCols;
  o->iterations = rs.iterations;
  o->quantile = rs.quantile;
  o->seed = static_cast<quint64>(std::max(0, rs.seed));
  o->areaName = rs.area.trimmed();
  o->lang = lang();
  o->maps = rs.maps;
  o->svg = rs.svg;
  o->dpi = rs.dpi;
  if (rs.marker)
    o->marker = analysis::MapMarker{rs.markerLat, rs.markerLon,
                                    rs.markerLabel.trimmed()};
  try {
    const QString provinces = rs.provinces.trimmed();
    if (provinces != provincesPath_) {
      provinces_.reset();
      if (!provinces.isEmpty())
        provinces_ = std::make_shared<const analysis::ShapeLayer>(
            analysis::readShapefile(provinces));
      provincesPath_ = provinces;
    }
    const QString cities = rs.cities.trimmed();
    if (cities != citiesPath_ || (cities.isEmpty() && cities_.empty())) {
      cities_ = cities.isEmpty() ? analysis::eafzCities()
                                 : analysis::loadCities(cities);
      citiesPath_ = cities;
    }
  } catch (const std::exception &e) {
    provincesPath_ = QStringLiteral("\n"); // read again next time
    citiesPath_ = QStringLiteral("\n");
    *error = QString::fromUtf8(e.what());
    return false;
  }
  o->provinces = provinces_;
  o->provincesSource = provinces_ ? provincesPath_ : QString();
  if (rs.showCities) {
    o->cities = cities_;
    o->citiesSource = citiesPath_.isEmpty()
                          ? QStringLiteral("built-in (16 cities, EAFZ)")
                          : citiesPath_;
  }
  if (rs.showCountries) {
    o->countries = std::shared_ptr<const analysis::ShapeLayer>(
        &analysis::shippedCountries(), [](const analysis::ShapeLayer *) {});
    o->countriesSource =
        QStringLiteral("shipped (Natural Earth 5.1.1, 10m countries, tur)");
  }
  if (rs.showFaults) {
    if (!faults_->empty()) {
      o->faults = std::make_shared<const std::vector<analysis::FaultLine>>(
          analysis::faultLines(*faults_));
      o->faultsSource = faultsPath_;
    } else {
      // Not an active fault map: the maps say so in the legend and carry
      // the attribution. A missing file stops the run with the reason.
      try {
        o->faults = shippedFaultLines();
      } catch (const std::exception &e) {
        *error = RegionsText::tr("The shipped fault layer could not be read: "
                                 "%1. Untick \"faults\" to run without it.")
                     .arg(QString::fromUtf8(e.what()));
        return false;
      }
      o->faultsSource = QStringLiteral(
          "shipped (EFSM20 seismogenic fault sources, CC BY 4.0, "
          "doi:10.13127/efsm20)");
      o->faultsLabel = cbi::shippedFaultsLabel(o->lang);
      o->faultsCredit = cbi::shippedFaultsCredit(o->lang);
    }
  }
  return true;
}

quint64 CatalogService::runRegions(const RegionsSettings &rs, Error *error) {
  if (regionsJob_) {
    fail(error, s("catalog.busy"), tr("A regions run is already running."));
    return 0;
  }
  auto next = std::make_shared<RegionsRun>();
  std::shared_ptr<const std::vector<analysis::Event>> selection;
  QString why;
  if (!regionOptions(rs, &next->options, &selection, &why)) {
    sayRegions(why, true);
    emit regionsChanged();
    fail(error, s("catalog.regionsInvalid"), why);
    return 0;
  }
  // Remembered for the next session.
  QSettings &st = *backend().qsettings();
  st.setValue(regionKey("methods"), rs.methods);
  st.setValue(regionKey("regions"), rs.regions);
  st.setValue(regionKey("gridRows"), rs.gridRows);
  st.setValue(regionKey("gridCols"), rs.gridCols);
  st.setValue(regionKey("iterations"), rs.iterations);
  st.setValue(regionKey("quantile"), rs.quantile);
  st.setValue(regionKey("seed"), rs.seed);
  st.setValue(regionKey("area"), rs.area);
  st.setValue(regionKey("marker"), rs.marker);
  st.setValue(regionKey("markerLat"), rs.markerLat);
  st.setValue(regionKey("markerLon"), rs.markerLon);
  st.setValue(regionKey("markerLabel"), rs.markerLabel);
  st.setValue(regionKey("provinces"), rs.provinces);
  st.setValue(regionKey("cities"), rs.cities);
  st.setValue(regionKey("showCountries"), rs.showCountries);
  st.setValue(regionKey("showFaults"), rs.showFaults);
  st.setValue(regionKey("showCities"), rs.showCities);
  st.setValue(regionKey("maps"), rs.maps);
  st.setValue(regionKey("dpi"), rs.dpi);
  st.setValue(regionKey("svg"), rs.svg);
  st.setValue(regionKey("outDir"), rs.outDir);

  const analysis::RegionRunOptions &o = next->options;
  auto *job = new TaskJob(
      RegionsText::tr("Regions %1")
          .arg(QFileInfo(o.catalogPath).completeBaseName()),
      QStringLiteral("analysis"),
      o.som && o.somMeanShift ? RegionsText::tr("SOM and SOM + Mean Shift")
      : o.som ? RegionsText::tr("SOM, %n region(s)", nullptr, o.regions)
              : RegionsText::tr("SOM + Mean Shift"),
      [next, selection](TaskContext &ctx) -> int {
        if (selection) {
          try {
            QDir().mkpath(next->options.outDir);
            analysis::writeAfadCsv(*selection, next->options.catalogPath);
            ctx.log(QStringLiteral("%1 events -> %2")
                        .arg(selection->size())
                        .arg(next->options.catalogPath));
          } catch (const std::exception &e) {
            ctx.log(QStringLiteral("[ERROR] ") + QString::fromUtf8(e.what()));
            return 1;
          }
        }
        analysis::RegionRunHooks hooks;
        hooks.log = [&](const QString &m) { ctx.log(m); };
        hooks.shouldStop = [&] { return ctx.cancelled(); };
        hooks.progress = [&](int done, int total, const QString &what) {
          if (total > 0)
            ctx.progress(double(done) / total, what);
        };
        try {
          next->result = analysis::runRegions(next->options, hooks);
          next->done = true;
          return next->result.stopped ? 1 : 0;
        } catch (const std::exception &e) {
          ctx.log(QStringLiteral("[ERROR] ") + QString::fromUtf8(e.what()));
          return 1;
        }
      });
  QPointer<CatalogService> self(this);
  connect(job, &Job::stateChanged, this, [self, job, next] {
    if (!self || !ended(job) || self->regionsJob_ != job)
      return;
    const bool ok = job->state() == Job::State::Done;
    self->regionsJob_ = nullptr;
    if (next->done)
      self->regions_ = next;
    self->sayRegions(
        ok ? RegionsText::tr("Done: %1")
                 .arg(self->regions_ ? self->regions_->result.outDir
                                     : QString())
           : RegionsText::tr("The run did not finish; see the log."),
        !ok);
    emit self->regionsChanged();
    self->emitEvent(s("catalog.regionsChanged"),
                    {{s("regions"), self->regionsState()}});
  });
  regionsJob_ = job;
  sayRegions(RegionsText::tr("Running…"));
  const quint64 id = backend().jobs().start(job);
  emit regionsChanged();
  emitEvent(s("catalog.regionsChanged"), {{s("regions"), regionsState()}});
  return id;
}

quint64 CatalogService::regionsJobId() const {
  return regionsJob_ ? regionsJob_->id() : 0;
}

void CatalogService::stopRegions() {
  if (regionsJob_)
    regionsJob_->cancel();
}

bool CatalogService::regionsDone() const { return regions_ && regions_->done; }

QString CatalogService::regionsOutDir() const {
  return regionsDone() ? regions_->result.outDir : QString();
}

QList<CatalogService::RegionRow> CatalogService::regionRows() const {
  QList<RegionRow> rows;
  if (!regionsDone())
    return rows;
  const analysis::RegionRunResult &r = regions_->result;
  for (const analysis::Regions &g : r.results)
    for (const analysis::RegionSummary &sm : g.regions) {
      RegionRow row;
      row.method = methodText(g.method);
      row.id = sm.id;
      row.centerLat = sm.center[0];
      row.centerLon = sm.center[1];
      row.latMin = sm.latMin;
      row.latMax = sm.latMax;
      row.lonMin = sm.lonMin;
      row.lonMax = sm.lonMax;
      row.count = sm.count;
      row.file = QString::fromLatin1("%1_region_%2.csv")
                     .arg(analysis::methodPrefix(g.method))
                     .arg(sm.id);
      row.path = QDir(r.outDir).filePath(row.file);
      rows << row;
    }
  return rows;
}

QList<QPair<int, QString>> CatalogService::regionMaps() const {
  QList<QPair<int, QString>> maps;
  if (!regionsDone())
    return maps;
  const auto &results = regions_->result.results;
  for (int i = 0; i < int(results.size()); ++i)
    maps << qMakePair(i,
                      results[size_t(i)].method == analysis::RegionMethod::Som
                          ? RegionsText::tr("Regions: SOM")
                          : RegionsText::tr("Regions: SOM + Mean Shift"));
  maps << qMakePair(-1,
                    RegionsText::tr("Study area with faults and boundaries"));
  maps << qMakePair(-2, RegionsText::tr("Study area, events only"));
  return maps;
}

QString CatalogService::regionCatalog(int row, QString *name) const {
  const QList<RegionRow> rows = regionRows();
  if (row < 0 || row >= rows.size())
    return {};
  const RegionRow &r = rows[row];
  if (!QFileInfo::exists(r.path))
    return {};
  if (name)
    *name = RegionsText::tr("%1, region %2").arg(r.method).arg(r.id);
  return r.path;
}

QJsonObject CatalogService::regionsState() const {
  QJsonArray rows, maps;
  for (const RegionRow &r : regionRows())
    rows.append(QJsonObject{{s("method"), r.method},
                            {s("id"), r.id},
                            {s("centerLat"), r.centerLat},
                            {s("centerLon"), r.centerLon},
                            {s("latMin"), r.latMin},
                            {s("latMax"), r.latMax},
                            {s("lonMin"), r.lonMin},
                            {s("lonMax"), r.lonMax},
                            {s("count"), r.count},
                            {s("file"), r.file},
                            {s("path"), r.path}});
  for (const auto &m : regionMaps())
    maps.append(QJsonObject{{s("id"), m.first}, {s("title"), m.second}});
  return {{s("running"), regionsRunning()},
          {s("jobId"),
           regionsJob_ ? QJsonValue(double(regionsJob_->id())) : QJsonValue()},
          {s("done"), regionsDone()},
          {s("outDir"), regionsOutDir()},
          {s("rows"), rows},
          {s("maps"), maps},
          {s("message"), regionsMessage_},
          {s("messageIsWarning"), regionsWarning_},
          {s("canRun"), canRunRegions()}};
}

QJsonObject CatalogService::state() const {
  return {{s("source"), sourceText(source_)},
          {s("chosen"), sourceText(choice_.source)},
          {s("path"), path_},
          {s("file"), file_},
          {s("name"), name_},
          {s("utcOffsetHours"), offset_},
          {s("wanted"), wanted_},
          {s("loading"), loading_},
          {s("filtering"), filtering_},
          {s("eventCount"), int(events_->size())},
          {s("keptCount"), int(kept_->size())},
          {s("selectionReady"), selectionReady_},
          {s("filter"), toJson(filter_)},
          {s("filterText"), filter_.text()},
          {s("message"), message_},
          {s("messageIsWarning"), warning_},
          {s("canHandOn"), canHandOn()},
          {s("faultsPath"), faultsPath_},
          {s("faultSegments"), int(faults_->faults().size())}};
}

// ---- the contract ----

namespace {

QJsonObject eventJson(const analysis::Event &e) {
  return {{s("time"), timeOf(e.epoch)},  {s("lat"), jsonNumber(e.lat)},
          {s("lon"), jsonNumber(e.lon)}, {s("depth"), jsonNumber(e.depthKm)},
          {s("mag"), jsonNumber(e.mag)}, {s("type"), e.type},
          {s("place"), e.place},         {s("id"), e.id}};
}

bool figureFromJson(const QJsonObject &o, CatalogService::Figure *f,
                    Error *error) {
  using Kind = CatalogService::Figure::Kind;
  Params p(o);
  const QString kind = p.string("kind");
  f->column = p.string("column", QString());
  f->channel = p.string("channel", QString());
  const QString day = p.string("day", QString());
  f->windowDays = p.integer("windowDays", 7);
  if (p.has("yMin") || p.has("yMax")) {
    f->yMin = p.number("yMin");
    f->yMax = p.number("yMax");
  }
  f->extentKm = p.number("extentKm", 0);
  f->showFaults = p.boolean("showFaults", true);
  f->map = p.integer("map", 0);
  static const QStringList kinds{s("stationMap"), s("daily"), s("combined"),
                                 s("centred"), s("region")};
  const int k = kinds.indexOf(kind);
  if (p.ok() && k < 0)
    p.invalid("kind", kinds.join(QStringLiteral(", ")));
  if (!day.isEmpty()) {
    f->day = QDate::fromString(day, Qt::ISODate);
    if (!f->day.isValid())
      p.invalid("day", QStringLiteral("a day as YYYY-MM-DD"));
  }
  if (!p.ok()) {
    if (error)
      *error = p.error();
    return false;
  }
  f->kind = Kind(k);
  return true;
}

QJsonObject figureJson(const CatalogService::FigureFile &f) {
  return {{s("path"), f.path},
          {s("width"), f.size.width()},
          {s("height"), f.size.height()},
          {s("note"), f.note}};
}

bool regionsFromJson(const QJsonObject &o, CatalogService::RegionsSettings *r,
                     Error *error) {
  Params p(o);
  r->methods = std::clamp(p.integer("methods", r->methods), 0, 2);
  r->regions = p.integer("regions", r->regions);
  r->gridRows = p.integer("gridRows", r->gridRows);
  r->gridCols = p.integer("gridCols", r->gridCols);
  r->iterations = p.integer("iterations", r->iterations);
  r->quantile = p.number("quantile", r->quantile);
  r->seed = p.integer("seed", r->seed);
  r->area = p.string("area", r->area);
  r->marker = p.boolean("marker", r->marker);
  r->markerLat = p.number("markerLat", r->markerLat);
  r->markerLon = p.number("markerLon", r->markerLon);
  r->markerLabel = p.string("markerLabel", r->markerLabel);
  r->provinces = p.string("provinces", r->provinces);
  r->cities = p.string("cities", r->cities);
  r->showCountries = p.boolean("showCountries", r->showCountries);
  r->showFaults = p.boolean("showFaults", r->showFaults);
  r->showCities = p.boolean("showCities", r->showCities);
  r->maps = p.boolean("maps", r->maps);
  r->svg = p.boolean("svg", r->svg);
  r->dpi = p.integer("dpi", r->dpi);
  r->outDir = p.string("outDir", r->outDir);
  if (!p.ok()) {
    if (error)
      *error = p.error();
    return false;
  }
  return true;
}

QJsonObject regionsJson(const CatalogService::RegionsSettings &r) {
  return {{s("methods"), r.methods},
          {s("regions"), r.regions},
          {s("gridRows"), r.gridRows},
          {s("gridCols"), r.gridCols},
          {s("iterations"), r.iterations},
          {s("quantile"), r.quantile},
          {s("seed"), r.seed},
          {s("area"), r.area},
          {s("marker"), r.marker},
          {s("markerLat"), r.markerLat},
          {s("markerLon"), r.markerLon},
          {s("markerLabel"), r.markerLabel},
          {s("provinces"), r.provinces},
          {s("cities"), r.cities},
          {s("showCountries"), r.showCountries},
          {s("showFaults"), r.showFaults},
          {s("showCities"), r.showCities},
          {s("maps"), r.maps},
          {s("svg"), r.svg},
          {s("dpi"), r.dpi},
          {s("outDir"), r.outDir}};
}

QJsonObject indicatorsInputJson(const QVariantMap &a) {
  QJsonObject o;
  for (auto it = a.cbegin(); it != a.cend(); ++it) {
    if (it.value().metaType().id() == QMetaType::QDate)
      o.insert(it.key(), it.value().toDate().toString(Qt::ISODate));
    else
      o.insert(it.key(), QJsonValue::fromVariant(it.value()));
  }
  return o;
}

} // namespace

void CatalogService::install(Dispatcher &d) {
  d.addType({s("CatalogSourceName"), s("\"study\" | \"builtIn\" | \"file\""),
             s("Which catalogue: the open study's, the built-in list of large "
               "earthquakes, or a file of one's own.")});
  d.addType({s("CatalogZone"),
             s("\"none\" | \"eafz\" | \"geojson\" | \"circle\" | \"rect\" | "
               "\"polygon\""),
             s("Which events are kept by place: all, near the East Anatolian "
               "Fault Zone, near the traces of a GeoJSON file, within a "
               "circle, inside a rectangle, inside polygons (provinces or a "
               "drawn shape).")});
  d.addType({s("CatalogFilter"),
             s("{ zone: CatalogZone; zoneFile: string; strands: string[]; "
               "bufferKm: number; centerLat: number; centerLon: number; "
               "radiusKm: number; latMin: number; latMax: number; lonMin: "
               "number; lonMax: number; polygons: number[][][]; areaName: "
               "string; from: string | null; to: string | "
               "null; minMag: number; maxDepthKm: number; homogenize: "
               "boolean; decluster: boolean }"),
             s("Which events of the catalogue are kept. from and to are UTC "
               "days (YYYY-MM-DD, both included) or null; minMag and "
               "maxDepthKm 0 keep all. polygons: rings of [lon, lat] points "
               "(a union, a point on an edge included), named areaName in "
               "sentences and file names.")});
  d.addType({s("CatalogState"),
             s("{ source: CatalogSourceName; chosen: CatalogSourceName; "
               "path: string; file: string; name: string; utcOffsetHours: "
               "number; wanted: boolean; loading: boolean; filtering: "
               "boolean; eventCount: number; keptCount: number; "
               "selectionReady: boolean; filter: CatalogFilter; filterText: "
               "string; message: string; messageIsWarning: boolean; "
               "canHandOn: boolean; faultsPath: string; faultSegments: "
               "number }"),
             s("The catalogue read and what its filter keeps. path: the file "
               "that gave events; file: the file chosen (also one with "
               "coordinates only); canHandOn: the kept events can go on to "
               "the indicators.")});
  d.addType({s("CatalogEvent"),
             s("{ time: string | null; lat: number | null; lon: number | "
               "null; depth: number | null; mag: number | null; type: string; "
               "place: string; id: string }"),
             {}});
  d.addType({s("CatalogRows"),
             s("{ total: number; first: number; rows: CatalogEvent[] }"),
             s("A range of the kept events, oldest first.")});
  d.addType({s("CatalogColumns"),
             s("{ epoch: number[]; lat: number[]; lon: number[]; depth: "
               "number[]; mag: number[]; place: string[]; id: string[] }"),
             s("Events as columns, oldest first; epoch in UTC seconds.")});
  d.addType({s("CatalogKeptSummary"),
             s("{ kept: number; total: number; mc: number | null; first: "
               "string | null; last: string | null; sparse: boolean; floor: "
               "number; floorEvents: number }"),
             s("The kept events at a glance: how many, the completeness "
               "magnitude by maximum curvature, their dates, and whether "
               "they start well above the small earthquakes (sparse).")});
  d.addType(
      {s("CatalogPoint"), s("{ code: string; lat: number; lon: number }"), {}});
  d.addType({s("CatalogStationEvent"),
             s("{ time: string | null; mag: number | null; depth: number | "
               "null; place: string; km: number | null; bearing: number | "
               "null; direction: string; band: string; faultName: string; "
               "faultKm: number | null; faultSide: string }"),
             s("An earthquake around the station: its distance, direction "
               "and SCAP band, and the fault nearest to it.")});
  d.addType({s("CatalogFaultNear"),
             s("{ name: string; km: number; side: string; type: string; "
               "slip: string }"),
             {}});
  d.addType({s("CatalogStation"),
             s("{ tablePath: string; loading: boolean; rows: number; "
               "columns: string[]; winSec: number; tableStation: string; "
               "folderStation: string; code: string; position: CatalogPoint "
               "| null; spanStart: string | null; spanEnd: string | null; "
               "eventCount: number; mainEvent: CatalogStationEvent | null; "
               "nearestFault: CatalogFaultNear | null; message: string; "
               "messageIsWarning: boolean }"),
             s("A station's feature table and the earthquakes around the "
               "station in its period. columns: what can be drawn; "
               "tableStation and folderStation: the station the table's "
               "metadata or folder names.")});
  d.addType({s("CatalogFigureKind"),
             s("\"stationMap\" | \"daily\" | \"combined\" | \"centred\" | "
               "\"region\""),
             {}});
  d.addType(
      {s("CatalogFigure"),
       s("{ kind: CatalogFigureKind; column?: string; channel?: "
         "string; day?: string; windowDays?: number; yMin?: number; "
         "yMax?: number; extentKm?: number; showFaults?: boolean; map?: "
         "number }"),
       s("A figure to draw: the station's map; a column of the table "
         "for one day, all days, or days around the main event; a map "
         "of the last regions run (map: an id of CatalogRegions.maps).")});
  d.addType({s("CatalogFigureFile"),
             s("{ path: string; width: number; height: number; note: string "
               "}"),
             s("A figure drawn into a file: its size in pixels (PNG) or "
               "points (SVG), and a line on what it shows.")});
  d.addType({s("CatalogLabels"),
             s("{ windows: number; withEvents: number; csvPath: string; "
               "npyPath: string }"),
             {}});
  d.addType({s("CatalogGrid"),
             s("{ path: string; width: number; height: number; stations: "
               "number; days: number }"),
             s("A station comparison grid drawn into a PNG.")});
  d.addType({s("CatalogRegionsSettings"),
             s("{ methods: number; regions: number; gridRows: number; "
               "gridCols: number; iterations: number; quantile: number; seed: "
               "number; area: string; marker: boolean; markerLat: number; "
               "markerLon: number; markerLabel: string; provinces: string; "
               "cities: string; showCountries: boolean; showFaults: boolean; "
               "showCities: boolean; maps: boolean; svg: boolean; dpi: number; "
               "outDir: string }"),
             s("A regions run's settings. methods: 0 both, 1 SOM, 2 SOM + "
               "Mean Shift.")});
  d.addType({s("CatalogRegionRow"),
             s("{ method: string; id: number; centerLat: number; centerLon: "
               "number; latMin: number; latMax: number; lonMin: number; "
               "lonMax: number; count: number; file: string; path: string }"),
             s("One region of a finished run; path: its own catalogue.")});
  d.addType({s("CatalogRegionMap"), s("{ id: number; title: string }"), {}});
  d.addType({s("CatalogRegions"),
             s("{ running: boolean; jobId: number | null; done: boolean; "
               "outDir: string; rows: CatalogRegionRow[]; maps: "
               "CatalogRegionMap[]; message: string; messageIsWarning: "
               "boolean; canRun: boolean }"),
             s("The regions run: running, or the last finished one.")});

  d.addEvent({s("catalog.changed"),
              s("The catalogue was read, its filter applied, a message said, "
                "or the fault lines read."),
              s("{ state: CatalogState }")});
  d.addEvent({s("catalog.stationChanged"),
              s("The feature table, the station or the earthquakes around "
                "it changed."),
              s("{ station: CatalogStation }")});
  d.addEvent({s("catalog.gridChanged"), s("A comparison grid was built."),
              s("{ grid: CatalogGrid }")});
  d.addEvent({s("catalog.regionsChanged"), s("A regions run started or ended."),
              s("{ regions: CatalogRegions }")});

  const QString jobResult = s("{ jobId: number | null }");

  d.add({s("catalog.state"), s("The catalogue read and what is kept of it."),
         s("{}"), s("CatalogState")},
        [this](const QJsonObject &) { return Result(state()); });
  d.add({s("catalog.saved"),
         s("The catalogue chosen last by the user (remembered between "
           "sessions)."),
         s("{}"),
         s("{ source: CatalogSourceName; path: string; utcOffsetHours: "
           "number }")},
        [this](const QJsonObject &) -> Result {
          const Choice c = savedChoice();
          return QJsonObject{{s("source"), sourceText(c.source)},
                             {s("path"), c.path},
                             {s("utcOffsetHours"), c.utcOffsetHours}};
        });
  d.add({s("catalog.open"),
         s("Reads a catalogue (a job for a file, answering its id; null "
           "when done at once), then applies the filter. remember keeps it "
           "as the user's own choice; force reads an unchanged choice "
           "again."),
         s("{ source: CatalogSourceName; path?: string; utcOffsetHours?: "
           "number; remember?: boolean; force?: boolean }"),
         jobResult},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString src = p.string("source");
          Choice c;
          c.path = p.string("path", QString());
          c.utcOffsetHours = p.number("utcOffsetHours", 0);
          const bool rememberIt = p.boolean("remember", false);
          const bool force = p.boolean("force", false);
          const auto source = sourceFromName(src);
          if (p.ok() && !source)
            p.invalid("source", QStringLiteral("study, builtIn or file"));
          if (!p.ok())
            return p.error();
          c.source = *source;
          return jobAnswer(open(c, rememberIt, force));
        });
  d.add({s("catalog.setFilter"),
         s("Sets the filter (the fields given; the others stay) and, unless "
           "apply is false, keeps its events (a job for a large catalogue). "
           "A GeoJSON zone without its file is catalog.zoneFileMissing, a "
           "polygon zone without rings catalog.polygonMissing."),
         s("{ filter: Partial<CatalogFilter>; apply?: boolean }"), jobResult},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QJsonObject fo = p.object("filter");
          const bool apply = p.boolean("apply", true);
          if (!p.ok())
            return p.error();
          CatalogFilter f = filter_;
          Error e;
          if (!fromJson(fo, &f, &e))
            return e;
          quint64 id = 0;
          if (!setFilter(f, apply, &e, &id))
            return e;
          return jobAnswer(id);
        });
  d.add({s("catalog.applyArea"),
         s("Keeps the events inside a rectangle (the Map page's area: "
           "[latMin, latMax, lonMin, lonMax]), the rest of the filter "
           "unchanged."),
         s("{ area: number[] }"), jobResult},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QJsonArray a = p.array("area");
          if (p.ok() && a.size() != 4)
            p.invalid("area", QStringLiteral("four numbers"));
          if (!p.ok())
            return p.error();
          Error e;
          quint64 id = 0;
          if (!applyArea(a[0].toDouble(qQNaN()), a[1].toDouble(qQNaN()),
                         a[2].toDouble(qQNaN()), a[3].toDouble(qQNaN()), &e,
                         &id))
            return e;
          return jobAnswer(id);
        });
  d.add({s("catalog.kept"),
         s("A range of the kept events (for a table), oldest first."),
         s("{ first?: number; count?: number }"), s("CatalogRows")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const int first = p.integer("first", 0);
          const int count = p.integer("count", 200);
          if (p.ok() && (first < 0 || count < 0))
            p.invalid(first < 0 ? "first" : "count",
                      QStringLiteral("not below 0"));
          if (!p.ok())
            return p.error();
          const CatalogEvents k = kept_;
          QJsonArray rows;
          const int n = int(k->size());
          for (int i = first; i < std::min(n, first + count); ++i)
            rows.append(eventJson((*k)[size_t(i)]));
          return QJsonObject{
              {s("total"), n}, {s("first"), first}, {s("rows"), rows}};
        });
  d.add({s("catalog.columns"),
         s("The kept events (or, with all, every event read) as columns."),
         s("{ all?: boolean }"), s("CatalogColumns")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const bool all = p.boolean("all", false);
          if (!p.ok())
            return p.error();
          const CatalogEvents ev = all ? events_ : kept_;
          QJsonArray epoch, lat, lon, depth, mag, place, id;
          for (const analysis::Event &e : *ev) {
            epoch.append(e.epoch);
            lat.append(jsonNumber(e.lat));
            lon.append(jsonNumber(e.lon));
            depth.append(jsonNumber(e.depthKm));
            mag.append(jsonNumber(e.mag));
            place.append(e.place);
            id.append(e.id);
          }
          return QJsonObject{{s("epoch"), epoch}, {s("lat"), lat},
                             {s("lon"), lon},     {s("depth"), depth},
                             {s("mag"), mag},     {s("place"), place},
                             {s("id"), id}};
        });
  d.add({s("catalog.summary"), s("The kept events at a glance."), s("{}"),
         s("CatalogKeptSummary")},
        [this](const QJsonObject &) -> Result {
          const Summary sm = summary();
          const bool any = sm.kept > 0;
          return QJsonObject{
              {s("kept"), sm.kept},
              {s("total"), sm.total},
              {s("mc"), sm.mc ? jsonNumber(*sm.mc) : QJsonValue()},
              {s("first"), any ? timeOf(sm.first) : QJsonValue()},
              {s("last"), any ? timeOf(sm.last) : QJsonValue()},
              {s("sparse"), sm.sparse},
              {s("floor"), sm.floor},
              {s("floorEvents"), sm.floorEvents}};
        });
  d.add({s("catalog.exportCsv"),
         s("Writes the kept events as a CSV in the AFAD layout."),
         s("{ path: string }"), s("{ count: number }")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString path = p.string("path");
          if (!p.ok())
            return p.error();
          Error e;
          int n = 0;
          if (!exportCsv(path, &n, &e))
            return e;
          return QJsonObject{{s("count"), n}};
        });
  d.add({s("catalog.indicatorsInput"),
         s("What the kept events hand on to the Indicators (indicators.take): "
           "the catalogue file and the filter's zone, start day, "
           "homogenisation and declustering."),
         s("{}"), s("IndicatorsInput")},
        [this](const QJsonObject &) -> Result {
          return indicatorsInputJson(indicatorsArgs());
        });
  d.add({s("catalog.setFaults"),
         s("Reads a fault shapefile (empty: none) for the figures and the "
           "regions' maps, as a job."),
         s("{ path: string }"), s("null")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString path = p.string("path");
          if (!p.ok())
            return p.error();
          setFaults(path);
          return {};
        });
  d.add({s("catalog.setTable"),
         s("Reads a station's feature table (a job; an empty path clears "
           "it). remember keeps it as the user's own."),
         s("{ path: string; remember?: boolean }"), jobResult},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString path = p.string("path");
          const bool rememberIt = p.boolean("remember", false);
          if (!p.ok())
            return p.error();
          return jobAnswer(setTable(path, rememberIt));
        });
  d.add({s("catalog.setStation"),
         s("The station of the table: its position given, or looked up by "
           "code in a station list (empty: the built-in AFAD list)."),
         s("{ code: string; lat?: number; lon?: number; stationList?: "
           "string }"),
         s("CatalogStation")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString code = p.string("code");
          const QString list = p.string("stationList", QString());
          std::optional<analysis::Station> pos;
          if (p.has("lat") || p.has("lon")) {
            analysis::Station st;
            st.lat = p.number("lat");
            st.lon = p.number("lon");
            pos = st;
          }
          if (!p.ok())
            return p.error();
          setStation(code, pos, list);
          return stationState();
        });
  d.add({s("catalog.station"),
         s("The feature table, its station and the earthquakes around it."),
         s("{}"), s("CatalogStation")},
        [this](const QJsonObject &) { return Result(stationState()); });
  d.add({s("catalog.stationEvents"),
         s("The earthquakes around the station in the table's period, by "
           "SCAP's bands."),
         s("{}"), s("CatalogStationEvent[]")},
        [this](const QJsonObject &) { return Result(stationEventsJson()); });
  d.add({s("catalog.exportStationEvents"),
         s("Writes the earthquakes around the station as a CSV."),
         s("{ path: string }"), s("{ count: number }")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString path = p.string("path");
          if (!p.ok())
            return p.error();
          Error e;
          int n = 0;
          if (!exportStationEvents(path, &n, &e))
            return e;
          return QJsonObject{{s("count"), n}};
        });
  d.add({s("catalog.figure"),
         s("Draws a figure into a file: path given, or one of the "
           "service's own (overwritten by the next of its kind); PNG at "
           "scale times the natural size, or SVG."),
         s("{ figure: CatalogFigure; path?: string; format?: \"png\" | "
           "\"svg\"; scale?: number }"),
         s("CatalogFigureFile")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QJsonObject fo = p.object("figure");
          const QString path = p.string("path", QString());
          const QString format = p.string("format", s("png"));
          const double scale = p.number("scale", 1.0);
          if (p.ok() && format != QLatin1String("png") &&
              format != QLatin1String("svg"))
            p.invalid("format", QStringLiteral("png or svg"));
          if (!p.ok())
            return p.error();
          Figure f;
          Error e;
          if (!figureFromJson(fo, &f, &e))
            return e;
          FigureFile out;
          if (!renderFigure(f, path, format == QLatin1String("svg"), scale,
                            &out, &e))
            return e;
          return figureJson(out);
        });
  d.add({s("catalog.exportDailyFigures"),
         s("Writes the daily figure of every day of a column, and the "
           "combined one, into a folder (a job)."),
         s("{ figure: CatalogFigure; dir: string; scale?: number }"),
         s("{ jobId: number }")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QJsonObject fo = p.object("figure");
          const QString dir = p.string("dir");
          const double scale = p.number("scale", 2.0);
          if (!p.ok())
            return p.error();
          Figure f;
          Error e;
          if (!figureFromJson(fo, &f, &e))
            return e;
          const quint64 id = exportDailyFigures(f, dir, scale, &e);
          if (!id)
            return e;
          return QJsonObject{{s("jobId"), double(id)}};
        });
  d.add({s("catalog.labelWindows"),
         s("Labels the table's windows with the earthquakes in them and "
           "writes <stem>_etiketli.csv and .npy beside it."),
         s("{ winSec?: number }"), s("CatalogLabels")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const double win = p.number("winSec", winSec_);
          if (!p.ok())
            return p.error();
          Labels out;
          Error e;
          if (!labelWindows(win, &out, &e))
            return e;
          return QJsonObject{{s("windows"), out.windows},
                             {s("withEvents"), out.withEvents},
                             {s("csvPath"), out.csvPath},
                             {s("npyPath"), out.npyPath}};
        });
  d.add({s("catalog.buildGrid"),
         s("Draws a station comparison grid (stations down, the days the "
           "tables share across) as a job; catalog.gridChanged follows."),
         s("{ tables: string[]; column: string; maxDays?: number }"),
         s("{ jobId: number }")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QStringList tables = p.strings("tables");
          const QString column = p.string("column");
          const int maxDays = p.integer("maxDays", 14);
          if (!p.ok())
            return p.error();
          Error e;
          const quint64 id = buildGrid(tables, column, maxDays, &e);
          if (!id)
            return e;
          return QJsonObject{{s("jobId"), double(id)}};
        });
  d.add({s("catalog.grid"), s("The last comparison grid built, or null."),
         s("{}"), s("{ grid: CatalogGrid | null }")},
        [this](const QJsonObject &) -> Result {
          if (grid_.path.isEmpty())
            return QJsonObject{{s("grid"), QJsonValue()}};
          return QJsonObject{
              {s("grid"), QJsonObject{{s("path"), grid_.path},
                                      {s("width"), grid_.size.width()},
                                      {s("height"), grid_.size.height()},
                                      {s("stations"), grid_.stations},
                                      {s("days"), grid_.days}}}};
        });
  d.add({s("catalog.saveGrid"), s("Saves the last grid as a PNG."),
         s("{ path: string }"), s("null")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString path = p.string("path");
          if (!p.ok())
            return p.error();
          Error e;
          if (!saveGrid(path, &e))
            return e;
          return {};
        });
  d.add({s("catalog.regionsSettings"),
         s("The regions run's settings as last used."), s("{}"),
         s("CatalogRegionsSettings")},
        [this](const QJsonObject &) {
          return Result(regionsJson(regionsSettings()));
        });
  d.add({s("catalog.runRegions"),
         s("Splits the kept events into regions (the fields given over the "
           "last settings) as a job; refused while one runs "
           "(catalog.busy) or with settings that cannot be used "
           "(catalog.regionsInvalid)."),
         s("{ settings?: Partial<CatalogRegionsSettings> }"),
         s("{ jobId: number }")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QJsonObject so = p.object("settings", {});
          if (!p.ok())
            return p.error();
          RegionsSettings rs = regionsSettings();
          Error e;
          if (!regionsFromJson(so, &rs, &e))
            return e;
          const quint64 id = runRegions(rs, &e);
          if (!id)
            return e;
          return QJsonObject{{s("jobId"), double(id)}};
        });
  d.add({s("catalog.stopRegions"), s("Stops the regions run."), s("{}"),
         s("null")},
        [this](const QJsonObject &) {
          stopRegions();
          return Result();
        });
  d.add({s("catalog.regions"),
         s("The regions run: running, or the last finished one with its "
           "regions and maps."),
         s("{}"), s("CatalogRegions")},
        [this](const QJsonObject &) { return Result(regionsState()); });
}

} // namespace api
} // namespace skg
