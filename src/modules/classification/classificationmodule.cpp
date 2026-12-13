#include "modules/classification/classificationmodule.h"

#include <QDir>
#include <QFileInfo>
#include <QPointer>
#include <QSet>
#include <QTabWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

#include "analysis/label.h"
#include "jobs/jobmodel.h"
#include "jobs/taskjob.h"
#include "modules/classification/classificationsteps.h"
#include "modules/study/comparepage.h"
#include "sfc/experiments.h"
#include "sfc/run.h"
#include "study/activecase.h"
#include "study/runs.h"
#include "study/store.h"
#include "studyui/studyinputs.h"

namespace skg {

namespace {
const QString kProject = QStringLiteral("classification/project");
const QString kSource = QStringLiteral("classification/source");
const QString kQuick = QStringLiteral("classification/quick");
const QString kBand = QStringLiteral("classification/band");
} // namespace

// ---------------------------------------------------------------- module

QList<Step> ClassificationModule::createSteps(AppContext &ctx,
                                              QWidget *parent) {
  // One controller for the four steps; it lives as long as any of them.
  std::shared_ptr<ClassificationController> shared(
      new ClassificationController(ctx));
  ClassificationController *c = shared.get();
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

// ------------------------------------------------------------ controller

ClassificationController::ClassificationController(const AppContext &ctx,
                                                   QObject *parent)
    : QObject(parent), ctx_(ctx),
      state_(std::make_shared<ClassificationState>()),
      steps_(sfc::allSteps()) {
  if (ctx_.settings) {
    projectText_ = ctx_.settings->value(kProject).toString();
    sourceText_ = ctx_.settings->value(kSource).toString();
    quick_ = ctx_.settings->value(kQuick, false).toBool();
    band_ = ctx_.settings->value(kBand).toString();
  }
  // What the status and the run buttons say follows the study, the active
  // case, the recipe chosen for the scores and the runs that end.
  if (ctx_.study) {
    connect(ctx_.study, &study::StudyStore::changed, this,
            &ClassificationController::cellsChanged);
    if (study::ActiveCase *a = ctx_.active ? ctx_.active
                                           : study::ActiveCase::of(ctx_.study))
      connect(a, &study::ActiveCase::changed, this,
              &ClassificationController::cellsChanged);
    if (CompareModel *m = CompareModel::of(ctx_))
      connect(m, &CompareModel::choicesChanged, this,
              &ClassificationController::cellsChanged);
  }
  if (ctx_.jobs)
    connect(ctx_.jobs, &JobModel::jobFinished, this, [this](Job *job) {
      if (job && job->tool() == study::kToolClassification)
        emit cellsChanged();
    });
  if (ctx_.nav)
    connect(ctx_.nav, &Navigator::requested, this,
            [this](const QString &id, const QVariantMap &args) {
              if ((id == QLatin1String("classification") ||
                   id.startsWith(QLatin1String("classification."))) &&
                  args.contains(QStringLiteral("station")))
                takeStation(args);
            });
}

bool ClassificationController::takeStation(const QVariantMap &args) {
  const QString code =
      args.value(QStringLiteral("station")).toString().trimmed().toUpper();
  if (code.isEmpty())
    return false;
  if (!usingStudy()) {
    say(tr("%1 was not chosen: the steps read the labelled windows chosen "
           "here, not a station. Open a study whose cases tick %1 (and use "
           "its inputs) to work on its feature table.")
            .arg(code),
        true);
    return false;
  }
  study::ActiveCase *a =
      ctx_.active ? ctx_.active : study::ActiveCase::of(ctx_.study);
  if (!a && studyBar_)
    a = studyBar_->activeCase();
  if (a && a->selectStation(code))
    return true;
  say(tr("%1 is in none of the study's cases, so it has no feature table "
         "here. Tick it in a case on the Cases step and run the features "
         "recipe first.")
          .arg(code),
      true);
  return false;
}

void ClassificationController::addPart(
    QObject *owner, std::function<void(const sfc::Settings &)> fill,
    std::function<bool(sfc::Settings &, QString *)> read) {
  parts_ << Part{owner, std::move(fill), std::move(read)};
}

void ClassificationController::fill() {
  for (const Part &p : std::as_const(parts_))
    if (p.owner && p.fill)
      p.fill(state_->settings);
  emit settingsFilled();
}

bool ClassificationController::apply(QString *error) {
  sfc::Settings s = state_->settings;
  for (const Part &p : std::as_const(parts_))
    if (p.owner && p.read && !p.read(s, error))
      return false;
  try {
    s.labelToClass();
  } catch (const std::exception &e) {
    if (error)
      *error = QString::fromUtf8(e.what());
    return false;
  }
  state_->settings = s;
  return true;
}

void ClassificationController::edited() {
  QString err;
  if (apply(&err))
    rebuildDataset();
  else
    say(err, true);
}

void ClassificationController::say(const QString &message, bool warning) {
  message_ = message;
  warns_ = warning;
  emit messageChanged();
}

// ------------------------------------------------------------ the study

void ClassificationController::setStudyBar(StudyInputsBar *bar) {
  studyBar_ = bar;
  connect(bar, &StudyInputsBar::inputsChanged, this,
          &ClassificationController::applyStudyInputs);
  connect(bar, &StudyInputsBar::inputsChanged, this,
          &ClassificationController::cellsChanged);
  connect(bar, &StudyInputsBar::recipeRequested, this, [this] {
    if (studyBar_)
      studyBar_->saveRecipe(recipeSettings());
  });
}

bool ClassificationController::usingStudy() const {
  return studyBar_ && studyBar_->active() && studyBar_->study();
}

QString ClassificationController::recipeId() const {
  if (!ctx_.study || !ctx_.study->isOpen())
    return {};
  const study::Study &s = ctx_.study->study();
  if (CompareModel *m = CompareModel::of(ctx_))
    if (const study::Recipe *r = s.findRecipe(m->scoreRecipe());
        r && r->tool == study::kToolClassification)
      return r->id;
  for (const study::Recipe &r : s.recipes)
    if (r.tool == study::kToolClassification)
      return r.id;
  return {};
}

QString ClassificationController::cellStatus(Pill::Kind *kind) const {
  *kind = Pill::Kind::Missing;
  if (!ctx_.study || !ctx_.study->isOpen())
    return {};
  const study::Study &s = ctx_.study->study();
  const study::Recipe *r = s.findRecipe(recipeId());
  study::ActiveCase *a =
      ctx_.active ? ctx_.active : study::ActiveCase::of(ctx_.study);
  const study::Case *c = a ? a->currentCase() : nullptr;
  if (!r)
    return tr("no classification recipe yet");
  if (!c || a->station().isEmpty())
    return {};
  const study::Cell cell = study::cellOf(s, *c, a->station(), *r);
  QString word;
  switch (cell.state) {
  case study::CellState::Done:
    *kind = Pill::Kind::Ok;
    word = tr("✓ done");
    break;
  case study::CellState::Stale:
    *kind = Pill::Kind::Stale;
    word = tr("↻ stale");
    break;
  case study::CellState::Failed:
    *kind = Pill::Kind::Failed;
    word = tr("✕ failed");
    break;
  case study::CellState::Blocked:
    word = tr("⏸ waiting");
    break;
  case study::CellState::Missing:
    word = tr("○ missing");
    break;
  case study::CellState::NotApplicable:
    return {};
  }
  return tr("%1 · %2").arg(r->name, word);
}

int ClassificationController::cellsToRun() const {
  if (!ctx_.study || !ctx_.study->isOpen())
    return 0;
  const study::Study &s = ctx_.study->study();
  const study::Recipe *r = s.findRecipe(recipeId());
  if (!r)
    return 0;
  int n = 0;
  for (const study::Case &c : s.cases)
    for (const study::StationRef &st : c.stations) {
      const study::CellState state = study::cellOf(s, c, st.code, *r).state;
      n += state == study::CellState::Missing ||
                   state == study::CellState::Stale ||
                   state == study::CellState::Failed
               ? 1
               : 0;
    }
  return n;
}

void ClassificationController::runRecipe(bool oneCell) {
  const QString id = recipeId();
  if (!ctx_.nav || id.isEmpty())
    return;
  // The Runs page queues the cells; the user stays on the step.
  QVariantMap args{{QStringLiteral("runRecipe"), id}, {kNavShow, false}};
  if (oneCell) {
    study::ActiveCase *a =
        ctx_.active ? ctx_.active : study::ActiveCase::of(ctx_.study);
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
  const int added = std::max(0, going() - before);
  const study::Recipe *r = ctx_.study->study().findRecipe(id);
  const QString name = r ? r->name : id;
  if (added > 0)
    say(tr("\"%1\": %n cell(s) started or queued. The strip at the bottom "
           "shows how they go; Home's Runs tab has every cell.",
           nullptr, added)
            .arg(name));
  else
    say(tr("\"%1\": nothing was started. The cells are done, running, "
           "queued or waiting for something (Home's Runs tab says what).")
            .arg(name));
  emit cellsChanged();
}

QString ClassificationController::studyTable() const {
  if (!studyBar_)
    return {};
  const study::Study *s = studyBar_->study();
  const study::Case *c = studyBar_->currentCase();
  const study::StationRef *st = studyBar_->currentStation();
  if (!s || !c || !st)
    return {};
  // The features recipe the classification recipe builds on, else the
  // first whose run on this station is finished.
  QString wanted;
  if (const study::Recipe *r = s->findRecipe(recipeId()))
    wanted = r->settings.value(QStringLiteral("features_recipe")).toString();
  const QString name = band_.isEmpty() ? QStringLiteral("features")
                                       : QStringLiteral("features_") + band_;
  for (int pass = 0; pass < 2; ++pass)
    for (const study::Recipe &r : s->recipes) {
      if (r.tool != study::kToolFeatures ||
          (pass == 0 && r.id != wanted) || (pass == 1 && r.id == wanted))
        continue;
      const study::Cell cell = study::cellOf(*s, *c, st->code, r);
      if (cell.state != study::CellState::Done || !cell.record)
        continue;
      const QString rel = cell.record->outputs.value(name).toString();
      if (!rel.isEmpty())
        return QDir(cell.dir).filePath(rel);
    }
  return {};
}

void ClassificationController::setBand(const QString &band) {
  if (band == band_)
    return;
  band_ = band;
  if (ctx_.settings)
    ctx_.settings->setValue(kBand, band_);
  applyStudyInputs();
}

void ClassificationController::applyStudyInputs() {
  if (!studyBar_)
    return;
  const study::Study *s = studyBar_->study();
  const study::Case *c = studyBar_->currentCase();
  const study::StationRef *st = studyBar_->currentStation();
  if (!s || !c || !st)
    return;
  // The event and the station are the case's.
  state_->settings.station = st->code;
  state_->settings.earthquakeName = c->id;
  state_->settings.eqDate = c->time.date();
  state_->settings.eqCutoffHour = c->time.time().hour();
  fill();
  const QString table = studyTable();
  if (!table.isEmpty() && sourceText_ != table) {
    sourceText_ = table;
    emit projectChanged();
    if (shownOnce_)
      loadSource();
  } else if (shownOnce_) {
    rebuildDataset();
  }
}

// -------------------------------------------------------- the hand project

void ClassificationController::setProject(const QString &dir) {
  projectText_ = dir.trimmed();
  state_->projectDir = projectText_;
  state_->projectFile = state_->projectDir.isEmpty()
                            ? QString()
                            : QDir(state_->projectDir).filePath("project.toml");
  if (!state_->projectDir.isEmpty() && ctx_.settings)
    ctx_.settings->setValue(kProject, state_->projectDir);
  if (!state_->projectFile.isEmpty() &&
      QFileInfo::exists(state_->projectFile)) {
    try {
      state_->settings = sfc::Settings::load(state_->projectFile);
      // Said for the hand-made project only; with the study it is behind
      // the "without a study" switch.
      if (!usingStudy())
        say(tr("Loaded %1").arg(state_->projectFile));
    } catch (const std::exception &e) {
      say(tr("Cannot read %1: %2")
              .arg(state_->projectFile, QString::fromUtf8(e.what())),
          true);
    }
  } else if (!state_->projectDir.isEmpty() && !usingStudy())
    say(tr("New project: the settings are the defaults until you save "
           "project.toml."));
  emit projectChanged();
  // sfc's own feature table, when the project has one
  const QString table = sfc::resultsDir(state_->projectDir, state_->settings) +
                        '/' + state_->settings.station +
                        QStringLiteral("_N_features_labeled.csv");
  if (sourceText_.isEmpty() && QFileInfo::exists(table)) {
    sourceText_ = table;
    loadSource();
  } else
    rebuildDataset();
  fill();
  emit experimentsChanged();
  emit runningChanged(); // what can be run
}

void ClassificationController::setSource(const QString &path) {
  sourceText_ = path.trimmed();
  emit projectChanged();
  loadSource();
}

void ClassificationController::loadSource() {
  const QString path = sourceText_;
  state_->sourcePath = path;
  state_->table.reset();
  state_->tableColumns.clear();
  state_->dataset.reset();
  if (path.isEmpty() || !QFileInfo::exists(path)) {
    rebuildDataset();
    return;
  }
  if (ctx_.settings && !usingStudy())
    ctx_.settings->setValue(kSource, path);
  state_->sourceIsSfcCsv =
      path.endsWith(QLatin1String("_features_labeled.csv"));
  if (state_->sourceIsSfcCsv) {
    fill();
    rebuildDataset();
    return;
  }
  // A feature table can be hundreds of megabytes: read it as a job, not on
  // the interface's thread.
  dataInfo_ = tr("Reading %1…").arg(QFileInfo(path).fileName());
  emit datasetChanged();
  QPointer<ClassificationController> self(this);
  auto table = std::make_shared<std::optional<fx::NpyTable>>();
  ctx_.jobs->add(new TaskJob(
      tr("Read the feature table"), QStringLiteral("sfc"),
      QFileInfo(path).fileName(), [self, path, table](TaskContext &ctx) -> int {
        QString error;
        try {
          *table = analysis::loadTable(path);
        } catch (const std::exception &e) {
          error = QString::fromUtf8(e.what());
          ctx.log(error);
        }
        QMetaObject::invokeMethod(
            self.data(),
            [self, path, table, error] {
              if (self)
                self->sourceLoaded(path, table, error);
            },
            Qt::QueuedConnection);
        return error.isEmpty() ? 0 : 1;
      }));
}

void ClassificationController::sourceLoaded(
    const QString &path, std::shared_ptr<std::optional<fx::NpyTable>> table,
    const QString &error) {
  if (state_->sourcePath != path)
    return; // another source was chosen meanwhile
  if (!error.isEmpty() || !table->has_value()) {
    say(tr("Cannot read %1: %2").arg(path, error), true);
  } else {
    state_->table = std::move(*table);
    for (const fx::NpyField &f : state_->table->fields)
      if (!f.dtype.contains('U') && f.name != QLatin1String("Zaman_Dk"))
        state_->tableColumns << f.name;
    // Default features for an fx table: the N component's own features.
    bool anyKnown = false;
    for (const QString &f : state_->settings.featureColumns)
      anyKnown = anyKnown || state_->tableColumns.contains(f);
    if (!anyKnown) {
      QStringList defaults;
      for (const QString &c : state_->tableColumns)
        if (c.startsWith(QLatin1String("N_")) &&
            !c.endsWith(QLatin1String("_DEV")) &&
            !c.endsWith(QLatin1String("_INTERP_FRAC")))
          defaults << c;
      if (!defaults.isEmpty())
        state_->settings.featureColumns = defaults;
    }
  }
  fill();
  rebuildDataset();
}

void ClassificationController::shown() {
  if (shownOnce_)
    return;
  shownOnce_ = true;
  // What was open last is read when a step is first looked at, not while
  // the application starts.
  QTimer::singleShot(0, this, [this] {
    const QString saved =
        ctx_.settings ? ctx_.settings->value(kProject).toString() : QString();
    if (!saved.isEmpty())
      setProject(saved);
    if (sourceText_.isEmpty() && ctx_.settings)
      sourceText_ = ctx_.settings->value(kSource).toString();
    applyStudyInputs();
    if (!sourceText_.isEmpty() && state_->sourcePath != sourceText_)
      loadSource();
    emit projectChanged();
    emit runningChanged();
  });
}

void ClassificationController::rebuildDataset() {
  state_->dataset.reset();
  state_->dataLog.clear();
  const sfc::Settings &s = state_->settings;
  if (state_->sourcePath.isEmpty() || !QFileInfo::exists(state_->sourcePath)) {
    dataInfo_ =
        usingStudy()
            ? tr("No feature table for this station yet: run the study's "
                 "features recipe on it (Home's Runs tab), or choose another "
                 "station above.")
            : tr("Choose the labelled windows: sfc's "
                 "<STATION>_N_features_labeled.csv, or a feature table "
                 "from the Features tab, which the class table around the "
                 "event then labels.");
    emit datasetChanged();
    emit runningChanged();
    return;
  }
  try {
    if (state_->sourceIsSfcCsv) {
      state_->dataset = sfc::loadSfcCsv(state_->sourcePath, s);
      state_->dataLog << tr("sfc table: %n window(s)", nullptr,
                            state_->dataset->rows());
    } else if (state_->table) {
      const QMap<QDate, int> perDay = sfc::fxWindowsPerDay(*state_->table);
      int typical = 0;
      for (int n : perDay)
        typical = std::max(typical, n);
      const sfc::DaySelection sel =
          sfc::selectDays(s, perDay, int(typical * s.minDayHours / 24.0));
      state_->dataLog << sel.log;
      state_->dataset =
          sfc::fromFxTable(*state_->table, s, sel, s.featureColumns);
      state_->dataLog << tr("%n selected day(s) -> %1 windows", nullptr,
                            sel.rows.size())
                             .arg(state_->dataset->rows());
    }
  } catch (const std::exception &e) {
    dataInfo_ =
        tr("Cannot build the dataset: %1").arg(QString::fromUtf8(e.what()));
    emit datasetChanged();
    emit runningChanged();
    return;
  }
  if (state_->dataset) {
    const auto &d = *state_->dataset;
    QMap<int, QSet<QDate>> days;
    for (int r = 0; r < d.rows(); ++r)
      days[d.label[size_t(r)]].insert(d.date[size_t(r)]);
    QStringList perLabel;
    for (auto it = days.begin(); it != days.end(); ++it)
      perLabel << QStringLiteral("%1: %2").arg(it.key()).arg(it.value().size());
    dataInfo_ =
        tr("%n window(s), %1 features; days per label %2", nullptr, d.rows())
            .arg(d.nFeatures())
            .arg(perLabel.join(", "));
  }
  emit datasetChanged();
  emit runningChanged();
}

void ClassificationController::saveProject() {
  QString err;
  if (!apply(&err)) {
    say(err, true);
    return;
  }
  if (state_->projectFile.isEmpty()) {
    say(tr("Choose the project folder first."), true);
    return;
  }
  QDir().mkpath(state_->projectDir);
  if (state_->settings.save(state_->projectFile))
    say(tr("Saved %1").arg(state_->projectFile));
  else
    say(tr("Cannot write %1").arg(state_->projectFile), true);
  emit experimentsChanged();
}

void ClassificationController::setStepOn(const QString &step, bool on) {
  QStringList next;
  for (const QString &st : sfc::allSteps())
    if (st == step ? on : steps_.contains(st))
      next << st;
  if (next == steps_)
    return;
  steps_ = next;
  emit stepsChanged();
}

void ClassificationController::setQuick(bool on) {
  if (on == quick_)
    return;
  quick_ = on;
  if (ctx_.settings)
    ctx_.settings->setValue(kQuick, on);
  emit settingsFilled(); // the grids shown are others
}

sfc::Settings ClassificationController::effectiveSettings() const {
  sfc::Settings s = state_->settings;
  if (quick_)
    sfc::useQuickGrids(s);
  return s;
}

bool ClassificationController::canRun() const {
  return !running_ && state_->dataset && !state_->projectDir.isEmpty();
}

void ClassificationController::startRun() {
  if (running_)
    return;
  QString err;
  if (!apply(&err)) {
    say(err, true);
    return;
  }
  rebuildDataset();
  if (state_->projectDir.isEmpty()) {
    say(tr("Choose the project folder first."), true);
    return;
  }
  if (!state_->dataset || state_->dataset->rows() == 0) {
    say(tr("No labelled windows to train on."), true);
    return;
  }
  const QStringList steps = steps_;
  if (steps.isEmpty()) {
    say(tr("Tick at least one step."), true);
    return;
  }
  const sfc::Settings s = effectiveSettings();
  sfc::Dataset d = *state_->dataset;
  QStringList prepLog;
  try {
    sfc::prepareClasses(d, s, &prepLog);
  } catch (const std::exception &e) {
    say(QString::fromUtf8(e.what()), true);
    return;
  }
  if (d.rows() == 0) {
    say(tr("Every window has a NaN feature; nothing to train on."), true);
    return;
  }
  // The dataset in sfc's own layout beside the results, so the Python tool can
  // read it too.
  if (!state_->sourceIsSfcCsv) {
    const QString dir = sfc::resultsDir(state_->projectDir, s);
    QDir().mkpath(dir);
    sfc::saveSfcCsv(dir + '/' + s.station +
                        QStringLiteral("_N_features_labeled.csv"),
                    *state_->dataset, s);
  }
  emit logCleared();
  for (const QString &l : state_->dataLog + prepLog)
    emit logLine(l);
  const QString projectDir = state_->projectDir;
  auto *job = new TaskJob(
      tr("sfc run %1").arg(s.runName), QStringLiteral("sfc"),
      tr("%1 on %n window(s)", nullptr, d.rows()).arg(steps.join(", ")),
      [=](TaskContext &ctx) -> int {
        sfc::RunHooks hooks;
        hooks.log = [&](const QString &m) { ctx.log(m); };
        hooks.shouldStop = [&] { return ctx.cancelled(); };
        hooks.progress = [&](int done, int total, const QString &what) {
          if (total > 0)
            ctx.progress(double(done) / total, what);
        };
        const auto outcomes = sfc::runSteps(projectDir, s, d, steps, hooks);
        bool ok = true;
        for (const sfc::StepOutcome &o : outcomes)
          ok = ok && o.status == QLatin1String("OK");
        return ok ? 0 : 1;
      });
  running_ = ctx_.jobs->add(job);
  connect(running_, &Job::lineReceived, this,
          [this](const QString &l) { emit logLine(l); });
  connect(running_, &Job::stateChanged, this, [this] {
    if (running_ && running_->state() != Job::State::Running) {
      running_ = nullptr;
      emit experimentsChanged();
      emit runningChanged();
    }
  });
  emit runningChanged();
}

void ClassificationController::stop() {
  if (running_)
    running_->cancel();
}

QVariantMap ClassificationController::recipeSettings() const {
  const sfc::Settings &st = state_->settings;
  QVariantList classes, models, columns;
  int perClass = 0;
  for (const sfc::ClassRow &row : st.classTable) {
    classes << QStringLiteral("%1-%2").arg(row.firstDay).arg(row.lastDay);
    perClass = std::max(perClass, row.count);
  }
  // Every model that is ticked: the baseline, the trees, and the network
  // when its step is on.
  for (const QString &m : st.modelsToRun + st.treeModelsToRun)
    models << m;
  if (steps_.contains(QStringLiteral("ann")))
    models << QStringLiteral("ann");
  for (const QString &c : st.featureColumns)
    columns << c;
  QVariantMap out{{QStringLiteral("classes"), classes},
                  {QStringLiteral("days_per_class"), std::max(1, perClass)},
                  {QStringLiteral("models"), models},
                  {QStringLiteral("feature_columns"), columns},
                  {QStringLiteral("train_size"), st.trainSize},
                  {QStringLiteral("val_size"), st.valSize},
                  {QStringLiteral("scaler"), st.scaler},
                  {QStringLiteral("random_seed"), st.randomSeed},
                  {QStringLiteral("cv_folds"), st.cvFolds.value_or(0)},
                  {QStringLiteral("quick"), quick_},
                  {QStringLiteral("band"), band_}};
  // It builds on the study's features recipe, when there is one already.
  if (studyBar_)
    if (const study::Study *s = studyBar_->study())
      for (const study::Recipe &r : s->recipes)
        if (r.tool == study::kToolFeatures) {
          out.insert(QStringLiteral("features_recipe"), r.id);
          break;
        }
  return out;
}

} // namespace skg
