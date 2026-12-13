#include "modules/density/selection.h"

#include <QDateTime>
#include <QFileInfo>
#include <QTimeZone>

#include <algorithm>
#include <cmath>
#include <exception>

#include "analysis/events.h"
#include "study/catalogs.h"

namespace skg {

namespace {
struct Text {
  Q_DECLARE_TR_FUNCTIONS(skg::DensityStep)
};

constexpr double kKmPerDegLat = 110.574;
constexpr double kKmPerDegLon = 111.320;
constexpr double kPi = 3.14159265358979323846;

double cosDeg(double deg) {
  return std::max(0.05, std::cos(deg * kPi / 180.0));
}

QDate utcDay(qint64 ms) {
  return QDateTime::fromMSecsSinceEpoch(ms, QTimeZone::UTC).date();
}
} // namespace

DensitySelection DensitySelection::fromArgs(const QVariantMap &args) {
  using Zone = cbi::CatalogSelection::Zone;
  DensitySelection s;
  s.builtIn = args.value(QStringLiteral("builtIn")).toBool();
  s.catalog = args.value(QStringLiteral("catalog")).toString();
  s.offsetHours = args.value(QStringLiteral("offsetHours")).toDouble();
  cbi::CatalogSelection &c = s.filter.selection;
  static const QStringList zones{
      QStringLiteral("none"), QStringLiteral("eafz"), QStringLiteral("geojson"),
      QStringLiteral("circle"), QStringLiteral("rect"),
      QStringLiteral("polygon")};
  static const Zone kinds[] = {Zone::None,   Zone::Eafz, Zone::GeoJson,
                               Zone::Circle, Zone::Rect, Zone::Polygon};
  const int z = zones.indexOf(args.value(QStringLiteral("zone")).toString());
  c.zone = z >= 0 ? kinds[z] : Zone::None;
  c.zoneFile = args.value(QStringLiteral("zoneFile")).toString();
  c.strands = args.value(QStringLiteral("strands")).toStringList();
  c.bufferKm = args.value(QStringLiteral("bufferKm"), c.bufferKm).toDouble();
  c.centerLat = args.value(QStringLiteral("lat"), c.centerLat).toDouble();
  c.centerLon = args.value(QStringLiteral("lon"), c.centerLon).toDouble();
  c.radiusKm = args.value(QStringLiteral("radiusKm"), c.radiusKm).toDouble();
  const QVariantList area = args.value(QStringLiteral("area")).toList();
  if (area.size() == 4) {
    c.latMin = std::min(area[0].toDouble(), area[1].toDouble());
    c.latMax = std::max(area[0].toDouble(), area[1].toDouble());
    c.lonMin = std::min(area[2].toDouble(), area[3].toDouble());
    c.lonMax = std::max(area[2].toDouble(), area[3].toDouble());
  }
  c.polygons = cbi::polygonsFromArgs(args.value(QStringLiteral("polygons")));
  c.areaName = args.value(QStringLiteral("areaName")).toString();
  c.homogenize = args.value(QStringLiteral("homogenize")).toBool();
  c.decluster = args.value(QStringLiteral("decluster")).toBool();
  const QDate from = args.value(QStringLiteral("start")).toDate();
  const QDate to = args.value(QStringLiteral("end")).toDate();
  if (from.isValid())
    s.filter.from = from;
  if (to.isValid())
    s.filter.to = to;
  s.filter.minMag = args.value(QStringLiteral("minMag")).toDouble();
  s.filter.maxDepthKm = args.value(QStringLiteral("maxDepthKm")).toDouble();
  return s;
}

QString DensitySelection::catalogName() const {
  return builtIn ? Text::tr("the built-in list")
                 : QFileInfo(catalog).fileName();
}

density::Box areaBox(const CatalogFilter &filter,
                     const std::vector<density::Event> &events,
                     std::vector<cbi::FaultZone::Segment> *traces) {
  using Zone = cbi::CatalogSelection::Zone;
  const cbi::CatalogSelection &s = filter.selection;
  density::Box b;
  switch (s.zone) {
  case Zone::Rect:
    b = {s.latMin, s.latMax, s.lonMin, s.lonMax};
    return b;
  case Zone::Circle: {
    const double dLat = s.radiusKm / kKmPerDegLat;
    const double dLon = s.radiusKm / (kKmPerDegLon * cosDeg(s.centerLat));
    b = {s.centerLat - dLat, s.centerLat + dLat, s.centerLon - dLon,
         s.centerLon + dLon};
    return b;
  }
  case Zone::Polygon: {
    // Only the events inside the polygons are kept (CatalogSelection::
    // apply); the map's extent is their box.
    const QRectF r = cbi::polygonsBounds(s.polygons);
    if (r.isNull())
      break;
    b = {r.top(), r.bottom(), r.left(), r.right()};
    return b;
  }
  case Zone::Eafz:
  case Zone::GeoJson: {
    const cbi::FaultZone zone = s.zone == Zone::Eafz
                                    ? cbi::eafz(s.strands)
                                    : cbi::loadFaultZone(s.zoneFile, s.strands);
    if (traces)
      *traces = zone.segments;
    if (zone.empty())
      break;
    double la0 = 1e9, la1 = -1e9, lo0 = 1e9, lo1 = -1e9;
    for (const auto &g : zone.segments) {
      la0 = std::min({la0, g.lat0, g.lat1});
      la1 = std::max({la1, g.lat0, g.lat1});
      lo0 = std::min({lo0, g.lon0, g.lon1});
      lo1 = std::max({lo1, g.lon0, g.lon1});
    }
    const double dLat = s.bufferKm / kKmPerDegLat;
    const double dLon =
        s.bufferKm / (kKmPerDegLon * cosDeg(std::max(std::abs(la0),
                                                      std::abs(la1))));
    b = {la0 - dLat, la1 + dLat, lo0 - dLon, lo1 + dLon};
    return b;
  }
  case Zone::None:
    break;
  }
  // No area: the box of the events.
  if (events.empty())
    return b;
  b = {1e9, -1e9, 1e9, -1e9};
  for (const density::Event &e : events) {
    b.latMin = std::min(b.latMin, e.lat);
    b.latMax = std::max(b.latMax, e.lat);
    b.lonMin = std::min(b.lonMin, e.lon);
    b.lonMax = std::max(b.lonMax, e.lon);
  }
  // A single place: a little room around it.
  if (b.latMax - b.latMin < 0.1) {
    b.latMin -= 0.05;
    b.latMax += 0.05;
  }
  if (b.lonMax - b.lonMin < 0.1) {
    b.lonMin -= 0.05;
    b.lonMax += 0.05;
  }
  return b;
}

density::Box runBox(const DensityArea &area, double gridDeg) {
  density::Box b = area.box;
  if (!b.valid() || area.zone == cbi::CatalogSelection::Zone::Rect ||
      !(gridDeg > 0))
    return b;
  b.latMin -= gridDeg;
  b.latMax += gridDeg;
  b.lonMin -= gridDeg;
  b.lonMax += gridDeg;
  return b;
}

DensityArea loadDensityArea(const DensitySelection &selection) {
  DensityArea a;
  a.zone = selection.filter.selection.zone;
  a.lat = selection.filter.selection.centerLat;
  a.lon = selection.filter.selection.centerLon;
  a.radiusKm = selection.filter.selection.radiusKm;
  if (a.zone == cbi::CatalogSelection::Zone::Polygon)
    a.polygons = selection.filter.selection.polygons;
  if (!selection.valid()) {
    a.error = Text::tr("No catalog chosen.");
    return a;
  }
  try {
    std::vector<analysis::Event> events;
    if (selection.builtIn) {
      events = study::builtInEvents();
    } else {
      if (!QFileInfo::exists(selection.catalog)) {
        a.error = Text::tr("%1 is not there.").arg(selection.catalog);
        return a;
      }
      events = analysis::loadEvents(selection.catalog, selection.offsetHours);
    }
    a.catalogEvents = int(events.size());
    const std::vector<analysis::Event> kept =
        applyCatalogFilter(events, selection.filter);
    a.events.reserve(kept.size());
    for (const analysis::Event &e : kept) {
      density::Event d;
      d.utcMs = qint64(std::llround(e.epoch * 1000.0));
      d.lat = e.lat;
      d.lon = e.lon;
      d.mag = e.mag;
      a.events.push_back(d);
    }
    std::stable_sort(a.events.begin(), a.events.end(),
                     [](const density::Event &x, const density::Event &y) {
                       return x.utcMs < y.utcMs;
                     });
    if (!a.events.empty()) {
      a.first = utcDay(a.events.front().utcMs);
      a.last = utcDay(a.events.back().utcMs);
    }
    a.box = areaBox(selection.filter, a.events, &a.traces);
  } catch (const std::exception &e) {
    a.events.clear();
    a.error = QString::fromUtf8(e.what());
  }
  return a;
}

GeoContent areaContent(const DensityArea &area, const QColor &color) {
  using Zone = cbi::CatalogSelection::Zone;
  GeoContent c;
  if (area.zone == Zone::Circle) {
    GeoZone z;
    z.lat = area.lat;
    z.lon = area.lon;
    z.radiusKm = area.radiusKm;
    z.color = color;
    c.zones << z;
    return c;
  }
  GeoTraces t;
  t.color = color;
  if (area.zone == Zone::Eafz || area.zone == Zone::GeoJson) {
    t.segments = area.traces;
  } else if (area.zone == Zone::Polygon && !area.polygons.empty()) {
    for (const QPolygonF &ring : area.polygons)
      for (qsizetype i = 0; i < ring.size(); ++i) {
        const QPointF &p = ring[i], &q = ring[(i + 1) % ring.size()];
        t.segments.push_back({p.x(), p.y(), q.x(), q.y()});
      }
  } else if (area.box.valid()) {
    const density::Box &b = area.box;
    t.segments = {{b.lonMin, b.latMin, b.lonMax, b.latMin},
                  {b.lonMax, b.latMin, b.lonMax, b.latMax},
                  {b.lonMax, b.latMax, b.lonMin, b.latMax},
                  {b.lonMin, b.latMax, b.lonMin, b.latMin}};
  }
  if (!t.segments.empty())
    c.traces << t;
  return c;
}

} // namespace skg
