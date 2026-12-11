#include "app/updatecheck.h"

#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QMessageBox>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QPushButton>
#include <QUrl>

#include "api/settingsservice.h"

namespace skg {

using api::SettingsService;

// The same as the settings service's (kept apart: statics of two files are
// made in no set order).
const QString UpdateCheck::kRepo =
    QStringLiteral("SismoKaos-Research/sismokaos-gui");
const QString UpdateCheck::kSettingOnStart =
    QStringLiteral("updates/checkOnStart");

UpdateCheck::UpdateCheck(QSettings *settings, QWidget *dialogParent,
                         QObject *parent)
    : QObject(parent), settings_(settings), parent_(dialogParent) {}

// What a version is and which release to offer are the settings service's
// (app.checkUpdate); this class asks and puts the answer to the user.
bool UpdateCheck::isPreRelease(const QString &version) {
  return SettingsService::isPreRelease(version);
}

bool UpdateCheck::isNewer(const QString &latest, const QString &current) {
  return SettingsService::isNewer(latest, current);
}

QString UpdateCheck::bestOffer(const QStringList &tags,
                               const QString &current) {
  return SettingsService::bestOffer(tags, current);
}

QString UpdateCheck::updaterPath() { return SettingsService::updaterPath(); }

namespace {
QString bare(QString s) {
  if (s.startsWith('v', Qt::CaseInsensitive))
    s.remove(0, 1);
  return s;
}
} // namespace

bool UpdateCheck::runUpdater(const QString &version) {
  const QString script = updaterPath();
  if (script.isEmpty())
    return false;
  const QString pid = QString::number(QCoreApplication::applicationPid());
  const QString want = bare(version);
#ifdef Q_OS_WIN
  QStringList args{QStringLiteral("-NoProfile"),
                   QStringLiteral("-ExecutionPolicy"),
                   QStringLiteral("Bypass"),
                   QStringLiteral("-File"),
                   script,
                   QStringLiteral("-WaitPid"),
                   pid,
                   QStringLiteral("-Relaunch")};
  if (!want.isEmpty())
    args << QStringLiteral("-Version") << want;
  return QProcess::startDetached(QStringLiteral("powershell"), args);
#else
  // Output goes to a log beside the script; the script restarts the app.
  QProcess p;
  p.setProgram(QStringLiteral("/bin/sh"));
  QStringList args{script, QStringLiteral("--wait-pid"), pid,
                   QStringLiteral("--relaunch")};
  if (!want.isEmpty())
    args << QStringLiteral("--version") << want;
  p.setArguments(args);
  p.setStandardOutputFile(QFileInfo(script).absolutePath() +
                          QStringLiteral("/update.log"));
  p.setStandardErrorFile(QFileInfo(script).absolutePath() +
                         QStringLiteral("/update.log"));
  return p.startDetached();
#endif
}

void UpdateCheck::check(bool quiet) {
  if (busy_)
    return;
  busy_ = true;
  const QString current = QCoreApplication::applicationVersion();
  QNetworkReply *reply = net_.get(SettingsService::updateRequest(current));
  connect(reply, &QNetworkReply::finished, this, [this, reply, quiet, current] {
    busy_ = false;
    reply->deleteLater();
    const api::AppUpdate u = SettingsService::readUpdate(
        reply->readAll(),
        reply->error() == QNetworkReply::NoError ? QString()
                                                 : reply->errorString(),
        current);
    if (!u.reached) {
      if (!quiet)
        QMessageBox::warning(parent_, tr("Check for updates"), u.message);
      return;
    }
    if (!u.newer) {
      if (!quiet)
        QMessageBox::information(parent_, tr("Check for updates"), u.message);
      return;
    }
    emit updateAvailable(u.latest, u.url);
    offer(u.latest, u.url, u.notes);
  });
}

bool UpdateCheck::startUpdate(const QString &version, QString *why) {
  const int jobs = runningJobs ? runningJobs() : 0;
  if (jobs > 0) {
    const bool stop =
        confirmStopJobs
            ? confirmStopJobs(jobs)
            : QMessageBox::question(
                  parent_, tr("Update"),
                  tr("%n job(s) are still running. Updating closes the "
                     "application, which stops them; what they have "
                     "finished is kept.",
                     nullptr, jobs),
                  QMessageBox::StandardButtons(QMessageBox::Yes |
                                               QMessageBox::No),
                  QMessageBox::No) == QMessageBox::Yes;
    if (!stop)
      return false; // "not now": nothing to explain
  }
  // The application must really be on its way out before the updater, which
  // replaces it, is started.
  if (closeForUpdate && !closeForUpdate()) {
    if (why)
      *why = tr("The application did not close, so the update was not "
                "started.");
    return false;
  }
  const bool started = launch ? launch(version) : runUpdater(version);
  if (!started) {
    if (why)
      *why = tr("The updater could not be started: %1").arg(updaterPath());
    return false;
  }
  if (quit)
    quit();
  else
    QCoreApplication::quit();
  return true;
}

void UpdateCheck::offer(const QString &version, const QString &url,
                        const QString &notes) {
  QMessageBox box(parent_);
  box.setIcon(QMessageBox::Information);
  box.setWindowTitle(tr("Update available"));
  box.setText(tr("sismokaos-gui %1 is available (this is %2).")
                  .arg(version, QCoreApplication::applicationVersion()));
  const QString updater = updaterPath();
  box.setInformativeText(
      updater.isEmpty() ? tr("No updater was found beside the application; the "
                             "release page has the downloads.")
                        : tr("Update now closes the application, replaces it "
                             "with the new version and starts it again. "
                             "Your settings and data are kept."));
  if (!notes.trimmed().isEmpty())
    box.setDetailedText(notes);
  QPushButton *update =
      updater.isEmpty()
          ? nullptr
          : box.addButton(tr("Update now"), QMessageBox::AcceptRole);
  QPushButton *page =
      box.addButton(tr("Open release page"), QMessageBox::ActionRole);
  box.addButton(tr("Later"), QMessageBox::RejectRole);
  box.exec();
  if (update && box.clickedButton() == update) {
    QString why;
    if (!startUpdate(version, &why) && !why.isEmpty())
      QMessageBox::warning(parent_, tr("Update"), why);
  } else if (box.clickedButton() == page)
    QDesktopServices::openUrl(QUrl(url));
}

} // namespace skg
