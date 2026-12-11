#include "modules/map/quakemap.h"

#include <QHelpEvent>
#include <QMouseEvent>
#include <QPainterPath>
#include <QResizeEvent>
#include <QTimeZone>
#include <QToolTip>

#include <algorithm>
#include <cmath>
#include <numbers>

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

} // namespace

QuakeMap::QuakeMap(Theme *theme, QWidget *parent) : GeoMap(theme, parent) {
  setObjectName(QStringLiteral("quakeMap"));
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
  area_ = box;
  update();
}

void QuakeMap::setTool(Tool t) {
  tool_ = t;
  drawing_ = false;
  setCursor(t == Tool::Area ? Qt::CrossCursor : Qt::ArrowCursor);
  update();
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
  // The area, or the one being drawn.
  QRectF box;
  if (drawing_)
    box = QRectF(dragFrom_, dragTo_).normalized();
  else if (area_)
    box = QRectF(toPx(area_->latMax, area_->lonMin),
                 toPx(area_->latMin, area_->lonMax))
              .normalized();
  if (!box.isEmpty()) {
    const QColor accent = col("accent", QColor(0x25, 0x63, 0xeb));
    QColor fill = accent;
    fill.setAlphaF(0.08f);
    p.setBrush(fill);
    p.setPen(QPen(accent, 1.5, Qt::DashLine));
    p.drawRect(box);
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
  if (tool_ == Tool::Area) {
    if (e->button() == Qt::LeftButton) {
      drawing_ = true;
      dragFrom_ = dragTo_ = e->position();
      update();
      return;
    }
    if (e->button() == Qt::RightButton) {
      // The right button moves the map while the left one draws.
      QMouseEvent left(e->type(), e->position(), e->globalPosition(),
                       Qt::LeftButton, Qt::LeftButton, e->modifiers());
      GeoMap::mousePressEvent(&left);
    }
    return;
  }
  GeoMap::mousePressEvent(e);
}

void QuakeMap::mouseMoveEvent(QMouseEvent *e) {
  if (drawing_) {
    dragTo_ = e->position();
    update();
    return;
  }
  GeoMap::mouseMoveEvent(e);
  if (!isPanning() && e->buttons() == Qt::NoButton)
    setCursor(tool_ == Tool::Area           ? Qt::CrossCursor
              : quakeAt(e->position()) >= 0 ? Qt::PointingHandCursor
                                            : Qt::ArrowCursor);
}

void QuakeMap::mouseReleaseEvent(QMouseEvent *e) {
  if (drawing_ && e->button() == Qt::LeftButton) {
    drawing_ = false;
    const QRectF r = QRectF(dragFrom_, e->position()).normalized();
    if (r.width() > 6 && r.height() > 6) {
      const QPointF a = toLatLon(r.topLeft()), b = toLatLon(r.bottomRight());
      emit areaDrawn(GeoBox::fromCorners(a.x(), a.y(), b.x(), b.y()));
    }
    update();
    return;
  }
  if (tool_ == Tool::Area) {
    if (e->button() == Qt::RightButton) {
      QMouseEvent left(e->type(), e->position(), e->globalPosition(),
                       Qt::LeftButton, Qt::NoButton, e->modifiers());
      GeoMap::mouseReleaseEvent(&left);
      setCursor(Qt::CrossCursor);
    }
    return;
  }
  const bool panned = isPanning();
  GeoMap::mouseReleaseEvent(e);
  if (!panned && e->button() == Qt::LeftButton) {
    const int i = quakeAt(e->position());
    if (i >= 0)
      emit quakeClicked(i);
  }
}

void QuakeMap::mouseDoubleClickEvent(QMouseEvent *e) {
  if (e->button() == Qt::LeftButton && quakeAt(e->position()) < 0)
    fitData();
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
