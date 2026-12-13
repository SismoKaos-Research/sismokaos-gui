// The whole window with the application's own modules (app/appmodules.h):
// the sidebar's pages and every group's tabs in their order, old ids that
// land on their steps, Home's module cards listing those steps, and the
// shell's rule for a request that does not bring its target forward
// ({kNavShow: false}, core/module.h).
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QStackedWidget>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

#include <memory>

#include "api/backend.h"
#include "app/appmodules.h"
#include "app/diagnostics.h"
#include "app/grouppage.h"
#include "app/mainwindow.h"
#include "app/notifier.h"
#include "app/updatecheck.h"
#include "core/card.h"
#include "core/i18n.h"
#include "core/module.h"
#include "core/moduleregistry.h"
#include "core/pill.h"
#include "core/theme.h"
#include "jobs/jobmodel.h"
#include "modules/home/homemodule.h"
#include "modules/study/runspage.h"
#include "study/activecase.h"
#include "study/runs.h"
#include "study/store.h"
#include "tools/toolregistry.h"

static void initResources() { Q_INIT_RESOURCE(data); }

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

QStringList idsOf(const QList<StepInfo> &steps) {
  QStringList out;
  for (const StepInfo &s : steps)
    out << s.id;
  return out;
}

// Where a widget's minimum width comes from: the chain of its widest
// children, each with its class, name and minimum width.
QString widestPath(const QWidget *w) {
  QStringList chain;
  while (w) {
    const int least = std::max(w->minimumSizeHint().width(), w->minimumWidth());
    chain << QStringLiteral("%1#%2 %3")
                 .arg(QLatin1String(w->metaObject()->className()),
                      w->objectName())
                 .arg(least);
    const QWidget *widest = nullptr;
    int most = -1;
    QList<QWidget *> children =
        w->findChildren<QWidget *>(Qt::FindDirectChildrenOnly);
    if (const auto *scroll = qobject_cast<const QScrollArea *>(w))
      children = {scroll->widget()};
    for (const QWidget *c : std::as_const(children)) {
      if (!c)
        continue;
      if (c->isWindow())
        continue;
      const int m = std::max(c->minimumSizeHint().width(), c->minimumWidth());
      if (m > most) {
        most = m;
        widest = c;
      }
    }
    w = widest && most > 200 ? widest : nullptr;
  }
  return chain.join(QStringLiteral(" > "));
}

QStringList titlesOf(const QList<StepInfo> &steps) {
  QStringList out;
  for (const StepInfo &s : steps)
    out << s.title;
  return out;
}

} // namespace

class TstAppSteps : public QObject {
  Q_OBJECT
private slots:
  void initTestCase();
  void sidebarPages();
  void everyTabInItsPlace();
  void oldIdsLandOnTheirSteps();
  void homeCardsListTheSteps();
  void aRequestNotToShowLeavesTheUserWhereTheyWere();
  void theWindowFitsTheSmallestScreen();
  void cleanupTestCase();

private:
  QTemporaryDir dir_;
  std::unique_ptr<QSettings> settings_;
  std::unique_ptr<JobModel> jobs_;
  std::unique_ptr<ToolRegistry> tools_;
  std::unique_ptr<Theme> theme_;
  std::unique_ptr<StudyStore> store_;
  ActiveCase *active_ = nullptr;
  std::unique_ptr<api::Backend> backend_;
  std::unique_ptr<Navigator> nav_;
  std::unique_ptr<WorkQueue> queue_;
  std::unique_ptr<I18n> i18n_;
  std::unique_ptr<ModuleRegistry> modules_;
  std::unique_ptr<MainWindow> window_;
};

