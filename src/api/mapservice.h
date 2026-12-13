// map.*: what the Map page draws: the catalogue's earthquakes as columns
// sorted by time (for the time slider), the stations with the dates they
// operated, counts by year, what lies in a picked area or near an
// earthquake, and the picks (the earthquakes chosen one by one, and the
// drawn area) the page hands on to the Cases page and the Catalog step.
//
//   map.changed  { state }   read again, picked, an area drawn, the view
//
// The earthquakes are the open study's catalogue when it names one (read
// through CatalogService, so the Catalog step and the map read a file once),
// else the built-in list. The study is followed: once read, the map reads
// again when the study's catalogue or extra stations change.
//
// The data types below (mapdata::) are the map's rules without widgets; the
// Qt page draws from them directly (QuakeMap keeps its binary searches and
// sprites over these columns).
#pragma once

#include <QDateTime>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QMetaType>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include "analysis/events.h"
#include "api/service.h"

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
  static GeoBox fromCorners(double lat0, double lon0, double lat1, double lon1);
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

namespace api {

class MapService : public Service {
  Q_OBJECT
public:
  explicit MapService(Backend &backend);
  void install(Dispatcher &d) override;

  // What the page remembers between sessions: the magnitude filter, the
  // slider's window, the speed of play and the layers shown ("qsfcp":
  // quakes, stations, faults, countries, provinces; provinces are off
  // unless chosen).
  struct View {
    double minMag = 4.0;
    mapdata::Window window = mapdata::Window::LastFiveYears;
    double speed = 1.0;
    QString layers = QStringLiteral("qsfc");
  };
  View view() const { return view_; }
  void setView(const View &v);

  // Reads the stations and the earthquakes again: the study's catalogue
  // (a job, unless `wait` or already read) or the built-in list. Answers
  // the job's id, or 0 when done at once.
  quint64 load(bool wait = false);
  bool loading() const { return loading_; }
  // load() has been asked for once; the study is followed from then on.
  bool loadStarted() const { return started_; }
  // Where the earthquakes come from, in words.
  QString source() const { return source_; }
  // The data the map draws; the page keeps the pointers while it draws.
  std::shared_ptr<const mapdata::QuakeSet> quakes() const { return quakes_; }
  std::shared_ptr<const std::vector<mapdata::MapStation>> stations() const {
    return stations_;
  }

  // Earthquakes per calendar year of at least `minMag` (the time bar's
  // bars), from quakes()->firstYear.
  std::vector<int> yearCounts(double minMag) const {
    return mapdata::yearHistogram(*quakes_, minMag);
  }
  // Earthquakes drawn at `t` (in the window, passing `minMag`), fast enough
  // for every frame of play; stations shown at its day (all but those
  // known to be closed).
  int quakesShown(double t, mapdata::Window w, double minMag) const;
  int stationsShown(double t) const;
  // What lies in `box` at `t`: its earthquakes (largest first) and its
  // stations.
  std::vector<int> quakesIn(const mapdata::GeoBox &box, double t,
                            mapdata::Window w, double minMag) const;
  int stationsIn(const mapdata::GeoBox &box) const;
  // Operating stations within 100 km of earthquake `index` on its day.
  mapdata::NearCount near(int index) const;

  // The picks: earthquakes in the order picked, and the drawn area.
  QList<int> picks() const { return picks_; }
  void togglePick(int index);
  void setPicks(const QList<int> &indices);
  std::optional<mapdata::GeoBox> area() const { return area_; }
  void setArea(const std::optional<mapdata::GeoBox> &box);
  // Takes every earthquake out of the picks and removes the area.
  void clear();
  // The Cases page's {"addEvents": [...]} for the picks, in time order.
  // study.notOpen when no study is open (cases belong to one).
  bool casesArgs(QVariantList *events, Error *error) const;

  QJsonObject state() const;

signals:
  void loadingChanged();
  // New data: the page sets the map's data again.
  void loaded();
  void picksChanged();
  void areaChanged();
  void viewChanged();

private:
  QString studyKey() const;
  void take(std::vector<analysis::Event> events, const QString &source);
  void changed();
  QJsonObject pickJson(int index) const;

  View view_;
  std::shared_ptr<const mapdata::QuakeSet> quakes_;
  std::shared_ptr<const std::vector<mapdata::MapStation>> stations_;
  // Earthquakes passing cumulativeMag_ before index i.
  mutable std::vector<int> cumulative_;
  mutable double cumulativeMag_ = -1;
  mutable const void *cumulativeFor_ = nullptr;
  QString source_, loadedKey_;
  bool loading_ = false, started_ = false;
  QList<int> picks_;
  std::optional<mapdata::GeoBox> area_;
};

// The API's names of the slider's windows: "lastYear", "lastFiveYears",
// "all".
QString name(mapdata::Window w);

} // namespace api
} // namespace skg

Q_DECLARE_METATYPE(skg::mapdata::GeoBox)
