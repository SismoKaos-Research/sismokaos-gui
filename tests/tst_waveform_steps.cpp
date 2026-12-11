// The steps of "2. Waveforms" as the redesign made them: the Cases page
// takes earthquakes picked on the map ("addEvents"), its selected case is
// the study's active case both ways, the Data page's guided panel follows
// the active case, and Features is two steps that edit one configuration
// and send the study's recipe to the Runs page.
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSettings>
#include <QSignalSpy>
#include <QSpinBox>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTimeZone>
#include <QVBoxLayout>
#include <QtTest>

#include <memory>

#include "api/backend.h"
#include "api/casesservice.h"
#include "api/featuresservice.h"
#include "core/card.h"
#include "core/module.h"
#include "core/theme.h"
#include "fx/config.h"
#include "jobs/jobmodel.h"
#include "modules/features/configpane.h"
#include "modules/features/featuresmodule.h"
#include "modules/features/previewpane.h"
#include "modules/study/casedialogs.h"
#include "modules/study/casespage.h"
#include "modules/tdvms/casedownloads.h"
#include "modules/tdvms/tdvmsmodule.h"
#include "study/activecase.h"
#include "study/runs.h"
#include "study/store.h"
#include "studyui/studyinputs.h"
#include "tools/toolregistry.h"

using namespace skg;
using namespace skg::study;

static void initResources() { Q_INIT_RESOURCE(data); }

namespace {

QDateTime utc(int y, int m, int d, int h = 0, int min = 0) {
  return QDateTime(QDate(y, m, d), QTime(h, min), QTimeZone::UTC);
}

Case quake(const QString &id, const QString &name, const QDateTime &t,
           double lat, double lon, const QStringList &stations) {
  Case c;
  c.id = id;
  c.name = name;
  c.time = t;
  c.lat = lat;
  c.lon = lon;
  c.magnitude = 6.0;
  c.depthKm = 10;
  c.spanDays = 30;
  for (const QString &code : stations) {
    StationRef st;
    st.code = code;
    st.lat = lat + 0.1;
    st.lon = lon + 0.1;
    c.stations << st;
  }
  return c;
}

fx::Config configOf(const QVariantMap &recipeSettings) {
  return fx::Config::fromJson(
      QJsonDocument::fromJson(
          recipeSettings.value(QStringLiteral("config_json")).toString().toUtf8())
          .object());
}

} // namespace

class TstWaveformSteps : public QObject {
  Q_OBJECT
private slots:
  void initTestCase();
  void init();
  void cleanup();
  void mapEventsOpenTheAddFlow();
  void eventsFromArgsKeepsWhatHasATime();
  void casesAndTheActiveCaseFollowEachOther();
  void dataFollowsTheActiveCase();
  void featuresAreTwoStepsOfOneConfig();
  void featuresRunTheRecipeOnTheRunsPage();
  void previewReadsAnHour();

private:
  QTemporaryDir dir_;
  std::unique_ptr<QSettings> settings_;
  std::unique_ptr<Theme> theme_;
  std::unique_ptr<JobModel> jobs_;
  std::unique_ptr<ToolRegistry> tools_;
  std::unique_ptr<StudyStore> store_;
  std::unique_ptr<api::Backend> api_;
  std::unique_ptr<Navigator> nav_;
  ActiveCase *active_ = nullptr;
  AppContext ctx_;
  int studies_ = 0;
};

void TstWaveformSteps::initTestCase() {
  initResources();
  // Nothing of this machine's mailbox or downloads is read.
  qputenv("XDG_CONFIG_HOME", dir_.filePath("config").toLocal8Bit());
  qputenv("XDG_STATE_HOME", dir_.filePath("state").toLocal8Bit());
  qunsetenv("TDVMS_IMAP_HOST");
  qunsetenv("TDVMS_IMAP_USER");
  qunsetenv("TDVMS_IMAP_PASS");
  settings_ =
      std::make_unique<QSettings>(dir_.filePath("s.ini"), QSettings::IniFormat);
  settings_->setValue(QStringLiteral("tdvms/root"), dir_.filePath("dl"));
  theme_ = std::make_unique<Theme>(settings_.get());
  theme_->apply();
  jobs_ = std::make_unique<JobModel>();
  tools_ = std::make_unique<ToolRegistry>(settings_.get());
}

