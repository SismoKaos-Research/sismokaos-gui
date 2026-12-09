// What the Map page shows, as data and rules without widgets: the
// earthquakes in time order with an index per year, the stations with the
// days they were operating, the time window of the slider, the rectangle
// drawn on the map, and how many stations were operating within 100 km of
// an earthquake on its day. The page and its tests share these.
#pragma once

#include <QDateTime>
#include <QMetaType>
#include <QList>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

#include <optional>
#include <utility>
#include <vector>

#include "analysis/events.h"

namespace skg {

namespace study {
struct ExtraStation;
}
namespace tdvms {
struct CatalogStation;
class StationDates;
} // namespace tdvms

namespace mapdata {

// A rectangle of latitude and longitude, both bounds included.
struct GeoBox {
  double latMin = 0, latMax = 0, lonMin = 0, lonMax = 0;
  bool valid() const { return latMin < latMax && lonMin < lonMax; }
  bool contains(double lat, double lon) const {
    return lat >= latMin && lat <= latMax && lon >= lonMin && lon <= lonMax;
  }
  // From two corners in any order, each (lat, lon).
  static GeoBox fromCorners(double lat0, double lon0, double lat1,
                            double lon1);
  // The form the navigation contract carries: {latMin, latMax, lonMin,
  // lonMax}.
  QVariantList toArgs() const;
  // Nothing when `v` is not such a list or not a valid box.
  static std::optional<GeoBox> fromArgs(const QVariant &v);
  // "36.80–39.10° N · 36.20–40.10° E" in the interface's words.
  QString text() const;
  bool operator==(const GeoBox &o) const = default;
};

// The earthquakes, oldest first, as columns.
struct QuakeSet {
  std::vector<double> epoch; // UTC seconds, ascending
  std::vector<float> lat, lon, mag, depth;
  std::vector<QString> place, id;
  int firstYear = 0, lastYear = -1;
  // yearStart[k]: the first index of year firstYear + k; one more entry at
  // the end (= size()).
  std::vector<int> yearStart;

  int size() const { return int(epoch.size()); }
  bool empty() const { return epoch.empty(); }
  int years() const { return lastYear - firstYear + 1; }
  static QuakeSet from(std::vector<analysis::Event> events);
  // The indices [first, last) of the earthquakes with from < epoch <= to.
  std::pair<int, int> range(double from, double to) const;
  // The contract's form of an earthquake (Map -> Cases): id, time (UTC
  // QDateTime), lat, lon, depth, m, place.
  QVariantMap eventArgs(int i) const;
  // The index of the earthquake with this id, or -1.
  int indexOf(const QString &id) const;
};

// How a station's dates lie to a day.
enum class Operating { Unknown, Yes, No };

struct MapStation {
  QString code, network;
  double lat = 0, lon = 0;
  // Operating periods as Julian day numbers [opened, closed]; an open end
  // is the smallest or largest int. Empty: no dates known.
  std::vector<std::pair<qint64, qint64>> periods;
  Operating at(qint64 julianDay) const;
  bool dated() const { return !periods.empty(); }
};

// The station list with each station's dates, then the study's extra
// stations (no dates unless the list has the code).
std::vector<MapStation> mapStations(const QList<tdvms::CatalogStation> &list,
                                    const tdvms::StationDates &dates,
                                    const QList<study::ExtraStation> &extra);

// Stations within `radiusKm` of a place that were operating on the day of
// `epoch`, and those whose dates are not known (counted apart, never as
// operating).
struct NearCount {
  int operating = 0;
  int undated = 0;
  // "12" or "12 (+3 without dates)".
  QString text() const;
};
NearCount stationsNear(const std::vector<MapStation> &stations, double lat,
                       double lon, double epoch, double radiusKm = 100.0);

// The slider's window: what it shows behind its date.
enum class Window { LastYear, LastFiveYears, All };
inline constexpr double kSecondsPerYear = 365.25 * 86400.0;
// The earliest epoch the window keeps (exclusive) at time `t`.
double windowStart(double t, Window w);
// Whether an earthquake at `epoch` is drawn at time `t`.
inline bool inWindow(double epoch, double t, Window w) {
  return epoch <= t && epoch > windowStart(t, w);
}

// How an earthquake of age `ageYears` is drawn at the slider's date.
struct Look {
  bool recent = false; // the last three months: the accent colour
  double opacity = 1;
  double ring = 0;        // a fading ring around a new one: its extra radius,
  double ringOpacity = 0; // or 0
};
Look quakeLook(double ageYears, Window w, double speedYearsPerSecond);
// Radius in pixels of an earthquake of magnitude m.
double quakeRadius(double m);

// Earthquakes per calendar year with magnitude >= minMag, from firstYear.
std::vector<int> yearHistogram(const QuakeSet &q, double minMag);

// The earthquakes inside `box` that the slider shows at `t` and that pass
// the magnitude filter, largest first.
std::vector<int> quakesInBox(const QuakeSet &q, const GeoBox &box, double t,
                             Window w, double minMag);
// The stations inside `box`.
int stationsInBox(const std::vector<MapStation> &stations, const GeoBox &box);

} // namespace mapdata
} // namespace skg

Q_DECLARE_METATYPE(skg::mapdata::GeoBox)
