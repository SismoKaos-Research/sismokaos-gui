#include "api/backend.h"

#include "api/casesservice.h"
#include "api/catalogservice.h"
#include "api/classificationservice.h"
#include "api/compareservice.h"
#include "api/convert.h"
#include "api/dispatcher.h"
#include "api/earlywarningservice.h"
#include "api/featuresservice.h"
#include "api/homeservice.h"
#include "api/indicatorsservice.h"
#include "api/jobsservice.h"
#include "api/mapservice.h"
#include "api/runsservice.h"
#include "api/settingsservice.h"
#include "api/studyservice.h"
#include "api/tdvmsservice.h"
#include "jobs/jobmodel.h"
#include "study/activecase.h"
#include "study/store.h"

namespace skg::api {

struct Backend::Owned {
  std::unique_ptr<JobModel> jobs;
  std::unique_ptr<study::StudyStore> study; // owns its ActiveCase
};

namespace {

// The parts of the API as the reference lists them (Dispatcher::markdown).
void declareAreas(Dispatcher &d) {
  const auto area = [&d](const char *name, const char *title,
                         const char *summary) {
    d.addArea({QString::fromLatin1(name), QString::fromUtf8(title),
               QString::fromUtf8(summary)});
  };
  area("rpc", "The API itself",
       "The whole contract, as `skg-core --describe` gives it.");
  area("jobs", "Jobs",
       "The long work of this session: tool runs, downloads, scans. Every "
       "method that starts work answers with its `jobId`; follow it with "
       "the `job.*` events, stop it with `jobs.cancel`.");
  area("study", "The open study",
       "Opening, creating, closing and reading again a study folder. A study "
       "is open in one process at a time (`study.locked`).");
  area("active", "The active case",
       "The case and station every page works on.");
  area("cases", "Cases and study inputs",
       "The earthquakes (and reference dates) the study analyses, their "
       "stations, the waveform scan, and the study's inputs: catalogue, "
       "station list, waveform folders.");
  area("recipes", "Recipes",
       "A tool's settings, run the same way on every case.");
  area("runs", "Runs",
       "The matrix of every recipe on every case (and station), the queue, "
       "the runs and their logs.");
  area("catalog", "Earthquake catalogue",
       "Reading a catalogue, the filter, the kept events, labels, the grid, "
       "sub-regions and the figures drawn from it.");
  area("map", "Map",
       "Earthquakes and stations for the map and its time slider, picks and "
       "areas.");
  area("indicators", "Seismicity indicators",
       "The catalogue-based indicators: settings, runs, results.");
  area("tdvms", "Getting waveforms",
       "TDVMS campaigns and the request ledger, FDSN downloads, coverage, "
       "and the guide that gets a case's missing waveforms.");
  area("features", "Feature extraction",
       "Filtering, windowing and chaos features: settings, preview, runs, "
       "result tables.");
  area("classification", "Machine learning",
       "The dataset and its classes, the models, tuning, runs and "
       "experiments.");
  area("compare", "Comparison across cases",
       "One recipe's results across cases: scores and series.");
  area("home", "Home", "The overview of the open study and the next step.");
  area("settings", "Settings",
       "The application's settings, its language and the external tools.");
  area("app", "The application", "Version, diagnostics and the update check.");
  area("earlyWarning", "Early warning",
       "The bundled ayzek: its form, running it, the events it reports.");
}

Backend::Parts completed(Backend::Parts p) {
  Q_ASSERT(p.settings && p.jobs && p.study);
  if (!p.active)
    p.active = study::ActiveCase::of(p.study);
  if (!p.active)
    p.active = new study::ActiveCase(p.study);
  return p;
}
} // namespace

Backend::Backend(const Parts &parts, QObject *parent)
    : QObject(parent), parts_(completed(parts)),
      dispatcher_(new Dispatcher(this)) {
  jobs_ = new JobsService(*this);
  study_ = new StudyService(*this);
  cases_ = new CasesService(*this);
  runs_ = new RunsService(*this);
  catalog_ = new CatalogService(*this);
  map_ = new MapService(*this);
  indicators_ = new IndicatorsService(*this);
  tdvms_ = new TdvmsService(*this);
  features_ = new FeaturesService(*this);
  classification_ = new ClassificationService(*this);
  compare_ = new CompareService(*this);
  home_ = new HomeService(*this);
  settings_ = new SettingsService(*this);
  earlyWarning_ = new EarlyWarningService(*this);

  declareTypes(*dispatcher_);
  declareAreas(*dispatcher_);
  for (Service *s : std::initializer_list<Service *>{
           jobs_, study_, cases_, runs_, catalog_, map_, indicators_, tdvms_,
           features_, classification_, compare_, home_, settings_,
           earlyWarning_})
    s->install(*dispatcher_);
  for (Service *s : findChildren<Service *>(Qt::FindDirectChildrenOnly))
    s->started();
}

Backend::~Backend() {
  // The services go before the parts they watch (owned_ is destroyed after
  // this body, the children of this object in ~QObject, which is later
  // still): delete them now.
  qDeleteAll(findChildren<Service *>(Qt::FindDirectChildrenOnly));
  delete dispatcher_;
}

std::unique_ptr<Backend> Backend::standalone(QSettings *settings) {
  auto owned = std::make_unique<Owned>();
  owned->jobs = std::make_unique<JobModel>();
  owned->study = std::make_unique<study::StudyStore>(settings);
  Parts parts{settings, owned->jobs.get(), owned->study.get(),
              new study::ActiveCase(owned->study.get())};
  auto b = std::make_unique<Backend>(parts);
  b->owned_ = std::move(owned);
  return b;
}

} // namespace skg::api