void TstWaveformSteps::init() {
  // A study of three cases, with the application's active case.
  store_ = std::make_unique<StudyStore>(settings_.get());
  active_ = new ActiveCase(store_.get());
  nav_ = std::make_unique<Navigator>();
  api_ = std::make_unique<api::Backend>(
      api::Backend::Parts{settings_.get(), jobs_.get(), store_.get(), active_});
  ctx_ = AppContext{jobs_.get(), tools_.get(), settings_.get(), theme_.get(),
                    store_.get(), nav_.get(), nullptr, active_};
  ctx_.api = api_.get();
  const QString folder = dir_.filePath(QStringLiteral("study%1").arg(++studies_));
  QVERIFY(store_->create(folder, QStringLiteral("Steps")));
  QVERIFY(QFile::copy(QStringLiteral(SKG_TEST_DATA "/cbi/synthetic_catalog.csv"),
                      QDir(folder).filePath("catalog.csv")));
  QVERIFY(store_->update([](Study &s) {
    s.catalog = QStringLiteral("catalog.csv");
    s.cases << quake("a", "Case A", utc(2019, 4, 2, 14), 38.1, 38.5, {"AAA"})
            << quake("b", "Case B", utc(2020, 1, 24, 17, 55), 38.4, 39.1,
                     {"BBB", "CCC"})
            << quake("c", "Case C", utc(2021, 6, 1), 39.4, 40.7, {"DDD"});
  }));
  QCOMPARE(active_->caseId(), QStringLiteral("a"));
}

void TstWaveformSteps::cleanup() {
  CasesPage::runDialog = [](QDialog *d) { return d->exec(); };
  api_.reset();
  store_.reset(); // takes the active case with it
  active_ = nullptr;
}

// Contract 1: Navigator::show("cases", {"addEvents": [...]}) opens the
// add-from-catalog flow on exactly those earthquakes, all chosen; what the
// user confirms is added.
void TstWaveformSteps::mapEventsOpenTheAddFlow() {
  CasesPage page(ctx_);
  page.resize(1280, 800);
  page.show();
  QVERIFY(QTest::qWaitForWindowExposed(&page));
  const QVariantList events{
      QVariantMap{{"id", QStringLiteral("ev1")},
                  {"time", utc(2023, 2, 6, 1, 17)},
                  {"lat", 37.17},
                  {"lon", 37.03},
                  {"depth", 10.0},
                  {"m", 7.8},
                  {"place", QStringLiteral("Pazarcık (Kahramanmaraş)")}},
      QVariantMap{{"id", QStringLiteral("ev2")},
                  {"time", utc(2023, 2, 6, 10, 24)},
                  {"lat", 38.02},
                  {"lon", 37.20},
                  {"depth", 7.0},
                  {"m", 7.5},
                  {"place", QStringLiteral("Elbistan (Kahramanmaraş)")}}};
  int shown = 0, rows = -1, chosen = -1, planRows = -1;
  CasesPage::runDialog = [&](QDialog *d) {
    ++shown;
    auto *table = d->findChild<QTableWidget *>(QStringLiteral("eventTable"));
    auto *plan = d->findChild<QTableWidget *>(QStringLiteral("planTable"));
    rows = table ? table->rowCount() : -1;
    chosen = table ? int(table->selectionModel()->selectedRows().size()) : -1;
    planRows = plan ? plan->rowCount() : -1;
    // The filters do not apply to a handed-over list.
    auto *place = d->findChild<QLineEdit *>(QStringLiteral("placeFilter"));
    if (!place || !place->isHidden())
      return int(QDialog::Rejected);
    d->accept();
    return d->result();
  };
  nav_->show(QStringLiteral("cases"),
             {{QStringLiteral("addEvents"), events}});
  // Opened once the request has passed, not inside it.
  QCOMPARE(shown, 0);
  QTRY_COMPARE(shown, 1);
  QCOMPARE(rows, 2);
  QCOMPARE(chosen, 2);
  QCOMPARE(planRows, 2);
  const Study &s = store_->study();
  QCOMPARE(int(s.cases.size()), 5);
  QStringList added;
  for (const Case &c : s.cases)
    if (c.time == utc(2023, 2, 6, 1, 17) || c.time == utc(2023, 2, 6, 10, 24))
      added << c.place;
  QCOMPARE(added.size(), 2);
  QVERIFY(added.contains(QStringLiteral("Pazarcık (Kahramanmaraş)")));
  // The same earthquakes again, refused: nothing changes.
  CasesPage::runDialog = [&](QDialog *) {
    ++shown;
    return int(QDialog::Rejected);
  };
  QVERIFY(!page.addEvents(CasesPage::eventsFromArgs(events)));
  QCOMPARE(shown, 2);
  QCOMPARE(int(store_->study().cases.size()), 5);
}

