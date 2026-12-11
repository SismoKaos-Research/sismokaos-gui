#include "api/featuresservice.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSettings>
#include <QTextStream>
#include <QThread>
#include <QTimeZone>

#include <algorithm>
#include <cmath>
#include <stdexcept>

#include "api/backend.h"
#include "api/convert.h"
#include "api/dispatcher.h"
#include "api/jobsservice.h"
#include "fx/calibrate.h"
#include "fx/csv.h"
#include "fx/engine.h"
#include "fx/features.h"
#include "fx/npy.h"
#include "fx/preprocess.h"
#include "jobs/taskjob.h"
#include "study/runinfo.h"
#include "study/runs.h"
#include "study/store.h"
#include "study/waveindex.h"

namespace skg::api {

namespace {

QString s(const char *text) { return QString::fromLatin1(text); }

// The texts keep the contexts of the pages they were written for, so their
// translations stay with them.
struct FeaturesWidgetText {
  Q_DECLARE_TR_FUNCTIONS(skg::FeaturesWidget)
};
struct ResultsPaneText {
  Q_DECLARE_TR_FUNCTIONS(skg::ResultsPane)
};
struct PreviewPaneText {
  Q_DECLARE_TR_FUNCTIONS(skg::PreviewPane)
};

const QString kSettingsData = QStringLiteral("features/dataDir");
const QString kSettingsOut = QStringLiteral("features/outDir");
const QString kSettingsConfig = QStringLiteral("features/configPath");
const QString kSettingsCalibration = QStringLiteral("features/calibrationFile");

QJsonArray numbers(const std::vector<double> &v) {
  QJsonArray a;
  for (double x : v)
    a.append(jsonNumber(x));
  return a;
}

fx::Band bandFromJson(const QJsonObject &o, const fx::Band &start) {
  fx::Band b = start;
  if (o.contains(s("name")))
    b.name = o.value(s("name")).toString().trimmed();
  if (o.contains(s("freqmin")))
    b.freqmin = o.value(s("freqmin")).toDouble();
  if (o.contains(s("freqmax")))
    b.freqmax = o.value(s("freqmax")).toDouble();
  if (o.contains(s("fs")))
    b.fs = o.value(s("fs")).toDouble();
  if (o.contains(s("winSec")))
    b.winSec = o.value(s("winSec")).toInt();
  if (o.contains(s("stepSec")))
    b.stepSec = o.value(s("stepSec")).toInt();
  if (o.contains(s("staSec")))
    b.staSec = o.value(s("staSec")).toDouble();
  if (o.contains(s("ltaSec")))
    b.ltaSec = o.value(s("ltaSec")).toInt();
  if (o.contains(s("splitHz"))) {
    const QJsonValue v = o.value(s("splitHz"));
    if (v.isNull())
      b.spectralSplitHz.reset();
    else
      b.spectralSplitHz = v.toDouble();
  }
  return b;
}

} // namespace

// ---- JSON forms ----

QJsonObject FeaturesRecipeState::toJson() const {
  return {{s("recipeId"), recipeId},
          {s("recipeName"), recipeName},
          {s("revision"), revision},
          {s("toRun"), toRun},
          {s("cell"), cell.isEmpty() ? QJsonValue() : QJsonValue(cell)},
          {s("running"), running}};
}

QJsonObject FeaturesPreview::toJson() const {
  return {{s("fs"), fs},
          {s("start"), jsonTime(QDateTime::fromMSecsSinceEpoch(
                           qint64(startEpoch * 1000.0), QTimeZone::utc()))},
          {s("freqmin"), freqmin},
          {s("freqmax"), freqmax},
          {s("e"), numbers(e)},
          {s("n"), numbers(n)},
          {s("z"), numbers(z)}};
}

QJsonObject FeaturesColumns::toJson() const {
  return {{s("chaos"), jsonStrings(chaos)},
          {s("stats"), jsonStrings(stats)},
          {s("cross"), jsonStrings(cross)}};
}

QJsonObject FeaturesResultFile::toJson() const {
  return {{s("name"), name}, {s("path"), path}, {s("bytes"), double(bytes)}};
}

QJsonObject FeaturesResult::toJson() const {
  QJsonArray r;
  for (const QStringList &row : rows)
    r.append(jsonStrings(row));
  return {{s("kind"), table ? s("table") : s("text")},
          {s("summary"), summary},
          {s("columns"), jsonStrings(columns)},
          {s("rows"), r},
          {s("totalRows"), totalRows},
          {s("text"), text}};
}

// ---- the service ----

FeaturesService::FeaturesService(Backend &backend) : Service(backend) {}

FeaturesService::~FeaturesService() {
  // A preview still going on ends at its next look at the flag.
  if (previewStop_)
    previewStop_->store(true);
}

QSettings *FeaturesService::settings() const { return backend().qsettings(); }

void FeaturesService::emitChanged() {
  emit changed();
  emitEvent(s("features.changed"));
}

void FeaturesService::emitRun() {
  emit runChanged();
  emitEvent(s("features.runChanged"),
            {{s("jobId"),
              running_ ? QJsonValue(double(running_->id())) : QJsonValue()}});
}

const fx::Config &FeaturesService::config() {
  if (!config_) {
    const QString path = configPath();
    config_ = !path.isEmpty() && QFileInfo::exists(path)
                  ? fx::Config::load(path)
                  : fx::Config();
    // The folders are kept apart.
    config_->dataDir.clear();
    config_->outputRoot.clear();
    config_->calibrationFile.clear();
    config_->bandFilter.clear();
    config_->inputFiles.clear();
  }
  return *config_;
}

void FeaturesService::setConfig(const fx::Config &cfg) {
  config_ = cfg;
  emitChanged();
}

void FeaturesService::addBand() {
  fx::Config cfg = config();
  fx::Band b;
  b.freqmin = cfg.freqmin;
  b.freqmax = cfg.freqmax;
  b.fs = cfg.fs;
  b.winSec = cfg.winSec;
  b.stepSec = cfg.stepSec;
  b.staSec = cfg.staSec;
  b.ltaSec = cfg.ltaSec;
  cfg.bands << b;
  setConfig(cfg);
}

bool FeaturesService::setBand(int index, const fx::Band &band, Error *error) {
  fx::Config cfg = config();
  if (index < 0 || index >= cfg.bands.size()) {
    if (error)
      *error = Error{errors::kInvalidParams, tr("no such band"),
                     QJsonObject{{s("param"), s("index")}}};
    return false;
  }
  cfg.bands[index] = band;
  setConfig(cfg);
  return true;
}

void FeaturesService::removeBands(const QList<int> &indices) {
  fx::Config cfg = config();
  QList<int> sorted = indices;
  std::sort(sorted.begin(), sorted.end(), std::greater<int>());
  for (int r : sorted)
    if (r >= 0 && r < cfg.bands.size())
      cfg.bands.removeAt(r);
  setConfig(cfg);
}

QString FeaturesService::dataDir() const {
  return settings()->value(kSettingsData).toString();
}
QString FeaturesService::outDir() const {
  return settings()->value(kSettingsOut).toString();
}
QString FeaturesService::configPath() const {
  return settings()->value(kSettingsConfig).toString();
}
QString FeaturesService::calibrationFile() const {
  return settings()->value(kSettingsCalibration).toString();
}

void FeaturesService::setDataDir(const QString &dir) {
  settings()->setValue(kSettingsData, dir);
  if (outDir().isEmpty() && !dir.isEmpty())
    settings()->setValue(kSettingsOut,
                         QDir(dir).filePath(QStringLiteral("results")));
  emitChanged();
}

void FeaturesService::setOutDir(const QString &dir) {
  settings()->setValue(kSettingsOut, dir);
  emitChanged();
  emit resultsChanged(dir);
  emitEvent(s("features.resultsChanged"), {{s("dir"), dir}});
}

void FeaturesService::setCalibrationFile(const QString &path) {
  settings()->setValue(kSettingsCalibration, path);
  emitChanged();
}

void FeaturesService::setReuseCalibration(bool on) {
  reuseCalibration_ = on;
  emitChanged();
}

void FeaturesService::setBandFilter(const QString &names) {
  bandFilter_ = names;
  emitChanged();
}

bool FeaturesService::loadConfig(const QString &path, Error *error) {
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly)) {
    if (error)
      *error = Error{s("features.unreadable"),
                     FeaturesWidgetText::tr("Cannot read %1.").arg(path),
                     {}};
    return false;
  }
  const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
  if (!doc.isObject()) {
    if (error)
      *error =
          Error{s("features.notObject"),
                FeaturesWidgetText::tr("%1 is not a JSON object.").arg(path),
                {}};
    return false;
  }
  fx::Config cfg = fx::Config::fromJson(doc.object());
  cfg.dataDir.clear();
  cfg.outputRoot.clear();
  cfg.calibrationFile.clear();
  cfg.bandFilter.clear();
  cfg.inputFiles.clear();
  config_ = cfg;
  settings()->setValue(kSettingsConfig, path);
  emitChanged();
  return true;
}

