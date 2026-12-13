// What the Density maps step maps: the events the "Catalog and area" step
// keeps (its catalog and its selection, sent as CatalogStep::densityArgs()),
// read again here, and the area's bounding box as the map's extent.
#pragma once

#include <QCoreApplication>
#include <QDate>
#include <QPolygonF>
#include <QString>
#include <QVariantMap>

#include <vector>

#include "cbi/zones.h"
#include "density/density.h"
#include "modules/analysis/analysismodule.h"
#include "studyui/geomap.h"

namespace skg {

struct DensitySelection {
  bool builtIn = false;  // the built-in list instead of a file
  QString catalog;       // the catalog file
  double offsetHours = 0;
  CatalogFilter filter;  // which events are kept (the area among them)
  bool valid() const { return builtIn || !catalog.isEmpty(); }
  // From CatalogStep::densityArgs().
  static DensitySelection fromArgs(const QVariantMap &args);
  // "catalog.csv" or "the built-in list".
  QString catalogName() const;
};

// The kept events and the area, as read from a selection.
struct DensityArea {
  std::vector<density::Event> events; // in the area, oldest first
  int catalogEvents = 0;              // in the catalog, before the selection
  density::Box box;                   // the area's bounding box
  QDate first, last;                  // UTC days of the first and last event
  // The shape, for the map.
  cbi::CatalogSelection::Zone zone = cbi::CatalogSelection::Zone::None;
  double lat = 0, lon = 0, radiusKm = 0; // Circle
  std::vector<cbi::FaultZone::Segment> traces; // Eafz, GeoJson
  std::vector<QPolygonF> polygons; // Polygon (x = lon, y = lat)
  QString error; // set when nothing could be read
};

// Reads the catalog and keeps the events in the area (the shape, not only
// its box). Blocking; never throws.
DensityArea loadDensityArea(const DensitySelection &selection);

// The bounding box of the area of `filter` (a rectangle, a circle, the
// traces of a fault zone widened by the buffer, the polygons' box), or of `events` when the
// filter has no area. `traces` receives a fault zone's traces.
// The box the maps are counted on. The cells are numpy.arange(min, max,
// cell) with the lowest edge left out (as SYAS), so an event on the box's
// south or west edge, or past the last cell edge, falls in no cell. A
// rectangle is the user's own box and stays as typed (SYAS's behaviour);
// every other box is derived from events or a shape whose events all count,
// so it is widened by one cell on each side and loses none of them.
density::Box runBox(const DensityArea &area, double gridDeg);

density::Box areaBox(const CatalogFilter &filter,
                     const std::vector<density::Event> &events,
                     std::vector<cbi::FaultZone::Segment> *traces = nullptr);

// The area drawn on a map: the rectangle (or box) as an outline, the circle
// as a zone, a fault zone's traces, the polygons' outlines.
GeoContent areaContent(const DensityArea &area, const QColor &color);

} // namespace skg
