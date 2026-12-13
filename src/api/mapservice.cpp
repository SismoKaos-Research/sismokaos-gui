#include "api/mapservice.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QHash>
#include <QSettings>
#include <QTimeZone>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>

#include "api/backend.h"
#include "api/catalogservice.h"
#include "api/dispatcher.h"
#include "study/catalogs.h"
#include "study/store.h"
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

GeoBox GeoBox::fromCorners(double lat0, double lon0, double lat1, double lon1) {
  return {std::min(lat0, lat1), std::max(lat0, lat1), std::min(lon0, lon1),
          std::max(lon0, lon1)};
}

QVariantList GeoBox::toArgs() const { return {latMin, latMax, lonMin, lonMax}; }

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
    q.yearStart[size_t(k)] =
        int(std::lower_bound(q.epoch.begin(), q.epoch.end(), start) -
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
    // A catalogue without ids: its time names the event well enough.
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
  l.opacity = l.recent
                  ? 0.95
                  : std::max(0.25, 0.7 - 0.45 * std::min(1.0, ageYears / span));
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
  return int(std::count_if(
      stations.begin(), stations.end(),
      [&box](const MapStation &s) { return box.contains(s.lat, s.lon); }));
}

} // namespace skg::mapdata

namespace skg::api {

using namespace mapdata;

namespace {

QString s(const char *text) { return QString::fromLatin1(text); }

// The page's words, under its old context so that their translations hold.
struct PageText {
  Q_DECLARE_TR_FUNCTIONS(skg::MapPage)
};

const QString kMinMag = QStringLiteral("map/minMagnitude");
const QString kWindow = QStringLiteral("map/window");
const QString kSpeed = QStringLiteral("map/speed");
const QString kLayers = QStringLiteral("map/layers");

std::optional<Window> windowFromName(const QString &n) {
  for (Window w : {Window::LastYear, Window::LastFiveYears, Window::All})
    if (name(w) == n)
      return w;
  return std::nullopt;
}

QJsonValue timeOf(double epoch) {
  return jsonTime(QDateTime::fromMSecsSinceEpoch(
      qint64(std::llround(epoch * 1000.0)), QTimeZone::UTC));
}

QJsonValue dayOf(qint64 julian) {
  if (julian == std::numeric_limits<qint64>::min() ||
      julian == std::numeric_limits<qint64>::max())
    return QJsonValue();
  return QDate::fromJulianDay(julian).toString(Qt::ISODate);
}

QJsonObject nearJson(const NearCount &n) {
  return {{s("operating"), n.operating},
          {s("undated"), n.undated},
          {s("text"), n.text()}};
}

QJsonObject eventJson(const QVariantMap &a) {
  return {{s("id"), a.value(s("id")).toString()},
          {s("time"), jsonTime(a.value(s("time")).toDateTime())},
          {s("lat"), jsonNumber(a.value(s("lat")).toDouble())},
          {s("lon"), jsonNumber(a.value(s("lon")).toDouble())},
          {s("depth"), jsonNumber(a.value(s("depth")).toDouble())},
          {s("m"), jsonNumber(a.value(s("m")).toDouble())},
          {s("place"), a.value(s("place")).toString()}};
}

QJsonArray intArray(const QList<int> &l) {
  QJsonArray a;
  for (int i : l)
    a.append(i);
  return a;
}

std::optional<GeoBox> boxFromJson(const QJsonValue &v, bool *bad) {
  *bad = false;
  if (v.isNull() || v.isUndefined())
    return std::nullopt;
  const QJsonArray a = v.toArray();
  if (!v.isArray() || a.size() != 4) {
    *bad = true;
    return std::nullopt;
  }
  const GeoBox b = GeoBox::fromCorners(a[0].toDouble(), a[2].toDouble(),
                                       a[1].toDouble(), a[3].toDouble());
  if (!b.valid()) {
    *bad = true;
    return std::nullopt;
  }
  return b;
}

} // namespace

QString name(Window w) {
  switch (w) {
  case Window::LastYear:
    return s("lastYear");
  case Window::LastFiveYears:
    return s("lastFiveYears");
  case Window::All:
    break;
  }
  return s("all");
}

MapService::MapService(Backend &backend)
    : Service(backend), quakes_(std::make_shared<const QuakeSet>()),
      stations_(std::make_shared<const std::vector<MapStation>>()) {
  const QSettings *st = backend.qsettings();
  view_.minMag = st->value(kMinMag, 4.0).toDouble();
  const int w = st->value(kWindow, int(Window::LastFiveYears)).toInt();
  view_.window = Window(std::clamp(w, 0, 2));
  view_.speed = st->value(kSpeed, 1.0).toDouble();
  view_.layers = st->value(kLayers, QStringLiteral("qsfc")).toString();
  // Once read, the map follows the study's catalogue and extra stations.
  connect(backend.store(), &study::StudyStore::changed, this, [this] {
    if (started_ && studyKey() != loadedKey_)
      load();
  });
}

void MapService::setView(const View &v) {
  view_ = v;
  QSettings *st = backend().qsettings();
  st->setValue(kMinMag, v.minMag);
  st->setValue(kWindow, int(v.window));
  st->setValue(kSpeed, v.speed);
  st->setValue(kLayers, v.layers);
  emit viewChanged();
  changed();
}

QString MapService::studyKey() const {
  const study::StudyStore *st = backend().store();
  if (!st->isOpen())
    return QStringLiteral("builtin");
  const study::Study &sd = st->study();
  QString key = sd.catalog.isEmpty()
                    ? QStringLiteral("builtin")
                    : sd.catalogPath() + QLatin1Char('|') +
                          QString::number(sd.catalogUtcOffsetHours);
  for (const study::ExtraStation &x : sd.extraStations)
    key += QLatin1Char('|') + x.network + QLatin1Char('.') + x.code;
  return key;
}

quint64 MapService::load(bool wait) {
  started_ = true;
  const QString key = studyKey();
  loadedKey_ = key;
  // The stations: quick to read.
  QList<study::ExtraStation> extra;
  const study::StudyStore *st = backend().store();
  if (st->isOpen())
    extra = st->study().extraStations;
  stations_ = std::make_shared<const std::vector<MapStation>>(
      mapStations(tdvms::loadStations(), tdvms::StationDates::shared(), extra));
  const bool studyCatalog = st->isOpen() && !st->study().catalog.isEmpty();
  if (!studyCatalog) {
    const study::BuiltInCatalog b = study::builtInCatalog();
    take(study::builtInEvents(), PageText::tr("built-in list (M ≥ %1 · %2–%3)")
                                     .arg(b.minMagnitude, 0, 'f', 1)
                                     .arg(b.first.year())
                                     .arg(b.last.year()));
    return 0;
  }
  const study::Study &sd = st->study();
  const QString path = sd.catalogPath();
  const QString name = QFileInfo(path).fileName();
  if (!wait) {
    loading_ = true;
    emit loadingChanged();
    changed();
  }
  // A dense catalogue takes seconds to read: a job, shared with the
  // Catalog step when it reads the same file.
  return backend().catalog().readEvents(
      path, sd.catalogUtcOffsetHours, wait, this,
      [this, key, name](const CatalogService::Read &r) {
        if (loadedKey_ != key)
          return; // a later load took over
        loading_ = false;
        emit loadingChanged();
        if (r.error.isEmpty() && r.events)
          take(*r.events, PageText::tr("the study's catalog (%1)").arg(name));
        else
          take(study::builtInEvents(),
               PageText::tr(
                   "built-in list: the study's catalog cannot be read (%1)")
                   .arg(r.error));
      },
      PageText::tr("Read the map's catalog"), QStringLiteral("map"));
}

void MapService::take(std::vector<analysis::Event> events,
                      const QString &source) {
  // Keep the picks across a reload where the same earthquakes are there.
  QStringList keep;
  for (int i : std::as_const(picks_))
    keep << quakes_->id[size_t(i)];
  quakes_ = std::make_shared<const QuakeSet>(QuakeSet::from(std::move(events)));
  source_ = source;
  picks_.clear();
  for (const QString &id : std::as_const(keep)) {
    const int i = quakes_->indexOf(id);
    if (i >= 0)
      picks_ << i;
  }
  emit loaded();
  emit picksChanged();
  changed();
}

int MapService::quakesShown(double t, Window w, double minMag) const {
  const QuakeSet &q = *quakes_;
  if (cumulativeFor_ != quakes_.get() || cumulativeMag_ != minMag) {
    const int n = q.size();
    cumulative_.assign(size_t(n + 1), 0);
    for (int i = 0; i < n; ++i)
      cumulative_[size_t(i + 1)] =
          cumulative_[size_t(i)] + (q.mag[size_t(i)] >= minMag ? 1 : 0);
    cumulativeFor_ = quakes_.get();
    cumulativeMag_ = minMag;
  }
  const auto [b, e] = q.range(windowStart(t, w), t);
  return cumulative_[size_t(e)] - cumulative_[size_t(b)];
}

int MapService::stationsShown(double t) const {
  const qint64 day = QDateTime::fromSecsSinceEpoch(qint64(t), QTimeZone::UTC)
                         .date()
                         .toJulianDay();
  int n = 0;
  for (const MapStation &st : *stations_)
    n += st.at(day) != Operating::No ? 1 : 0;
  return n;
}

std::vector<int> MapService::quakesIn(const GeoBox &box, double t, Window w,
                                      double minMag) const {
  return quakesInBox(*quakes_, box, t, w, minMag);
}

int MapService::stationsIn(const GeoBox &box) const {
  return stationsInBox(*stations_, box);
}

NearCount MapService::near(int index) const {
  if (index < 0 || index >= quakes_->size())
    return {};
  const size_t k = size_t(index);
  return stationsNear(*stations_, quakes_->lat[k], quakes_->lon[k],
                      quakes_->epoch[k]);
}

void MapService::togglePick(int index) {
  if (index < 0 || index >= quakes_->size())
    return;
  if (picks_.contains(index))
    picks_.removeAll(index);
  else
    picks_ << index;
  emit picksChanged();
  changed();
}

void MapService::setPicks(const QList<int> &indices) {
  QList<int> next;
  for (int i : indices)
    if (i >= 0 && i < quakes_->size() && !next.contains(i))
      next << i;
  if (next == picks_)
    return;
  picks_ = next;
  emit picksChanged();
  changed();
}

void MapService::setArea(const std::optional<GeoBox> &box) {
  if (box == area_)
    return;
  area_ = box;
  emit areaChanged();
  changed();
}

void MapService::clear() {
  const bool had = !picks_.isEmpty();
  picks_.clear();
  if (had)
    emit picksChanged();
  if (area_) {
    area_.reset();
    emit areaChanged();
  }
  changed();
}

bool MapService::casesArgs(QVariantList *events, Error *error) const {
  if (picks_.isEmpty()) {
    if (error)
      *error = Error{s("map.noPicks"), tr("No earthquake is picked."), {}};
    return false;
  }
  if (!backend().store()->isOpen()) {
    if (error)
      *error = noStudy().error();
    return false;
  }
  QList<int> order = picks_;
  std::sort(order.begin(), order.end(), [this](int a, int b) {
    return quakes_->epoch[size_t(a)] < quakes_->epoch[size_t(b)];
  });
  events->clear();
  for (int i : std::as_const(order))
    *events << quakes_->eventArgs(i);
  return true;
}

void MapService::changed() {
  emitEvent(s("map.changed"), {{s("state"), state()}});
}

QJsonObject MapService::pickJson(int index) const {
  return {{s("index"), index},
          {s("event"), eventJson(quakes_->eventArgs(index))},
          {s("near"), nearJson(near(index))}};
}

QJsonObject MapService::state() const {
  const QuakeSet &q = *quakes_;
  QJsonValue area;
  if (area_)
    area =
        QJsonArray{area_->latMin, area_->latMax, area_->lonMin, area_->lonMax};
  return {{s("source"), source_},
          {s("loading"), loading_},
          {s("started"), started_},
          {s("quakeCount"), q.size()},
          {s("stationCount"), int(stations_->size())},
          {s("firstYear"), q.empty() ? QJsonValue() : QJsonValue(q.firstYear)},
          {s("lastYear"), q.empty() ? QJsonValue() : QJsonValue(q.lastYear)},
          {s("first"), q.empty() ? QJsonValue() : timeOf(q.epoch.front())},
          {s("last"), q.empty() ? QJsonValue() : timeOf(q.epoch.back())},
          {s("picks"), intArray(picks_)},
          {s("area"), area},
          {s("view"), QJsonObject{{s("minMag"), view_.minMag},
                                  {s("window"), name(view_.window)},
                                  {s("speed"), view_.speed},
                                  {s("layers"), view_.layers}}}};
}

void MapService::install(Dispatcher &d) {
  d.addType({s("MapWindow"), s("\"lastYear\" | \"lastFiveYears\" | \"all\""),
             s("Which earthquakes the time bar shows behind its date.")});
  d.addType({s("MapView"),
             s("{ minMag: number; window: MapWindow; speed: number; layers: "
               "string }"),
             s("The page's view, remembered: the magnitude filter, the time "
               "bar's window, the speed of play in years per second, the "
               "layers shown (q quakes, s stations, f faults, c "
               "countries, p provinces).")});
  d.addType({s("MapState"),
             s("{ source: string; loading: boolean; started: boolean; "
               "quakeCount: number; stationCount: number; firstYear: number | "
               "null; lastYear: number | null; first: string | null; last: "
               "string | null; picks: number[]; area: number[] | null; view: "
               "MapView }"),
             s("What the map holds: where its earthquakes come from, how "
               "many, over which years; the picked earthquakes (indices into "
               "map.quakes) and the drawn area [latMin, latMax, lonMin, "
               "lonMax].")});
  d.addType({s("MapQuakes"),
             s("{ epoch: number[]; lat: number[]; lon: number[]; mag: "
               "number[]; depth: number[]; place: string[]; id: string[]; "
               "firstYear: number; yearStart: number[] }"),
             s("The earthquakes as columns sorted by time (epoch: UTC "
               "seconds); yearStart[k] is the first index of year firstYear "
               "+ k, with one more entry at the end.")});
  d.addType({s("MapPeriod"), s("{ from: string | null; to: string | null }"),
             s("Days a station operated (YYYY-MM-DD); null: open.")});
  d.addType({s("MapStation"),
             s("{ code: string; network: string; lat: number; lon: number; "
               "periods: MapPeriod[] }"),
             s("A station with the days it operated; no periods: not "
               "known.")});
  d.addType({s("MapNear"),
             s("{ operating: number; undated: number; text: string }"),
             s("Stations within 100 km of an earthquake that operated on "
               "its day, and those whose dates are not known.")});
  d.addType({s("MapEvent"),
             s("{ id: string; time: string | null; lat: number | null; lon: "
               "number | null; depth: number | null; m: number | null; "
               "place: string }"),
             s("An earthquake as the Cases page takes it (addEvents).")});
  d.addType({s("MapPick"),
             s("{ index: number; event: MapEvent; near: MapNear }"),
             {}});
  d.addType({s("MapArea"),
             s("{ quakes: number[]; total: number; stations: number }"),
             s("What lies in an area: its earthquakes the time bar shows "
               "(largest first, at most limit), how many there are, and its "
               "stations.")});

  d.addEvent({s("map.changed"),
              s("The map read its data again, or its picks, area or view "
                "changed."),
              s("{ state: MapState }")});

  d.add({s("map.state"), s("What the map holds and what is picked."), s("{}"),
         s("MapState")},
        [this](const QJsonObject &) { return Result(state()); });
  d.add({s("map.load"),
         s("Reads the stations and the earthquakes again (the study's "
           "catalogue as a job, answering its id; null when done at once)."),
         s("{}"), s("{ jobId: number | null }")},
        [this](const QJsonObject &) -> Result {
          const quint64 id = load();
          return QJsonObject{
              {s("jobId"), id ? QJsonValue(double(id)) : QJsonValue()}};
        });
  d.add({s("map.quakes"), s("The earthquakes as columns sorted by time."),
         s("{}"), s("MapQuakes")},
        [this](const QJsonObject &) -> Result {
          const QuakeSet &q = *quakes_;
          QJsonArray epoch, lat, lon, mag, depth, place, id, years;
          for (int i = 0; i < q.size(); ++i) {
            const size_t k = size_t(i);
            epoch.append(q.epoch[k]);
            lat.append(double(q.lat[k]));
            lon.append(double(q.lon[k]));
            mag.append(jsonNumber(double(q.mag[k])));
            depth.append(jsonNumber(double(q.depth[k])));
            place.append(q.place[k]);
            id.append(q.id[k]);
          }
          for (int y : q.yearStart)
            years.append(y);
          return QJsonObject{
              {s("epoch"), epoch},    {s("lat"), lat},
              {s("lon"), lon},        {s("mag"), mag},
              {s("depth"), depth},    {s("place"), place},
              {s("id"), id},          {s("firstYear"), q.firstYear},
              {s("yearStart"), years}};
        });
  d.add({s("map.stations"),
         s("The stations with the days they operated, then the study's "
           "extra stations."),
         s("{}"), s("MapStation[]")},
        [this](const QJsonObject &) -> Result {
          QJsonArray out;
          for (const MapStation &st : *stations_) {
            QJsonArray periods;
            for (const auto &[from, to] : st.periods)
              periods.append(
                  QJsonObject{{s("from"), dayOf(from)}, {s("to"), dayOf(to)}});
            out.append(QJsonObject{{s("code"), st.code},
                                   {s("network"), st.network},
                                   {s("lat"), st.lat},
                                   {s("lon"), st.lon},
                                   {s("periods"), periods}});
          }
          return out;
        });
  d.add({s("map.yearCounts"),
         s("Earthquakes per calendar year of at least minMag (the view's "
           "filter when not given), from firstYear."),
         s("{ minMag?: number }"),
         s("{ firstYear: number; counts: number[] }")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const double m = p.number("minMag", view_.minMag);
          if (!p.ok())
            return p.error();
          QJsonArray counts;
          for (int c : yearHistogram(*quakes_, m))
            counts.append(c);
          return QJsonObject{{s("firstYear"), quakes_->firstYear},
                             {s("counts"), counts}};
        });
  d.add({s("map.shown"),
         s("How many earthquakes and stations the map shows at a time with "
           "the view's window and filter (or those given)."),
         s("{ time: string; window?: MapWindow; minMag?: number }"),
         s("{ quakes: number; stations: number }")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QDateTime t = p.time("time");
          const QString w = p.string("window", name(view_.window));
          const double m = p.number("minMag", view_.minMag);
          const auto win = windowFromName(w);
          if (p.ok() && !win)
            p.invalid("window", QStringLiteral("lastYear, lastFiveYears or "
                                               "all"));
          if (p.ok() && !t.isValid())
            p.invalid("time", QStringLiteral("an ISO 8601 time"));
          if (!p.ok())
            return p.error();
          const double epoch = double(t.toMSecsSinceEpoch()) / 1000.0;
          return QJsonObject{{s("quakes"), quakesShown(epoch, *win, m)},
                             {s("stations"), stationsShown(epoch)}};
        });
  d.add({s("map.inArea"),
         s("What lies in an area (the drawn one when none is given) at a "
           "time: its earthquakes, largest first, and its stations."),
         s("{ time: string; area?: number[]; window?: MapWindow; minMag?: "
           "number; limit?: number }"),
         s("MapArea")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QDateTime t = p.time("time");
          const QString w = p.string("window", name(view_.window));
          const double m = p.number("minMag", view_.minMag);
          const int limit = p.integer("limit", 300);
          bool bad = false;
          std::optional<GeoBox> box =
              boxFromJson(params.value(s("area")), &bad);
          const auto win = windowFromName(w);
          if (p.ok() && bad)
            p.invalid("area", QStringLiteral("[latMin, latMax, lonMin, "
                                             "lonMax]"));
          if (p.ok() && !win)
            p.invalid("window", QStringLiteral("lastYear, lastFiveYears or "
                                               "all"));
          if (p.ok() && !t.isValid())
            p.invalid("time", QStringLiteral("an ISO 8601 time"));
          if (!box)
            box = area_;
          if (p.ok() && !box)
            p.invalid("area", QStringLiteral("no area given or drawn"));
          if (!p.ok())
            return p.error();
          const std::vector<int> in =
              quakesIn(*box, double(t.toMSecsSinceEpoch()) / 1000.0, *win, m);
          QJsonArray quakes;
          for (int i = 0; i < std::min<int>(limit, int(in.size())); ++i)
            quakes.append(in[size_t(i)]);
          return QJsonObject{{s("quakes"), quakes},
                             {s("total"), int(in.size())},
                             {s("stations"), stationsIn(*box)}};
        });
  d.add({s("map.near"),
         s("Operating stations within 100 km of an earthquake on its day."),
         s("{ index: number }"), s("MapNear")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const int index = p.integer("index");
          if (p.ok() && (index < 0 || index >= quakes_->size()))
            p.invalid("index", QStringLiteral("no such earthquake"));
          if (!p.ok())
            return p.error();
          return nearJson(near(index));
        });
  d.add({s("map.pick"),
         s("Adds an earthquake to the picks, or takes it out again; "
           "answers the picks."),
         s("{ index: number }"), s("number[]")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const int index = p.integer("index");
          if (p.ok() && (index < 0 || index >= quakes_->size()))
            p.invalid("index", QStringLiteral("no such earthquake"));
          if (!p.ok())
            return p.error();
          togglePick(index);
          return intArray(picks_);
        });
  d.add({s("map.setPicks"), s("Sets the picks, in this order."),
         s("{ indices: number[] }"), s("number[]")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QJsonArray a = p.array("indices");
          if (!p.ok())
            return p.error();
          QList<int> l;
          for (const QJsonValue &v : a)
            l << v.toInt(-1);
          setPicks(l);
          return intArray(picks_);
        });
  d.add({s("map.picks"),
         s("The picked earthquakes in the order picked, with the stations "
           "near each."),
         s("{}"), s("MapPick[]")},
        [this](const QJsonObject &) -> Result {
          QJsonArray out;
          for (int i : picks_)
            out.append(pickJson(i));
          return out;
        });
  d.add({s("map.setArea"),
         s("Draws an area [latMin, latMax, lonMin, lonMax], or removes it "
           "(null)."),
         s("{ area: number[] | null }"), s("null")},
        [this](const QJsonObject &params) -> Result {
          bool bad = false;
          const std::optional<GeoBox> box =
              boxFromJson(params.value(s("area")), &bad);
          if (bad || !params.contains(s("area"))) {
            Params p(params);
            p.invalid("area", QStringLiteral("[latMin, latMax, lonMin, "
                                             "lonMax] or null"));
            return p.error();
          }
          setArea(box);
          return {};
        });
  d.add({s("map.clear"),
         s("Takes every earthquake out of the picks and removes the area."),
         s("{}"), s("null")},
        [this](const QJsonObject &) {
          clear();
          return Result();
        });
  d.add({s("map.casesArgs"),
         s("The picks as the Cases page takes them, in time order "
           "(navigation \"cases\" {addEvents}); map.noPicks without picks, "
           "study.notOpen without a study."),
         s("{}"), s("{ addEvents: MapEvent[] }")},
        [this](const QJsonObject &) -> Result {
          QVariantList events;
          Error e;
          if (!casesArgs(&events, &e))
            return e;
          QJsonArray out;
          for (const QVariant &v : events)
            out.append(eventJson(v.toMap()));
          return QJsonObject{{s("addEvents"), out}};
        });
  d.add({s("map.setView"),
         s("Sets the view (the fields given; the others stay)."),
         s("{ view: Partial<MapView> }"), s("MapView")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QJsonObject vo = p.object("view");
          if (!p.ok())
            return p.error();
          Params q(vo);
          View v = view_;
          v.minMag = q.number("minMag", v.minMag);
          v.speed = q.number("speed", v.speed);
          v.layers = q.string("layers", v.layers);
          const QString w = q.string("window", name(v.window));
          const auto win = windowFromName(w);
          if (q.ok() && !win)
            q.invalid("window", QStringLiteral("lastYear, lastFiveYears or "
                                               "all"));
          if (!q.ok())
            return q.error();
          v.window = *win;
          setView(v);
          return state().value(s("view"));
        });
}

} // namespace skg::api
