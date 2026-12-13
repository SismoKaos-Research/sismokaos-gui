#include "modules/map/quakemap.h"

#include <QCoreApplication>
#include <QHelpEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainterPath>
#include <QResizeEvent>
#include <QTimeZone>
#include <QToolTip>

#include <algorithm>
#include <cmath>
#include <numbers>

#include "analysis/geo.h"
#include "analysis/provinces.h"
#include "cbi/table.h"
#include "core/theme.h"

namespace skg {

using namespace mapdata;

namespace {

// Sprite strip: discs of radius kMinSprite + k * kSpriteStep.
constexpr double kMinSprite = 1.5;
constexpr double kSpriteStep = 0.5;
constexpr int kSprites = 26; // up to 14 px
constexpr double kCell = 34.0;
constexpr double kStationR = 3.6;
constexpr double kStationCell = 12.0;
// Below kMinSprite an earthquake is a plain point of this width.
constexpr double kDotWidth = 2.4;

int spriteIndex(double r) {
  return std::clamp(int(std::lround((r - kMinSprite) / kSpriteStep)), 0,
                    kSprites - 1);
}

QPolygonF triangle(const QPointF &c, double s) {
  return QPolygonF({c + QPointF(0, -s), c + QPointF(s * 0.9, s * 0.7),
                    c + QPointF(-s * 0.9, s * 0.7)});
}

constexpr double kKmPerDegLat = 110.574;
constexpr double kKmPerDegLon = 111.320;
// A click this near the first vertex closes a polygon; one this near the
// last adds nothing (the second click of a double click).
constexpr double kCloseReach = 8.0;
constexpr double kSameVertex = 4.0;
// The smallest circle or rectangle drawn, in pixels.
constexpr double kSmallestDrag = 6.0;

double cosDeg(double deg) {
  return std::max(0.05, std::cos(deg * std::numbers::pi / 180.0));
}

// A circle as a ring of (lon, lat) points.
QPolygonF circleRing(double lat, double lon, double km, int n = 96) {
  QPolygonF ring;
  for (int i = 0; i < n; ++i) {
    const double a = 2 * std::numbers::pi * i / n;
    ring << QPointF(lon + km * std::cos(a) / (kKmPerDegLon * cosDeg(lat)),
                    lat + km * std::sin(a) / kKmPerDegLat);
  }
  return ring;
}

} // namespace

// ---- the area ----

MapArea MapArea::rect(const GeoBox &b) {
  MapArea a;
  a.kind = Kind::Rect;
  a.box = b;
  return a;
}

MapArea MapArea::circle(double lat, double lon, double radiusKm) {
  MapArea a;
  a.kind = Kind::Circle;
  a.lat = lat;
  a.lon = lon;
  a.radiusKm = radiusKm;
  return a;
}

MapArea MapArea::polygon(const QPolygonF &ring) {
  MapArea a;
  a.kind = Kind::Polygon;
  a.rings = {ring};
  return a;
}

bool MapArea::valid() const {
  switch (kind) {
  case Kind::Rect:
    return box.valid();
  case Kind::Circle:
    return radiusKm > 0;
  case Kind::Polygon:
  case Kind::Provinces:
    return !rings.empty();
  }
  return false;
}

bool MapArea::contains(double la, double lo) const {
  switch (kind) {
  case Kind::Rect:
    return box.contains(la, lo);
  case Kind::Circle:
    return analysis::haversineKm(lat, lon, la, lo) <= radiusKm;
  case Kind::Polygon:
  case Kind::Provinces:
    return cbi::insidePolygons(rings, la, lo);
  }
  return false;
}

GeoBox MapArea::bounds() const {
  switch (kind) {
  case Kind::Rect:
    return box;
  case Kind::Circle: {
    const double dLat = radiusKm / kKmPerDegLat;
    const double dLon = radiusKm / (kKmPerDegLon * cosDeg(lat));
    return {lat - dLat, lat + dLat, lon - dLon, lon + dLon};
  }
  case Kind::Polygon:
  case Kind::Provinces: {
    const QRectF r = cbi::polygonsBounds(rings);
    return {r.top(), r.bottom(), r.left(), r.right()};
  }
  }
  return {};
}

QString MapArea::name() const {
  switch (kind) {
  case Kind::Provinces:
    return provinces.join(QStringLiteral(" + "));
  case Kind::Polygon:
    return QuakeMap::tr("drawn area");
  case Kind::Rect:
  case Kind::Circle:
    break;
  }
  return {};
}

QVariantMap MapArea::navArgs() const {
  QVariantMap a;
  switch (kind) {
  case Kind::Rect:
    a.insert(QStringLiteral("area"), box.toArgs());
    break;
  case Kind::Circle:
    a.insert(QStringLiteral("circle"), QVariantList{lat, lon, radiusKm});
    break;
  case Kind::Provinces:
    a.insert(QStringLiteral("provinces"), provinces);
    [[fallthrough]];
  case Kind::Polygon:
    a.insert(QStringLiteral("polygons"), cbi::polygonsToArgs(rings));
    a.insert(QStringLiteral("areaName"), name());
    break;
  }
  return a;
}

std::optional<MapArea> MapArea::fromArgs(const QVariantMap &args) {
  if (const auto box = GeoBox::fromArgs(args.value(QStringLiteral("area"))))
    return rect(*box);
  const QVariantList c = args.value(QStringLiteral("circle")).toList();
  if (c.size() == 3 && c[2].toDouble() > 0)
    return circle(c[0].toDouble(), c[1].toDouble(), c[2].toDouble());
  const std::vector<QPolygonF> rings =
      cbi::polygonsFromArgs(args.value(QStringLiteral("polygons")));
  if (rings.empty())
    return std::nullopt;
  MapArea a;
  a.rings = rings;
  a.provinces = args.value(QStringLiteral("provinces")).toStringList();
  if (a.provinces.isEmpty()) {
    // A provinces area that went through the catalog's filter comes back
    // with its polygons and its name only ("Elazığ + Malatya", name()):
    // the provinces are those the name lists, when every part is one.
    const QStringList parts = args.value(QStringLiteral("areaName"))
                                  .toString()
                                  .split(QStringLiteral(" + "),
                                         Qt::SkipEmptyParts);
    const auto &all = analysis::provinces();
    const bool named = !parts.isEmpty() &&
                       std::all_of(parts.begin(), parts.end(),
                                   [&all](const QString &name) {
                                     return std::any_of(
                                         all.begin(), all.end(),
                                         [&name](const analysis::Province &p) {
                                           return p.name == name;
                                         });
                                   });
    if (named)
      a.provinces = parts;
  }
  a.kind = a.provinces.isEmpty() ? Kind::Polygon : Kind::Provinces;
  return a;
}

// ---- the map ----

QuakeMap::QuakeMap(Theme *theme, QWidget *parent) : GeoMap(theme, parent) {
  setObjectName(QStringLiteral("quakeMap"));
  setFocusPolicy(Qt::StrongFocus);
}

void QuakeMap::setData(const QuakeSet *quakes,
                       const std::vector<MapStation> *stations) {
  quakes_ = quakes;
  stations_ = stations;
  projectedFor_ = nullptr; // project again
  selection_.clear();
  update();
}

void QuakeMap::setTime(double epoch) {
  if (epoch == t_)
    return;
  t_ = epoch;
  update();
}

void QuakeMap::setWindow(Window w) {
  window_ = w;
  update();
}

void QuakeMap::setSpeed(double yearsPerSecond) { speed_ = yearsPerSecond; }

void QuakeMap::setMinMagnitude(double m) {
  minMag_ = m;
  update();
}

void QuakeMap::setLayers(bool quakes, bool stations) {
  showQuakes_ = quakes;
  showStations_ = stations;
  update();
}

void QuakeMap::setSelection(const QSet<int> &indices) {
  selection_ = indices;
  update();
}

void QuakeMap::setArea(const std::optional<GeoBox> &box) {
  setArea(box ? std::optional<MapArea>(MapArea::rect(*box)) : std::nullopt);
}

void QuakeMap::setArea(const std::optional<MapArea> &area) {
  area_ = area;
  update();
}

void QuakeMap::setTool(Tool t) {
  tool_ = t;
  drawing_ = false;
  if (!vertices_.isEmpty()) {
    vertices_.clear();
    emit drawingChanged();
  }
  setCursor(t == Tool::Area || t == Tool::Circle || t == Tool::Polygon
                ? Qt::CrossCursor
                : Qt::ArrowCursor);
  update();
}

void QuakeMap::undoVertex() {
  if (vertices_.isEmpty())
    return;
  vertices_.removeLast();
  emit drawingChanged();
  update();
}

void QuakeMap::cancelDrawing() {
  const bool had = !vertices_.isEmpty();
  vertices_.clear();
  drawing_ = false;
  if (had)
    emit drawingChanged();
  update();
}

double QuakeMap::draggedRadiusKm() const {
  if (!drawing_ || tool_ != Tool::Circle)
    return 0;
  const QPointF a = toLatLon(dragFrom_), b = toLatLon(dragTo_);
  return analysis::haversineKm(a.x(), a.y(), b.x(), b.y());
}

void QuakeMap::closePolygon() {
  if (vertices_.size() < 3)
    return;
  const MapArea a = MapArea::polygon(vertices_);
  vertices_.clear();
  emit drawingChanged();
  update();
  emit shapeDrawn(a);
}

void QuakeMap::fitData() {
  if (width() < 50 || height() < 50) {
    fitPending_ = true;
    return;
  }
  fitPending_ = false;
  double latMin = 1e9, latMax = -1e9, lonMin = 1e9, lonMax = -1e9;
  const auto grow = [&](double lat, double lon) {
    latMin = std::min(latMin, lat);
    latMax = std::max(latMax, lat);
    lonMin = std::min(lonMin, lon);
    lonMax = std::max(lonMax, lon);
  };
  if (quakes_ && !quakes_->empty()) {
    for (int i = 0; i < quakes_->size(); ++i)
      grow(quakes_->lat[size_t(i)], quakes_->lon[size_t(i)]);
  } else if (stations_) {
    for (const MapStation &s : *stations_)
      grow(s.lat, s.lon);
  }
  if (latMin > latMax) {
    setView(39.0, 35.5, 1900.0);
    return;
  }
  const double lat = (latMin + latMax) / 2, lon = (lonMin + lonMax) / 2;
  const double kmLon =
      (lonMax - lonMin) * 111.32 * std::cos(lat * std::numbers::pi / 180.0);
  const double kmLat = (latMax - latMin) * 110.574;
  const double aspect = double(width()) / std::max(1, height());
  setView(lat, lon, std::max(60.0, std::max(kmLon, kmLat * aspect) * 1.08));
}

void QuakeMap::resizeEvent(QResizeEvent *e) {
  GeoMap::resizeEvent(e);
  if (fitPending_)
    fitData();
}

void QuakeMap::project() const {
  // The projection is linear in (lon, lat) for a given view: two points fix
  // it.
  const QPointF o = toPx(0, 0), a = toPx(1, 1);
  const double kx = a.x() - o.x(), ky = a.y() - o.y();
  const int nq = quakes_ ? quakes_->size() : 0;
  const int ns = stations_ ? int(stations_->size()) : 0;
  if (projectedFor_ == quakes_ && projectedCount_ == nq &&
      projectedStations_ == ns && kx == kx_ && ky == ky_ && o.x() == x0_ &&
      o.y() == y0_)
    return;
  kx_ = kx;
  ky_ = ky;
  x0_ = o.x();
  y0_ = o.y();
  projectedFor_ = quakes_;
  projectedCount_ = nq;
  projectedStations_ = ns;
  quakePx_.resize(size_t(nq));
  for (int i = 0; i < nq; ++i)
    quakePx_[size_t(i)] = QPointF(x0_ + kx_ * quakes_->lon[size_t(i)],
                                  y0_ + ky_ * quakes_->lat[size_t(i)]);
  stationPx_.resize(size_t(ns));
  for (int i = 0; i < ns; ++i)
    stationPx_[size_t(i)] = QPointF(x0_ + kx_ * (*stations_)[size_t(i)].lon,
                                    y0_ + ky_ * (*stations_)[size_t(i)].lat);
}

void QuakeMap::buildSprites(qreal dpr) {
  Theme *t = Theme::current();
  const QColor grey =
      t ? t->color(QStringLiteral("neutralText")) : QColor(0x47, 0x55, 0x69);
  const QColor orange =
      t ? t->color(QStringLiteral("orange")) : QColor(0xea, 0x58, 0x0c);
  const QColor station =
      t ? t->color(QStringLiteral("accent")) : QColor(0x25, 0x63, 0xeb);
  if (dpr == spriteDpr_ && grey == spriteInk_[0] && orange == spriteInk_[1] &&
      station == spriteInk_[2] && !greySprites_.isNull())
    return;
  spriteDpr_ = dpr;
  spriteInk_[0] = grey;
  spriteInk_[1] = orange;
  spriteInk_[2] = station;
  QColor rim = t ? t->color(QStringLiteral("surface")) : QColor(Qt::white);
  rim.setAlphaF(0.9f);
  const auto strip = [&](const QColor &fill) {
    QPixmap pm(QSize(int(std::ceil(kCell * kSprites * dpr)),
                     int(std::ceil(kCell * dpr))));
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(rim, 0.6));
    p.setBrush(fill);
    for (int k = 0; k < kSprites; ++k) {
      const double r = kMinSprite + kSpriteStep * k;
      p.drawEllipse(QPointF(kCell * k + kCell / 2, kCell / 2), r, r);
    }
    return pm;
  };
  greySprites_ = strip(grey);
  orangeSprites_ = strip(orange);
  QPixmap st(QSize(int(std::ceil(kStationCell * 2 * dpr)),
                   int(std::ceil(kStationCell * dpr))));
  st.setDevicePixelRatio(dpr);
  st.fill(Qt::transparent);
  {
    QPainter p(&st);
    p.setRenderHint(QPainter::Antialiasing);
    QColor fill = station;
    fill.setAlphaF(0.75f);
    p.setPen(QPen(rim, 0.6));
    p.setBrush(fill);
    p.drawPolygon(
        triangle(QPointF(kStationCell / 2, kStationCell / 2 + 0.6), kStationR));
    QColor line = station;
    line.setAlphaF(0.75f);
    p.setPen(QPen(line, 0.9));
    p.setBrush(Qt::NoBrush);
    p.drawPolygon(triangle(QPointF(kStationCell * 1.5, kStationCell / 2 + 0.6),
                           kStationR));
  }
  stationSprites_ = st;
}

