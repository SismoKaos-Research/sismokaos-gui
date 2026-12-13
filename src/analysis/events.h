// Earthquake and station catalogs for the analysis tools: the AFAD event
// export (Date, Latitude, Longitude, Depth, Type, Magnitude, Location),
// station lists, and the searches SCAP's catalog page offers: by date,
// magnitude and place; stations near an event; events near a station by
// SCAP's distance bands; the main event of a period.
#pragma once

#include <QString>
#include <QStringList>

#include <optional>
#include <vector>

namespace skg::analysis {

struct Event {
  double epoch = 0; // UTC seconds
  double lat = 0, lon = 0;
  double depthKm = 0;
  double mag = 0;
  QString type;  // ML, Mw, ...
  QString place; // "Sivrice (Elazig)"
  QString id;
};

struct Station {
  QString code, network;
  double lat = 0, lon = 0;
  double heightM = 0;
  QString province, district;
};

// The first and last origin time of `events` (in any order) and the longest
// time between two consecutive ones, in seconds; zeros when empty.
struct EventSpan {
  double first = 0, last = 0, longestGap = 0;
};
EventSpan eventSpan(const std::vector<Event> &events);

// Which agency's layout a catalog file has, from its header row. The layout
// is not the agency: writeAfadCsv() and the catalog download write the AFAD
// layout for any agency's events (see CatalogShelf::targetFor()).
enum class CatalogLayout {
  Afad,  // Date, Latitude, Longitude, Depth, Type, Magnitude, Location,
         // EventID, every one of them (also what writeAfadCsv writes)
  Koeri, // Boğaziçi KOERI: tarih_saat, deprem_kodu, enlem, boylam, xM, ...
  Other  // anything else with time, place and magnitude columns
};
CatalogLayout catalogLayout(const QStringList &header);

// Reads the AFAD CSV (plain or .gz). The export's times are taken as UTC
// plus `catalogUtcOffsetHours` (SCAP keeps one catalog in Turkey time,
// +3, and one in UTC). Throws std::runtime_error.
//
// A KOERI file (catalogLayout() Koeri) is read too: its time is tarih_saat
// (UTC), its magnitude xM (the largest of MD, ML, Mw, Ms, Mb; the type is
// the column it comes from), its id deprem_kodu, its place yer. Its "Sm"
// rows (tip: suspected quarry blasts, nearly all in working hours) are left
// out and counted in `blastsLeftOut` when given.
std::vector<Event> loadEvents(const QString &path,
                              double catalogUtcOffsetHours = 0.0,
                              int *blastsLeftOut = nullptr);
// Code, latitude, longitude (and network, height, province, district when
// present), as the AFAD station list or tdvms's embedded one. Throws.
std::vector<Station> loadStations(const QString &path);
// Writes events in the AFAD export's layout (Date as dd/MM/yyyy HH:MM:SS
// in UTC, Latitude, Longitude, Depth, Type, Magnitude, Location, EventID),
// which loadEvents() and every tool read. Throws std::runtime_error when the
// file cannot be written.
void writeAfadCsv(const std::vector<Event> &events, const QString &path);
std::optional<Station> findStation(const std::vector<Station> &stations,
                                   const QString &code);

struct EventQuery {
  std::optional<double> startEpoch, endEpoch; // [start, end)
  std::optional<double> minMag, maxMag;
  QString placeContains; // case-insensitive
  std::optional<double> centerLat, centerLon, radiusKm;
};
std::vector<Event> selectEvents(const std::vector<Event> &events,
                                const EventQuery &q);

struct StationDistance {
  Station station;
  double km = 0;
  double bearing = 0; // from the reference point to the station
};
std::vector<StationDistance>
stationsWithin(const std::vector<Station> &stations, double lat, double lon,
               double radiusKm);

// SCAP's bands: which magnitudes count at which distance from the station.
struct DistanceBand {
  double minKm, maxKm, minMag;
  QString name;
};
const std::vector<DistanceBand> &
scapBands(); // 0-100 all, 100-300 M3+, 300-500 M5+, 500-1000 M6+

struct EventAtStation {
  Event event;
  double km = 0;
  double bearing = 0; // station -> event
  int band = -1;      // index into the bands, -1 when none applies
};
// Events relevant to a station: within some band, with distance and bearing.
std::vector<EventAtStation>
eventsForStation(const std::vector<Event> &events, double lat, double lon,
                 const std::vector<DistanceBand> &bands = scapBands());
// The largest event of magnitude >= minMag among those, or nullopt.
std::optional<EventAtStation>
mainEvent(const std::vector<EventAtStation> &events, double minMag = 5.0);

// "24012020_M6.8_Sivrice__Elazig": SCAP's folder name for an event.
QString eventFolderName(const Event &e);

} // namespace skg::analysis
