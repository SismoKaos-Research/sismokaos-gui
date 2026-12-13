// The machine-learning group's four steps over one set of settings, the
// comparison in two parts over one read of the runs, and a step's request
// to the Runs page ("runs" with "runRecipe").
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QSettings>
#include <QSignalSpy>
#include <QStackedWidget>
#include <QTabBar>
#include <QTableWidget>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTimeZone>
#include <QToolButton>
#include <QVBoxLayout>
#include <QtTest>

#include <memory>

#include "api/backend.h"
#include "api/classificationservice.h"
#include "api/compareservice.h"
#include "core/module.h"
#include "core/stepstrip.h"
#include "core/theme.h"
#include "core/ui.h"
#include "jobs/jobmodel.h"
#include "modules/classification/classificationmodule.h"
#include "modules/classification/classificationsteps.h"
#include "modules/study/comparepage.h"
#include "modules/study/runspage.h"
#include "sfc/settings.h"
#include "study/activecase.h"
#include "study/runs.h"
#include "study/store.h"
#include "studyui/contextbar.h"
#include "tools/toolregistry.h"
#include "widestpath.h"

using namespace skg;
using namespace skg::study;

namespace {

Case eventCase(Study &s, const QString &name, const QString &iso,
               const QStringList &stations) {
  Case c;
  c.name = name;
  c.id = s.freeCaseId(name);
  c.time = QDateTime::fromString(iso, Qt::ISODate).toUTC();
  c.lat = 38.1228;
  c.lon = 38.5626;
  c.depthKm = 10;
  c.magnitude = 6.1;
  c.place = QStringLiteral("Synthetic");
  c.spanDays = 270;
  for (const QString &code : stations) {
    StationRef st;
    st.code = code;
    st.lat = c.lat + 0.2;
    st.lon = c.lon + 0.15;
    st.distanceKm = 26;
    c.stations << st;
  }
  return c;
}

void shot(QWidget &w, const QString &name) {
  const QString dir = qEnvironmentVariable("SKG_SHOTS");
  if (dir.isEmpty())
    return;
  QDir().mkpath(dir);
  w.grab().save(QDir(dir).filePath(name + QStringLiteral(".png")));
}

} // namespace

class TstMlSteps : public QObject {
  Q_OBJECT
private slots:
  void initTestCase();
  void fourStepsInTheGroup();
  void settingsRoundTripThroughEveryStep();
  void aFieldOfAnyStepReachesTheFile();
  void contextBarSaysTheCell();
  void compareHalvesShareOneRead();
  void compareRequestForScoresGoesOn();
  void runRecipeQueuesWhatRunMissingWould();
  void runRecipeLeavesTheUserWhereTheyWere();
  void everyStepFitsTheSmallestWindow();
  void cleanupTestCase();

private:
  // A study with two cases (A: two stations, B: one), an indicators, a
  // features and a classification recipe.
  void makeStudy(StudyStore &store, const QString &name);
  QList<Step> steps(QWidget *holder, AppContext ctx);
  // A backend over the context's parts (each test its own, so that no
  // test sees another's settings), set as its api.
  static std::unique_ptr<api::Backend> backendFor(AppContext &ctx);

  QTemporaryDir dir_;
  std::unique_ptr<QSettings> settings_;
  std::unique_ptr<Theme> theme_;
  std::unique_ptr<JobModel> jobs_;
  std::unique_ptr<ToolRegistry> tools_;
  std::unique_ptr<StudyStore> store_;
  AppContext ctx_;
};

void TstMlSteps::initTestCase() {
  settings_ =
      std::make_unique<QSettings>(dir_.filePath("s.ini"), QSettings::IniFormat);
  settings_->setValue(Theme::kSettingMode, QStringLiteral("light"));
  theme_ = std::make_unique<Theme>(settings_.get());
  theme_->apply();
  jobs_ = std::make_unique<JobModel>();
  tools_ = std::make_unique<ToolRegistry>(settings_.get());
  store_ = std::make_unique<StudyStore>(settings_.get());
  ctx_ = AppContext{jobs_.get(), tools_.get(), settings_.get(), theme_.get(),
                    store_.get()};
}

