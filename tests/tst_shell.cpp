// The application shell: the main window's menus, title, drops and quit
// question; the jobs table; notifications for long jobs; the study lock and
// the "changed on disk" guard; the update steps and the installer's refusal
// to touch a running application; the diagnostics text; one number format
// under a Turkish locale.
#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QTabBar>
#include <QToolButton>
#include <QApplication>
#include <QDir>
#include <QDoubleSpinBox>
#include <QDropEvent>
#include <QFile>
#include <QFileInfo>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMenu>
#include <QMenuBar>
#include <QMimeData>
#include <QProcess>
#include <QPushButton>
#include <QScreen>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QSysInfo>
#include <QTemporaryDir>
#include <QTranslator>
#include <QUrl>
#include <QtTest>

#include <clocale>
#include <cstdio>
#include <memory>

#include "analysis/events.h"
#include "api/backend.h"
#include "app/diagnostics.h"
#include "app/grouppage.h"
#include "app/mainwindow.h"
#include "app/notifier.h"
#include "app/updatecheck.h"
#include "core/appsettings.h"
#include "core/card.h"
#include "core/i18n.h"
#include "core/keepawake.h"
#include "core/moduleregistry.h"
#include "core/pill.h"
#include "core/stattile.h"
#include "core/stepstrip.h"
#include "core/theme.h"
#include "core/ui.h"
#include "jobs/jobmodel.h"
#include "jobs/jobspanel.h"
#include "jobs/taskjob.h"
#include "modules/home/homemodule.h"
#include "modules/study/studyswitcher.h"
#include "study/activecase.h"
#include "study/runs.h"
#include "study/store.h"
#include "study/study.h"
#include "studyui/contextbar.h"
#include "studyui/studyinputs.h"
#include "tools/toolregistry.h"

using namespace skg;
using study::Study;
using study::StudyStore;

namespace {

// The smallest page: a label with the module's id, in a section and a group
// (none: a page of its own). Like a real page it listens to the navigator
// for its own id and keeps what it was sent in the "args" property.
class FakeModule : public Module {
public:
  FakeModule(QString id, Section section, QString group = {})
      : id_(std::move(id)), s_(section), group_(std::move(group)) {}
  QString id() const override { return id_; }
  QString title() const override { return id_.toUpper(); }
  QString description() const override { return id_ + " page"; }
  Section section() const override { return s_; }
  QString group() const override { return group_; }
  QWidget *createWidget(AppContext &ctx, QWidget *parent) override {
    auto *label = new QLabel(id_, parent);
    label->setObjectName(QStringLiteral("page-") + id_);
    if (ctx.nav)
      QObject::connect(ctx.nav, &Navigator::requested, label,
                       [label, id = id_](const QString &to,
                                         const QVariantMap &args) {
                         if (to == id)
                           label->setProperty("args", args);
                       });
    return label;
  }

private:
  QString id_;
  Section s_;
  QString group_;
};

// A module with two steps in two groups, the second placed first in its
// group by its order.
class SplitModule : public Module {
public:
  QString id() const override { return QStringLiteral("split"); }
  QString title() const override { return QStringLiteral("SPLIT"); }
  QWidget *createWidget(AppContext &, QWidget *parent) override {
    return new QLabel(QStringLiteral("unused"), parent);
  }
  QList<Step> createSteps(AppContext &, QWidget *parent) override {
    Step a;
    a.id = QStringLiteral("split.first");
    a.group = groups::kCatalog;
    a.title = [this] { return QStringLiteral("First ") + suffix; };
    a.widget = new QLabel(QStringLiteral("first"), parent);
    a.order = 5;
    Step b;
    b.id = QStringLiteral("split.second");
    b.group = groups::kWaveform;
    b.title = [] { return QStringLiteral("Second"); };
    b.widget = new QLabel(QStringLiteral("second"), parent);
    b.order = -1;
    return {a, b};
  }
  QString suffix = QStringLiteral("step");
};

// A job that ends when told to, with the exit code asked for.
struct Latch {
  std::atomic<int> code{-100}; // -100: keep going
};

TaskJob *latchJob(const QString &name, const std::shared_ptr<Latch> &latch) {
  return new TaskJob(name, QStringLiteral("test"), name,
                     [latch](TaskContext &ctx) {
                       while (latch->code.load() == -100 && !ctx.cancelled())
                         QThread::msleep(5);
                       return ctx.cancelled() ? 1 : latch->code.load();
                     });
}

bool ended(const Job *j) {
  return j->state() == Job::State::Done || j->state() == Job::State::Failed ||
         j->state() == Job::State::Cancelled;
}

Study sampleStudy(const QString &dir) {
  Study s;
  s.dir = dir;
  s.name = QStringLiteral("Doğanyol ve İmranlı");
  study::Case c;
  c.id = QStringLiteral("case-a");
  c.name = QStringLiteral("Şırnak 2020");
  c.time = QDateTime(QDate(2020, 1, 24), QTime(17, 55, 14), QTimeZone::UTC);
  c.lat = 38.3593;
  c.lon = 39.0630;
  c.depthKm = 8.06;
  c.magnitude = 6.75;
  c.spanDays = 270;
  c.zone.radiusKm = 112.5;
  s.cases << c;
  return s;
}

} // namespace

class TstShell : public QObject {
  Q_OBJECT
private slots:
  void init();
  void cleanup();

  // Numbers and files under a Turkish locale.
  void filesDoNotFollowTheLocale();
  void oneNumberFormatOnScreen();
  // File dialogs.
  void dialogsRememberTheirFolder();
  // Qt's own translation.
  void qtTranslationIsEmbedded();
  // Jobs.
  void jobsTableStartedAndClear();
  void longWorkIsAnnounced();
  void shortOrWatchedWorkIsNot();
  void aFailureAmongOthersIsAnnouncedAtOnce();
  void queuedRunsKeepThePeriodOpen();
  // The study lock.
  void aStudyIsOpenInOneStore();
  void aLockLeftByACrashIsTakenOver();
  void aLockFromAnotherComputerNeedsAYes();
  void aStudyChangedOnDiskIsNotOverwritten();
  // The window.
  void titleMenusAndPages();
  void recentStudiesByName();
  void aDroppedStudyFolderOpens();
  void quittingNamesTheJobs();
  void firstRunCardUntilDismissed();
  // The sidebar, the group pages and their steps.
  void sidebarPagesAndSteps();
  void everyOldIdLandsOnItsStep();
  void nextLeadsThroughTheSteps();
  void ownPagesAndUnknownGroups();
  void stepsOfOneModuleInTwoGroups();
  // Home and the active case.
  void homeNextStep();
  void homeCountsTheStudy();
  void homePage();
  void activeCaseIsSharedByThePages();
  void widgetsOfTheLook();
  void windowComesBackWhereItCanBeReached();
  void diagnosticsHoldNothingPersonal();
  // Updates.
  void versionsAndOffers();
  void updateStartsOnlyOnceClosing();
  void installerLeavesARunningAppAlone();
  // Settings keys.
  void keepAwakeSaysWhatItCanDo();

private:
  struct Shell {
    std::unique_ptr<QSettings> settings;
    std::unique_ptr<JobModel> jobs;
    std::unique_ptr<ToolRegistry> tools;
    std::unique_ptr<Theme> theme;
    std::unique_ptr<StudyStore> store;
    study::ActiveCase *active = nullptr; // a child of the store
    std::unique_ptr<Navigator> nav;
    std::unique_ptr<WorkQueue> queue;
    std::unique_ptr<I18n> i18n;
    std::unique_ptr<ModuleRegistry> modules;
    std::unique_ptr<MainWindow> window;
  };
  Shell makeShell(const std::function<void(ModuleRegistry &)> &fill = {});
  void endJobs(JobModel &jobs);

  std::unique_ptr<QTemporaryDir> dir_;
};

void TstShell::init() {
  dir_ = std::make_unique<QTemporaryDir>();
  QVERIFY(dir_->isValid());
}

void TstShell::cleanup() {
  QLocale::setDefault(QLocale::c());
  std::setlocale(LC_ALL, "C");
  dir_.reset();
}

// StudySwitcher opens studies through the study service: a backend over
// `store` for one call.
static bool openWith(StudyStore *store, QSettings *settings, const QString &dir,
                     int answer) {
  JobModel jobs;
  api::Backend backend({settings, &jobs, store, nullptr});
  return StudySwitcher::openPath(nullptr, &backend, dir, answer);
}

TstShell::Shell
TstShell::makeShell(const std::function<void(ModuleRegistry &)> &fill) {
  Shell s;
  s.settings = std::make_unique<QSettings>(dir_->filePath("settings.ini"),
                                           QSettings::IniFormat);
  // No update check, no announcements on the desktop of whoever runs this.
  s.settings->setValue(UpdateCheck::kSettingOnStart, false);
  s.jobs = std::make_unique<JobModel>();
  s.tools = std::make_unique<ToolRegistry>(s.settings.get());
  s.theme = std::make_unique<Theme>(s.settings.get());
  s.store = std::make_unique<StudyStore>(s.settings.get());
  s.nav = std::make_unique<Navigator>();
  s.queue = std::make_unique<WorkQueue>();
  s.i18n = std::make_unique<I18n>(s.settings.get());
  s.i18n->setLanguage(QStringLiteral("en"));
  s.active = new study::ActiveCase(s.store.get());
  s.modules = std::make_unique<ModuleRegistry>();
  if (fill) {
    fill(*s.modules);
  } else {
    // The application's modules, in its order and places (app/main.cpp),
    // the real Home among stand-ins for the others.
    using S = Module::Section;
    ModuleRegistry &m = *s.modules;
    m.emplace<HomeModule>(manualUrl());
    m.emplace<FakeModule>(QStringLiteral("runs"), S::Study, groups::kHome);
    m.emplace<FakeModule>(QStringLiteral("analysis"), S::Tools,
                          groups::kCatalog);
    m.emplace<FakeModule>(QStringLiteral("indicators"), S::Tools,
                          groups::kCatalog);
    m.emplace<FakeModule>(QStringLiteral("cases"), S::Study,
                          groups::kWaveform);
    m.emplace<FakeModule>(QStringLiteral("tdvms"), S::Study,
                          groups::kWaveform);
    m.emplace<FakeModule>(QStringLiteral("features"), S::Tools,
                          groups::kWaveform);
    m.emplace<FakeModule>(QStringLiteral("compare"), S::Study,
                          groups::kWaveform);
    m.emplace<FakeModule>(QStringLiteral("classification"), S::Tools,
                          groups::kMl);
    m.emplace<FakeModule>(QStringLiteral("earlywarning"), S::Tools);
    m.emplace<FakeModule>(QStringLiteral("settings"), S::Footer);
  }
  AppContext ctx{s.jobs.get(),  s.tools.get(), s.settings.get(),
                 s.theme.get(), s.store.get(), s.nav.get(),
                 s.queue.get(), s.active};
  s.window = std::make_unique<MainWindow>(ctx, *s.modules, s.i18n.get());
  s.window->notifier()->show = [](const QString &, const QString &, bool) {};
  return s;
}

