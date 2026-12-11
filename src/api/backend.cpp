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