void QuakeMap::paintLayers(QPainter &p) {
  drawnQuakes_ = drawnStations_ = 0;
  project();
  const qreal dpr = devicePixelRatioF();
  buildSprites(dpr);
  const QRectF seen = QRectF(rect()).adjusted(-16, -16, 16, 16);
  const Theme *theme = Theme::current();
  const auto col = [theme](const char *token, const QColor &fallback) {
    return theme ? theme->color(QLatin1String(token)) : fallback;
  };

  // Stations operating at the slider's date (hollow: dates unknown).
  if (showStations_ && stations_) {
    stationFrags_.clear();
    const qint64 day =
        QDateTime::fromSecsSinceEpoch(qint64(std::floor(t_)), QTimeZone::UTC)
            .date()
            .toJulianDay();
    const double cell = kStationCell * dpr;
    for (size_t i = 0; i < stations_->size(); ++i) {
      const QPointF &at = stationPx_[i];
      if (!seen.contains(at))
        continue;
      const Operating op = (*stations_)[i].at(day);
      if (op == Operating::No)
        continue;
      const double left = op == Operating::Yes ? 0 : cell;
      stationFrags_.push_back(QPainter::PixmapFragment::create(
          at, QRectF(left, 0, cell, cell), 1 / dpr, 1 / dpr));
    }
    if (!stationFrags_.empty())
      p.drawPixmapFragments(stationFrags_.data(), int(stationFrags_.size()),
                            stationSprites_);
    drawnStations_ = int(stationFrags_.size());
  }

  // Earthquakes of the window.
  if (showQuakes_ && quakes_ && !quakes_->empty()) {
    greyFrags_.clear();
    orangeFrags_.clear();
    rings_.clear();
    // The small ones are stamped into one picture, pixel by pixel: a dense
    // catalog has a hundred thousand of them.
    const QSize device = size() * dpr;
    if (dotLayer_.size() != device)
      dotLayer_ = QImage(device, QImage::Format_ARGB32_Premultiplied);
    dotLayer_.setDevicePixelRatio(dpr);
    dotLayer_.fill(Qt::transparent);
    bool dots = false;
    const int side = std::max(2, int(std::lround(kDotWidth * dpr)));
    const int w = dotLayer_.width(), h = dotLayer_.height();
    const qsizetype stride = dotLayer_.bytesPerLine() / 4;
    auto *pixels = reinterpret_cast<quint32 *>(dotLayer_.bits());
    const QRgb inks[2] = {spriteInk_[0].rgb(), spriteInk_[1].rgb()};
    const auto stamp = [&](const QPointF &at, bool recent, double opacity) {
      const uint a = uint(std::clamp(opacity, 0.0, 1.0) * 255.0 + 0.5);
      const QRgb c = inks[recent ? 1 : 0];
      const quint32 src = (a << 24) | ((qRed(c) * a / 255) << 16) |
                          ((qGreen(c) * a / 255) << 8) | (qBlue(c) * a / 255);
      const uint ia = 255 - a;
      const int x0 = int(std::floor(at.x() * dpr - side / 2.0));
      const int y0 = int(std::floor(at.y() * dpr - side / 2.0));
      for (int y = std::max(0, y0); y < std::min(h, y0 + side); ++y) {
        quint32 *row = pixels + y * stride;
        for (int x = std::max(0, x0); x < std::min(w, x0 + side); ++x) {
          // dst = src + dst * (1 - a), per channel (premultiplied).
          const quint32 d = row[x];
          quint32 rb = (d & 0xff00ff) * ia;
          rb = ((rb + ((rb >> 8) & 0xff00ff) + 0x800080) >> 8) & 0xff00ff;
          quint32 ag = ((d >> 8) & 0xff00ff) * ia;
          ag = (ag + ((ag >> 8) & 0xff00ff) + 0x800080) & 0xff00ff00;
          row[x] = src + (ag | rb);
        }
      }
      dots = true;
    };
    const auto [b, e] = quakes_->range(windowStart(t_, window_), t_);
    const double cell = kCell * dpr;
    for (int i = b; i < e; ++i) {
      const size_t k = size_t(i);
      const double m = quakes_->mag[k];
      if (m < minMag_)
        continue;
      const QPointF &at = quakePx_[k];
      if (!seen.contains(at))
        continue;
      const double age = (t_ - quakes_->epoch[k]) / kSecondsPerYear;
      const Look look = quakeLook(age, window_, speed_);
      const double r = mapdata::quakeRadius(m);
      if (r < kMinSprite) {
        stamp(at, look.recent, look.opacity);
      } else {
        const QRectF src(spriteIndex(r) * cell, 0, cell, cell);
        (look.recent ? orangeFrags_ : greyFrags_)
            .push_back(QPainter::PixmapFragment::create(
                at, src, 1 / dpr, 1 / dpr, 0, look.opacity));
      }
      if (look.ringOpacity > 0.01)
        rings_.push_back(i);
      ++drawnQuakes_;
    }
    // The many small ones as points, the larger as sprites, the recent on
    // top.
    if (dots)
      p.drawImage(QPointF(0, 0), dotLayer_);
    if (!greyFrags_.empty())
      p.drawPixmapFragments(greyFrags_.data(), int(greyFrags_.size()),
                            greySprites_);
    if (!orangeFrags_.empty())
      p.drawPixmapFragments(orangeFrags_.data(), int(orangeFrags_.size()),
                            orangeSprites_);
    p.setBrush(Qt::NoBrush);
    for (int i : rings_) {
      const size_t k = size_t(i);
      const double age = (t_ - quakes_->epoch[k]) / kSecondsPerYear;
      const Look look = quakeLook(age, window_, speed_);
      QColor ink = spriteInk_[1];
      ink.setAlphaF(float(look.ringOpacity));
      p.setPen(QPen(ink, 1.5));
      const double r = mapdata::quakeRadius(quakes_->mag[k]) + look.ring;
      p.drawEllipse(quakePx_[k], r, r);
    }
  }
  // The selection: a dark ring whatever the slider shows.
  if (quakes_ && !selection_.isEmpty()) {
    const QColor strong = col("strong", QColor(0x0f, 0x17, 0x2a));
    const QColor halo = col("surface", QColor(Qt::white));
    p.setBrush(Qt::NoBrush);
    for (int i : selection_) {
      if (i < 0 || i >= quakes_->size())
        continue;
      const QPointF &at = quakePx_[size_t(i)];
      const double r =
          std::max(3.0, mapdata::quakeRadius(quakes_->mag[size_t(i)])) + 2;
      p.setPen(QPen(halo, 4.5));
      p.drawEllipse(at, r, r);
      p.setPen(QPen(strong, 2.2));
      p.drawEllipse(at, r, r);
    }
  }
  drawArea(p);
}

