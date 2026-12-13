#include "api/indicatorsservice.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSettings>
#include <QTimeZone>

#include <algorithm>
#include <cmath>
#include <exception>

#include "api/backend.h"
#include "api/catalogservice.h"
#include "api/convert.h"
#include "api/dispatcher.h"
#include "api/jobsservice.h"
#include "cbi/catalog.h"
#include "cbi/magnitudes.h"
#include "core/defaults.h"
#include "jobs/taskjob.h"
#include "study/store.h"

namespace skg::api {

namespace {

QString s(const char *text) { return QString::fromLatin1(text); }

// The page's words, under its old contexts so that their translations
// hold.
struct PageText {
  Q_DECLARE_TR_FUNCTIONS(skg::IndicatorsWidget)
};
struct ResultsText {
  Q_DECLARE_TR_FUNCTIONS(skg::IndicatorsResultsPane)
};

using Zone = cbi::CatalogSelection::Zone;

const QString kPrefix = QStringLiteral("indicators/");
QString key(const char *name) { return kPrefix + QLatin1String(name); }

const QString kUnits = QStringLiteral("DWMY");
const QStringList kUnitNames{s("days"), s("weeks"), s("months"), s("years")};

QChar unitAt(int index) { return kUnits[std::clamp(index, 0, 3)]; }

bool ended(const Job *j) {
  return j->state() == Job::State::Done || j->state() == Job::State::Failed ||
         j->state() == Job::State::Cancelled;
}

QString unitName(QChar u) {
  const qsizetype i = kUnits.indexOf(u);
  return kUnitNames.value(i < 0 ? 2 : int(i));
}

QJsonObject jobAnswer(quint64 id) { return {{s("jobId"), double(id)}}; }

} // namespace

IndicatorsService::IndicatorsService(Backend &backend) : Service(backend) {
  const QSettings *st = backend.qsettings();
  Settings &x = settings_;
  x.catalog = st->value(key("catalog")).toString();
  const Zone zones[6] = {Zone::None,   Zone::Eafz, Zone::GeoJson,
                         Zone::Circle, Zone::Rect, Zone::Polygon};
  x.zone = zones[std::clamp(st->value(key("zone"), 1).toInt(), 0, 5)];
  x.polygons = cbi::polygonsFromArgs(st->value(key("polygons")));
  x.areaName = st->value(key("areaName")).toString();
  // A polygon zone without rings: never a selection of nothing.
  if (x.zone == Zone::Polygon && x.polygons.empty())
    x.zone = Zone::None;
  x.latMin = st->value(key("latMin"), 36.0).toDouble();
  x.latMax = st->value(key("latMax"), 40.0).toDouble();
  x.lonMin = st->value(key("lonMin"), 36.0).toDouble();
  x.lonMax = st->value(key("lonMax"), 41.0).toDouble();
  x.zoneFile = st->value(key("zoneFile")).toString();
  x.strands = st->value(key("strands")).toString();
  x.bufferKm = st->value(key("bufferKm"), defaults::kFaultBufferKm).toDouble();
  x.lat = st->value(key("lat"), defaults::kCentreLat).toDouble();
  x.lon = st->value(key("lon"), defaults::kCentreLon).toDouble();
  x.radiusKm = st->value(key("radiusKm"), defaults::kZoneRadiusKm).toDouble();
  x.useStart = st->value(key("useStart"), false).toBool();
  x.start = st->value(key("start"), QDate(2014, 1, 1)).toDate();
  x.homogenize = st->value(key("homogenize"), false).toBool();
  x.conversion = st->value(key("conversion")).toString();
  x.decluster = st->value(key("decluster"), false).toBool();
  x.mc = st->value(key("mc"), 1.3).toDouble();
  x.magBin = st->value(key("magBin"), 0.1).toDouble();
  x.window = st->value(key("window"), 12).toInt();
  x.windowUnit = unitAt(st->value(key("windowUnit"), 2).toInt());
  x.step = st->value(key("step"), 1).toInt();
  x.stepUnit = unitAt(st->value(key("stepUnit"), 2).toInt());
  x.sigma = st->value(key("sigma"), 0.4).toDouble();
  x.ma = st->value(key("ma"), QStringLiteral("7,15,23")).toString();
  x.maCombined = st->value(key("maCombined"), false).toBool();
  x.bollinger = st->value(key("bollinger"), false).toBool();
  x.bbWindow = st->value(key("bbWindow"), 20).toInt();
  x.bbK = st->value(key("bbK"), 2.0).toDouble();
  x.labelMag = st->value(key("labelMag"), defaults::kRiskLabelMag).toDouble();
  x.labelDays = st->value(key("labelDays"), defaults::kRiskLabelDays).toInt();
  x.outRoot = st->value(key("outRoot"),
                        QDir::homePath() + QStringLiteral("/indicators"))
                  .toString();
  x.plots = st->value(key("plots"), true).toBool();
  x.dpi = st->value(key("dpi"), defaults::kFigureDpi).toInt();
}

void IndicatorsService::save() const {
  QSettings *st = backend().qsettings();
  const Settings &x = settings_;
  st->setValue(key("catalog"), x.catalog);
  st->setValue(key("zone"), int(x.zone));
  st->setValue(key("polygons"),
               QString::fromUtf8(QJsonDocument(QJsonArray::fromVariantList(
                                                   cbi::polygonsToArgs(
                                                       x.polygons)))
                                     .toJson(QJsonDocument::Compact)));
  st->setValue(key("areaName"), x.areaName);
  st->setValue(key("latMin"), x.latMin);
  st->setValue(key("latMax"), x.latMax);
  st->setValue(key("lonMin"), x.lonMin);
  st->setValue(key("lonMax"), x.lonMax);
  st->setValue(key("zoneFile"), x.zoneFile);
  st->setValue(key("strands"), x.strands);
  st->setValue(key("bufferKm"), x.bufferKm);
  st->setValue(key("lat"), x.lat);
  st->setValue(key("lon"), x.lon);
  st->setValue(key("radiusKm"), x.radiusKm);
  st->setValue(key("useStart"), x.useStart);
  st->setValue(key("start"), x.start);
  st->setValue(key("homogenize"), x.homogenize);
  st->setValue(key("conversion"), x.conversion);
  st->setValue(key("decluster"), x.decluster);
  st->setValue(key("mc"), x.mc);
  st->setValue(key("magBin"), x.magBin);
  st->setValue(key("window"), x.window);
  st->setValue(key("windowUnit"), int(kUnits.indexOf(x.windowUnit)));
  st->setValue(key("step"), x.step);
  st->setValue(key("stepUnit"), int(kUnits.indexOf(x.stepUnit)));
  st->setValue(key("sigma"), x.sigma);
  st->setValue(key("ma"), x.ma);
  st->setValue(key("maCombined"), x.maCombined);
  st->setValue(key("bollinger"), x.bollinger);
  st->setValue(key("bbWindow"), x.bbWindow);
  st->setValue(key("bbK"), x.bbK);
  st->setValue(key("labelMag"), x.labelMag);
  st->setValue(key("labelDays"), x.labelDays);
  st->setValue(key("outRoot"), x.outRoot);
  st->setValue(key("plots"), x.plots);
  st->setValue(key("dpi"), x.dpi);
}

void IndicatorsService::setSettings(const Settings &x, bool saveIt) {
  settings_ = x;
  if (saveIt)
    save();
  emit settingsChanged();
  emitEvent(s("indicators.settingsChanged"), {{s("settings"), settingsJson()}});
}

void IndicatorsService::clearRegion() {
  regionCatalog_.clear();
  regionName_.clear();
  changedNow();
}

void IndicatorsService::take(const QVariantMap &args) {
  if (args.isEmpty())
    return;
  Settings x = settings_;
  const auto num = [&args](const char *k, double *v) {
    const QVariant a = args.value(QLatin1String(k));
    if (a.isValid())
      *v = a.toDouble();
  };
  if (args.contains(QStringLiteral("regionCatalog"))) {
    regionCatalog_ = args.value(QStringLiteral("regionCatalog")).toString();
    regionName_ = args.value(QStringLiteral("regionName")).toString();
    x.zone = Zone::None; // the region's file is the selection
  }
  const QString catalog = args.value(QStringLiteral("catalog")).toString();
  if (!catalog.isEmpty() && !catalogHeld_)
    x.catalog = catalog;
  if (const auto z =
          zoneFromName(args.value(QStringLiteral("zone")).toString()))
    x.zone = *z;
  if (args.contains(QStringLiteral("polygons"))) {
    x.polygons = cbi::polygonsFromArgs(args.value(QStringLiteral("polygons")));
    x.areaName = args.value(QStringLiteral("areaName")).toString();
  }
  // A polygon zone without rings: never a selection of nothing.
  if (x.zone == Zone::Polygon && x.polygons.empty())
    x.zone = Zone::None;
  if (args.contains(QStringLiteral("zoneFile")))
    x.zoneFile = args.value(QStringLiteral("zoneFile")).toString();
  if (args.contains(QStringLiteral("strands")))
    x.strands = args.value(QStringLiteral("strands"))
                    .toStringList()
                    .join(QStringLiteral(", "));
  num("bufferKm", &x.bufferKm);
  num("lat", &x.lat);
  num("lon", &x.lon);
  num("radiusKm", &x.radiusKm);
  const QVariantList area = args.value(QStringLiteral("area")).toList();
  if (area.size() == 4) {
    x.zone = Zone::Rect;
    x.latMin = std::min(area[0].toDouble(), area[1].toDouble());
    x.latMax = std::max(area[0].toDouble(), area[1].toDouble());
    x.lonMin = std::min(area[2].toDouble(), area[3].toDouble());
    x.lonMax = std::max(area[2].toDouble(), area[3].toDouble());
  }
  if (args.contains(QStringLiteral("start"))) {
    const QVariant v = args.value(QStringLiteral("start"));
    const QDate d = v.metaType().id() == QMetaType::QString
                        ? QDate::fromString(v.toString(), Qt::ISODate)
                        : v.toDate();
    x.useStart = d.isValid();
    if (d.isValid())
      x.start = d;
  } else if (args.contains(QStringLiteral("zone"))) {
    x.useStart = false;
  }
  if (args.contains(QStringLiteral("homogenize")))
    x.homogenize = args.value(QStringLiteral("homogenize")).toBool();
  if (args.contains(QStringLiteral("decluster")))
    x.decluster = args.value(QStringLiteral("decluster")).toBool();
  setSettings(x);
  changedNow();
}

bool IndicatorsService::followCase(const study::Study *sd,
                                   const study::Case *c) {
  // Held to the study: its catalogue is the one read. A study with no
  // catalogue of its own (it picks cases from the built-in list of large
  // earthquakes, far too few for indicators) leaves it to the user.
  catalogHeld_ = sd && !sd->catalog.isEmpty();
  if (!sd) {
    changedNow();
    return false;
  }
  Settings x = settings_;
  if (catalogHeld_)
    x.catalog = sd->catalogPath();
  if (c) {
    // The case's zone: its circle, or its fault traces.
    if (c->zone.kind == study::Zone::Kind::Fault) {
      x.zone = c->zone.faultGeoJson.isEmpty() ? Zone::Eafz : Zone::GeoJson;
      x.zoneFile = sd->resolved(c->zone.faultGeoJson);
      x.strands = c->zone.strands.join(QStringLiteral(", "));
      x.bufferKm = c->zone.bufferKm;
    } else {
      x.zone = Zone::Circle;
      regionCatalog_.clear();
      x.lat = c->lat;
      x.lon = c->lon;
      x.radiusKm = c->zone.radiusKm;
    }
  }
  // What the study decides is not the user's own choice: not remembered.
  setSettings(x, false);
  changedNow();
  return catalogHeld_;
}

QVariantMap IndicatorsService::recipeSettings(QString *error) const {
  const Settings &x = settings_;
  // A recipe counts its window and step in months.
  if (x.windowUnit != QLatin1Char('M') || x.stepUnit != QLatin1Char('M')) {
    if (error)
      *error = PageText::tr("A study recipe takes the window and the step in "
                            "months. Set both units to months first.");
    return {};
  }
  QVariantList ma;
  for (const QString &w : x.ma.split(QLatin1Char(','))) {
    bool ok = false;
    const int n = w.trimmed().toInt(&ok);
    if (ok && n > 0)
      ma << n;
  }
  return {{QStringLiteral("mc"), x.mc},
          {QStringLiteral("mag_bin"), x.magBin},
          {QStringLiteral("window_months"), x.window},
          {QStringLiteral("step_months"), x.step},
          {QStringLiteral("half_gauss_sigma"), x.sigma},
          {QStringLiteral("ma_windows"), ma},
          {QStringLiteral("bollinger"), x.bollinger},
          {QStringLiteral("bb_window"), x.bbWindow},
          {QStringLiteral("bb_k"), x.bbK},
          {QStringLiteral("homogenize"), x.homogenize},
          {QStringLiteral("decluster"), x.decluster},
          {QStringLiteral("figures"), x.plots},
          {QStringLiteral("figure_dpi"), x.dpi},
          {QStringLiteral("figure_language"),
           defaults::figureLanguage(backend().qsettings())},
          {QStringLiteral("label_mag"), x.labelMag},
          {QStringLiteral("label_days"), x.labelDays}};
}

bool IndicatorsService::options(cbi::RunOptions *o, QString *err) const {
  const Settings &x = settings_;
  o->catalogPath =
      regionCatalog_.isEmpty() ? x.catalog.trimmed() : regionCatalog_;
  if (o->catalogPath.isEmpty() || !QFileInfo::exists(o->catalogPath)) {
    *err = PageText::tr("Choose a catalog file first.");
    return false;
  }
  o->selection.zone = x.zone;
  o->selection.polygons = x.polygons;
  o->selection.areaName = x.areaName;
  if (o->selection.zone == Zone::Polygon && x.polygons.empty()) {
    *err = PageText::tr("No polygon area: send one from the Map page through "
                        "the Catalog step.");
    return false;
  }
  o->selection.zoneFile = x.zoneFile.trimmed();
  if (o->selection.zone == Zone::GeoJson && o->selection.zoneFile.isEmpty()) {
    *err = PageText::tr("Choose the fault GeoJSON file.");
    return false;
  }
  o->selection.strands.clear();
  for (const QString &sx : x.strands.split(QLatin1Char(',')))
    if (!sx.trimmed().isEmpty())
      o->selection.strands << sx.trimmed();
  o->selection.bufferKm = x.bufferKm;
  o->selection.centerLat = x.lat;
  o->selection.centerLon = x.lon;
  o->selection.radiusKm = x.radiusKm;
  o->selection.latMin = std::min(x.latMin, x.latMax);
  o->selection.latMax = std::max(x.latMin, x.latMax);
  o->selection.lonMin = std::min(x.lonMin, x.lonMax);
  o->selection.lonMax = std::max(x.lonMin, x.lonMax);
  if (x.useStart)
    o->selection.start = QDateTime(x.start, QTime(0, 0), QTimeZone::utc());
  else
    o->selection.start.reset();
  o->selection.homogenize = x.homogenize;
  o->selection.conversionFile = x.conversion.trimmed();
  o->selection.decluster = x.decluster;
  o->config.mc = x.mc;
  o->config.magBin = x.magBin;
  o->config.window = cbi::Duration{x.window, x.windowUnit};
  o->config.step = cbi::Duration{x.step, x.stepUnit};
  o->config.halfGaussSigma = x.sigma;
  o->maWindows.clear();
  for (const QString &sx : x.ma.split(QLatin1Char(','))) {
    if (sx.trimmed().isEmpty())
      continue;
    bool ok = false;
    const int w = sx.trimmed().toInt(&ok);
    if (!ok || w <= 0) {
      *err = PageText::tr("Moving averages: comma-separated positive counts, "
                          "e.g. 7,15,23.");
      return false;
    }
    o->maWindows.push_back(w);
  }
  o->maCombined = x.maCombined;
  o->bollinger = x.bollinger;
  o->bbWindow = x.bbWindow;
  o->bbK = x.bbK;
  o->labelMag = x.labelMag;
  o->labelDays = x.labelDays;
  o->outRoot = x.outRoot.trimmed();
  if (o->outRoot.isEmpty()) {
    *err = PageText::tr("Choose the output root folder.");
    return false;
  }
  o->plots = x.plots;
  o->dpi = x.dpi;
  o->lang = defaults::figureLanguage(backend().qsettings());
  return true;
}

void IndicatorsService::say(const QString &message, bool warning,
                            const QStringList &lines) {
  message_ = message;
  warning_ = warning;
  emit said(message, warning);
  emitEvent(s("indicators.said"), {{s("message"), message},
                                   {s("warning"), warning},
                                   {s("lines"), jsonStrings(lines)}});
}

void IndicatorsService::changedNow() {
  emit changed();
  emitEvent(s("indicators.changed"), {{s("state"), state()}});
}

void IndicatorsService::watch(Job *job) {
  connect(job, &Job::lineReceived, this,
          [this](const QString &l) { emit logLines({l}); });
}

quint64 IndicatorsService::describe(Error *error) {
  cbi::RunOptions o;
  QString err;
  if (!options(&o, &err)) {
    say(err, true);
    if (error)
      *error = Error{s("indicators.invalid"), err, {}};
    return 0;
  }
  save();
  // Reading a national catalogue takes seconds: not on the interface's
  // thread. One read before (by the Catalog step, say) is used as it is.
  say(PageText::tr("Reading the catalog…"), false);
  const CatalogEvents cached = backend().catalog().cached(o.catalogPath, 0.0);
  struct Out {
    QStringList lines;
    QString summary;
    bool failed = false;
    CatalogEvents read;
  };
  auto out = std::make_shared<Out>();
  auto *job = new TaskJob(
      PageText::tr("Describe the catalog"), QStringLiteral("cbi"),
      QFileInfo(o.catalogPath).fileName(),
      [o, cached, out](TaskContext &ctx) -> int {
        try {
          QStringList log;
          cbi::Catalog all;
          if (cached) {
            all.events = *cached;
            std::stable_sort(
                all.events.begin(), all.events.end(),
                [](const analysis::Event &a, const analysis::Event &b) {
                  return a.epoch < b.epoch;
                });
          } else {
            all = cbi::loadCatalog(o.catalogPath);
            out->read = std::make_shared<const std::vector<analysis::Event>>(
                all.events);
          }
          const cbi::Catalog sel = o.selection.apply(all, &log);
          out->lines << PageText::tr("Catalog: %n event(s)", nullptr,
                                     int(all.size()));
          out->lines << log << cbi::describeCatalog(sel, o.lang);
          out->summary =
              PageText::tr("%n event(s) selected.", nullptr, int(sel.size()));
        } catch (const std::exception &e) {
          out->summary = QString::fromUtf8(e.what());
          out->failed = true;
        }
        for (const QString &l : out->lines)
          ctx.log(l);
        ctx.log(out->summary);
        return out->failed ? 1 : 0;
      });
  QPointer<IndicatorsService> self(this);
  const QString path = o.catalogPath;
  connect(job, &Job::stateChanged, this, [self, job, out, path] {
    if (!self || !ended(job))
      return;
    if (out->read)
      self->backend().catalog().keep(path, 0.0, out->read);
    emit self->logLines(out->lines);
    self->say(out->summary, out->failed, out->lines);
  });
  return backend().jobs().start(job);
}

quint64 IndicatorsService::estimateMc(Error *error) {
  cbi::RunOptions o;
  QString err;
  if (!options(&o, &err)) {
    say(err, true);
    if (error)
      *error = Error{s("indicators.invalid"), err, {}};
    return 0;
  }
  say(PageText::tr("Reading the catalog…"), false);
  const CatalogEvents cached = backend().catalog().cached(o.catalogPath, 0.0);
  struct Out {
    QString summary;
    bool failed = false;
    double mc = 0;
    CatalogEvents read;
  };
  auto out = std::make_shared<Out>();
  auto *job = new TaskJob(
      PageText::tr("Estimate Mc"), QStringLiteral("cbi"),
      QFileInfo(o.catalogPath).fileName(),
      [o, cached, out](TaskContext &ctx) -> int {
        try {
          cbi::Catalog all;
          if (cached) {
            all.events = *cached;
            std::stable_sort(
                all.events.begin(), all.events.end(),
                [](const analysis::Event &a, const analysis::Event &b) {
                  return a.epoch < b.epoch;
                });
          } else {
            all = cbi::loadCatalog(o.catalogPath);
            out->read = std::make_shared<const std::vector<analysis::Event>>(
                all.events);
          }
          const cbi::Catalog sel = o.selection.apply(all);
          if (sel.empty()) {
            out->summary = PageText::tr("No event matches the selection.");
            out->failed = true;
          } else {
            out->mc = cbi::maxCurvatureMc(sel.magnitudes(), o.config.magBin);
            out->summary =
                PageText::tr("Mc by maximum curvature + 0.2: %1 (%n event(s))",
                             nullptr, int(sel.size()))
                    .arg(QString::number(out->mc, 'f', 2));
          }
        } catch (const std::exception &e) {
          out->summary = QString::fromUtf8(e.what());
          out->failed = true;
        }
        ctx.log(out->summary);
        return out->failed ? 1 : 0;
      });
  QPointer<IndicatorsService> self(this);
  const QString path = o.catalogPath;
  connect(job, &Job::stateChanged, this, [self, job, out, path] {
    if (!self || !ended(job))
      return;
    if (out->read)
      self->backend().catalog().keep(path, 0.0, out->read);
    if (!out->failed && job->state() == Job::State::Done) {
      Settings x = self->settings_;
      x.mc = out->mc;
      self->setSettings(x);
    }
    self->say(out->summary, out->failed);
  });
  return backend().jobs().start(job);
}

quint64 IndicatorsService::fitConversion(const QString &national,
                                         const QString &outPath, Error *error) {
  if (running_) {
    if (error)
      *error = Error{
          s("indicators.busy"), tr("A run or a calibration is running."), {}};
    return 0;
  }
  emit logCleared();
  auto *job = new TaskJob(
      PageText::tr("Magnitude calibration"), QStringLiteral("cbi"),
      PageText::tr("Rate matching on %1").arg(QFileInfo(national).fileName()),
      [national, outPath](TaskContext &ctx) -> int {
        try {
          QStringList log;
          const cbi::MagnitudeConversion conv = cbi::calibrateAfadConversion(
              cbi::loadCatalog(national), 20, &log);
          for (const QString &l : log)
            ctx.log(l);
          if (!conv.save(outPath)) {
            ctx.log(QStringLiteral("cannot write ") + outPath);
            return 1;
          }
          ctx.log(QStringLiteral("[OK] ") + outPath);
          return 0;
        } catch (const std::exception &e) {
          ctx.log(QString::fromUtf8(e.what()));
          return 1;
        }
      });
  watch(job);
  QPointer<IndicatorsService> self(this);
  connect(job, &Job::stateChanged, this, [self, job, outPath] {
    if (!self || !ended(job) || self->running_ != job)
      return;
    self->running_ = nullptr;
    if (job->state() == Job::State::Done) {
      Settings x = self->settings_;
      x.conversion = outPath;
      x.homogenize = true;
      self->setSettings(x);
    }
    self->changedNow();
  });
  running_ = job;
  const quint64 id = backend().jobs().start(job);
  changedNow();
  return id;
}

quint64 IndicatorsService::run(Error *error) {
  if (running_) {
    if (error)
      *error = Error{
          s("indicators.busy"), tr("A run or a calibration is running."), {}};
    return 0;
  }
  cbi::RunOptions o;
  QString err;
  if (!options(&o, &err)) {
    say(err, true);
    if (error)
      *error = Error{s("indicators.invalid"), err, {}};
    return 0;
  }
  save();
  emit logCleared();
  struct Out {
    cbi::RunResult result;
    bool has = false;
  };
  auto out = std::make_shared<Out>();
  auto *job = new TaskJob(
      PageText::tr("Indicators %1")
          .arg(QFileInfo(o.catalogPath).completeBaseName()),
      QStringLiteral("cbi"),
      PageText::tr("%1, window %2, step %3")
          .arg(o.selection.tag(), o.config.window.text(), o.config.step.text()),
      [o, out](TaskContext &ctx) -> int {
        cbi::RunHooks hooks;
        hooks.log = [&](const QString &m) { ctx.log(m); };
        hooks.shouldStop = [&] { return ctx.cancelled(); };
        hooks.progress = [&](int done, int total, const QString &what) {
          if (total > 0)
            ctx.progress(double(done) / total, what);
        };
        try {
          out->result = cbi::runIndicators(o, hooks);
          out->has = true;
          return out->result.stopped ? 1 : 0;
        } catch (const std::exception &e) {
          ctx.log(QStringLiteral("[ERROR] ") + QString::fromUtf8(e.what()));
          return 1;
        }
      });
  watch(job);
  QPointer<IndicatorsService> self(this);
  connect(job, &Job::stateChanged, this, [self, job, out] {
    if (!self || !ended(job) || self->running_ != job)
      return;
    const bool ok = job->state() == Job::State::Done;
    self->running_ = nullptr;
    if (out->has) {
      self->result_ = std::move(out->result);
      self->hasResult_ = true;
      self->open(self->result_.outDir);
    }
    self->say(ok ? PageText::tr("Done: %1").arg(self->result_.outDir)
                 : PageText::tr("The run did not finish; see the log."),
              !ok);
    self->changedNow();
  });
  running_ = job;
  say(PageText::tr("Running…"), false);
  const quint64 id = backend().jobs().start(job);
  changedNow();
  return id;
}

void IndicatorsService::stop() {
  if (running_)
    running_->cancel();
}

quint64 IndicatorsService::runningJobId() const {
  return running_ ? running_->id() : 0;
}

// ---- results ----

QStringList IndicatorsService::indicatorKeys() {
  return {QStringLiteral("b_value"), QStringLiteral("a_value"),
          QStringLiteral("Delta_M"), QStringLiteral("dE_sqrt"),
          QStringLiteral("eta"),     QStringLiteral("mu"),
          QStringLiteral("Mmean"),   QString()};
}

void IndicatorsService::open(const QString &dir) {
  Shown sh;
  sh.dir = dir;
  const QDir d(dir);
  const QStringList csvs = d.entryList({QStringLiteral("*_pencereler.csv")},
                                       QDir::Files, QDir::Name);
  if (!csvs.isEmpty()) {
    try {
      sh.table = cbi::readTableCsv(d.filePath(csvs.first()));
    } catch (const std::exception &e) {
      sh.note = QString::fromUtf8(e.what());
    }
  }
  const QString prefix =
      csvs.isEmpty()
          ? QString()
          : csvs.first().section(QStringLiteral("_pencereler"), 0, 0) +
                QLatin1Char('_');
  for (const QString &png :
       d.entryList({QStringLiteral("*.png")}, QDir::Files, QDir::Name)) {
    // The file name without the run's prefix: "b_value · MA 7".
    QString k = QFileInfo(png).completeBaseName();
    if (!prefix.isEmpty() && k.startsWith(prefix))
      k = k.mid(prefix.size());
    QString label = k;
    label.replace(QStringLiteral("_MA"), QStringLiteral("  ·  MA "));
    label.replace(QStringLiteral("_BB"), QStringLiteral("  ·  Bollinger "));
    sh.figures.push_back({label, k, d.filePath(png)});
  }
  shown_ = std::move(sh);
  emit shownChanged();
  emitEvent(s("indicators.shown"), {{s("result"), shownJson()}});
}

void IndicatorsService::clear() {
  shown_ = {};
  emit shownChanged();
  emitEvent(s("indicators.shown"), {{s("result"), QJsonValue()}});
}

QList<IndicatorsService::Figure> IndicatorsService::figuresOf(int index) const {
  const QStringList keys = indicatorKeys();
  index = std::clamp(index, 0, int(keys.size()) - 1);
  const QString want = keys[index];
  QList<Figure> out;
  for (const Figure &f : shown_.figures) {
    bool match = false;
    if (!want.isEmpty())
      match = f.key.startsWith(want);
    else {
      match = true;
      for (const QString &k : keys)
        if (!k.isEmpty() && f.key.startsWith(k))
          match = false;
    }
    if (match)
      out << f;
  }
  return out;
}

// ---- the study ----

QList<const study::Recipe *> IndicatorsService::recipes() const {
  QList<const study::Recipe *> out;
  const study::StudyStore *st = backend().store();
  if (st->isOpen())
    for (const study::Recipe &r : st->study().recipes)
      if (r.tool == study::kToolIndicators)
        out << &r;
  return out;
}

QString IndicatorsService::caseRunDir(const QString &recipeId,
                                      const QString &caseId) const {
  const study::StudyStore *st = backend().store();
  if (!st->isOpen())
    return {};
  const study::Recipe *r = st->study().findRecipe(recipeId);
  const study::Case *c = r ? st->study().findCase(caseId) : nullptr;
  if (!c)
    return {};
  const study::Cell cell = study::cellOf(st->study(), *c, QString(), *r);
  if (cell.state != study::CellState::Done || !cell.record)
    return {};
  const QString rel =
      cell.record->outputs.value(QStringLiteral("folder")).toString();
  return rel.isEmpty() ? QString() : QDir(cell.dir).filePath(rel);
}

void IndicatorsService::showCaseRun(const QString &recipeId,
                                    const QString &caseId) {
  // A run made here, or one opened by hand, stays where it is.
  if (hasResult_ || running_ ||
      (!shown_.dir.isEmpty() && shown_.dir != caseRunDir_))
    return;
  const QString dir = caseRunDir(recipeId, caseId);
  if (dir == caseRunDir_)
    return;
  caseRunDir_ = dir;
  if (dir.isEmpty())
    clear();
  else
    open(dir);
}

IndicatorsService::Status IndicatorsService::status(const QString &recipeId,
                                                    const QString &caseId,
                                                    bool count) const {
  Status out;
  const study::StudyStore *st = backend().store();
  if (!st->isOpen())
    return out;
  const study::Study &sd = st->study();
  out.recipe = sd.findRecipe(recipeId);
  if (!out.recipe || out.recipe->tool != study::kToolIndicators) {
    out.recipe = nullptr;
    return out;
  }
  // Counting reads every case's run record.
  if (count)
    for (const study::Case &c : sd.cases) {
      ++out.all;
      if (study::cellOf(sd, c, QString(), *out.recipe).state ==
          study::CellState::Done)
        ++out.done;
    }
  if (const study::Case *c = sd.findCase(caseId))
    out.caseState = study::cellOf(sd, *c, QString(), *out.recipe).state;
  return out;
}

// ---- JSON ----

QJsonObject IndicatorsService::settingsJson() const {
  const Settings &x = settings_;
  return {{s("catalog"), x.catalog},
          {s("zone"), zoneName(x.zone)},
          {s("zoneFile"), x.zoneFile},
          {s("strands"), x.strands},
          {s("bufferKm"), x.bufferKm},
          {s("lat"), x.lat},
          {s("lon"), x.lon},
          {s("radiusKm"), x.radiusKm},
          {s("latMin"), x.latMin},
          {s("latMax"), x.latMax},
          {s("lonMin"), x.lonMin},
          {s("lonMax"), x.lonMax},
          {s("polygons"),
           QJsonArray::fromVariantList(cbi::polygonsToArgs(x.polygons))},
          {s("areaName"), x.areaName},
          {s("useStart"), x.useStart},
          {s("start"), x.start.toString(Qt::ISODate)},
          {s("homogenize"), x.homogenize},
          {s("conversion"), x.conversion},
          {s("decluster"), x.decluster},
          {s("mc"), x.mc},
          {s("magBin"), x.magBin},
          {s("window"), x.window},
          {s("windowUnit"), unitName(x.windowUnit)},
          {s("step"), x.step},
          {s("stepUnit"), unitName(x.stepUnit)},
          {s("sigma"), x.sigma},
          {s("ma"), x.ma},
          {s("maCombined"), x.maCombined},
          {s("bollinger"), x.bollinger},
          {s("bbWindow"), x.bbWindow},
          {s("bbK"), x.bbK},
          {s("labelMag"), x.labelMag},
          {s("labelDays"), x.labelDays},
          {s("outRoot"), x.outRoot},
          {s("plots"), x.plots},
          {s("dpi"), x.dpi}};
}

namespace {

bool settingsFromJson(const QJsonObject &o, IndicatorsService::Settings *x,
                      Error *error) {
  Params p(o);
  x->catalog = p.string("catalog", x->catalog);
  const QString zone = p.string("zone", zoneName(x->zone));
  x->zoneFile = p.string("zoneFile", x->zoneFile);
  x->strands = p.string("strands", x->strands);
  x->bufferKm = p.number("bufferKm", x->bufferKm);
  x->lat = p.number("lat", x->lat);
  x->lon = p.number("lon", x->lon);
  x->radiusKm = p.number("radiusKm", x->radiusKm);
  x->latMin = p.number("latMin", x->latMin);
  x->latMax = p.number("latMax", x->latMax);
  x->lonMin = p.number("lonMin", x->lonMin);
  x->lonMax = p.number("lonMax", x->lonMax);
  if (o.contains(QLatin1String("polygons"))) {
    const QJsonArray rings = p.array("polygons");
    x->polygons = cbi::polygonsFromArgs(rings.toVariantList());
    if (p.ok() && !rings.isEmpty() && x->polygons.empty())
      p.invalid("polygons",
                QStringLiteral("rings of at least three [lon, lat] points"));
  }
  x->areaName = p.string("areaName", x->areaName);
  x->useStart = p.boolean("useStart", x->useStart);
  const QString start = p.string("start", x->start.toString(Qt::ISODate));
  x->homogenize = p.boolean("homogenize", x->homogenize);
  x->conversion = p.string("conversion", x->conversion);
  x->decluster = p.boolean("decluster", x->decluster);
  x->mc = p.number("mc", x->mc);
  x->magBin = p.number("magBin", x->magBin);
  x->window = p.integer("window", x->window);
  const QString wu = p.string("windowUnit", unitName(x->windowUnit));
  x->step = p.integer("step", x->step);
  const QString su = p.string("stepUnit", unitName(x->stepUnit));
  x->sigma = p.number("sigma", x->sigma);
  x->ma = p.string("ma", x->ma);
  x->maCombined = p.boolean("maCombined", x->maCombined);
  x->bollinger = p.boolean("bollinger", x->bollinger);
  x->bbWindow = p.integer("bbWindow", x->bbWindow);
  x->bbK = p.number("bbK", x->bbK);
  x->labelMag = p.number("labelMag", x->labelMag);
  x->labelDays = p.integer("labelDays", x->labelDays);
  x->outRoot = p.string("outRoot", x->outRoot);
  x->plots = p.boolean("plots", x->plots);
  x->dpi = p.integer("dpi", x->dpi);
  if (const auto z = zoneFromName(zone))
    x->zone = *z;
  else if (p.ok())
    p.invalid("zone",
              QStringLiteral("none, eafz, geojson, circle, rect or polygon"));
  if (p.ok() && x->zone == Zone::Polygon && x->polygons.empty())
    p.invalid("polygons", QStringLiteral("the zone polygon needs rings"));
  const QDate d = QDate::fromString(start, Qt::ISODate);
  if (d.isValid())
    x->start = d;
  else if (p.ok())
    p.invalid("start", QStringLiteral("a day as YYYY-MM-DD"));
  const qsizetype wi = kUnitNames.indexOf(wu), si = kUnitNames.indexOf(su);
  if (p.ok() && (wi < 0 || si < 0))
    p.invalid(wi < 0 ? "windowUnit" : "stepUnit",
              QStringLiteral("days, weeks, months or years"));
  if (!p.ok()) {
    if (error)
      *error = p.error();
    return false;
  }
  x->windowUnit = kUnits[int(wi)];
  x->stepUnit = kUnits[int(si)];
  return true;
}

QJsonObject figureJson(const IndicatorsService::Figure &f) {
  return {{s("label"), f.label}, {s("key"), f.key}, {s("path"), f.path}};
}

QJsonObject recipeJson(const study::Recipe &r) {
  return {{s("id"), r.id}, {s("name"), r.name}, {s("revision"), r.revision}};
}

} // namespace

QJsonObject IndicatorsService::shownJson() const {
  QJsonArray figures;
  for (const Figure &f : shown_.figures)
    figures.append(figureJson(f));
  return {{s("dir"), shown_.dir},
          {s("rows"), shown_.table.rows()},
          {s("figures"), figures},
          {s("note"), shown_.note}};
}

QJsonObject IndicatorsService::state() const {
  return {{s("running"), running()},
          {s("jobId"),
           running_ ? QJsonValue(double(running_->id())) : QJsonValue()},
          {s("hasResult"), hasResult_},
          {s("shown"), shown_.dir},
          {s("message"), message_},
          {s("messageIsWarning"), warning_},
          {s("regionCatalog"), regionCatalog_},
          {s("regionName"), regionName_},
          {s("catalogHeld"), catalogHeld_}};
}

void IndicatorsService::install(Dispatcher &d) {
  d.addType({s("IndicatorsUnit"),
             s("\"days\" | \"weeks\" | \"months\" | \"years\""),
             {}});
  d.addType({s("IndicatorsSettings"),
             s("{ catalog: string; zone: CatalogZone; zoneFile: string; "
               "strands: string; bufferKm: number; lat: number; lon: number; "
               "radiusKm: number; latMin: number; latMax: number; lonMin: "
               "number; lonMax: number; polygons: number[][][]; areaName: "
               "string; useStart: boolean; start: string; "
               "homogenize: boolean; conversion: string; decluster: boolean; "
               "mc: number; magBin: number; window: number; windowUnit: "
               "IndicatorsUnit; step: number; stepUnit: IndicatorsUnit; "
               "sigma: number; ma: string; maCombined: boolean; bollinger: "
               "boolean; bbWindow: number; bbK: number; labelMag: number; "
               "labelDays: number; outRoot: string; plots: boolean; dpi: "
               "number }"),
             s("The Indicators' settings: which events (strands and ma are "
               "comma-separated; polygons are rings of [lon, lat] points, "
               "named areaName, for the zone polygon; start is a day, "
               "YYYY-MM-DD, used with useStart) and how the indicators are "
               "computed and drawn.")});
  d.addType({s("IndicatorsInput"),
             s("{ catalog?: string; zone?: CatalogZone; zoneFile?: string; "
               "strands?: string[]; bufferKm?: number; lat?: number; lon?: "
               "number; radiusKm?: number; area?: number[]; polygons?: "
               "number[][][]; areaName?: string; start?: string | "
               "null; homogenize?: boolean; decluster?: boolean; "
               "regionCatalog?: string; regionName?: string }"),
             s("What another step hands on to the Indicators: the Catalog "
               "step's catalogue and selection, the Map page's area "
               "[latMin, latMax, lonMin, lonMax], or a region's own "
               "catalogue.")});
  d.addType({s("IndicatorsState"),
             s("{ running: boolean; jobId: number | null; hasResult: boolean; "
               "shown: string; message: string; messageIsWarning: boolean; "
               "regionCatalog: string; regionName: string; catalogHeld: "
               "boolean }"),
             s("Whether a run (or a calibration) runs, the folder shown, the "
               "last message, the region's catalogue read instead of the "
               "setting, and whether the study holds the catalogue.")});
  d.addType({s("IndicatorsFigure"),
             s("{ label: string; key: string; path: string }"),
             {}});
  d.addType({s("IndicatorsResult"),
             s("{ dir: string; rows: number; figures: IndicatorsFigure[]; "
               "note: string }"),
             s("A run folder: its windows and figures.")});
  d.addType({s("IndicatorsTable"),
             s("{ xLabel: string[]; start: string[]; end: string[]; columns: "
               "string[]; values: (number | null)[][]; risk: string[] }"),
             s("The shown run's window table as columns: values[k] is "
               "column k, one value per window.")});
  d.addType({s("IndicatorsRecipe"),
             s("{ id: string; name: string; revision: number }"),
             {}});
  d.addType({s("IndicatorsStatus"),
             s("{ recipe: IndicatorsRecipe | null; done: number; all: number; "
               "caseState: CellState | null }"),
             s("A recipe's cases done (counted when asked) and the state of "
               "one case's cell.")});

  d.addEvent({s("indicators.settingsChanged"), s("The settings changed."),
              s("{ settings: IndicatorsSettings }")});
  d.addEvent({s("indicators.changed"),
              s("A run started or ended, or what is read changed."),
              s("{ state: IndicatorsState }")});
  d.addEvent({s("indicators.shown"),
              s("Another run folder is shown (null: none)."),
              s("{ result: IndicatorsResult | null }")});
  d.addEvent({s("indicators.said"),
              s("What a describe, an estimate or a run ended with, and the "
                "lines it wrote."),
              s("{ message: string; warning: boolean; lines: string[] }")});

  d.add({s("indicators.settings"), s("The settings."), s("{}"),
         s("IndicatorsSettings")},
        [this](const QJsonObject &) { return Result(settingsJson()); });
  d.add({s("indicators.setSettings"),
         s("Sets the settings (the fields given; the others stay) and "
           "remembers them."),
         s("{ settings: Partial<IndicatorsSettings> }"),
         s("IndicatorsSettings")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QJsonObject so = p.object("settings");
          if (!p.ok())
            return p.error();
          Settings x = settings_;
          Error e;
          if (!settingsFromJson(so, &x, &e))
            return e;
          setSettings(x);
          return settingsJson();
        });
  d.add({s("indicators.take"),
         s("Takes what another step hands on (the navigation contract "
           "\"indicators\")."),
         s("{ input: IndicatorsInput }"), s("IndicatorsSettings")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QJsonObject in = p.object("input");
          if (!p.ok())
            return p.error();
          take(in.toVariantMap());
          return settingsJson();
        });
  d.add({s("indicators.followCase"),
         s("Takes the study's catalogue and a case's zone (its circle or "
           "its fault traces) into the settings, not remembered."),
         s("{ caseId: string }"), s("IndicatorsSettings")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString caseId = p.string("caseId");
          if (!p.ok())
            return p.error();
          const study::StudyStore *st = backend().store();
          if (!st->isOpen())
            return noStudy();
          const study::Case *c = st->study().findCase(caseId);
          if (!c)
            return Result::fail(errors::kNotFound,
                                tr("The study has no case %1.").arg(caseId),
                                QJsonObject{{s("caseId"), caseId}});
          followCase(&st->study(), c);
          return settingsJson();
        });
  d.add({s("indicators.clearRegion"),
         s("Reads the catalogue setting again instead of a region's."), s("{}"),
         s("null")},
        [this](const QJsonObject &) {
          clearRegion();
          return Result();
        });
  d.add({s("indicators.recipeSettings"),
         s("The settings as a study recipe's; indicators.notMonths when the "
           "window or the step is not in months."),
         s("{}"), s("{ settings: Record<string, unknown> }")},
        [this](const QJsonObject &) -> Result {
          QString error;
          const QVariantMap m = recipeSettings(&error);
          if (m.isEmpty())
            return Result::fail(s("indicators.notMonths"), error);
          return QJsonObject{{s("settings"), jsonMap(m)}};
        });
  d.add({s("indicators.describe"),
         s("Reads the catalogue, applies the selection and reports the "
           "events kept (a job; indicators.said follows)."),
         s("{}"), s("{ jobId: number }")},
        [this](const QJsonObject &) -> Result {
          Error e;
          const quint64 id = describe(&e);
          if (!id)
            return e;
          return jobAnswer(id);
        });
  d.add({s("indicators.estimateMc"),
         s("Sets Mc to the maximum-curvature estimate plus 0.2 of the "
           "selected events (a job)."),
         s("{}"), s("{ jobId: number }")},
        [this](const QJsonObject &) -> Result {
          Error e;
          const quint64 id = estimateMc(&e);
          if (!id)
            return e;
          return jobAnswer(id);
        });
  d.add({s("indicators.fitConversion"),
         s("Fits a magnitude conversion on a national catalogue and saves "
           "it as JSON (a job); the settings then use it."),
         s("{ national: string; out: string }"), s("{ jobId: number }")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString national = p.string("national");
          const QString outPath = p.string("out");
          if (!p.ok())
            return p.error();
          Error e;
          const quint64 id = fitConversion(national, outPath, &e);
          if (!id)
            return e;
          return jobAnswer(id);
        });
  d.add({s("indicators.run"),
         s("Computes the indicators on the selected events (a job); "
           "indicators.busy while one runs, indicators.invalid for settings "
           "that cannot be used."),
         s("{}"), s("{ jobId: number }")},
        [this](const QJsonObject &) -> Result {
          Error e;
          const quint64 id = run(&e);
          if (!id)
            return e;
          return jobAnswer(id);
        });
  d.add({s("indicators.stop"), s("Stops the run."), s("{}"), s("null")},
        [this](const QJsonObject &) {
          stop();
          return Result();
        });
  d.add({s("indicators.state"), s("Whether a run runs, and what is shown."),
         s("{}"), s("IndicatorsState")},
        [this](const QJsonObject &) { return Result(state()); });
  d.add({s("indicators.open"),
         s("Shows a run folder: its window table and figures."),
         s("{ dir: string }"), s("IndicatorsResult")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString dir = p.string("dir");
          if (p.ok() && !QFileInfo(dir).isDir())
            p.invalid("dir", QStringLiteral("not a folder"));
          if (!p.ok())
            return p.error();
          open(dir);
          return shownJson();
        });
  d.add({s("indicators.clear"), s("Shows no run."), s("{}"), s("null")},
        [this](const QJsonObject &) {
          clear();
          return Result();
        });
  d.add({s("indicators.result"), s("The run folder shown, or null."), s("{}"),
         s("{ result: IndicatorsResult | null }")},
        [this](const QJsonObject &) -> Result {
          return QJsonObject{{s("result"), shown_.dir.isEmpty()
                                               ? QJsonValue()
                                               : QJsonValue(shownJson())}};
        });
  d.add({s("indicators.table"), s("The shown run's window table."), s("{}"),
         s("IndicatorsTable")},
        [this](const QJsonObject &) -> Result {
          const cbi::IndicatorTable &t = shown_.table;
          QJsonArray start, end, values;
          for (int r = 0; r < t.rows(); ++r) {
            start.append(jsonTime(t.start[size_t(r)]));
            end.append(jsonTime(t.end[size_t(r)]));
          }
          for (const std::vector<double> &col : t.values) {
            QJsonArray c;
            for (double v : col)
              c.append(jsonNumber(v));
            values.append(c);
          }
          return QJsonObject{{s("xLabel"), jsonStrings(t.xLabel)},
                             {s("start"), start},
                             {s("end"), end},
                             {s("columns"), jsonStrings(t.columns)},
                             {s("values"), values},
                             {s("risk"), jsonStrings(t.risk)}};
        });
  d.add(
      {s("indicators.keys"),
       s("The indicators' keys, in the order of their buttons: the start "
         "of the figure names each shows (\"\" for the rest)."),
       s("{}"), s("string[]")},
      [](const QJsonObject &) { return Result(jsonStrings(indicatorKeys())); });
  d.add({s("indicators.figuresOf"),
         s("The shown run's figures of one indicator (an index into "
           "indicators.keys)."),
         s("{ indicator: number }"), s("IndicatorsFigure[]")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const int index = p.integer("indicator");
          if (!p.ok())
            return p.error();
          QJsonArray out;
          for (const Figure &f : figuresOf(index))
            out.append(figureJson(f));
          return out;
        });
  d.add({s("indicators.recipes"), s("The study's indicators recipes."), s("{}"),
         s("IndicatorsRecipe[]")},
        [this](const QJsonObject &) -> Result {
          QJsonArray out;
          for (const study::Recipe *r : recipes())
            out.append(recipeJson(*r));
          return out;
        });
  d.add({s("indicators.status"),
         s("A recipe's cases done (count: read every run record) and one "
           "case's cell."),
         s("{ recipeId: string; caseId?: string; count?: boolean }"),
         s("IndicatorsStatus")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString recipeId = p.string("recipeId");
          const QString caseId = p.string("caseId", QString());
          const bool count = p.boolean("count", true);
          if (!p.ok())
            return p.error();
          const Status st = status(recipeId, caseId, count);
          return QJsonObject{
              {s("recipe"),
               st.recipe ? QJsonValue(recipeJson(*st.recipe)) : QJsonValue()},
              {s("done"), st.done},
              {s("all"), st.all},
              {s("caseState"),
               st.caseState ? QJsonValue(name(*st.caseState)) : QJsonValue()}};
        });
  d.add({s("indicators.showCaseRun"),
         s("Shows the case's finished run of the recipe, unless a run made "
           "here or a folder opened by hand is shown; answers the folder "
           "shown."),
         s("{ recipeId: string; caseId: string }"), s("{ dir: string }")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString recipeId = p.string("recipeId");
          const QString caseId = p.string("caseId");
          if (!p.ok())
            return p.error();
          showCaseRun(recipeId, caseId);
          return QJsonObject{{s("dir"), shown_.dir}};
        });
}

} // namespace skg::api