void TstWaveformSteps::eventsFromArgsKeepsWhatHasATime() {
  const QVariantList list{
      QVariantMap{{"id", QStringLiteral("x")},
                  {"time", utc(2020, 1, 24, 17, 55)},
                  {"lat", 38.36},
                  {"lon", 39.06},
                  {"depth", 8.0},
                  {"m", 6.8},
                  {"place", QStringLiteral("Sivrice")}},
      QVariantMap{{"id", QStringLiteral("no time")}, {"lat", 1.0}, {"lon", 2.0}},
      QVariantMap{{"id", QStringLiteral("text")}, {"time", QStringLiteral("2021-06-01T00:00:00Z")}}};
  const std::vector<analysis::Event> events = CasesPage::eventsFromArgs(list);
  QCOMPARE(int(events.size()), 2);
  QCOMPARE(events[0].id, QStringLiteral("x"));
  QCOMPARE(events[0].epoch, double(utc(2020, 1, 24, 17, 55).toSecsSinceEpoch()));
  QCOMPARE(events[0].mag, 6.8);
  QCOMPARE(events[0].depthKm, 8.0);
  QCOMPARE(events[0].place, QStringLiteral("Sivrice"));
  QCOMPARE(events[1].epoch, double(utc(2021, 6, 1).toSecsSinceEpoch()));
}

void TstWaveformSteps::casesAndTheActiveCaseFollowEachOther() {
  CasesPage page(ctx_);
  page.resize(1280, 800);
  page.show();
  QVERIFY(QTest::qWaitForWindowExposed(&page));
  auto *table = page.findChild<QTableWidget *>(QStringLiteral("caseTable"));
  auto *filter = page.findChild<QLineEdit *>(QStringLiteral("caseFilter"));
  QVERIFY(table && filter);
  // The page opens on the active case.
  QCOMPARE(page.selectedIds(), QStringList{QStringLiteral("a")});
  const auto rowOf = [table](const QString &id) {
    for (int i = 0; i < table->rowCount(); ++i)
      if (table->item(i, 0)->data(Qt::UserRole).toString() == id)
        return i;
    return -1;
  };
  // A row chosen here is the case of every page.
  table->selectRow(rowOf(QStringLiteral("b")));
  QCOMPARE(active_->caseId(), QStringLiteral("b"));
  QCOMPARE(active_->station(), QStringLiteral("BBB"));
  // A case chosen elsewhere (the context bar) is selected here, even when
  // a filter hid it.
  filter->setText(QStringLiteral("Case A"));
  QVERIFY(table->isRowHidden(rowOf(QStringLiteral("c"))));
  active_->set(QStringLiteral("c"));
  QCOMPARE(page.selectedIds(), QStringList{QStringLiteral("c")});
  QVERIFY(filter->text().isEmpty());
  // Its station too, in the station table.
  active_->set(QStringLiteral("b"), QStringLiteral("CCC"));
  QCOMPARE(page.selectedIds(), QStringList{QStringLiteral("b")});
  auto *stations = page.findChild<QTableWidget *>(QStringLiteral("stationTable"));
  QVERIFY(stations);
  const QList<QTableWidgetItem *> picked = stations->selectedItems();
  QVERIFY(!picked.isEmpty());
  QCOMPARE(stations->item(picked.first()->row(), 1)->text(),
           QStringLiteral("CCC"));
  // A ticked station chosen in the table is the active station.
  for (int i = 0; i < stations->rowCount(); ++i)
    if (stations->item(i, 1)->text() == QLatin1String("BBB"))
      stations->selectRow(i);
  QCOMPARE(active_->station(), QStringLiteral("BBB"));
  // Several cases selected: the active case stays what it was.
  QItemSelection both;
  for (const char *id : {"a", "c"}) {
    const QModelIndex at = table->model()->index(rowOf(QLatin1String(id)), 0);
    both.select(at, at);
  }
  table->selectionModel()->select(both, QItemSelectionModel::ClearAndSelect |
                                            QItemSelectionModel::Rows);
  QCOMPARE(page.selectedIds().size(), 2);
  QCOMPARE(active_->caseId(), QStringLiteral("b"));
  // A case removed from the study: the active case falls back, the page
  // follows it.
  QVERIFY(store_->update([](Study &s) {
    s.cases.removeIf([](const Case &c) { return c.id == QLatin1String("b"); });
  }));
  QCOMPARE(active_->caseId(), QStringLiteral("a"));
  QVERIFY(page.selectedIds().contains(QStringLiteral("a")));
}

