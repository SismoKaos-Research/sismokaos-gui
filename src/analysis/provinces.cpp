#include "analysis/provinces.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QPointF>

#include <algorithm>
#include <cmath>
#include <utility>

// Outside the namespace: Q_INIT_RESOURCE declares a function of the global
// namespace. The resource file is shared with regionmap.cpp; initialising it
// twice is harmless.
static void initProvinceResources() { Q_INIT_RESOURCE(analysis); }

namespace skg::analysis {

namespace {

QPolygonF ringFrom(const QJsonArray &coords) {
  QPolygonF ring;
  ring.reserve(coords.size());
  for (const QJsonValue &v : coords) {
    const QJsonArray p = v.toArray();
    if (p.size() >= 2)
      ring << QPointF(p.at(0).toDouble(), p.at(1).toDouble());
  }
  return ring;
}

// Twice the signed area of a ring (shoelace), in square degrees.
double area2(const QPolygonF &ring) {
  double a = 0;
  for (qsizetype i = 0, n = ring.size(); i < n; ++i) {
    const QPointF &p = ring[i], &q = ring[(i + 1) % n];
    a += p.x() * q.y() - q.x() * p.y();
  }
  return a;
}

// Where a province's name goes: its largest ring's centroid when that is
// inside, else the middle of the widest stretch inside the ring along a few
// parallels, weighted towards the centroid's latitude, so that a crescent
// or a long coast does not put the name outside.
QPointF labelPoint(const QPolygonF &ring) {
  const QRectF b = ring.boundingRect();
  double cx = 0, cy = 0;
  const double a = area2(ring);
  if (std::abs(a) > 1e-12) {
    for (qsizetype i = 0, n = ring.size(); i < n; ++i) {
      const QPointF &p = ring[i], &q = ring[(i + 1) % n];
      const double c = p.x() * q.y() - q.x() * p.y();
      cx += (p.x() + q.x()) * c;
      cy += (p.y() + q.y()) * c;
    }
    cx /= 3 * a;
    cy /= 3 * a;
  } else {
    cx = b.center().x();
    cy = b.center().y();
  }
  if (ring.containsPoint(QPointF(cx, cy), Qt::OddEvenFill))
    return {cx, cy};
  QPointF best = b.center();
  double bestScore = -1;
  for (int k = 1; k < 10; ++k) {
    const double y = b.top() + b.height() * k / 10.0;
    std::vector<double> xs;
    for (qsizetype i = 0, n = ring.size(); i < n; ++i) {
      const QPointF &p = ring[i], &q = ring[(i + 1) % n];
      if ((p.y() <= y) != (q.y() <= y))
        xs.push_back(p.x() + (y - p.y()) / (q.y() - p.y()) * (q.x() - p.x()));
    }
    std::sort(xs.begin(), xs.end());
    for (size_t i = 0; i + 1 < xs.size(); i += 2) {
      const double w = xs[i + 1] - xs[i];
      const double score =
          w * (1.0 - 0.5 * std::abs(y - cy) / std::max(1e-9, b.height()));
      if (score > bestScore) {
        bestScore = score;
        best = QPointF((xs[i] + xs[i + 1]) / 2, y);
      }
    }
  }
  return best;
}

std::vector<Province> load() {
  initProvinceResources();
  std::vector<Province> out;
  QFile f(QStringLiteral(":/analysis/provinces.geojson"));
  if (!f.open(QIODevice::ReadOnly))
    return out;
  const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
  const QJsonArray features =
      doc.object().value(QLatin1String("features")).toArray();
  for (const QJsonValue &fv : features) {
    const QJsonObject feature = fv.toObject();
    const QJsonObject props =
        feature.value(QLatin1String("properties")).toObject();
    const QJsonObject geom = feature.value(QLatin1String("geometry")).toObject();
    const QString type = geom.value(QLatin1String("type")).toString();
    const QJsonArray coords = geom.value(QLatin1String("coordinates")).toArray();
    Province p;
    p.name = props.value(QLatin1String("ad")).toString();
    p.code = props.value(QLatin1String("kod")).toString();
    const auto addPolygon = [&p](const QJsonArray &polygon) {
      // The first ring is the outline; holes (none in this file) are not kept.
      if (polygon.isEmpty())
        return;
      QPolygonF ring = ringFrom(polygon.at(0).toArray());
      if (ring.size() >= 3)
        p.rings.push_back(std::move(ring));
    };
    if (type == QLatin1String("Polygon"))
      addPolygon(coords);
    else if (type == QLatin1String("MultiPolygon"))
      for (const QJsonValue &poly : coords)
        addPolygon(poly.toArray());
    if (p.rings.empty() || p.name.isEmpty())
      continue;
    const QPolygonF *largest = &p.rings.front();
    for (const QPolygonF &r : p.rings) {
      p.bounds = p.bounds.isNull() ? r.boundingRect() : p.bounds | r.boundingRect();
      if (std::abs(area2(r)) > std::abs(area2(*largest)))
        largest = &r;
    }
    p.labelAt = labelPoint(*largest);
    out.push_back(std::move(p));
  }
  return out;
}

} // namespace

bool Province::contains(double lat, double lon) const {
  const QPointF pt(lon, lat);
  if (!bounds.contains(pt))
    return false;
  for (const QPolygonF &r : rings)
    if (r.boundingRect().contains(pt) && r.containsPoint(pt, Qt::OddEvenFill))
      return true;
  return false;
}

const std::vector<Province> &provinces() {
  static const std::vector<Province> all = load();
  return all;
}

const Province *provinceAt(double lat, double lon) {
  for (const Province &p : provinces())
    if (p.contains(lat, lon))
      return &p;
  return nullptr;
}

} // namespace skg::analysis
