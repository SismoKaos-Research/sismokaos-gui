#include "api/settingsservice.h"

#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QLocale>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QSettings>
#include <QStandardPaths>
#include <QSysInfo>
#include <QUrl>
#include <QVersionNumber>

#include <exception>

#include "api/backend.h"
#include "api/dispatcher.h"
#include "api/language.h"
#include "cbi/zones.h"
#include "core/appsettings.h"
#include "core/defaults.h"
#include "jobs/job.h"
#include "jobs/jobmodel.h"
#include "study/scancache.h"
#include "study/store.h"
#include "study/waveindex.h"
#include "tools/toolregistry.h"

#ifndef SKG_BUILD_TYPE
#define SKG_BUILD_TYPE "unknown"
#endif

namespace skg::api {

namespace {

QString s(const char *text) { return QString::fromLatin1(text); }

// The window's names for the look (core/theme.cpp), in its setting.
const QString kLookSetting = QStringLiteral("ui/theme");

// For the texts the window showed before they came from here: under the
// same context, so they keep their translations.
struct UpdateCheckText {
  Q_DECLARE_TR_FUNCTIONS(skg::UpdateCheck)
};

QString sourceKey(ToolStatus::Source src) {
  switch (src) {
  case ToolStatus::Source::None:
    break;
  case ToolStatus::Source::Explicit:
    return s("explicit");
  case ToolStatus::Source::Bundled:
    return s("bundled");
  case ToolStatus::Source::Path:
    return s("path");
  case ToolStatus::Source::Venv:
    return s("venv");
  case ToolStatus::Source::Uv:
    return s("uv");
  }
  return s("none");
}

QString bare(QString v) {
  if (v.startsWith('v', Qt::CaseInsensitive))
    v.remove(0, 1);
  return v;
}

// "beta.2" against "rc.1": part by part, numbers as numbers.
int compareSuffix(const QString &a, const QString &b) {
  const QStringList pa = a.split(QLatin1Char('.'));
  const QStringList pb = b.split(QLatin1Char('.'));
  for (qsizetype i = 0; i < qMax(pa.size(), pb.size()); ++i) {
    if (i >= pa.size())
      return -1;
    if (i >= pb.size())
      return 1;
    bool na = false, nb = false;
    const int ia = pa[i].toInt(&na), ib = pb[i].toInt(&nb);
    if (na && nb) {
      if (ia != ib)
        return ia < ib ? -1 : 1;
    } else if (const int c = pa[i].compare(pb[i], Qt::CaseInsensitive)) {
      return c < 0 ? -1 : 1;
    }
  }
  return 0;
}

QString dataFileState(const QString &name) {
  try {
    cbi::dataFile(name);
    return s("found");
  } catch (const std::exception &) {
    return s("MISSING");
  }
}

// The run records under a study folder: <case>/<station>/<tool>/<recipe>/.
int countRuns(const QString &dir, int *failed, int *unfinished) {
  int n = 0;
  QDirIterator it(dir, QDir::Dirs | QDir::NoDotAndDotDot,
                  QDirIterator::Subdirectories);
  int seen = 0;
  while (it.hasNext() && ++seen < 20000) {
    const QString d = it.next();
    const int depth = QDir(dir).relativeFilePath(d).count(QLatin1Char('/')) + 1;
    if (depth != 4)
      continue;
    const QString name = QFileInfo(d).fileName();
    if (name.endsWith(QLatin1String(".failed")))
      ++*failed;
    else if (name.endsWith(QLatin1String(".tmp")))
      ++*unfinished;
    else if (QFileInfo::exists(QDir(d).filePath(s("run.json"))))
      ++n;
  }
  return n;
}

} // namespace

const QString SettingsService::kRepo = s("SismoKaos-Research/sismokaos-gui");
const QString SettingsService::kCheckOnStartSetting = s("updates/checkOnStart");

QJsonObject SettingsScanCache::toJson() const {
  return {{s("kept"), kept},
          {s("dir"), dir},
          {s("files"), double(files)},
          {s("bytes"), double(bytes)}};
}

QJsonObject AppUpdate::toJson() const {
  return {{s("current"), current}, {s("reached"), reached},
          {s("error"), error},     {s("anyRelease"), anyRelease},
          {s("newer"), newer},     {s("latest"), latest},
          {s("url"), url},         {s("notes"), notes},
          {s("updater"), updater}, {s("message"), message}};
}

SettingsService::SettingsService(Backend &backend)
    : Service(backend),
      tools_(std::make_unique<ToolRegistry>(backend.qsettings())) {
  fetch =
      [this](const QNetworkRequest &request,
             std::function<void(const QByteArray &, const QString &)> done) {
        if (!net_)
          net_ = new QNetworkAccessManager(this);
        QNetworkReply *reply = net_->get(request);
        connect(reply, &QNetworkReply::finished, this, [reply, done] {
          reply->deleteLater();
          done(reply->readAll(), reply->error() == QNetworkReply::NoError
                                     ? QString()
                                     : reply->errorString());
        });
      };
  // Every switch of the process's language, whoever asked for it.
  connect(&Language::instance(), &Language::changed, this,
          [this](const QString &code) {
            emit languageChanged(code);
            emitEvent(s("settings.languageChanged"), {{s("code"), code}});
          });
  connect(tools_.get(), &ToolRegistry::changed, this,
          [this](const QString &id) {
            emit toolChanged(id);
            emitEvent(s("settings.toolChanged"), {{s("tool"), tool(id)}});
          });
}

SettingsService::~SettingsService() = default;

void SettingsService::install(Dispatcher &d) {
  d.addType({s("SettingsLook"), s("\"system\" | \"light\" | \"dark\""),
             s("Light or dark colours, or whichever the system is set to.")});
  d.addType({s("SettingsLanguage"), s("{ code: string; name: string }"),
             s("A language the application has, with its name in itself.")});
  d.addType({s("SettingsInterface"),
             s("{ language: string; languages: SettingsLanguage[]; look: "
               "SettingsLook }"),
             {}});
  d.addType({s("SettingsRuns"),
             s("{ atOnce: number; defaultAtOnce: number; min: number; max: "
               "number }"),
             s("How many cells of the Runs page run at the same time.")});
  d.addType({s("SettingsJobs"),
             s("{ notify: boolean; notifyAfter: number; keepAwake: boolean; "
               "keepAwakeMechanism: string; maxNotifyAfter: number }"),
             s("Being told when long jobs end (after at least notifyAfter "
               "seconds), and keeping the computer awake while they run "
               "(keepAwakeMechanism empty: this system cannot).")});
  d.addType({s("SettingsScanCache"),
             s("{ kept: boolean; dir: string; files: number; bytes: number }"),
             s("The exact coverage of the waveform files scanned, kept for "
               "every study of this user (none kept in this session when "
               "kept is false).")});
  d.addType({s("SettingsScan"),
             s("{ workers: number; automaticWorkers: number; maxWorkers: "
               "number; cache: SettingsScanCache }"),
             s("How many waveform files the exact scan reads at once (0: "
               "automatic, which is automaticWorkers).")});
  d.addType({s("SettingsUpdates"), s("{ checkOnStart: boolean }"),
             s("Whether the window looks for a newer release when it "
               "starts.")});
  d.addType({s("SettingsMap"), s("{ mtaFaultsFile: string }"),
             s("The map's fault layer: the user's own copy of the MTA Active "
               "Fault Map as GeoJSON, drawn instead of the shipped EFSM20 "
               "faults (empty: none; the file is read, never copied).")});
  d.addType({s("Settings"),
             s("{ interface: SettingsInterface; runs: SettingsRuns; jobs: "
               "SettingsJobs; scan: SettingsScan; updates: SettingsUpdates; "
               "map: SettingsMap }"),
             s("The application's settings, by group.")});
  d.addType({s("SettingsPatch"),
             s("{ interface?: { look?: SettingsLook }; runs?: { atOnce?: "
               "number }; jobs?: { notify?: boolean; notifyAfter?: number; "
               "keepAwake?: boolean }; scan?: { workers?: number }; "
               "updates?: { checkOnStart?: boolean }; map?: { "
               "mtaFaultsFile?: string } }"),
             s("What settings.set changes; what is left out stays.")});
  d.addType({s("SettingsToolSource"),
             s("\"none\" | \"explicit\" | \"bundled\" | \"path\" | \"venv\" "
               "| \"uv\""),
             s("Where a tool was found: nowhere, the configured path, "
               "shipped with the application, on the PATH, in the project's "
               ".venv, run through uv.")});
  d.addType({s("SettingsTool"),
             s("{ id: string; displayName: string; homepage: string; "
               "executable: string; projectDir: string; found: boolean; "
               "source: SettingsToolSource; sourceText: string; program: "
               "string; prefixArgs: string[]; version: string }"),
             s("An external tool: where it is configured (executable, "
               "projectDir; empty when not), where it was found and how it "
               "is run (program with prefixArgs), and the version it last "
               "gave.")});
  d.addType({s("AppInfo"),
             s("{ name: string; version: string; qt: string; repo: string; "
               "manualUrl: string; reportUrl: string; updater: string }"),
             s("The application: its version, the Qt it runs on, where the "
               "manual and the problem report form are, and the updater "
               "beside the installation (empty when none).")});
  d.addType({s("AppUpdate"),
             s("{ current: string; reached: boolean; error: string; "
               "anyRelease: boolean; newer: boolean; latest: string; url: "
               "string; notes: string; updater: string; message: string }"),
             s("A look for a newer release: whether GitHub answered (else "
               "error), whether any release is out, and the newest one this "
               "build is offered (latest, its page and notes) when newer.")});

  d.addEvent({s("settings.changed"), s("A setting changed."),
              s("{ settings: Settings }")});
  d.addEvent({s("settings.languageChanged"),
              s("The application speaks another language now."),
              s("{ code: string }")});
  d.addEvent({s("settings.toolChanged"),
              s("A tool's configured place, or the version it gave, changed."),
              s("{ tool: SettingsTool }")});

  d.add({s("settings.get"), s("The application's settings."), s("{}"),
         s("Settings")},
        [this](const QJsonObject &) { return Result(toJson()); });
  d.add({s("settings.set"),
         s("Changes the settings given; a value out of its range changes "
           "nothing (params.invalid, details.param naming it, as "
           "\"runs.atOnce\")."),
         s("SettingsPatch"), s("Settings")},
        [this](const QJsonObject &params) -> Result {
          SettingsPatch patch;
          Params p(params);
          const QJsonObject iface = p.object("interface", {});
          const QJsonObject runs = p.object("runs", {});
          const QJsonObject jobs = p.object("jobs", {});
          const QJsonObject scan = p.object("scan", {});
          const QJsonObject updates = p.object("updates", {});
          const QJsonObject map = p.object("map", {});
          if (!p.ok())
            return p.error();
          // The groups' own fields, each named by its path when wrong.
          struct Group {
            const char *name;
            const QJsonObject &o;
          };
          Error wrong;
          const auto read = [&wrong](const Group &g, const char *key,
                                     QJsonValue::Type type, auto set) {
            const QJsonValue v = g.o.value(QLatin1String(key));
            if (v.isUndefined() || v.isNull() || !wrong.code.isEmpty())
              return;
            const QString path =
                QLatin1String(g.name) + QLatin1Char('.') + QLatin1String(key);
            if (v.type() != type) {
              wrong = Error{errors::kInvalidParams,
                            tr("%1: wrong kind of value.").arg(path),
                            QJsonObject{{s("param"), path}}};
              return;
            }
            set(v);
          };
          read({"interface", iface}, "look", QJsonValue::String,
               [&](const QJsonValue &v) { patch.look = v.toString(); });
          read({"runs", runs}, "atOnce", QJsonValue::Double,
               [&](const QJsonValue &v) { patch.runsAtOnce = v.toInt(); });
          read({"jobs", jobs}, "notify", QJsonValue::Bool,
               [&](const QJsonValue &v) { patch.notify = v.toBool(); });
          read({"jobs", jobs}, "notifyAfter", QJsonValue::Double,
               [&](const QJsonValue &v) { patch.notifyAfter = v.toInt(); });
          read({"jobs", jobs}, "keepAwake", QJsonValue::Bool,
               [&](const QJsonValue &v) { patch.keepAwake = v.toBool(); });
          read({"scan", scan}, "workers", QJsonValue::Double,
               [&](const QJsonValue &v) { patch.scanWorkers = v.toInt(); });
          read({"updates", updates}, "checkOnStart", QJsonValue::Bool,
               [&](const QJsonValue &v) {
                 patch.checkUpdatesOnStart = v.toBool();
               });
          read({"map", map}, "mtaFaultsFile", QJsonValue::String,
               [&](const QJsonValue &v) {
                 patch.mtaFaultsFile = v.toString();
               });
          if (!wrong.code.isEmpty())
            return wrong;
          Error e;
          if (!set(patch, &e))
            return e;
          return toJson();
        });
  d.add({s("settings.setLanguage"),
         s("Switches the application to a language it has "
           "(settings.unknownLanguage otherwise) and remembers it."),
         s("{ code: string }"), s("Settings")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString code = p.string("code");
          if (!p.ok())
            return p.error();
          Error e;
          if (!setLanguage(code, &e))
            return e;
          return toJson();
        });
  d.add({s("settings.clearScanCache"),
         s("Forgets the waveform scan results kept for every study (the "
           "studies' own indexes and the data stay); complete is false when "
           "some of it could not be removed."),
         s("{}"), s("{ complete: boolean; cache: SettingsScanCache }")},
        [this](const QJsonObject &) -> Result {
          const bool complete = clearScanCache();
          return QJsonObject{{s("complete"), complete},
                             {s("cache"), scanCache().toJson()}};
        });
  d.add({s("settings.tools"),
         s("The external tools, where they are configured and found."), s("{}"),
         s("SettingsTool[]")},
        [this](const QJsonObject &) { return Result(toolList()); });
  d.add({s("settings.setTool"),
         s("Sets where a tool is: its executable, or the project folder whose "
           ".venv (or uv) runs it; an empty string clears it."),
         s("{ id: string; executable?: string; projectDir?: string }"),
         s("SettingsTool")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString id = p.string("id");
          std::optional<QString> executable, projectDir;
          if (p.has("executable"))
            executable = p.string("executable");
          if (p.has("projectDir"))
            projectDir = p.string("projectDir");
          if (!p.ok())
            return p.error();
          Error e;
          if (!setTool(id, executable, projectDir, &e))
            return e;
          return tool(id);
        });
  d.add({s("settings.probeTool"),
         s("Runs a tool once to ask its version (at most 8 s, during which "
           "nothing else is answered); settings.toolNotFound when it is "
           "nowhere."),
         s("{ id: string }"), s("SettingsTool")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString id = p.string("id");
          if (!p.ok())
            return p.error();
          Error e;
          if (!probeTool(id, &e))
            return e;
          return tool(id);
        });

  d.add({s("app.info"), s("The application's version and its addresses."),
         s("{}"), s("AppInfo")},
        [this](const QJsonObject &) { return Result(info()); });
  d.add({s("app.diagnostics"),
         s("The text for a problem report: the version, the system, the "
           "size of the open study and the jobs, with nothing personal in "
           "it (the home folder as ~, no addresses, of the study only its "
           "folder's name)."),
         s("{}"), s("{ text: string }")},
        [this](const QJsonObject &) {
          return Result(QJsonObject{{s("text"), diagnostics()}});
        });
  d.addAsync({s("app.checkUpdate"),
              s("Asks GitHub for the newest release this build should be "
                "offered."),
              s("{}"), s("AppUpdate")},
             [this](const QJsonObject &, Dispatcher::Done done) {
               checkUpdate(
                   [done](const AppUpdate &u) { done(Result(u.toJson())); });
             });
}

// ------------------------------------------------------------- the settings

const QStringList &SettingsService::looks() {
  static const QStringList names{s("system"), s("light"), s("dark")};
  return names;
}

QString SettingsService::language() const {
  return Language::instance().current();
}

QString SettingsService::look() const {
  const QString v = backend().qsettings()->value(kLookSetting).toString();
  return looks().contains(v) ? v : s("system");
}

int SettingsService::runsAtOnce() const {
  return backend()
      .qsettings()
      ->value(QLatin1String(defaults::kRunsAtOnceSetting),
              defaults::kRunsAtOnce)
      .toInt();
}

bool SettingsService::notify() const {
  return backend()
      .qsettings()
      ->value(QLatin1String(appsettings::kNotifyKey),
              appsettings::kNotifyDefault)
      .toBool();
}

int SettingsService::notifyAfter() const {
  return backend()
      .qsettings()
      ->value(QLatin1String(appsettings::kNotifyAfterKey),
              appsettings::kNotifyAfterDefault)
      .toInt();
}

bool SettingsService::keepAwake() const {
  return backend()
      .qsettings()
      ->value(QLatin1String(appsettings::kKeepAwakeKey),
              appsettings::kKeepAwakeDefault)
      .toBool();
}

int SettingsService::scanWorkers() const {
  return backend()
      .qsettings()
      ->value(QLatin1String(study::kScanWorkersSetting), 0)
      .toInt();
}

bool SettingsService::checkUpdatesOnStart() const {
  return backend().qsettings()->value(kCheckOnStartSetting, true).toBool();
}

QString SettingsService::mtaFaultsFile() const {
  return backend()
      .qsettings()
      ->value(QLatin1String(appsettings::kMtaFaultsFileKey))
      .toString();
}

QJsonObject SettingsService::toJson() const {
  QJsonArray languages;
  for (const QString &code : Language::available())
    languages.append(QJsonObject{
        {s("code"), code}, {s("name"), QLocale(code).nativeLanguageName()}});
  return {
      {s("interface"), QJsonObject{{s("language"), language()},
                                   {s("languages"), languages},
                                   {s("look"), look()}}},
      {s("runs"), QJsonObject{{s("atOnce"), runsAtOnce()},
                              {s("defaultAtOnce"), defaults::kRunsAtOnce},
                              {s("min"), kAtOnceMin},
                              {s("max"), kAtOnceMax}}},
      {s("jobs"), QJsonObject{{s("notify"), notify()},
                              {s("notifyAfter"), notifyAfter()},
                              {s("keepAwake"), keepAwake()},
                              {s("keepAwakeMechanism"), keepAwakeMechanism()},
                              {s("maxNotifyAfter"), kNotifyAfterMax}}},
      {s("scan"),
       QJsonObject{{s("workers"), scanWorkers()},
                   {s("automaticWorkers"), study::defaultScanWorkers()},
                   {s("maxWorkers"), kScanWorkersMax},
                   {s("cache"), scanCache().toJson()}}},
      {s("updates"), QJsonObject{{s("checkOnStart"), checkUpdatesOnStart()}}},
      {s("map"), QJsonObject{{s("mtaFaultsFile"), mtaFaultsFile()}}}};
}

bool SettingsService::set(const SettingsPatch &patch, Error *error) {
  const auto refuse = [error](const char *param, const QString &why) {
    if (error)
      *error = Error{errors::kInvalidParams, why,
                     QJsonObject{{s("param"), s(param)}}};
    return false;
  };
  if (patch.look && !looks().contains(*patch.look))
    return refuse("interface.look",
                  tr("The look is one of %1.").arg(looks().join(s(", "))));
  if (patch.runsAtOnce &&
      (*patch.runsAtOnce < kAtOnceMin || *patch.runsAtOnce > kAtOnceMax))
    return refuse("runs.atOnce", tr("Runs at the same time: from %1 to %2.")
                                     .arg(kAtOnceMin)
                                     .arg(kAtOnceMax));
  if (patch.notifyAfter &&
      (*patch.notifyAfter < 0 || *patch.notifyAfter > kNotifyAfterMax))
    return refuse("jobs.notifyAfter",
                  tr("Announcing jobs after: from 0 to %1 seconds.")
                      .arg(kNotifyAfterMax));
  if (patch.scanWorkers &&
      (*patch.scanWorkers < 0 || *patch.scanWorkers > kScanWorkersMax))
    return refuse("scan.workers",
                  tr("Files read at once: from 0 (automatic) to %1.")
                      .arg(kScanWorkersMax));

  QSettings *st = backend().qsettings();
  bool any = false, lookMoved = false;
  const auto put = [&](const QString &key, const QVariant &value) {
    st->setValue(key, value);
    any = true;
  };
  if (patch.look) {
    lookMoved = *patch.look != look();
    put(kLookSetting, *patch.look);
  }
  if (patch.runsAtOnce)
    put(QLatin1String(defaults::kRunsAtOnceSetting), *patch.runsAtOnce);
  if (patch.notify)
    put(QLatin1String(appsettings::kNotifyKey), *patch.notify);
  if (patch.notifyAfter)
    put(QLatin1String(appsettings::kNotifyAfterKey), *patch.notifyAfter);
  if (patch.keepAwake)
    put(QLatin1String(appsettings::kKeepAwakeKey), *patch.keepAwake);
  if (patch.scanWorkers)
    put(QLatin1String(study::kScanWorkersSetting), *patch.scanWorkers);
  if (patch.checkUpdatesOnStart)
    put(kCheckOnStartSetting, *patch.checkUpdatesOnStart);
  if (patch.mtaFaultsFile)
    put(QLatin1String(appsettings::kMtaFaultsFileKey),
        patch.mtaFaultsFile->trimmed());
  if (lookMoved)
    emit lookChanged(*patch.look);
  if (any)
    announce();
  return true;
}

void SettingsService::announce() {
  emit changed();
  emitEvent(s("settings.changed"), {{s("settings"), toJson()}});
}

bool SettingsService::setLanguage(const QString &code, Error *error) {
  if (!Language::available().contains(code)) {
    if (error)
      *error = Error{s("settings.unknownLanguage"),
                     tr("The application has no language \"%1\"; it has %2.")
                         .arg(code, Language::available().join(s(", "))),
                     QJsonObject{{s("code"), code}}};
    return false;
  }
  Language::instance().set(code, backend().qsettings());
  return true;
}

QString SettingsService::keepAwakeHelper() {
#if defined(Q_OS_MACOS)
  return QStandardPaths::findExecutable(s("caffeinate"));
#elif defined(Q_OS_UNIX)
  // The helper runs `cat`, which ends when its input closes.
  if (QStandardPaths::findExecutable(s("cat")).isEmpty())
    return {};
  return QStandardPaths::findExecutable(s("systemd-inhibit"));
#else
  return {};
#endif
}

QString SettingsService::keepAwakeMechanism() {
#if defined(Q_OS_WIN)
  return s("SetThreadExecutionState");
#elif defined(Q_OS_MACOS)
  return keepAwakeHelper().isEmpty() ? QString() : s("caffeinate");
#elif defined(Q_OS_UNIX)
  return keepAwakeHelper().isEmpty() ? QString() : s("systemd-inhibit");
#else
  return {};
#endif
}

SettingsScanCache SettingsService::scanCache() const {
  SettingsScanCache out;
  out.dir = study::ScanCache::sharedDir();
  out.kept = !out.dir.isEmpty();
  if (out.kept) {
    const study::ScanCache::Usage u = study::ScanCache(out.dir).usage();
    out.files = u.files;
    out.bytes = u.bytes;
  }
  return out;
}

bool SettingsService::clearScanCache() {
  const QString dir = study::ScanCache::sharedDir();
  if (dir.isEmpty())
    return true;
  const bool complete = study::ScanCache(dir).clear();
  announce();
  return complete;
}

// ---------------------------------------------------------------- the tools

bool SettingsService::toolExists(const QString &id, Error *error) const {
  if (tools_->desc(id))
    return true;
  if (error)
    *error = Error{errors::kNotFound,
                   tr("There is no tool %1; there are %2.")
                       .arg(id, tools_->ids().join(s(", "))),
                   QJsonObject{{s("id"), id}}};
  return false;
}

QJsonObject SettingsService::tool(const QString &id) const {
  const ToolDesc *desc = tools_->desc(id);
  const ToolStatus st = tools_->status(id);
  return {{s("id"), id},
          {s("displayName"), desc ? desc->displayName : QString()},
          {s("homepage"), desc ? desc->homepage : QString()},
          {s("executable"), tools_->executable(id)},
          {s("projectDir"), tools_->projectDir(id)},
          {s("found"), st.found()},
          {s("source"), sourceKey(st.source)},
          {s("sourceText"), sourceName(st.source)},
          {s("program"), st.program},
          {s("prefixArgs"), jsonStrings(st.prefixArgs)},
          {s("version"), st.version}};
}

QJsonArray SettingsService::toolList() const {
  QJsonArray out;
  for (const ToolDesc &desc : tools_->tools())
    out.append(tool(desc.id));
  return out;
}

bool SettingsService::setTool(const QString &id,
                              const std::optional<QString> &executable,
                              const std::optional<QString> &projectDir,
                              Error *error) {
  if (!toolExists(id, error))
    return false;
  if (executable)
    tools_->setExecutable(id, executable->trimmed());
  if (projectDir)
    tools_->setProjectDir(id, projectDir->trimmed());
  return true;
}

bool SettingsService::probeTool(const QString &id, Error *error) {
  if (!toolExists(id, error))
    return false;
  if (!tools_->status(id).found()) {
    if (error)
      *error = Error{s("settings.toolNotFound"),
                     tr("%1 was not found, so it cannot be asked for its "
                        "version.")
                         .arg(id),
                     QJsonObject{{s("id"), id}}};
    return false;
  }
  tools_->probeVersion(id);
  return true;
}

// ---------------------------------------------------------- the application

QString SettingsService::manualUrl() {
  return s("https://github.com/%1/blob/v%2/README.md"
           "#first-study-in-ten-minutes")
      .arg(kRepo, QCoreApplication::applicationVersion());
}

QString SettingsService::reportUrl() {
  return s("https://github.com/%1/issues/new?template=beta-report.md")
      .arg(kRepo);
}

QJsonObject SettingsService::info() const {
  return {{s("name"), QCoreApplication::applicationName()},
          {s("version"), QCoreApplication::applicationVersion()},
          {s("qt"), QLatin1String(qVersion())},
          {s("repo"), kRepo},
          {s("manualUrl"), manualUrl()},
          {s("reportUrl"), reportUrl()},
          {s("updater"), updaterPath()}};
}

QString SettingsService::scrubbed(QString text, QString home, QString user) {
  if (home.isEmpty())
    home = QDir::homePath();
  if (user.isEmpty())
    user = QFileInfo(home).fileName();
  // The home folder, in either spelling of the separators.
  if (home.size() > 1) {
    text.replace(QDir::toNativeSeparators(home), s("~"), Qt::CaseInsensitive);
    text.replace(QDir::fromNativeSeparators(home), s("~"), Qt::CaseInsensitive);
  }
  static const QRegularExpression mail(
      s("[A-Za-z0-9._%+-]+@[A-Za-z0-9.-]+\\.[A-Za-z]{2,}"));
  text.replace(mail, s("<address>"));
  // The login name as a part of some other path (/media/<user>/disk).
  if (user.size() > 2) {
    const QRegularExpression part(
        s("(?<=[/\\\\])%1(?=[/\\\\]|$)").arg(QRegularExpression::escape(user)),
        QRegularExpression::CaseInsensitiveOption |
            QRegularExpression::MultilineOption);
    text.replace(part, s("<user>"));
  }
  return text;
}

QString SettingsService::diagnostics() const {
  return diagnosticsText(backend().jobModel(), backend().store(), language(),
                         look());
}

QString SettingsService::diagnosticsText(const JobModel *jobs,
                                         const study::StudyStore *study,
                                         const QString &language,
                                         const QString &look) {
  QStringList out;
  out << s("sismokaos-gui %1 (%2 build)")
             .arg(QCoreApplication::applicationVersion(),
                  s(SKG_BUILD_TYPE).isEmpty() ? s("unknown")
                                              : s(SKG_BUILD_TYPE));
  out << s("System: %1, %2, kernel %3")
             .arg(QSysInfo::prettyProductName(),
                  QSysInfo::currentCpuArchitecture(),
                  QSysInfo::kernelVersion());
  out << s("Qt %1, platform %2")
             .arg(QLatin1String(qVersion()), QGuiApplication::platformName());
  out << s("Language: %1 (Qt's own translation: %2), theme: %3")
             .arg(language,
                  language == QLatin1String("en") ? s("not needed")
                  : QFileInfo::exists(Language::qtTranslationResource(language))
                      ? s("embedded")
                      : s("not embedded"),
                  look);
  out << s("Data files: eafz.geojson %1, faults_tr.geojson %2")
             .arg(dataFileState(s("eafz.geojson")),
                  dataFileState(s("faults_tr.geojson")));
  const QString awake = keepAwakeMechanism();
  out << s("Keep awake: %1").arg(awake.isEmpty() ? s("not available") : awake);

  if (study && study->isOpen()) {
    const study::Study &st = study->study();
    int stations = 0;
    for (const study::Case &c : st.cases)
      stations += int(c.stations.size());
    int failed = 0, unfinished = 0;
    const int runs = countRuns(st.dir, &failed, &unfinished);
    out << s("Study: \"%1\" (folder %2): %3 case(s), %4 station "
             "row(s), %5 recipe(s), %6 waveform folder(s)")
               .arg(st.name, QFileInfo(st.dir).fileName())
               .arg(st.cases.size())
               .arg(stations)
               .arg(st.recipes.size())
               .arg(st.waveRoots.size());
    out << s("Runs on disk: %1 finished, %2 failed, %3 "
             "unfinished; catalog: %4; lock held: %5")
               .arg(runs)
               .arg(failed)
               .arg(unfinished)
               .arg(st.catalog.isEmpty() ? s("built-in list") : s("own file"),
                    study->holdsLock() ? s("yes") : s("no"));
  } else {
    out << s("Study: none open");
  }

  if (jobs) {
    int running = 0, done = 0, failed = 0, cancelled = 0;
    QStringList failures;
    for (int i = 0; i < jobs->rowCount(); ++i) {
      const Job *j = jobs->jobAt(i);
      switch (j->state()) {
      case Job::State::Running:
      case Job::State::Queued:
        ++running;
        break;
      case Job::State::Done:
        ++done;
        break;
      case Job::State::Cancelled:
        ++cancelled;
        break;
      case Job::State::Failed: {
        ++failed;
        // What it said last, before the "= exit" trailer.
        QString why;
        const QStringList &log = j->log();
        for (qsizetype k = log.size() - 1; k >= 0 && why.isEmpty(); --k)
          if (!log[k].startsWith(QLatin1String("= exit")) &&
              !log[k].trimmed().isEmpty())
            why = log[k].trimmed();
        failures << s("  - %1 [%2], after %3: %4")
                        .arg(j->name(), j->tool(),
                             JobModel::elapsedText(j->elapsedMs()),
                             why.left(300));
        break;
      }
      }
    }
    out << s("Jobs this session: %1 running, %2 finished, %3 "
             "failed, %4 stopped")
               .arg(running)
               .arg(done)
               .arg(failed)
               .arg(cancelled);
    if (!failures.isEmpty()) {
      out << s("Failures (the last five):");
      out << failures.mid(qMax(qsizetype(0), failures.size() - 5));
    }
  }
  QString text = out.join(QLatin1Char('\n'));
  // Of the study, its folder's name only: a log line may hold its place.
  if (study && study->isOpen()) {
    const QString dir = study->study().dir;
    text.replace(QDir::toNativeSeparators(dir), s("<study>"));
    text.replace(dir, s("<study>"));
  }
  return scrubbed(text);
}

// ----------------------------------------------------------------- releases

bool SettingsService::isPreRelease(const QString &version) {
  return version.contains(QLatin1Char('-'));
}

bool SettingsService::isNewer(const QString &latest, const QString &current) {
  const QString l = bare(latest), c = bare(current);
  const QVersionNumber a = QVersionNumber::fromString(l);
  const QVersionNumber b = QVersionNumber::fromString(c);
  if (a.isNull() || b.isNull())
    return false;
  const int order = QVersionNumber::compare(a, b);
  if (order != 0)
    return order > 0;
  // The same number: a pre-release (0.4.0-beta.1) is older than the release
  // it leads to, and than a later pre-release of it.
  const bool lp = isPreRelease(l), cp = isPreRelease(c);
  if (!cp)
    return false;
  if (!lp)
    return true;
  return compareSuffix(l.section(QLatin1Char('-'), 1),
                       c.section(QLatin1Char('-'), 1)) > 0;
}

QString SettingsService::bestOffer(const QStringList &tags,
                                   const QString &current) {
  const bool pre = isPreRelease(current);
  QString best;
  for (const QString &tag : tags) {
    if (!pre && isPreRelease(tag))
      continue;
    if (!isNewer(tag, current))
      continue;
    if (best.isEmpty() || isNewer(tag, best))
      best = tag;
  }
  return best;
}

QString SettingsService::updaterPath() {
  QStringList candidates;
#ifdef Q_OS_WIN
  candidates << QCoreApplication::applicationDirPath() + s("/update.ps1");
#elif defined(Q_OS_MACOS)
  // <dir>/sismokaos-gui.app/Contents/MacOS/sismokaos-gui -> <dir>/update
  candidates << QDir(QCoreApplication::applicationDirPath())
                    .filePath(s("../../../update"));
  candidates << QDir::homePath() + s("/Applications/update");
#else
  const QString appImage = qEnvironmentVariable("APPIMAGE");
  if (!appImage.isEmpty())
    candidates << QFileInfo(appImage).absolutePath() + s("/update");
  candidates << QCoreApplication::applicationDirPath() + s("/update");
  candidates << QDir::homePath() + s("/.local/opt/sismokaos-gui/update");
#endif
  for (const QString &c : candidates)
    if (QFileInfo(c).isFile())
      return QDir::cleanPath(c);
  return {};
}

QNetworkRequest SettingsService::updateRequest(const QString &current) {
  QNetworkRequest req(
      QUrl(s("https://api.github.com/repos/%1/releases%2")
               .arg(kRepo,
                    isPreRelease(current) ? s("?per_page=20") : s("/latest"))));
  req.setRawHeader("Accept", "application/vnd.github+json");
  req.setRawHeader("User-Agent", ("sismokaos-gui/" + current).toUtf8());
  req.setTransferTimeout(15000);
  return req;
}

AppUpdate SettingsService::readUpdate(const QByteArray &body,
                                      const QString &networkError,
                                      const QString &current) {
  AppUpdate u;
  u.current = current;
  u.updater = updaterPath();
  if (!networkError.isEmpty()) {
    u.error = networkError;
    u.message =
        UpdateCheckText::tr("Could not reach GitHub: %1").arg(networkError);
    return u;
  }
  u.reached = true;
  const QJsonDocument doc = QJsonDocument::fromJson(body);
  QJsonObject o = doc.object();
  bool any = !o.isEmpty();
  if (isPreRelease(current)) {
    // The newest this build should take, among releases and pre-releases.
    QStringList tags;
    const QJsonArray list = doc.array();
    for (const QJsonValue &v : list)
      if (!v.toObject().value(s("draft")).toBool())
        tags << v.toObject().value(s("tag_name")).toString();
    any = !tags.isEmpty();
    const QString best = bestOffer(tags, current);
    o = {};
    for (const QJsonValue &v : list)
      if (!best.isEmpty() &&
          v.toObject().value(s("tag_name")).toString() == best)
        o = v.toObject();
  }
  u.anyRelease = any;
  const QString tag = o.value(s("tag_name")).toString();
  if (!any) {
    u.message = UpdateCheckText::tr("No release has been published yet.");
    return u;
  }
  if (tag.isEmpty() || !isNewer(tag, current)) {
    u.message = UpdateCheckText::tr("sismokaos-gui %1 is the latest version.")
                    .arg(current);
    return u;
  }
  u.newer = true;
  u.latest = tag;
  u.url = o.value(s("html_url")).toString();
  u.notes = o.value(s("body")).toString();
  u.message = UpdateCheckText::tr("sismokaos-gui %1 is available (this is %2).")
                  .arg(tag, current);
  return u;
}

void SettingsService::checkUpdate(std::function<void(const AppUpdate &)> done) {
  const QString current = QCoreApplication::applicationVersion();
  fetch(updateRequest(current),
        [done = std::move(done), current](const QByteArray &body,
                                          const QString &error) {
          done(readUpdate(body, error, current));
        });
}

} // namespace skg::api