void TstShell::endJobs(JobModel &jobs) {
  for (int i = 0; i < jobs.rowCount(); ++i) {
    jobs.jobAt(i)->cancel();
    if (auto *task = qobject_cast<TaskJob *>(jobs.jobAt(i)))
      task->wait(10000);
  }
  QCoreApplication::processEvents();
}

// ---- numbers ----

void TstShell::filesDoNotFollowTheLocale() {
  // What the files look like with the plain C locale.
  const QString plainDir = dir_->filePath("plain");
  sampleStudy(plainDir).save();
  QFile plain(QDir(plainDir).filePath(Study::kFileName));
  QVERIFY(plain.open(QIODevice::ReadOnly));
  const QByteArray plainBytes = plain.readAll();
  const std::vector<analysis::Event> plainEvents = analysis::loadEvents(
      QStringLiteral(SKG_TEST_DATA "/cbi/synthetic_catalog.csv"));
  QVERIFY(plainEvents.size() > 100);

  // A Turkish system: decimal comma for Qt and, where the system has the
  // locale installed, for the C library too.
  QLocale::setDefault(QLocale(QStringLiteral("tr_TR")));
  QCOMPARE(QLocale().decimalPoint(), QStringLiteral(","));
  const bool cLocale = std::setlocale(LC_ALL, "tr_TR.UTF-8") != nullptr;
  if (!cLocale)
    qInfo("tr_TR.UTF-8 is not installed here: only Qt's locale is Turkish");

  const QString trDir = dir_->filePath("tr");
  sampleStudy(trDir).save();
  QFile tr(QDir(trDir).filePath(Study::kFileName));
  QVERIFY(tr.open(QIODevice::ReadOnly));
  QCOMPARE(tr.readAll(), plainBytes);
  QVERIFY(plainBytes.contains("112.5"));
  QVERIFY(plainBytes.contains("38.3593"));

  const Study back = Study::load(trDir);
  QCOMPARE(back.name, QStringLiteral("Doğanyol ve İmranlı"));
  QCOMPARE(back.cases.size(), 1);
  QCOMPARE(back.cases[0].name, QStringLiteral("Şırnak 2020"));
  QCOMPARE(back.cases[0].lat, 38.3593);
  QCOMPARE(back.cases[0].magnitude, 6.75);
  QCOMPARE(back.cases[0].zone.radiusKm, 112.5);

  const std::vector<analysis::Event> trEvents = analysis::loadEvents(
      QStringLiteral(SKG_TEST_DATA "/cbi/synthetic_catalog.csv"));
  QCOMPARE(trEvents.size(), plainEvents.size());
  for (size_t i = 0; i < plainEvents.size(); i += 97) {
    QCOMPARE(trEvents[i].mag, plainEvents[i].mag);
    QCOMPARE(trEvents[i].lat, plainEvents[i].lat);
    QCOMPARE(trEvents[i].epoch, plainEvents[i].epoch);
  }
  // Station codes are compared without regard to case; the Turkish dotless
  // i must not get in the way.
  QCOMPARE(QStringLiteral("bingol").toUpper(), QStringLiteral("BINGOL"));
  QCOMPARE(QStringLiteral("ISK").toLower(), QStringLiteral("isk"));
  QCOMPARE(QStringLiteral("isk").compare(QStringLiteral("ISK"),
                                         Qt::CaseInsensitive),
           0);
}

void TstShell::oneNumberFormatOnScreen() {
  QLocale::setDefault(QLocale(QStringLiteral("tr_TR")));
  std::setlocale(LC_ALL, "tr_TR.UTF-8"); // when the system has it
  ui::pinNumberFormat();
  QCOMPARE(QLocale().decimalPoint(), QStringLiteral("."));
  QCOMPARE(QByteArray(std::localeconv()->decimal_point), QByteArray("."));
  // A field made from now on shows and reads a decimal point, like the
  // tables, which print with QString::number.
  QDoubleSpinBox box;
  box.setDecimals(2);
  box.setRange(0, 100000);
  box.setValue(1234.5);
  QCOMPARE(box.text(), QStringLiteral("1234.50"));
  QCOMPARE(QString::number(1234.5, 'f', 2), box.text());
  // A typed comma (the decimal key of a Turkish keypad) is taken as the
  // decimal point, not refused.
  box.selectAll();
  QTest::keyClicks(&box, "12,75");
  QCOMPARE(box.value(), 12.75);
  QCOMPARE(box.text(), QStringLiteral("12.75"));
  // In a text field a comma stays a comma (lists of station codes).
  QLineEdit line;
  QTest::keyClicks(&line, "ISK,BNGB");
  QCOMPARE(line.text(), QStringLiteral("ISK,BNGB"));
  // Dates read the same in both languages: the fields are given their
  // format, and nothing is formatted by the locale's long names.
  QCOMPARE(QDate(2020, 1, 24).toString(Qt::ISODate),
           QStringLiteral("2020-01-24"));
  QVERIFY(!QLocale().toString(QDate(2020, 1, 24), QLocale::ShortFormat)
               .contains(QStringLiteral("Oca")));
  QCOMPARE(QStringLiteral("%L1").arg(1234567), QStringLiteral("1234567"));
  char buf[32];
  std::snprintf(buf, sizeof buf, "%.2f", 1.5);
  QCOMPARE(QByteArray(buf), QByteArray("1.50"));
}

// ---- file dialogs ----

void TstShell::dialogsRememberTheirFolder() {
  QSettings settings(dir_->filePath("d.ini"), QSettings::IniFormat);
  const QString a = dir_->filePath("a");
  const QString b = dir_->filePath("b/inner");
  QVERIFY(QDir().mkpath(a) && QDir().mkpath(b));
  // A first use starts at the fallback, or at home without one.
  QCOMPARE(ui::dialogFolder(&settings, "study/open", a), a);
  QCOMPARE(ui::dialogFolder(&settings, "study/open"), QDir::homePath());
  // A chosen folder is remembered by its parent; a chosen file by its folder.
  ui::rememberDialogFolder(&settings, "study/open", b);
  QCOMPARE(ui::dialogFolder(&settings, "study/open", a), dir_->filePath("b"));
  QFile f(QDir(b).filePath("catalog.csv"));
  QVERIFY(f.open(QIODevice::WriteOnly));
  f.close();
  ui::rememberDialogFolder(&settings, "cases/catalog", f.fileName());
  QCOMPARE(ui::dialogFolder(&settings, "cases/catalog"), b);
  // Each dialog has its own; a cancel changes nothing.
  QCOMPARE(ui::dialogFolder(&settings, "study/open"), dir_->filePath("b"));
  ui::rememberDialogFolder(&settings, "study/open", QString());
  QCOMPARE(ui::dialogFolder(&settings, "study/open"), dir_->filePath("b"));
  // A remembered folder that has gone falls back.
  QVERIFY(QDir(b).removeRecursively());
  QCOMPARE(ui::dialogFolder(&settings, "cases/catalog", a), a);
}

void TstShell::qtTranslationIsEmbedded() {
  const QString qm = I18n::qtTranslationResource(QStringLiteral("tr"));
  if (!QFileInfo::exists(qm))
    QSKIP("the Qt this was built with has no qtbase_tr.qm; the standard "
          "buttons stay English in this build");
  QTranslator t;
  QVERIFY(t.load(qm));
  const QString cancel = t.translate("QPlatformTheme", "Cancel");
  QVERIFY2(!cancel.isEmpty() && cancel != QLatin1String("Cancel"),
           qPrintable(cancel));
}

// ---- jobs ----

void TstShell::jobsTableStartedAndClear() {
  JobModel jobs;
  JobsPanel panel(&jobs);
  auto *clear = panel.findChild<QPushButton *>("clearFinishedJobs");
  QVERIFY(clear);
  QVERIFY(!clear->isEnabled());
  auto one = std::make_shared<Latch>(), two = std::make_shared<Latch>();
  Job *first = jobs.add(latchJob("first", one));
  Job *second = jobs.add(latchJob("second", two));
  QTRY_COMPARE(jobs.runningCount(), 2);
  QCOMPARE(jobs.finishedCount(), 0);
  // When it started, by the clock.
  QVERIFY(first->startedAt().isValid());
  const QString started =
      jobs.data(jobs.index(0, JobModel::Started), Qt::DisplayRole).toString();
  QVERIFY2(QTime::fromString(started, "HH:mm:ss").isValid(),
           qPrintable(started));
  QCOMPARE(jobs.headerData(JobModel::Started, Qt::Horizontal, Qt::DisplayRole)
               .toString(),
           QStringLiteral("Started"));
  one->code = 0;
  QTRY_VERIFY(ended(first));
  QTRY_VERIFY(clear->isEnabled());
  QCOMPARE(jobs.finishedCount(), 1);
  // Clearing takes the ended one out of the table and leaves the running
  // one; the object lives on for whoever still points at it.
  // A page keeps a pointer to the job it started last (a plain one, as the
  // tool pages do) and goes on using it after the row has gone.
  Job *kept = first;
  const QPointer<Job> watched(first);
  clear->click();
  QCOMPARE(jobs.rowCount(), 1);
  QCOMPARE(jobs.jobAt(0), second);
  QCOMPARE(jobs.rowOf(first), -1);
  QCOMPARE(first->name(), QStringLiteral("first"));
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  QCoreApplication::processEvents();
  QVERIFY(watched); // not deleted, now or later
  QCOMPARE(kept->state(), Job::State::Done);
  QVERIFY(kept->elapsedMs() >= 0);
  QVERIFY(!kept->log().isEmpty());
  kept->cancel(); // what a page's Stop would do: harmless on an ended job
  QVERIFY(qobject_cast<TaskJob *>(kept)->wait(1000));
  QVERIFY(kept->state() == Job::State::Done ||
          kept->state() == Job::State::Cancelled);
  QCOMPARE(jobs.rowOf(kept), -1); // what "show in the Jobs panel" asks
  panel.showJob(kept);            // and what it then does with the answer
  QVERIFY(!clear->isEnabled());
  QCOMPARE(JobModel::elapsedText(12000), QStringLiteral("12 s"));
  QCOMPARE(JobModel::elapsedText(187000), QStringLiteral("3:07"));
  QCOMPARE(JobModel::elapsedText(8049000), QStringLiteral("2:14:09"));
  two->code = 0;
  QTRY_VERIFY(ended(second));
  endJobs(jobs);
}