bool FeaturesService::saveConfig(const QString &pathIn, QString *saved,
                                 Error *error) {
  const QString path = pathIn.isEmpty() ? configPath() : pathIn;
  if (path.isEmpty()) {
    if (error)
      *error = Error{
          s("features.noPath"), FeaturesWidgetText::tr("Save the config"), {}};
    return false;
  }
  if (!config().save(path)) {
    if (error)
      *error = Error{s("features.writeFailed"),
                     FeaturesWidgetText::tr("Cannot write %1.").arg(path),
                     {}};
    return false;
  }
  settings()->setValue(kSettingsConfig, path);
  if (saved)
    *saved = path;
  emitChanged();
  return true;
}

QJsonObject FeaturesService::state() {
  return {{s("dataDir"), dataDir()},
          {s("outDir"), outDir()},
          {s("configPath"), configPath()},
          {s("calibrationFile"), calibrationFile()},
          {s("reuseCalibration"), reuseCalibration_},
          {s("bandFilter"), bandFilter_},
          {s("config"), config().toJson()},
          {s("running"),
           running_ ? QJsonValue(double(running_->id())) : QJsonValue()}};
}

// ---- the study ----

bool FeaturesService::applyCase(const QString &caseId, const QString &station,
                                Error *error) {
  const study::StudyStore *store = backend().store();
  if (!store->isOpen()) {
    if (error)
      *error = noStudy().error();
    return false;
  }
  const study::Study &st = store->study();
  const study::Case *c = caseId.isEmpty() ? nullptr : st.findCase(caseId);
  if (!caseId.isEmpty() && !c) {
    if (error)
      *error =
          Error{errors::kNotFound, tr("There is no case %1.").arg(caseId), {}};
    return false;
  }
  const study::StationRef *ref = nullptr;
  if (c)
    for (const study::StationRef &x : c->stations)
      if (x.code == station)
        ref = &x;
  fx::Config cfg = config();
  // A study with no catalog of its own leaves the page's catalog alone:
  // the built-in list of large earthquakes cannot calibrate anything.
  if (!st.catalog.isEmpty())
    cfg.calibration.catalog = st.catalogPath();
  if (ref) {
    cfg.station = ref->code;
    cfg.calibration.stationLat = ref->lat;
    cfg.calibration.stationLon = ref->lon;
    const QString dir = st.dataDirFor(*ref);
    if (dataDir() != dir)
      settings()->setValue(kSettingsData, dir);
  }
  // The period read is the case's span, as a run of the recipe reads it:
  // [span start, the event).
  if (c) {
    cfg.startEpoch = double(c->spanStart().toSecsSinceEpoch());
    cfg.endEpoch = double(c->time.toSecsSinceEpoch());
  }
  setConfig(cfg);
  return true;
}

