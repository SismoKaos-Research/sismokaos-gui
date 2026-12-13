#include "modules/analysis/analysismodule.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QTimeZone>
#include <QFileInfo>
#include <QPointer>
#include <QTabWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <stdexcept>

#include "analysis/label.h"
#include "analysis/regions.h"
#include "cbi/catalog.h"
#include "core/defaults.h"
#include "jobs/jobmodel.h"
#include "jobs/taskjob.h"
#include "modules/analysis/catalogstep.h"
#include "modules/analysis/figuresstep.h"
#include "modules/analysis/regionspane.h"
#include "study/catalogs.h"

namespace skg {

namespace {
// Catalogs at least this long are filtered as a job.
constexpr size_t kFilterInBackground = 20000;

struct Text {
  Q_DECLARE_TR_FUNCTIONS(skg::CatalogFilter)
};

QDateTime dayStart(const QDate &d) {
  return QDateTime(d, QTime(0, 0), QTimeZone::UTC);
}
} // namespace

// ---- the filter ----

bool CatalogFilter::active() const {
  using Zone = cbi::CatalogSelection::Zone;
  return selection.zone != Zone::None || selection.homogenize ||
         selection.decluster || from || to || minMag > 0 || maxDepthKm > 0;
}

QString CatalogFilter::text() const {
  using Zone = cbi::CatalogSelection::Zone;
  QStringList parts;
  switch (selection.zone) {
  case Zone::None:
    break;
  case Zone::Eafz:
    parts << Text::tr("within %1 km of the East Anatolian Fault Zone")
                 .arg(selection.bufferKm, 0, 'f', 0);
    break;
  case Zone::GeoJson:
    parts << Text::tr("within %1 km of %2")
                 .arg(selection.bufferKm, 0, 'f', 0)
                 .arg(QFileInfo(selection.zoneFile).fileName());
    break;
  case Zone::Circle:
    parts << Text::tr("within %1 km of %2° N, %3° E")
                 .arg(selection.radiusKm, 0, 'f', 0)
                 .arg(selection.centerLat, 0, 'f', 2)
                 .arg(selection.centerLon, 0, 'f', 2);
    break;
  case Zone::Rect:
    parts << Text::tr("%1–%2° N · %3–%4° E")
                 .arg(selection.latMin, 0, 'f', 2)
                 .arg(selection.latMax, 0, 'f', 2)
                 .arg(selection.lonMin, 0, 'f', 2)
                 .arg(selection.lonMax, 0, 'f', 2);
    break;
  case Zone::Polygon:
    parts << (selection.areaName.isEmpty()
                  ? Text::tr("inside the polygon")
                  : Text::tr("inside %1").arg(selection.areaName));
    break;
  }
  if (from)
    parts << Text::tr("from %1").arg(from->toString(Qt::ISODate));
  if (to)
    parts << Text::tr("to %1").arg(to->toString(Qt::ISODate));
  if (minMag > 0)
    parts << Text::tr("M ≥ %1").arg(minMag, 0, 'f', 1);
  if (maxDepthKm > 0)
    parts << Text::tr("depth ≤ %1 km").arg(maxDepthKm, 0, 'f', 0);
  if (selection.homogenize)
    parts << Text::tr("homogenised magnitudes");
  if (selection.decluster)
    parts << Text::tr("mainshocks only");
  return parts.isEmpty() ? Text::tr("every event")
                         : parts.join(QStringLiteral(" · "));
}

std::vector<analysis::Event>
applyCatalogFilter(const std::vector<analysis::Event> &events,
                   const CatalogFilter &filter, QStringList *log) {
  cbi::Catalog c;
  c.events = events;
  std::stable_sort(c.events.begin(), c.events.end(),
                   [](const analysis::Event &a, const analysis::Event &b) {
                     return a.epoch < b.epoch;
                   });
  cbi::CatalogSelection sel = filter.selection;
  sel.start.reset();
  if (sel.zone != cbi::CatalogSelection::Zone::None || sel.homogenize ||
      sel.decluster)
    c = sel.apply(c, log);
  const double t0 = filter.from ? double(dayStart(*filter.from)
                                             .toSecsSinceEpoch())
                                : -1e300;
  const double t1 =
      filter.to ? double(dayStart(filter.to->addDays(1)).toSecsSinceEpoch())
                : 1e300;
  std::vector<analysis::Event> out;
  out.reserve(c.events.size());
  for (const analysis::Event &e : c.events) {
    if (e.epoch < t0 || e.epoch >= t1)
      continue;
    if (filter.minMag > 0 && e.mag < filter.minMag)
      continue;
    if (filter.maxDepthKm > 0 && e.depthKm > filter.maxDepthKm)
      continue;
    out.push_back(e);
  }
  if (log && (filter.from || filter.to || filter.minMag > 0 ||
              filter.maxDepthKm > 0))
    *log << QStringLiteral("Dates, magnitude and depth: %1 events")
                .arg(out.size());
  return out;
}

// ---- what the steps share ----

AnalysisShared::AnalysisShared(const AppContext &context, QObject *parent)
    : QObject(parent), ctx(context),
      state(std::make_shared<AnalysisState>()) {
  state->lang = defaults::figureLanguage(ctx.settings);
}

void AnalysisShared::say(const QString &message, bool warning) {
  message_ = message;
  warning_ = warning;
  emit messageChanged();
}

void AnalysisShared::ensureCatalog() {
  if (catalogWanted_)
    return;
  catalogWanted_ = true;
  emit catalogRequested();
}

void AnalysisShared::setCatalog(CatalogSource source, const QString &file,
                                double offsetHours, bool wait, bool force) {
  catalogWanted_ = true;
  const QString path = source == CatalogSource::BuiltIn ? QString() : file;
  const QString key = QStringLiteral("%1|%2|%3")
                          .arg(int(source))
                          .arg(path)
                          .arg(offsetHours);
  if (key == catalogKey_ && !force)
    return;
  catalogKey_ = key;
  struct Read {
    std::vector<analysis::Event> events;
    QString error;
    int points = -1; // a table of coordinates only
  };
  const auto read = [source, path, offsetHours] {
    Read r;
    if (source == CatalogSource::BuiltIn) {
      r.events = study::builtInEvents();
      return r;
    }
    if (path.isEmpty() || !QFileInfo::exists(path)) {
      r.error = path.isEmpty() ? QString() : QStringLiteral("missing");
      return r;
    }
    try {
      r.events = analysis::loadEvents(path, offsetHours);
    } catch (const std::exception &e) {
      r.error = QString::fromUtf8(e.what());
      try {
        r.points = int(analysis::loadPointTable(path).size());
      } catch (const std::exception &) {
      }
    }
    return r;
  };
  const auto take = [this, source, path, offsetHours, key](Read r) {
    if (key != catalogKey_)
      return; // a later choice took over
    catalogLoading_ = false;
    AnalysisState &s = *state;
    s.catalogSource = source;
    s.catalogOffsetHours = offsetHours;
    s.events = std::move(r.events);
    s.catalogPath = s.events.empty() ? QString() : path;
    s.catalogFile = path.isEmpty() || (r.error.size() && r.points < 0)
                        ? QString()
                        : path;
    switch (source) {
    case CatalogSource::BuiltIn:
      s.catalogName = tr("the built-in list");
      break;
    case CatalogSource::Study:
      s.catalogName = tr("the study's catalog (%1)")
                          .arg(QFileInfo(path).fileName());
      break;
    case CatalogSource::File:
      s.catalogName = QFileInfo(path).fileName();
      break;
    }
    if (source != CatalogSource::BuiltIn && path.isEmpty())
      say(QString());
    else if (r.error == QLatin1String("missing"))
      say(tr("%1 is not there.").arg(path), true);
    else if (!r.error.isEmpty() && r.points >= 0)
      say(tr("%1 has no Date and Magnitude columns: its %n epicentre(s) "
             "can be split into regions, the other steps need those "
             "columns.",
             nullptr, r.points)
              .arg(QFileInfo(path).fileName()));
    else if (!r.error.isEmpty())
      say(tr("Cannot read the catalog: %1").arg(r.error), true);
    else
      say(tr("Catalog: %n event(s)", nullptr, int(s.events.size())));
    emit catalogChanged();
    recompute();
    applyFilter(s.filter);
  };
  if (wait || !ctx.jobs || source == CatalogSource::BuiltIn || path.isEmpty()) {
    take(read());
    return;
  }
  catalogLoading_ = true;
  say(tr("Reading %1…").arg(QFileInfo(path).fileName()));
  auto result = std::make_shared<Read>();
  QPointer<AnalysisShared> self(this);
  Job *job = ctx.jobs->add(new TaskJob(
      tr("Read the earthquake catalog"), QStringLiteral("analysis"),
      QFileInfo(path).fileName(), [read, result](TaskContext &c) -> int {
        *result = read();
        c.log(result->error.isEmpty()
                  ? QStringLiteral("%1 events").arg(result->events.size())
                  : result->error);
        return result->error.isEmpty() ? 0 : 1;
      }));
  connect(job, &Job::stateChanged, this, [self, job, result, take] {
    if (!self || job->state() == Job::State::Running ||
        job->state() == Job::State::Queued)
      return;
    if (job->state() == Job::State::Cancelled)
      result->error = tr("stopped");
    take(std::move(*result));
  });
}

void AnalysisShared::applyFilter(const CatalogFilter &filter, bool wait) {
  state->filter = filter;
  const int serial = ++filterSerial_;
  const auto events = std::make_shared<std::vector<analysis::Event>>(
      state->events);
  struct Out {
    std::vector<analysis::Event> selected;
    QString error;
  };
  const auto work = [events, filter] {
    Out o;
    try {
      o.selected = applyCatalogFilter(*events, filter);
    } catch (const std::exception &e) {
      o.error = QString::fromUtf8(e.what());
    }
    return o;
  };
  const auto take = [this, serial](Out o) {
    if (serial != filterSerial_)
      return;
    filtering_ = false;
    state->selected = std::move(o.selected);
    state->selectionReady = o.error.isEmpty();
    if (!o.error.isEmpty())
      say(tr("Cannot apply the selection: %1").arg(o.error), true);
    emit selectionChanged();
  };
  const bool heavy = events->size() >= kFilterInBackground ||
                     filter.selection.decluster ||
                     filter.selection.homogenize;
  if (wait || !ctx.jobs || !heavy) {
    take(work());
    return;
  }
  filtering_ = true;
  emit selectionChanged();
  auto result = std::make_shared<Out>();
  QPointer<AnalysisShared> self(this);
  Job *job = ctx.jobs->add(new TaskJob(
      tr("Select the catalog's events"), QStringLiteral("analysis"),
      filter.text(), [work, result](TaskContext &c) -> int {
        *result = work();
        c.log(result->error.isEmpty()
                  ? QStringLiteral("%1 events kept")
                        .arg(result->selected.size())
                  : result->error);
        return result->error.isEmpty() ? 0 : 1;
      }));
  connect(job, &Job::stateChanged, this, [self, job, result, take] {
    if (!self || job->state() == Job::State::Running ||
        job->state() == Job::State::Queued)
      return;
    take(std::move(*result));
  });
}

void AnalysisShared::setFaults(const QString &path, bool wait) {
  const QString p = path.trimmed();
  if (p == state->faultsPath && (!p.isEmpty() || state->faults.empty()))
    return;
  if (ctx.settings)
    ctx.settings->setValue(QStringLiteral("analysis/faults"), p);
  const auto take = [this, p](std::optional<analysis::FaultIndex> faults,
                              const QString &error) {
    state->faults = faults ? std::move(*faults) : analysis::FaultIndex();
    state->faultsPath = faults ? p : QString();
    if (!error.isEmpty())
      say(tr("Cannot read the shapefile: %1").arg(error), true);
    else if (faults)
      say(tr("Faults: %n segment(s)", nullptr,
             int(state->faults.faults().size())));
    emit faultsChanged();
    recompute();
  };
  if (p.isEmpty() || !QFileInfo::exists(p)) {
    take(std::nullopt, QString());
    return;
  }
  const auto read = [p]() -> std::pair<std::optional<analysis::FaultIndex>,
                                       QString> {
    try {
      return {analysis::loadFaults(p), QString()};
    } catch (const std::exception &e) {
      return {std::nullopt, QString::fromUtf8(e.what())};
    }
  };
  if (wait || !ctx.jobs) {
    auto [f, e] = read();
    take(std::move(f), e);
    return;
  }
  auto result = std::make_shared<
      std::pair<std::optional<analysis::FaultIndex>, QString>>();
  QPointer<AnalysisShared> self(this);
  Job *job = ctx.jobs->add(new TaskJob(
      tr("Read the fault lines"), QStringLiteral("analysis"),
      QFileInfo(p).fileName(), [read, result](TaskContext &c) -> int {
        *result = read();
        c.log(result->second.isEmpty() ? QStringLiteral("ok")
                                       : result->second);
        return result->second.isEmpty() ? 0 : 1;
      }));
  connect(job, &Job::stateChanged, this, [self, job, result, take] {
    if (!self || job->state() == Job::State::Running ||
        job->state() == Job::State::Queued)
      return;
    take(std::move(result->first), result->second);
  });
}

void AnalysisShared::recompute() {
  AnalysisState &s = *state;
  s.spanStart = s.spanEnd = 0;
  s.eventsAtStation.clear();
  s.mainEvent.reset();
  if (s.hasTable()) {
    double lo = 1e18, hi = -1e18;
    for (int r = 0; r < s.table.rows; ++r)
      if (const auto span = analysis::windowSpan(s.table, r, s.winSec)) {
        lo = std::min(lo, span->start);
        hi = std::max(hi, span->end);
      }
    if (hi > lo) {
      s.spanStart = lo;
      s.spanEnd = hi;
    }
  }
  if (s.position && !s.events.empty()) {
    std::vector<analysis::Event> inRange;
    if (s.spanEnd > s.spanStart) {
      // Whole UTC days, as SCAP (the last day included).
      analysis::EventQuery q;
      q.startEpoch = std::floor(s.spanStart / 86400.0) * 86400.0;
      q.endEpoch = std::ceil(s.spanEnd / 86400.0) * 86400.0;
      inRange = analysis::selectEvents(s.events, q);
    } else
      inRange = s.events;
    s.eventsAtStation =
        analysis::eventsForStation(inRange, s.position->lat, s.position->lon);
    s.mainEvent = analysis::mainEvent(s.eventsAtStation);
  }
  emit changed();
}

// ---- the module ----

namespace {
struct AnalysisSteps {
  CatalogStep *catalog;
  RegionsPane *regions;
  FiguresStep *figures;
};

AnalysisSteps makeSteps(AppContext &ctx, QWidget *parent) {
  // The shared part lives as long as the first step's widget.
  auto *catalog = new CatalogStep(ctx, nullptr, parent);
  AnalysisShared *shared = catalog->shared();
  return {catalog, new RegionsPane(shared, parent),
          new FiguresStep(shared, parent)};
}
} // namespace

QWidget *AnalysisModule::createWidget(AppContext &ctx, QWidget *parent) {
  auto *tabs = new QTabWidget(parent);
  tabs->setObjectName(QStringLiteral("analysisSteps"));
  const AnalysisSteps s = makeSteps(ctx, tabs);
  tabs->addTab(s.catalog, tr("Catalog and area"));
  tabs->addTab(s.regions, tr("Sub-regions (SOM)"));
  tabs->addTab(s.figures, tr("Figures"));
  return tabs;
}

QList<Step> AnalysisModule::createSteps(AppContext &ctx, QWidget *parent) {
  const AnalysisSteps s = makeSteps(ctx, parent);
  Step catalog;
  catalog.id = QStringLiteral("analysis.catalog");
  catalog.group = groups::kCatalog;
  catalog.title = [] { return tr("Catalog and area"); };
  catalog.description = [] {
    return tr("The earthquake catalog and which of its events are kept: "
              "dates, magnitude, depth, a fault zone or an area");
  };
  catalog.widget = s.catalog;
  catalog.order = 10;
  Step regions;
  regions.id = QStringLiteral("analysis.regions");
  regions.group = groups::kCatalog;
  regions.title = [] { return tr("Sub-regions (SOM)"); };
  regions.description = [] {
    return tr("The kept events split into seismic regions by a "
              "self-organising map, and by Mean Shift");
  };
  regions.widget = s.regions;
  regions.order = 20;
  Step figures;
  figures.id = QStringLiteral("analysis.figures");
  figures.group = groups::kWaveform;
  figures.title = [] { return tr("Figures"); };
  figures.description = [] {
    return tr("A station's feature table: the earthquakes around the "
              "station, labelled windows, metric figures and station "
              "comparison grids");
  };
  figures.widget = s.figures;
  figures.order = 40;
  return {catalog, regions, figures};
}

} // namespace skg
