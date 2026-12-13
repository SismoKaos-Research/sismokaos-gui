// The provinces of Turkey (Natural Earth admin-1, public domain; 81
// provinces), shipped as an embedded resource (data/provinces.geojson, see
// data/PROVENANCE.md). The Map page draws them and picks them as areas.
#pragma once

#include <QPolygonF>
#include <QRectF>
#include <QString>

#include <vector>

namespace skg::analysis {

struct Province {
  QString name; // as Natural Earth writes it in Turkish ("Elazığ")
  QString code; // ISO 3166-2, "TR-23"
  // Outer rings, x = longitude, y = latitude (holes are not kept: provinces
  // have none). Several for a province with islands.
  std::vector<QPolygonF> rings;
  QRectF bounds; // x = lon, y = lat
  QPointF labelAt; // (lon, lat) where the name is drawn
  bool contains(double lat, double lon) const;
};

// Read once from the resource; empty when it cannot be read (never throws).
const std::vector<Province> &provinces();
// The province containing the point, or null.
const Province *provinceAt(double lat, double lon);

} // namespace skg::analysis