QVariantMap FeaturesService::recipeSettings() {
  fx::Config cfg = config();
  cfg.dataDir.clear();
  cfg.outputRoot.clear();
  cfg.calibrationFile.clear();
  cfg.calibration.catalog.clear(); // a run uses the study's
  cfg.calibration.stationCoords.clear();
  cfg.calibration.stationLat.reset();
  cfg.calibration.stationLon.reset();
  // A run reads its case's span.
  cfg.startEpoch.reset();
  cfg.endEpoch.reset();
  return {{QStringLiteral("config_json"),
           QString::fromUtf8(
               QJsonDocument(cfg.toJson()).toJson(QJsonDocument::Indented))}};
}

const study::Recipe *FeaturesService::recipe() const {
  const study::StudyStore *store = backend().store();
  if (!store->isOpen())
    return nullptr;
  for (const study::Recipe &r : store->study().recipes)
    if (r.tool == study::kToolFeatures)
      return &r;
  return nullptr;
}

FeaturesRecipeState FeaturesService::recipeState(const QString &caseId,
                                                 const QString &station) const {
  FeaturesRecipeState out;
  const study::Recipe *r = recipe();
  if (!r)
    return out;
  out.recipeId = r->id;
  out.recipeName = r->name;
  out.revision = r->revision;
  const study::Study &st = backend().store()->study();
  for (const study::Case &c : st.cases)
    for (const study::StationRef &x : c.stations) {
      const study::CellState state = study::cellOf(st, c, x.code, *r).state;
      out.toRun +=
          state == study::CellState::Missing || state == study::CellState::Stale
              ? 1
              : 0;
    }
  const study::Case *c = st.findCase(caseId);
  if (c && !station.isEmpty())
    for (const study::StationRef &x : c->stations)
      if (x.code == station) {
        const study::Cell cell = study::cellOf(st, *c, station, *r);
        out.cell = name(cell.state);
        out.running = study::LiveRuns::contains(cell.dir);
      }
  return out;
}

// ---- a run here ----

fx::Config FeaturesService::assembled() {
  fx::Config cfg = config();
  cfg.dataDir = dataDir().trimmed();
  cfg.outputRoot = outDir().trimmed();
  if (reuseCalibration_)
    cfg.calibrationFile = calibrationFile().trimmed();
  // The station list embedded with the tdvms port (AFAD's) stands in when
  // none is given and the position is not set directly.
  if (cfg.calibration.stationCoords.isEmpty() &&
      !(cfg.calibration.stationLat && cfg.calibration.stationLon))
    cfg.calibration.stationCoords = QStringLiteral(":/tdvms/data/stations.csv");
  cfg.bandFilter.clear();
  for (const QString &b : bandFilter_.split(',', Qt::SkipEmptyParts))
    cfg.bandFilter << b.trimmed();
  return cfg;
}

bool FeaturesService::check(bool full, QList<fx::Config> *runsOut,
                            QStringList *warnings, Error *error) {
  const auto fail = [error](const QString &code, const QString &message,
                            const QJsonObject &details = {}) {
    if (error)
      *error = Error{code, message, details};
    return false;
  };
  const fx::Config cfg = assembled();
  if (cfg.dataDir.isEmpty() || !QDir(cfg.dataDir).exists())
    return fail(s("features.noDataDir"),
                FeaturesWidgetText::tr("Choose the data directory first."));
  if (cfg.outputRoot.isEmpty())
    return fail(s("features.noOutDir"),
                FeaturesWidgetText::tr("Choose the output directory first."));
  QList<fx::Config> runs;
  try {
    runs = cfg.bandRuns();
  } catch (const std::invalid_argument &e) {
    return fail(s("features.badBands"), QString::fromUtf8(e.what()));
  }
  QStringList problems = cfg.validate();
  if (!cfg.bands.isEmpty())
    for (const fx::Config &one : runs)
      for (const QString &p : one.validate())
        problems << FeaturesWidgetText::tr("band %1: %2").arg(one.band, p);
  if (!problems.isEmpty())
    return fail(s("features.invalid"), problems.join('\n'),
                {{s("problems"), jsonStrings(problems)}});
  if (warnings)
    *warnings = cfg.warnings();
  if (full && cfg.calibrationFile.isEmpty() &&
      cfg.calibration.catalog.isEmpty())
    return fail(
        s("features.noCalibration"),
        FeaturesWidgetText::tr(
            "A full run calibrates the chaos parameters on quiet periods, "
            "which needs the "
            "earthquake catalog (and the station list or position). Set "
            "them in the "
            "calibration group, or reuse a previous run's calibration."));
  if (runsOut)
    *runsOut = runs;
  return true;
}