void TstShell::longWorkIsAnnounced() {
  QSettings settings(dir_->filePath("n.ini"), QSettings::IniFormat);
  settings.setValue(appsettings::kNotifyAfterKey, 0);
  JobModel jobs;
  JobNotifier notifier(&jobs, &settings, nullptr);
  notifier.userIsLooking = [] { return false; };
  QStringList shown;
  notifier.show = [&shown](const QString &title, const QString &text, bool) {
    shown << title + " | " + text;
  };
  QSignalSpy announced(&notifier, &JobNotifier::announced);

  // One job: announced when it ends, by name.
  auto one = std::make_shared<Latch>();
  Job *only = jobs.add(latchJob("Features · SVRC", one));
  QTRY_COMPARE(jobs.runningCount(), 1);
  one->code = 0;
  QTRY_COMPARE(announced.size(), 1);
  QVERIFY(announced[0][1].toString().contains("Features · SVRC"));
  QCOMPARE(announced[0][3].toBool(), false);
  QCOMPARE(announced[0][2].value<Job *>(), only);
  QCOMPARE(shown.size(), 1);

  // Several: one announcement at the end, with the counts; the job to show
  // is the one that failed.
  auto a = std::make_shared<Latch>(), b = std::make_shared<Latch>(),
       c = std::make_shared<Latch>();
  Job *ja = jobs.add(latchJob("a", a));
  Job *jb = jobs.add(latchJob("b", b));
  Job *jc = jobs.add(latchJob("c", c));
  QTRY_COMPARE(jobs.runningCount(), 3);
  a->code = 0;
  QTRY_VERIFY(ended(ja));
  c->code = 0;
  QTRY_VERIFY(ended(jc));
  // A failure is announced on its own only after the threshold, which is 0
  // here, so it is; the summary still follows when the last one ends.
  QCOMPARE(announced.size(), 1);
  b->code = 3;
  QTRY_VERIFY(ended(jb));
  QTRY_COMPARE(announced.size(), 2);
  const QString text = announced[1][1].toString();
  QVERIFY2(text.contains("2 finished") && text.contains("1 failed"),
           qPrintable(text));
  QCOMPARE(announced[1][3].toBool(), true);
  QCOMPARE(announced[1][2].value<Job *>(), jb);
  endJobs(jobs);
}

void TstShell::shortOrWatchedWorkIsNot() {
  QSettings settings(dir_->filePath("n.ini"), QSettings::IniFormat);
  JobModel jobs;
  JobNotifier notifier(&jobs, &settings, nullptr);
  notifier.show = [](const QString &, const QString &, bool) {};
  bool looking = false;
  notifier.userIsLooking = [&looking] { return looking; };
  QSignalSpy announced(&notifier, &JobNotifier::announced);
  const auto runOne = [&jobs](int code, bool cancel = false) {
    auto latch = std::make_shared<Latch>();
    Job *job = jobs.add(latchJob("job", latch));
    QTRY_VERIFY_WITH_TIMEOUT(job->state() == Job::State::Running, 10000);
    if (cancel)
      job->cancel();
    else
      latch->code = code;
    QTRY_VERIFY_WITH_TIMEOUT(ended(job), 10000);
  };
  // Shorter than the default minute: not announced.
  runOne(0);
  QCoreApplication::processEvents();
  QCOMPARE(announced.size(), 0);
  // Long enough, but the user is looking at the window.
  settings.setValue(appsettings::kNotifyAfterKey, 0);
  looking = true;
  runOne(0);
  QCoreApplication::processEvents();
  QCOMPARE(announced.size(), 0);
  // Stopped by the user: they know.
  looking = false;
  runOne(0, true);
  QCoreApplication::processEvents();
  QCOMPARE(announced.size(), 0);
  // Switched off in the settings.
  settings.setValue(appsettings::kNotifyKey, false);
  runOne(0);
  QCoreApplication::processEvents();
  QCOMPARE(announced.size(), 0);
  // And on again.
  settings.setValue(appsettings::kNotifyKey, true);
  runOne(0);
  QTRY_COMPARE(announced.size(), 1);
  endJobs(jobs);
}

void TstShell::queuedRunsKeepThePeriodOpen() {
  QSettings settings(dir_->filePath("n.ini"), QSettings::IniFormat);
  settings.setValue(appsettings::kNotifyAfterKey, 0);
  JobModel jobs;
  WorkQueue queue;
  JobNotifier notifier(&jobs, &settings, nullptr);
  notifier.setQueue(&queue);
  notifier.userIsLooking = [] { return false; };
  notifier.show = [](const QString &, const QString &, bool) {};
  QSignalSpy announced(&notifier, &JobNotifier::announced);

  // One run, another waiting its turn on the Runs page: when the first
  // ends nothing is running for a moment, and that is not the end.
  queue.set("runs", 1);
  auto a = std::make_shared<Latch>(), b = std::make_shared<Latch>();
  Job *first = jobs.add(latchJob("first", a));
  QTRY_COMPARE(jobs.runningCount(), 1);
  a->code = 0;
  QTRY_VERIFY(ended(first));
  QCoreApplication::processEvents();
  QCOMPARE(announced.size(), 0);
  // The page starts the second and has nothing left in its queue.
  Job *second = jobs.add(latchJob("second", b));
  queue.set("runs", 0);
  QTRY_COMPARE(jobs.runningCount(), 1);
  QCOMPARE(announced.size(), 0);
  b->code = 0;
  QTRY_VERIFY(ended(second));
  QTRY_COMPARE(announced.size(), 1);
  QVERIFY2(announced[0][1].toString().contains("2 finished"),
           qPrintable(announced[0][1].toString()));

  // A queued run that is taken out again with nothing running ends the
  // period there and then.
  queue.set("runs", 1);
  auto c = std::make_shared<Latch>();
  Job *third = jobs.add(latchJob("third", c));
  QTRY_COMPARE(jobs.runningCount(), 1);
  c->code = 0;
  QTRY_VERIFY(ended(third));
  QCoreApplication::processEvents();
  QCOMPARE(announced.size(), 1);
  queue.set("runs", 0);
  QTRY_COMPARE(announced.size(), 2);
  QVERIFY(announced[1][1].toString().contains("third"));
  // The counter adds up what several pages report.
  queue.set("runs", 2);
  queue.set("other", 3);
  QCOMPARE(queue.waiting(), 5);
  queue.set("runs", -4);
  QCOMPARE(queue.waiting(), 3);
  endJobs(jobs);
}

void TstShell::aFailureAmongOthersIsAnnouncedAtOnce() {
  QSettings settings(dir_->filePath("n.ini"), QSettings::IniFormat);
  settings.setValue(appsettings::kNotifyAfterKey, 0);
  JobModel jobs;
  JobNotifier notifier(&jobs, &settings, nullptr);
  notifier.userIsLooking = [] { return false; };
  notifier.show = [](const QString &, const QString &, bool) {};
  QSignalSpy announced(&notifier, &JobNotifier::announced);
  auto a = std::make_shared<Latch>(), b = std::make_shared<Latch>();
  Job *ja = jobs.add(latchJob("stays", a));
  Job *jb = jobs.add(latchJob("breaks", b));
  QTRY_COMPARE(jobs.runningCount(), 2);
  b->code = 2;
  QTRY_COMPARE(announced.size(), 1);
  QVERIFY(announced[0][1].toString().contains("breaks"));
  QCOMPARE(announced[0][3].toBool(), true);
  QCOMPARE(announced[0][2].value<Job *>(), jb);
  QCOMPARE(ja->state(), Job::State::Running);
  a->code = 0;
  QTRY_COMPARE(announced.size(), 2);
  endJobs(jobs);
}

// ---- the study lock ----

void TstShell::aStudyIsOpenInOneStore() {
  QSettings settings(dir_->filePath("s.ini"), QSettings::IniFormat);
  const QString dir = dir_->filePath("study");
  StudyStore first(&settings), second(&settings);
  QVERIFY(first.create(dir, "One at a time"));
  QVERIFY(first.holdsLock());
  QVERIFY(QFileInfo::exists(QDir(dir).filePath(StudyStore::kLockFileName)));

  // A second window is refused, with who holds it, and stays as it was.
  QString error;
  QVERIFY(!second.open(dir, &error));
  QVERIFY(!second.isOpen());
  QVERIFY(second.refusedBy().refused);
  QVERIFY(!second.refusedBy().otherHost);
  QCOMPARE(second.refusedBy().pid, QCoreApplication::applicationPid());
  QVERIFY2(error.contains("already open"), qPrintable(error));
  // Not even on request: it is in use on this very computer.
  QVERIFY(!second.open(dir, &error, true));
  QVERIFY(!openWith(&second, &settings, dir, 1));

  // Opening it again where it is open is not a second holder.
  QVERIFY(first.open(dir, &error));
  QVERIFY(first.holdsLock());
  QVERIFY(first.update([](Study &s) { s.name = "Still mine"; }));

  // Closed there, it opens here; and the other way round is then refused.
  first.close();
  QVERIFY(!first.holdsLock());
  QVERIFY(second.open(dir, &error));
  QVERIFY(second.holdsLock());
  QCOMPARE(second.study().name, QStringLiteral("Still mine"));
  QVERIFY(!first.open(dir, &error));

  // Moving on to another study releases the first one.
  const QString other = dir_->filePath("other");
  QVERIFY(second.create(other, "Other"));
  QVERIFY(first.open(dir, &error));
  // A store that goes away lets go.
  {
    StudyStore third(&settings);
    QVERIFY(!third.open(other, &error));
  }
  second.close();
  StudyStore fourth(&settings);
  QVERIFY(fourth.open(other, &error));
}

void TstShell::aLockLeftByACrashIsTakenOver() {
  QSettings settings(dir_->filePath("s.ini"), QSettings::IniFormat);
  const QString dir = dir_->filePath("study");
  {
    StudyStore maker(&settings);
    QVERIFY(maker.create(dir, "Crashed"));
  }
  // A lock file of a process that no longer exists, on this computer: what
  // a crash leaves. A process that has just ended gives a pid that is free.
  QProcess gone;
  gone.start(QCoreApplication::applicationFilePath(), {"-functions"});
  QVERIFY(gone.waitForStarted(10000));
  const qint64 pid = gone.processId();
  QVERIFY(gone.waitForFinished(20000));
  QFile lock(QDir(dir).filePath(StudyStore::kLockFileName));
  QVERIFY(lock.open(QIODevice::WriteOnly));
  lock.write(QByteArray::number(pid) + "\nsismokaos-gui\n" +
             QSysInfo::machineHostName().toUtf8() + "\n");
  lock.close();

  StudyStore store(&settings);
  QString error;
  QVERIFY2(store.open(dir, &error), qPrintable(error));
  QVERIFY(store.holdsLock());
  QVERIFY(!store.refusedBy().refused);
}

