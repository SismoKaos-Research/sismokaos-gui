// When each station was operating: the opening and closing dates AFAD's
// station page gives (see data/PROVENANCE.md). Shipped as a resource; a
// refresh writes a newer copy into the user's config dir, which is then
// preferred.
//
// The dates say when a station existed, not whether it has data: an
// operating station can have gaps of any length. They are used to rule out
// what cannot be there (a station opened after a case's span, or closed
// before it), never to promise what is.
#pragma once

#include <QCoreApplication>
#include <QDate>
#include <QHash>
#include <QList>
#include <QString>

#include <functional>

#include "tdvms/http.h"

namespace skg::tdvms {

// One stretch of operation. A station AFAD lists twice (moved, rebuilt) has
// two. An invalid `opened` is "not stated"; an invalid `closed` is "still
// operating" (or not stated).
struct OperatingPeriod {
  QDate opened, closed;
  QString sensor; // "Velocity", "Acceleration", ... as AFAD names it
};

// How a station's operation lies to a span of days.
enum class Operating {
  Unknown, // no dates for the station
  Whole,   // operating on every day of the span
  Part,    // on some of its days
  None     // on none: opened after it, or closed before it
};

class StationDates {
public:
  // network,code,opened,closed,sensor; dates as YYYY-MM-DD.
  static StationDates parse(const QByteArray &csv);
  // The user's refreshed copy when there is one, else the shipped one.
  static StationDates load();
  // Loaded once; reload() after a refresh.
  static const StationDates &shared();
  static void reload();

  // The periods of a station, oldest first. With an empty `network`, those
  // of every network that has the code. Empty: nothing is known.
  QList<OperatingPeriod> periods(const QString &code,
                                 const QString &network = {}) const;
  bool known(const QString &code, const QString &network = {}) const {
    return !periods(code, network).isEmpty();
  }
  // Against the days [from, to] (both included).
  Operating during(const QString &code, const QDate &from, const QDate &to,
                   const QString &network = {}) const;
  // Whether the station was operating on `day`; true when nothing is known.
  bool mayHaveData(const QString &code, const QDate &day,
                   const QString &network = {}) const;
  // The first opening and the last closing; `closed` is invalid when a
  // period is still open. Both invalid when nothing is known.
  OperatingPeriod extent(const QString &code,
                         const QString &network = {}) const;
  int stations() const { return int(byKey_.size()); }
  bool isEmpty() const { return byKey_.isEmpty(); }

private:
  QHash<QString, QList<OperatingPeriod>> byKey_; // "NET.CODE"
  QHash<QString, QStringList> networksOf_;       // code -> networks
};

// Where a refreshed copy lives: <config>/station_dates.csv.
QString stationDatesPath();

// Asks AFAD's station page for the dates of the stations of the list in
// use (catalog.h), one request per station with `pauseMs` between them, and
// writes them to stationDatesPath(). Dates already known (shipped or from an
// earlier refresh) are asked for again only with `all`. `progress(done,
// total, station)` is called per station; `stop` is polled, and what was
// learned up to then is kept. Returns how many stations were asked. Throws
// std::runtime_error when the site cannot be reached or answers in a form
// that is not understood.
struct DatesRefresh {
  int asked = 0;   // requests made
  int learned = 0; // stations that now have dates and had none
  int failed = 0;
  int notListed = 0; // stations AFAD's page does not have
  bool stopped = false;
};
DatesRefresh refreshStationDates(
    Http &http, bool all, int pauseMs,
    const std::function<void(int, int, const QString &)> &progress = {},
    const std::function<bool()> &stop = {});

// For the tables: what the dates say of the station against the days
// [from, to], or empty when it was operating throughout or nothing is known.
// "not operating in the span: opened 2012-05-03", "opened 2019-08-01, part
// way into the span".
QString operatingNote(const QString &code, const QDate &from, const QDate &to,
                      const QString &network = {});
// "2008-06-13 – 2026-07-27", "since 2008-06-13", or empty when unknown.
QString operatingRange(const QString &code, const QString &network = {});

// The page writes a three-digit code with a leading zero ("509" is "0509").
QString afadCode(const QString &code);

} // namespace skg::tdvms