QStringList FeaturesService::dryRun(Error *error) {
  QList<fx::Config> runs;
  QStringList warnings;
  if (!check(false, &runs, &warnings, error))
    return {};
  QStringList lines;
  for (const QString &w : warnings)
    lines << FeaturesWidgetText::tr("Warning: %1").arg(w);
  lines << FeaturesWidgetText::tr("Dry run: %n run(s)", nullptr,
                                  int(runs.size()));
  for (const fx::Config &one : runs)
    lines << QStringLiteral(
                 "  %1: %2-%3 Hz at %4 Hz, %5 s windows every %6 s -> %7")
                 .arg(one.band.isEmpty()
                          ? FeaturesWidgetText::tr("(single run)")
                          : one.band)
                 .arg(one.freqmin)
                 .arg(one.freqmax)
                 .arg(one.fs)
                 .arg(one.winSec)
                 .arg(one.stepSec)
                 .arg(one.outputRoot);
  return lines;
}

quint64 FeaturesService::run(bool preprocessOnly, QStringList *warningsOut,
                             Error *error) {
  if (running_) {
    if (error)
      *error = Error{s("features.busy"),
                     FeaturesWidgetText::tr(
                         "Running. Stop finishes the window in progress and "
                         "writes nothing."),
                     {}};
    return 0;
  }
  QList<fx::Config> runs;
  QStringList warnings;
  const bool ok = check(!preprocessOnly, &runs, &warnings, error);
  if (warningsOut)
    *warningsOut = warnings;
  if (!ok)
    return 0;
  const fx::Config cfg = assembled();
  const QString name = (preprocessOnly ? FeaturesWidgetText::tr("preprocess %1")
                                       : FeaturesWidgetText::tr("features %1"))
                           .arg(cfg.station);
  const QString desc = FeaturesWidgetText::tr("%n run(s) over %1 into %2",
                                              nullptr, int(runs.size()))
                           .arg(cfg.dataDir, cfg.outputRoot);
  const QString out = cfg.outputRoot;
  const QPointer<FeaturesService> self(this);
  const auto wrote = [self, out] {
    QMetaObject::invokeMethod(
        self.data(),
        [self, out] {
          if (!self)
            return;
          emit self->resultsChanged(out);
          self->emitEvent(s("features.resultsChanged"), {{s("dir"), out}});
        },
        Qt::QueuedConnection);
  };
  auto *job = new TaskJob(
      name, QStringLiteral("sismokaos"), desc,
      [runs, preprocessOnly, wrote](TaskContext &ctx) -> int {
        QStringList failed;
        const int total = runs.size();
        for (int i = 0; i < total; ++i) {
          if (ctx.cancelled())
            break;
          const fx::Config &one = runs[i];
          if (!one.band.isEmpty())
            ctx.log(QStringLiteral("=== %1 (%2/%3): %4-%5 Hz at %6 Hz ===")
                        .arg(one.band)
                        .arg(i + 1)
                        .arg(total)
                        .arg(one.freqmin)
                        .arg(one.freqmax)
                        .arg(one.fs));
          fx::RunHooks hooks;
          hooks.log = [&](const QString &m) { ctx.log(m); };
          hooks.shouldStop = [&] { return ctx.cancelled(); };
          hooks.phase = [&](const QString &p) {
            ctx.log(QStringLiteral(" %1").arg(p));
          };
          // One bar over the phases of every band; it never goes back.
          hooks.overall = [&, i](const fx::RunProgress &p) {
            const QString band = total > 1 ? QStringLiteral("%1 (%2/%3) · ")
                                                 .arg(one.band)
                                                 .arg(i + 1)
                                                 .arg(total)
                                           : QString();
            ctx.progress((i + p.fraction) / double(total), band + p.text);
          };
          try {
            const fx::RunResult r = preprocessOnly
                                        ? fx::runPreprocessOnly(one, hooks)
                                        : fx::runPipeline(one, hooks);
            if (r.stopped)
              ctx.log(FeaturesWidgetText::tr("stopped"));
            else if (preprocessOnly)
              ctx.log(FeaturesWidgetText::tr("wrote %1").arg(r.rawF32));
            else if (!r.featuresNpy.isEmpty())
              ctx.log(FeaturesWidgetText::tr("wrote %1 (%n window(s))", nullptr,
                                             r.windows)
                          .arg(r.featuresNpy));
          } catch (const std::exception &e) {
            ctx.log(FeaturesWidgetText::tr("Pipeline error: %1")
                        .arg(QString::fromUtf8(e.what())));
            failed << (one.band.isEmpty() ? FeaturesWidgetText::tr("run")
                                          : one.band);
          }
          wrote();
        }
        if (!failed.isEmpty()) {
          ctx.log(FeaturesWidgetText::tr("Failed: %1").arg(failed.join(", ")));
          return 1;
        }
        return 0;
      });
  running_ = job;
  const quint64 id = backend().jobs().start(job);
  connect(job, &Job::stateChanged, this, [self, job, out] {
    if (!self || job->state() == Job::State::Running ||
        job->state() == Job::State::Queued)
      return;
    if (self->running_ == job)
      self->running_.clear();
    emit self->resultsChanged(out);
    self->emitEvent(s("features.resultsChanged"), {{s("dir"), out}});
    self->emitRun();
  });
  emitRun();
  return id;
}