void TstMlSteps::makeStudy(StudyStore &store, const QString &name) {
  const QString folder = dir_.filePath(name);
  QVERIFY(store.create(folder, name));
  QVERIFY(
      QFile::copy(QStringLiteral(SKG_TEST_DATA "/cbi/synthetic_catalog.csv"),
                  QDir(folder).filePath("catalog.csv")));
  QVERIFY(store.update([](Study &s) {
    s.catalog = QStringLiteral("catalog.csv");
    s.cases << eventCase(s, QStringLiteral("Synthetic A 2019"),
                         QStringLiteral("2019-04-02T14:00:00Z"),
                         {QStringLiteral("SYN1"), QStringLiteral("SYN3")});
    s.cases << eventCase(s, QStringLiteral("Synthetic B 2019"),
                         QStringLiteral("2019-12-30T22:10:00Z"),
                         {QStringLiteral("SYN2")});
    for (const QString &tool :
         {kToolIndicators, kToolFeatures, kToolClassification}) {
      Recipe r = defaultRecipe(tool);
      r.id = s.freeRecipeId(r.name);
      s.recipes << r;
    }
    s.recipes[2].settings.insert(QStringLiteral("features_recipe"),
                                 s.recipes[1].id);
  }));
}

std::unique_ptr<api::Backend> TstMlSteps::backendFor(AppContext &ctx) {
  auto backend = std::make_unique<api::Backend>(
      api::Backend::Parts{ctx.settings, ctx.jobs, ctx.study, ctx.active});
  ctx.api = backend.get();
  return backend;
}

QList<Step> TstMlSteps::steps(QWidget *holder, AppContext ctx) {
  ClassificationModule module;
  return module.createSteps(ctx, holder);
}

void TstMlSteps::fourStepsInTheGroup() {
  AppContext ctx = ctx_;
  const auto backend = backendFor(ctx);
  QWidget holder;
  const QList<Step> s = steps(&holder, ctx);
  QCOMPARE(s.size(), 4);
  const QStringList ids{"classification.dataset", "classification.models",
                        "classification.tuning", "classification.results"};
  int lastOrder = -1;
  for (int i = 0; i < 4; ++i) {
    QCOMPARE(s[i].id, ids[i]);
    QCOMPARE(s[i].group, groups::kMl);
    QVERIFY(s[i].order > lastOrder); // the old id lands on the first
    lastOrder = s[i].order;
    QVERIFY(s[i].widget);
    QVERIFY(!s[i].title().isEmpty());
    QVERIFY(!s[i].description().isEmpty());
  }
  // One set of fields for the four, over the one service.
  MlFields *c = qobject_cast<MlStep *>(s[0].widget)->fields();
  QVERIFY(c);
  for (const Step &st : s) {
    QCOMPARE(qobject_cast<MlStep *>(st.widget)->fields(), c);
    QCOMPARE(&qobject_cast<MlStep *>(st.widget)->service(),
             &backend->classification());
  }
  // As one widget (the module's createWidget), the four are tabs.
  ClassificationModule module;
  std::unique_ptr<QWidget> one(module.createWidget(ctx, nullptr));
  auto *tabs = qobject_cast<QTabWidget *>(one.get());
  QVERIFY(tabs);
  QCOMPARE(tabs->count(), 4);
}

