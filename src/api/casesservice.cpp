#include "api/casesservice.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QEventLoop>
#include <QFileInfo>
#include <QMap>
#include <QMutex>
#include <QMutexLocker>
#include <QRegularExpression>
#include <QSettings>
#include <QThread>
#include <QTimeZone>
#include <QTimer>
#include <QUrl>

#include <algorithm>
#include <cmath>
#include <exception>
#include <iterator>
#include <limits>

#include "analysis/geo.h"
#include "api/backend.h"
#include "api/convert.h"
#include "api/dispatcher.h"
#include "api/jobsservice.h"
#include "core/defaults.h"
#include "jobs/jobmodel.h"
#include "jobs/taskjob.h"
#include "study/runs.h"
#include "study/scancache.h"
#include "study/store.h"
#include "tdvms/catalog.h"
#include "tdvms/stationdates.h"
#include "text/text.h"

namespace skg::api {

using study::Case;
using study::ScanPass;
using study::StationRef;
using study::Study;
using study::WaveIndex;

namespace {

QString s(const char *text) { return QString::fromLatin1(text); }

QDateTime utcOf(double epoch) {
  return QDateTime::fromSecsSinceEpoch(qint64(std::floor(epoch)),
                                       QTimeZone::UTC);
}

QJsonValue jsonDate(const QDate &d) {
  return d.isValid() ? QJsonValue(d.toString(Qt::ISODate)) : QJsonValue();
}

QJsonArray jsonList(const QList<StationRef> &l) {
  QJsonArray out;
  for (const StationRef &st : l)
    out.append(toJson(st));
  return out;
}

QStringList codesOf(const QList<StationRef> &l) {
  QStringList out;
  for (const StationRef &st : l)
    out << st.code;
  return out;
}

// The settings key of a study (its folder), as the pages have kept it.
QString studyHash(const QString &dir) {
  return QString::fromLatin1(
      QCryptographicHash::hash(dir.toUtf8(), QCryptographicHash::Sha1).toHex());
}

QString diskKindName(study::DiskKind k) {
  switch (k) {
  case study::DiskKind::Result:
    return s("result");
  case study::DiskKind::Working:
    return s("working");
  case study::DiskKind::Failed:
    return s("failed");
  case study::DiskKind::Calibration:
    return s("calibration");
  case study::DiskKind::Unpacked:
    return s("unpacked");
  case study::DiskKind::Orphan:
    return s("orphan");
  }
  return {};
}

QJsonObject toJson(const study::DiskItem &d) {
  return {{s("path"), d.path},
          {s("kind"), diskKindName(d.kind)},
          {s("caseName"), d.caseName},
          {s("station"), d.station},
          {s("tool"), d.tool},
          {s("recipeName"), d.recipeName},
          {s("bytes"), double(d.bytes)},
          {s("leftover"), d.leftover},
          {s("live"), d.live}};
}

QJsonObject toJson(const study::CatalogQuery &q) {
  return {{s("serviceUrl"), q.serviceUrl}, {s("from"), jsonTime(q.from)},
          {s("to"), jsonTime(q.to)},       {s("minLat"), q.minLat},
          {s("maxLat"), q.maxLat},         {s("minLon"), q.minLon},
          {s("maxLon"), q.maxLon},         {s("minMagnitude"), q.minMagnitude}};
}

QJsonObject eventJson(const analysis::Event &e, int index) {
  return {{s("index"), index},
          {s("id"), e.id},
          {s("time"), jsonTime(utcOf(e.epoch))},
          {s("lat"), e.lat},
          {s("lon"), e.lon},
          {s("depthKm"), jsonNumber(e.depthKm)},
          {s("magnitude"), jsonNumber(e.mag)},
          {s("place"), e.place}};
}

// An event a client sends ({ time, lat, lon, depthKm?, magnitude?, place?,
// id? }); false when it has no valid time.
bool eventFromJson(const QJsonObject &o, analysis::Event *e) {
  const QDateTime t = timeFromJson(o.value(s("time")));
  if (!t.isValid())
    return false;
  e->epoch = double(t.toUTC().toMSecsSinceEpoch()) / 1000.0;
  e->lat = o.value(s("lat")).toDouble();
  e->lon = o.value(s("lon")).toDouble();
  e->depthKm = o.value(s("depthKm")).toDouble();
  e->mag = o.value(s("magnitude")).toDouble();
  e->place = o.value(s("place")).toString();
  e->id = o.value(s("id")).toString();
  return true;
}

} // namespace

// ---- the scan ----

struct WaveScan::Live {
  QMutex mutex;
  QString dir; // the study the ids are of
  QStringList ids;
};

namespace {

// An index a scan could not save at its end (the file was held open by
// something else for longer than the retries last): kept here so the next
// scan of that study starts from it and saves it, instead of reading it all
// again. Per study folder; any thread.
QMutex &unsavedMutex() {
  static QMutex m;
  return m;
}
QMap<QString, WaveIndex> &unsavedIndexes() {
  static QMap<QString, WaveIndex> map;
  return map;
}

QString sizeText(qint64 bytes) {
  const double gb = double(bytes) / 1073741824.0;
  return gb >= 1.0 ? QCoreApplication::translate("skg::WaveScan", "%1 GB")
                         .arg(gb, 0, 'f', gb >= 100 ? 0 : 1)
                   : QCoreApplication::translate("skg::WaveScan", "%1 MB")
                         .arg(double(bytes) / 1048576.0, 0, 'f', 0);
}

QString durationText(double seconds) {
  if (seconds < 90)
    return QCoreApplication::translate("skg::WaveScan", "%1 s")
        .arg(std::max(1, int(std::lround(seconds))));
  const int minutes = int(std::lround(seconds / 60.0));
  return minutes < 90
             ? QCoreApplication::translate("skg::WaveScan", "%1 min")
                   .arg(minutes)
             : QCoreApplication::translate("skg::WaveScan", "%1 h %2 min")
                   .arg(minutes / 60)
                   .arg(minutes % 60);
}

} // namespace

WaveScan::WaveScan(study::StudyStore *store, JobModel *jobs,
                   QSettings *settings, QObject *parent)
    : QObject(parent), store_(store), jobs_(jobs), settings_(settings),
      live_(std::make_shared<Live>()) {
  if (store_)
    connect(store_, &study::StudyStore::changed, this, &WaveScan::studyChanged);
}

quint64 WaveScan::jobId() const { return job_ ? job_->id() : 0; }

QString WaveScan::rootsKey() const {
  QString key;
  if (!store_ || !store_->isOpen())
    return key;
  const Study &st = store_->study();
  key = st.dir + QLatin1Char('\n');
  for (const study::WaveRoot &r : st.waveRoots)
    key += r.id + QLatin1Char('=') + st.resolved(r.path) + QLatin1Char('\n');
  return key;
}

// The study changed while a scan may be running. The job is told which
// folders are still listed (it drops the others before it saves); and when
// the list itself changed, the scan is stopped and started again on the new
// one, since it works on the list it was started with.
void WaveScan::studyChanged() {
  QStringList ids;
  QString dir;
  if (store_ && store_->isOpen()) {
    dir = store_->study().dir;
    for (const study::WaveRoot &r : store_->study().waveRoots)
      ids << r.id;
  }
  {
    const QMutexLocker lock(&live_->mutex);
    live_->dir = dir;
    live_->ids = ids;
  }
  if (running() && !halting_ && rootsKey() != scannedRoots_) {
    again_ = true;
    job_->cancel();
  }
}

void WaveScan::start(bool forgetEmpty) {
  if (running() || !store_ || !store_->isOpen() || !jobs_)
    return;
  if (store_->study().waveRoots.isEmpty()) {
    status_.clear();
    detail_.clear();
    emit updated();
    return;
  }
  stoppedByUser_ = false;
  again_ = false;
  forgetEmpty_ = forgetEmpty;
  run(ScanPass::Identity);
}

void WaveScan::cancel() {
  if (job_) {
    stoppedByUser_ = true;
    again_ = false;
    job_->cancel();
  }
}

bool WaveScan::stopAndWait(int timeoutMs) {
  if (!running())
    return true;
  halting_ = true;
  again_ = false;
  job_->cancel();
  QEventLoop loop;
  const QMetaObject::Connection c =
      connect(this, &WaveScan::updated, &loop, [this, &loop] {
        if (!running())
          loop.quit();
      });
  QTimer::singleShot(timeoutMs, &loop, &QEventLoop::quit);
  if (running())
    loop.exec();
  disconnect(c);
  halting_ = false;
  return !running();
}

QStringList WaveScan::unavailable() const {
  if (!store_ || !store_->isOpen())
    return {};
  const Study &st = store_->study();
  return study::unavailableWaveRoots(st, *WaveIndex::shared(st.dir));
}

int WaveScan::workers(const QSettings *settings) {
  const int set =
      settings ? settings->value(QLatin1String(study::kScanWorkersSetting), 0)
                     .toInt()
               : 0;
  return set > 0 ? std::min(set, 64) : study::defaultScanWorkers();
}

void WaveScan::run(ScanPass pass) {
  const Study study = store_->study();
  const bool identity = pass == ScanPass::Identity;
  const int workers = WaveScan::workers(settings_);
  const QString cacheDir = study::ScanCache::sharedDir();
  scannedRoots_ = rootsKey();
  {
    const QMutexLocker lock(&live_->mutex);
    live_->dir = study.dir;
    live_->ids.clear();
    for (const study::WaveRoot &r : study.waveRoots)
      live_->ids << r.id;
  }
  const std::shared_ptr<Live> live = live_;
  const bool forgetEmpty = forgetEmpty_;
  // The stations cases are waiting for are read first.
  QStringList first;
  for (const study::Case &c : study.cases)
    for (const study::StationRef &st : c.stations)
      if (!first.contains(st.code))
        first << st.code;
  auto *job = new TaskJob(
      identity
          ? QCoreApplication::translate("skg::WaveScan",
                                        "Waveforms: which stations")
          : QCoreApplication::translate("skg::WaveScan", "Waveforms: coverage"),
      QStringLiteral("waveforms"),
      identity ? QCoreApplication::translate(
                     "skg::WaveScan",
                     "the names and the first record of every file in the "
                     "waveform folders")
               : QCoreApplication::translate(
                     "skg::WaveScan",
                     "every record header in the waveform folders, %n file(s) "
                     "at a time",
                     nullptr, workers),
      [study, pass, workers, cacheDir, first, live,
       forgetEmpty](TaskContext &t) -> int {
        const bool identity = pass == ScanPass::Identity;
        // What an earlier scan read but could not save comes first.
        WaveIndex index;
        bool carried = false;
        {
          const QMutexLocker lock(&unsavedMutex());
          const auto it = unsavedIndexes().constFind(study.dir);
          if (it != unsavedIndexes().constEnd()) {
            index = *it;
            carried = true;
          }
        }
        if (!carried)
          index = WaveIndex::load(study.dir);
        // Folders the study no longer lists leave the index: at the start,
        // and before every save, since the list can change while this runs
        // (the scan is then stopped and started again, but what it saves on
        // the way out must not bring a removed folder back).
        const auto dropUnlisted = [&index, &live, &study] {
          QStringList listed;
          bool sameStudy = false;
          {
            const QMutexLocker lock(&live->mutex);
            // Another study may have been opened meanwhile: its list says
            // nothing about this one's folders.
            sameStudy = live->dir == study.dir;
            listed = live->ids;
          }
          for (auto it = index.roots.begin(); it != index.roots.end();)
            it = study.waveRootPath(it.key()).isEmpty() ||
                         (sameStudy && !listed.contains(it.key()))
                     ? index.roots.erase(it)
                     : std::next(it);
        };
        dropUnlisted();
        QList<study::ScanFolder> folders;
        for (const study::WaveRoot &root : study.waveRoots) {
          folders << study::ScanFolder{root.id, study.resolved(root.path)};
          t.log(QStringLiteral("%1: %2").arg(root.id, folders.last().path));
        }
        study::ScanCache cache(cacheDir);
        study::ScanOptions options;
        options.workers = workers;
        options.firstStations = first;
        options.cache = cacheDir.isEmpty() ? nullptr : &cache;
        options.forgetEmptyFolders = forgetEmpty;
        QElapsedTimer clock;
        clock.start();
        // The speed over the last few seconds, for the time left.
        QList<QPair<qint64, qint64>> samples; // ms, bytes
        study::ScanHooks hooks;
        hooks.shouldStop = [&t] { return t.cancelled(); };
        // A save on the way that fails (the file is open elsewhere for a
        // moment) is said once and made up for by the next one: the index
        // in memory has everything.
        bool saveWarned = false;
        hooks.checkpoint = [&] {
          dropUnlisted();
          QString why;
          if (!index.save(study.dir, &why, 2) && !saveWarned) {
            saveWarned = true;
            t.log(QStringLiteral("  note: the index could not be saved just "
                                 "now (%1); it is saved again as the scan "
                                 "goes on")
                      .arg(why));
          }
        };
        if (identity) {
          hooks.progress = [&t](int done, int total, const QString &) {
            t.progress(
                total > 0 ? double(done) / total : 0.0,
                QCoreApplication::translate("skg::WaveScan", "%1 of %2 files")
                    .arg(done)
                    .arg(total));
          };
        } else {
          hooks.bytes = [&](qint64 done, qint64 total, int filesDone,
                            int filesTotal) {
            const qint64 now = clock.elapsed();
            samples.append({now, done});
            while (samples.size() > 2 && now - samples.first().first > 8000)
              samples.removeFirst();
            const double seconds = double(now - samples.first().first) / 1000.0;
            const double rate =
                seconds > 0.5 ? double(done - samples.first().second) / seconds
                              : 0.0;
            QString text =
                QCoreApplication::translate("skg::WaveScan", "%1 of %2")
                    .arg(sizeText(done), sizeText(total));
            if (rate > 0) {
              text += QStringLiteral(" · ") +
                      QCoreApplication::translate("skg::WaveScan", "%1/s")
                          .arg(sizeText(qint64(rate)));
              if (total > done)
                text += QStringLiteral(" · ") +
                        QCoreApplication::translate("skg::WaveScan",
                                                    "about %1 left")
                            .arg(durationText(double(total - done) / rate));
            }
            text +=
                QStringLiteral(" · ") +
                QCoreApplication::translate("skg::WaveScan", "%1 of %2 files")
                    .arg(filesDone)
                    .arg(filesTotal);
            t.progress(total > 0 ? double(done) / double(total) : 0.0, text);
          };
        }
        const study::ScanStats st =
            study::scanRoots(index, folders, pass, hooks, options);
        const double seconds = double(clock.elapsed()) / 1000.0;
        t.log(QStringLiteral("  %1 files, %2 read now, %3 from the scan "
                             "cache, %4 not miniSEED, %5 gone")
                  .arg(st.listed)
                  .arg(st.read)
                  .arg(st.cached)
                  .arg(st.skipped)
                  .arg(st.dropped));
        if (st.unfiled > 0)
          t.log(QStringLiteral("  note: %1 result(s) could not be written to "
                               "the scan cache in %2; the scan itself is "
                               "complete")
                    .arg(st.unfiled)
                    .arg(cacheDir));
        if (!identity && st.read > 0 && seconds > 0)
          t.log(QStringLiteral("  %1 MB in %2 s with %3 worker(s): %4 MB/s")
                    .arg(double(st.bytes) / 1048576.0, 0, 'f', 0)
                    .arg(seconds, 0, 'f', 1)
                    .arg(workers)
                    .arg(double(st.bytes) / 1048576.0 / seconds, 0, 'f', 0));
        for (const QString &path : st.missing)
          t.log(QStringLiteral("  error: the folder %1 does not exist")
                    .arg(path));
        for (const QString &path : st.unavailable)
          t.log(QStringLiteral("  note: %1 is there but lists nothing now (a "
                               "drive that is not connected looks like "
                               "this); what the study knew of it is kept")
                    .arg(path));
        dropUnlisted();
        QString error;
        if (!index.save(study.dir, &error, 12)) {
          // Not lost: the next scan starts from what this one read.
          {
            const QMutexLocker lock(&unsavedMutex());
            unsavedIndexes().insert(study.dir, index);
          }
          t.log(QStringLiteral("error: the index could not be saved (%1). "
                               "What was read is kept in memory and saved "
                               "by the next scan.")
                    .arg(error));
          return 1;
        }
        {
          const QMutexLocker lock(&unsavedMutex());
          unsavedIndexes().remove(study.dir);
        }
        return !st.missing.isEmpty() || st.stopped ? 1 : 0;
      });
  Job *added = jobs_->add(job);
  job_ = added;
  status_ = identity ? QCoreApplication::translate("skg::WaveScan",
                                                   "Looking for stations…")
                     : QCoreApplication::translate("skg::WaveScan",
                                                   "Reading coverage…");
  detail_ = status_;
  emit updated();
  connect(added, &Job::progressChanged, this, [this, added, identity] {
    const ProgressState p = added->progress();
    // The short form names how far it is; the long one is the job's own line.
    const QString percent =
        QCoreApplication::translate("skg::WaveScan", "%1%")
            .arg(int(std::floor(std::clamp(p.fraction, 0.0, 1.0) * 100)));
    const QString left = p.text.section(QStringLiteral(" · "), 2, 2);
    status_ = identity ? QCoreApplication::translate("skg::WaveScan",
                                                     "Looking for stations: %1")
                             .arg(p.text)
              : left.isEmpty()
                  ? QCoreApplication::translate("skg::WaveScan",
                                                "Reading coverage: %1")
                        .arg(percent)
                  : QCoreApplication::translate("skg::WaveScan",
                                                "Reading coverage: %1, %2")
                        .arg(percent, left);
    detail_ = (identity ? QCoreApplication::translate(
                              "skg::WaveScan", "Looking for stations: %1")
                        : QCoreApplication::translate("skg::WaveScan",
                                                      "Reading coverage: %1"))
                  .arg(p.text);
    // The progress arrives several times a second; the pages that follow
    // the scan redraw their tables, so they are told once a second.
    if (!sinceUpdate_.isValid() || sinceUpdate_.elapsed() >= 1000) {
      sinceUpdate_.start();
      emit updated();
    }
  });
  connect(added, &Job::stateChanged, this, [this, added, pass] {
    const Job::State st = added->state();
    if (st == Job::State::Running || st == Job::State::Queued)
      return;
    job_.clear();
    if (again_ && !halting_) {
      // The study's folders changed under the scan: once more, on the list
      // as it is now.
      again_ = false;
      status_.clear();
      detail_.clear();
      start(forgetEmpty_);
      if (!running())
        emit updated();
      return;
    }
    if (halting_) {
      // stopAndWait(): whoever asked goes on from here.
      status_.clear();
      detail_.clear();
      emit updated();
      return;
    }
    if (st == Job::State::Done && pass == ScanPass::Identity) {
      // The stations are usable before the coverage is read: starting the
      // second job says so (it emits `updated` with a scan running again).
      run(ScanPass::Coverage);
      return;
    }
    const QStringList away = unavailable();
    status_ =
        st == Job::State::Done
            ? away.isEmpty()
                  ? QString()
                  : QCoreApplication::translate(
                        "skg::WaveScan",
                        "Not available now (a drive that is not connected?), "
                        "what was known of it is kept: %1")
                        .arg(away.join(QStringLiteral(", ")))
        : st == Job::State::Cancelled
            ? QCoreApplication::translate(
                  "skg::WaveScan",
                  "The scan was stopped; what it had read is kept.")
            : QCoreApplication::translate(
                  "skg::WaveScan",
                  "The scan ended with errors; see the Jobs panel.");
    detail_ = status_;
    emit updated();
  });
}

// ---- the plain values ----

QJsonObject CasesRow::toJson() const {
  return {{s("id"), id},
          {s("stations"), stations},
          {s("withData"), withData},
          {s("runsDone"), runsDone},
          {s("runsTotal"), runsTotal}};
}

QJsonObject CasesCandidate::toJson() const {
  return {{s("station"), api::toJson(station)},
          {s("ticked"), ticked},
          {s("coverage"), coverage < 0 ? QJsonValue() : QJsonValue(coverage)},
          {s("waveforms"), waveforms},
          {s("hasData"), hasData},
          {s("dataInSpan"), dataInSpan},
          {s("threeComponents"), threeComponents},
          {s("channels"), jsonStrings(channels)}};
}

QJsonObject CasesDetail::toJson() const {
  QJsonArray list;
  for (const CasesCandidate &c : candidates)
    list.append(c.toJson());
  return {{s("caseId"), caseId},
          {s("candidates"), list},
          {s("withoutData"), withoutData},
          {s("outsideSpan"), outsideSpan},
          {s("lacking"), lacking}};
}

QJsonObject CasesPlan::toJson() const {
  QJsonArray list, add;
  for (const CasesPlanItem &i : items)
    list.append(QJsonObject{{s("event"), i.event},
                            {s("case"), api::toJson(i.c)},
                            {s("existingId"), i.existingId},
                            {s("unknown"), jsonStrings(i.unknown)},
                            {s("notes"), jsonStrings(i.notes)}});
  for (const Case &c : toAdd)
    add.append(api::toJson(c));
  return {{s("items"), list},
          {s("toAdd"), add},
          {s("already"), already},
          {s("warnings"), jsonStrings(warnings)}};
}

QJsonObject CasesReferencePlan::toJson() const {
  return {{s("case"), api::toJson(c)},
          {s("candidates"), jsonList(candidates)},
          {s("ticked"), jsonStrings(ticked)},
          {s("notes"), jsonStrings(notes)}};
}

QJsonObject CasesCatalogFacts::toJson() const {
  return {{s("ok"), ok},
          {s("events"), events},
          {s("first"), jsonDate(first)},
          {s("last"), jsonDate(last)},
          {s("floor"), floor},
          {s("sparse"), sparse}};
}

CasesPickContext CasesPickContext::of(const Study &st) {
  CasesPickContext ctx;
  try {
    ctx.stations = st.stations();
  } catch (const std::exception &) {
    ctx.stations.clear(); // the case can still be added, without stations
  }
  ctx.haveData = CasesService::stationsWithWaveforms(st);
  const auto index = WaveIndex::shared(st.dir);
  ctx.estimated = index->pendingCoverage() > 0;
  const QDateTime any0(QDate(1970, 1, 1), QTime(0, 0), QTimeZone::UTC);
  for (const analysis::Station &station : ctx.stations)
    if (ctx.haveData.contains(station.code)) {
      ctx.haveStations.push_back(station);
      const study::SpanData d =
          study::spanData(*index, station.code, any0, any0.addDays(1));
      ctx.haveRange.insert(station.code, {d.first, d.last});
    }
  return ctx;
}

// ---- the rules ----

int CasesService::staleRuns(const Study &before, const Study &after,
                            const QString &caseId) {
  const Case *c0 = before.findCase(caseId);
  const Case *c1 = after.findCase(caseId);
  if (!c0 || !c1)
    return 0;
  QStringList rows = codesOf(c0->stations);
  if (rows.isEmpty())
    rows << QString();
  int n = 0;
  for (const study::Recipe &r : before.recipes)
    for (const QString &station : std::as_const(rows)) {
      if (study::cellOf(before, *c0, station, r).state !=
          study::CellState::Done)
        continue;
      // A station that is unticked keeps its results on disk; it is the
      // runs that stay in the table and stop being current that count.
      bool kept = station.isEmpty();
      for (const StationRef &st : c1->stations)
        kept = kept || st.code == station;
      if (kept &&
          study::cellOf(after, *c1, station, r).state != study::CellState::Done)
        ++n;
    }
  return n;
}

bool CasesService::operatingIn(const StationRef &st, const QDateTime &from,
                               const QDateTime &to) {
  return tdvms::StationDates::shared().during(st.code, from.toUTC().date(),
                                              to.toUTC().addSecs(-1).date()) !=
         tdvms::Operating::None;
}

bool CasesService::hasWaveformsOf(const Study &st, const StationRef &station) {
  return study::hasWaveforms(st, station);
}

bool CasesService::hasWaveformsIn(const Study &st, const StationRef &station,
                                  const QDateTime &from, const QDateTime &to) {
  if (!study::hasWaveforms(st, station))
    return false;
  return !study::chooseWaveFiles(st, *WaveIndex::shared(st.dir), station, from,
                                 to)
              .files.isEmpty();
}

QString CasesService::waveformNote(const Study &st, const StationRef &station,
                                   const QDateTime &from, const QDateTime &to) {
  const int total = std::max(1, study::spanCalendarDays(from, to));
  if (!station.dataDir.isEmpty()) {
    const QString dir = st.resolved(station.dataDir);
    return QDir(dir).exists()
               ? QCoreApplication::translate("skg::AddFromCatalogDialog",
                                             "own folder: %1")
                     .arg(dir)
               : QCoreApplication::translate("skg::AddFromCatalogDialog",
                                             "⚠ folder not found: %1")
                     .arg(dir);
  }
  const auto index = WaveIndex::shared(st.dir);
  if (index->hasStation(station.code)) {
    bool approx = false, atLeast = false;
    const int days =
        index->daysCovered(station.code, from, to, &approx, &atLeast);
    const study::SpanData span =
        study::spanData(*index, station.code, from, to);
    // The station has data, but none of it in the span: not the same as a
    // station nothing is known of, and not one to run a case on.
    if (days == 0 && !atLeast && span.first.isValid() &&
        !hasWaveformsIn(st, station, from, to))
      return QCoreApplication::translate(
                 "skg::AddFromCatalogDialog",
                 "⚠ data, but none in the span (it has %1 to %2)")
          .arg(span.first.toString(Qt::ISODate),
               span.last.toString(Qt::ISODate));
    // Exact once the scan has read the station's files; "about" while some
    // of the days are estimated from the periods in the file names; "at
    // least" when some file's name says nothing about its period.
    if (approx && !atLeast)
      return QCoreApplication::translate(
                 "skg::AddFromCatalogDialog",
                 "about %1 of %2 days in span — exact scan running")
          .arg(days)
          .arg(total);
    return approx ? QCoreApplication::translate(
                        "skg::AddFromCatalogDialog",
                        "found: at least %1 of %2 days in span "
                        "(coverage not read yet)")
                        .arg(days)
                        .arg(total)
                  : QCoreApplication::translate("skg::AddFromCatalogDialog",
                                                "found: %1 of %2 days in span")
                        .arg(days)
                        .arg(total);
  }
  if (study::hasWaveforms(st, station))
    return QCoreApplication::translate("skg::AddFromCatalogDialog",
                                       "folder found, not scanned yet");
  // Nothing of it here. AFAD's dates can still say that nothing can be
  // had: the station opened after the span, or closed before it.
  const QString dates = tdvms::operatingNote(station.code, from.toUTC().date(),
                                             to.toUTC().addSecs(-1).date());
  const QString none =
      QCoreApplication::translate("skg::AddFromCatalogDialog", "not found");
  if (dates.isEmpty())
    return none;
  return (operatingIn(station, from, to) ? none + QStringLiteral(" — ")
                                         : QStringLiteral("⚠ ")) +
         dates;
}

QString CasesService::waveformCell(const Study &st, const StationRef &station,
                                   const QDateTime &from, const QDateTime &to) {
  QString text = waveformNote(st, station, from, to);
  // Little of the span: usable, and marked.
  if (station.dataDir.isEmpty() &&
      study::spanData(*WaveIndex::shared(st.dir), station.code, from, to)
          .thin())
    text += QStringLiteral("  ") +
            QCoreApplication::translate("skg::AddFromCatalogDialog",
                                        "⚠ little of the span");
  // One component, or two: Features cannot run on it (said here, where the
  // station is ticked, not when a run stops).
  QStringList channels;
  if (station.dataDir.isEmpty() &&
      !WaveIndex::shared(st.dir)->hasThreeComponents(station.code, &channels))
    text += QStringLiteral("  ") +
            QCoreApplication::translate("skg::AddFromCatalogDialog",
                                        "⚠ only %1: no features without E, "
                                        "N and Z")
                .arg(channels.join(QStringLiteral(", ")));
  return text;
}

QStringList CasesService::stationsWithWaveforms(const Study &st) {
  QStringList codes;
  for (const study::WaveStation &w : WaveIndex::shared(st.dir)->stations())
    if (!w.code.isEmpty() && !codes.contains(w.code))
      codes << w.code;
  codes.sort();
  return codes;
}

QStringList CasesService::stationsToStartWith(const Study &st,
                                              const QList<StationRef> &near,
                                              const QDateTime &from,
                                              const QDateTime &to, int n) {
  QStringList keep;
  for (const StationRef &station : near)
    if (keep.size() < n && hasWaveformsIn(st, station, from, to))
      keep << station.code;
  if (keep.isEmpty())
    for (const StationRef &station : near)
      if (keep.size() < n && !hasWaveformsOf(st, station) &&
          operatingIn(station, from, to))
        keep << station.code;
  return keep;
}

QList<CasesRow> CasesService::rowsOf(const Study &st) {
  QList<CasesRow> out;
  for (const Case &c : st.cases) {
    CasesRow row;
    row.id = c.id;
    row.stations = int(c.stations.size());
    for (const StationRef &station : c.stations)
      row.withData +=
          hasWaveformsIn(st, station, c.spanStart(), c.time) ? 1 : 0;
    // The runs as the Runs page counts them: a row per station (one row
    // for a case without stations), a cell per recipe that applies.
    QStringList rowStations = codesOf(c.stations);
    if (rowStations.isEmpty())
      rowStations << QString();
    for (const study::Recipe &r : st.recipes)
      for (const QString &station : std::as_const(rowStations)) {
        const study::CellState state = study::cellOf(st, c, station, r).state;
        if (state == study::CellState::NotApplicable)
          continue;
        ++row.runsTotal;
        row.runsDone += state == study::CellState::Done ? 1 : 0;
      }
    out << row;
  }
  return out;
}

QList<StationRef>
CasesService::candidatesOf(const Case &c,
                           const std::vector<analysis::Station> &stations) {
  QList<StationRef> out = c.stations;
  const QStringList ticked = codesOf(c.stations);
  for (const StationRef &o : study::nearestStations(stations, c.lat, c.lon,
                                                    defaults::kStationRadiusKm))
    if (!ticked.contains(o.code))
      out << o;
  return out;
}

std::optional<CasesDetail>
CasesService::detailOf(const Study &st,
                       const std::vector<analysis::Station> &stations,
                       const QString &caseId, CasesStationOrder order) {
  const Case *c = st.findCase(caseId);
  if (!c)
    return std::nullopt;
  CasesDetail d;
  d.caseId = c->id;
  // Candidates: the case's own stations first, then the nearest.
  QList<StationRef> list = candidatesOf(*c, stations);
  const QStringList ticked = codesOf(c->stations);
  const QDateTime from = c->spanStart(), to = c->time;
  // How much of the span each has, for the bar and for ordering by it.
  const auto index = WaveIndex::shared(st.dir);
  QHash<QString, double> share;
  for (const StationRef &station : std::as_const(list)) {
    double f = -1.0; // nothing to draw: an own folder, or nothing known
    if (station.dataDir.isEmpty() && index->hasStation(station.code)) {
      const study::SpanData sd =
          study::spanData(*index, station.code, from, to);
      f = sd.spanDays > 0 ? double(sd.days) / double(sd.spanDays) : 0.0;
    }
    share.insert(station.code, f);
  }
  if (order == CasesStationOrder::Distance)
    std::stable_sort(list.begin(), list.end(),
                     [](const StationRef &a, const StationRef &b) {
                       return a.distanceKm < b.distanceKm;
                     });
  else if (order == CasesStationOrder::Coverage)
    std::stable_sort(list.begin(), list.end(),
                     [&share](const StationRef &a, const StationRef &b) {
                       return share.value(a.code) > share.value(b.code);
                     });
  for (const StationRef &station : std::as_const(list)) {
    CasesCandidate cand;
    cand.station = station;
    cand.ticked = ticked.contains(station.code);
    cand.coverage = share.value(station.code, -1.0);
    cand.waveforms = waveformCell(st, station, from, to);
    cand.hasData = hasWaveformsOf(st, station);
    cand.dataInSpan = cand.hasData && hasWaveformsIn(st, station, from, to);
    cand.threeComponents =
        !station.dataDir.isEmpty() ||
        index->hasThreeComponents(station.code, &cand.channels);
    d.candidates << cand;
  }
  for (const StationRef &station : c->stations) {
    const bool any = hasWaveformsOf(st, station);
    const bool inSpan = any && hasWaveformsIn(st, station, from, to);
    if (!any)
      ++d.withoutData;
    else if (!inSpan)
      ++d.outsideSpan;
    d.lacking = d.lacking || !inSpan;
  }
  return d;
}

QString CasesService::existingCase(const Study &st, const analysis::Event &e) {
  for (const Case &c : st.cases)
    if (!c.reference &&
        std::abs(double(c.time.toSecsSinceEpoch()) - e.epoch) < 2.0 &&
        std::abs(c.lat - e.lat) < 1e-3 && std::abs(c.lon - e.lon) < 1e-3)
      return c.id;
  return {};
}

namespace {

// Whether a station the study has waveforms of, within `km`, covers the
// span before the event.
bool coveredByMine(const Study &st, const CasesPickContext &ctx,
                   const analysis::Event &e, double km, int spanDays) {
  const QDateTime t1 = utcOf(e.epoch);
  const QDateTime t0 = t1.addDays(-spanDays);
  for (const analysis::StationDistance &hit :
       analysis::stationsWithin(ctx.haveStations, e.lat, e.lon, km)) {
    // The station's data from first to last day, before the closer look.
    const auto range = ctx.haveRange.value(hit.station.code);
    if (range.first.isValid() &&
        (range.second < t0.date() || range.first > t1.date()))
      continue;
    StationRef ref;
    ref.code = hit.station.code;
    ref.lat = hit.station.lat;
    ref.lon = hit.station.lon;
    if (CasesService::hasWaveformsIn(st, ref, t0, t1))
      return true;
  }
  return false;
}

// Stations of the list within the radius (the station distance, or the
// filter's distance when that is larger), nearest first, all of them.
QList<StationRef> stationsNear(const CasesPickContext &ctx,
                               const analysis::Event &e,
                               const CasesPlanOptions &o,
                               double *radiusOut = nullptr) {
  double radius = o.stationKm;
  if (!o.filterStations.empty())
    radius = std::max(radius, o.nearKm);
  if (radiusOut)
    *radiusOut = radius;
  return study::nearestStations(ctx.stations, e.lat, e.lon, radius,
                                std::numeric_limits<int>::max());
}

} // namespace

CasesSearch CasesService::search(const Study &st, const CasesPickContext &ctx,
                                 const std::vector<analysis::Event> &events,
                                 const CasesFilter &f, bool given) {
  CasesSearch out;
  out.nearestCode.resize(events.size());
  out.nearestKm.assign(events.size(), 0.0);
  const QString needle = text::fold(f.place.trimmed());
  const double from =
      f.from.isValid() ? double(QDateTime(f.from, QTime(0, 0), QTimeZone::UTC)
                                    .toSecsSinceEpoch())
                       : -std::numeric_limits<double>::infinity();
  const double to =
      f.to.isValid()
          ? double(QDateTime(f.to.addDays(1), QTime(0, 0), QTimeZone::UTC)
                       .toSecsSinceEpoch())
          : std::numeric_limits<double>::infinity();
  // Resolve the typed station codes; unknown ones are named, not ignored.
  if (!given)
    for (const QString &code : f.nearStations) {
      const QString key = text::fold(code);
      const auto it = std::find_if(ctx.stations.begin(), ctx.stations.end(),
                                   [&key](const analysis::Station &x) {
                                     return text::fold(x.code) == key;
                                   });
      if (it == ctx.stations.end())
        out.unknown << code;
      else if (std::none_of(out.filterStations.begin(),
                            out.filterStations.end(),
                            [&it](const analysis::Station &x) {
                              return x.code == it->code;
                            }))
        out.filterStations.push_back(*it);
    }
  out.byStation = !out.filterStations.empty();
  const bool typedOnlyUnknown = !out.unknown.isEmpty() && !out.byStation;
  for (int i = 0; i < int(events.size()); ++i) {
    const analysis::Event &e = events[static_cast<size_t>(i)];
    if (given) {
      out.passing.push_back(i);
      continue;
    }
    if (e.mag + 1e-9 < f.minMagnitude)
      continue;
    if (e.epoch < from || e.epoch >= to)
      continue;
    if (f.maxDepthKm > 0 && e.depthKm > f.maxDepthKm)
      continue;
    if (!needle.isEmpty() && !text::fold(e.place).contains(needle))
      continue;
    if (typedOnlyUnknown)
      continue; // a filter was asked for and matches no station
    if (out.byStation) {
      const auto hits =
          analysis::stationsWithin(out.filterStations, e.lat, e.lon, f.nearKm);
      if (hits.empty())
        continue;
      const auto best = std::min_element(
          hits.begin(), hits.end(),
          [](const analysis::StationDistance &a,
             const analysis::StationDistance &b) { return a.km < b.km; });
      out.nearestCode[static_cast<size_t>(i)] = best->station.code;
      out.nearestKm[static_cast<size_t>(i)] = best->km;
    }
    if (f.covered && !coveredByMine(st, ctx, e, f.stationKm, f.spanDays))
      continue;
    out.passing.push_back(i);
  }
  // In the order asked for; ties by magnitude, then the newer first.
  const int column = f.sortColumn;
  const bool descending = f.descending;
  const std::vector<double> &nearestKm = out.nearestKm;
  std::sort(out.passing.begin(), out.passing.end(),
            [&events, column, descending, &nearestKm](int a, int b) {
              const analysis::Event &x = events[static_cast<size_t>(a)];
              const analysis::Event &y = events[static_cast<size_t>(b)];
              int order = 0;
              const auto cmp = [](double p, double q) {
                return p < q ? -1 : p > q ? 1 : 0;
              };
              switch (column) {
              case 0:
                order = cmp(x.epoch, y.epoch);
                break;
              case 2:
                order = cmp(x.depthKm, y.depthKm);
                break;
              case 3:
                order = cmp(nearestKm[static_cast<size_t>(a)],
                            nearestKm[static_cast<size_t>(b)]);
                break;
              case 4:
                order =
                    QString::compare(text::fold(x.place), text::fold(y.place));
                break;
              default:
                order = cmp(x.mag, y.mag);
              }
              if (order != 0)
                return descending ? order > 0 : order < 0;
              return x.mag != y.mag ? x.mag > y.mag : x.epoch > y.epoch;
            });
  return out;
}

CasesEventStations CasesService::eventStations(const Study &st,
                                               const CasesPickContext &ctx,
                                               const analysis::Event &e,
                                               const CasesPlanOptions &o,
                                               const QStringList &keepTicked) {
  CasesEventStations out;
  // Stations stay ticked from the previous choice; the ones the events were
  // filtered by start ticked, since they are why this event is listed.
  QStringList keep = keepTicked;
  for (const analysis::Station &x : o.filterStations)
    keep << x.code;
  const QList<StationRef> all = stationsNear(ctx, e, o, &out.radiusKm);
  out.within = int(all.size());
  out.near = all.mid(0, study::kStationCandidates);
  // Ticked stations beyond the cut stay offered.
  for (const StationRef &x : all.mid(study::kStationCandidates))
    if (keep.contains(x.code))
      out.near << x;
  const QDateTime t1 = utcOf(e.epoch);
  const QDateTime t0 = t1.addDays(-o.spanDays);
  // Nothing chosen yet: the rule decides.
  if (keep.isEmpty())
    keep = stationsToStartWith(st, out.near, t0, t1, o.nearestN);
  out.ticked = keep;
  return out;
}

CasesPlan CasesService::plan(const Study &st, const CasesPickContext &ctx,
                             const std::vector<analysis::Event> &events,
                             const QList<CasesPick> &picks,
                             const CasesPlanOptions &o) {
  CasesPlan out;
  for (const CasesPick &pick : picks) {
    if (pick.event < 0 || pick.event >= int(events.size()))
      continue;
    CasesPlanItem item;
    item.event = pick.event;
    const analysis::Event &e = events[static_cast<size_t>(pick.event)];
    item.c = study::caseFromEvent(e);
    item.c.spanDays = o.spanDays;
    item.existingId = existingCase(st, e);
    if (!pick.name.trimmed().isEmpty())
      item.c.name = pick.name.trimmed();
    const QDateTime t1 = utcOf(e.epoch);
    const QDateTime t0 = t1.addDays(-o.spanDays);
    if (pick.stations) {
      // Codes given: any station of the list, however far.
      const QList<StationRef> all = study::nearestStations(
          ctx.stations, e.lat, e.lon, 1e9, std::numeric_limits<int>::max());
      for (const QString &code : *pick.stations) {
        const QString key = text::fold(code);
        bool found = false;
        for (const StationRef &x : all)
          if (text::fold(x.code) == key) {
            if (std::none_of(
                    item.c.stations.begin(), item.c.stations.end(),
                    [&x](const StationRef &y) { return y.code == x.code; }))
              item.c.stations << x;
            found = true;
            break;
          }
        if (!found)
          item.unknown << code;
      }
    } else {
      const QList<StationRef> all =
          stationsNear(ctx, e, o).mid(0, study::kStationCandidates);
      QStringList keep;
      for (const analysis::Station &x : o.filterStations)
        keep << x.code;
      if (keep.isEmpty())
        keep = stationsToStartWith(st, all, t0, t1, o.nearestN);
      for (const StationRef &x : all)
        if (keep.contains(x.code))
          item.c.stations << x;
    }
    // What its row says.
    if (!item.existingId.isEmpty()) {
      const Case *old = st.findCase(item.existingId);
      const QString name = old ? old->name : item.existingId;
      item.notes << (o.duplicates == CasesDuplicates::Skip
                         ? QCoreApplication::translate(
                               "skg::AddFromCatalogDialog",
                               "⚠ already a case (%1): left out")
                               .arg(name)
                     : o.duplicates == CasesDuplicates::Replace
                         ? QCoreApplication::translate(
                               "skg::AddFromCatalogDialog",
                               "⚠ already a case (%1): replaced")
                               .arg(name)
                         : QCoreApplication::translate(
                               "skg::AddFromCatalogDialog",
                               "⚠ already a case (%1): added again")
                               .arg(name));
    }
    if (!item.unknown.isEmpty())
      item.notes << QCoreApplication::translate("skg::AddFromCatalogDialog",
                                                "⚠ not in the station list: %1")
                        .arg(item.unknown.join(QStringLiteral(", ")));
    if (item.c.stations.isEmpty()) {
      item.notes << QCoreApplication::translate(
          "skg::AddFromCatalogDialog", "⚠ no station: Indicators only");
    } else {
      int lacking = 0;
      for (const StationRef &x : item.c.stations)
        lacking +=
            hasWaveformsIn(st, x, item.c.spanStart(), item.c.time) ? 0 : 1;
      if (lacking > 0)
        item.notes << QCoreApplication::translate(
            "skg::AddFromCatalogDialog",
            "%n station(s) without waveforms in the span yet", nullptr,
            lacking);
    }
    out.already += item.existingId.isEmpty() ? 0 : 1;
    // What is added, after the duplicates rule.
    Case c = item.c;
    bool take = true;
    if (!item.existingId.isEmpty()) {
      if (o.duplicates == CasesDuplicates::Skip)
        take = false;
      else if (o.duplicates == CasesDuplicates::Replace)
        c.id = item.existingId;
    }
    if (take)
      out.toAdd << c;
    out.items << item;
  }
  // The span, and the longest window an Indicators recipe adds before it,
  // against what the catalog covers.
  double months = 0;
  for (const study::Recipe &r : st.recipes)
    if (r.tool == QLatin1String("indicators"))
      months = std::max(
          months, r.settings.value(QStringLiteral("window_months")).toDouble());
  // Of a handed-over list the catalog's extent is not known: no warning.
  double first = -std::numeric_limits<double>::infinity();
  if (!events.empty() && !o.given)
    first = std::min_element(
                events.begin(), events.end(),
                [](const analysis::Event &a, const analysis::Event &b) {
                  return a.epoch < b.epoch;
                })
                ->epoch;
  const auto spanStartOf = [&o, months](const analysis::Event &e) {
    return e.epoch - (o.spanDays + months * 30.44) * 86400.0;
  };
  if (out.items.size() == 1) {
    const CasesPlanItem &item = out.items.first();
    const analysis::Event &e = events[static_cast<size_t>(item.event)];
    if (!item.existingId.isEmpty()) {
      const Case *old = st.findCase(item.existingId);
      out.warnings << QCoreApplication::translate(
                          "skg::AddFromCatalogDialog",
                          "⚠ This earthquake is already a case: %1.")
                          .arg(old ? old->name : item.existingId);
    }
    if (item.c.stations.isEmpty())
      out.warnings << QCoreApplication::translate(
          "skg::AddFromCatalogDialog",
          "⚠ No station is ticked: only the Indicators recipes will "
          "run for this case.");
    const double need = spanStartOf(e);
    if (need < first && !o.builtIn)
      out.warnings
          << QCoreApplication::translate(
                 "skg::AddFromCatalogDialog",
                 "⚠ The span%1 starts on %2, before the catalog's first "
                 "event (%3). The indicators would be computed on a "
                 "shorter period.")
                 .arg(months > 0 ? QCoreApplication::translate(
                                       "skg::AddFromCatalogDialog",
                                       " plus a %1 month window")
                                       .arg(months)
                                 : QString(),
                      utcOf(need).toString(QStringLiteral("yyyy-MM-dd")),
                      utcOf(first).toString(QStringLiteral("yyyy-MM-dd")));
  } else if (out.items.size() > 1) {
    int bare = 0, early = 0;
    for (const CasesPlanItem &item : std::as_const(out.items)) {
      bare += item.c.stations.isEmpty() ? 1 : 0;
      early += spanStartOf(events[static_cast<size_t>(item.event)]) < first &&
                       !o.builtIn
                   ? 1
                   : 0;
    }
    if (out.already > 0)
      out.warnings << QCoreApplication::translate(
          "skg::AddFromCatalogDialog",
          "⚠ %n of the chosen earthquakes are already cases.", nullptr,
          out.already);
    if (bare > 0)
      out.warnings << QCoreApplication::translate(
          "skg::AddFromCatalogDialog",
          "⚠ %n of them would have no station: only the Indicators "
          "recipes run for those.",
          nullptr, bare);
    if (early > 0)
      out.warnings << QCoreApplication::translate(
          "skg::AddFromCatalogDialog",
          "⚠ For %n of them the span starts before the catalog's "
          "first event; the indicators would be computed on a "
          "shorter period.",
          nullptr, early);
  }
  return out;
}

std::vector<analysis::Event>
CasesService::eventsFromArgs(const QVariantList &list) {
  std::vector<analysis::Event> out;
  for (const QVariant &v : list) {
    const QVariantMap m = v.toMap();
    QDateTime t = m.value(QStringLiteral("time")).toDateTime();
    if (!t.isValid()) // also an ISO text
      t = QDateTime::fromString(m.value(QStringLiteral("time")).toString(),
                                Qt::ISODateWithMs);
    if (!t.isValid())
      continue;
    analysis::Event e;
    e.epoch = double(t.toUTC().toMSecsSinceEpoch()) / 1000.0;
    e.lat = m.value(QStringLiteral("lat")).toDouble();
    e.lon = m.value(QStringLiteral("lon")).toDouble();
    e.depthKm = m.value(QStringLiteral("depth")).toDouble();
    e.mag = m.value(QStringLiteral("m")).toDouble();
    e.place = m.value(QStringLiteral("place")).toString();
    e.id = m.value(QStringLiteral("id")).toString();
    out.push_back(e);
  }
  return out;
}

CasesReferencePlan
CasesService::referencePlan(const Study &st,
                            const std::vector<analysis::Station> &stations,
                            const CasesReferenceDraft &draft,
                            const std::optional<QStringList> &ticked) {
  CasesReferencePlan out;
  out.c = study::referenceCase(
      draft.name.trimmed().isEmpty()
          ? QCoreApplication::translate("skg::ReferenceDateDialog", "Reference")
          : draft.name.trimmed(),
      draft.time.toUTC(), draft.lat, draft.lon);
  const Case *src = st.findCase(draft.placeOf);
  if (src) {
    out.c.lat = src->lat;
    out.c.lon = src->lon;
    out.c.place = src->place;
    out.c.zone = src->zone;
  }
  out.c.spanDays = draft.spanDays;
  const QDateTime t0 = out.c.spanStart(), t1 = out.c.time;
  // The stations of the case it borrows the place of come first, then the
  // nearest of the list.
  QStringList own;
  if (src)
    for (const StationRef &x : src->stations) {
      out.candidates << x;
      own << x.code;
    }
  for (const StationRef &x : study::nearestStations(
           stations, out.c.lat, out.c.lon, defaults::kStationRadiusKm))
    if (!own.contains(x.code))
      out.candidates << x;
  if (ticked) {
    out.ticked = *ticked;
  } else if (src) {
    // Of the borrowed stations, those that can run for this span. Never one
    // whose data lies outside the span.
    for (const StationRef &x : src->stations)
      if (hasWaveformsIn(st, x, t0, t1) || !hasWaveformsOf(st, x))
        out.ticked << x.code;
  } else {
    // Without a case to borrow from, the nearest three that can.
    out.ticked = stationsToStartWith(st, out.candidates, t0, t1, 3);
  }
  QList<StationRef> chosen;
  for (const StationRef &x : std::as_const(out.candidates))
    if (out.ticked.contains(x.code))
      chosen << x;
  if (chosen.isEmpty())
    out.notes << QCoreApplication::translate(
        "skg::ReferenceDateDialog",
        "⚠ No station is ticked: only the Indicators recipes will "
        "run for this case.");
  QStringList outside;
  for (const StationRef &x : std::as_const(chosen))
    if (hasWaveformsOf(st, x) && !hasWaveformsIn(st, x, t0, t1))
      outside << x.code;
  if (!outside.isEmpty())
    out.notes << QCoreApplication::translate(
                     "skg::ReferenceDateDialog",
                     "⚠ %1: waveforms, but none in the span before this "
                     "date. A run on such a station cannot start.")
                     .arg(outside.join(QStringLiteral(", ")));
  if (src) {
    int dropped = 0;
    for (const StationRef &x : src->stations)
      dropped +=
          std::none_of(chosen.begin(), chosen.end(),
                       [&x](const StationRef &y) { return y.code == x.code; })
              ? 1
              : 0;
    if (dropped > 0)
      out.notes << QCoreApplication::translate(
                       "skg::ReferenceDateDialog",
                       "%n station(s) of %1 are not ticked here.", nullptr,
                       dropped)
                       .arg(src->name);
    // Inside the span of the case it is compared with, it is no quiet
    // reference for it.
    if (!src->reference && t1 > src->spanStart() && t0 < src->time)
      out.notes << QCoreApplication::translate(
                       "skg::ReferenceDateDialog",
                       "⚠ The span before this date overlaps the span of "
                       "%1 itself (%2 to %3).")
                       .arg(src->name,
                            src->spanStart().date().toString(Qt::ISODate),
                            src->time.date().toString(Qt::ISODate));
  }
  return out;
}

QList<CasesCoverageStation>
CasesService::coverageStationsWithWaveforms(const Study &st,
                                            QStringList *without) {
  std::vector<analysis::Station> known;
  try {
    known = st.stations();
  } catch (const std::exception &) {
    known.clear();
  }
  QList<CasesCoverageStation> out;
  for (const study::WaveStation &w : WaveIndex::shared(st.dir)->stations()) {
    bool found = false;
    for (const analysis::Station &k : known)
      if (k.code.compare(w.code, Qt::CaseInsensitive) == 0) {
        out << CasesCoverageStation{w.code, k.lat, k.lon};
        found = true;
        break;
      }
    if (!found && without)
      *without << w.code;
  }
  return out;
}

QList<CasesCoverageStation>
CasesService::coverageStationsOfCases(const Study &st) {
  QList<CasesCoverageStation> out;
  QStringList seen;
  for (const Case &c : st.cases)
    for (const StationRef &x : c.stations)
      if (!seen.contains(x.code)) {
        seen << x.code;
        out << CasesCoverageStation{x.code, x.lat, x.lon};
      }
  return out;
}

std::vector<analysis::Event> CasesService::coverageEvents(const Study &st,
                                                          QString *source) {
  if (!st.catalog.isEmpty() && QFileInfo::exists(st.catalogPath())) {
    try {
      std::vector<analysis::Event> ev =
          analysis::loadEvents(st.catalogPath(), st.catalogUtcOffsetHours);
      if (source)
        *source = QCoreApplication::translate("skg::CoverageDialog",
                                              "the study's catalog");
      return ev;
    } catch (const std::exception &) {
      // Fall through to the bundled list.
    }
  }
  if (source)
    *source = QCoreApplication::translate(
        "skg::CoverageDialog", "the built-in list of M 5+ earthquakes, USGS");
  return study::builtInEvents();
}

CasesCoverageResult
CasesService::stationCoverage(const std::vector<analysis::Event> &events,
                              const QList<CasesCoverageStation> &stations,
                              double radiusKm, double minMag) {
  CasesCoverageResult r;
  for (int i = 0; i < int(events.size()); ++i) {
    const analysis::Event &e = events[static_cast<size_t>(i)];
    if (!(e.mag + 1e-9 >= minMag))
      continue;
    bool in = false;
    for (const CasesCoverageStation &x : stations) {
      // A cheap bound first: a degree of latitude is about 111 km.
      if (std::abs(x.lat - e.lat) * 110.5 > radiusKm)
        continue;
      if (analysis::haversineKm(x.lat, x.lon, e.lat, e.lon) <= radiusKm) {
        in = true;
        break;
      }
    }
    (in ? r.covered : r.missed).push_back(i);
  }
  return r;
}

CasesCatalogFacts CasesService::catalogFacts(const QString &path,
                                             double utcOffsetHours) {
  CasesCatalogFacts f;
  study::CatalogSummary cs;
  try {
    cs = study::catalogSummary(path, utcOffsetHours);
  } catch (const std::exception &) {
    cs.ok = false;
  }
  f.ok = cs.ok;
  f.events = cs.events;
  f.first = cs.first;
  f.last = cs.last;
  f.floor = cs.floor;
  f.sparse = cs.ok && cs.floor > defaults::kSparseCatalogMag;
  return f;
}

QString CasesService::fetchProblem(const study::CatalogQuery &q, bool custom) {
  if (custom && !QUrl(q.serviceUrl).isValid())
    return QCoreApplication::translate("skg::CatalogFetchDialog",
                                       "Give the address of the service.");
  if (custom && !q.serviceUrl.startsWith(QLatin1String("http")))
    return QCoreApplication::translate(
        "skg::CatalogFetchDialog",
        "Give the address of the service, starting with https://.");
  if (q.from >= q.to)
    return QCoreApplication::translate("skg::CatalogFetchDialog",
                                       "The period ends before it starts.");
  if (q.minLat >= q.maxLat || q.minLon >= q.maxLon)
    return QCoreApplication::translate(
        "skg::CatalogFetchDialog",
        "The area is empty: the first value must be the smaller one.");
  return {};
}

QList<study::DiskItem>
CasesService::leftovers(const QList<study::DiskItem> &all) {
  QList<study::DiskItem> out;
  for (const study::DiskItem &d : all)
    if (d.leftover && !d.live)
      out << d;
  return out;
}

// ---- the service ----

CasesService::CasesService(Backend &backend)
    : Service(backend), scan_(new WaveScan(backend.store(), backend.jobModel(),
                                           backend.qsettings(), this)) {
  connect(scan_, &WaveScan::updated, this, [this] {
    emitEvent(s("cases.scanChanged"), {{s("scan"), scanState()}});
  });
  // What was removed belongs to the study it was removed from.
  connect(backend.store(), &study::StudyStore::changed, this, [this] {
    const study::StudyStore *st = this->backend().store();
    const QString dir = st->isOpen() ? st->study().dir : QString();
    if (dir == removedFrom_)
      return;
    removedFrom_ = dir;
    if (removed_.isEmpty())
      return;
    removed_.clear();
    emit removedChanged();
    emitEvent(s("cases.removedChanged"));
  });
}

bool CasesService::needOpen(Error *error) const {
  if (backend().store()->isOpen())
    return true;
  if (error)
    *error = noStudy().error();
  return false;
}

bool CasesService::needCase(const QString &id, Error *error) const {
  if (!needOpen(error))
    return false;
  if (backend().store()->study().findCase(id))
    return true;
  if (error)
    *error = Error{errors::kNotFound, tr("The study has no case %1.").arg(id),
                   QJsonObject{{s("caseId"), id}}};
  return false;
}

bool CasesService::editStudy(const std::function<void(Study &)> &change,
                             Error *error) {
  if (!needOpen(error))
    return false;
  study::StudyStore *st = backend().store();
  QString why;
  if (st->update(change, &why))
    return true;
  if (error) {
    // Written by something else since it was read: the caller may offer to
    // read it again (study.reload).
    if (st->changedOnDisk())
      *error = Error{s("cases.changedOnDisk"), why, {}};
    else
      *error = Error{s("cases.saveFailed"), why, {}};
  }
  return false;
}

bool CasesService::staleCheck(const std::function<void(Study &)> &change,
                              const QStringList &ids, bool allowStale,
                              Error *error) const {
  if (allowStale)
    return true;
  const Study &now = backend().store()->study();
  Study after = now;
  change(after);
  int stale = 0;
  for (const QString &id : ids)
    stale += staleRuns(now, after, id);
  if (stale == 0)
    return true;
  if (error)
    *error = Error{s("cases.staleRuns"),
                   tr("This change makes %n finished run(s) stale; they would "
                      "have to be run again.",
                      nullptr, stale),
                   QJsonObject{{s("count"), stale}}};
  return false;
}

const std::vector<analysis::Station> &CasesService::stationList() {
  static const std::vector<analysis::Station> none;
  const study::StudyStore *st = backend().store();
  if (!st->isOpen())
    return none;
  const Study &s0 = st->study();
  QString key = s0.stationListPath();
  for (const study::ExtraStation &e : s0.extraStations)
    key += QStringLiteral("|%1:%2:%3").arg(e.code).arg(e.lat).arg(e.lon);
  if (key != stationsFrom_) {
    stationsFrom_ = key;
    try {
      stations_ = s0.stations();
    } catch (const std::exception &) {
      stations_.clear(); // cases keep the stations they already name
    }
  }
  return stations_;
}

const std::vector<analysis::Event> &CasesService::pickingEvents(Error *error) {
  static const std::vector<analysis::Event> none;
  const Study &st = backend().store()->study();
  const QFileInfo fi(st.catalogPath());
  const QString key = st.catalog.isEmpty()
                          ? s("builtin")
                          : QStringLiteral("%1|%2|%3|%4")
                                .arg(fi.absoluteFilePath())
                                .arg(fi.size())
                                .arg(fi.lastModified().toMSecsSinceEpoch())
                                .arg(st.catalogUtcOffsetHours);
  if (key == eventsFrom_)
    return events_;
  try {
    events_ = study::pickingEvents(st);
    eventsFrom_ = key;
  } catch (const std::exception &e) {
    if (error)
      *error =
          Error{s("cases.catalogUnreadable"), QString::fromUtf8(e.what()), {}};
    eventsFrom_.clear();
    events_.clear();
    return none;
  }
  return events_;
}

QList<CasesRow> CasesService::rows() const {
  if (!backend().store()->isOpen())
    return {};
  return rowsOf(backend().store()->study());
}

std::optional<CasesDetail> CasesService::detail(const QString &caseId,
                                                CasesStationOrder order) {
  if (!backend().store()->isOpen())
    return std::nullopt;
  return detailOf(backend().store()->study(), stationList(), caseId, order);
}

int CasesService::finishedRuns(const QStringList &ids,
                               QStringList *names) const {
  if (!backend().store()->isOpen())
    return 0;
  const Study &now = backend().store()->study();
  int finished = 0;
  for (const QString &id : ids) {
    const Case *c = now.findCase(id);
    if (!c)
      continue;
    if (names)
      *names << c->name;
    QStringList rowStations = codesOf(c->stations);
    if (rowStations.isEmpty())
      rowStations << QString();
    for (const study::Recipe &r : now.recipes)
      for (const QString &station : std::as_const(rowStations))
        finished +=
            study::cellOf(now, *c, station, r).state == study::CellState::Done
                ? 1
                : 0;
  }
  return finished;
}

bool CasesService::add(const QList<Case> &cases, bool allowStale,
                       QStringList *idsOut, Error *error) {
  if (!needOpen(error))
    return false;
  if (cases.isEmpty()) {
    if (error)
      *error = Error{errors::kInvalidParams, tr("No case to add."),
                     QJsonObject{{s("param"), s("cases")}}};
    return false;
  }
  QStringList ids, replaced;
  const auto change = [&](Study &st) {
    ids.clear();
    replaced.clear();
    for (Case c : cases) {
      Case *old = nullptr;
      for (Case &x : st.cases)
        if (!c.id.isEmpty() && x.id == c.id)
          old = &x;
      if (old) {
        // The same case with a new name, span and stations: its folder,
        // its zone and what its stations knew (their own folders) stay.
        for (StationRef &x : c.stations)
          for (const StationRef &was : old->stations)
            if (was.code == x.code)
              x.dataDir = was.dataDir;
        old->name = c.name;
        old->spanDays = c.spanDays;
        old->stations = c.stations;
        replaced << old->id;
        ids << old->id;
      } else {
        c.id = st.freeCaseId(c.name);
        ids << c.id;
        st.cases << c;
      }
    }
  };
  {
    Study probe = backend().store()->study();
    change(probe);
  }
  if (!staleCheck(change, replaced, allowStale, error))
    return false;
  if (!editStudy(change, error))
    return false;
  if (idsOut)
    *idsOut = ids;
  return true;
}

bool CasesService::edit(const QString &id, const CasesEdit &e, bool allowStale,
                        Error *error) {
  if (!needCase(id, error))
    return false;
  // A ticked station is looked up among the case's candidates, and keeps
  // what the case already knew about it (its data folder).
  QList<StationRef> next;
  if (e.stations) {
    const Case *c = backend().store()->study().findCase(id);
    const QList<StationRef> all = candidatesOf(*c, stationList());
    for (const QString &code : *e.stations)
      for (const StationRef &x : all)
        if (x.code == code) {
          next << x;
          break;
        }
  }
  const auto change = [&](Study &st) {
    for (Case &c : st.cases) {
      if (c.id != id)
        continue;
      if (e.name && !e.name->trimmed().isEmpty())
        c.name = e.name->trimmed();
      if (e.place)
        c.place = *e.place;
      if (e.time && e.time->isValid())
        c.time = e.time->toUTC();
      if (e.lat)
        c.lat = *e.lat;
      if (e.lon)
        c.lon = *e.lon;
      if (e.depthKm)
        c.depthKm = *e.depthKm;
      if (e.magnitude)
        c.magnitude = *e.magnitude;
      if (e.stations) {
        QList<StationRef> kept;
        for (StationRef x : next) {
          for (const StationRef &old : c.stations)
            if (old.code == x.code)
              x.dataDir = old.dataDir;
          kept << x;
        }
        c.stations = kept;
      }
      if (e.zone)
        c.zone.kind = *e.zone;
      if (e.zoneKm)
        (c.zone.kind == study::Zone::Kind::Fault ? c.zone.bufferKm
                                                 : c.zone.radiusKm) = *e.zoneKm;
      if (e.spanDays)
        c.spanDays = *e.spanDays;
    }
  };
  // Nothing changed (a field lost focus): nothing to save or to ask.
  Study after = backend().store()->study();
  change(after);
  if (after.toToml() == backend().store()->study().toToml())
    return true;
  if (!staleCheck(change, {id}, allowStale, error))
    return false;
  return editStudy(change, error);
}

bool CasesService::remove(const QStringList &ids, Error *error) {
  if (!needOpen(error))
    return false;
  const Study &now = backend().store()->study();
  QList<CasesRemoved> gone;
  for (int i = 0; i < int(now.cases.size()); ++i)
    if (ids.contains(now.cases[i].id))
      gone.prepend(CasesRemoved{now.cases[i], i});
  if (gone.isEmpty()) {
    if (error)
      *error =
          Error{errors::kNotFound, tr("The study has none of these cases."),
                QJsonObject{{s("ids"), jsonStrings(ids)}}};
    return false;
  }
  if (!editStudy(
          [&ids](Study &st) {
            st.cases.removeIf(
                [&ids](const Case &x) { return ids.contains(x.id); });
          },
          error))
    return false;
  removedFrom_ = backend().store()->study().dir;
  removed_ = gone + removed_;
  emit removedChanged();
  emitEvent(s("cases.removedChanged"));
  return true;
}

bool CasesService::restore(int index, QString *idOut, Error *error) {
  if (!needOpen(error))
    return false;
  if (index < 0 || index >= int(removed_.size())) {
    if (error)
      *error = Error{errors::kNotFound,
                     tr("There is no removed case %1 to put back.").arg(index),
                     QJsonObject{{s("index"), index}}};
    return false;
  }
  const CasesRemoved back = removed_[index];
  QString id;
  if (!editStudy(
          [&](Study &st) {
            Case c = back.c;
            // Its own id again, so its folder and runs are its own again;
            // only when another case took the id meanwhile does it get a
            // new one.
            if (st.findCase(c.id))
              c.id = st.freeCaseId(c.name);
            id = c.id;
            st.cases.insert(qBound(0, back.position, int(st.cases.size())), c);
          },
          error))
    return false;
  removed_.removeAt(index);
  emit removedChanged();
  emitEvent(s("cases.removedChanged"));
  if (idOut)
    *idOut = id;
  return true;
}

QString CasesService::duplicate(const QString &id, Error *error) {
  if (!needCase(id, error))
    return {};
  Case copy = *backend().store()->study().findCase(id);
  copy.name =
      QCoreApplication::translate("skg::CasesPage", "%1 (copy)").arg(copy.name);
  QString newId;
  if (!editStudy(
          [&](Study &st) {
            copy.id = st.freeCaseId(copy.name);
            newId = copy.id;
            int at = int(st.cases.size());
            for (int i = 0; i < int(st.cases.size()); ++i)
              if (st.cases[i].id == id)
                at = i + 1;
            st.cases.insert(at, copy);
          },
          error))
    return {};
  return newId;
}

bool CasesService::setSpan(const QStringList &ids, int days, bool allowStale,
                           Error *error) {
  if (!needOpen(error))
    return false;
  if (ids.isEmpty() || days < 1) {
    if (error)
      *error = Error{
          errors::kInvalidParams,
          tr("A span is at least one day, for at least one case."),
          QJsonObject{{s("param"), ids.isEmpty() ? s("ids") : s("days")}}};
    return false;
  }
  const auto change = [&](Study &st) {
    for (Case &c : st.cases)
      if (ids.contains(c.id))
        c.spanDays = days;
  };
  if (!staleCheck(change, ids, allowStale, error))
    return false;
  return editStudy(change, error);
}

bool CasesService::applyStationRule(const QStringList &ids, int n, double km,
                                    bool allowStale, Error *error) {
  if (!needOpen(error))
    return false;
  if (ids.isEmpty()) {
    if (error)
      *error = Error{errors::kInvalidParams, tr("No case is chosen."),
                     QJsonObject{{s("param"), s("ids")}}};
    return false;
  }
  const std::vector<analysis::Station> list = stationList();
  const auto change = [&](Study &st) {
    for (Case &c : st.cases) {
      if (!ids.contains(c.id))
        continue;
      const QList<StationRef> near =
          study::nearestStations(list, c.lat, c.lon, km);
      const QStringList keep =
          stationsToStartWith(st, near, c.spanStart(), c.time, n);
      QList<StationRef> next;
      for (StationRef x : near) {
        if (!keep.contains(x.code))
          continue;
        for (const StationRef &was : std::as_const(c.stations))
          if (was.code == x.code)
            x.dataDir = was.dataDir;
        next << x;
      }
      c.stations = next;
    }
  };
  if (!staleCheck(change, ids, allowStale, error))
    return false;
  return editStudy(change, error);
}

bool CasesService::tickNearest(const QString &id, bool allowStale,
                               Error *error) {
  if (!needCase(id, error))
    return false;
  const Study &st = backend().store()->study();
  const Case *c = st.findCase(id);
  // The nearest three with data in the span, among those not ticked yet.
  QList<StationRef> byDistance = candidatesOf(*c, stationList());
  std::stable_sort(byDistance.begin(), byDistance.end(),
                   [](const StationRef &a, const StationRef &b) {
                     return a.distanceKm < b.distanceKm;
                   });
  const QStringList ticked = codesOf(c->stations);
  QStringList add;
  for (const StationRef &x : std::as_const(byDistance))
    if (!ticked.contains(x.code) && add.size() < 3 &&
        hasWaveformsIn(st, x, c->spanStart(), c->time))
      add << x.code;
  if (add.isEmpty()) {
    if (error)
      *error = Error{s("cases.noStationWithData"),
                     QCoreApplication::translate(
                         "skg::CasesPage",
                         "No further station near this case has waveforms in "
                         "its span. Get the data first (Next: get waveforms), "
                         "or add the folder under Waveforms…."),
                     {}};
    return false;
  }
  // In the order of the candidates, as ticking them in the table does.
  QStringList codes;
  for (const StationRef &x : candidatesOf(*c, stationList()))
    if (ticked.contains(x.code) || add.contains(x.code))
      codes << x.code;
  CasesEdit e;
  e.stations = codes;
  return edit(id, e, allowStale, error);
}

bool CasesService::setStationFolder(const QString &id, const QString &code,
                                    const QString &path, Error *error) {
  if (!needCase(id, error))
    return false;
  const Case *c = backend().store()->study().findCase(id);
  if (std::none_of(c->stations.begin(), c->stations.end(),
                   [&code](const StationRef &x) { return x.code == code; })) {
    if (error)
      *error = Error{errors::kNotFound,
                     tr("The case does not tick the station %1.").arg(code),
                     QJsonObject{{s("station"), code}}};
    return false;
  }
  return editStudy(
      [&](Study &st) {
        for (Case &x : st.cases)
          if (x.id == id)
            for (StationRef &station : x.stations)
              if (station.code == code)
                station.dataDir = path.isEmpty() ? QString() : st.stored(path);
      },
      error);
}

QString CasesService::freeCaseId(const QString &name) const {
  return backend().store()->isOpen()
             ? backend().store()->study().freeCaseId(name)
             : study::slug(name);
}

QString CasesService::addReference(const CasesReferenceDraft &draft,
                                   const QStringList &ticked, Error *error) {
  if (!needOpen(error))
    return {};
  if (!draft.time.isValid()) {
    if (error)
      *error = Error{errors::kInvalidParams, tr("The date is not valid."),
                     QJsonObject{{s("param"), s("time")}}};
    return {};
  }
  const CasesReferencePlan p =
      referencePlan(backend().store()->study(), stationList(), draft, ticked);
  Case c = p.c;
  // A borrowed station keeps what its case knew of it (its own folder).
  for (const StationRef &x : p.candidates)
    if (ticked.contains(x.code))
      c.stations << x;
  QString id;
  if (!editStudy(
          [&](Study &st) {
            c.id = st.freeCaseId(c.name);
            id = c.id;
            st.cases << c;
          },
          error))
    return {};
  return id;
}

bool CasesService::addEvents(const std::vector<analysis::Event> &events,
                             const CasesPlanOptions &options, QStringList *ids,
                             Error *error) {
  if (!needOpen(error))
    return false;
  if (events.empty()) {
    if (error)
      *error = Error{errors::kInvalidParams, tr("No earthquake to add."),
                     QJsonObject{{s("param"), s("events")}}};
    return false;
  }
  const Study &st = backend().store()->study();
  CasesPickContext ctx = CasesPickContext::of(st);
  CasesPlanOptions o = options;
  o.given = true;
  QList<CasesPick> picks;
  for (int i = 0; i < int(events.size()); ++i)
    picks << CasesPick{i, {}, std::nullopt};
  const CasesPlan p = plan(st, ctx, events, picks, o);
  if (p.toAdd.isEmpty()) {
    if (error)
      *error = Error{s("cases.allPresent"),
                     tr("Every one of these earthquakes is already a case of "
                        "the study."),
                     {}};
    return false;
  }
  return add(p.toAdd, false, ids, error);
}

QJsonObject CasesService::waveformRequest(const QStringList &ids,
                                          Error *error) const {
  if (!needOpen(error))
    return {};
  const Study &st = backend().store()->study();
  QStringList codes, names;
  QDateTime start, end;
  QJsonArray requests; // what each case needs: its stations over its span
  const Case *only = nullptr;
  for (const QString &id : ids) {
    const Case *c = st.findCase(id);
    if (!c)
      continue;
    only = names.isEmpty() ? c : nullptr;
    names << c->name;
    QStringList own;
    for (const StationRef &x : c->stations) {
      own << x.code;
      if (!codes.contains(x.code))
        codes << x.code;
    }
    if (!own.isEmpty())
      requests.append(QJsonObject{
          {s("case"), c->name},
          {s("stations"), jsonStrings(own)},
          {s("start"), c->spanStart().toUTC().toString(Qt::ISODate)},
          {s("end"), c->time.toUTC().toString(Qt::ISODate)}});
    if (!start.isValid() || c->spanStart() < start)
      start = c->spanStart();
    if (!end.isValid() || c->time > end)
      end = c->time;
  }
  if (names.isEmpty()) {
    if (error)
      *error =
          Error{errors::kNotFound, tr("The study has none of these cases."),
                QJsonObject{{s("ids"), jsonStrings(ids)}}};
    return {};
  }
  if (codes.isEmpty()) {
    if (error)
      *error = Error{s("cases.noStations"),
                     QCoreApplication::translate(
                         "skg::CasesPage",
                         "The selected cases have no ticked station to get "
                         "waveforms for."),
                     {}};
    return {};
  }
  // The union of their stations over the period from the earliest span
  // start to the latest event: see DEVELOPING for the keys. The whole
  // period is only the frame: each station is wanted for the spans of the
  // cases that tick it, no more.
  QJsonObject args{{s("stations"), jsonStrings(codes)},
                   {s("start"), start.toUTC().toString(Qt::ISODate)},
                   {s("end"), end.toUTC().toString(Qt::ISODate)},
                   {s("case"), names.join(QStringLiteral(", "))},
                   {s("cases"), jsonStrings(names)},
                   {s("requests"), requests}};
  // Where the case is, for the Data page's map.
  if (only) {
    args.insert(s("lat"), only->lat);
    args.insert(s("lon"), only->lon);
    args.insert(s("zone_km"), only->zone.kind == study::Zone::Kind::Circle
                                  ? only->zone.radiusKm
                                  : 0.0);
  }
  // The network, where the waveform folders already show it.
  for (const study::WaveStation &w : WaveIndex::shared(st.dir)->stations())
    if (codes.contains(w.code) && !w.network.isEmpty()) {
      args.insert(s("network"), w.network);
      break;
    }
  return args;
}

// ---- the inputs ----

QJsonObject CasesService::inputs() {
  const study::StudyStore *store = backend().store();
  if (!store->isOpen())
    return {};
  const Study &st = store->study();
  const bool builtIn = st.catalog.isEmpty();
  const bool lost = !builtIn && !QFileInfo::exists(st.catalogPath());
  const study::BuiltInCatalog b = study::builtInCatalog();
  const auto index = WaveIndex::shared(st.dir);
  const QStringList away = study::unavailableWaveRoots(st, *index);
  QJsonArray roots;
  int foldersLost = 0;
  for (const study::WaveRoot &r : st.waveRoots) {
    const QString path = st.resolved(r.path);
    const bool exists = QDir(path).exists();
    foldersLost += exists ? 0 : 1;
    roots.append(
        QJsonObject{{s("id"), r.id},
                    {s("path"), r.path},
                    {s("absolutePath"), path},
                    {s("exists"), exists},
                    {s("unavailable"), away.contains(QDir(path).path())}});
  }
  QJsonArray extras;
  for (const study::ExtraStation &e : st.extraStations)
    extras.append(toJson(e));
  return {{s("catalog"), st.catalog},
          {s("catalogPath"), builtIn ? QString() : st.catalogPath()},
          {s("builtIn"), builtIn},
          {s("lostCatalog"), lost},
          {s("utcOffsetHours"), st.catalogUtcOffsetHours},
          {s("builtInList"), QJsonObject{{s("count"), b.count},
                                         {s("minMagnitude"), b.minMagnitude},
                                         {s("first"), jsonDate(b.first)},
                                         {s("last"), jsonDate(b.last)},
                                         {s("updated"), jsonDate(b.updated)},
                                         {s("refreshed"), b.refreshed}}},
          {s("facts"), builtIn || lost
                           ? QJsonValue()
                           : QJsonValue(catalogFacts(st.catalogPath(),
                                                     st.catalogUtcOffsetHours)
                                            .toJson())},
          {s("stationList"), st.stationList},
          {s("stationListPath"), st.stationListPath()},
          {s("waveRoots"), roots},
          {s("extraStations"), extras},
          {s("stationsFound"), int(index->stations().size())},
          {s("foldersLost"), foldersLost},
          {s("skippedFiles"), int(index->skipped().size())},
          {s("indexedFiles"), index->fileCount()},
          {s("pendingCoverage"), index->pendingCoverage()},
          {s("estimatedFiles"), index->estimatedFiles()},
          {s("scan"), scanState()}};
}

bool CasesService::setCatalog(const QString &path, Error *error) {
  return editStudy(
      [&path](Study &st) {
        if (path.isEmpty()) {
          st.catalog.clear();
          st.catalogUtcOffsetHours = 0.0;
        } else {
          st.catalog = st.stored(path);
        }
      },
      error);
}

bool CasesService::setUtcOffset(double hours, bool allowShift, int *lostOut,
                                Error *error) {
  if (lostOut)
    *lostOut = 0;
  if (!needOpen(error))
    return false;
  const Study &now = backend().store()->study();
  const double old = now.catalogUtcOffsetHours;
  if (hours == old)
    return true;
  int quakes = 0;
  for (const Case &c : now.cases)
    quakes += c.reference ? 0 : 1;
  // With cases in the study, their times were read with the old offset:
  // they are taken from the catalog again so they stay the same events.
  QHash<QString, QDateTime> times;
  int lost = 0;
  if (quakes > 0) {
    if (!allowShift) {
      if (error)
        *error =
            Error{s("cases.inputs.shiftsCases"),
                  tr("The times of %n earthquake case(s) move with the "
                     "offset, and their finished runs become stale.",
                     nullptr, quakes),
                  QJsonObject{{s("cases"), quakes}, {s("hours"), old - hours}}};
      return false;
    }
    try {
      const std::vector<analysis::Event> events =
          analysis::loadEvents(now.catalogPath(), hours);
      for (const Case &c : now.cases) {
        if (c.reference)
          continue;
        const double want =
            double(c.time.toSecsSinceEpoch()) + (old - hours) * 3600.0;
        const analysis::Event *hit = nullptr;
        for (const analysis::Event &e : events)
          if (std::abs(e.epoch - want) < 2.0 &&
              std::abs(e.lat - c.lat) < 1e-3 && std::abs(e.lon - c.lon) < 1e-3)
            hit = &e;
        if (hit)
          times.insert(c.id, study::caseFromEvent(*hit).time);
        else
          ++lost;
      }
    } catch (const std::exception &) {
      lost = quakes; // no catalog to read them from
    }
  }
  if (!editStudy(
          [&](Study &st) {
            st.catalogUtcOffsetHours = hours;
            for (Case &c : st.cases)
              if (times.contains(c.id))
                c.time = times.value(c.id);
          },
          error))
    return false;
  if (lostOut)
    *lostOut = lost;
  return true;
}

bool CasesService::applySetup(const QString &catalog, double hours,
                              const QStringList &folders, Error *error) {
  QStringList wanted;
  for (const QString &f : folders)
    wanted << QDir::cleanPath(QDir::fromNativeSeparators(f));
  return editStudy(
      [&](Study &st) {
        if (!catalog.isEmpty()) {
          st.catalog = st.stored(catalog);
          st.catalogUtcOffsetHours = hours;
        } else {
          st.catalog.clear();
          st.catalogUtcOffsetHours = 0.0;
        }
        // The list is what the user left: folders taken off it go.
        for (int i = int(st.waveRoots.size()) - 1; i >= 0; --i)
          if (!wanted.contains(
                  QDir::cleanPath(st.resolved(st.waveRoots[i].path))))
            st.waveRoots.removeAt(i);
        st.addWaveRoots(wanted);
      },
      error);
}

bool CasesService::addWaveRoots(const QStringList &paths,
                                Study::RootsAdded *added, Error *error) {
  if (!needOpen(error))
    return false;
  if (paths.isEmpty()) {
    if (error)
      *error = Error{errors::kInvalidParams, tr("No folder to add."),
                     QJsonObject{{s("param"), s("paths")}}};
    return false;
  }
  // No scan works on a list of folders that is being changed.
  const bool wasScanning = scan_->running();
  scan_->stopAndWait();
  Study::RootsAdded r;
  if (!editStudy([&](Study &st) { r = st.addWaveRoots(paths); }, error)) {
    if (wasScanning)
      scan_->start();
    return false;
  }
  if (added)
    *added = r;
  if (!r.added.isEmpty() || wasScanning)
    scan_->start();
  return true;
}

bool CasesService::removeWaveRoot(const QString &id, Error *error) {
  if (!needOpen(error))
    return false;
  if (backend().store()->study().waveRootPath(id).isEmpty() &&
      std::none_of(backend().store()->study().waveRoots.begin(),
                   backend().store()->study().waveRoots.end(),
                   [&id](const study::WaveRoot &r) { return r.id == id; })) {
    if (error)
      *error = Error{errors::kNotFound,
                     tr("The study has no waveform folder %1.").arg(id),
                     QJsonObject{{s("id"), id}}};
    return false;
  }
  // A scan that is running would write the folder back into the index from
  // what it holds in memory: it is stopped first (and has saved), and goes
  // on afterwards with the folders that are left.
  const bool wasScanning = scan_->running();
  if (!scan_->stopAndWait()) {
    if (error)
      *error = Error{s("cases.inputs.scanStopping"),
                     QCoreApplication::translate(
                         "skg::WaveformsDialog",
                         "The scan is still stopping; try again in a "
                         "moment."),
                     {}};
    return false;
  }
  if (!editStudy(
          [&id](Study &st) {
            st.waveRoots.removeIf(
                [&id](const study::WaveRoot &r) { return r.id == id; });
          },
          error)) {
    if (wasScanning)
      scan_->start();
    return false;
  }
  // The index forgets the folder at once, not only at the next scan.
  const QString dir = backend().store()->study().dir;
  WaveIndex index = WaveIndex::load(dir);
  if (index.roots.remove(id) > 0)
    index.save(dir);
  if (wasScanning)
    scan_->start();
  return true;
}

bool CasesService::moveWaveRoot(const QString &id, const QString &path,
                                Error *error) {
  if (!needOpen(error))
    return false;
  const QString old = backend().store()->study().waveRootPath(id);
  if (old.isEmpty()) {
    if (error)
      *error = Error{errors::kNotFound,
                     tr("The study has no waveform folder %1.").arg(id),
                     QJsonObject{{s("id"), id}}};
    return false;
  }
  scan_->stopAndWait();
  const bool ok = editStudy(
      [&](Study &st) {
        // The same step as "locate missing inputs": whatever else the study
        // names under the folder that moved follows it.
        st.relocate(old, path);
        for (study::WaveRoot &r : st.waveRoots)
          if (r.id == id && !study::sameFolder(st.resolved(r.path), path))
            r.path = st.stored(path); // the old place is still there
      },
      error);
  // Saved or not, what was stopped for the edit goes on.
  scan_->start();
  return ok;
}

bool CasesService::setStationCoordinates(const QString &code,
                                         const QString &network, double lat,
                                         double lon, Error *error) {
  if (code.isEmpty() || lat < -90 || lat > 90 || lon < -180 || lon > 180) {
    if (error)
      *error = Error{
          errors::kInvalidParams,
          tr("A station needs a code and a place on the globe."),
          QJsonObject{{s("param"), code.isEmpty() ? s("code") : s("lat")}}};
    return false;
  }
  return editStudy(
      [&](Study &st) {
        st.extraStations.removeIf(
            [&code](const study::ExtraStation &e) { return e.code == code; });
        st.extraStations << study::ExtraStation{code, network, lat, lon,
                                                QStringLiteral("typed")};
      },
      error);
}

bool CasesService::addStationXml(const QString &path, bool onlyIndexed,
                                 int *taken, int *read, Error *error) {
  if (!needOpen(error))
    return false;
  QList<study::ExtraStation> list;
  try {
    list = study::readStationXml(path);
  } catch (const std::exception &e) {
    if (error)
      *error = Error{s("cases.inputs.unreadable"), QString::fromUtf8(e.what()),
                     QJsonObject{{s("path"), path}}};
    return false;
  }
  if (read)
    *read = int(list.size());
  const auto index = WaveIndex::shared(backend().store()->study().dir);
  int n = 0;
  if (!editStudy(
          [&](Study &st) {
            n = 0;
            for (const study::ExtraStation &e : list) {
              // Only stations the folders hold, when asked: a whole
              // network's list is not copied into the study.
              if (onlyIndexed && !index->hasStation(e.code))
                continue;
              st.extraStations.removeIf([&e](const study::ExtraStation &x) {
                return x.code == e.code;
              });
              st.extraStations << e;
              ++n;
            }
          },
          error))
    return false;
  if (taken)
    *taken = n;
  return true;
}

bool CasesService::setStationList(const QString &path, Error *error) {
  return editStudy(
      [&path](Study &st) {
        st.stationList = path.isEmpty() ? QString() : st.stored(path);
      },
      error);
}

int CasesService::relocate(const QString &oldPath, const QString &newPath,
                           Error *error) {
  int changed = 0;
  if (!editStudy([&](Study &st) { changed = st.relocate(oldPath, newPath); },
                 error))
    return -1;
  return changed;
}

Job *CasesService::fetchCatalog(const study::CatalogQuery &query,
                                const QString &serviceId, Error *error,
                                HttpFactory http, const QString &toDir) {
  // Into a folder of the caller's: no study is needed, and none is touched.
  const bool own = !toDir.isEmpty();
  if (!own && !needOpen(error))
    return nullptr;
  if (!query.valid()) {
    if (error)
      *error = Error{errors::kInvalidParams,
                     fetchProblem(query, true).isEmpty()
                         ? tr("The request is not complete.")
                         : fetchProblem(query, true),
                     QJsonObject{{s("param"), s("query")}}};
    return nullptr;
  }
  study::StudyStore *store = backend().store();
  const QString outDir =
      own ? toDir
          : QDir(store->study().dir).filePath(QStringLiteral("catalog"));
  if (!http)
    http = http_;
  auto result = std::make_shared<study::FetchResult>();
  auto failure = std::make_shared<QString>();
  auto *job = new TaskJob(
      QCoreApplication::translate("skg::StudySetupDialog",
                                  "Earthquake catalog download"),
      QStringLiteral("catalog"),
      QCoreApplication::translate("skg::StudySetupDialog",
                                  "%1, %2 to %3, M ≥ %4")
          .arg(query.serviceUrl, query.from.date().toString(Qt::ISODate),
               query.to.date().toString(Qt::ISODate))
          .arg(query.minMagnitude, 0, 'f', 1),
      [query, serviceId, outDir, result, failure, http](TaskContext &t) -> int {
        try {
          std::unique_ptr<tdvms::Http> client =
              http ? http() : tdvms::makeQtHttp();
          study::FetchHooks hooks;
          hooks.log = [&t](const QString &m) { t.log(m); };
          hooks.progress = [&t](double f, const QString &what) {
            t.progress(f, what);
          };
          hooks.shouldStop = [&t] { return t.cancelled(); };
          *result =
              study::fetchCatalog(*client, query, outDir, serviceId, hooks);
          return result->stopped ? 1 : 0;
        } catch (const std::exception &e) {
          *failure = QString::fromUtf8(e.what());
          t.log(*failure);
          return 1;
        }
      });
  const quint64 id = backend().jobs().start(job);
  const QString studyDir = own ? QString() : store->study().dir;
  const QPointer<CasesService> self(this);
  connect(job, &Job::stateChanged, this,
          [self, job, id, store, studyDir, own, result, failure] {
            const Job::State st = job->state();
            if (!self || st == Job::State::Running || st == Job::State::Queued)
              return;
            const auto done = [self, id, result](bool ok, const QString &text) {
              // The file is there whenever the download itself ended well,
              // also when the study could not take it.
              const QString path = QFileInfo::exists(result->csvPath)
                                       ? result->csvPath
                                       : QString();
              emit self->catalogFetchEnded(id, ok, text, path);
              QJsonObject payload{
                  {s("jobId"), double(id)}, {s("ok"), ok}, {s("text"), text}};
              if (!path.isEmpty())
                payload.insert(s("path"), path);
              self->emitEvent(s("cases.inputs.catalogFetched"), payload);
            };
            if (st != Job::State::Done) {
              done(false, st == Job::State::Cancelled || result->stopped
                              ? QCoreApplication::translate(
                                    "skg::StudySetupDialog",
                                    "The catalog download was stopped; "
                                    "nothing was written.")
                              : QCoreApplication::translate(
                                    "skg::StudySetupDialog",
                                    "The catalog download failed: %1")
                                    .arg(*failure));
              return;
            }
            // The study the download was for may have been closed meanwhile;
            // the file is in its folder either way. A download into a
            // folder of the caller's is no study's.
            if (own || !store->isOpen() || store->study().dir != studyDir) {
              done(true,
                   QCoreApplication::translate("skg::StudySetupDialog",
                                               "The catalog was written to %1.")
                       .arg(result->csvPath));
              return;
            }
            const QString path = result->csvPath;
            QString error;
            if (!store->update(
                    [&path](Study &x) {
                      x.catalog = x.stored(path);
                      x.catalogUtcOffsetHours = 0.0;
                    },
                    &error)) {
              done(false, error);
              return;
            }
            done(true,
                 QCoreApplication::translate(
                     "skg::StudySetupDialog",
                     "The catalog now has %1 earthquakes, most of them of "
                     "magnitude %2 and above (the smallest is %3). Check "
                     "that this goes low enough for the Indicators before "
                     "running them.")
                     .arg(result->events)
                     .arg(result->lowMagnitude, 0, 'f', 1)
                     .arg(result->minMagnitudeFound, 0, 'f', 1));
          });
  return job;
}

study::CatalogQuery CasesService::proposedFetch() const {
  return proposedFetchFor(
      backend().store()->isOpen() ? backend().store()->study() : Study());
}

QStringList CasesService::previewWaveRoots(const QString &studyDir,
                                           const QStringList &listed,
                                           const QStringList &paths,
                                           Study::RootsAdded *added) {
  Study scratch;
  scratch.dir = studyDir;
  for (const QString &f : listed)
    scratch.addWaveRoot(f);
  const Study::RootsAdded r = scratch.addWaveRoots(paths);
  if (added)
    *added = r;
  return scratch.waveformRoots();
}

study::CatalogQuery CasesService::proposedFetchFor(const Study &st) {
  study::CatalogQuery q = study::queryForStudy(st);
  const QDate today = QDate::currentDate();
  if (!q.valid()) {
    q.from = QDateTime(today.addYears(-2), QTime(0, 0), QTimeZone::UTC);
    q.to = QDateTime(today, QTime(0, 0), QTimeZone::UTC);
    q.minLat = 34.5;
    q.maxLat = 43.0;
    q.minLon = 25.0;
    q.maxLon = 45.5;
  } else {
    // Whole days, as the dialog offers them.
    q.from = QDateTime(q.from.toUTC().date(), QTime(0, 0), QTimeZone::UTC);
    q.to = QDateTime(q.to.toUTC().date(), QTime(0, 0), QTimeZone::UTC);
  }
  q.minMagnitude = 1.0;
  const QList<study::EventService> services = study::eventServices();
  if (!services.isEmpty())
    q.serviceUrl = services.first().url;
  return q;
}

Job *CasesService::refreshBuiltIn(Error *error) {
  Q_UNUSED(error);
  auto *job = new TaskJob(
      QCoreApplication::translate("skg::CasesPage", "catalog refresh"),
      QStringLiteral("tdvms"),
      QCoreApplication::translate(
          "skg::CasesPage", "stations from the portal, M5+ events from USGS"),
      [factory = http_](TaskContext &t) -> int {
        try {
          auto http = factory ? factory() : tdvms::makeQtHttp();
          const auto [stations, events] = tdvms::refreshCatalogs(*http);
          t.log(QStringLiteral("%1: %2; %3: %4")
                    .arg(tdvms::stationsPath())
                    .arg(stations)
                    .arg(tdvms::eventsPath())
                    .arg(events));
          return 0;
        } catch (const std::exception &e) {
          t.log(QString::fromUtf8(e.what()));
          return 1;
        }
      });
  const quint64 id = backend().jobs().start(job);
  const QPointer<CasesService> self(this);
  connect(job, &Job::stateChanged, this, [self, job, id] {
    const Job::State st = job->state();
    if (!self || st == Job::State::Running || st == Job::State::Queued)
      return;
    const bool ok = st == Job::State::Done;
    const QString text =
        ok ? QString()
           : QCoreApplication::translate(
                 "skg::CasesPage",
                 "⚠ The built-in lists could not be updated: %1")
                 .arg(job->log().isEmpty() ? QString() : job->log().last());
    emit self->builtInRefreshEnded(id, ok, text);
    self->emitEvent(
        s("cases.inputs.builtInRefreshed"),
        {{s("jobId"), double(id)}, {s("ok"), ok}, {s("text"), text}});
  });
  return job;
}

void CasesService::measureDisk(
    std::function<void(const QList<study::DiskItem> &, qint64)> done) {
  if (!backend().store()->isOpen()) {
    done({}, -1);
    return;
  }
  const Study snapshot = backend().store()->study();
  const auto result = std::make_shared<QList<study::DiskItem>>();
  const auto freeBytes = std::make_shared<qint64>(-1);
  QThread *worker = QThread::create([snapshot, result, freeBytes] {
    *result = study::studyOnDisk(snapshot);
    *freeBytes = study::freeBytesAt(snapshot.dir);
  });
  connect(worker, &QThread::finished, this,
          [result, freeBytes, done] { done(*result, *freeBytes); });
  connect(worker, &QThread::finished, worker, &QObject::deleteLater);
  worker->start();
}

qint64 CasesService::cleanUpDisk(const QStringList &paths, QStringList *failed,
                                 Error *error) {
  if (!needOpen(error))
    return 0;
  return study::cleanUp(backend().store()->study(), paths, failed);
}

// ---- the scan ----

void CasesService::scanIfChanged() {
  const study::StudyStore *store = backend().store();
  if (!store->isOpen())
    return;
  const Study &st = store->study();
  if (st.waveRoots.isEmpty() || scan_->running())
    return;
  QSettings *settings = backend().qsettings();
  // What the folders looked like when they were last scanned is remembered
  // between sessions, so opening the application does not scan for nothing.
  const QString key = QStringLiteral("waveforms/scanned/") + studyHash(st.dir);
  QString stamp;
  for (const study::WaveRoot &r : st.waveRoots)
    stamp += r.id + QLatin1Char('=') + study::folderStamp(st.resolved(r.path)) +
             QLatin1Char(';');
  const auto index = WaveIndex::shared(st.dir);
  bool missing = false;
  for (const study::WaveRoot &r : st.waveRoots)
    missing = missing || !index->roots.contains(r.id);
  // An exact scan that was cut short (the application was closed while it
  // ran) is taken up again: once per study in a session, and not against a
  // Stop pressed in this one.
  const bool resume = !missing && index->pendingCoverage() > 0 &&
                      !scan_->stoppedByUser() && !resumed_.contains(st.dir);
  if (!missing && settings->value(key).toString() == stamp && !resume)
    return;
  if (!resumed_.contains(st.dir))
    resumed_ << st.dir;
  settings->setValue(key, stamp);
  scan_->start();
}

QJsonObject CasesService::scanState() const {
  const quint64 id = scan_->jobId();
  return {{s("running"), scan_->running()},
          {s("jobId"), id ? QJsonValue(double(id)) : QJsonValue()},
          {s("status"), scan_->status()},
          {s("detail"), scan_->detail()},
          {s("stoppedByUser"), scan_->stoppedByUser()},
          {s("unavailable"), jsonStrings(scan_->unavailable())}};
}

// ---- the contract ----

namespace {

// The options of a plan from a method's params.
CasesPlanOptions planOptions(Params &p) {
  CasesPlanOptions o;
  o.spanDays = p.integer("spanDays", defaults::kSpanDays);
  o.nearestN = p.integer("nearestN", 3);
  o.stationKm = p.number("stationKm", defaults::kStationRadiusKm);
  o.nearKm = p.number("nearKm", 100.0);
  const QString dup = p.string("duplicates", s("skip"));
  o.duplicates = dup == QLatin1String("replace")    ? CasesDuplicates::Replace
                 : dup == QLatin1String("addAgain") ? CasesDuplicates::AddAgain
                                                    : CasesDuplicates::Skip;
  if (dup != QLatin1String("skip") && dup != QLatin1String("replace") &&
      dup != QLatin1String("addAgain"))
    p.invalid("duplicates", s("one of skip, replace, addAgain"));
  return o;
}

CasesFilter filterFrom(Params &p) {
  CasesFilter f;
  f.minMagnitude = p.number("minMagnitude", 5.0);
  f.place = p.string("place", QString());
  f.from = QDate::fromString(p.string("from", QString()), Qt::ISODate);
  f.to = QDate::fromString(p.string("to", QString()), Qt::ISODate);
  f.maxDepthKm = p.number("maxDepthKm", 0.0);
  f.covered = p.boolean("covered", false);
  f.nearStations = p.strings("nearStations", {});
  f.nearKm = p.number("nearKm", 100.0);
  f.stationKm = p.number("stationKm", defaults::kStationRadiusKm);
  f.spanDays = p.integer("spanDays", defaults::kSpanDays);
  const QString by = p.string("sortBy", s("magnitude"));
  const QStringList columns{s("time"), s("magnitude"), s("depth"), s("nearest"),
                            s("place")};
  f.sortColumn = int(columns.indexOf(by));
  if (f.sortColumn < 0) {
    p.invalid("sortBy", s("one of time, magnitude, depth, nearest, place"));
    f.sortColumn = 1;
  }
  f.descending = p.boolean("descending", f.sortColumn <= 1);
  return f;
}

std::optional<study::Zone::Kind> zoneFrom(Params &p) {
  if (!p.has("zone"))
    return std::nullopt;
  const QString z = p.string("zone");
  if (z == QLatin1String("circle"))
    return study::Zone::Kind::Circle;
  if (z == QLatin1String("fault"))
    return study::Zone::Kind::Fault;
  p.invalid("zone", s("circle or fault"));
  return std::nullopt;
}

Result fail(const Error &e) { return Result(e); }

} // namespace

void CasesService::install(Dispatcher &d) {
  installCases(d);
  installInputs(d);
}

void CasesService::installCases(Dispatcher &d) {
  d.addType({s("CasesRow"),
             s("{ id: string; stations: number; withData: number; runsDone: "
               "number; runsTotal: number }"),
             s("A row of the cases table: ticked stations, those with "
               "waveforms in the span, and the runs finished and current of "
               "those the recipes make.")});
  d.addType({s("CasesCandidate"),
             s("{ station: StationRef; ticked: boolean; coverage: number | "
               "null; waveforms: string; hasData: boolean; dataInSpan: "
               "boolean; threeComponents: boolean; channels: string[] }"),
             s("A station offered for a case: coverage is the share of the "
               "span's days with data (null when unknown); waveforms says "
               "the same in words, with the warnings (little of the span, "
               "not all of E, N and Z).")});
  d.addType({s("CasesDetail"),
             s("{ caseId: string; candidates: CasesCandidate[]; withoutData: "
               "number; outsideSpan: number; lacking: boolean }"),
             s("A case's stations: its own first, then the nearest of the "
               "list; what is wrong with the ticked ones.")});
  d.addType({s("CasesStationOrder"),
             s("\"ticked\" | \"distance\" | "
               "\"coverage\""),
             {}});
  d.addType({s("CasesRemoved"),
             s("{ index: number; id: string; name: string; position: number }"),
             s("A case removed in this session, which can be put back.")});
  d.addType({s("CasesEvent"),
             s("{ index?: number; id?: string; time: string | null; lat: "
               "number; lon: number; depthKm?: number | null; magnitude?: "
               "number | null; place?: string }"),
             s("An earthquake; index is its place in the list it came "
               "from.")});
  d.addType({s("CasesHit"),
             s("{ index: number; id: string; time: string | null; lat: "
               "number; lon: number; depthKm: number | null; magnitude: "
               "number | null; place: string; nearestStation: string; "
               "nearestKm: number | null }"),
             s("An earthquake of the catalogue that passes the filters; the "
               "nearest of the filter stations when there are some.")});
  d.addType({s("CasesSearch"),
             s("{ total: number; passing: number; builtIn: boolean; first: "
               "string | null; last: string | null; estimated: boolean; "
               "events: CasesHit[]; unknownStations: string[] }"),
             s("The catalogue's earthquakes that pass the filters, the first "
               "`limit` of them in the order asked for.")});
  d.addType({s("CasesDuplicates"), s("\"skip\" | \"replace\" | \"addAgain\""),
             s("What happens to a chosen earthquake that is already a "
               "case.")});
  d.addType({s("CasesPlanItem"),
             s("{ event: number; case: Case; existingId: string; unknown: "
               "string[]; notes: string[] }"),
             s("A chosen earthquake as it would be added.")});
  d.addType({s("CasesPlan"),
             s("{ items: CasesPlanItem[]; toAdd: Case[]; already: number; "
               "warnings: string[] }"),
             s("What chosen earthquakes would be added as; toAdd is after "
               "the duplicates rule.")});
  d.addType({s("CasesEventStations"),
             s("{ near: StationRef[]; ticked: string[]; within: number; "
               "radiusKm: number }"),
             s("The stations offered for one chosen earthquake, and those "
               "ticked to start with.")});
  d.addType({s("CasesReferencePlan"),
             s("{ case: Case; candidates: StationRef[]; ticked: string[]; "
               "notes: string[] }"),
             s("A reference date as the fields have it: the stations "
               "offered, those ticked, and what is wrong.")});

  d.addEvent({s("cases.removedChanged"),
              s("The cases that can be put back changed."), s("{}")});

  const QString pickParams =
      s("{ events?: number[]; given?: CasesEvent[]; names?: Record<string, "
        "string>; stations?: Record<string, string[]>; spanDays?: number; "
        "nearestN?: number; stationKm?: number; nearStations?: string[]; "
        "nearKm?: number; duplicates?: CasesDuplicates }");

  d.add({s("cases.list"),
         s("The rows of the cases table, in the study's order."), s("{}"),
         s("CasesRow[]")},
        [this](const QJsonObject &) -> Result {
          if (!backend().store()->isOpen())
            return noStudy();
          QJsonArray out;
          for (const CasesRow &r : rows())
            out.append(r.toJson());
          return out;
        });
  d.add({s("cases.detail"),
         s("A case's stations with what the waveform folders hold of each."),
         s("{ id: string; order?: CasesStationOrder }"), s("CasesDetail")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString id = p.string("id");
          const QString order = p.string("order", s("ticked"));
          if (!p.ok())
            return p.error();
          Error e;
          if (!needCase(id, &e))
            return e;
          const CasesStationOrder o =
              order == QLatin1String("distance")   ? CasesStationOrder::Distance
              : order == QLatin1String("coverage") ? CasesStationOrder::Coverage
                                                   : CasesStationOrder::Ticked;
          return detail(id, o)->toJson();
        });
  d.add({s("cases.freeId"), s("The id a new case of this name would get."),
         s("{ name: string }"), s("{ id: string }")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString name = p.string("name");
          if (!p.ok())
            return p.error();
          return QJsonObject{{s("id"), freeCaseId(name)}};
        });
  d.add({s("cases.add"),
         s("Adds cases; one whose id names an existing case replaces its "
           "name, span and stations and keeps its folder. Refused with "
           "cases.staleRuns (details: { count }) unless allowStale."),
         s("{ cases: Case[]; allowStale?: boolean }"), s("string[]")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QJsonArray list = p.array("cases");
          const bool allow = p.boolean("allowStale", false);
          QList<Case> cases;
          Error inner;
          for (const QJsonValue &v : list) {
            Case c;
            if (!fromJson(v.toObject(), &c, &inner))
              p.invalid("cases", inner.message);
            cases << c;
          }
          if (!p.ok())
            return p.error();
          QStringList ids;
          Error e;
          if (!add(cases, allow, &ids, &e))
            return e;
          return jsonStrings(ids);
        });
  d.add({s("cases.edit"),
         s("Changes one case: what is given changes, the rest stays. "
           "stations are codes among the case's candidates, in order. "
           "Refused with cases.staleRuns unless allowStale."),
         s("{ id: string; name?: string; place?: string; time?: string; "
           "lat?: number; lon?: number; depthKm?: number | null; magnitude?: "
           "number | null; stations?: string[]; zone?: ZoneKind; zoneKm?: "
           "number; spanDays?: number; allowStale?: boolean }"),
         s("Case")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString id = p.string("id");
          CasesEdit e;
          if (p.has("name"))
            e.name = p.string("name");
          if (p.has("place"))
            e.place = p.string("place");
          if (p.has("time"))
            e.time = p.time("time");
          if (p.has("lat"))
            e.lat = p.number("lat");
          if (p.has("lon"))
            e.lon = p.number("lon");
          if (params.contains(s("depthKm")))
            e.depthKm = numberFromJson(params.value(s("depthKm")));
          if (params.contains(s("magnitude")))
            e.magnitude = numberFromJson(params.value(s("magnitude")));
          if (p.has("stations"))
            e.stations = p.strings("stations");
          e.zone = zoneFrom(p);
          if (p.has("zoneKm"))
            e.zoneKm = p.number("zoneKm");
          if (p.has("spanDays")) {
            e.spanDays = p.integer("spanDays");
            if (*e.spanDays < 1)
              p.invalid("spanDays", s("at least 1"));
          }
          const bool allow = p.boolean("allowStale", false);
          if (!p.ok())
            return p.error();
          Error err;
          if (!edit(id, e, allow, &err))
            return err;
          return toJson(*backend().store()->study().findCase(id));
        });
  d.add({s("cases.remove"),
         s("Takes cases out of the study; their folders stay on disk, and "
           "cases.restore puts one back until the study is closed."),
         s("{ ids: string[] }"), s("null")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QStringList ids = p.strings("ids");
          if (!p.ok())
            return p.error();
          Error e;
          if (!remove(ids, &e))
            return e;
          return {};
        });
  d.add({s("cases.finishedRuns"),
         s("How many finished runs the cases have: what leaves the tables "
           "when they are removed."),
         s("{ ids: string[] }"), s("{ count: number; names: string[] }")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QStringList ids = p.strings("ids");
          if (!p.ok())
            return p.error();
          if (!backend().store()->isOpen())
            return noStudy();
          QStringList names;
          const int n = finishedRuns(ids, &names);
          return QJsonObject{{s("count"), n}, {s("names"), jsonStrings(names)}};
        });
  d.add({s("cases.removed"),
         s("The cases removed in this session, the last removed first."),
         s("{}"), s("CasesRemoved[]")},
        [this](const QJsonObject &) -> Result {
          QJsonArray out;
          for (int i = 0; i < int(removed_.size()); ++i)
            out.append(QJsonObject{{s("index"), i},
                                   {s("id"), removed_[i].c.id},
                                   {s("name"), removed_[i].c.name},
                                   {s("position"), removed_[i].position}});
          return out;
        });
  d.add({s("cases.restore"),
         s("Puts a removed case back, with its runs; answers its id."),
         s("{ index: number }"), s("{ id: string }")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const int index = p.integer("index");
          if (!p.ok())
            return p.error();
          QString id;
          Error e;
          if (!restore(index, &id, &e))
            return e;
          return QJsonObject{{s("id"), id}};
        });
  d.add({s("cases.duplicate"),
         s("Copies a case under a new id, after it; answers the copy's id."),
         s("{ id: string }"), s("{ id: string }")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString id = p.string("id");
          if (!p.ok())
            return p.error();
          Error e;
          const QString copy = duplicate(id, &e);
          if (copy.isEmpty())
            return e;
          return QJsonObject{{s("id"), copy}};
        });
  d.add({s("cases.setSpan"),
         s("Sets the span of several cases. Refused with cases.staleRuns "
           "unless allowStale."),
         s("{ ids: string[]; days: number; allowStale?: boolean }"), s("null")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QStringList ids = p.strings("ids");
          const int days = p.integer("days");
          const bool allow = p.boolean("allowStale", false);
          if (!p.ok())
            return p.error();
          Error e;
          if (!setSpan(ids, days, allow, &e))
            return e;
          return {};
        });
  d.add({s("cases.applyStationRule"),
         s("Gives each case the nearest n stations within km that have "
           "waveforms in its span (else the nearest whose data is still to "
           "be got). Refused with cases.staleRuns unless allowStale."),
         s("{ ids: string[]; n: number; km: number; allowStale?: boolean }"),
         s("null")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QStringList ids = p.strings("ids");
          const int n = p.integer("n");
          const double km = p.number("km");
          const bool allow = p.boolean("allowStale", false);
          if (!p.ok())
            return p.error();
          Error e;
          if (!applyStationRule(ids, n, km, allow, &e))
            return e;
          return {};
        });
  d.add({s("cases.tickNearest"),
         s("Ticks the three nearest stations with waveforms in the span "
           "that are not ticked yet; cases.noStationWithData when none is "
           "left."),
         s("{ id: string; allowStale?: boolean }"), s("Case")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString id = p.string("id");
          const bool allow = p.boolean("allowStale", false);
          if (!p.ok())
            return p.error();
          Error e;
          if (!tickNearest(id, allow, &e))
            return e;
          return toJson(*backend().store()->study().findCase(id));
        });
  d.add({s("cases.setStationFolder"),
         s("The folder a ticked station's files are read from; an empty "
           "path goes back to the study's waveform folders."),
         s("{ id: string; station: string; path: string }"), s("null")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString id = p.string("id");
          const QString code = p.string("station");
          const QString path = p.string("path");
          if (!p.ok())
            return p.error();
          Error e;
          if (!setStationFolder(id, code, path, &e))
            return e;
          return {};
        });
  d.add({s("cases.waveformRequest"),
         s("What the Data page needs to get the waveforms of these cases: "
           "their stations, the period, and each case's own request."),
         s("{ ids: string[] }"), s("{ args: Record<string, unknown> }")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QStringList ids = p.strings("ids");
          if (!p.ok())
            return p.error();
          Error e;
          const QJsonObject args = waveformRequest(ids, &e);
          if (args.isEmpty())
            return e;
          return QJsonObject{{s("args"), args}};
        });
  d.add({s("cases.reference.plan"),
         s("A reference date as the fields have it: the stations offered, "
           "those ticked (to start with, unless given) and the warnings."),
         s("{ name?: string; time: string; lat?: number; lon?: number; "
           "placeOf?: string; spanDays?: number; ticked?: string[] }"),
         s("CasesReferencePlan")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          CasesReferenceDraft draft;
          draft.name = p.string("name", QString());
          draft.time = p.time("time");
          draft.lat = p.number("lat", defaults::kCentreLat);
          draft.lon = p.number("lon", defaults::kCentreLon);
          draft.placeOf = p.string("placeOf", QString());
          draft.spanDays = p.integer("spanDays", defaults::kSpanDays);
          std::optional<QStringList> ticked;
          if (p.has("ticked"))
            ticked = p.strings("ticked");
          if (!p.ok())
            return p.error();
          if (!backend().store()->isOpen())
            return noStudy();
          return referencePlan(backend().store()->study(), stationList(), draft,
                               ticked)
              .toJson();
        });
  d.add({s("cases.reference.add"),
         s("Adds a reference date (a case with no earthquake) with the "
           "ticked stations; answers its id."),
         s("{ name?: string; time: string; lat?: number; lon?: number; "
           "placeOf?: string; spanDays?: number; ticked: string[] }"),
         s("{ id: string }")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          CasesReferenceDraft draft;
          draft.name = p.string("name", QString());
          draft.time = p.time("time");
          draft.lat = p.number("lat", defaults::kCentreLat);
          draft.lon = p.number("lon", defaults::kCentreLon);
          draft.placeOf = p.string("placeOf", QString());
          draft.spanDays = p.integer("spanDays", defaults::kSpanDays);
          const QStringList ticked = p.strings("ticked");
          if (!p.ok())
            return p.error();
          Error e;
          const QString id = addReference(draft, ticked, &e);
          if (id.isEmpty())
            return e;
          return QJsonObject{{s("id"), id}};
        });
  d.add({s("cases.pick.search"),
         s("The earthquakes of the study's catalogue (or of the built-in "
           "list) that pass the filters, the first `limit` in the order "
           "asked for."),
         s("{ minMagnitude?: number; place?: string; from?: string; to?: "
           "string; maxDepthKm?: number; covered?: boolean; nearStations?: "
           "string[]; nearKm?: number; stationKm?: number; spanDays?: "
           "number; sortBy?: \"time\" | \"magnitude\" | \"depth\" | "
           "\"nearest\" | \"place\"; descending?: boolean; limit?: number }"),
         s("CasesSearch")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const CasesFilter f = filterFrom(p);
          const int limit = p.integer("limit", 500);
          if (!p.ok())
            return p.error();
          if (!backend().store()->isOpen())
            return noStudy();
          Error e;
          const std::vector<analysis::Event> &events = pickingEvents(&e);
          if (!e.code.isEmpty())
            return e;
          const Study &st = backend().store()->study();
          const CasesPickContext ctx = CasesPickContext::of(st);
          const CasesSearch found = search(st, ctx, events, f, false);
          QJsonArray hits;
          for (int i = 0; i < int(found.passing.size()) && i < limit; ++i) {
            const int ev = found.passing[static_cast<size_t>(i)];
            QJsonObject o = eventJson(events[static_cast<size_t>(ev)], ev);
            o.insert(s("nearestStation"),
                     found.nearestCode[static_cast<size_t>(ev)]);
            o.insert(s("nearestKm"),
                     found.byStation
                         ? QJsonValue(found.nearestKm[static_cast<size_t>(ev)])
                         : QJsonValue());
            hits.append(o);
          }
          double lo = 0, hi = 0;
          if (!events.empty()) {
            const auto [a, b] = std::minmax_element(
                events.begin(), events.end(),
                [](const analysis::Event &x, const analysis::Event &y) {
                  return x.epoch < y.epoch;
                });
            lo = a->epoch;
            hi = b->epoch;
          }
          return QJsonObject{
              {s("total"), int(events.size())},
              {s("passing"), int(found.passing.size())},
              {s("builtIn"), st.catalog.isEmpty()},
              {s("first"), events.empty() ? QJsonValue() : jsonTime(utcOf(lo))},
              {s("last"), events.empty() ? QJsonValue() : jsonTime(utcOf(hi))},
              {s("estimated"), ctx.estimated},
              {s("events"), hits},
              {s("unknownStations"), jsonStrings(found.unknown)}};
        });
  // Picks from the params: indices into the study's list, or a list given.
  const auto readPicks = [this](Params &p, std::vector<analysis::Event> *own,
                                const std::vector<analysis::Event> **events,
                                QList<CasesPick> *picks,
                                CasesPlanOptions *o) -> std::optional<Error> {
    *o = planOptions(p);
    const QJsonObject names = p.object("names", {});
    const QJsonObject stations = p.object("stations", {});
    const QStringList near = p.strings("nearStations", {});
    std::vector<int> indices;
    if (p.has("given")) {
      for (const QJsonValue &v : p.array("given")) {
        analysis::Event e;
        if (!eventFromJson(v.toObject(), &e))
          p.invalid("given", s("an event without a valid time"));
        own->push_back(e);
      }
      for (int i = 0; i < int(own->size()); ++i)
        indices.push_back(i);
      *events = own;
      o->given = true;
    } else {
      for (const QJsonValue &v : p.array("events"))
        indices.push_back(v.toInt(-1));
    }
    if (!p.ok())
      return p.error();
    if (!backend().store()->isOpen())
      return noStudy().error();
    const Study &st = backend().store()->study();
    if (!o->given) {
      Error e;
      *events = &pickingEvents(&e);
      if (!e.code.isEmpty())
        return e;
      o->builtIn = st.catalog.isEmpty();
    }
    // The filter stations: resolved as the search resolves them.
    CasesFilter f;
    f.nearStations = near;
    o->filterStations =
        search(st, CasesPickContext{stationList(), {}, {}, {}, false},
               std::vector<analysis::Event>{}, f, o->given)
            .filterStations;
    for (int i : indices) {
      if (i < 0 || i >= int((*events)->size()))
        return Error{errors::kInvalidParams,
                     tr("There is no earthquake %1 in the list.").arg(i),
                     QJsonObject{{s("param"), s("events")}}};
      CasesPick pick;
      pick.event = i;
      const QString key = QString::number(i);
      pick.name = names.value(key).toString();
      if (stations.contains(key))
        pick.stations = stringsFromJson(stations.value(key));
      *picks << pick;
    }
    return std::nullopt;
  };
  d.add({s("cases.pick.plan"),
         s("What chosen earthquakes would be added as: names, stations, "
           "notes and warnings. events are indices into the study's list "
           "(cases.pick.search); given is a list of its own (the map's "
           "picks). names and stations are keyed by index."),
         pickParams, s("CasesPlan")},
        [this, readPicks](const QJsonObject &params) -> Result {
          Params p(params);
          std::vector<analysis::Event> own;
          const std::vector<analysis::Event> *events = nullptr;
          QList<CasesPick> picks;
          CasesPlanOptions o;
          if (const auto e = readPicks(p, &own, &events, &picks, &o))
            return fail(*e);
          const Study &st = backend().store()->study();
          return plan(st, CasesPickContext::of(st), *events, picks, o).toJson();
        });
  d.add({s("cases.pick.add"),
         s("Adds chosen earthquakes as cases, as cases.pick.plan says; "
           "answers the ids added or replaced. Refused with "
           "cases.staleRuns unless allowStale."),
         s("{ events?: number[]; given?: CasesEvent[]; names?: "
           "Record<string, string>; stations?: Record<string, string[]>; "
           "spanDays?: number; nearestN?: number; stationKm?: number; "
           "nearStations?: string[]; nearKm?: number; duplicates?: "
           "CasesDuplicates; allowStale?: boolean }"),
         s("string[]")},
        [this, readPicks](const QJsonObject &params) -> Result {
          Params p(params);
          const bool allow = p.boolean("allowStale", false);
          std::vector<analysis::Event> own;
          const std::vector<analysis::Event> *events = nullptr;
          QList<CasesPick> picks;
          CasesPlanOptions o;
          if (const auto e = readPicks(p, &own, &events, &picks, &o))
            return fail(*e);
          const Study &st = backend().store()->study();
          const CasesPlan pl =
              plan(st, CasesPickContext::of(st), *events, picks, o);
          if (pl.toAdd.isEmpty())
            return Result::fail(s("cases.allPresent"),
                                tr("Nothing to add: every chosen earthquake "
                                   "is a case already, or none is chosen."));
          QStringList ids;
          Error e;
          if (!add(pl.toAdd, allow, &ids, &e))
            return e;
          return jsonStrings(ids);
        });
  d.add({s("cases.addEvents"),
         s("Adds earthquakes picked elsewhere (the map) as cases with their "
           "default names, span and stations; those already in the study "
           "are left out. Answers the ids added."),
         s("{ events: CasesEvent[]; spanDays?: number; nearestN?: number; "
           "stationKm?: number }"),
         s("string[]")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QJsonArray list = p.array("events");
          CasesPlanOptions o;
          o.spanDays = p.integer("spanDays", defaults::kSpanDays);
          o.nearestN = p.integer("nearestN", 3);
          o.stationKm = p.number("stationKm", defaults::kStationRadiusKm);
          std::vector<analysis::Event> events;
          for (const QJsonValue &v : list) {
            analysis::Event e;
            if (eventFromJson(v.toObject(), &e))
              events.push_back(e);
          }
          if (!p.ok())
            return p.error();
          QStringList ids;
          Error e;
          if (!addEvents(events, o, &ids, &e))
            return e;
          return jsonStrings(ids);
        });
}

void CasesService::installInputs(Dispatcher &d) {
  d.addType({s("CasesBuiltInList"),
             s("{ count: number; minMagnitude: number; first: string | null; "
               "last: string | null; updated: string | null; refreshed: "
               "boolean }"),
             s("The built-in list of large earthquakes (dates as "
               "YYYY-MM-DD).")});
  d.addType({s("CasesCatalogFacts"),
             s("{ ok: boolean; events: number; first: string | null; last: "
               "string | null; floor: number; sparse: boolean }"),
             s("What a catalogue file holds: how many events over which days, "
               "and how far down its magnitudes go; sparse: too thin for the "
               "indicators and the calibration.")});
  d.addType({s("CasesWaveRoot"),
             s("{ id: string; path: string; absolutePath: string; exists: "
               "boolean; unavailable: boolean }"),
             s("A waveform folder; unavailable: there but holding nothing "
               "now (a drive not connected?).")});
  d.addType({s("CasesScanState"),
             s("{ running: boolean; jobId: number | null; status: string; "
               "detail: string; stoppedByUser: boolean; unavailable: "
               "string[] }"),
             s("The scan of the waveform folders.")});
  d.addType({s("CasesInputs"),
             s("{ catalog: string; catalogPath: string; builtIn: boolean; "
               "lostCatalog: boolean; utcOffsetHours: number; builtInList: "
               "CasesBuiltInList; facts: CasesCatalogFacts | null; "
               "stationList: string; stationListPath: string; waveRoots: "
               "CasesWaveRoot[]; extraStations: ExtraStation[]; "
               "stationsFound: number; foldersLost: number; skippedFiles: "
               "number; indexedFiles: number; pendingCoverage: number; "
               "estimatedFiles: number; scan: CasesScanState }"),
             s("The study's inputs and what the waveform folders were found "
               "to hold.")});
  d.addType({s("CasesRootsAdded"),
             s("{ added: string[]; covered: string[]; replaced: string[] }"),
             s("Folders added; those a listed folder already holds; listed "
               "ones that a new folder holds and that left the list.")});
  d.addType({s("CasesWaveStation"),
             s("{ code: string; network: string; channels: string[]; rates: "
               "number[]; first: string | null; last: string | null; days: "
               "number; files: number; coverageKnown: boolean; "
               "extentEstimated: boolean; mixedRates: boolean; sharedFiles: "
               "boolean; otherFolders: string[]; coordinates: \"list\" | "
               "\"stationxml\" | \"typed\" | \"unknown\" }"),
             s("A station the waveform folders hold, and where its "
               "coordinates come from.")});
  d.addType({s("CasesSkippedFile"), s("{ path: string; why: string }"), {}});
  d.addType({s("CasesCatalogQuery"),
             s("{ serviceUrl: string; from: string | null; to: string | "
               "null; minLat: number; maxLat: number; minLon: number; maxLon: "
               "number; minMagnitude: number }"),
             s("A request to an FDSN event service.")});
  d.addType({s("CasesEventService"),
             s("{ id: string; name: string; url: string }"),
             {}});
  d.addType({s("CasesDiskKind"),
             s("\"result\" | \"working\" | \"failed\" | \"calibration\" | "
               "\"unpacked\" | \"orphan\""),
             {}});
  d.addType({s("CasesDiskItem"),
             s("{ path: string; kind: CasesDiskKind; caseName: string; "
               "station: string; tool: string; recipeName: string; bytes: "
               "number; leftover: boolean; live: boolean }"),
             s("A run folder of the study and what it takes; leftover: can "
               "go without losing a finished result; live: a run is using "
               "it.")});
  d.addType({s("CasesCoverage"),
             s("{ stations: { code: string; lat: number; lon: number }[]; "
               "without: string[]; source: string; considered: number; "
               "covered: number; time: (string | null)[]; lat: number[]; "
               "lon: number[]; magnitude: number[]; inside: boolean[] }"),
             s("What the stations cover: the earthquakes of the catalogue at "
               "or above the magnitude, as columns, and whether each lies "
               "within the radius of a station.")});

  d.addEvent({s("cases.scanChanged"),
              s("The scan of the waveform folders moved, or ended."),
              s("{ scan: CasesScanState }")});
  d.addEvent({s("cases.inputs.catalogFetched"),
              s("A catalogue download ended; when ok the file is the "
                "study's catalogue, unless it went to a folder of the "
                "caller's. path: the file written, when one was."),
              s("{ jobId: number; ok: boolean; text: string; path?: string }")});
  d.addEvent({s("cases.inputs.builtInRefreshed"),
              s("A refresh of the built-in station and earthquake lists "
                "ended."),
              s("{ jobId: number; ok: boolean; text: string }")});

  d.add({s("cases.inputs.get"),
         s("The study's inputs: the catalogue, the station list, the "
           "waveform folders and what they hold, the scan."),
         s("{}"), s("CasesInputs")},
        [this](const QJsonObject &) -> Result {
          if (!backend().store()->isOpen())
            return noStudy();
          return inputs();
        });
  d.add({s("cases.inputs.setCatalog"),
         s("Makes a file the study's catalogue; an empty path goes back to "
           "the built-in list."),
         s("{ path: string }"), s("null")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString path = p.string("path");
          if (!p.ok())
            return p.error();
          Error e;
          if (!setCatalog(path, &e))
            return e;
          return {};
        });
  d.add({s("cases.inputs.catalogFacts"),
         s("What a catalogue file holds, before it is taken."),
         s("{ path: string; utcOffsetHours?: number }"),
         s("CasesCatalogFacts")},
        [](const QJsonObject &params) -> Result {
          Params p(params);
          const QString path = p.string("path");
          const double hours = p.number("utcOffsetHours", 0.0);
          if (!p.ok())
            return p.error();
          return catalogFacts(path, hours).toJson();
        });
  d.add({s("cases.inputs.setUtcOffset"),
         s("How many hours the catalogue's times are ahead of UTC. With "
           "earthquake cases in the study this moves them to the same "
           "events read anew: refused with cases.inputs.shiftsCases "
           "(details: { cases, hours }) unless allowShift. lost: cases not "
           "found at the shifted time, which keep their time."),
         s("{ hours: number; allowShift?: boolean }"), s("{ lost: number }")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const double hours = p.number("hours");
          const bool allow = p.boolean("allowShift", false);
          if (!p.ok())
            return p.error();
          int lost = 0;
          Error e;
          if (!setUtcOffset(hours, allow, &lost, &e))
            return e;
          return QJsonObject{{s("lost"), lost}};
        });
  d.add({s("cases.inputs.setup"),
         s("The setup dialog's choices at once: the catalogue (empty: the "
           "built-in list) with its offset, and the waveform folders as the "
           "list is to be."),
         s("{ catalog: string; utcOffsetHours?: number; folders: string[] }"),
         s("null")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString catalog = p.string("catalog");
          const double hours = p.number("utcOffsetHours", 0.0);
          const QStringList folders = p.strings("folders");
          if (!p.ok())
            return p.error();
          Error e;
          if (!applySetup(catalog, hours, folders, &e))
            return e;
          return {};
        });
  d.add({s("cases.inputs.addWaveRoots"),
         s("Adds waveform folders (none twice, none inside another) and "
           "scans them."),
         s("{ paths: string[] }"), s("CasesRootsAdded")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QStringList paths = p.strings("paths");
          if (!p.ok())
            return p.error();
          Study::RootsAdded r;
          Error e;
          if (!addWaveRoots(paths, &r, &e))
            return e;
          return QJsonObject{{s("added"), jsonStrings(r.added)},
                             {s("covered"), jsonStrings(r.covered)},
                             {s("replaced"), jsonStrings(r.replaced)}};
        });
  d.add({s("cases.inputs.removeWaveRoot"),
         s("Takes a waveform folder out of the study (nothing on disk is "
           "deleted) and out of the index."),
         s("{ id: string }"), s("null")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString id = p.string("id");
          if (!p.ok())
            return p.error();
          Error e;
          if (!removeWaveRoot(id, &e))
            return e;
          return {};
        });
  d.add({s("cases.inputs.moveWaveRoot"),
         s("A waveform folder now lives elsewhere (another drive); files "
           "that did not change are not read again."),
         s("{ id: string; path: string }"), s("null")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString id = p.string("id");
          const QString path = p.string("path");
          if (!p.ok())
            return p.error();
          Error e;
          if (!moveWaveRoot(id, path, &e))
            return e;
          return {};
        });
  d.add(
      {s("cases.inputs.waveStations"),
       s("The stations the waveform folders hold, one row each."), s("{}"),
       s("CasesWaveStation[]")},
      [this](const QJsonObject &) -> Result {
        if (!backend().store()->isOpen())
          return noStudy();
        const Study &st = backend().store()->study();
        std::vector<analysis::Station> listed;
        try {
          listed = analysis::loadStations(st.stationListPath());
        } catch (const std::exception &) {
          listed.clear();
        }
        QJsonArray out;
        for (const study::WaveStation &w :
             WaveIndex::shared(st.dir)->stations()) {
          QString from = s("unknown");
          for (const analysis::Station &x : listed)
            if (x.code.compare(w.code, Qt::CaseInsensitive) == 0)
              from = s("list");
          if (from == QLatin1String("unknown"))
            for (const study::ExtraStation &e : st.extraStations)
              if (e.code.compare(w.code, Qt::CaseInsensitive) == 0)
                from = e.source == QLatin1String("stationxml") ? s("stationxml")
                                                               : s("typed");
          QJsonArray rates;
          for (double r : w.rates)
            rates.append(r);
          out.append(QJsonObject{
              {s("code"), w.code},
              {s("network"), w.network},
              {s("channels"), jsonStrings(w.channels)},
              {s("rates"), rates},
              {s("first"),
               w.first > 0 ? jsonTime(utcOf(w.first)) : QJsonValue()},
              {s("last"), w.last > 0 ? jsonTime(utcOf(w.last)) : QJsonValue()},
              {s("days"), w.days},
              {s("files"), w.files},
              {s("coverageKnown"), w.coverageKnown},
              {s("extentEstimated"), w.extentEstimated},
              {s("mixedRates"), w.mixedRates},
              {s("sharedFiles"), w.sharedFiles},
              {s("otherFolders"), jsonStrings(w.otherFolders)},
              {s("coordinates"), from}});
        }
        return out;
      });
  d.add({s("cases.inputs.skippedFiles"),
         s("The files of the waveform folders that are not used, and why."),
         s("{}"), s("CasesSkippedFile[]")},
        [this](const QJsonObject &) -> Result {
          if (!backend().store()->isOpen())
            return noStudy();
          const Study &st = backend().store()->study();
          QJsonArray out;
          for (const study::SkippedFile &f :
               WaveIndex::shared(st.dir)->skipped())
            out.append(QJsonObject{
                {s("path"), QDir(st.waveRootPath(f.rootId)).filePath(f.rel)},
                {s("why"), f.why}});
          return out;
        });
  d.add({s("cases.inputs.setStationCoordinates"),
         s("Coordinates of a station the station list lacks, typed in."),
         s("{ code: string; network?: string; lat: number; lon: number }"),
         s("null")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString code = p.string("code");
          const QString network = p.string("network", QString());
          const double lat = p.number("lat");
          const double lon = p.number("lon");
          if (!p.ok())
            return p.error();
          Error e;
          if (!setStationCoordinates(code, network, lat, lon, &e))
            return e;
          return {};
        });
  d.add({s("cases.inputs.addStationXml"),
         s("Station coordinates from a StationXML file; with onlyIndexed, "
           "only of the stations the waveform folders hold."),
         s("{ path: string; onlyIndexed?: boolean }"),
         s("{ taken: number; read: number }")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString path = p.string("path");
          const bool only = p.boolean("onlyIndexed", false);
          if (!p.ok())
            return p.error();
          int taken = 0, read = 0;
          Error e;
          if (!addStationXml(path, only, &taken, &read, &e))
            return e;
          return QJsonObject{{s("taken"), taken}, {s("read"), read}};
        });
  d.add({s("cases.inputs.setStationList"),
         s("The station list of the study; an empty path: the built-in AFAD "
           "list."),
         s("{ path: string }"), s("null")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString path = p.string("path");
          if (!p.ok())
            return p.error();
          Error e;
          if (!setStationList(path, &e))
            return e;
          return {};
        });
  d.add({s("cases.inputs.relocate"),
         s("An input of the study that is not on disk was found elsewhere: "
           "every missing input that moved with it is rewritten. Answers "
           "how many paths changed."),
         s("{ oldPath: string; newPath: string }"), s("{ changed: number }")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString from = p.string("oldPath");
          const QString to = p.string("newPath");
          if (!p.ok())
            return p.error();
          Error e;
          const int n = relocate(from, to, &e);
          if (n < 0)
            return e;
          return QJsonObject{{s("changed"), n}};
        });
  d.add({s("cases.inputs.fetchProposal"),
         s("What the catalogue download proposes for the study's cases, and "
           "the services offered by name."),
         s("{}"),
         s("{ query: CasesCatalogQuery; services: CasesEventService[] }")},
        [this](const QJsonObject &) -> Result {
          QJsonArray services;
          for (const study::EventService &x : study::eventServices())
            services.append(QJsonObject{
                {s("id"), x.id}, {s("name"), x.name}, {s("url"), x.url}});
          return QJsonObject{{s("query"), toJson(proposedFetch())},
                             {s("services"), services}};
        });
  d.add({s("cases.inputs.fetchCatalog"),
         s("Downloads a catalogue as a job: into the study folder, where "
           "it becomes the study's catalogue, or into dir, which needs no "
           "study and changes none. cases.inputs.catalogFetched says how "
           "it ended."),
         s("{ query: CasesCatalogQuery; serviceId?: string; dir?: string }"),
         s("{ jobId: number }")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QJsonObject q = p.object("query");
          const QString service = p.string("serviceId", s("fdsn"));
          const QString dir = p.string("dir", QString());
          if (!p.ok())
            return p.error();
          Params qp(q);
          study::CatalogQuery query;
          query.serviceUrl = qp.string("serviceUrl");
          query.from = qp.time("from");
          query.to = qp.time("to");
          query.minLat = qp.number("minLat");
          query.maxLat = qp.number("maxLat");
          query.minLon = qp.number("minLon");
          query.maxLon = qp.number("maxLon");
          query.minMagnitude = qp.number("minMagnitude", 0.0);
          if (!qp.ok())
            return qp.error();
          Error e;
          Job *job = fetchCatalog(query, service, &e, {}, dir);
          if (!job)
            return e;
          return QJsonObject{{s("jobId"), double(job->id())}};
        });
  d.add({s("cases.inputs.refreshBuiltIn"),
         s("Brings the built-in station and earthquake lists up to date as "
           "a job; cases.inputs.builtInRefreshed says how it ended."),
         s("{}"), s("{ jobId: number }")},
        [this](const QJsonObject &) -> Result {
          Error e;
          Job *job = refreshBuiltIn(&e);
          if (!job)
            return e;
          return QJsonObject{{s("jobId"), double(job->id())}};
        });
  d.addAsync({s("cases.disk.list"),
              s("The study's run folders and what each takes, measured off "
                "the main thread; freeBytes of the study's disk (-1 when "
                "unknown)."),
              s("{}"), s("{ items: CasesDiskItem[]; freeBytes: number }")},
             [this](const QJsonObject &, Dispatcher::Done done) {
               if (!backend().store()->isOpen()) {
                 done(noStudy());
                 return;
               }
               measureDisk([done](const QList<study::DiskItem> &items,
                                  qint64 freeBytes) {
                 QJsonArray out;
                 for (const study::DiskItem &i : items)
                   out.append(toJson(i));
                 done(QJsonObject{{s("items"), out},
                                  {s("freeBytes"), double(freeBytes)}});
               });
             });
  d.add({s("cases.disk.cleanUp"),
         s("Removes those of the folders that are, looked at again now, "
           "leftovers and not in use; answers the bytes freed."),
         s("{ paths: string[] }"), s("{ freed: number; failed: string[] }")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QStringList paths = p.strings("paths");
          if (!p.ok())
            return p.error();
          QStringList failed;
          Error e;
          if (!needOpen(&e))
            return e;
          const qint64 freed = cleanUpDisk(paths, &failed, &e);
          return QJsonObject{{s("freed"), double(freed)},
                             {s("failed"), jsonStrings(failed)}};
        });
  d.addAsync(
      {s("cases.coverage"),
       s("What stations cover: those the waveform folders hold "
         "(\"waveforms\"), those ticked in any case (\"cases\"), or the "
         "codes given; the catalogue's earthquakes at or above minMagnitude "
         "within radiusKm of one of them. Reads the catalogue off the main "
         "thread."),
       s("{ which?: \"waveforms\" | \"cases\"; stations?: string[]; "
         "radiusKm?: number; minMagnitude?: number }"),
       s("CasesCoverage")},
      [this](const QJsonObject &params, Dispatcher::Done done) {
        Params p(params);
        const QString which = p.string("which", s("waveforms"));
        const QStringList chosen = p.strings("stations", {});
        const double km = p.number("radiusKm", 150.0);
        const double minMag = p.number("minMagnitude", 5.0);
        if (!p.ok()) {
          done(p.error());
          return;
        }
        if (!backend().store()->isOpen()) {
          done(noStudy());
          return;
        }
        const Study st = backend().store()->study();
        QStringList without;
        QList<CasesCoverageStation> stations;
        if (!chosen.isEmpty()) {
          for (const CasesCoverageStation &x :
               coverageStationsWithWaveforms(st, &without))
            if (chosen.contains(x.code))
              stations << x;
        } else if (which == QLatin1String("cases")) {
          stations = coverageStationsOfCases(st);
        } else {
          stations = coverageStationsWithWaveforms(st, &without);
        }
        struct Loaded {
          std::vector<analysis::Event> events;
          QString source;
        };
        const auto loaded = std::make_shared<Loaded>();
        QThread *worker = QThread::create([st, loaded] {
          loaded->events = coverageEvents(st, &loaded->source);
        });
        connect(worker, &QThread::finished, this,
                [loaded, stations, without, km, minMag, done] {
                  const CasesCoverageResult r =
                      stationCoverage(loaded->events, stations, km, minMag);
                  QJsonArray list, time, lat, lon, mag, inside;
                  for (const CasesCoverageStation &x : stations)
                    list.append(QJsonObject{{s("code"), x.code},
                                            {s("lat"), x.lat},
                                            {s("lon"), x.lon}});
                  for (bool in : {true, false})
                    for (int i : in ? r.covered : r.missed) {
                      const analysis::Event &e =
                          loaded->events[static_cast<size_t>(i)];
                      time.append(jsonTime(utcOf(e.epoch)));
                      lat.append(e.lat);
                      lon.append(e.lon);
                      mag.append(e.mag);
                      inside.append(in);
                    }
                  done(QJsonObject{{s("stations"), list},
                                   {s("without"), jsonStrings(without)},
                                   {s("source"), loaded->source},
                                   {s("considered"), r.considered()},
                                   {s("covered"), int(r.covered.size())},
                                   {s("time"), time},
                                   {s("lat"), lat},
                                   {s("lon"), lon},
                                   {s("magnitude"), mag},
                                   {s("inside"), inside}});
                });
        connect(worker, &QThread::finished, worker, &QObject::deleteLater);
        worker->start();
      });

  d.add({s("cases.scan.state"),
         s("How the scan of the waveform folders stands."), s("{}"),
         s("CasesScanState")},
        [this](const QJsonObject &) { return Result(scanState()); });
  d.add({s("cases.scan.start"),
         s("Scans the waveform folders (only new or changed files are "
           "read). With forgetEmpty, folders that are there but hold "
           "nothing lose what the index knew of them."),
         s("{ forgetEmpty?: boolean }"), s("{ jobId: number | null }")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const bool forget = p.boolean("forgetEmpty", false);
          if (!p.ok())
            return p.error();
          if (!backend().store()->isOpen())
            return noStudy();
          scan_->start(forget);
          const quint64 id = scan_->jobId();
          return QJsonObject{
              {s("jobId"), id ? QJsonValue(double(id)) : QJsonValue()}};
        });
  d.add({s("cases.scan.startIfChanged"),
         s("Scans the folders that were never scanned or changed since, "
           "and takes up an exact scan that was cut short; nothing "
           "otherwise."),
         s("{}"), s("CasesScanState")},
        [this](const QJsonObject &) -> Result {
          if (!backend().store()->isOpen())
            return noStudy();
          scanIfChanged();
          return scanState();
        });
  d.add({s("cases.scan.stop"), s("Stops the scan; what it has read is kept."),
         s("{}"), s("null")},
        [this](const QJsonObject &) {
          scan_->cancel();
          return Result();
        });
}

} // namespace skg::api