bool FeaturesService::stop() {
  if (!running_)
    return false;
  running_->cancel();
  return true;
}

quint64 FeaturesService::runningJob() const {
  return running_ ? running_->id() : 0;
}

// ---- the preview ----

fx::Config FeaturesService::previewConfig(const QString &caseId,
                                          const QString &station) {
  fx::Config cfg = assembled();
  // With the study's case, the files a run of the case would read.
  const study::StudyStore *store = backend().store();
  if (!store->isOpen())
    return cfg;
  const study::Study &st = store->study();
  const study::Case *c = st.findCase(caseId);
  if (!c)
    return cfg;
  for (const study::StationRef &x : c->stations)
    if (x.code == station)
      cfg.inputFiles =
          study::chooseWaveFiles(st, *study::WaveIndex::shared(st.dir), x,
                                 c->spanStart(), c->time)
              .files;
  return cfg;
}

void FeaturesService::preview(
    const fx::Config &cfgIn,
    std::function<void(const FeaturesPreview &, const Error &)> done) {
  stopPreview();
  fx::Config cfg = cfgIn;
  if (cfg.dataDir.isEmpty() && cfg.inputFiles.isEmpty()) {
    done({}, Error{s("features.previewNothing"),
                   PreviewPaneText::tr(
                       "⚠ No waveforms to read: choose the station's "
                       "folder, or a case and a station of the study."),
                   {}});
    return;
  }
  // One block is enough: stop as soon as it is in.
  if (cfg.startEpoch)
    cfg.endEpoch = *cfg.startEpoch + 3600.0;
  auto stop = std::make_shared<std::atomic_bool>(false);
  previewStop_ = stop;
  const QPointer<FeaturesService> self(this);
  QThread *worker = QThread::create([self, cfg, stop, done] {
    fx::ChannelChunk first;
    bool got = false;
    QString error;
    try {
      fx::PreprocessOptions opt;
      opt.stagingRoot = QDir::tempPath();
      opt.shouldStop = [&] { return stop->load() || got; };
      fx::preprocessDirectory(cfg.dataDir, cfg, opt, [&](fx::ChannelChunk &&c) {
        if (!got && !c.z.empty()) {
          first = std::move(c);
          got = true;
        }
      });
    } catch (const std::exception &e) {
      if (!got)
        error = QString::fromUtf8(e.what());
    }
    QMetaObject::invokeMethod(
        QCoreApplication::instance(),
        [self, first = std::move(first), got, error, stop, done,
         cfg]() mutable {
          // Each asker gets its answer; one that moved on (another station)
          // leaves it.
          if (!self)
            return;
          if (stop.get() == self->previewStop_.get())
            self->previewStop_.reset();
          if (got) {
            FeaturesPreview p;
            p.e = std::move(first.e);
            p.n = std::move(first.n);
            p.z = std::move(first.z);
            p.fs = first.fs;
            p.startEpoch = first.startEpoch;
            p.freqmin = cfg.freqmin;
            p.freqmax = cfg.freqmax;
            done(p, {});
          } else if (error.isEmpty()) {
            done({}, Error{s("features.previewStopped"),
                           PreviewPaneText::tr(
                               "Nothing was read (stopped, or no data "
                               "of the station in the period)."),
                           {}});
          } else {
            done(
                {},
                Error{s("features.previewFailed"),
                      PreviewPaneText::tr("⚠ Could not be read: %1").arg(error),
                      {}});
          }
        },
        Qt::QueuedConnection);
  });
  connect(worker, &QThread::finished, worker, &QObject::deleteLater);
  worker->start(QThread::LowestPriority);
}

void FeaturesService::stopPreview() {
  if (previewStop_)
    previewStop_->store(true);
}

// ---- results ----

QList<FeaturesResultFile> FeaturesService::results(const QString &dir) {
  QList<FeaturesResultFile> out;
  if (dir.isEmpty() || !QDir(dir).exists())
    return out;
  const QStringList patterns{QStringLiteral("*_features.npy"),
                             QStringLiteral("*_features.csv"),
                             QStringLiteral("*_calibration.json"),
                             QStringLiteral("*_run_metadata.json"),
                             QStringLiteral("*.f32"),
                             QStringLiteral("*.f32.json")};
  for (const QFileInfo &f :
       QDir(dir).entryInfoList(patterns, QDir::Files, QDir::Name))
    out << FeaturesResultFile{f.fileName(), f.filePath(), f.size()};
  return out;
}

bool FeaturesService::readTable(const QString &path, int maxRows,
                                QStringList *columns, QList<QStringList> *rows,
                                int *total, QString *error) {
  columns->clear();
  rows->clear();
  *total = 0;
  if (path.endsWith(QStringLiteral(".npy"))) {
    try {
      const fx::NpyTable t = fx::readNpy(path);
      for (const fx::NpyField &f : t.fields)
        *columns << f.name;
      *total = t.rows;
      const int n = std::min(t.rows, maxRows);
      for (int r = 0; r < n; ++r) {
        QStringList row;
        for (int c = 0; c < t.fields.size(); ++c) {
          const QVariant v = t.value(r, c);
          if (v.typeId() == QMetaType::Double) {
            const double d = v.toDouble();
            row << (std::isnan(d) ? QString() : QString::number(d, 'g', 7));
          } else
            row << v.toString();
        }
        *rows << row;
      }
      return true;
    } catch (const std::exception &e) {
      if (error)
        *error = QString::fromUtf8(e.what());
      return false;
    }
  }
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
    if (error)
      *error = QStringLiteral("cannot read ") + path;
    return false;
  }
  QTextStream in(&f);
  if (!in.atEnd())
    *columns = in.readLine().split(',');
  while (!in.atEnd()) {
    const QString line = in.readLine();
    if (line.isEmpty())
      continue;
    ++*total;
    if (rows->size() < maxRows)
      *rows << line.split(',');
  }
  return true;
}

