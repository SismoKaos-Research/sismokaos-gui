#include "api/earlywarningservice.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QJsonArray>
#include <QRegularExpression>
#include <QSettings>

#include <algorithm>

#include "api/backend.h"
#include "api/dispatcher.h"
#include "api/jobsservice.h"
#include "api/settingsservice.h"
#include "jobs/job.h"
#include "jobs/processjob.h"
#include "tools/toolregistry.h"

namespace skg::api {

namespace {

QString s(const char *text) { return QString::fromLatin1(text); }

const QString kTool = QStringLiteral("ayzek");
const QString kKey = QStringLiteral("earlywarning/");

// The texts the page said before they came from here: under its context,
// so they keep their translations.
struct EarlyWarningWidgetText {
  Q_DECLARE_TR_FUNCTIONS(skg::EarlyWarningWidget)
};

const QStringList kModes{s("replay"), s("live")};
const QStringList kDetectors{s("model"), s("transformer"), s("staLta"),
                             s("filterPicker")};
const QStringList kLocates{s("default"), s("geometry"), s("picks")};

QJsonObject eventJson(const ayzek::Event &e) {
  return {{s("tag"), e.tag},
          {s("id"), e.id < 0 ? QJsonValue(QJsonValue::Null) : e.id},
          {s("time"), e.time},
          {s("text"), e.text}};
}

QJsonValue count(int n) { return n < 0 ? QJsonValue(QJsonValue::Null) : n; }

QJsonValue optional(const std::optional<double> &v) {
  return v ? QJsonValue(*v) : QJsonValue(QJsonValue::Null);
}

// A remembered number of a spin box whose minimum (0) means ayzek's
// default.
std::optional<double> orDefault(double v) {
  return v <= 0 ? std::nullopt : std::optional<double>(v);
}

} // namespace

// ---------------------------------------------------------------- the types

QJsonObject EarlyWarningInstall::toJson() const {
  return {{s("found"), found},           {s("source"), source},
          {s("sourceText"), sourceText}, {s("program"), program},
          {s("executable"), executable}, {s("modelsDir"), modelsDir},
          {s("canReset"), canReset}};
}

QJsonObject EarlyWarningForm::toJson() const {
  return {{s("mode"), kModes.value(int(mode))},
          {s("files"), jsonStrings(files)},
          {s("speed"), speed},
          {s("from"), from},
          {s("catalog"), catalog},
          {s("server"), server},
          {s("streams"), streams},
          {s("archive"), archive},
          {s("durationS"), durationS},
          {s("models"), models},
          {s("stations"), stations},
          {s("detector"), kDetectors.value(int(detector))},
          {s("minStations"), minStations},
          {s("threshold"), optional(threshold)},
          {s("triggerWindows"), triggerWindows},
          {s("instantThreshold"), optional(instantThreshold)},
          {s("release"), optional(release)},
          {s("locate"), kLocates.value(int(locate))},
          {s("assess"), assess},
          {s("scores"), scores},
          {s("noMagnitude"), noMagnitude},
          {s("verbose"), verbose},
          {s("output"), output},
          {s("sites"), sites},
          {s("extra"), extra}};
}

bool EarlyWarningForm::fromJson(const QJsonObject &o, EarlyWarningForm *out,
                                Error *error) {
  QString wrong, why;
  const auto bad = [&](const char *key, const QString &text) {
    if (wrong.isEmpty()) {
      wrong = s("form.") + QLatin1String(key);
      why = text;
    }
  };
  const auto value = [&](const char *key, QJsonValue::Type type) {
    const QJsonValue v = o.value(QLatin1String(key));
    if (v.isUndefined())
      return QJsonValue(QJsonValue::Undefined);
    if (v.type() != type) {
      bad(key, EarlyWarningService::tr("wrong kind of value"));
      return QJsonValue(QJsonValue::Undefined);
    }
    return v;
  };
  const auto text = [&](const char *key, QString *field) {
    const QJsonValue v = value(key, QJsonValue::String);
    if (!v.isUndefined())
      *field = v.toString();
  };
  const auto flag = [&](const char *key, bool *field) {
    const QJsonValue v = value(key, QJsonValue::Bool);
    if (!v.isUndefined())
      *field = v.toBool();
  };
  const auto number = [&](const char *key, double min, double max,
                          double *field) {
    const QJsonValue v = value(key, QJsonValue::Double);
    if (v.isUndefined())
      return;
    if (v.toDouble() < min || v.toDouble() > max)
      bad(key, EarlyWarningService::tr("from %1 to %2").arg(min).arg(max));
    else
      *field = v.toDouble();
  };
  const auto whole = [&](const char *key, int min, int max, int *field) {
    double d = *field;
    number(key, min, max, &d);
    *field = int(d);
  };
  // A number, or null for ayzek's default.
  const auto maybe = [&](const char *key, double max,
                         std::optional<double> *field) {
    const QJsonValue v = o.value(QLatin1String(key));
    if (v.isUndefined())
      return;
    if (v.isNull()) {
      *field = std::nullopt;
      return;
    }
    double d = 0;
    number(key, 0, max, &d);
    *field = orDefault(d);
  };
  const auto choice = [&](const char *key, const QStringList &names,
                          int *field) {
    const QJsonValue v = value(key, QJsonValue::String);
    if (v.isUndefined())
      return;
    const int i = int(names.indexOf(v.toString()));
    if (i < 0)
      bad(key, EarlyWarningService::tr("one of %1").arg(names.join(s(", "))));
    else
      *field = i;
  };
  int mode = int(out->mode), detector = int(out->detector),
      locate = int(out->locate);
  choice("mode", kModes, &mode);
  if (o.contains(s("files"))) {
    const QJsonValue v = o.value(s("files"));
    const QJsonArray a = v.toArray();
    if (!v.isArray() || std::any_of(a.begin(), a.end(), [](const auto &x) {
          return !x.isString();
        }))
      bad("files", EarlyWarningService::tr("a list of paths"));
    else
      out->files = stringsFromJson(v);
  }
  number("speed", 0, 10000, &out->speed);
  text("from", &out->from);
  text("catalog", &out->catalog);
  text("server", &out->server);
  text("streams", &out->streams);
  text("archive", &out->archive);
  whole("durationS", 0, 7 * 24 * 3600, &out->durationS);
  text("models", &out->models);
  text("stations", &out->stations);
  choice("detector", kDetectors, &detector);
  whole("minStations", 0, 20, &out->minStations);
  maybe("threshold", 1, &out->threshold);
  whole("triggerWindows", 0, 100, &out->triggerWindows);
  maybe("instantThreshold", 2, &out->instantThreshold);
  maybe("release", 1, &out->release);
  choice("locate", kLocates, &locate);
  flag("assess", &out->assess);
  flag("scores", &out->scores);
  flag("noMagnitude", &out->noMagnitude);
  flag("verbose", &out->verbose);
  text("output", &out->output);
  text("sites", &out->sites);
  text("extra", &out->extra);
  if (!wrong.isEmpty()) {
    if (error)
      *error = Error{errors::kInvalidParams, wrong + s(": ") + why,
                     QJsonObject{{s("param"), wrong}}};
    return false;
  }
  out->mode = ayzek::Mode(mode);
  out->detector = ayzek::Detector(detector);
  out->locate = ayzek::Locate(locate);
  return true;
}

QJsonObject EarlyWarningResult::toJson() const {
  return {{s("state"), state},
          {s("exitCode"), exitCode},
          {s("alarms"), count(summary.alarms)},
          {s("correct"), count(summary.correct)},
          {s("falseAlarms"), count(summary.falseAlarms)},
          {s("events"), count(summary.events)},
          {s("detected"), count(summary.detected)},
          {s("detectedBeforeS"), count(summary.detectedBeforeS)},
          {s("missed"), count(summary.missed)},
          {s("text"), text}};
}

// -------------------------------------------------------------- the service

EarlyWarningService::EarlyWarningService(Backend &backend) : Service(backend) {
  flush_.setSingleShot(true);
  flush_.setInterval(100);
  connect(&flush_, &QTimer::timeout, this, &EarlyWarningService::flush);
}

void EarlyWarningService::install(Dispatcher &d) {
  d.addType({s("EarlyWarningInstall"),
             s("{ found: boolean; source: SettingsToolSource; sourceText: "
               "string; program: string; executable: string; modelsDir: "
               "string; canReset: boolean }"),
             s("Where ayzek is: found and run as program; executable is the "
               "one chosen (empty: the shipped copy), canReset whether it can "
               "be forgotten; modelsDir its models (empty: none beside "
               "it).")});
  d.addType({s("EarlyWarningForm"),
             s("{ mode: \"replay\" | \"live\"; files: string[]; speed: "
               "number; from: string; catalog: string; server: string; "
               "streams: string; archive: string; durationS: number; models: "
               "string; stations: string; detector: \"model\" | "
               "\"transformer\" | \"staLta\" | \"filterPicker\"; "
               "minStations: number; threshold: number | null; "
               "triggerWindows: number; instantThreshold: number | null; "
               "release: number | null; locate: \"default\" | \"geometry\" | "
               "\"picks\"; assess: boolean; scores: boolean; noMagnitude: "
               "boolean; verbose: boolean; output: string; sites: string; "
               "extra: string }"),
             s("The settings of an ayzek run. Replay: miniSEED files (one per "
               "station) at a speed (0: as fast as possible) from a UTC "
               "time; live: a SeedLink server, its streams, an archive "
               "folder, a duration (0: until stopped). 0 and null are "
               "ayzek's defaults; output is the run's folder (empty: the "
               "home folder), sites NAME,LAT,LON lines, extra other options "
               "as on the command line.")});
  d.addType({s("AyzekEvent"),
             s("{ tag: string; id: number | null; time: string; text: "
               "string }"),
             s("A tagged line of ayzek's output (ALARM, PLOC, PDMAG, LOCATE, "
               "ASSESS, EVENT, ISSUED, MERGE, RANGE): the alarm's number, "
               "the time (HH:MM:SS.ss, UTC) and the rest.")});
  d.addType({s("EarlyWarningResult"),
             s("{ state: string; exitCode: number; alarms: number | null; "
               "correct: number | null; falseAlarms: number | null; events: "
               "number | null; detected: number | null; detectedBeforeS: "
               "number | null; missed: number | null; text: string }"),
             s("How a run ended (a JobState) and the counts of its final "
               "report (null: not reported, as without a catalog), with the "
               "same in words.")});
  d.addType({s("EarlyWarningState"),
             s("{ running: boolean; jobId: number | null; events: "
               "AyzekEvent[]; result: EarlyWarningResult | null }"),
             s("The run going on or the last one: its job, the events it "
               "reported, and how it ended.")});

  d.addEvent({s("earlyWarning.changed"), s("A run started or ended."),
              s("{ state: EarlyWarningState }")});
  d.addEvent({s("earlyWarning.events"),
              s("Events of the running ayzek, from the from-th on (gathered, "
                "at most ten times a second)."),
              s("{ from: number; events: AyzekEvent[] }")});

  d.add(
      {s("earlyWarning.install"), s("Where ayzek is and where its models are."),
       s("{}"), s("EarlyWarningInstall")},
      [this](const QJsonObject &) { return Result(installation().toJson()); });
  d.add({s("earlyWarning.setExecutable"),
         s("Runs another copy of ayzek; an empty path goes back to the "
           "shipped one."),
         s("{ path: string }"), s("EarlyWarningInstall")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString path = p.string("path");
          if (!p.ok())
            return p.error();
          setExecutable(path);
          return installation().toJson();
        });
  d.add({s("earlyWarning.form"), s("The settings of the last run."), s("{}"),
         s("EarlyWarningForm")},
        [this](const QJsonObject &) { return Result(form().toJson()); });
  d.add({s("earlyWarning.arguments"),
         s("ayzek's command line for these settings (on the last run's, for "
           "what is not given), without the program."),
         s("{ form?: Partial<EarlyWarningForm> }"), s("string[]")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QJsonObject given = p.object("form", {});
          if (!p.ok())
            return p.error();
          EarlyWarningForm f = form();
          Error e;
          if (!EarlyWarningForm::fromJson(given, &f, &e))
            return e;
          return QJsonValue(jsonStrings(ayzek::arguments(options(f))));
        });
  d.add({s("earlyWarning.run"),
         s("Remembers these settings (on the last run's, for what is not "
           "given) and starts ayzek with them as a job. Refused with "
           "earlyWarning.running, .notFound, .badFrom, .invalid (what is "
           "missing) or .outputFolder."),
         s("{ form?: Partial<EarlyWarningForm> }"),
         s("{ jobId: number; started: string }")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QJsonObject given = p.object("form", {});
          if (!p.ok())
            return p.error();
          EarlyWarningForm f = form();
          Error e;
          if (!EarlyWarningForm::fromJson(given, &f, &e))
            return e;
          QString started;
          const quint64 id = run(f, &started, &e);
          if (!id)
            return e;
          return QJsonObject{{s("jobId"), double(id)}, {s("started"), started}};
        });
  d.add({s("earlyWarning.stop"), s("Stops the running ayzek."), s("{}"),
         s("null")},
        [this](const QJsonObject &) -> Result {
          if (!stop())
            return Result::fail(s("earlyWarning.notRunning"),
                                tr("ayzek is not running."));
          return {};
        });
  d.add({s("earlyWarning.state"),
         s("The run going on or the last one, with its events."), s("{}"),
         s("EarlyWarningState")},
        [this](const QJsonObject &) { return Result(state()); });
  d.add({s("earlyWarning.takeStation"),
         s("Puts a station chosen elsewhere (the map) into these settings "
           "(on the last run's, for what is not given): the input becomes "
           "the live stream and NET.STA joins its streams. Nothing is "
           "remembered or started; the message says what was done or why "
           "not (no network, a run going on)."),
         s("{ station: string; network?: string; form?: "
           "Partial<EarlyWarningForm> }"),
         s("{ taken: boolean; message: string; form: EarlyWarningForm }")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString station = p.string("station");
          const QString network = p.string("network", QString());
          const QJsonObject given = p.object("form", {});
          if (!p.ok())
            return p.error();
          EarlyWarningForm f = form();
          Error e;
          if (!EarlyWarningForm::fromJson(given, &f, &e))
            return e;
          QString message;
          const bool taken = takeStation(&f, station, network, &message);
          return QJsonObject{{s("taken"), taken},
                             {s("message"), message},
                             {s("form"), f.toJson()}};
        });
}

bool EarlyWarningService::takeStation(EarlyWarningForm *f,
                                      const QString &station,
                                      const QString &network,
                                      QString *message) const {
  const QString code = station.trimmed().toUpper();
  const QString net = network.trimmed().toUpper();
  const auto say = [message](const QString &text) {
    if (message)
      *message = text;
  };
  say(QString());
  if (code.isEmpty() || !f)
    return false;
  if (running()) {
    say(EarlyWarningWidgetText::tr("%1 was not added: a run is going on.")
            .arg(code));
    return false;
  }
  if (net.isEmpty()) {
    say(EarlyWarningWidgetText::tr(
            "%1 was not added: a live stream is named NET.STA and the "
            "station's network is not known.")
            .arg(code));
    return false;
  }
  const QString stream = net + QLatin1Char('.') + code;
  QStringList list;
  for (const QString &part :
       f->streams.split(QLatin1Char(','), Qt::SkipEmptyParts))
    if (!part.trimmed().isEmpty())
      list << part.trimmed();
  const bool there =
      std::any_of(list.begin(), list.end(), [&stream](const QString &one) {
        return one.compare(stream, Qt::CaseInsensitive) == 0 ||
               one.startsWith(stream + QLatin1Char('.'), Qt::CaseInsensitive);
      });
  if (!there)
    list << stream;
  f->streams = list.join(QLatin1Char(','));
  f->mode = ayzek::Mode::Live;
  say(EarlyWarningWidgetText::tr(
          "%1 is in the live streams. It needs coordinates in the station "
          "table, and a replay reads files of its own.")
          .arg(stream));
  return true;
}

EarlyWarningInstall EarlyWarningService::installation() const {
  ToolRegistry &tools = backend().settings().tools();
  const ToolStatus st = tools.status(kTool);
  EarlyWarningInstall out;
  out.found = st.found();
  out.source = backend().settings().tool(kTool).value(s("source")).toString();
  out.sourceText = sourceName(st.source);
  out.program = st.program;
  out.executable = tools.executable(kTool);
  if (!st.found()) {
    out.canReset = !out.executable.isEmpty();
    return out;
  }
  if (const auto in = ayzek::installAt(st.program); in && in->hasModels())
    out.modelsDir = in->modelsDir;
  out.canReset = st.source == ToolStatus::Source::Explicit;
  return out;
}

void EarlyWarningService::setExecutable(const QString &path) {
  backend().settings().setTool(kTool, path, std::nullopt, nullptr);
}

EarlyWarningForm EarlyWarningService::form() const {
  const QSettings *st = backend().qsettings();
  const auto v = [st](const char *key, const QVariant &fallback = {}) {
    return st->value(kKey + QLatin1String(key), fallback);
  };
  EarlyWarningForm f;
  f.mode = ayzek::Mode(qBound(0, v("mode", 0).toInt(), 1));
  f.files = v("files").toStringList();
  f.speed = v("speed", 1.0).toDouble();
  f.from = v("from").toString();
  f.catalog = v("catalog").toString();
  f.server = v("server").toString();
  f.streams = v("streams").toString();
  f.archive = v("archive").toString();
  f.durationS = v("duration", 0).toInt();
  f.models = v("models").toString();
  f.stations = v("stations").toString();
  f.detector = ayzek::Detector(qBound(0, v("detector", 0).toInt(), 3));
  f.minStations = v("minStations", 0).toInt();
  f.threshold = orDefault(v("threshold", 0.0).toDouble());
  f.triggerWindows = v("triggerWindows", 0).toInt();
  f.instantThreshold = orDefault(v("instant", 0.0).toDouble());
  f.release = orDefault(v("release", 0.0).toDouble());
  f.locate = ayzek::Locate(qBound(0, v("locate", 0).toInt(), 2));
  f.assess = v("assess", false).toBool();
  f.scores = v("scores", false).toBool();
  f.noMagnitude = v("noMagnitude", false).toBool();
  f.verbose = v("verbose", false).toBool();
  f.output = v("output").toString();
  f.sites = v("sites").toString();
  f.extra = v("extra").toString();
  return f;
}

void EarlyWarningService::saveForm(const EarlyWarningForm &f) {
  QSettings *st = backend().qsettings();
  const auto put = [st](const char *key, const QVariant &value) {
    st->setValue(kKey + QLatin1String(key), value);
  };
  put("mode", int(f.mode));
  put("files", f.files);
  put("speed", f.speed);
  put("from", f.from);
  put("catalog", f.catalog);
  put("server", f.server);
  put("streams", f.streams);
  put("archive", f.archive);
  put("duration", f.durationS);
  put("models", f.models);
  put("stations", f.stations);
  put("detector", int(f.detector));
  put("minStations", f.minStations);
  put("threshold", f.threshold.value_or(0.0));
  put("triggerWindows", f.triggerWindows);
  put("instant", f.instantThreshold.value_or(0.0));
  put("release", f.release.value_or(0.0));
  put("locate", int(f.locate));
  put("assess", f.assess);
  put("scores", f.scores);
  put("noMagnitude", f.noMagnitude);
  put("verbose", f.verbose);
  put("output", f.output);
  put("sites", f.sites);
  put("extra", f.extra);
}

ayzek::Options EarlyWarningService::options(const EarlyWarningForm &f) const {
  ayzek::Options o;
  o.mode = f.mode;
  o.files = f.files;
  o.speed = f.speed;
  o.from = f.from.trimmed();
  o.catalog = f.catalog.trimmed();
  o.server = f.server.trimmed();
  o.streams = f.streams.trimmed();
  o.archiveDir = f.archive.trimmed();
  o.durationS = f.durationS;
  o.modelsDir = f.models.trimmed();
  if (o.modelsDir.isEmpty())
    o.modelsDir = installation().modelsDir;
  o.stations = f.stations.trimmed();
  o.detector = f.detector;
  o.minStations = f.minStations;
  o.threshold = f.threshold.value_or(-1);
  o.triggerWindows = f.triggerWindows;
  o.instantThreshold = f.instantThreshold.value_or(-1);
  o.release = f.release.value_or(-1);
  o.locate = f.locate;
  const QString out = f.output.trimmed();
  o.assess = f.assess;
  if (o.assess && !out.isEmpty())
    o.assessCsv = out + QStringLiteral("/assess.csv");
  if (f.scores)
    o.scoresDir =
        (out.isEmpty() ? QStringLiteral(".") : out) + QStringLiteral("/scores");
  o.noMagnitude = f.noMagnitude;
  o.verbose = f.verbose;
  o.sites = ayzek::parseSites(f.sites);
  const QString extra = f.extra.trimmed();
  if (!extra.isEmpty())
    o.extra = extra.split(QRegularExpression(QStringLiteral("\\s+")),
                          Qt::SkipEmptyParts);
  return o;
}

quint64 EarlyWarningService::run(const EarlyWarningForm &f, QString *started,
                                 Error *error) {
  const auto refuse = [error](const char *code, const QString &message) {
    if (error)
      *error = Error{s(code), message, {}};
    return quint64(0);
  };
  if (running())
    return refuse("earlyWarning.running", tr("ayzek is running already."));
  ToolRegistry &tools = backend().settings().tools();
  if (!tools.status(kTool).found())
    return refuse(
        "earlyWarning.notFound",
        EarlyWarningWidgetText::tr("ayzek was not found; choose its executable "
                                   "above."));
  const ayzek::Options o = options(f);
  if (!o.from.isEmpty() &&
      !QDateTime::fromString(o.from, Qt::ISODate).isValid())
    return refuse("earlyWarning.badFrom",
                  EarlyWarningWidgetText::tr("The start time must be UTC like "
                                             "2025-11-10T18:20:00."));
  if (const QString err = ayzek::validate(o); !err.isEmpty())
    return refuse("earlyWarning.invalid", err);
  QString workDir = f.output.trimmed();
  if (!workDir.isEmpty() && !QDir().mkpath(workDir))
    return refuse(
        "earlyWarning.outputFolder",
        EarlyWarningWidgetText::tr("Cannot create the output folder %1")
            .arg(workDir));
  if (workDir.isEmpty())
    workDir = QDir::homePath();
  if (!o.scoresDir.isEmpty())
    QDir(workDir).mkpath(o.scoresDir);
  saveForm(f);
  const QString name =
      o.mode == ayzek::Mode::Live
          ? EarlyWarningWidgetText::tr("ayzek live %1").arg(o.streams)
          : EarlyWarningWidgetText::tr("ayzek replay, %n file(s)", nullptr,
                                       int(o.files.size()));
  const JobSpec spec =
      tools.makeSpec(kTool, ayzek::arguments(o), workDir, name);
  events_.clear();
  announced_ = 0;
  result_.reset();
  flush_.stop();
  auto *job = new ProcessJob(spec);
  job_ = job;
  connect(job, &Job::lineReceived, this, &EarlyWarningService::onLine);
  connect(job, &Job::stateChanged, this, [this, job] {
    if (job_ == job && job->state() != Job::State::Running &&
        job->state() != Job::State::Queued)
      finished();
  });
  const quint64 id = backend().jobs().start(job);
  if (started)
    *started = EarlyWarningWidgetText::tr("Started: %1 %2")
                   .arg(spec.program, spec.args.join(' '));
  emit changed();
  emitEvent(s("earlyWarning.changed"), {{s("state"), state()}});
  // A program that could not be started at all may have ended already.
  if (job_ == job && job->state() != Job::State::Running &&
      job->state() != Job::State::Queued)
    finished();
  return id;
}

bool EarlyWarningService::stop() {
  if (!job_)
    return false;
  job_->cancel();
  return true;
}

quint64 EarlyWarningService::jobId() const { return job_ ? job_->id() : 0; }

void EarlyWarningService::onLine(const QString &line) {
  if (const auto e = ayzek::parseEventLine(line)) {
    events_ << *e;
    if (!flush_.isActive())
      flush_.start();
  }
}

void EarlyWarningService::flush() {
  flush_.stop();
  const int from = announced_;
  const int n = int(events_.size()) - from;
  if (n <= 0)
    return;
  announced_ = int(events_.size());
  QJsonArray list;
  for (int i = from; i < announced_; ++i)
    list.append(eventJson(events_[i]));
  emit eventsAdded(from, n);
  emitEvent(s("earlyWarning.events"), {{s("from"), from}, {s("events"), list}});
}

void EarlyWarningService::finished() {
  Job *job = job_;
  job_.clear();
  flush(); // the last events before the end
  EarlyWarningResult r;
  r.state = Job::State::Done == job->state()        ? s("done")
            : Job::State::Cancelled == job->state() ? s("cancelled")
                                                    : s("failed");
  r.exitCode = job->exitCode();
  r.summary = ayzek::parseSummary(job->log());
  const ayzek::Summary &sum = r.summary;
  QStringList parts;
  if (sum.alarms >= 0)
    parts << EarlyWarningWidgetText::tr("%n alarm(s)", nullptr, sum.alarms);
  if (sum.correct >= 0)
    parts << EarlyWarningWidgetText::tr(
                 "%1 matching a catalog event, %2 without one")
                 .arg(sum.correct)
                 .arg(sum.falseAlarms);
  if (sum.events >= 0)
    parts << EarlyWarningWidgetText::tr(
                 "%1 catalog events: %2 detected (%3 before S), %4 missed")
                 .arg(sum.events)
                 .arg(sum.detected)
                 .arg(sum.detectedBeforeS)
                 .arg(sum.missed);
  QString text = stateName(job->state());
  if (job->state() == Job::State::Failed)
    text += EarlyWarningWidgetText::tr(" (exit %1; see the log)")
                .arg(job->exitCode());
  if (!parts.isEmpty())
    text += QStringLiteral(": ") + parts.join(QStringLiteral("; "));
  r.text = text;
  result_ = r;
  emit changed();
  emitEvent(s("earlyWarning.changed"), {{s("state"), state()}});
}

QJsonObject EarlyWarningService::state() const {
  QJsonArray list;
  for (const ayzek::Event &e : events_)
    list.append(eventJson(e));
  return {{s("running"), running()},
          {s("jobId"), job_ ? QJsonValue(double(job_->id()))
                            : QJsonValue(QJsonValue::Null)},
          {s("events"), list},
          {s("result"), result_ ? QJsonValue(result_->toJson())
                                : QJsonValue(QJsonValue::Null)}};
}

} // namespace skg::api
