#include "modules/map/mapdata.h"

#include <QCoreApplication>
#include <QHash>
#include <QTimeZone>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>

#include "study/study.h"
#include "tdvms/catalog.h"
#include "tdvms/stationdates.h"

namespace skg::mapdata {

namespace {

struct Text {
  Q_DECLARE_TR_FUNCTIONS(skg::MapData)
};

constexpr qint64 kOpenStart = std::numeric_limits<qint64>::min();
constexpr qint64 kOpenEnd = std::numeric_limits<qint64>::max();

int yearOf(double epoch) {
  return QDateTime::fromSecsSinceEpoch(qint64(std::floor(epoch)),
                                       QTimeZone::UTC)
      .date()
      .year();
}

} // namespace

GeoBox GeoBox::fromCorners(double lat0, double lon0, double lat1,
                           double lon1) {
  return {std::min(lat0, lat1), std::max(lat0, lat1), std::min(lon0, lon1),
          std::max(lon0, lon1)};
}

QVariantList GeoBox::toArgs() const {
  return {latMin, latMax, lonMin, lonMax};
}

std::optional<GeoBox> GeoBox::fromArgs(const QVariant &v) {
  const QVariantList l = v.toList();
  if (l.size() != 4)
    return std::nullopt;
  GeoBox b;
  bool ok[4] = {};
  b.latMin = l[0].toDouble(&ok[0]);
  b.latMax = l[1].toDouble(&ok[1]);
  b.lonMin = l[2].toDouble(&ok[2]);
  b.lonMax = l[3].toDouble(&ok[3]);
  if (!(ok[0] && ok[1] && ok[2] && ok[3]) || !b.valid())
    return std::nullopt;
  return b;
}

QString GeoBox::text() const {
  return Text::tr("%1–%2° N · %3–%4° E")
      .arg(latMin, 0, 'f', 2)
      .arg(latMax, 0, 'f', 2)
      .arg(lonMin, 0, 'f', 2)
      .arg(lonMax, 0, 'f', 2);
}

QuakeSet QuakeSet::from(std::vector<analysis::Event> events) {
  std::stable_sort(events.begin(), events.end(),
                   [](const analysis::Event &a, const analysis::Event &b) {
                     return a.epoch < b.epoch;
                   });
  QuakeSet q;
  const size_t n = events.size();
  q.epoch.reserve(n);
  q.lat.reserve(n);
  q.lon.reserve(n);
  q.mag.reserve(n);
  q.depth.reserve(n);
  q.place.reserve(n);
  q.id.reserve(n);
  for (analysis::Event &e : events) {
    q.epoch.push_back(e.epoch);
    q.lat.push_back(float(e.lat));
    q.lon.push_back(float(e.lon));
    q.mag.push_back(float(e.mag));
    q.depth.push_back(float(e.depthKm));
    q.place.push_back(std::move(e.place));
    q.id.push_back(std::move(e.id));
  }
  if (n == 0)
    return q;
  q.firstYear = yearOf(q.epoch.front());
  q.lastYear = yearOf(q.epoch.back());
  q.yearStart.assign(size_t(q.years() + 1), int(n));
  // Walk the years: the first index at or after 1 January of each.
  for (int k = 0; k < q.years(); ++k) {
    const double start = double(
        QDateTime(QDate(q.firstYear + k, 1, 1), QTime(0, 0), QTimeZone::UTC)
            .toSecsSinceEpoch());
    q.yearStart[size_t(k)] = int(
        std::lower_bound(q.epoch.begin(), q.epoch.end(), start) -
        q.epoch.begin());
  }
  return q;
}

std::pair<int, int> QuakeSet::range(double from, double to) const {
  // (from, to]: upper_bound on both ends.
  const auto b = std::upper_bound(epoch.begin(), epoch.end(), from);
  const auto e = std::upper_bound(b, epoch.end(), to);
  return {int(b - epoch.begin()), int(e - epoch.begin())};
}

QVariantMap QuakeSet::eventArgs(int i) const {
  const size_t k = size_t(i);
  QString eventId = id[k];
  if (eventId.isEmpty())
    // A catalog without ids: its time names the event well enough.
    eventId = QDateTime::fromSecsSinceEpoch(qint64(epoch[k]), QTimeZone::UTC)
                  .toString(QStringLiteral("yyyyMMddHHmmss"));
  return {
      {QStringLiteral("id"), eventId},
      {QStringLiteral("time"),
       QDateTime::fromMSecsSinceEpoch(qint64(std::llround(epoch[k] * 1000.0)),
                                      QTimeZone::UTC)},
      {QStringLiteral("lat"), double(lat[k])},
      {QStringLiteral("lon"), double(lon[k])},
      {QStringLiteral("depth"), double(depth[k])},
      {QStringLiteral("m"), double(mag[k])},
      {QStringLiteral("place"), place[k]},
  };
}

int QuakeSet::indexOf(const QString &eventId) const {
  if (eventId.isEmpty())
    return -1;
  for (int i = 0; i < size(); ++i)
    if (id[size_t(i)] == eventId)
      return i;
  return -1;
}

Operating MapStation::at(qint64 julianDay) const {
  if (periods.empty())
    return Operating::Unknown;
  for (const auto &[from, to] : periods)
    if (julianDay >= from && julianDay <= to)
      return Operating::Yes;
  return Operating::No;
}

std::vector<MapStation> mapStations(const QList<tdvms::CatalogStation> &list,
                                    const tdvms::StationDates &dates,
                                    const QList<study::ExtraStation> &extra) {
  std::vector<MapStation> out;
  out.reserve(size_t(list.size() + extra.size()));
  QHash<QString, int> seen; // NET.CODE
  const auto periodsOf = [&dates](const QString &code, const QString &net) {
    std::vector<std::pair<qint64, qint64>> p;
    for (const tdvms::OperatingPeriod &op : dates.periods(code, net))
      p.emplace_back(op.opened.isValid() ? op.opened.toJulianDay() : kOpenStart,
                     op.closed.isValid() ? op.closed.toJulianDay() : kOpenEnd);
    return p;
  };
  for (const tdvms::CatalogStation &s : list) {
    MapStation m;
    m.code = s.code;
    m.network = s.network;
    m.lat = s.latitude;
    m.lon = s.longitude;
    m.periods = periodsOf(s.code, s.network);
    seen.insert(s.network + QLatin1Char('.') + s.code, int(out.size()));
    out.push_back(std::move(m));
  }
  for (const study::ExtraStation &x : extra) {
    if (seen.contains(x.network + QLatin1Char('.') + x.code))
      continue;
    MapStation m;
    m.code = x.code;
    m.network = x.network;
    m.lat = x.lat;
    m.lon = x.lon;
    m.periods = periodsOf(x.code, x.network);
    out.push_back(std::move(m));
  }
  return out;
}

QString NearCount::text() const {
  if (undated == 0)
    return QString::number(operating);
  return Text::tr("%1 (+%2 without dates)").arg(operating).arg(undated);
}

NearCount stationsNear(const std::vector<MapStation> &stations, double lat,
                       double lon, double epoch, double radiusKm) {
  NearCount n;
  const qint64 day =
      QDateTime::fromSecsSinceEpoch(qint64(std::floor(epoch)), QTimeZone::UTC)
          .date()
          .toJulianDay();
  // A cheap box first: a degree of latitude is about 111 km everywhere.
  const double dLat = radiusKm / 110.0;
  for (const MapStation &s : stations) {
    if (std::abs(s.lat - lat) > dLat)
      continue;
    if (tdvms::distanceKm(lat, lon, s.lat, s.lon) > radiusKm)
      continue;
    switch (s.at(day)) {
    case Operating::Unknown:
      ++n.undated;
      break;
    case Operating::Yes:
      ++n.operating;
      break;
    case Operating::No:
      break;
    }
  }
  return n;
}

double windowStart(double t, Window w) {
  switch (w) {
  case Window::LastYear:
    return t - kSecondsPerYear;
  case Window::LastFiveYears:
    return t - 5 * kSecondsPerYear;
  case Window::All:
    break;
  }
  return -std::numeric_limits<double>::infinity();
}

Look quakeLook(double ageYears, Window w, double speedYearsPerSecond) {
  Look l;
  l.recent = ageYears < 0.25;
  const double span = w == Window::LastYear        ? 1.0
                      : w == Window::LastFiveYears ? 5.0
                                                   : 10.0;
  l.opacity = l.recent ? 0.95
                       : std::max(0.25, 0.7 - 0.45 * std::min(1.0, ageYears /
                                                                       span));
  // A new earthquake rings for about a tenth of a second of play, longer
  // at a faster speed so that the eye still catches it.
  const double fresh = 0.12 * std::max(1.0, speedYearsPerSecond);
  if (ageYears >= 0 && ageYears < fresh) {
    const double f = 1.0 - ageYears / fresh;
    l.ring = 10.0 * f;
    l.ringOpacity = 0.8 * f;
  }
  return l;
}

double quakeRadius(double m) {
  if (!(m > 0))
    return 1.2;
  if (m < 4.0)
    return 1.0 + 0.1 * m;
  return std::min(14.0, 1.4 + 1.5 * std::pow(m - 4.0, 1.5));
}

std::vector<int> yearHistogram(const QuakeSet &q, double minMag) {
  if (q.empty())
    return {};
  std::vector<int> counts(size_t(q.years()), 0);
  for (int k = 0; k < q.years(); ++k)
    for (int i = q.yearStart[size_t(k)]; i < q.yearStart[size_t(k + 1)]; ++i)
      if (q.mag[size_t(i)] >= minMag)
        ++counts[size_t(k)];
  return counts;
}

std::vector<int> quakesInBox(const QuakeSet &q, const GeoBox &box, double t,
                             Window w, double minMag) {
  std::vector<int> out;
  const auto [b, e] = q.range(windowStart(t, w), t);
  for (int i = b; i < e; ++i) {
    const size_t k = size_t(i);
    if (q.mag[k] >= minMag && box.contains(q.lat[k], q.lon[k]))
      out.push_back(i);
  }
  std::stable_sort(out.begin(), out.end(), [&q](int a, int c) {
    return q.mag[size_t(a)] > q.mag[size_t(c)];
  });
  return out;
}

int stationsInBox(const std::vector<MapStation> &stations, const GeoBox &box) {
  return int(std::count_if(stations.begin(), stations.end(),
                           [&box](const MapStation &s) {
                             return box.contains(s.lat, s.lon);
                           }));
}

} // namespace skg::mapdata