FeaturesResult FeaturesService::readResult(const QString &path, int maxRows) {
  FeaturesResult out;
  const QFileInfo info(path);
  try {
    if (path.endsWith(QStringLiteral(".npy")) ||
        path.endsWith(QStringLiteral(".csv"))) {
      QString why;
      if (!readTable(path, maxRows, &out.columns, &out.rows, &out.totalRows,
                     &why))
        throw std::runtime_error(why.toStdString());
      out.table = true;
      out.summary = ResultsPaneText::tr("%1: %n window(s), %2 columns", nullptr,
                                        out.totalRows)
                        .arg(info.fileName())
                        .arg(out.columns.size());
    } else if (path.endsWith(QStringLiteral("_calibration.json"))) {
      const fx::Calibration cal = fx::Calibration::load(path);
      out.summary = ResultsPaneText::tr("Calibration of %1 at %2 Hz")
                        .arg(cal.station)
                        .arg(cal.fs);
      QFile f(path);
      const QString raw = f.open(QIODevice::ReadOnly)
                              ? QString::fromUtf8(f.readAll())
                              : QString();
      out.text = cal.describe().join('\n') + QStringLiteral("\n\n") + raw;
    } else if (path.endsWith(QStringLiteral(".f32"))) {
      QFile side(path + QStringLiteral(".json"));
      out.summary =
          ResultsPaneText::tr(
              "%1: %2 bytes of little-endian float32, E N Z interleaved")
              .arg(info.fileName())
              .arg(info.size());
      if (side.open(QIODevice::ReadOnly)) {
        const QJsonObject m = QJsonDocument::fromJson(side.readAll()).object();
        out.text =
            ResultsPaneText::tr(
                "%n sample(s) at %1 Hz, %2 segment(s); NaN per channel E "
                "%3, N "
                "%4, Z %5\n\n"
                "numpy: np.memmap(path, dtype='<f4', "
                "mode='r').reshape(-1, 3)",
                nullptr, int(m.value("samples").toDouble()))
                .arg(m.value("fs").toDouble())
                .arg(m.value("segments").toArray().size())
                .arg(m.value("nan_counts").toObject().value("E").toDouble())
                .arg(m.value("nan_counts").toObject().value("N").toDouble())
                .arg(m.value("nan_counts").toObject().value("Z").toDouble());
      } else
        out.text = ResultsPaneText::tr("No sidecar (%1) beside the stream.")
                       .arg(side.fileName());
    } else {
      QFile f(path);
      if (!f.open(QIODevice::ReadOnly))
        throw std::runtime_error(("cannot read " + path).toStdString());
      out.summary = info.fileName();
      out.text = QString::fromUtf8(f.read(1 << 20));
    }
  } catch (const std::exception &e) {
    out = FeaturesResult{};
    out.summary = info.fileName();
    out.text = ResultsPaneText::tr("Cannot preview: %1")
                   .arg(QString::fromUtf8(e.what()));
  }
  return out;
}

// ---- the rules the editor shows ----

int FeaturesService::windowsPerDay(int win, int step) {
  // As fx::windowStarts counts them in a day without gaps.
  return win > 86400 || step <= 0 ? 0 : (86400 - win) / step + 1;
}

int FeaturesService::periodDays(const QString &fromIso, const QString &toIso) {
  const std::optional<double> a = fx::parseIsoUtc(fromIso);
  const std::optional<double> b = fx::parseIsoUtc(toIso);
  if (!a || !b || *b <= *a)
    return 0;
  return int(std::ceil((*b - *a) / 86400.0));
}

FeaturesColumns FeaturesService::columns(bool chaosOnly) {
  // fx::featureNames() per component, the component taken off: the same
  // names for E, N and Z.
  FeaturesColumns out;
  const QStringList chaosKeys{
      QStringLiteral("WOLF_LYE"), QStringLiteral("ROS_SHORT"),
      QStringLiteral("ROS_LONG"), QStringLiteral("SAMP_ENT"),
      QStringLiteral("CORR_DIM")};
  for (const QString &n : fx::featureNames(chaosOnly)) {
    if (n.size() > 2 && n.at(1) == QLatin1Char('_') &&
        QStringLiteral("ENZ").contains(n.at(0))) {
      const QString key = n.mid(2);
      QStringList &into = chaosKeys.contains(key) ? out.chaos : out.stats;
      if (!into.contains(key))
        into << key;
    } else {
      out.cross << n;
    }
  }
  return out;
}

// ---- the declarations ----