void TstWaveformSteps::dataFollowsTheActiveCase() {
  TdvmsWidget page(ctx_);
  CaseDownloads *guide = page.guide();
  QVERIFY(guide);
  // Shown: the guided panel takes the active case.
  page.resize(1280, 800);
  page.show();
  QVERIFY(QTest::qWaitForWindowExposed(&page));
  QCOMPARE(int(guide->mode()), int(CaseDownloads::Mode::Case));
  QCOMPARE(guide->caseName(), QStringLiteral("Case A"));
  QCOMPARE(guide->stations(), QStringList{QStringLiteral("AAA")});
  // Another case in the context bar: the panel follows.
  active_->set(QStringLiteral("b"));
  QCOMPARE(guide->caseName(), QStringLiteral("Case B"));
  QCOMPARE(guide->stations(),
           (QStringList{QStringLiteral("BBB"), QStringLiteral("CCC")}));
  // What another page asks for wins over a change made while away.
  page.hide();
  active_->set(QStringLiteral("c"));
  const Case *a = store_->study().findCase(QStringLiteral("a"));
  QVERIFY(a);
  // What the Cases page sends for one case.
  api::Error e;
  const QVariantMap args =
      api_->cases().waveformRequest({a->id}, &e).toVariantMap();
  nav_->show(QStringLiteral("tdvms"), args);
  page.show();
  QCOMPARE(guide->caseName(), QStringLiteral("Case A"));
  // The request is the case's.
  QCOMPARE(args.value("stations").toStringList(),
           QStringList{QStringLiteral("AAA")});
  QCOMPARE(args.value("end").toString(), QStringLiteral("2019-04-02T14:00:00Z"));
  QCOMPARE(args.value("start").toString(),
           QStringLiteral("2019-03-03T14:00:00Z"));
}

