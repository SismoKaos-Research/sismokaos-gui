// skg-core: the application without its window. A front end in another
// process (a web UI in Electron, a script) starts it and speaks JSON-RPC 2.0
// with it over stdin and stdout, one message per line (api/rpc.h); events
// come as the notification "event". Logs go to stderr. It ends when stdin
// closes.
//
//   skg-core [--settings file.ini]   serve
//   skg-core --typescript            print the API's TypeScript declarations
//   skg-core --describe              print the API as JSON
//   skg-core --markdown              print the API reference (Markdown)
//   … --output file                  write any of these to a file instead
//
// It is a QGuiApplication on the offscreen platform (no display needed), so
// the libraries can draw their figures to files.
#include <QCommandLineParser>
#include <QFile>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QLocale>
#include <QSettings>
#include <QTemporaryDir>
#include <QThread>

#include <clocale>
#include <cstdio>
#include <iostream>
#include <memory>
#include <string>

#include "api/backend.h"
#include "api/dispatcher.h"
#include "api/language.h"
#include "api/rpc.h"
#include "study/scancache.h"

static void initResources() { Q_INIT_RESOURCE(data); }

namespace {

void writeLine(const QByteArray &line) {
  std::fwrite(line.constData(), 1, size_t(line.size()), stdout);
  std::fputc('\n', stdout);
  std::fflush(stdout);
}

// Reads stdin line by line in a thread of its own (a QSocketNotifier cannot
// watch stdin on Windows) and hands each line to `session` in its thread.
class StdinReader : public QThread {
public:
  explicit StdinReader(skg::api::RpcSession *session) : session_(session) {}

protected:
  void run() override {
    std::string line;
    while (std::getline(std::cin, line)) {
      const QByteArray bytes = QByteArray::fromStdString(line);
      QMetaObject::invokeMethod(
          session_, [s = session_, bytes] { s->receive(bytes); },
          Qt::QueuedConnection);
    }
    QMetaObject::invokeMethod(qApp, &QCoreApplication::quit,
                              Qt::QueuedConnection);
  }

private:
  skg::api::RpcSession *session_;
};

} // namespace

int main(int argc, char *argv[]) {
  if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
    qputenv("QT_QPA_PLATFORM", "offscreen");
  QGuiApplication app(argc, argv);
  QCoreApplication::setOrganizationName(QStringLiteral("sismokaos"));
  QCoreApplication::setApplicationName(QStringLiteral("sismokaos-gui"));
  QCoreApplication::setApplicationVersion(QStringLiteral(SKG_VERSION));
  // A decimal point, whatever the system is set to (as the window does).
  QLocale::setDefault(QLocale::c());
  std::setlocale(LC_NUMERIC, "C");
  initResources();

  QCommandLineParser cli;
  cli.setApplicationDescription(QStringLiteral(
      "The sismokaos-gui backend: JSON-RPC 2.0 over stdin and stdout."));
  cli.addHelpOption();
  cli.addVersionOption();
  cli.addOption({QStringLiteral("settings"),
                 QStringLiteral("Use this settings file (INI)."),
                 QStringLiteral("file")});
  cli.addOption({QStringLiteral("typescript"),
                 QStringLiteral("Print the API's TypeScript declarations and "
                                "exit.")});
  cli.addOption({QStringLiteral("describe"),
                 QStringLiteral("Print the API as JSON and exit.")});
  cli.addOption({QStringLiteral("markdown"),
                 QStringLiteral("Print the API reference in Markdown and "
                                "exit.")});
  cli.addOption({QStringLiteral("output"),
                 QStringLiteral("With --typescript, --describe or --markdown: "
                                "write to this file instead of stdout."),
                 QStringLiteral("file")});
  cli.process(app);

  const bool describeOnly = cli.isSet(QStringLiteral("typescript")) ||
                            cli.isSet(QStringLiteral("describe")) ||
                            cli.isSet(QStringLiteral("markdown"));
  // Describing the API reads no settings of the user's: a throwaway file.
  QTemporaryDir scratch;
  const bool ownSettings =
      cli.isSet(QStringLiteral("settings")) || describeOnly;
  const QString settingsFile =
      cli.isSet(QStringLiteral("settings"))
          ? cli.value(QStringLiteral("settings"))
          : scratch.filePath(QStringLiteral("settings.ini"));
  const std::unique_ptr<QSettings> settings =
      ownSettings
          ? std::make_unique<QSettings>(settingsFile, QSettings::IniFormat)
          : std::make_unique<QSettings>();
  skg::study::ScanCache::setSharedDir(
      ownSettings ? settingsFile + QStringLiteral(".scan-cache")
                  : skg::study::ScanCache::defaultDir());

  const std::unique_ptr<skg::api::Backend> backend =
      skg::api::Backend::standalone(settings.get());
  skg::api::Dispatcher &d = backend->dispatcher();

  if (describeOnly) {
    const QByteArray text =
        cli.isSet(QStringLiteral("typescript")) ? d.typescript().toUtf8()
        : cli.isSet(QStringLiteral("markdown"))
            ? d.markdown().toUtf8()
            : QJsonDocument(d.describe()).toJson(QJsonDocument::Indented);
    if (!cli.isSet(QStringLiteral("output"))) {
      writeLine(text);
      return 0;
    }
    QFile out(cli.value(QStringLiteral("output")));
    if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate) ||
        out.write(text) != text.size()) {
      std::fprintf(stderr, "skg-core: cannot write %s\n",
                   qPrintable(out.fileName()));
      return 1;
    }
    return 0;
  }

  // The language chosen in the settings (the window's, or this file's),
  // like the window; settings.setLanguage switches it.
  skg::api::Language::instance().applySaved(settings.get());

  skg::api::RpcSession session(&d);
  QObject::connect(&session, &skg::api::RpcSession::send, &app, &writeLine);
  StdinReader reader(&session);
  reader.start();
  const int rc = app.exec();
  // stdin is closed (that is how we got here) or the reader is blocked on
  // it with the application ending: do not wait for it.
  if (!reader.wait(100))
    reader.terminate();
  return rc;
}