// A project.toml with a value off the defaults in every field of the four
// steps reads into the steps and back, and is written again unchanged.
void TstMlSteps::settingsRoundTripThroughEveryStep() {
  sfc::Settings s;
  s.station = QStringLiteral("ABC");
  s.earthquakeName = QStringLiteral("quake");
  s.eqDate = QDate(2020, 1, 24);
  s.eqCutoffHour = 17;
  s.classTable = {{0, 1, 20, 1, 20}, {1, 21, 80, 3, 20}, {2, 81, 300, std::nullopt, 15}};
  s.fixedDates = {{2, {QDate(2019, 6, 1), QDate(2019, 7, 1)}}};
  s.labelMerge = QMap<int, int>{{0, 0}, {1, 1}, {2, 1}};
  s.classMonths = {{1, {10, 11, 12}}};
  s.featureColumns = {QStringLiteral("raw_std"), QStringLiteral("wolf_lye")};
  s.trainSize = 0.5;
  s.valSize = 0.25;
  s.scaler = QStringLiteral("standard");
  s.clipAfterScaling.reset();
  s.runName = QStringLiteral("trial_7");
  s.modelsToRun = {QStringLiteral("logistic"), QStringLiteral("svm_rbf")};
  s.treeModelsToRun = {QStringLiteral("xgboost")};
  s.classWeight.reset();
  s.selectBy = QStringLiteral("accuracy");
  s.cvFolds = 3;
  s.saveModels = false;
  s.annMaxEpochs = 55;
  s.annPatience = 7;
  s.annBalanceClasses = false;
  s.randomSeed = 7;
  s.logisticGrid = sfc::Grid{{"C", {0.5, 2}}};
  const QString project = dir_.filePath("project");
  QVERIFY(QDir().mkpath(project));
  const QString file = QDir(project).filePath("project.toml");
  QVERIFY(s.save(file));
  QFile f(file);
  QVERIFY(f.open(QIODevice::ReadOnly));
  const QByteArray written = f.readAll();
  f.close();
  const QString expected = sfc::Settings::load(file).toToml();

  AppContext ctx = ctx_;
  const auto backend = backendFor(ctx);
  api::ClassificationService &service = backend->classification();
  QWidget holder;
  const QList<Step> st = steps(&holder, ctx);
  MlFields *c = qobject_cast<MlStep *>(st[0].widget)->fields();
  service.setProject(project);
  QCOMPARE(service.settings().toToml(), expected);
  // The fields of the four steps are read back into one copy: nothing is
  // lost or changed on the way.
  QString error;
  QVERIFY2(c->apply(&error), qPrintable(error));
  QCOMPARE(service.settings().toToml(), expected);
  QVERIFY(service.saveProject(nullptr));
  QVERIFY(f.open(QIODevice::ReadOnly));
  QCOMPARE(f.readAll(), written);
  f.close();
  // The fields show what is in the file, on their own steps.
  auto *dataset = st[0].widget;
  QCOMPARE(dataset->findChild<QLineEdit *>(QStringLiteral("projectFolder"))
               ->text(),
           project);
  auto *table = dataset->findChild<QTableWidget *>(QStringLiteral("classTable"));
  QVERIFY(table);
  QCOMPARE(table->rowCount(), 3);
  QCOMPARE(table->item(2, 3)->text(), QStringLiteral("none"));
  for (ModelCard *card : st[1].widget->findChildren<ModelCard *>())
    QCOMPARE(card->isOn(), card->model() == QLatin1String("logistic") ||
                               card->model() == QLatin1String("svm_rbf") ||
                               card->model() == QLatin1String("xgboost") ||
                               card->model() == QLatin1String("ann"));
  QCOMPARE(qobject_cast<MlStep *>(st[1].widget)->strip()->titleLabel()->text(),
           QStringLiteral("Models · 4 selected"));
}