void TstAppSteps::initTestCase() {
  initResources();
  QVERIFY(dir_.isValid());
  settings_ = std::make_unique<QSettings>(dir_.filePath("settings.ini"),
                                          QSettings::IniFormat);
  // No update check, no announcements on the desktop of whoever runs this.
  settings_->setValue(UpdateCheck::kSettingOnStart, false);
  settings_->setValue(Theme::kSettingMode, QStringLiteral("light"));
  jobs_ = std::make_unique<JobModel>();
  tools_ = std::make_unique<ToolRegistry>(settings_.get());
  theme_ = std::make_unique<Theme>(settings_.get());
  theme_->apply();
  store_ = std::make_unique<StudyStore>(settings_.get());
  nav_ = std::make_unique<Navigator>();
  queue_ = std::make_unique<WorkQueue>();
  i18n_ = std::make_unique<I18n>(settings_.get());
  i18n_->setLanguage(QStringLiteral("en"));
  active_ = new ActiveCase(store_.get());

  // A study with the built-in catalog's synthetic stand-in, two cases and
  // an indicators recipe (two cells, one per case).
  const QString folder = dir_.filePath("study");
  QVERIFY(store_->create(folder, QStringLiteral("Whole window")));
  QVERIFY(
      QFile::copy(QStringLiteral(SKG_TEST_DATA "/cbi/synthetic_catalog.csv"),
                  QDir(folder).filePath("catalog.csv")));
  QVERIFY(store_->update([](Study &s) {
    s.catalog = QStringLiteral("catalog.csv");
    s.cases << eventCase(s, QStringLiteral("Synthetic A 2019"),
                         QStringLiteral("2019-04-02T14:00:00Z"),
                         {QStringLiteral("SYN1")});
    s.cases << eventCase(s, QStringLiteral("Synthetic B 2019"),
                         QStringLiteral("2019-12-30T22:10:00Z"),
                         {QStringLiteral("SYN2")});
    Recipe r = defaultRecipe(kToolIndicators);
    r.id = s.freeRecipeId(r.name);
    s.recipes << r;
  }));

  modules_ = std::make_unique<ModuleRegistry>();
  registerModules(*modules_, i18n_.get(), theme_.get(), manualUrl());
  backend_ = std::make_unique<api::Backend>(
      api::Backend::Parts{settings_.get(), jobs_.get(), store_.get(), active_});
  AppContext ctx{jobs_.get(),  tools_.get(), settings_.get(),
                 theme_.get(), store_.get(), nav_.get(),
                 queue_.get(), active_,      backend_.get()};
  window_ = std::make_unique<MainWindow>(ctx, *modules_, i18n_.get());
  window_->notifier()->show = [](const QString &, const QString &, bool) {};
  window_->resize(1280, 800);
  window_->show();
  QVERIFY(QTest::qWaitForWindowExposed(window_.get()));
}

void TstAppSteps::sidebarPages() {
  // Home, the map beside it, the three modules; under the divider early
  // warning and the settings.
  QCOMPARE(window_->pageIds(),
           (QStringList{"home", "map", "catalog", "waveform", "ml",
                        "earlywarning", "settings"}));
}

void TstAppSteps::everyTabInItsPlace() {
  const struct {
    QString group;
    QStringList ids, titles;
  } expected[] = {
      {groups::kHome, {"home", "runs"}, {"Overview", "Runs"}},
      {groups::kCatalog,
       {"analysis.catalog", "analysis.regions", "indicators", "density"},
       {"Catalog and area", "Sub-regions (SOM)", "Indicators", "Density maps"}},
      {groups::kWaveform,
       {"cases", "tdvms", "features.preprocess", "features.chaos",
        "analysis.figures", "compare.series"},
       {"Cases", "Data", "Filter and window", "Chaos features", "Figures",
        "Comparison"}},
      {groups::kMl,
       {"classification.dataset", "classification.models",
        "classification.tuning", "classification.results"},
       {"Dataset and classes", "Models", "Tuning", "Results and comparison"}},
  };
  for (const auto &e : expected) {
    const QList<StepInfo> steps = nav_->steps(e.group);
    QCOMPARE(idsOf(steps), e.ids);
    QCOMPARE(titlesOf(steps), e.titles);
    // The tabs as shown: numbered in the three modules, not on Home.
    GroupPage *page = window_->page(e.group);
    QVERIFY(page);
    QCOMPARE(page->count(), int(e.ids.size()));
    for (int i = 0; i < page->count(); ++i) {
      const QString text = page->tabText(i);
      if (e.group == groups::kHome)
        QVERIFY2(!text.front().isDigit(), qPrintable(text));
      else
        QVERIFY2(text.startsWith(QStringLiteral("%1 · ").arg(i + 1)),
                 qPrintable(text));
      // Every step lands on its own tab.
      window_->showModule(e.ids[i]);
      QCOMPARE(window_->currentPage(), e.group);
      QCOMPARE(window_->currentStep(), e.ids[i]);
      QCOMPARE(page->current(), i);
    }
  }
}