void TstShell::aLockFromAnotherComputerNeedsAYes() {
  QSettings settings(dir_->filePath("s.ini"), QSettings::IniFormat);
  const QString dir = dir_->filePath("study");
  {
    StudyStore maker(&settings);
    QVERIFY(maker.create(dir, "On a shared disk"));
  }
  const QString lockPath = QDir(dir).filePath(StudyStore::kLockFileName);
  const auto foreignLock = [&lockPath] {
    QFile lock(lockPath);
    QVERIFY(lock.open(QIODevice::WriteOnly | QIODevice::Truncate));
    lock.write("4242\nsismokaos-gui\nsome-other-computer\n");
  };
  foreignLock();
  StudyStore store(&settings);
  QString error;
  QVERIFY(!store.open(dir, &error));
  QVERIFY(store.refusedBy().refused);
  QVERIFY(store.refusedBy().otherHost);
  QCOMPARE(store.refusedBy().host, QStringLiteral("some-other-computer"));
  QVERIFY2(error.contains("some-other-computer"), qPrintable(error));
  QVERIFY(!store.isOpen());
  // "No" leaves it alone; "Open anyway" takes it over.
  QVERIFY(!openWith(&store, &settings, dir, 0));
  QVERIFY(!store.isOpen());
  QVERIFY(openWith(&store, &settings, dir, 1));
  QVERIFY(store.isOpen());
  QVERIFY(store.holdsLock());
}

void TstShell::aStudyChangedOnDiskIsNotOverwritten() {
  QSettings settings(dir_->filePath("s.ini"), QSettings::IniFormat);
  const QString dir = dir_->filePath("study");
  StudyStore store(&settings);
  QVERIFY(store.create(dir, "Edited elsewhere"));
  QVERIFY(store.update([](Study &s) { s.name = "First"; }));
  QVERIFY(!store.changedOnDisk());

  // Something else writes the file (an editor, a copy that broke the lock).
  Study other = Study::load(dir);
  other.name = QStringLiteral("Written by someone else, at greater length");
  other.save();
  QVERIFY(store.changedOnDisk());
  QString error;
  QVERIFY(!store.update([](Study &s) { s.name = "Mine"; }, &error));
  QVERIFY2(error.contains("changed on disk"), qPrintable(error));
  // Nothing was written over it, and the store still shows what it had.
  QCOMPARE(Study::load(dir).name,
           QStringLiteral("Written by someone else, at greater length"));
  QCOMPARE(store.study().name, QStringLiteral("First"));

  // Reloading takes the other change in, keeps the lock, and edits work.
  QSignalSpy changed(&store, &StudyStore::changed);
  QVERIFY(store.reload(&error));
  QCOMPARE(changed.size(), 1);
  QVERIFY(store.holdsLock());
  QVERIFY(!store.changedOnDisk());
  QCOMPARE(store.study().name,
           QStringLiteral("Written by someone else, at greater length"));
  QVERIFY(store.update([](Study &s) { s.name = "Mine"; }, &error));
  QCOMPARE(Study::load(dir).name, QStringLiteral("Mine"));
}

// ---- the window ----

void TstShell::titleMenusAndPages() {
  Shell s = makeShell();
  MainWindow &w = *s.window;
  QCOMPARE(MainWindow::titleFor(QString()), QStringLiteral("sismokaos-gui"));
  QCOMPARE(w.windowTitle(), QStringLiteral("sismokaos-gui"));

  const auto action = [&w](const QString &text) -> QAction * {
    for (QAction *menu : w.menuBar()->actions())
      for (QAction *a : menu->menu()->actions())
        if (a->text().remove('&') == text)
          return a;
    return nullptr;
  };
  for (const char *name :
       {"New study…", "Open study…", "Close study", "Open the study folder",
        "Study inputs…", "Reload the study from disk", "Quit",
        "Open the manual", "Report a problem…", "Copy diagnostics"})
    QVERIFY2(action(name), name);
  QCOMPARE(action("New study…")->shortcut(), QKeySequence(QKeySequence::New));
  QCOMPARE(action("Open study…")->shortcut(),
           QKeySequence(QKeySequence::Open));
  // With no study there is nothing to close, show or set up.
  for (const char *name : {"Close study", "Open the study folder",
                           "Study inputs…", "Reload the study from disk"})
    QVERIFY2(!action(name)->isEnabled(), name);

  QSignalSpy newAsked(&w, &MainWindow::newStudyRequested);
  QSignalSpy inputsAsked(&w, &MainWindow::studyInputsRequested);
  action("New study…")->trigger();
  QCOMPARE(newAsked.size(), 1);

  // A study: its name leads the title, and the study actions come alive.
  QVERIFY(s.store->create(dir_->filePath("study"), "Elazığ 2020"));
  QCOMPARE(w.windowTitle(), QStringLiteral("Elazığ 2020 — sismokaos-gui"));
  for (const char *name : {"Close study", "Open the study folder",
                           "Study inputs…", "Reload the study from disk"})
    QVERIFY2(action(name)->isEnabled(), name);
  action("Study inputs…")->trigger();
  QCOMPARE(inputsAsked.size(), 1);
  QVERIFY(s.store->update([](Study &st) { st.name = "Renamed"; }));
  QCOMPARE(w.windowTitle(), QStringLiteral("Renamed — sismokaos-gui"));
  action("Close study")->trigger();
  QVERIFY(!s.store->isOpen());
  QCOMPARE(w.windowTitle(), QStringLiteral("sismokaos-gui"));

  // View lists the sidebar's pages in order, the modules numbered, with
  // Ctrl+1 ….
  QAction *home = action("Home");
  QAction *waveforms = action("2. Waveforms");
  QAction *settings = action("SETTINGS");
  QVERIFY(home && waveforms && settings);
  QCOMPARE(home->shortcut(), QKeySequence(Qt::CTRL | Qt::Key_1));
  QCOMPARE(waveforms->shortcut(), QKeySequence(Qt::CTRL | Qt::Key_3));
  QCOMPARE(settings->shortcut(), QKeySequence(Qt::CTRL | Qt::Key_6));
  waveforms->trigger();
  auto *title = w.findChild<QLabel *>("pageTitle");
  QVERIFY(title);
  QCOMPARE(title->text(), QStringLiteral("2. Seismic signals"));
  QCOMPARE(w.currentPage(), groups::kWaveform);
  settings->trigger();
  QCOMPARE(title->text(), QStringLiteral("SETTINGS"));
  home->trigger();
  QCOMPARE(title->text(), QStringLiteral("Home"));
}

void TstShell::recentStudiesByName() {
  Shell s = makeShell();
  const QString a = dir_->filePath("deep/in/a/folder");
  const QString b = dir_->filePath("b");
  QVERIFY(s.store->create(a, "Sivrice & Doğanyol"));
  QVERIFY(s.store->create(b, "Van 2011"));
  QCOMPARE(StudyStore::nameOf(a), QStringLiteral("Sivrice & Doğanyol"));
  QCOMPARE(StudyStore::nameOf(dir_->filePath("nothing-here")),
           QStringLiteral("nothing-here"));

  QMenu *recent = nullptr;
  for (QMenu *m : s.window->findChildren<QMenu *>())
    if (m->title().remove('&') == QLatin1String("Open recent"))
      recent = m;
  QVERIFY(recent);
  QVERIFY(recent->toolTipsVisible());
  emit recent->aboutToShow();
  QCOMPARE(recent->actions().size(), 2);
  // Newest first, by the study's own name; where it is in the tooltip.
  QVERIFY(recent->actions()[0]->text().startsWith("Van 2011"));
  QVERIFY(recent->actions()[0]->isChecked());
  QVERIFY(recent->actions()[1]->text().startsWith("Sivrice && Doğanyol"));
  QCOMPARE(QDir::fromNativeSeparators(recent->actions()[1]->toolTip()), a);
  QSignalSpy asked(s.window.get(), &MainWindow::openStudyPathRequested);
  recent->actions()[1]->trigger();
  QCOMPARE(asked.size(), 1);
  QCOMPARE(asked[0][0].toString(), a);
  // The request is carried out by the application: here, as it does.
  QVERIFY(openWith(s.store.get(), s.settings.get(), a, 0));
  QCOMPARE(s.window->windowTitle(),
           QStringLiteral("Sivrice & Doğanyol — sismokaos-gui"));
}

void TstShell::aDroppedStudyFolderOpens() {
  Shell s = makeShell();
  const QString dir = dir_->filePath("study");
  QVERIFY(s.store->create(dir, "Dropped"));
  s.store->close();
  const QString plain = dir_->filePath("plain");
  QVERIFY(QDir().mkpath(plain));

  const auto mimeFor = [](const QStringList &paths) {
    auto mime = std::make_unique<QMimeData>();
    QList<QUrl> urls;
    for (const QString &p : paths)
      urls << QUrl::fromLocalFile(p);
    mime->setUrls(urls);
    return mime;
  };
  // The folder, or the study file in it; nothing else.
  QCOMPARE(MainWindow::studyFolderOf(mimeFor({dir}).get()), dir);
  QCOMPARE(MainWindow::studyFolderOf(
               mimeFor({QDir(dir).filePath("study.toml")}).get()),
           dir);
  QVERIFY(MainWindow::studyFolderOf(mimeFor({plain}).get()).isEmpty());
  QVERIFY(MainWindow::studyFolderOf(mimeFor({dir, plain}).get()).isEmpty());
  QMimeData text;
  text.setText("study");
  QVERIFY(MainWindow::studyFolderOf(&text).isEmpty());
  QVERIFY(MainWindow::studyFolderOf(nullptr).isEmpty());

  QVERIFY(s.window->acceptDrops());
  QSignalSpy asked(s.window.get(), &MainWindow::openStudyPathRequested);
  // What the window's drop handler does with it (the event itself comes
  // from the platform's drag and drop, which a test cannot stage reliably).
  QVERIFY(s.window->openDropped(mimeFor({dir}).get()));
  QTRY_COMPARE(asked.size(), 1);
  QCOMPARE(asked[0][0].toString(), dir);
  // Something that is not a study is left to whoever else wants it.
  QVERIFY(!s.window->openDropped(mimeFor({plain}).get()));
  QCoreApplication::processEvents();
  QCOMPARE(asked.size(), 1);
}