QPolygonF QuakeMap::areaPx(const MapArea &a) const {
  QPolygonF out;
  const auto ring = [this, &out](const QPolygonF &r) {
    for (const QPointF &q : r)
      out << toPx(q.y(), q.x());
  };
  switch (a.kind) {
  case MapArea::Kind::Rect:
    out = QPolygonF(QRectF(toPx(a.box.latMax, a.box.lonMin),
                           toPx(a.box.latMin, a.box.lonMax))
                        .normalized());
    break;
  case MapArea::Kind::Circle:
    ring(circleRing(a.lat, a.lon, a.radiusKm));
    break;
  case MapArea::Kind::Polygon:
  case MapArea::Kind::Provinces:
    break; // several rings: see drawArea
  }
  return out;
}

void QuakeMap::drawArea(QPainter &p) {
  const Theme *theme = Theme::current();
  const QColor accent =
      theme ? theme->color(QStringLiteral("accent")) : QColor(0x25, 0x63, 0xeb);
  QColor fill = accent;
  fill.setAlphaF(0.08f);
  const QPen outline(accent, 1.5, Qt::DashLine);
  p.setRenderHint(QPainter::Antialiasing);
  const auto drawShape = [&](const MapArea &a) {
    QPainterPath path;
    path.setFillRule(Qt::WindingFill);
    if (a.kind == MapArea::Kind::Polygon ||
        a.kind == MapArea::Kind::Provinces) {
      for (const QPolygonF &r : a.rings) {
        QPolygonF px;
        for (const QPointF &q : r)
          px << toPx(q.y(), q.x());
        path.addPolygon(px);
        path.closeSubpath();
      }
    } else {
      path.addPolygon(areaPx(a));
      path.closeSubpath();
    }
    p.setBrush(fill);
    p.setPen(outline);
    p.drawPath(path);
  };
  if (area_ && area_->valid())
    drawShape(*area_);

  // What is being drawn.
  if (drawing_ && tool_ == Tool::Area) {
    const QRectF box = QRectF(dragFrom_, dragTo_).normalized();
    if (!box.isEmpty()) {
      p.setBrush(fill);
      p.setPen(outline);
      p.drawRect(box);
    }
  } else if (drawing_ && tool_ == Tool::Circle) {
    const double km = draggedRadiusKm();
    if (km > 0) {
      const QPointF c = toLatLon(dragFrom_);
      drawShape(MapArea::circle(c.x(), c.y(), km));
      p.setPen(QPen(accent, 1.2));
      p.drawLine(dragFrom_, dragTo_);
      const QString text =
          QuakeMap::tr("r = %1 km").arg(km, 0, 'f', km < 10 ? 1 : 0);
      const QRectF tr = p.fontMetrics()
                            .boundingRect(text)
                            .toRectF()
                            .adjusted(-5, -3, 5, 3);
      QRectF at = tr.translated(dragTo_ + QPointF(12, -12) - tr.bottomLeft());
      const QColor surface = theme ? theme->color(QStringLiteral("surface"))
                                   : QColor(Qt::white);
      p.setPen(Qt::NoPen);
      p.setBrush(surface);
      p.drawRoundedRect(at, 4, 4);
      p.setPen(accent);
      p.drawText(at, Qt::AlignCenter, text);
    }
  }
  if (!vertices_.isEmpty()) {
    QPolygonF px;
    for (const QPointF &q : vertices_)
      px << toPx(q.y(), q.x());
    if (hovering_)
      px << hover_;
    p.setBrush(fill);
    p.setPen(Qt::NoPen);
    if (px.size() >= 3)
      p.drawPolygon(px);
    p.setPen(QPen(accent, 1.8));
    p.setBrush(Qt::NoBrush);
    p.drawPolyline(px);
    const QColor surface =
        theme ? theme->color(QStringLiteral("surface")) : QColor(Qt::white);
    p.setBrush(surface);
    for (qsizetype i = 0; i < vertices_.size(); ++i) {
      // The first vertex larger once a click on it closes the polygon.
      const double r = i == 0 && vertices_.size() >= 3 ? 6.0 : 3.5;
      p.drawEllipse(px[i], r, r);
    }
  }
}

