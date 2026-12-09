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
// Two tools: Pick toggles the earthquake under a click in the selection;
// Area draws a rectangle with a drag (the map then pans with the right
// button only).
#pragma once

#include <QImage>
#include <QPainter>
#include <QPixmap>
#include <QPointF>
#include <QSet>

#include <optional>
#include <vector>

#include "modules/map/mapdata.h"
#include "studyui/geomap.h"

namespace skg {

class QuakeMap : public GeoMap {
  Q_OBJECT
public:
  enum class Tool { Pick, Area };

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
  void setTool(Tool t);
  Tool tool() const { return tool_; }
  // Shows the earthquakes and stations (all of them, whatever the slider).
  void fitData();

  // The earthquake drawn under `px` (the slider's window, the filter), or
  // -1.
  int quakeAt(const QPointF &px) const;
  // What the last frame drew (tests, the status line).
  int quakesDrawn() const { return drawnQuakes_; }
  int stationsDrawn() const { return drawnStations_; }

signals:
  void quakeClicked(int index);
  void areaDrawn(const mapdata::GeoBox &box);

protected:
  void paintLayers(QPainter &p) override;
  void mousePressEvent(QMouseEvent *) override;
  void mouseMoveEvent(QMouseEvent *) override;
  void mouseReleaseEvent(QMouseEvent *) override;
  void mouseDoubleClickEvent(QMouseEvent *) override;
  void resizeEvent(QResizeEvent *) override;
  bool event(QEvent *) override;

private:
  void project() const;
  void buildSprites(qreal dpr);
  QString tipFor(int index) const;

  const mapdata::QuakeSet *quakes_ = nullptr;
  const std::vector<mapdata::MapStation> *stations_ = nullptr;
  double t_ = 0;
  mapdata::Window window_ = mapdata::Window::LastFiveYears;
  double speed_ = 1.0;
  double minMag_ = 0;
  bool showQuakes_ = true, showStations_ = true;
  QSet<int> selection_;
  std::optional<mapdata::GeoBox> area_;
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

  // Drawing an area.
  bool drawing_ = false;
  QPointF dragFrom_, dragTo_;

  int drawnQuakes_ = 0, drawnStations_ = 0;
  bool fitPending_ = false;
};

} // namespace skg
