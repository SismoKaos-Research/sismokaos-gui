#include "core/keepawake.h"

#include <QCoreApplication>
#include <QProcess>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include "api/settingsservice.h"

namespace skg {

KeepAwake::KeepAwake(QObject *parent) : QObject(parent) {}

KeepAwake::~KeepAwake() { setActive(false); }

// Which way this system has is the settings service's to say
// (settings.get tells another front end too).
QString KeepAwake::mechanism() {
  return api::SettingsService::keepAwakeMechanism();
}

void KeepAwake::setActive(bool on) {
  if (on == on_)
    return;
  on_ = on;
#if defined(Q_OS_WIN)
  // Must be the same thread each time; this object lives on the GUI thread.
  SetThreadExecutionState(on ? (ES_CONTINUOUS | ES_SYSTEM_REQUIRED)
                             : ES_CONTINUOUS);
#elif defined(Q_OS_UNIX)
  if (!on) {
    if (helper_) {
      helper_->closeWriteChannel(); // systemd-inhibit's `cat` ends on this
      helper_->terminate();         // caffeinate ends on this
      if (!helper_->waitForFinished(1000))
        helper_->kill();
      helper_->deleteLater();
      helper_ = nullptr;
    }
    return;
  }
  const QString program = api::SettingsService::keepAwakeHelper();
  if (program.isEmpty())
    return;
  helper_ = new QProcess(this);
  helper_->setStandardOutputFile(QProcess::nullDevice());
  helper_->setStandardErrorFile(QProcess::nullDevice());
#if defined(Q_OS_MACOS)
  // -i: no idle sleep; -w: only for as long as this process exists.
  helper_->start(program,
                 {QStringLiteral("-i"), QStringLiteral("-w"),
                  QString::number(QCoreApplication::applicationPid())});
#else
  helper_->start(program, {QStringLiteral("--what=idle:sleep"),
                           QStringLiteral("--who=sismokaos-gui"),
                           QStringLiteral("--why=Jobs are running"),
                           QStringLiteral("--mode=block"),
                           QStringLiteral("cat")});
#endif
#endif
}

} // namespace skg