void FeaturesService::install(Dispatcher &d) {
  d.addType({s("FeaturesConfig"), s("Record<string, unknown>"),
             s("The settings of a feature extraction in the layout of "
               "config.json (snake_case keys, as the Rust and Python tools "
               "read it), without the folders.")});
  d.addType({s("FeaturesState"),
             s("{ dataDir: string; outDir: string; configPath: string; "
               "calibrationFile: string; reuseCalibration: boolean; "
               "bandFilter: string; config: FeaturesConfig; running: number | "
               "null }"),
             s("The configuration the two steps edit, the folders a run here "
               "reads and writes, the calibration it reuses, the bands it "
               "runs, and its job while it runs.")});
  d.addType({s("FeaturesBand"),
             s("{ name?: string; freqmin?: number; freqmax?: number; fs?: "
               "number; winSec?: number; stepSec?: number; staSec?: number; "
               "ltaSec?: number; splitHz?: number | null }"),
             s("A band: a run of its own with these settings (splitHz null: "
               "the default split); in features.setBand what is left out "
               "stays.")});
  d.addType({s("FeaturesRecipeState"),
             s("{ recipeId: string; recipeName: string; revision: number; "
               "toRun: number; cell: CellState | null; running: boolean }"),
             s("The study's features recipe (recipeId empty when none), the "
               "cells still to run, and the given cell's state.")});
  d.addType({s("FeaturesPreview"),
             s("{ fs: number; start: string | null; freqmin: number; freqmax: "
               "number; e: number[]; n: number[]; z: number[] }"),
             s("The first hour-long block of a station, filtered and "
               "decimated as the features see it.")});
  d.addType({s("FeaturesColumns"),
             s("{ chaos: string[]; stats: string[]; cross: string[] }"),
             s("The columns a run writes: per component (chaos, statistics "
               "and spectrum) and between the components.")});
  d.addType({s("FeaturesResultFile"),
             s("{ name: string; path: string; bytes: number }"),
             s("A file of the output folder.")});
  d.addType({s("FeaturesResult"),
             s("{ kind: \"table\" | \"text\"; summary: string; columns: "
               "string[]; rows: string[][]; totalRows: number; text: string }"),
             s("A file of the output folder as shown: a table (its first "
               "rows) or a text.")});

  d.addEvent({s("features.changed"),
              s("The configuration or the folders changed."), s("{}")});
  d.addEvent({s("features.runChanged"),
              s("A run here started (its job) or ended (null)."),
              s("{ jobId: number | null }")});
  d.addEvent({s("features.resultsChanged"),
              s("A run wrote into the output folder, or it is another one."),
              s("{ dir: string }")});

  d.add({s("features.state"),
         s("The configuration, the folders and the run going on."), s("{}"),
         s("FeaturesState")},
        [this](const QJsonObject &) -> Result { return state(); });
  d.add({s("features.setConfig"),
         s("The settings both steps edit, as they are to be (the folders are "
           "set apart)."),
         s("{ config: FeaturesConfig }"), s("FeaturesState")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QJsonObject o = p.object("config");
          if (!p.ok())
            return p.error();
          fx::Config cfg = fx::Config::fromJson(o);
          cfg.dataDir.clear();
          cfg.outputRoot.clear();
          setConfig(cfg);
          return state();
        });
  d.add({s("features.setPaths"),
         s("The folders and the calibration of a run here; an empty output "
           "folder becomes results under the data folder."),
         s("{ dataDir?: string; outDir?: string; calibrationFile?: string; "
           "reuseCalibration?: boolean; bandFilter?: string }"),
         s("FeaturesState")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const bool hasData = p.has("dataDir"), hasOut = p.has("outDir"),
                     hasCal = p.has("calibrationFile"),
                     hasReuse = p.has("reuseCalibration"),
                     hasBands = p.has("bandFilter");
          const QString data = p.string("dataDir", QString()),
                        out = p.string("outDir", QString()),
                        cal = p.string("calibrationFile", QString()),
                        bands = p.string("bandFilter", QString());
          const bool reuse = p.boolean("reuseCalibration", false);
          if (!p.ok())
            return p.error();
          if (hasOut)
            setOutDir(out);
          if (hasData)
            setDataDir(data);
          if (hasCal)
            setCalibrationFile(cal);
          if (hasReuse)
            setReuseCalibration(reuse);
          if (hasBands)
            setBandFilter(bands);
          return state();
        });
  d.add({s("features.addBand"),
         s("Adds a band copying the single-band settings."), s("{}"),
         s("FeaturesState")},
        [this](const QJsonObject &) -> Result {
          addBand();
          return state();
        });
  d.add({s("features.setBand"), s("Changes a band; what is not given stays."),
         s("{ index: number; band: FeaturesBand }"), s("FeaturesState")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const int index = p.integer("index");
          const QJsonObject o = p.object("band");
          if (!p.ok())
            return p.error();
          const QList<fx::Band> &bands = config().bands;
          if (index < 0 || index >= bands.size())
            return Error{errors::kInvalidParams, tr("no such band"),
                         QJsonObject{{s("param"), s("index")}}};
          Error e;
          if (!setBand(index, bandFromJson(o, bands[index]), &e))
            return e;
          return state();
        });
  d.add({s("features.removeBands"), s("Removes bands."),
         s("{ indices: number[] }"), s("FeaturesState")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QJsonArray a = p.array("indices");
          if (!p.ok())
            return p.error();
          QList<int> rows;
          for (const QJsonValue &v : a)
            rows << v.toInt(-1);
          removeBands(rows);
          return state();
        });
  d.add({s("features.loadConfig"),
         s("Reads a config.json (Rust or Python layout) into the settings."),
         s("{ path: string }"), s("FeaturesState")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString path = p.string("path");
          if (!p.ok())
            return p.error();
          Error e;
          if (!loadConfig(path, &e))
            return e;
          return state();
        });
  d.add({s("features.saveConfig"),
         s("Writes the settings to a config.json (the one remembered when no "
           "path is given)."),
         s("{ path?: string }"), s("{ path: string }")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString path = p.string("path", QString());
          if (!p.ok())
            return p.error();
          QString saved;
          Error e;
          if (!saveConfig(path, &saved, &e))
            return e;
          return QJsonObject{{s("path"), saved}};
        });
  d.add({s("features.applyCase"),
         s("Takes the station, its folder and position, the period read "
           "and the catalogue from a case of the open study."),
         s("{ caseId: string; station?: string }"), s("FeaturesState")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString id = p.string("caseId"),
                        station = p.string("station", QString());
          if (!p.ok())
            return p.error();
          Error e;
          if (!applyCase(id, station, &e))
            return e;
          return state();
        });
  d.add({s("features.recipeSettings"),
         s("The settings as a study recipe's (config_json), without what "
           "belongs to a station, a case or the study."),
         s("{}"), s("Record<string, unknown>")},
        [this](const QJsonObject &) -> Result {
          return jsonMap(recipeSettings());
        });
  d.add({s("features.recipeState"),
         s("The study's features recipe, the cells still to run, and the "
           "state of a case's station."),
         s("{ caseId?: string; station?: string }"), s("FeaturesRecipeState")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString id = p.string("caseId", QString()),
                        station = p.string("station", QString());
          if (!p.ok())
            return p.error();
          return recipeState(id, station).toJson();
        });
  d.add({s("features.columns"), s("The columns a run writes."),
         s("{ chaosOnly?: boolean }"), s("FeaturesColumns")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const bool only = p.boolean("chaosOnly", config().chaosOnly);
          if (!p.ok())
            return p.error();
          return columns(only).toJson();
        });
  d.add({s("features.windowCount"),
         s("Windows a day for a window and step, and the days of the period "
           "read (0 when open)."),
         s("{ winSec: number; stepSec: number; from?: string; to?: string }"),
         s("{ perDay: number; days: number }")},
        [](const QJsonObject &params) -> Result {
          Params p(params);
          const int win = p.integer("winSec"), step = p.integer("stepSec");
          const QString from = p.string("from", QString()),
                        to = p.string("to", QString());
          if (!p.ok())
            return p.error();
          return QJsonObject{{s("perDay"), windowsPerDay(win, step)},
                             {s("days"), periodDays(from, to)}};
        });
  d.add({s("features.dryRun"),
         s("Checks the settings and lists the runs that would happen, "
           "without reading the data."),
         s("{}"), s("string[]")},
        [this](const QJsonObject &) -> Result {
          Error e;
          const QStringList lines = dryRun(&e);
          if (!e.code.isEmpty())
            return e;
          return jsonStrings(lines);
        });
  d.add({s("features.run"),
         s("Runs the extraction here (without the study) as a job: "
           "calibration and features per band, or the preprocessing only."),
         s("{ preprocessOnly?: boolean }"),
         s("{ jobId: number; warnings: string[] }")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const bool only = p.boolean("preprocessOnly", false);
          if (!p.ok())
            return p.error();
          QStringList warnings;
          Error e;
          const quint64 id = run(only, &warnings, &e);
          if (!id)
            return e;
          return QJsonObject{{s("jobId"), double(id)},
                             {s("warnings"), jsonStrings(warnings)}};
        });
  d.add({s("features.stop"), s("Ends the run after the window in progress."),
         s("{}"), s("{ stopped: boolean }")},
        [this](const QJsonObject &) -> Result {
          return QJsonObject{{s("stopped"), stop()}};
        });
  d.addAsync({s("features.preview"),
              s("Reads one hour of a station, filtered and decimated as the "
                "features see it: a case's station of the study, or the data "
                "folder without one."),
              s("{ caseId?: string; station?: string }"), s("FeaturesPreview")},
             [this](const QJsonObject &params, Dispatcher::Done done) {
               Params p(params);
               const QString id = p.string("caseId", QString()),
                             station = p.string("station", QString());
               if (!p.ok()) {
                 done(p.error());
                 return;
               }
               preview(previewConfig(id, station),
                       [done](const FeaturesPreview &pv, const Error &e) {
                         if (!e.code.isEmpty())
                           done(e);
                         else
                           done(pv.toJson());
                       });
             });
  d.add({s("features.stopPreview"), s("Stops the preview being read."), s("{}"),
         s("null")},
        [this](const QJsonObject &) -> Result {
          stopPreview();
          return {};
        });
  d.add({s("features.results"),
         s("The files of the output folder (the one set when none is "
           "given)."),
         s("{ dir?: string }"),
         s("{ dir: string; files: FeaturesResultFile[] }")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString dir = p.string("dir", outDir());
          if (!p.ok())
            return p.error();
          QJsonArray files;
          for (const FeaturesResultFile &f : results(dir))
            files.append(f.toJson());
          return QJsonObject{{s("dir"), dir}, {s("files"), files}};
        });
  d.add({s("features.readResult"),
         s("A file of the output folder as shown: a table's first rows, or "
           "a text."),
         s("{ path: string; maxRows?: number }"), s("FeaturesResult")},
        [](const QJsonObject &params) -> Result {
          Params p(params);
          const QString path = p.string("path");
          const int maxRows = p.integer("maxRows", 2000);
          if (!p.ok())
            return p.error();
          return readResult(path, maxRows).toJson();
        });
}

} // namespace skg::api
