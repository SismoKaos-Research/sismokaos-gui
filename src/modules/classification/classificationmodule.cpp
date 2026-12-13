#include "modules/classification/classificationmodule.h"

#include <QScopedValueRollback>
#include <QTabWidget>

#include <algorithm>

#include "api/backend.h"
#include "api/classificationservice.h"
#include "jobs/jobmodel.h"
#include "modules/classification/classificationsteps.h"
#include "study/activecase.h"
#include "study/store.h"
#include "studyui/studyinputs.h"

namespace skg {

// ---------------------------------------------------------------- module

QList<Step> ClassificationModule::createSteps(AppContext &ctx,
                                              QWidget *parent) {
  // One MlFields for the four steps; it lives as long as any of them.
  std::shared_ptr<MlFields> shared(new MlFields(ctx));
  MlFields *c = shared.get();
  auto *dataset = new DatasetStep(c, parent);
  auto *models = new ModelsStep(c, parent);
  auto *tuning = new TuningStep(c, parent);
  auto *results = new ResultsStep(c, parent);
  for (MlStep *s : std::initializer_list<MlStep *>{dataset, models, tuning,
                                                   results})
    s->share(shared);
  c->fill();
  const auto step = [](const char *id, int order, QWidget *w,
                       std::function<QString()> title,
                       std::function<QString()> description) {
    Step s;
    s.id = QLatin1String(id);
    s.group = groups::kMl;
    s.order = order;
    s.widget = w;
    s.title = std::move(title);
    s.description = std::move(description);
    return s;
  };
  return {
      step("classification.dataset", 10, dataset,
           [] { return tr("Dataset and classes"); },
           [] {
             return tr("The windows the models learn from, the classes of "
                       "days before the event, and the split by day");
           }),
      step("classification.models", 20, models, [] { return tr("Models"); },
           [] {
             return tr("Which models are trained, and how the features are "
                       "scaled");
           }),
      step("classification.tuning", 30, tuning, [] { return tr("Tuning"); },
           [] {
             return tr("How the best parameters are chosen, the steps of a "
                       "run and the parameter grids");
           }),
      step("classification.results", 40, results,
           [] { return tr("Results and comparison"); },
           [] {
             return tr("Every case's scores beside the baseline, then the "
                       "experiments with their figures and report");
           })};
}

QWidget *ClassificationModule::createWidget(AppContext &ctx, QWidget *parent) {
  auto *tabs = new QTabWidget(parent);
  for (const Step &s : createSteps(ctx, tabs))
    tabs->addTab(s.widget, s.title());
  return tabs;
}

// ---------------------------------------------------------------- fields

MlFields::MlFields(const AppContext &ctx, QObject *parent)
    : QObject(parent), ctx_(ctx) {
  api::ClassificationService &s = service();
  // Settings replaced by the service (a project read, TOML, the study's
  // case) go into the fields; those the fields gave it are there already.
  connect(&s, &api::ClassificationService::settingsChanged, this, [this] {
    if (!applying_)
      fill();
  });
  connect(&s, &api::ClassificationService::messageChanged, this,
          [this] { say(service().message(), service().messageWarns()); });
  // A station sent from the Map.
  if (ctx_.nav)
    connect(ctx_.nav, &Navigator::requested, this,
            [this](const QString &id, const QVariantMap &args) {
              if ((id == QLatin1String("classification") ||
                   id.startsWith(QLatin1String("classification."))) &&
                  args.contains(QStringLiteral("station")))
                takeStation(args);
            });
}

bool MlFields::takeStation(const QVariantMap &args) {
  return service().takeStation(
      args.value(QStringLiteral("station")).toString());
}

api::ClassificationService &MlFields::service() const {
  return ctx_.api->classification();
}

void MlFields::addPart(QObject *owner,
                       std::function<void(const sfc::Settings &)> fill,
                       std::function<bool(sfc::Settings &, QString *)> read) {
  parts_ << Part{owner, std::move(fill), std::move(read)};
}

void MlFields::fill() {
  const sfc::Settings s = service().settings();
  for (const Part &p : std::as_const(parts_))
    if (p.owner && p.fill)
      p.fill(s);
  emit filled();
}

bool MlFields::apply(QString *error) {
  sfc::Settings s = service().settings();
  for (const Part &p : std::as_const(parts_))
    if (p.owner && p.read && !p.read(s, error))
      return false;
  api::Error e;
  const QScopedValueRollback<bool> mine(applying_, true);
  if (service().setSettings(s, &e))
    return true;
  if (error)
    *error = e.message;
  return false;
}

void MlFields::edited() {
  QString err;
  if (apply(&err))
    service().rebuildDataset();
  else
    say(err, true);
}

void MlFields::say(const QString &message, bool warning) {
  message_ = message;
  warns_ = warning;
  emit messageChanged();
}

void MlFields::setStudyBar(StudyInputsBar *bar) {
  studyBar_ = bar;
  connect(bar, &StudyInputsBar::inputsChanged, this, &MlFields::followBar);
  connect(bar, &StudyInputsBar::recipeRequested, this, [this] {
    if (studyBar_)
      studyBar_->saveRecipe(service().recipeSettings());
  });
  followBar();
}

void MlFields::followBar() {
  // The bar's choice is the service's: the study's case and station, or
  // the hand-made project.
  if (!studyBar_)
    return;
  const study::Case *c = studyBar_->currentCase();
  const study::StationRef *st = studyBar_->currentStation();
  service().useStudy(studyBar_->active() && studyBar_->study(),
                     c ? c->id : QString(), st ? st->code : QString());
}

void MlFields::runRecipe(bool oneCell) {
  const QString id = service().recipeId();
  if (!ctx_.nav || id.isEmpty())
    return;
  // The Runs page queues the cells; the user stays on the step.
  QVariantMap args{{QStringLiteral("runRecipe"), id}, {kNavShow, false}};
  if (oneCell) {
    const study::ActiveCase *a = ctx_.api->active();
    if (!a || a->caseId().isEmpty() || a->station().isEmpty())
      return;
    args.insert(QStringLiteral("case"), a->caseId());
    args.insert(QStringLiteral("station"), a->station());
  }
  // What the request adds: started jobs and cells that wait their turn.
  const auto going = [this] {
    return (ctx_.jobs ? ctx_.jobs->rowCount() : 0) +
           (ctx_.queue ? ctx_.queue->waiting() : 0);
  };
  const int before = going();
  ctx_.nav->show(QStringLiteral("runs"), args);
  service().noteQueued(std::max(0, going() - before));
}

} // namespace skg