int QuakeMap::quakeAt(const QPointF &px) const {
  if (!showQuakes_ || !quakes_ || quakes_->empty())
    return -1;
  project();
  const auto [b, e] = quakes_->range(windowStart(t_, window_), t_);
  int best = -1;
  double bestD = 1e18;
  for (int i = b; i < e; ++i) {
    const size_t k = size_t(i);
    if (quakes_->mag[k] < minMag_)
      continue;
    const QPointF d = quakePx_[k] - px;
    const double dist = std::hypot(d.x(), d.y());
    const double reach =
        std::max(mapdata::quakeRadius(quakes_->mag[k]), 2.5) + 3.0;
    // Later ones are drawn over earlier ones: ties go to the later.
    if (dist <= reach && dist <= bestD) {
      bestD = dist;
      best = i;
    }
  }
  return best;
}

int QuakeMap::stationAt(const QPointF &px) const {
  if (!showStations_ || !stations_ || stations_->empty())
    return -1;
  project();
  const qint64 day =
      QDateTime::fromSecsSinceEpoch(qint64(std::floor(t_)), QTimeZone::UTC)
          .date()
          .toJulianDay();
  int best = -1;
  double bestD = kStationR + 3.0;
  for (size_t i = 0; i < stations_->size(); ++i) {
    if ((*stations_)[i].at(day) == Operating::No)
      continue;
    const QPointF d = stationPx_[i] - px;
    const double dist = std::hypot(d.x(), d.y());
    if (dist <= bestD) {
      bestD = dist;
      best = int(i);
    }
  }
  return best;
}