void TstAppSteps::oldIdsLandOnTheirSteps() {
  // A module's id lands on its first step; the settings may hold one from
  // an older version, and pages still send them.
  const QList<QPair<QString, QString>> ids{
      {"analysis", "analysis.catalog"},
      {"features", "features.preprocess"},
      {"compare", "compare.series"},
      {"classification", "classification.dataset"},
      {"map", "map"},
  };
  for (const auto &[id, step] : ids) {
    window_->showModule(QStringLiteral("home")); // away first
    window_->showModule(id);
    QCOMPARE(window_->currentStep(), step);
  }
}

void TstAppSteps::homeCardsListTheSteps() {
  window_->showModule(QStringLiteral("home"));
  auto *home = window_->findChild<HomePage *>();
  QVERIFY(home);
  home->refresh();
  QCOMPARE(home->summary().catalog, QStringLiteral("catalog.csv"));
  QHash<QString, Card *> cards;
  for (Card *c : home->findChildren<Card *>(QStringLiteral("moduleCard")))
    cards.insert(c->property("group").toString(), c);
  QCOMPARE(cards.size(), 3);
  for (const QString &group :
       {groups::kCatalog, groups::kWaveform, groups::kMl}) {
    QStringList shown;
    for (QLabel *l : cards[group]->findChildren<QLabel *>(
             QStringLiteral("homeStep")))
      shown << l->text();
    QCOMPARE(shown, titlesOf(nav_->steps(group)));
  }
  // The catalog card: the study's catalog, and the indicators' two cells,
  // neither run.
  QStringList pills;
  for (Pill *p : cards[groups::kCatalog]->findChildren<Pill *>())
    pills << p->text();
  // (A pill's text starts with its state's mark.)
  QCOMPARE(pills.size(), 2);
  QVERIFY2(pills[0].endsWith(QStringLiteral(" catalog.csv")),
           qPrintable(pills.join('|')));
  QVERIFY2(pills[1].endsWith(QStringLiteral(" 0 / 2")),
           qPrintable(pills.join('|')));
  // The waveform card: the cases, and their stations without waveforms.
  pills.clear();
  for (Pill *p : cards[groups::kWaveform]->findChildren<Pill *>())
    pills << p->text();
  QCOMPARE(pills.size(), 2);
  QVERIFY2(pills[0].contains(QStringLiteral("2 case")),
           qPrintable(pills.join('|')));
}

