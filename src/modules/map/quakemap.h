// The Map page's map: the shared GeoMap's basemap (countries, faults,
// graticule, scale; drag to pan, wheel to zoom) with the earthquakes of the
// slider's window and the stations operating at its date drawn over it.
//
// It is drawn for speed, not with GeoMap's markers: a dense catalog has a
// hundred thousand earthquakes and the slider repaints twenty times a
// second. The projected points are kept until the view moves; the window
// is found by binary search in the time-sorted columns; the earthquakes are
// stamped from small pre-drawn sprites, the smallest as plain points, into
// buffers that keep their size from frame to frame.
//
// Tools: Pick toggles the earthquake under a click in the selection (and
// reports a click on a station); Area draws a rectangle with a drag;
// Circle draws a circle, pressed at the centre and dragged to the radius
// (shown in km meanwhile); Polygon adds a vertex per click and closes with
// a double click or a click on the first vertex (Backspace or undoVertex()
// takes the last vertex back, Esc cancels); Province reports the province
// under a click. While Area or Circle draws, the map pans with the right
// button only; Polygon and Province pan with either button.
#pragma once

#include <QImage>
#include <QPainter>
#include <QPixmap>
#include <QPointF>
#include <QPolygonF>
#include <QSet>
#include <QStringList>
#include <QVariantMap>

#include <optional>
#include <vector>

#include "modules/map/mapdata.h"
#include "studyui/geomap.h"

namespace skg {

// An area of the Map page: a rectangle, a circle, a drawn polygon or the
// union of provinces. Polygon rings have x = longitude, y = latitude.
struct MapArea {
  enum class Kind { Rect, Circle, Polygon, Provinces };
  Kind kind = Kind::Rect;
  mapdata::GeoBox box;                   // Rect
  double lat = 0, lon = 0, radiusKm = 0; // Circle
  std::vector<QPolygonF> rings;          // Polygon, Provinces
  QStringList provinces;                 // Provinces: names, as picked

  static MapArea rect(const mapdata::GeoBox &b);
  static MapArea circle(double lat, double lon, double radiusKm);
  static MapArea polygon(const QPolygonF &ring);
  bool valid() const;
  // Inside the shape (the edge included), not only its box.
  bool contains(double lat, double lon) const;
  // The bounding box.
  mapdata::GeoBox bounds() const;
  // The name sentences and file names use: "Elazığ + Malatya", "drawn
  // area", or empty for a rectangle or a circle.
  QString name() const;
  // The navigation form: {"area": [latMin, latMax, lonMin, lonMax]},
  // {"circle": [lat, lon, radiusKm]} or {"polygons": [[[lon, lat], ...],
  // ...], "areaName": name()} (provinces also send "provinces", their
  // names).
  QVariantMap navArgs() const;
  // Back from that form (the first of the keys found); nothing when none.
  static std::optional<MapArea> fromArgs(const QVariantMap &args);
};

class QuakeMap : public GeoMap {
  Q_OBJECT
public:
  enum class Tool { Pick, Area, Province, Polygon, Circle };

  explicit QuakeMap(Theme *theme, QWidget *parent = nullptr);

  // Both outlive the map's use of them (the page owns them); null clears.
  void setData(const mapdata::QuakeSet *quakes,
               const std::vector<mapdata::MapStation> *stations);
  void setTime(double epoch);
  double time() const { return t_; }
  void setWindow(mapdata::Window w);
  void setSpeed(double yearsPerSecond);
  void setMinMagnitude(double m);
  void setLayers(bool quakes, bool stations);
  void setSelection(const QSet<int> &indices);
  void setArea(const std::optional<mapdata::GeoBox> &box);
  void setArea(const std::optional<MapArea> &area);
  std::optional<MapArea> area() const { return area_; }
  void setTool(Tool t);
  Tool tool() const { return tool_; }
  // Shows the earthquakes and stations (all of them, whatever the slider).
  void fitData();