void TstMlSteps::aFieldOfAnyStepReachesTheFile() {
  const QString project = dir_.filePath("project2");
  QVERIFY(QDir().mkpath(project));
  AppContext ctx = ctx_;
  const auto backend = backendFor(ctx);
  api::ClassificationService &service = backend->classification();
  QWidget holder;
  const QList<Step> st = steps(&holder, ctx);
  MlFields *c = qobject_cast<MlStep *>(st[0].widget)->fields();
  service.setProject(project); // a new project: the defaults
  sfc::Settings want = service.settings();
  // A model on Models, the selection score on Tuning, a share on Dataset.
  ModelCard *rf = nullptr;
  for (ModelCard *card : st[1].widget->findChildren<ModelCard *>())
    if (card->model() == QLatin1String("random_forest"))
      rf = card;
  QVERIFY(rf && rf->isOn());
  rf->box()->setChecked(false);
  want.treeModelsToRun.removeAll(QStringLiteral("random_forest"));
  auto *select = st[2].widget->findChildren<QComboBox *>().value(0);
  QVERIFY(select);
  select->setCurrentText(QStringLiteral("accuracy"));
  want.selectBy = QStringLiteral("accuracy");
  st[0].widget->findChild<QDoubleSpinBox *>(QStringLiteral("valShare"))
      ->setValue(0.3);
  want.valSize = 0.3;
  QString error;
  QVERIFY2(c->apply(&error), qPrintable(error)); // as Save does
  QVERIFY(service.saveProject(nullptr));
  QCOMPARE(sfc::Settings::load(QDir(project).filePath("project.toml")).toToml(),
           want.toToml());
  // The network is a step of a run: its card and the steps' list agree.
  ModelCard *ann = nullptr;
  for (ModelCard *card : st[1].widget->findChildren<ModelCard *>())
    if (card->model() == QLatin1String("ann"))
      ann = card;
  QVERIFY(ann && ann->isOn());
  ann->box()->setChecked(false);
  QVERIFY(!service.steps().contains(QStringLiteral("ann")));
  auto *list = st[2].widget->findChild<QListWidget *>(QStringLiteral("runSteps"));
  QVERIFY(list);
  for (int i = 0; i < list->count(); ++i)
    QCOMPARE(list->item(i)->checkState() == Qt::Checked,
             list->item(i)->text() != QLatin1String("ann"));
  // A recipe saved from here has every model that is ticked.
  const QVariantList models =
      service.recipeSettings().value(QStringLiteral("models")).toList();
  QVERIFY(models.contains(QStringLiteral("xgboost")));
  QVERIFY(!models.contains(QStringLiteral("random_forest")));
  QVERIFY(!models.contains(QStringLiteral("ann")));
}

void TstMlSteps::contextBarSaysTheCell() {
  StudyStore store(settings_.get());
  makeStudy(store, QStringLiteral("bar"));
  auto *active = new ActiveCase(&store);
  Navigator nav;
  AppContext ctx = ctx_;
  ctx.study = &store;
  ctx.active = active;
  ctx.nav = &nav;
  const auto backend = backendFor(ctx);
  // A page as the window makes one: the bar over the step.
  QWidget page;
  page.setObjectName(QStringLiteral("groupPage"));
  auto *bar = new ContextBar(&store, active, &page);
  auto *layout = new QVBoxLayout(&page);
  layout->addWidget(bar);
  QWidget holder;
  const QList<Step> st = steps(&holder, ctx);
  st[3].widget->setParent(&page);
  layout->addWidget(st[3].widget);
  page.resize(1280, 800);
  page.show();
  QVERIFY(QTest::qWaitForWindowExposed(&page));
  QLabel *status = nullptr;
  for (QLabel *l : bar->findChildren<QLabel *>())
    if (l->objectName() == QLatin1String("contextStatus"))
      status = l;
  QVERIFY(status);
  // The classification waits for its features run.
  QTRY_VERIFY(status->text().contains(QStringLiteral("Days before the event")));
  QVERIFY2(status->text().contains(QStringLiteral("waiting")),
           qPrintable(status->text()));
  // Nothing of it can run yet: the step's buttons say so.
  auto *runAll = st[3].widget->findChild<QPushButton *>(QStringLiteral("runRecipe"));
  QVERIFY(runAll && runAll->isVisible());
  QCOMPARE(runAll->text(), QStringLiteral("Run missing and stale (0)"));
  QVERIFY(!runAll->isEnabled());
  shot(page, QStringLiteral("ml_results"));
  store.close();
}