void TstAppSteps::aRequestNotToShowLeavesTheUserWhereTheyWere() {
  auto *runs = window_->findChild<RunsPage *>();
  QVERIFY(runs);
  QStringList asked;
  runs->confirm = [&](const QString &, const QString &text) {
    asked << text;
    return false; // nothing is started
  };
  const QString ind = store_->study().recipes[0].id;
  // From the second step of machine learning: the Runs page is asked (two
  // cells, so it asks), and the window stays on the step.
  window_->showModule(QStringLiteral("classification.models"));
  nav_->show(QStringLiteral("runs"),
             {{QStringLiteral("runRecipe"), ind}, {kNavShow, false}});
  QCOMPARE(asked.size(), 1);
  QVERIFY2(asked[0].startsWith(QStringLiteral("Run 2 cell")),
           qPrintable(asked[0]));
  QCOMPARE(window_->currentPage(), groups::kMl);
  QCOMPARE(window_->currentStep(), QStringLiteral("classification.models"));
  QTest::qWait(50); // nothing comes back later either
  QCOMPARE(window_->currentStep(), QStringLiteral("classification.models"));
  // Home's Runs tab is not brought forward behind the user's back.
  QCOMPARE(window_->page(groups::kHome)->current(), 0);
  // Any target: the request reaches it, the window stays.
  QSignalSpy went(nav_.get(), &Navigator::requested);
  nav_->show(QStringLiteral("cases"), {{kNavShow, false}});
  QCOMPARE(went.size(), 1);
  QCOMPARE(window_->currentStep(), QStringLiteral("classification.models"));
  // Without the flag (or with it true) the target comes forward.
  nav_->show(QStringLiteral("runs"),
             {{QStringLiteral("runRecipe"), ind}, {kNavShow, true}});
  QCOMPARE(asked.size(), 2);
  QCOMPARE(window_->currentStep(), QStringLiteral("runs"));
  window_->showModule(QStringLiteral("indicators"));
  nav_->show(QStringLiteral("runs"), {{QStringLiteral("runRecipe"), ind}});
  QCOMPARE(asked.size(), 3);
  QCOMPARE(window_->currentStep(), QStringLiteral("runs"));
  QVERIFY(runs->queued().isEmpty());
}

// The window, with every page and step in it, can be made as small as
// 1280 × 800 in English and in Turkish (whose words are longer); each step
// that would hold it bigger is named.
void TstAppSteps::theWindowFitsTheSmallestScreen() {
  const QSize screen(1280, 800);
  for (const QString &language : {QStringLiteral("en"), QStringLiteral("tr")}) {
    i18n_->setLanguage(language);
    QCoreApplication::processEvents();
    // Each step in turn, as the user would go: a page that needs more room
    // than the window has would make the window grow when shown.
    QStringList tooBig;
    for (const QString &id : window_->stepIds()) {
      window_->showModule(id);
      QCoreApplication::processEvents();
      window_->resize(screen);
      QCoreApplication::processEvents();
      if (window_->width() > screen.width() ||
          window_->height() > screen.height())
        tooBig << QStringLiteral("%1 (%2): %3 × %4")
                      .arg(id, language)
                      .arg(window_->width())
                      .arg(window_->height());
      // A step may scroll down, but nothing is cut off at the right: its
      // scroll area (app/grouppage.cpp) has nothing to scroll across.
      GroupPage *page = window_->page(window_->currentPage());
      QVERIFY(page);
      const auto *stack =
          page->findChild<QStackedWidget *>(QStringLiteral("steps"));
      const auto *scroll =
          stack ? qobject_cast<const QScrollArea *>(stack->currentWidget())
                : nullptr;
      QVERIFY(scroll);
      if (const int over = scroll->horizontalScrollBar()->maximum(); over > 0)
        tooBig << QStringLiteral("%1 (%2) is %3 px too wide (%4)")
                      .arg(id, language)
                      .arg(over)
                      .arg(widestPath(page->step(page->current()).widget));
    }
    QVERIFY2(tooBig.isEmpty(), qPrintable(tooBig.join(QStringLiteral("; "))));
  }
  i18n_->setLanguage(QStringLiteral("en"));
}

void TstAppSteps::cleanupTestCase() {
  QTRY_COMPARE_WITH_TIMEOUT(jobs_->runningCount(), 0, 120000);
  window_.reset();
  backend_.reset();
  store_->close();
}

QTEST_MAIN(TstAppSteps)
#include "tst_app_steps.moc"