void TstShell::quittingNamesTheJobs() {
  Shell s = makeShell();
  MainWindow &w = *s.window;
  w.show();
  QVERIFY(QTest::qWaitForWindowExposed(&w));
  auto latch = std::make_shared<Latch>();
  Job *job = s.jobs->add(latchJob("Features · Van 2011 · TVAN", latch));
  QTRY_COMPARE(s.jobs->runningCount(), 1);
  const QString question = w.quitQuestion();
  QVERIFY2(question.contains("Features · Van 2011 · TVAN"),
           qPrintable(question));
  QVERIFY2(question.contains("running for"), qPrintable(question));
  QVERIFY(!question.contains("queued"));
  // Runs that wait their turn on the Runs page are named as lost, and the
  // status strip counts them.
  s.queue->set("runs", 5);
  QCOMPARE(w.queuedWork(), 5);
  QVERIFY2(w.quitQuestion().contains("5 more are queued and will not run"),
           qPrintable(w.quitQuestion()));
  auto *strip = w.findChild<QLabel *>("statusText");
  QVERIFY(strip);
  QTRY_VERIFY2(strip->text().contains("1 job(s) running, 5 queued"),
               qPrintable(strip->text()));
  s.queue->set("runs", 0);
  QTRY_VERIFY(!strip->text().contains("queued"));

  // "Keep running": the window stays and the job goes on.
  QStringList asked;
  bool answer = false;
  w.confirmQuit = [&](const QString &q) {
    asked << q;
    return answer;
  };
  QVERIFY(!w.close());
  QCOMPARE(asked.size(), 1);
  QVERIFY(w.isVisible());
  QCOMPARE(job->state(), Job::State::Running);

  // "Stop them and quit": the job is told to stop and the window closes.
  answer = true;
  QVERIFY(w.close());
  QCOMPARE(asked.size(), 2);
  QTRY_VERIFY(ended(job));
  QCOMPARE(job->state(), Job::State::Cancelled);
  // With nothing running there is no question.
  w.show();
  QVERIFY(w.close());
  QCOMPARE(asked.size(), 2);
  endJobs(*s.jobs);
}

void TstShell::firstRunCardUntilDismissed() {
  Shell s = makeShell();
  MainWindow &w = *s.window;
  w.show();
  QVERIFY(QTest::qWaitForWindowExposed(&w));
  auto *card = w.findChild<QWidget *>("firstRunCard");
  auto *text = w.findChild<QLabel *>("firstRunText");
  auto *close = w.findChild<QPushButton *>("firstRunClose");
  QVERIFY(card && text && close);
  // On Home with no study open: three steps and the manual.
  w.showModule("home");
  QTRY_VERIFY(card->isVisible());
  QVERIFY(text->text().contains("1. "));
  QVERIFY(text->text().contains("3. "));
  QVERIFY(text->text().contains(manualUrl()));
  QVERIFY(manualUrl().contains("first-study-in-ten-minutes"));
  QVERIFY(!close->toolTip().isEmpty());
  // Not once a study is open.
  QVERIFY(s.store->create(dir_->filePath("study"), "Mine"));
  QTRY_VERIFY(!card->isVisible());
  s.store->close();
  QTRY_VERIFY(card->isVisible());
  // Closed once, closed for good.
  close->click();
  QTRY_VERIFY(!card->isVisible());
  QVERIFY(s.settings->value(appsettings::kFirstRunDismissedKey).toBool());
  w.showModule("cases");
  w.showModule("home");
  QCoreApplication::processEvents();
  QVERIFY(!card->isVisible());

  // The steps of the study workflow say that no study is open and offer
  // New and Open; the tools' steps and Home do not.
  auto *bar = w.findChild<QWidget *>("studyBar");
  QVERIFY(bar);
  for (const char *id : {"cases", "tdvms", "compare", "runs"}) {
    w.showModule(id);
    QVERIFY2(bar->isVisible(), id);
  }
  for (const char *id : {"home", "features", "analysis", "classification",
                         "settings"}) {
    w.showModule(id);
    QVERIFY2(!bar->isVisible(), id);
  }
  w.showModule("cases");
  QVERIFY(s.store->create(dir_->filePath("study2"), "Mine too"));
  QVERIFY(!bar->isVisible());
}

// ---- the sidebar, the groups, the steps ----

void TstShell::sidebarPagesAndSteps() {
  Shell s = makeShell();
  MainWindow &w = *s.window;
  w.show();
  QVERIFY(QTest::qWaitForWindowExposed(&w));
  // Home, the three modules, then under a divider the pages of their own.
  QCOMPARE(w.pageIds(),
           (QStringList{"home", "catalog", "waveform", "ml", "earlywarning",
                        "settings"}));
  QCOMPARE(w.stepIds(),
           (QStringList{"home", "runs", "analysis", "indicators", "cases",
                        "tdvms", "features", "compare", "classification",
                        "earlywarning", "settings"}));
  QList<QToolButton *> nav;
  for (QToolButton *b : w.findChildren<QToolButton *>("nav"))
    nav << b;
  QCOMPARE(nav.size(), 6);
  const auto button = [&nav](const QString &page) -> QToolButton * {
    for (QToolButton *b : nav)
      if (b->property("page").toString() == page)
        return b;
    return nullptr;
  };
  QCOMPARE(button("home")->text().trimmed(), QStringLiteral("Home"));
  QCOMPARE(button("catalog")->text().trimmed(), QStringLiteral("1. Catalog"));
  QCOMPARE(button("waveform")->text().trimmed(),
           QStringLiteral("2. Waveforms"));
  QCOMPARE(button("ml")->text().trimmed(),
           QStringLiteral("3. Machine learning"));
  QCOMPARE(button("earlywarning")->text().trimmed(),
           QStringLiteral("EARLYWARNING"));
  QVERIFY(button("home")->property("home").toBool());
  // In that order from the top, with the divider between ml and the rest.
  const auto y = [&](const QString &page) {
    return button(page)->mapTo(&w, QPoint()).y();
  };
  QVERIFY(y("home") < y("catalog") && y("catalog") < y("waveform") &&
          y("waveform") < y("ml") && y("ml") < y("earlywarning") &&
          y("earlywarning") < y("settings"));
  auto *divider = w.findChild<QFrame *>("navDivider");
  QVERIFY(divider);
  const int dy = divider->mapTo(&w, QPoint()).y();
  QVERIFY(y("ml") < dy && dy < y("earlywarning"));
  // Alt+1 … pick them.
  QCOMPARE(button("home")->shortcut(), QKeySequence(Qt::ALT | Qt::Key_1));
  QCOMPARE(button("ml")->shortcut(), QKeySequence(Qt::ALT | Qt::Key_4));
  QCOMPARE(button("settings")->shortcut(), QKeySequence(Qt::ALT | Qt::Key_6));
  button("ml")->click();
  QCOMPARE(w.currentPage(), groups::kMl);
  QVERIFY(button("ml")->isChecked());

  // A group's steps are numbered tabs; a page of one step has none.
  GroupPage *waveform = w.page(groups::kWaveform);
  QVERIFY(waveform);
  QCOMPARE(waveform->count(), 4);
  QCOMPARE(waveform->tabText(0), QStringLiteral("1 · CASES"));
  QCOMPARE(waveform->tabText(3), QStringLiteral("4 · COMPARE"));
  auto *tabs = waveform->findChild<QTabBar *>("stepTabs");
  QVERIFY(tabs);
  w.showModule("waveform");
  QVERIFY(tabs->isVisible());
  QCOMPARE(tabs->tabText(1), QStringLiteral("2 · TDVMS"));
  QVERIFY(tabs->tabToolTip(1).contains("tdvms page"));
  // Home's tabs are not numbered.
  QCOMPARE(w.page(groups::kHome)->tabText(1), QStringLiteral("RUNS"));
  w.showModule("settings");
  QVERIFY(!w.page("settings")->findChild<QTabBar *>("stepTabs")->isVisible());
  // A tab picked by hand is a step like any other.
  w.showModule("waveform");
  tabs->setCurrentIndex(2);
  QCOMPARE(w.currentStep(), QStringLiteral("features"));
  auto *title = w.findChild<QLabel *>("pageTitle");
  QCOMPARE(title->text(), QStringLiteral("2. Seismic signals"));
  // The module groups have a context bar; Home and the own pages do not.
  QVERIFY(w.page(groups::kCatalog)->contextBar());
  QVERIFY(w.page(groups::kWaveform)->contextBar());
  QVERIFY(w.page(groups::kMl)->contextBar());
  QVERIFY(!w.page(groups::kHome)->contextBar());
  QVERIFY(!w.page("settings")->contextBar());
  // A step finds the bar over it.
  QCOMPARE(ContextBar::forWidget(w.findChild<QLabel *>("page-features")),
           w.page(groups::kWaveform)->contextBar());
  QVERIFY(!ContextBar::forWidget(w.findChild<QLabel *>("page-settings")));
  // Others can list a group's steps (Home's cards do).
  const QList<StepInfo> steps = s.nav->steps(groups::kCatalog);
  QCOMPARE(steps.size(), 2);
  QCOMPARE(steps[1].id, QStringLiteral("indicators"));
  QCOMPARE(steps[1].title, QStringLiteral("INDICATORS"));
  QVERIFY(s.nav->steps(QStringLiteral("settings")).isEmpty());
  // The window comes back on the step it was closed on.
  w.showModule("compare");
  QVERIFY(w.close());
  QCOMPARE(s.settings->value("ui/page").toString(), QStringLiteral("compare"));
}

void TstShell::everyOldIdLandsOnItsStep() {
  Shell s = makeShell();
  MainWindow &w = *s.window;
  w.show();
  QVERIFY(QTest::qWaitForWindowExposed(&w));
  // Every page id the application had before the groups, through the
  // navigator and through showModule(): the right page, the right step,
  // and the page itself still gets its arguments.
  const QList<std::pair<QString, QString>> where = {
      {"cases", "waveform"},       {"tdvms", "waveform"},
      {"runs", "home"},            {"compare", "waveform"},
      {"features", "waveform"},    {"classification", "ml"},
      {"analysis", "catalog"},     {"indicators", "catalog"},
      {"earlywarning", "earlywarning"}, {"settings", "settings"}};
  for (const auto &[id, page] : where) {
    w.showModule("home");
    const QVariantMap args{{"case", id + "-case"}, {"stations", QStringList{"X"}}};
    s.nav->show(id, args);
    QCOMPARE(w.currentPage(), page);
    QCOMPARE(w.currentStep(), id);
    auto *label = w.findChild<QLabel *>("page-" + id);
    QVERIFY2(label, qPrintable(id));
    QVERIFY2(label->isVisible(), qPrintable(id));
    QCOMPARE(label->property("args").toMap(), args);
    w.showModule("home");
    w.showModule(id);
    QCOMPARE(w.currentStep(), id);
    QCOMPARE(w.pageOf(id), page);
  }
  // A group's id shows the group as it was left.
  w.showModule("features");
  w.showModule("settings");
  s.nav->show(groups::kWaveform);
  QCOMPARE(w.currentStep(), QStringLiteral("features"));
  // The jobs panel, and Home's requests for a study.
  auto *jobsArea = w.findChild<QWidget *>("jobsArea");
  QVERIFY(jobsArea);
  s.nav->show(kNavJobsPanel);
  QVERIFY(jobsArea->isVisible());
  QSignalSpy newAsked(&w, &MainWindow::newStudyRequested);
  QSignalSpy openAsked(&w, &MainWindow::openStudyRequested);
  s.nav->show(kNavNewStudy);
  s.nav->show(kNavOpenStudy);
  QCOMPARE(newAsked.size(), 1);
  QCOMPARE(openAsked.size(), 1);
  // Unknown ids change nothing.
  w.showModule("compare");
  s.nav->show(QStringLiteral("no-such-page"));
  QCOMPARE(w.currentStep(), QStringLiteral("compare"));
}