QString QuakeMap::tipFor(int i) const {
  const size_t k = size_t(i);
  const QString when =
      QDateTime::fromSecsSinceEpoch(qint64(quakes_->epoch[k]), QTimeZone::UTC)
          .toString(QStringLiteral("yyyy-MM-dd HH:mm"));
  QString near;
  if (stations_)
    near = stationsNear(*stations_, quakes_->lat[k], quakes_->lon[k],
                        quakes_->epoch[k])
               .text();
  QString text = QStringLiteral("<b>%1</b>")
                     .arg(tr("M %1 · %2 UTC")
                              .arg(double(quakes_->mag[k]), 0, 'f', 1)
                              .arg(when)
                              .toHtmlEscaped());
  if (!quakes_->place[k].isEmpty())
    text += QStringLiteral("<br>") + quakes_->place[k].toHtmlEscaped();
  text += QStringLiteral("<br>") +
          tr("Depth %1 km · stations within 100 km operating that day: %2")
              .arg(double(quakes_->depth[k]), 0, 'f', 1)
              .arg(near)
              .toHtmlEscaped();
  return text;
}

void QuakeMap::mousePressEvent(QMouseEvent *e) {
  swallowRelease_ = false;
  if (e->button() == Qt::RightButton && tool_ != Tool::Pick) {
    // The right button moves the map while a tool draws.
    QMouseEvent left(e->type(), e->position(), e->globalPosition(),
                     Qt::LeftButton, Qt::LeftButton, e->modifiers());
    GeoMap::mousePressEvent(&left);
    return;
  }
  if (e->button() == Qt::LeftButton &&
      (tool_ == Tool::Area || tool_ == Tool::Circle)) {
    setFocus(Qt::MouseFocusReason);
    drawing_ = true;
    dragFrom_ = dragTo_ = e->position();
    update();
    return;
  }
  if (tool_ == Tool::Polygon)
    setFocus(Qt::MouseFocusReason);
  GeoMap::mousePressEvent(e);
}

