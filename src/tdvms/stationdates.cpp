#include "tdvms/stationdates.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QMutexLocker>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QThread>
#include <QUrl>

#include <algorithm>
#include <memory>
#include <stdexcept>

#include "tdvms/catalog.h"
#include "tdvms/settings.h"

namespace skg::tdvms {

namespace {

const QString kSite = QStringLiteral("https://deprem.afad.gov.tr/");
const char kResource[] = ":/tdvms/data/station_dates.csv";
// A station still operating carries a closing date far in the future.
constexpr int kOpenFromYear = 2100;

QString keyOf(const QString &network, const QString &code) {
  return network + '.' + code;
}

// "2008-06-13T00:00:00" -> the day; nothing, or the far future -> invalid.
QDate dayOf(const QString &text) {
  const QDate d = QDate::fromString(text.left(10), Qt::ISODate);
  return d.isValid() && d.year() < kOpenFromYear ? d : QDate();
}

bool before(const OperatingPeriod &a, const OperatingPeriod &b) {
  const QDate lo(1, 1, 1);
  return (a.opened.isValid() ? a.opened : lo) <
         (b.opened.isValid() ? b.opened : lo);
}

// Whether the period holds a day of [from, to].
bool touches(const OperatingPeriod &p, const QDate &from, const QDate &to) {
  return !(p.opened.isValid() && p.opened > to) &&
         !(p.closed.isValid() && p.closed < from);
}

// Whether the period holds every day of [from, to].
bool covers(const OperatingPeriod &p, const QDate &from, const QDate &to) {
  return !(p.opened.isValid() && p.opened > from) &&
         !(p.closed.isValid() && p.closed < to);
}

QByteArray toCsv(const QHash<QString, QList<OperatingPeriod>> &all) {
  QStringList lines;
  for (auto it = all.begin(); it != all.end(); ++it) {
    const int dot = it.key().indexOf('.');
    for (const OperatingPeriod &p : it.value())
      lines << QStringLiteral("%1,%2,%3,%4,%5")
                   .arg(it.key().left(dot), it.key().mid(dot + 1),
                        p.opened.toString(Qt::ISODate),
                        p.closed.toString(Qt::ISODate),
                        QString(p.sensor).remove(',').remove('"'));
  }
  lines.sort();
  return "network,code,opened,closed,sensor\n" +
         lines.join('\n').toUtf8() + "\n";
}

QMutex gMutex;
std::shared_ptr<const StationDates> gShared;
// Refreshes are few; the copies they replace stay alive for whoever still
// holds a reference from shared().
QList<std::shared_ptr<const StationDates>> gKept;

QString why(const HttpResult &r) {
  return r.error.isEmpty() ? QStringLiteral("HTTP %1").arg(r.status) : r.error;
}

} // namespace

QString afadCode(const QString &code) {
  static const QRegularExpression three(QStringLiteral("^\\d{3}$"));
  return three.match(code).hasMatch() ? '0' + code : code;
}

QString stationDatesPath() {
  return configDir() + QStringLiteral("/station_dates.csv");
}

StationDates StationDates::parse(const QByteArray &csv) {
  StationDates out;
  const QList<QByteArray> lines = csv.split('\n');
  if (lines.isEmpty())
    return out;
  const QStringList header =
      QString::fromUtf8(lines.first()).trimmed().split(',');
  const int cNet = header.indexOf(QLatin1String("network")),
            cCode = header.indexOf(QLatin1String("code")),
            cOpen = header.indexOf(QLatin1String("opened")),
            cClose = header.indexOf(QLatin1String("closed")),
            cSensor = header.indexOf(QLatin1String("sensor"));
  if (cNet < 0 || cCode < 0 || cOpen < 0 || cClose < 0)
    return out;
  for (int i = 1; i < lines.size(); ++i) {
    const QStringList f = QString::fromUtf8(lines[i]).trimmed().split(',');
    if (f.size() <= std::max({cNet, cCode, cOpen, cClose}))
      continue;
    OperatingPeriod p;
    p.opened = QDate::fromString(f[cOpen], Qt::ISODate);
    p.closed = QDate::fromString(f[cClose], Qt::ISODate);
    if (cSensor >= 0 && cSensor < f.size())
      p.sensor = f[cSensor];
    if (!p.opened.isValid() && !p.closed.isValid())
      continue;
    if (f[cCode].isEmpty())
      continue;
    out.byKey_[keyOf(f[cNet], f[cCode])] << p;
    QStringList &nets = out.networksOf_[f[cCode]];
    if (!nets.contains(f[cNet]))
      nets << f[cNet];
  }
  for (QList<OperatingPeriod> &list : out.byKey_)
    std::stable_sort(list.begin(), list.end(), before);
  return out;
}

StationDates StationDates::load() {
  QFile user(stationDatesPath());
  if (user.exists() && user.open(QIODevice::ReadOnly)) {
    StationDates d = parse(user.readAll());
    if (!d.isEmpty())
      return d;
  }
  QFile res(QString::fromLatin1(kResource));
  if (res.open(QIODevice::ReadOnly))
    return parse(res.readAll());
  return {};
}

const StationDates &StationDates::shared() {
  QMutexLocker lock(&gMutex);
  if (!gShared)
    gShared = std::make_shared<const StationDates>(load());
  return *gShared;
}

void StationDates::reload() {
  auto fresh = std::make_shared<const StationDates>(load());
  QMutexLocker lock(&gMutex);
  if (gShared)
    gKept << gShared;
  gShared = fresh;
}

QList<OperatingPeriod> StationDates::periods(const QString &code,
                                             const QString &network) const {
  if (!network.isEmpty())
    return byKey_.value(keyOf(network, code));
  QList<OperatingPeriod> out;
  for (const QString &net : networksOf_.value(code))
    out += byKey_.value(keyOf(net, code));
  std::stable_sort(out.begin(), out.end(), before);
  return out;
}

Operating StationDates::during(const QString &code, const QDate &from,
                               const QDate &to, const QString &network) const {
  const QList<OperatingPeriod> list = periods(code, network);
  if (list.isEmpty() || !from.isValid() || !to.isValid())
    return Operating::Unknown;
  bool any = false;
  for (const OperatingPeriod &p : list) {
    if (covers(p, from, to))
      return Operating::Whole;
    any = any || touches(p, from, to);
  }
  return any ? Operating::Part : Operating::None;
}

bool StationDates::mayHaveData(const QString &code, const QDate &day,
                               const QString &network) const {
  return during(code, day, day, network) != Operating::None;
}

OperatingPeriod StationDates::extent(const QString &code,
                                     const QString &network) const {
  const QList<OperatingPeriod> list = periods(code, network);
  OperatingPeriod out;
  if (list.isEmpty())
    return out;
  bool open = false, noStart = false;
  for (const OperatingPeriod &p : list) {
    if (!p.opened.isValid())
      noStart = true;
    else if (!out.opened.isValid() || p.opened < out.opened)
      out.opened = p.opened;
    if (!p.closed.isValid())
      open = true;
    else if (!out.closed.isValid() || p.closed > out.closed)
      out.closed = p.closed;
    if (out.sensor.isEmpty())
      out.sensor = p.sensor;
  }
  if (open)
    out.closed = QDate();
  if (noStart)
    out.opened = QDate();
  return out;
}

namespace {
struct DatesText {
  Q_DECLARE_TR_FUNCTIONS(skg::tdvms::DatesText)
};
} // namespace

QString operatingNote(const QString &code, const QDate &from, const QDate &to,
                      const QString &network) {
  const StationDates &dates = StationDates::shared();
  const Operating op = dates.during(code, from, to, network);
  if (op == Operating::Unknown || op == Operating::Whole)
    return {};
  const QList<OperatingPeriod> list = dates.periods(code, network);
  if (op == Operating::None) {
    // The nearest reason: the first opening after the span, else the last
    // closing before it.
    if (list.first().opened.isValid() && list.first().opened > to)
      return DatesText::tr("not operating in the span: opened %1")
          .arg(list.first().opened.toString(Qt::ISODate));
    QDate closed;
    for (const OperatingPeriod &p : list)
      if (p.closed.isValid() && p.closed < from)
        closed = p.closed;
    const bool laterAgain = std::any_of(
        list.begin(), list.end(), [&](const OperatingPeriod &p) {
          return p.opened.isValid() && p.opened > to;
        });
    if (closed.isValid() && !laterAgain)
      return DatesText::tr("not operating in the span: closed %1")
          .arg(closed.toString(Qt::ISODate));
    return DatesText::tr("not operating in the span");
  }
  QStringList parts;
  for (const OperatingPeriod &p : list) {
    if (p.opened.isValid() && p.opened > from && p.opened <= to)
      parts << DatesText::tr("opened %1, part way into the span")
                   .arg(p.opened.toString(Qt::ISODate));
    if (p.closed.isValid() && p.closed >= from && p.closed < to)
      parts << DatesText::tr("closed %1, before the span ends")
                   .arg(p.closed.toString(Qt::ISODate));
  }
  return parts.join(QStringLiteral("; "));
}

QString operatingRange(const QString &code, const QString &network) {
  const OperatingPeriod e = StationDates::shared().extent(code, network);
  if (e.opened.isValid() && e.closed.isValid())
    return QStringLiteral("%1 – %2").arg(e.opened.toString(Qt::ISODate),
                                         e.closed.toString(Qt::ISODate));
  if (e.opened.isValid())
    return DatesText::tr("since %1").arg(e.opened.toString(Qt::ISODate));
  if (e.closed.isValid())
    return DatesText::tr("until %1").arg(e.closed.toString(Qt::ISODate));
  return {};
}

DatesRefresh refreshStationDates(
    Http &http, bool all, int pauseMs,
    const std::function<void(int, int, const QString &)> &progress,
    const std::function<bool()> &stop) {
  // The services answer only to a visitor of the page: the session is a
  // cookie the first call sets.
  auto visit = [&] {
    const HttpResult r =
        http.get(QUrl(kSite + QStringLiteral("Session/Init")), 60000);
    if (r.connectionError() || r.status >= 400)
      throw std::runtime_error(
          QStringLiteral("AFAD station page: %1").arg(why(r)).toStdString());
  };
  visit();
  const QByteArray search =
      R"({"networks":[],"sensorTypes":[],"stationCode":"","stationStatuses":[],)"
      R"("stationStartTime":null,"stationEndTime":null,"provinces":[],)"
      R"("districts":[],"minLatitude":null,"minLongitude":null,)"
      R"("maxLatitude":null,"maxLongitude":null,"centerLatitude":null,)"
      R"("centerLongitude":null,"radius":null,"circleFilter":false})";
  const HttpResult list = http.postJson(
      QUrl(kSite + QStringLiteral("Station/GetStations")), search, 120000);
  if (!list.ok())
    throw std::runtime_error(
        QStringLiteral("AFAD station list: %1").arg(why(list)).toStdString());
  const QJsonArray listed =
      QJsonDocument::fromJson(list.body).object().value("stations").toArray();
  if (listed.isEmpty())
    throw std::runtime_error(
        "AFAD station list: the answer holds no stations (the page may have "
        "changed)");

  // The stations in use, by the code as the page writes it.
  QHash<QString, QString> ours; // "NET.afadCode" -> our code
  for (const CatalogStation &s : loadStations())
    ours.insert(keyOf(s.network, afadCode(s.code)), s.code);

  const StationDates have = StationDates::load();
  QHash<QString, QList<OperatingPeriod>> out;
  struct Ask {
    int id;
    QString network, code;
  };
  QList<Ask> asks;
  QSet<QString> onPage;
  for (const QJsonValue &v : listed) {
    const QJsonObject o = v.toObject();
    const QString net = o.value("fdsn").toString();
    const QString key = keyOf(net, afadCode(o.value("code").toString()));
    const auto it = ours.constFind(key);
    if (it == ours.constEnd())
      continue;
    onPage.insert(key);
    if (!all && have.known(*it, net)) {
      out[keyOf(net, *it)] = have.periods(*it, net);
      continue;
    }
    asks.append({o.value("id").toInt(), net, *it});
  }

  DatesRefresh result;
  result.notListed = int(ours.size() - onPage.size());
  QSet<QString> learned;
  for (int i = 0; i < asks.size(); ++i) {
    if (stop && stop()) {
      result.stopped = true;
      break;
    }
    const Ask &a = asks[i];
    if (progress)
      progress(i, int(asks.size()), keyOf(a.network, a.code));
    HttpResult r;
    for (int attempt = 0; attempt < 3; ++attempt) {
      r = http.postJson(
          QUrl(kSite + QStringLiteral("Station/GetStationDetailFromId")),
          QByteArray::number(a.id), 90000);
      if (r.ok())
        break;
      if (r.status == 401)
        visit(); // the session ran out
      if (pauseMs > 0)
        QThread::msleep(static_cast<unsigned long>(pauseMs) * 2);
    }
    ++result.asked;
    const QJsonObject d = QJsonDocument::fromJson(r.body).object();
    if (!r.ok() || d.value("id").toInt() != a.id) {
      ++result.failed;
      // Ten in a row: the page is refusing, or has changed.
      if (result.failed >= 10 && learned.isEmpty())
        throw std::runtime_error(
            QStringLiteral("AFAD station detail: %1").arg(why(r)).toStdString());
    } else {
      OperatingPeriod p;
      p.opened = dayOf(d.value("startDate").toString());
      p.closed = dayOf(d.value("stopDate").toString());
      p.sensor = d.value("sensorTypeEng").toString().trimmed();
      if (p.opened.isValid() || p.closed.isValid()) {
        const QString key = keyOf(a.network, a.code);
        if (!learned.contains(key))
          out[key].clear(); // a full refresh replaces what was known
        out[key] << p;
        learned.insert(key);
      }
    }
    if (pauseMs > 0 && i + 1 < asks.size())
      QThread::msleep(static_cast<unsigned long>(pauseMs));
  }
  // What was not asked again, or could not be, stays as it was.
  // The same for a station the page no longer lists.
  for (const CatalogStation &s : loadStations()) {
    const QString key = keyOf(s.network, s.code);
    if (!out.contains(key) && have.known(s.code, s.network))
      out[key] = have.periods(s.code, s.network);
  }
  for (const QString &key : learned) {
    const int dot = key.indexOf('.');
    if (!have.known(key.mid(dot + 1), key.left(dot)))
      ++result.learned;
  }
  if (progress)
    progress(int(asks.size()), int(asks.size()), QString());
  if (!out.isEmpty()) {
    QDir().mkpath(QFileInfo(stationDatesPath()).absolutePath());
    QSaveFile f(stationDatesPath());
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate) ||
        f.write(toCsv(out)) < 0 || !f.commit())
      throw std::runtime_error("could not write " +
                               stationDatesPath().toStdString());
    StationDates::reload();
  }
  return result;
}

} // namespace skg::tdvms