void TstMlSteps::compareHalvesShareOneRead() {
  StudyStore store(settings_.get());
  makeStudy(store, QStringLiteral("halves"));
  AppContext ctx = ctx_;
  ctx.study = &store;
  const auto backend = backendFor(ctx);
  api::CompareService *model = &backend->compare();
  CompareScores scores(ctx);
  CompareSeriesStep series(ctx);
  QCOMPARE(scores.service(), model); // one per backend
  QCOMPARE(series.series()->service(), model);
  QTRY_VERIFY(!model->loading());
  // One read feeds both parts.
  QSignalSpy started(model, &api::CompareService::loadingStarted);
  QSignalSpy done(model, &api::CompareService::loaded);
  model->refresh();
  QCOMPARE(started.size(), 1);
  QTRY_COMPARE(done.size(), 1);
  const Study &s = store.study();
  QCOMPARE(model->scoreRecipe(), s.recipes[2].id);
  QCOMPARE(model->seriesRecipe(), s.recipes[0].id);
  // A row per case and station, none finished yet.
  QCOMPARE(scores.rows().size(), 3);
  auto *box = series.findChild<QComboBox *>(QStringLiteral("seriesRecipe"));
  QVERIFY(box);
  QCOMPARE(box->currentData().toString(), s.recipes[0].id);
  // A choice made in one part is the model's, and the other part's.
  box->setCurrentIndex(1);
  emit box->activated(1);
  QCOMPARE(model->seriesRecipe(), s.recipes[1].id);
  QTRY_VERIFY(!model->loading());
  QCOMPARE(scores.rows().size(), 3);
  // The page of both, for the module as one widget, has both over the model.
  ComparePage both(ctx);
  QCOMPARE(both.scores()->service(), model);
  QCOMPARE(both.series()->service(), model);
  QVERIFY(both.series()->strip()->isHidden());
  store.close();
}

void TstMlSteps::compareRequestForScoresGoesOn() {
  StudyStore store(settings_.get());
  makeStudy(store, QStringLiteral("forward"));
  Navigator nav;
  AppContext ctx = ctx_;
  ctx.study = &store;
  ctx.nav = &nav;
  const auto backend = backendFor(ctx);
  CompareSeriesStep step(ctx);
  QSignalSpy went(&nav, &Navigator::requested);
  // "compare" alone is the series step.
  nav.show(QStringLiteral("compare"));
  QTest::qWait(50);
  QCOMPARE(went.size(), 1);
  // Asking for the scores goes on to the results step, with the recipe.
  const QString cls = store.study().recipes[2].id;
  nav.show(QStringLiteral("compare"), {{QStringLiteral("scoreRecipe"), cls}});
  QTRY_COMPARE(went.size(), 3);
  QCOMPARE(went[2][0].toString(), QStringLiteral("classification.results"));
  QCOMPARE(went[2][1].toMap().value(QStringLiteral("scoreRecipe")).toString(),
           cls);
  QCOMPARE(step.series()->service()->scoreRecipe(), cls);
  nav.show(QStringLiteral("compare"), {{QStringLiteral("scores"), true}});
  QTRY_COMPARE(went.size(), 5);
  QCOMPARE(went[4][0].toString(), QStringLiteral("classification.results"));
  store.close();
}