void QuakeMap::mouseMoveEvent(QMouseEvent *e) {
  if (drawing_) {
    dragTo_ = e->position();
    update();
    return;
  }
  GeoMap::mouseMoveEvent(e);
  if (tool_ == Tool::Polygon) {
    hover_ = e->position();
    hovering_ = true;
    if (!vertices_.isEmpty())
      update();
  }
  if (!isPanning() && e->buttons() == Qt::NoButton) {
    Qt::CursorShape shape = Qt::ArrowCursor;
    switch (tool_) {
    case Tool::Area:
    case Tool::Circle:
    case Tool::Polygon:
      shape = Qt::CrossCursor;
      break;
    case Tool::Province: {
      const QPointF ll = toLatLon(e->position());
      shape = analysis::provinceAt(ll.x(), ll.y()) ? Qt::PointingHandCursor
                                                   : Qt::ArrowCursor;
      break;
    }
    case Tool::Pick:
      shape = quakeAt(e->position()) >= 0 || stationAt(e->position()) >= 0
                  ? Qt::PointingHandCursor
                  : Qt::ArrowCursor;
      break;
    }
    setCursor(shape);
  }
}

void QuakeMap::mouseReleaseEvent(QMouseEvent *e) {
  if (drawing_ && e->button() == Qt::LeftButton) {
    drawing_ = false;
    dragTo_ = e->position();
    if (tool_ == Tool::Area) {
      const QRectF r = QRectF(dragFrom_, e->position()).normalized();
      if (r.width() > kSmallestDrag && r.height() > kSmallestDrag) {
        const QPointF a = toLatLon(r.topLeft()), b = toLatLon(r.bottomRight());
        emit areaDrawn(GeoBox::fromCorners(a.x(), a.y(), b.x(), b.y()));
      }
    } else if (tool_ == Tool::Circle &&
               QLineF(dragFrom_, dragTo_).length() > kSmallestDrag) {
      const QPointF c = toLatLon(dragFrom_), q = toLatLon(dragTo_);
      emit shapeDrawn(MapArea::circle(
          c.x(), c.y(), analysis::haversineKm(c.x(), c.y(), q.x(), q.y())));
    }
    update();
    return;
  }
  if (tool_ != Tool::Pick && e->button() == Qt::RightButton) {
    QMouseEvent left(e->type(), e->position(), e->globalPosition(),
                     Qt::LeftButton, Qt::NoButton, e->modifiers());
    GeoMap::mouseReleaseEvent(&left);
    setCursor(tool_ == Tool::Province ? Qt::ArrowCursor : Qt::CrossCursor);
    return;
  }
  if (tool_ == Tool::Area || tool_ == Tool::Circle)
    return;
  const bool panned = isPanning();
  GeoMap::mouseReleaseEvent(e);
  if (panned || e->button() != Qt::LeftButton)
    return;
  if (swallowRelease_) { // the release of a double click's second press
    swallowRelease_ = false;
    return;
  }
  const QPointF at = e->position();
  switch (tool_) {
  case Tool::Pick: {
    const int i = quakeAt(at);
    if (i >= 0) {
      emit quakeClicked(i);
      emit stationClicked(-1);
    } else {
      emit stationClicked(stationAt(at));
    }
    break;
  }
  case Tool::Polygon: {
    if (vertices_.size() >= 3) {
      const QPointF first = toPx(vertices_.first().y(), vertices_.first().x());
      if (QLineF(first, at).length() <= kCloseReach) {
        closePolygon();
        return;
      }
    }
    if (!vertices_.isEmpty()) {
      const QPointF last = toPx(vertices_.last().y(), vertices_.last().x());
      if (QLineF(last, at).length() <= kSameVertex)
        return;
    }
    const QPointF ll = toLatLon(at);
    vertices_ << QPointF(ll.y(), ll.x());
    hover_ = at;
    emit drawingChanged();
    update();
    break;
  }
  case Tool::Province: {
    const QPointF ll = toLatLon(at);
    const analysis::Province *p = analysis::provinceAt(ll.x(), ll.y());
    const auto &all = analysis::provinces();
    if (p && !all.empty())
      emit provinceClicked(int(p - all.data()));
    break;
  }
  case Tool::Area:
  case Tool::Circle:
    break;
  }
}

