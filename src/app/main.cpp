// Entry point: registers the modules and shows the main window.
#include <QApplication>
#include <QCommandLineParser>
#include <QDir>
#include <QEventLoop>
#include <QSize>
#include <QTimer>

#include <QIcon>
#include <QSettings>
#include <memory>

#include "api/backend.h"
#include "app/appmodules.h"
#include "app/diagnostics.h"
#include "app/mainwindow.h"
#include "core/i18n.h"
#include "core/moduleregistry.h"
#include "core/theme.h"
#include "core/ui.h"
#include "jobs/jobmodel.h"
#include "study/scancache.h"
#include "modules/study/studyswitcher.h"
#include "study/activecase.h"
#include "study/store.h"
#include "tools/toolregistry.h"

using namespace skg;

int main(int argc, char *argv[]) {
  QApplication app(argc, argv);
  // A decimal point everywhere, whatever the system is set to (core/ui.h).
  ui::pinNumberFormat();
  // The station list and catalogs embedded in the tdvms library (a static
  // library's resources are only linked in when something names them).
  Q_INIT_RESOURCE(data);
  QCoreApplication::setOrganizationName(QStringLiteral("sismokaos"));
  QCoreApplication::setApplicationName(QStringLiteral("sismokaos-gui"));
  QCoreApplication::setApplicationVersion(QStringLiteral(SKG_VERSION));
  app.setWindowIcon(QIcon(QStringLiteral(":/app/sismokaos-gui.svg")));

  // Developer options: a settings file of one's own (so a trial run does not
  // touch the real settings) and a picture of every page, then exit.
  QCommandLineParser cli;
  cli.addHelpOption();
  cli.addVersionOption();
  cli.addOption({QStringLiteral("settings"),
                 QStringLiteral("Use this settings file (INI)."),
                 QStringLiteral("file")});
  cli.addOption({QStringLiteral("screenshots"),
                 QStringLiteral("Save a PNG of every step of every page here "
                                "(named by the step's id) and exit."),
                 QStringLiteral("dir")});
  cli.addOption({QStringLiteral("size"),
                 QStringLiteral("With --screenshots: the window's size, e.g. "
                                "1280x800."),
                 QStringLiteral("WxH")});
  cli.process(app);
  const std::unique_ptr<QSettings> settingsPtr =
      cli.isSet(QStringLiteral("settings"))
          ? std::make_unique<QSettings>(cli.value(QStringLiteral("settings")),
                                        QSettings::IniFormat)
          : std::make_unique<QSettings>();
  QSettings &settings = *settingsPtr;
  // Exact waveform scans are kept for all studies of this user. A trial run
  // with its own settings file keeps its own, beside that file.
  study::ScanCache::setSharedDir(
      cli.isSet(QStringLiteral("settings"))
          ? cli.value(QStringLiteral("settings")) +
                QStringLiteral(".scan-cache")
          : study::ScanCache::defaultDir());
  I18n i18n(&settings);
  i18n.applySaved();

  JobModel jobs;
  ToolRegistry tools(&settings);
  Theme theme(&settings);
  theme.apply();
  study::StudyStore studies(&settings);
  QString reopenError;
  studies.reopenLast(&reopenError);
  Navigator nav;
  WorkQueue queue;
  // The case every page works on; made before the pages, which follow it.
  auto *active = new study::ActiveCase(&studies);
  // The logic and state of the work, as services the pages call (and
  // skg-core serves to other front ends).
  api::Backend backend({&settings, &jobs, &studies, active});
  AppContext ctx{&jobs, &tools, &settings, &theme,
                 &studies, &nav, &queue, active, &backend};

  // The modules (app/appmodules.cpp; a new module is one more line there).
  ModuleRegistry modules;
  registerModules(modules, &i18n, &theme, manualUrl());

  MainWindow w(ctx, modules, &i18n);
  w.addSidebarWidget(new StudySwitcher(&backend, &w));
  // A new study ends on the Cases page, where its first step is.
  StudySwitcher::showPage = [&w](const QString &id) { w.showModule(id); };
  QObject::connect(&w, &MainWindow::newStudyRequested, &w,
                   [&] { StudySwitcher::newStudy(&w, &backend); });
  QObject::connect(&w, &MainWindow::openStudyRequested, &w,
                   [&] { StudySwitcher::openStudy(&w, &backend); });
  // A recent study from the File menu, or a study folder dropped on the
  // window.
  QObject::connect(&w, &MainWindow::openStudyPathRequested, &w,
                   [&](const QString &dir) {
                     if (StudySwitcher::openPath(&w, &backend, dir))
                       w.showModule(QStringLiteral("cases"));
                   });
  QObject::connect(&w, &MainWindow::studyInputsRequested, &w,
                   [&] { StudySwitcher::studyInputs(&w, &backend); });
  w.show();
  if (!reopenError.isEmpty() && !cli.isSet(QStringLiteral("screenshots")))
    QTimer::singleShot(0, &w, [&] { w.showNotice(reopenError); });
  if (cli.isSet(QStringLiteral("screenshots"))) {
    const QString dir = cli.value(QStringLiteral("screenshots"));
    const QSize size = [&] {
      const QStringList wh =
          cli.value(QStringLiteral("size")).split(QLatin1Char('x'));
      return wh.size() == 2 ? QSize(wh[0].toInt(), wh[1].toInt()) : QSize();
    }();
    if (size.isValid() && !size.isEmpty())
      w.resize(size);
    QTimer::singleShot(0, &w, [&] {
      QDir().mkpath(dir);
      // One picture per step of every page, named by the step's id
      // ("analysis.catalog.png", "runs.png", …); a page of one step is
      // that step.
      for (const QString &id : w.stepIds()) {
        w.showModule(id);
        // Long enough for what a page does when shown (Home counts the
        // study, the maps draw).
        QEventLoop settle;
        QTimer::singleShot(300, &settle, &QEventLoop::quit);
        settle.exec();
        w.grab().save(QDir(dir).filePath(id + QStringLiteral(".png")));
      }
      QCoreApplication::exit(0);
    });
  }
  return app.exec();
}