// Contract 3: "runs" with "runRecipe" queues what "Run missing and stale"
// would run of that recipe, on every row or on one, with the page's own
// questions.
void TstMlSteps::runRecipeQueuesWhatRunMissingWould() {
  StudyStore store(settings_.get());
  makeStudy(store, QStringLiteral("contract"));
  Navigator nav;
  AppContext ctx = ctx_;
  ctx.study = &store;
  ctx.nav = &nav;
  api::Backend backend({ctx.settings, ctx.jobs, ctx.study, ctx.active});
  ctx.api = &backend;
  RunsPage page(ctx);
  const int jobs = jobs_->rowCount();
  QStringList asked;
  bool answer = false;
  page.confirm = [&](const QString &, const QString &text) {
    asked << text;
    return answer;
  };
  backend.runs().freeSpace = [](const QString &) { return qint64(-1); };
  const Study &s = store.study();
  const QString ind = s.recipes[0].id, features = s.recipes[1].id;
  // The rows the page shows do not matter: every row of the study counts.
  auto *filter = page.findChild<QLineEdit *>(QStringLiteral("runsFilter"));
  QVERIFY(filter);
  filter->setText(QStringLiteral("no such row"));
  // Indicators run once per case: two cells, asked for as a group.
  nav.show(QStringLiteral("runs"), {{QStringLiteral("runRecipe"), ind}});
  QCOMPARE(asked.size(), 1);
  QVERIFY2(asked[0].startsWith(QStringLiteral("Run 2 cell")),
           qPrintable(asked[0]));
  QVERIFY(page.queued().isEmpty()); // declined
  // A recipe whose cells all wait for something asks nothing, runs nothing.
  asked.clear();
  QCOMPARE(page.runRecipe(features), 0);
  QVERIFY(asked.isEmpty());
  // A request without runRecipe is no request to run.
  nav.show(QStringLiteral("runs"), {{QStringLiteral("case"), s.cases[0].id}});
  QVERIFY(asked.isEmpty());
  QVERIFY(page.queued().isEmpty());
  QCOMPARE(jobs_->rowCount(), jobs);
  // One case's row: one cell, as "Run the selected cell" (no question).
  filter->clear();
  nav.show(QStringLiteral("runs"),
           {{QStringLiteral("runRecipe"), ind},
            {QStringLiteral("case"), s.cases[1].id},
            {QStringLiteral("station"), QStringLiteral("SYN2")}});
  QVERIFY(asked.isEmpty());
  QTRY_COMPARE(jobs_->rowCount(), jobs + 1);
  QTRY_COMPARE_WITH_TIMEOUT(jobs_->runningCount(), 0, 120000);
  QTRY_COMPARE(cellOf(store.study(), store.study().cases[1], QString(),
                      *store.study().findRecipe(ind))
                   .state,
               CellState::Done);
  // Done now: asked again, nothing is run, and nothing is asked.
  QCOMPARE(page.runRecipe(ind, s.cases[1].id, QStringLiteral("SYN2")), 0);
  QVERIFY(asked.isEmpty());
  // The rest of the recipe: the other case's one cell, without a question.
  answer = true;
  QCOMPARE(page.runRecipe(ind), 1);
  QVERIFY(asked.isEmpty());
  QTRY_COMPARE_WITH_TIMEOUT(jobs_->runningCount(), 0, 120000);
  QCOMPARE(jobs_->rowCount(), jobs + 2);
  store.close();
}