void QuakeMap::mouseDoubleClickEvent(QMouseEvent *e) {
  if (e->button() != Qt::LeftButton)
    return;
  switch (tool_) {
  case Tool::Pick:
    if (quakeAt(e->position()) < 0 && stationAt(e->position()) < 0)
      fitData();
    break;
  case Tool::Polygon: {
    // The first click of the pair added the vertex here (when it was not
    // there already); the polygon closes with what it has.
    const QPointF ll = toLatLon(e->position());
    const QPointF here(ll.y(), ll.x());
    if (vertices_.isEmpty() ||
        QLineF(toPx(vertices_.last().y(), vertices_.last().x()),
               e->position())
                .length() > kSameVertex) {
      vertices_ << here;
      emit drawingChanged();
    }
    swallowRelease_ = true;
    if (vertices_.size() >= 3)
      closePolygon();
    break;
  }
  case Tool::Area:
  case Tool::Circle:
  case Tool::Province:
    break;
  }
}

bool QuakeMap::claimsClick(const QPointF &px) const {
  return tool_ != Tool::Pick || quakeAt(px) >= 0 || stationAt(px) >= 0;
}

void QuakeMap::keyPressEvent(QKeyEvent *e) {
  if (e->key() == Qt::Key_Backspace && tool_ == Tool::Polygon &&
      !vertices_.isEmpty()) {
    undoVertex();
    return;
  }
  if (e->key() == Qt::Key_Escape && (!vertices_.isEmpty() || drawing_)) {
    cancelDrawing();
    return;
  }
  GeoMap::keyPressEvent(e);
}

bool QuakeMap::event(QEvent *e) {
  if (e->type() == QEvent::ToolTip) {
    auto *he = static_cast<QHelpEvent *>(e);
    const int i = quakeAt(QPointF(he->pos()));
    if (i >= 0) {
      const QPointF at = quakePx_[size_t(i)];
      QToolTip::showText(he->globalPos(), tipFor(i), this,
                         QRectF(at.x() - 10, at.y() - 10, 20, 20).toRect());
      return true;
    }
  }
  return GeoMap::event(e);
}

} // namespace skg