  // The earthquake drawn under `px` (the slider's window, the filter), or
  // -1.
  int quakeAt(const QPointF &px) const;
  // The station drawn under `px` (operating or undated at the slider's
  // date, the layer on), or -1.
  int stationAt(const QPointF &px) const;
  // The polygon being drawn: its vertices (x = lon, y = lat).
  QPolygonF pendingPolygon() const { return vertices_; }
  void undoVertex();
  // Drops the polygon or circle being drawn.
  void cancelDrawing();
  // The circle being dragged: its radius in km, or 0.
  double draggedRadiusKm() const;
  // What the last frame drew (tests, the status line).
  int quakesDrawn() const { return drawnQuakes_; }
  int stationsDrawn() const { return drawnStations_; }

signals:
  void quakeClicked(int index);
  void areaDrawn(const mapdata::GeoBox &box);
  // A circle or a polygon finished.
  void shapeDrawn(const skg::MapArea &area);
  // Province tool: a click on the province of index `index` in
  // analysis::provinces().
  void provinceClicked(int index);
  // Pick tool: a click on a station (its index), or elsewhere (-1).
  void stationClicked(int index);
  // The polygon being drawn gained or lost a vertex, or was dropped.
  void drawingChanged();

protected:
  void paintLayers(QPainter &p) override;
  void mousePressEvent(QMouseEvent *) override;
  void mouseMoveEvent(QMouseEvent *) override;
  void mouseReleaseEvent(QMouseEvent *) override;
  void mouseDoubleClickEvent(QMouseEvent *) override;
  void keyPressEvent(QKeyEvent *) override;
  // Earthquakes, stations and the drawing tools take a click before a
  // fault's information box.
  bool claimsClick(const QPointF &px) const override;
  void resizeEvent(QResizeEvent *) override;
  bool event(QEvent *) override;

private:
  void project() const;
  void buildSprites(qreal dpr);
  QString tipFor(int index) const;
  QPolygonF areaPx(const MapArea &a) const;
  void drawArea(QPainter &p);
  void closePolygon();

  const mapdata::QuakeSet *quakes_ = nullptr;
  const std::vector<mapdata::MapStation> *stations_ = nullptr;
  double t_ = 0;
  mapdata::Window window_ = mapdata::Window::LastFiveYears;
  double speed_ = 1.0;
  double minMag_ = 0;
  bool showQuakes_ = true, showStations_ = true;
  QSet<int> selection_;
  std::optional<MapArea> area_;
  Tool tool_ = Tool::Pick;

  // Projection cache: valid while the linear map lon/lat -> px is the same.
  mutable std::vector<QPointF> quakePx_, stationPx_;
  mutable double kx_ = 0, ky_ = 0, x0_ = 0, y0_ = 0;
  mutable const void *projectedFor_ = nullptr;
  mutable int projectedCount_ = -1, projectedStations_ = -1;

  // Sprites: per colour, one strip of discs of every radius step.
  QPixmap greySprites_, orangeSprites_, stationSprites_;
  qreal spriteDpr_ = 0;
  QColor spriteInk_[3];
  // Frame buffers, reused.
  std::vector<QPainter::PixmapFragment> greyFrags_, orangeFrags_,
      stationFrags_;
  QImage dotLayer_; // the small earthquakes of a frame
  std::vector<int> rings_;

  // Drawing an area (a rectangle or a circle: from the press to the
  // pointer).
  bool drawing_ = false;
  QPointF dragFrom_, dragTo_;
  // The polygon being drawn (x = lon, y = lat), the pointer for its
  // rubber band, and a release to ignore after a double click closed it.
  QPolygonF vertices_;
  QPointF hover_;
  bool hovering_ = false, swallowRelease_ = false;

  int drawnQuakes_ = 0, drawnStations_ = 0;
  bool fitPending_ = false;
};

} // namespace skg

Q_DECLARE_METATYPE(skg::MapArea)