void TstShell::nextLeadsThroughTheSteps() {
  Shell s = makeShell();
  MainWindow &w = *s.window;
  w.show();
  QVERIFY(QTest::qWaitForWindowExposed(&w));
  auto *next = w.findChild<QPushButton *>("nextStep");
  QVERIFY(next);
  w.showModule("cases");
  QVERIFY(next->isVisible());
  QCOMPARE(next->text(), QStringLiteral("Next: TDVMS →"));
  next->click();
  QCOMPARE(w.currentStep(), QStringLiteral("tdvms"));
  // From a module's last step to the next module.
  w.showModule("compare");
  QCOMPARE(next->text(), QStringLiteral("Next: 3. Machine learning →"));
  next->click();
  QCOMPARE(w.currentPage(), groups::kMl);
  QCOMPARE(w.currentStep(), QStringLiteral("classification"));
  // The last module, Home and the pages of their own lead nowhere.
  QVERIFY(!next->isVisible());
  w.showModule("home");
  QVERIFY(!next->isVisible());
  w.showModule("settings");
  QVERIFY(!next->isVisible());
  w.showModule("indicators");
  QCOMPARE(next->text(), QStringLiteral("Next: 2. Waveforms →"));
}

void TstShell::ownPagesAndUnknownGroups() {
  // A page of its own in the Study section (the map) goes just under Home;
  // a group the window does not know gets a page after the three modules.
  Shell s = makeShell([](ModuleRegistry &m) {
    using S = Module::Section;
    m.emplace<FakeModule>(QStringLiteral("settings"), S::Footer);
    m.emplace<FakeModule>(QStringLiteral("cases"), S::Study,
                          groups::kWaveform);
    m.emplace<FakeModule>(QStringLiteral("odd"), S::Tools,
                          QStringLiteral("elsewhere"));
    m.emplace<FakeModule>(QStringLiteral("map"), S::Study);
    m.emplace<FakeModule>(QStringLiteral("runs"), S::Study, groups::kHome);
  });
  MainWindow &w = *s.window;
  QCOMPARE(w.pageIds(), (QStringList{"home", "map", "waveform", "elsewhere",
                                     "settings"}));
  w.showModule("map");
  QCOMPARE(w.findChild<QLabel *>("pageTitle")->text(), QStringLiteral("MAP"));
  w.showModule("odd");
  QCOMPARE(w.currentPage(), QStringLiteral("elsewhere"));
  QCOMPARE(w.findChild<QLabel *>("pageTitle")->text(), QStringLiteral("ODD"));
  // The waveform group alone is still the second module.
  QCOMPARE(w.page(groups::kWaveform)->tabText(0), QStringLiteral("1 · CASES"));
  // A study page of its own still offers New and Open with no study.
  w.show();
  QVERIFY(QTest::qWaitForWindowExposed(&w));
  w.showModule("map");
  QVERIFY(w.findChild<QWidget *>("studyBar")->isVisible());
}

void TstShell::stepsOfOneModuleInTwoGroups() {
  SplitModule *split = nullptr;
  Shell s = makeShell([&split](ModuleRegistry &m) {
    using S = Module::Section;
    m.emplace<FakeModule>(QStringLiteral("analysis"), S::Tools,
                          groups::kCatalog);
    m.emplace<FakeModule>(QStringLiteral("cases"), S::Study,
                          groups::kWaveform);
    split = m.emplace<SplitModule>();
  });
  MainWindow &w = *s.window;
  // Ordered by Step::order within each group, then as registered.
  QCOMPARE(w.stepIds(), (QStringList{"analysis", "split.first", "split.second",
                                     "cases"}));
  QCOMPARE(w.pageOf("split.first"), groups::kCatalog);
  QCOMPARE(w.pageOf("split.second"), groups::kWaveform);
  // The module's id is its first step.
  w.showModule("split");
  QCOMPARE(w.currentStep(), QStringLiteral("split.first"));
  s.nav->show(QStringLiteral("split.second"));
  QCOMPARE(w.currentStep(), QStringLiteral("split.second"));
  // The titles are asked for again on a language change.
  QCOMPARE(w.page(groups::kCatalog)->tabText(1),
           QStringLiteral("2 · First step"));
  split->suffix = QStringLiteral("again");
  QEvent change(QEvent::LanguageChange);
  QCoreApplication::sendEvent(w.page(groups::kCatalog), &change);
  QCOMPARE(w.page(groups::kCatalog)->findChild<QTabBar *>("stepTabs")
               ->tabText(1),
           QStringLiteral("2 · First again"));
}

// ---- Home and the active case ----

void TstShell::homeNextStep() {
  using home::Next;
  home::Summary s;
  QCOMPARE(home::nextStep(s), Next::OpenStudy);
  s.open = true;
  QCOMPARE(home::nextStep(s), Next::AddCases);
  s.cases = 2;
  s.stationRows = 3;
  s.rowsWithData = 2;
  s.caseMissingData = QStringLiteral("elbistan");
  s.stationsMissingData = {QStringLiteral("4631")};
  QCOMPARE(home::nextStep(s), Next::GetData);
  s.caseMissingData.clear();
  s.stationsMissingData.clear();
  s.rowsWithData = 3;
  // No recipe yet, or cells to run.
  QCOMPARE(home::nextStep(s), Next::Run);
  s.recipes = 1;
  s.cellsTotal = 4;
  s.cellsDone = 3;
  s.cellsStale = 1;
  QCOMPARE(home::nextStep(s), Next::Run);
  s.cellsStale = 0;
  s.cellsFailed = 1;
  QCOMPARE(home::nextStep(s), Next::Run);
  s.cellsFailed = 0;
  s.cellsMissing = 1;
  QCOMPARE(home::nextStep(s), Next::Run);
  // Everything run (cells that wait for an input are the Runs page's to
  // explain): the comparison.
  s.cellsMissing = 0;
  s.cellsBlocked = 1;
  QCOMPARE(home::nextStep(s), Next::Compare);
}

void TstShell::homeCountsTheStudy() {
  QCOMPARE(home::summarize(nullptr).open, false);
  Study st = sampleStudy(dir_->filePath("study"));
  QVERIFY(QDir().mkpath(st.dir));
  // A reference date beside the earthquake; stations without waveforms.
  study::Case quiet = study::referenceCase(
      QStringLiteral("Quiet"), QDateTime(QDate(2021, 6, 1), QTime(0, 0),
                                         QTimeZone::UTC),
      38.3, 39.0);
  quiet.id = QStringLiteral("quiet");
  quiet.stations << study::StationRef{QStringLiteral("ELZG"), 38.6, 39.2};
  st.cases << quiet;
  home::Summary s = home::summarize(&st);
  QVERIFY(s.open);
  QCOMPARE(s.name, st.name);
  QCOMPARE(s.cases, 2);
  QCOMPARE(s.earthquakes, 1);
  QCOMPARE(s.references, 1);
  QCOMPARE(s.stationRows, 1);
  QCOMPARE(s.rowsWithData, 0);
  QCOMPARE(s.caseMissingData, QStringLiteral("quiet"));
  QCOMPARE(s.stationsMissingData, QStringList{"ELZG"});
  QCOMPARE(home::nextStep(s), home::Next::GetData);
  // A station with a folder of its own has data.
  const QString own = dir_->filePath("own/ELZG");
  QVERIFY(QDir().mkpath(own));
  st.cases[1].stations[0].dataDir = own;
  s = home::summarize(&st);
  QCOMPARE(s.rowsWithData, 1);
  QVERIFY(s.caseMissingData.isEmpty());
  QCOMPARE(home::nextStep(s), home::Next::Run); // no recipe yet
  // A recipe per case and one per station: one cell per case, one per
  // ticked station (a case without stations waits for one).
  st.recipes << study::defaultRecipe(study::kToolIndicators)
             << study::defaultRecipe(study::kToolFeatures);
  st.recipes[0].id = QStringLiteral("ind");
  st.recipes[1].id = QStringLiteral("fx");
  s = home::summarize(&st);
  QCOMPARE(s.recipes, 2);
  QCOMPARE(s.tools.value(study::kToolIndicators).total, 2);
  QCOMPARE(s.tools.value(study::kToolFeatures).total, 2);
  QCOMPARE(s.cellsTotal, 4);
  QCOMPARE(s.cellsDone, 0);
  QCOMPARE(s.cellsMissing + s.cellsStale + s.cellsFailed + s.cellsBlocked, 4);
}

void TstShell::homePage() {
  Shell s = makeShell();
  MainWindow &w = *s.window;
  w.show();
  QVERIFY(QTest::qWaitForWindowExposed(&w));
  w.showModule("home");
  auto *page = w.findChild<HomePage *>();
  QVERIFY(page);
  auto *text = page->findChild<QLabel *>("nextText");
  auto *go = page->findChild<QPushButton *>("nextButton");
  QVERIFY(text && go);
  // No study: the next step is one, and the button asks the window.
  QTRY_COMPARE(page->next(), home::Next::OpenStudy);
  QVERIFY(text->text().contains("No study is open"));
  QSignalSpy newAsked(&w, &MainWindow::newStudyRequested);
  go->click();
  QCOMPARE(newAsked.size(), 1);
  // A study without cases: add them, on the Cases step.
  QVERIFY(s.store->create(dir_->filePath("study"), "Mine"));
  QTRY_COMPARE(page->next(), home::Next::AddCases);
  go->click();
  QCOMPARE(w.currentStep(), QStringLiteral("cases"));
  // A case whose station has no waveforms: the Data step, with what the
  // case needs.
  w.showModule("home");
  QVERIFY(s.store->update([](Study &st) {
    study::Case c = sampleStudy(st.dir).cases.first();
    c.stations << study::StationRef{QStringLiteral("ELZG"), 38.6, 39.2};
    st.cases << c;
  }));
  QTRY_COMPARE(page->next(), home::Next::GetData);
  QVERIFY2(page->nextText().contains("Şırnak 2020") &&
               page->nextText().contains("ELZG"),
           qPrintable(page->nextText()));
  go->click();
  QCOMPARE(w.currentStep(), QStringLiteral("tdvms"));
  const QVariantMap args =
      w.findChild<QLabel *>("page-tdvms")->property("args").toMap();
  QCOMPARE(args.value("stations").toStringList(), QStringList{"ELZG"});
  QCOMPARE(args.value("case").toString(), QStringLiteral("Şırnak 2020"));
  QCOMPARE(args.value("end").toString(),
           QStringLiteral("2020-01-24T17:55:14Z"));
  // The tiles and the module cards count what is there.
  w.showModule("home");
  QTRY_VERIFY(page->findChild<StatTile *>() &&
              page->findChild<StatTile *>()->isVisible());
  QCOMPARE(page->summary().cases, 1);
  Card *waveform = nullptr;
  for (Card *c : page->findChildren<Card *>("moduleCard"))
    if (c->property("group").toString() == groups::kWaveform)
      waveform = c;
  QVERIFY(waveform);
  QStringList steps;
  for (QLabel *l : waveform->findChildren<QLabel *>("homeStep"))
    steps << l->text();
  QCOMPARE(steps, (QStringList{"CASES", "TDVMS", "FEATURES", "COMPARE"}));
  QStringList pills;
  for (Pill *p : waveform->findChildren<Pill *>())
    pills << p->text();
  QCOMPARE(pills.size(), 2); // cases and data; features has no recipe
  QVERIFY2(pills[0].contains("1 case"), qPrintable(pills.join('|')));
  QVERIFY2(pills[1].contains("1 station"), qPrintable(pills.join('|')));
  // "Go to the module" opens the group.
  for (QPushButton *b : waveform->findChildren<QPushButton *>("goToModule"))
    b->click();
  QCOMPARE(w.currentPage(), groups::kWaveform);
}