// A step's Run buttons hand the recipe to the Runs page and ask the window
// to stay where it is ({kNavShow: false}, core/module.h); the Runs page
// still runs what it is asked. (The window's side of the rule is tested in
// tst_app_steps.)
void TstMlSteps::runRecipeLeavesTheUserWhereTheyWere() {
  StudyStore store(settings_.get());
  makeStudy(store, QStringLiteral("stay"));
  auto *active = new ActiveCase(&store);
  Navigator nav;
  AppContext ctx = ctx_;
  ctx.study = &store;
  ctx.nav = &nav;
  ctx.active = active;
  api::Backend backend({ctx.settings, ctx.jobs, ctx.study, ctx.active});
  ctx.api = &backend;
  QWidget holder;
  const QList<Step> st = steps(&holder, ctx);
  MlFields *c = qobject_cast<MlStep *>(st[0].widget)->fields();
  QVERIFY(c);
  RunsPage runs(ctx);
  QStringList asked;
  runs.confirm = [&](const QString &, const QString &text) {
    asked << text;
    return false;
  };
  QSignalSpy went(&nav, &Navigator::requested);
  const QString cls = store.study().recipes[2].id;
  QCOMPARE(backend.classification().recipeId(), cls);
  // Every row of the recipe.
  c->runRecipe(false);
  QCOMPARE(went.size(), 1);
  QCOMPARE(went[0][0].toString(), QStringLiteral("runs"));
  QCOMPARE(went[0][1].toMap(),
           (QVariantMap{{QStringLiteral("runRecipe"), cls}, {kNavShow, false}}));
  QVERIFY(!navShows(went[0][1].toMap()));
  // The active case's station.
  active->set(store.study().cases[1].id, QStringLiteral("SYN2"));
  c->runRecipe(true);
  QCOMPARE(went.size(), 2);
  QCOMPARE(went[1][1].toMap(),
           (QVariantMap{{QStringLiteral("runRecipe"), cls},
                        {QStringLiteral("case"), store.study().cases[1].id},
                        {QStringLiteral("station"), QStringLiteral("SYN2")},
                        {kNavShow, false}}));
  // The Runs page still receives the request: the indicators recipe has
  // cells to run, and the page asks about them as it would for its own
  // button.
  const QString ind = store.study().recipes[0].id;
  asked.clear();
  nav.show(QStringLiteral("runs"),
           {{QStringLiteral("runRecipe"), ind}, {kNavShow, false}});
  QCOMPARE(asked.size(), 1);
  QVERIFY(runs.queued().isEmpty()); // declined
  store.close();
}

// At 1280 × 800 the window leaves a step about 980 × 500 under its tabs and
// context bar: every step of this agent's pages must fit there, with a study
// open (the study bar's text is at its longest then).
void TstMlSteps::everyStepFitsTheSmallestWindow() {
  StudyStore store(settings_.get());
  makeStudy(store, QStringLiteral("A study with a rather long name, 2019–2023"));
  auto *active = new ActiveCase(&store);
  Navigator nav;
  AppContext ctx = ctx_;
  ctx.study = &store;
  ctx.active = active;
  ctx.nav = &nav;
  api::Backend backend({ctx.settings, ctx.jobs, ctx.study, ctx.active});
  ctx.api = &backend;
  QWidget holder;
  QList<QPair<QString, QWidget *>> pages;
  for (const Step &s : steps(&holder, ctx))
    pages << qMakePair(s.id, s.widget);
  pages << qMakePair(QStringLiteral("compare.series"),
                     static_cast<QWidget *>(new CompareSeriesStep(ctx, &holder)));
  pages << qMakePair(QStringLiteral("runs"),
                     static_cast<QWidget *>(new RunsPage(ctx, &holder)));
  const QSize room(980, 500);
  QStringList tooBig;
  for (const auto &[id, w] : pages) {
    w->setParent(nullptr);
    ui::polishPage(w); // as the window does
    const QSize least = w->minimumSizeHint().expandedTo(w->minimumSize());
    qInfo().noquote() << id << "needs" << least.width() << "×"
                      << least.height() << ":" << widestPath(w);
    if (least.width() > room.width() || least.height() > room.height())
      tooBig << QStringLiteral("%1 needs %2 × %3 (%4)")
                    .arg(id)
                    .arg(least.width())
                    .arg(least.height())
                    .arg(widestPath(w));
    w->resize(room);
    w->show();
    QVERIFY(QTest::qWaitForWindowExposed(w));
    QTest::qWait(50); // the layout settles after the first show
    shot(*w, QStringLiteral("small_") + id);
    delete w;
  }
  QVERIFY2(tooBig.isEmpty(), qPrintable(tooBig.join(QStringLiteral("; "))));
  store.close();
}

void TstMlSteps::cleanupTestCase() {
  QTRY_COMPARE_WITH_TIMEOUT(jobs_->runningCount(), 0, 240000);
}

QTEST_MAIN(TstMlSteps)
#include "tst_ml_steps.moc"