void TstWaveformSteps::featuresAreTwoStepsOfOneConfig() {
  FeaturesModule module;
  QWidget holder;
  const QList<Step> steps = module.createSteps(ctx_, &holder);
  QCOMPARE(steps.size(), 2);
  QCOMPARE(steps[0].id, QStringLiteral("features.preprocess"));
  QCOMPARE(steps[1].id, QStringLiteral("features.chaos"));
  QCOMPARE(steps[0].group, groups::kWaveform);
  QCOMPARE(steps[1].group, groups::kWaveform);
  QCOMPARE(steps[0].order, 30);
  QCOMPARE(steps[1].order, 35);
  QVERIFY(steps[0].title && steps[1].title);
  auto *pre = qobject_cast<FeaturesWidget *>(steps[0].widget);
  QWidget *chaos = steps[1].widget;
  QVERIFY(pre && chaos);
  QCOMPARE(pre->chaosPage(), chaos);
  // Two pages of their own: the window places them.
  QVERIFY(!pre->isAncestorOf(chaos));
  std::unique_ptr<QWidget> owner(chaos); // what the window would hold
  // The window and step on the first page, the chaos settings on the
  // second, the calibration with them.
  auto *window = pre->findChild<QSpinBox *>(QStringLiteral("windowSec"));
  auto *tau = chaos->findChild<QSpinBox *>(QStringLiteral("chaosTau"));
  QVERIFY(window && tau);
  QVERIFY(!chaos->findChild<QSpinBox *>(QStringLiteral("windowSec")));
  QVERIFY(!pre->findChild<QSpinBox *>(QStringLiteral("chaosTau")));
  QVERIFY(chaos->findChild<QWidget *>(QStringLiteral("calibrationCard")));
  QVERIFY(pre->findChild<QWidget *>(QStringLiteral("bandsCard")));
  QVERIFY(pre->findChild<QWidget *>(QStringLiteral("timeSeriesCard")));
  // One configuration: a change on either step is in what the other reads
  // and in the recipe.
  window->setValue(321);
  tau->setValue(9);
  QCOMPARE(pre->config()->config().winSec, 321);
  QCOMPARE(pre->config()->config().chaosTau, 9);
  const fx::Config saved = configOf(pre->recipeSettings());
  QCOMPARE(saved.winSec, 321);
  QCOMPARE(saved.chaosTau, 9);
  // Held to the study's case: its station, and no period (a run reads its
  // own case's span).
  QCOMPARE(pre->config()->config().station, QStringLiteral("AAA"));
  QVERIFY(pre->config()->config().startEpoch.has_value());
  QVERIFY(!saved.startEpoch && !saved.endEpoch);
  const QString id = StudyInputsBar::addRecipe(
      store_.get(), kToolFeatures, QStringLiteral("Both steps"),
      pre->recipeSettings());
  const Recipe *r = store_->study().findRecipe(id);
  QVERIFY(r);
  const fx::Config stored = configOf(r->settings);
  QCOMPARE(stored.winSec, 321);
  QCOMPARE(stored.chaosTau, 9);
  // Another active case: the first page shows its station and span.
  active_->set(QStringLiteral("c"));
  QCOMPARE(pre->config()->config().station, QStringLiteral("DDD"));
  QCOMPARE(*pre->config()->config().endEpoch,
           double(utc(2021, 6, 1).toSecsSinceEpoch()));
  QCOMPARE(pre->config()->config().chaosTau, 9); // the settings stay
  // Both steps on one page, for a window without steps.
  std::unique_ptr<QWidget> whole(module.createWidget(ctx_, nullptr));
  auto *one = qobject_cast<FeaturesWidget *>(whole.get());
  QVERIFY(one && one->isAncestorOf(one->chaosPage()));
}