void TstShell::activeCaseIsSharedByThePages() {
  QSettings settings(dir_->filePath("s.ini"), QSettings::IniFormat);
  StudyStore other(&settings);
  StudyStore withSettings(&settings);
  auto *active = new study::ActiveCase(&withSettings);
  QCOMPARE(study::ActiveCase::of(&withSettings), active);
  QCOMPARE(study::ActiveCase::of(&other), nullptr);
  QVERIFY(active->caseId().isEmpty());
  QSignalSpy changed(active, &study::ActiveCase::changed);

  // A study with two cases: the first is active, at its first station.
  QVERIFY(withSettings.create(dir_->filePath("study"), "Two"));
  QVERIFY(withSettings.update([](Study &st) {
    study::Case a = sampleStudy(st.dir).cases.first();
    a.id = "a";
    a.stations << study::StationRef{"AAA", 38, 39}
               << study::StationRef{"BBB", 38, 39};
    study::Case b = a;
    b.id = "b";
    b.name = "Second";
    b.stations = {study::StationRef{"BBB", 38, 39},
                  study::StationRef{"CCC", 38, 39}};
    st.cases << a << b;
  }));
  QCOMPARE(active->caseId(), QStringLiteral("a"));
  QCOMPARE(active->station(), QStringLiteral("AAA"));
  QVERIFY(changed.size() >= 1);

  ContextBar bar(&withSettings, active);
  StudyInputsBar inputs(&withSettings, &settings, "test/useStudy",
                        StudyInputsBar::Needs::CaseAndStation, QString());
  bar.show();
  inputs.show();
  QSignalSpy told(&inputs, &StudyInputsBar::inputsChanged);
  QCOMPARE(inputs.activeCase(), active);
  auto *barCase = bar.findChild<QComboBox *>("contextCase");
  auto *barStation = bar.findChild<QComboBox *>("contextStation");
  auto *inCase = inputs.findChild<QComboBox *>("studyCase");
  auto *inStation = inputs.findChild<QComboBox *>("studyStation");
  QVERIFY(barCase && barStation && inCase && inStation);
  QCOMPARE(barCase->currentData().toString(), QStringLiteral("a"));
  QCOMPARE(inCase->currentData().toString(), QStringLiteral("a"));

  // Chosen in the context bar: the page's bar follows, and tells its page
  // once.
  barCase->setCurrentIndex(barCase->findData("b"));
  QCOMPARE(active->caseId(), QStringLiteral("b"));
  QCOMPARE(active->station(), QStringLiteral("BBB")); // b's first
  QCOMPARE(inCase->currentData().toString(), QStringLiteral("b"));
  QCOMPARE(inStation->currentData().toString(), QStringLiteral("BBB"));
  QCOMPARE(inputs.currentCase()->id, QStringLiteral("b"));
  QCOMPARE(told.size(), 1);
  // Chosen in the page's bar: the context bar follows.
  inStation->setCurrentIndex(inStation->findData("CCC"));
  QCOMPARE(active->station(), QStringLiteral("CCC"));
  QCOMPARE(barStation->currentData().toString(), QStringLiteral("CCC"));
  QCOMPARE(inputs.currentStation()->code, QStringLiteral("CCC"));
  QCOMPARE(told.size(), 2);
  inCase->setCurrentIndex(inCase->findData("a"));
  QCOMPARE(active->caseId(), QStringLiteral("a"));
  QCOMPARE(active->station(), QStringLiteral("AAA")); // a has no CCC
  QCOMPARE(barCase->currentData().toString(), QStringLiteral("a"));
  QCOMPARE(told.size(), 3);
  active->set("b", "CCC");
  QCOMPARE(active->station(), QStringLiteral("CCC"));
  active->set("no-such-case");
  QCOMPARE(active->caseId(), QStringLiteral("b"));
  QCOMPARE(told.size(), 4);

  // The study changes: what is gone falls back to the first case; the
  // page's bar is told once, by the study's change.
  told.clear();
  QVERIFY(withSettings.update(
      [](Study &st) { st.cases.removeIf([](auto &c) { return c.id == "b"; }); }));
  QCOMPARE(active->caseId(), QStringLiteral("a"));
  QCOMPARE(active->station(), QStringLiteral("AAA"));
  QCOMPARE(inCase->currentData().toString(), QStringLiteral("a"));
  QCOMPARE(barCase->count(), 1);
  QCOMPARE(told.size(), 1);

  // Unticked, the page's bar shows the choice but tells its page nothing.
  inputs.findChild<QCheckBox *>("useStudy")->setChecked(false);
  told.clear();
  active->setStation("BBB");
  QCOMPARE(inStation->currentData().toString(), QStringLiteral("BBB"));
  QCOMPARE(told.size(), 0);
  // The page can leave the choice to a context bar above it.
  inputs.setPickersVisible(false);
  QVERIFY(!inCase->isVisibleTo(&inputs) && !inStation->isVisibleTo(&inputs));
  QVERIFY(bar.isVisible() && inputs.isVisible());

  // No study: nothing is active, and both bars hide.
  withSettings.close();
  QVERIFY(active->caseId().isEmpty());
  QVERIFY(active->currentCase() == nullptr);
  QVERIFY(bar.isHidden());
  QVERIFY(inputs.isHidden());
}

void TstShell::widgetsOfTheLook() {
  QSettings settings(dir_->filePath("s.ini"), QSettings::IniFormat);
  Theme theme(&settings);
  // A pill: the state's glyph before the text, the state's name for the
  // style sheet.
  Pill pill(Pill::Kind::Stale, QStringLiteral("2 stale"));
  QCOMPARE(pill.text(), QStringLiteral("↻ 2 stale"));
  QCOMPARE(pill.property("kind").toString(), QStringLiteral("stale"));
  pill.set(Pill::Kind::Ok, QStringLiteral("4 / 4"));
  QCOMPARE(pill.text(), QStringLiteral("✓ 4 / 4"));
  QCOMPARE(pill.kind(), Pill::Kind::Ok);
  pill.set(Pill::Kind::Failed, QStringLiteral("plain"), false);
  QCOMPARE(pill.text(), QStringLiteral("plain"));
  QCOMPARE(pill.objectName(), QStringLiteral("pill"));

  // A card: no header row until it has something to show in it.
  Card card;
  card.show();
  QVERIFY(!card.header()->isVisible());
  card.setTitle(QStringLiteral("Cases"));
  QVERIFY(card.header()->isVisible());
  auto *action = new QPushButton(QStringLiteral("Add"));
  card.addAction(action);
  QCOMPARE(action->parentWidget(), card.header());
  auto *body = new QLabel(QStringLiteral("body"));
  card.body()->addWidget(body);
  QVERIFY(card.isAncestorOf(body));
  card.setStripe(QStringLiteral("orange"));
  QCOMPARE(card.property("stripe").toString(), QStringLiteral("orange"));

  // The step strip: "CURRENT STEP" unless told otherwise, and its buttons
  // in the look asked for.
  StepStrip strip;
  auto *caption = strip.findChild<QLabel *>("stepCaption");
  QVERIFY(caption);
  QCOMPARE(caption->text(), QStringLiteral("CURRENT STEP"));
  strip.setCaption(QStringLiteral("Current step · recipe 2"));
  QCOMPARE(caption->text(), QStringLiteral("CURRENT STEP · RECIPE 2"));
  QPushButton *next = strip.addButton(QStringLiteral("Next →"), ui::Look::Dark);
  QCOMPARE(next->property("look").toString(), QStringLiteral("dark"));
  ui::setLook(next, ui::Look::Primary);
  QVERIFY(next->property("primary").toBool());
  QVERIFY(next->property("look").toString().isEmpty());

  // A tile puts its caption in capitals, as the language writes them.
  StatTile tile(QStringLiteral("cases"));
  tile.setValue(QStringLiteral("4"));
  tile.setCaption(QStringLiteral("cases"));
  QCOMPARE(tile.captionLabel()->text(), QStringLiteral("CASES"));
  I18n i18n(&settings);
  i18n.setLanguage(QStringLiteral("tr"));
  QCOMPARE(ui::caps(QStringLiteral("istasyon")), QStringLiteral("İSTASYON"));
  i18n.setLanguage(QStringLiteral("en"));
  QCOMPARE(ui::caps(QStringLiteral("istasyon")), QStringLiteral("ISTASYON"));
}

void TstShell::windowComesBackWhereItCanBeReached() {
  const auto reachable = [](const QWidget &w) {
    const QRect top(w.frameGeometry().topLeft(), QSize(w.width(), 40));
    for (const QScreen *s : QGuiApplication::screens())
      if (s->availableGeometry().intersects(top))
        return true;
    return false;
  };
  // A first start has no saved place: a sane size, on a screen.
  {
    Shell s = makeShell();
    s.window->show();
    QVERIFY(QTest::qWaitForWindowExposed(s.window.get()));
    QVERIFY(s.window->width() >= 400 && s.window->height() >= 300);
    QVERIFY(reachable(*s.window));
    // Left far outside every screen (a monitor that has gone since).
    s.window->move(-9000, -9000);
    QVERIFY(s.window->close());
    bool saved = false;
    for (const QString &key : s.settings->allKeys())
      saved = saved || key.startsWith("ui/geometry-");
    QVERIFY(saved);
  }
  // The next start does not put it back out there.
  {
    Shell s = makeShell();
    s.window->show();
    QVERIFY(QTest::qWaitForWindowExposed(s.window.get()));
    QTRY_VERIFY(reachable(*s.window));
    QVERIFY(s.window->width() >= 400 && s.window->height() >= 300);
  }
}