// Contract 3: the strips send the study's features recipe to the Runs page,
// for the active case and station or for every case; without a recipe they
// offer to save one first.
void TstWaveformSteps::featuresRunTheRecipeOnTheRunsPage() {
  FeaturesModule module;
  QWidget holder;
  const QList<Step> steps = module.createSteps(ctx_, &holder);
  auto *pre = qobject_cast<FeaturesWidget *>(steps[0].widget);
  std::unique_ptr<QWidget> chaos(steps[1].widget);
  QVERIFY(pre && chaos);
  auto *runCase = chaos->findChild<QPushButton *>(QStringLiteral("runThisCase"));
  auto *runMissing = chaos->findChild<QPushButton *>(QStringLiteral("runMissing"));
  auto *save =
      chaos->findChild<QPushButton *>(QStringLiteral("featuresSaveRecipe"));
  QVERIFY(runCase && runMissing && save);
  QVERIFY(!pre->recipe());
  QVERIFY(runCase->isHidden() && runMissing->isHidden());
  QVERIFY(!save->isHidden());
  // One station with a folder of its own, holding a file of the span: its
  // cell can run; the others wait for waveforms.
  const QString own = dir_.filePath(QStringLiteral("own%1").arg(studies_));
  QVERIFY(QDir().mkpath(own));
  {
    QFile f(QDir(own).filePath("CCC_2020-01-10.mseed"));
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write(QByteArray(512, '\0'));
  }
  QVERIFY(store_->update([&own](Study &s) {
    for (Case &c : s.cases)
      for (StationRef &st : c.stations)
        if (st.code == QLatin1String("CCC"))
          st.dataDir = own;
  }));
  // A recipe: the two buttons, and how many cells are still to run.
  const QString id = StudyInputsBar::addRecipe(
      store_.get(), kToolFeatures, QStringLiteral("Features"),
      pre->recipeSettings());
  QVERIFY(!id.isEmpty());
  QVERIFY(pre->recipe());
  QVERIFY(save->isHidden());
  QVERIFY(!runCase->isHidden() && !runMissing->isHidden());
  int toRun = 0;
  for (const Case &c : store_->study().cases)
    for (const StationRef &st : c.stations) {
      const CellState state =
          cellOf(store_->study(), c, st.code, *pre->recipe()).state;
      toRun += state == CellState::Missing || state == CellState::Stale;
    }
  QVERIFY(toRun >= 1);
  QVERIFY2(runMissing->text().contains(QStringLiteral("(%1)").arg(toRun)),
           qPrintable(runMissing->text()));
  QVERIFY(runMissing->isEnabled());
  QSignalSpy went(nav_.get(), &Navigator::requested);
  active_->set(QStringLiteral("b"), QStringLiteral("CCC"));
  runCase->click();
  QCOMPARE(went.size(), 1);
  QCOMPARE(went[0][0].toString(), QStringLiteral("runs"));
  QCOMPARE(went[0][1].toMap(),
           (QVariantMap{{QStringLiteral("runRecipe"), id},
                        {QStringLiteral("case"), QStringLiteral("b")},
                        {QStringLiteral("station"), QStringLiteral("CCC")},
                        {kNavShow, false}}));
  runMissing->click();
  QCOMPARE(went.size(), 2);
  QCOMPARE(went[1][1].toMap(),
           (QVariantMap{{QStringLiteral("runRecipe"), id}, {kNavShow, false}}));
  // The next step of the first page is the second.
  auto *next = pre->findChild<QPushButton *>(QStringLiteral("nextChaos"));
  QVERIFY(next);
  next->click();
  QCOMPARE(went.size(), 3);
  QCOMPARE(went[2][0].toString(), QStringLiteral("features.chaos"));
  // Without a study the buttons go.
  store_->close();
  QVERIFY(runCase->isHidden() && runMissing->isHidden() && save->isHidden());
}

// The Time series card reads one block of the station, filtered and
// decimated as the features see it, only when asked.
void TstWaveformSteps::previewReadsAnHour() {
  QWidget host;
  auto *layout = new QVBoxLayout(&host);
  PreviewPane pane(&api_->features(), &host);
  layout->addWidget(pane.card());
  int asked = 0;
  pane.setSource([&asked] {
    ++asked;
    fx::Config cfg;
    cfg.dataDir = QStringLiteral(SKG_TEST_DATA "/fx/enz");
    cfg.station = QStringLiteral("SYN1");
    return cfg;
  });
  host.resize(600, 400);
  host.show();
  QVERIFY(QTest::qWaitForWindowExposed(&host));
  auto *plot = host.findChild<TracePlot *>();
  auto *read = host.findChild<QPushButton *>(QStringLiteral("previewRead"));
  auto *note = host.findChild<QLabel *>(QStringLiteral("previewNote"));
  QVERIFY(plot && read && note);
  QVERIFY(!plot->hasTrace());
  QCOMPARE(asked, 0); // nothing is read by looking
  read->click();
  QTRY_VERIFY_WITH_TIMEOUT(plot->hasTrace(), 60000);
  QVERIFY2(note->text().contains(QStringLiteral("5 Hz")), qPrintable(note->text()));
  if (const QString shots = qEnvironmentVariable("SKG_SHOTS"); !shots.isEmpty()) {
    QDir().mkpath(shots);
    host.grab().save(QDir(shots).filePath(QStringLiteral("preview.png")));
  }
  // Another station: what was shown goes.
  pane.clear();
  QVERIFY(!plot->hasTrace());
}

QTEST_MAIN(TstWaveformSteps)
#include "tst_waveform_steps.moc"