void TstShell::diagnosticsHoldNothingPersonal() {
  // The scrubber on its own.
  const QString raw = QStringLiteral(
      "catalog /home/ayse/veri/katalog.csv\n"
      "mailbox ayse.yilmaz@example.edu.tr and /media/ayse/disk/x\n"
      "C:\\Users\\ayse\\AppData and c:/users/AYSE/data\n"
      "ayseli is another word; /mnt/data/stations stays");
  const QString clean = scrubbed(raw, QStringLiteral("/home/ayse"));
  QVERIFY2(!clean.contains("/home/ayse"), qPrintable(clean));
  QVERIFY(clean.contains("~/veri/katalog.csv"));
  QVERIFY(!clean.contains("@"));
  QVERIFY(clean.contains("<address>"));
  QVERIFY(clean.contains("/media/<user>/disk/x"));
  QVERIFY(clean.contains("Users\\<user>\\AppData"));
  QVERIFY(clean.contains("users/<user>/data"));
  QVERIFY(clean.contains("ayseli is another word"));
  QVERIFY(clean.contains("/mnt/data/stations stays"));

  Shell s = makeShell();
  const QString where = dir_->filePath("somewhere/private/my-study");
  QVERIFY(s.store->create(where, "Tez çalışması"));
  QVERIFY(s.store->update([](Study &st) {
    study::Case c;
    c.id = "a";
    c.name = "A";
    c.time = QDateTime(QDate(2020, 1, 24), QTime(0, 0), QTimeZone::UTC);
    st.cases << c;
  }));
  // A failed job whose last words name the study's place and an address.
  const QString said = "error: cannot read " + where +
                       "/a/x.mseed, write to someone@example.org";
  Job *job = s.jobs->add(new TaskJob("Features · A", "features", "run",
                                     [said](TaskContext &ctx) {
                                       ctx.log(said);
                                       return 2;
                                     }));
  QTRY_COMPARE(job->state(), Job::State::Failed);
  QTRY_VERIFY(job->log().join('\n').contains("someone@example.org"));

  const QString text = s.window->diagnostics();
  QVERIFY2(text.contains(QCoreApplication::applicationVersion()),
           qPrintable(text));
  QVERIFY(text.contains("Qt " + QLatin1String(qVersion())));
  QVERIFY(text.contains("Language: en"));
  QVERIFY(text.contains("\"Tez çalışması\" (folder my-study): 1 case(s)"));
  QVERIFY(text.contains("1 failed"));
  QVERIFY(text.contains("Features · A"));
  QVERIFY(text.contains("<study>/a/x.mseed"));
  // Nothing of where things are, and no address.
  QVERIFY2(!text.contains(dir_->path()), qPrintable(text));
  QVERIFY(!text.contains("somewhere/private"));
  QVERIFY(!text.contains(QDir::homePath()) || QDir::homePath().size() < 2);
  QVERIFY(!text.contains("@"));
  endJobs(*s.jobs);
}

// ---- updates ----

void TstShell::versionsAndOffers() {
  // Pre-releases among themselves, and against their release.
  QVERIFY(UpdateCheck::isNewer("v0.4.0-beta.2", "0.4.0-beta.1"));
  QVERIFY(UpdateCheck::isNewer("v0.4.0-beta.10", "0.4.0-beta.9"));
  QVERIFY(UpdateCheck::isNewer("v0.4.0-rc.1", "0.4.0-beta.3"));
  QVERIFY(!UpdateCheck::isNewer("v0.4.0-beta.1", "0.4.0-beta.2"));
  QVERIFY(!UpdateCheck::isNewer("v0.4.0-beta.2", "0.4.0"));
  QVERIFY(UpdateCheck::isNewer("v0.4.0", "0.4.0-rc.1"));
  QVERIFY(UpdateCheck::isNewer("v0.4.1-beta.1", "0.4.0"));
  QVERIFY(UpdateCheck::isPreRelease("0.4.0-beta.1"));
  QVERIFY(!UpdateCheck::isPreRelease("0.4.0"));

  const QStringList tags{"v0.4.0-beta.2", "v0.4.0-beta.1", "v0.3.0",
                         "v0.2.1", "not-a-version", ""};
  // A released build is never offered a pre-release.
  QCOMPARE(UpdateCheck::bestOffer(tags, "0.2.1"), QStringLiteral("v0.3.0"));
  QCOMPARE(UpdateCheck::bestOffer(tags, "0.3.0"), QString());
  // A beta takes a later beta, and its release once it is out; never an
  // older released version.
  QCOMPARE(UpdateCheck::bestOffer(tags, "0.4.0-beta.1"),
           QStringLiteral("v0.4.0-beta.2"));
  QCOMPARE(UpdateCheck::bestOffer(tags, "0.4.0-beta.2"), QString());
  QCOMPARE(UpdateCheck::bestOffer(tags + QStringList{"v0.4.0"},
                                  "0.4.0-beta.2"),
           QStringLiteral("v0.4.0"));
}

void TstShell::updateStartsOnlyOnceClosing() {
  QSettings settings(dir_->filePath("u.ini"), QSettings::IniFormat);
  UpdateCheck updates(&settings, nullptr);
  QStringList steps;
  int jobs = 0;
  bool stopAnswer = false, closes = true, launches = true;
  updates.runningJobs = [&] { return jobs; };
  updates.confirmStopJobs = [&](int n) {
    steps << QStringLiteral("ask %1").arg(n);
    return stopAnswer;
  };
  updates.closeForUpdate = [&] {
    steps << "close";
    return closes;
  };
  updates.launch = [&](const QString &v) {
    steps << "launch " + v;
    return launches;
  };
  updates.quit = [&] { steps << "quit"; };

  // Nothing running: close first, then the updater, then out.
  QString why;
  QVERIFY(updates.startUpdate("v0.4.0", &why));
  QCOMPARE(steps, (QStringList{"close", "launch v0.4.0", "quit"}));
  QVERIFY(why.isEmpty());

  // Jobs running and "not now": nothing is started, nothing to explain.
  steps.clear();
  jobs = 2;
  QVERIFY(!updates.startUpdate("v0.4.0", &why));
  QCOMPARE(steps, (QStringList{"ask 2"}));
  QVERIFY(why.isEmpty());

  // "Stop them and update", but the window does not close: no updater.
  steps.clear();
  stopAnswer = true;
  closes = false;
  QVERIFY(!updates.startUpdate("v0.4.0", &why));
  QCOMPARE(steps, (QStringList{"ask 2", "close"}));
  QVERIFY(!why.isEmpty());

  // It closes: the updater follows.
  steps.clear();
  why.clear();
  closes = true;
  QVERIFY(updates.startUpdate("v0.4.0", &why));
  QCOMPARE(steps, (QStringList{"ask 2", "close", "launch v0.4.0", "quit"}));

  // No updater to start: said, and the application is not told to quit.
  steps.clear();
  jobs = 0;
  launches = false;
  QVERIFY(!updates.startUpdate("v0.4.0", &why));
  QCOMPARE(steps, (QStringList{"close", "launch v0.4.0"}));
  QVERIFY(!why.isEmpty());

  // The main window's part: closing for an update does not ask again.
  Shell s = makeShell();
  s.window->show();
  QVERIFY(QTest::qWaitForWindowExposed(s.window.get()));
  auto latch = std::make_shared<Latch>();
  Job *job = s.jobs->add(latchJob("long", latch));
  QTRY_COMPARE(s.jobs->runningCount(), 1);
  int asked = 0;
  s.window->confirmQuit = [&asked](const QString &) {
    ++asked;
    return false;
  };
  QVERIFY(s.window->updates()->runningJobs);
  QCOMPARE(s.window->updates()->runningJobs(), 1);
  QVERIFY(s.window->closeForUpdate());
  QCOMPARE(asked, 0);
  QTRY_COMPARE(job->state(), Job::State::Cancelled);
  endJobs(*s.jobs);
}

void TstShell::installerLeavesARunningAppAlone() {
  const QString pid = QString::number(QCoreApplication::applicationPid());
  const QString home = dir_->filePath("install-home");
  QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
  env.insert("SISMOKAOS_HOME", home);
  QProcess p;
  p.setProcessEnvironment(env);
  p.setProcessChannelMode(QProcess::MergedChannels);
#ifdef Q_OS_WIN
  const QString script =
      QDir::toNativeSeparators(QStringLiteral(SKG_SOURCE_DIR "/install.ps1"));
  const QString shell = QStandardPaths::findExecutable("powershell");
  if (shell.isEmpty())
    QSKIP("no powershell on the PATH");
  const QStringList base{"-NoProfile", "-ExecutionPolicy", "Bypass", "-File",
                         script};
  const QStringList stillRunning = base + QStringList{"-WaitPid", pid,
                                                      "-WaitSeconds", "1",
                                                      "-DryRun"};
  const QStringList nobody = base + QStringList{"-DryRun"};
#else
  const QString script = QStringLiteral(SKG_SOURCE_DIR "/install.sh");
  const QString shell = QStringLiteral("/bin/sh");
  if (QStandardPaths::findExecutable("curl").isEmpty())
    QSKIP("the script needs curl, which is not on the PATH");
  const QStringList stillRunning{script,       "--wait-pid", pid,
                                 "--wait-seconds", "1",      "--dry-run"};
  const QStringList nobody{script, "--dry-run"};
#endif
  // This very process is "the application": it is still here after the
  // wait, so the script must stop, non-zero, having changed nothing.
  p.start(shell, stillRunning);
  QVERIFY2(p.waitForFinished(120000), qPrintable(p.errorString()));
  const QString out = QString::fromUtf8(p.readAll());
  if (out.contains("only x86_64 Linux builds are published") ||
      out.contains("unsupported system"))
    QSKIP("the installer does not serve this system");
  QCOMPARE(p.exitStatus(), QProcess::NormalExit);
  QVERIFY2(p.exitCode() != 0, qPrintable(out));
  QVERIFY2(out.contains("still running") && out.contains("nothing was changed"),
           qPrintable(out));
  QVERIFY(!QFileInfo::exists(home));

  // With nobody to wait for, the dry run gets past the wait and ends well,
  // again without touching anything.
  p.start(shell, nobody);
  QVERIFY2(p.waitForFinished(120000), qPrintable(p.errorString()));
  const QString out2 = QString::fromUtf8(p.readAll());
  QVERIFY2(p.exitCode() == 0, qPrintable(out2));
  QVERIFY2(out2.contains("dry run"), qPrintable(out2));
  QVERIFY(!QFileInfo::exists(home));
}

void TstShell::keepAwakeSaysWhatItCanDo() {
  const QString how = KeepAwake::mechanism();
#ifdef Q_OS_WIN
  QCOMPARE(how, QStringLiteral("SetThreadExecutionState"));
#else
  QVERIFY(how.isEmpty() || how == QLatin1String("caffeinate") ||
          how == QLatin1String("systemd-inhibit"));
#endif
  // Switching it on and off must be harmless whatever the system offers.
  KeepAwake awake;
  QVERIFY(!awake.active());
  awake.setActive(true);
  QVERIFY(awake.active());
  awake.setActive(true);
  awake.setActive(false);
  QVERIFY(!awake.active());
}

QTEST_MAIN(TstShell)
#include "tst_shell.moc"
