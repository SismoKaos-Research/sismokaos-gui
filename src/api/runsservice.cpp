#include "api/runsservice.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocale>

#include <algorithm>
#include <cmath>
#include <exception>
#include <iterator>

#include "api/backend.h"
#include "api/convert.h"
#include "api/dispatcher.h"
#include "api/jobsservice.h"
#include "core/defaults.h"
#include "jobs/job.h"
#include "jobs/taskjob.h"
#include "study/store.h"

namespace skg::api {

using study::Case;
using study::Cell;
using study::CellState;
using study::Recipe;
using study::Study;

namespace {

QString s(const char *text) { return QString::fromLatin1(text); }

const QString kConfigKey = QStringLiteral("config_json");
const QString kFeaturesKey = QStringLiteral("features_recipe");

// The end of a very long log is where a failure is: no more than this is
// read from a file at first.
constexpr qint64 kMostLog = 2 * 1024 * 1024;

// "14.2 GB", "310 MB": the form RunWords::bytes (modules/study/runtext.h)
// gives sizes in on the pages, for the notes said here.
QString bytesText(qint64 n) {
  const QLocale loc;
  if (n < 0)
    return {};
  const double v = double(n);
  if (v >= 1e9)
    return RunsService::tr("%1 GB").arg(
        loc.toString(v / 1e9, 'f', v >= 1e10 ? 0 : 1));
  if (v >= 1e6)
    return RunsService::tr("%1 MB").arg(
        loc.toString(v / 1e6, 'f', v >= 1e7 ? 0 : 1));
  if (v >= 1e3)
    return RunsService::tr("%1 kB").arg(loc.toString(v / 1e3, 'f', 0));
  return RunsService::tr("%1 B").arg(n);
}

QString showName(RunsShow show) {
  switch (show) {
  case RunsShow::All:
    break;
  case RunsShow::Attention:
    return s("attention");
  case RunsShow::NotDone:
    return s("notDone");
  case RunsShow::Going:
    return s("going");
  }
  return s("all");
}

std::optional<RunsShow> showFromName(const QString &n) {
  if (n == QLatin1String("all"))
    return RunsShow::All;
  if (n == QLatin1String("attention"))
    return RunsShow::Attention;
  if (n == QLatin1String("notDone"))
    return RunsShow::NotDone;
  if (n == QLatin1String("going"))
    return RunsShow::Going;
  return std::nullopt;
}

bool jobGoing(const Job *job) {
  return job && (job->state() == Job::State::Running ||
                 job->state() == Job::State::Queued);
}

QJsonObject activityJson(const study::Activity &a) {
  return {{s("caseId"), a.caseId},
          {s("caseName"), a.caseName},
          {s("station"), a.station},
          {s("recipeId"), a.recipeId},
          {s("recipeName"), a.recipeName},
          {s("tool"), a.tool},
          {s("started"), jsonTime(a.started)},
          {s("finished"), jsonTime(a.finished)},
          {s("seconds"), double(a.seconds())},
          {s("ok"), a.ok},
          {s("error"), a.error},
          {s("warnings"), jsonStrings(a.warnings)},
          {s("dir"), a.dir}};
}

Error failed(const QString &why) { return Error{errors::kFailed, why, {}}; }

} // namespace

// ------------------------------------------------------------------ types

QJsonObject RunsRow::toJson() const {
  return {{s("caseId"), caseId}, {s("station"), station}};
}

QJsonObject RunsCellRef::toJson() const {
  return {{s("caseId"), caseId},
          {s("station"), station},
          {s("recipeId"), recipeId}};
}

bool RunsCellRef::fromJson(const QJsonObject &o, RunsCellRef *out,
                           Error *error) {
  Params p(o);
  RunsCellRef r;
  r.caseId = p.string("caseId");
  r.station = p.string("station", QString());
  r.recipeId = p.string("recipeId");
  if (!p.ok()) {
    if (error)
      *error = p.error();
    return false;
  }
  *out = r;
  return true;
}

QJsonObject RunsLive::toJson() const {
  return {{s("running"), running},
          {s("jobId"), running ? QJsonValue(double(jobId)) : QJsonValue()},
          {s("queued"), queued},
          {s("place"), place},
          {s("waitsFor"), waitsFor}};
}

QJsonObject RunsCellInfo::toJson() const {
  return {{s("ref"), ref.toJson()},
          {s("key"), key},
          {s("cell"), api::toJson(cell)},
          {s("live"), live.toJson()},
          {s("log"), log},
          {s("folder"), folder},
          {s("upstream"), upstream},
          {s("runnable"), runnable},
          {s("canRun"), canRun},
          {s("recalibrate"), recalibrate}};
}

QJsonObject RunsStatus::toJson() const {
  return {{s("open"), open},
          {s("locked"), locked},
          {s("running"), running},
          {s("queued"), queued},
          {s("queueLength"), queueLength},
          {s("atOnce"), atOnce},
          {s("runnable"), runnable},
          {s("batch"), batch},
          {s("batchStarted"), jsonTime(batchStarted)},
          {s("batchDone"), batchDone},
          {s("batchAsked"), batchAsked},
          {s("batchMs"), double(batchMs)},
          {s("note"), note}};
}

QJsonObject RunsLogChunk::toJson() const {
  return {{s("path"), path},           {s("exists"), exists},
          {s("readable"), readable},   {s("next"), double(next)},
          {s("restarted"), restarted}, {s("cut"), cut},
          {s("partial"), partial},     {s("text"), text}};
}

QJsonObject RecipeLine::toJson() const {
  return {{s("key"), key}, {s("value"), value}, {s("fitted"), fitted}};
}

// ---------------------------------------------------------------- service

RunsService::RunsService(Backend &backend) : Service(backend) {
  freeSpace = [](const QString &dir) { return study::freeBytesAt(dir); };
  // While workers run, their leaving is looked for: a cancelled run's
  // worker holds its slot (and its cell) until it is out.
  tick_.setInterval(700);
  connect(&tick_, &QTimer::timeout, this, &RunsService::onTick);
  connect(backend.store(), &study::StudyStore::changed, this,
          &RunsService::reload);
  // The first read is in install(), once the events it sends are declared.
}

RunsService::~RunsService() {
  for (const QString &dir : std::as_const(live_))
    study::LiveRuns::leave(dir);
}

void RunsService::install(Dispatcher &d) {
  d.addType({s("RunsRow"), s("{ caseId: string; station: string }"),
             s("A row of the matrix: a case and one of its stations (empty "
               "for a case without any).")});
  d.addType({s("RunsCellRef"),
             s("{ caseId: string; station: string; recipeId: string }"),
             s("A recipe on a case and station. A per-case tool's cell is "
               "the same on every station of the case.")});
  d.addType({s("RunsLive"),
             s("{ running: boolean; jobId: number | null; queued: boolean; "
               "place: number; waitsFor: string }"),
             s("What goes on in a cell: running (as job jobId), queued (at "
               "place, 1 is next), or in a batch following the cell "
               "waitsFor names.")});
  d.addType({s("RunsMatrixCell"),
             s("{ state: CellState; why: string; fix: Fix; warnings: "
               "string[]; live: RunsLive }"),
             s("A cell as the matrix shows it; runs.cell has the rest.")});
  d.addType({s("RunsShow"),
             s("\"all\" | \"attention\" | \"notDone\" | \"going\""),
             s("Which rows the matrix shows: all, those with a failed or "
               "waiting cell, those with a cell not done, those running or "
               "queued.")});
  d.addType({s("RunsMatrix"),
             s("{ rows: RunsRow[]; allRows: number; recipes: string[]; "
               "cells: RunsMatrixCell[][]; filter: { text: string; show: "
               "RunsShow } }"),
             s("The recipes (columns, by id, the study's order) on the rows "
               "the filter shows, of allRows.")});
  d.addType({s("RunsCellInfo"),
             s("{ ref: RunsCellRef; key: string; cell: Cell; live: RunsLive; "
               "log: string; folder: string; upstream: string; runnable: "
               "boolean; canRun: boolean; recalibrate: boolean }"),
             s("One cell: log is the log to show, folder the folder to open "
               "(empty when there is none), upstream the features recipe a "
               "classification reads; runnable: it can be queued now; "
               "canRun: it can be run, stopped or taken out of the queue; "
               "recalibrate: a kept calibration can be made anew.")});
  d.addType({s("RunsStatus"),
             s("{ open: boolean; locked: string; running: number; queued: "
               "number; queueLength: number; atOnce: number; runnable: "
               "number; batch: boolean; batchStarted: string | null; "
               "batchDone: number; batchAsked: number; batchMs: number; "
               "note: string }"),
             s("The queue and the runs: locked says why nothing can be run "
               "into the study (empty when it can), runnable how many cells "
               "runs.queueMissing would queue, note what the last request or "
               "the next cell met (too little disk space).")});
  d.addType({s("RunsActivity"),
             s("{ caseId: string; caseName: string; station: string; "
               "recipeId: string; recipeName: string; tool: string; started: "
               "string | null; finished: string | null; seconds: number; ok: "
               "boolean; error: string; warnings: string[]; dir: string }"),
             s("An attempt a run folder still knows of.")});
  d.addType({s("RunsLogChunk"),
             s("{ path: string; exists: boolean; readable: boolean; next: "
               "number; restarted: boolean; cut: boolean; partial: boolean; "
               "text: string }"),
             s("Whole lines of a log from where the reader was; read on from "
               "next. restarted: the file began again (a new run), cut: its "
               "beginning was left out, partial: only an unfinished line "
               "came.")});
  d.addType({s("RecipeLine"),
             s("{ key: string; value: string; fitted: boolean }"),
             s("A recipe's setting in words; fitted: fitted per case, not "
               "fixed.")});

  d.addEvent({s("runs.changed"),
              s("The cells were read again from disk: a run ended, the "
                "study changed, the filter moved."),
              s("{}")});
  d.addEvent({s("runs.queueChanged"),
              s("The queue, the running cells, the batch or its note moved."),
              s("{ status: RunsStatus }")});

  // ---- recipes
  d.add({s("recipes.list"), s("The study's recipes, in column order."), s("{}"),
         s("Recipe[]")},
        [this](const QJsonObject &) -> Result {
          if (!backend().store()->isOpen())
            return noStudy();
          QJsonArray out;
          for (const Recipe &r : backend().store()->study().recipes)
            out.append(toJson(r));
          return out;
        });
  d.add({s("recipes.draft"),
         s("The recipe a new one of a tool starts from. needsFeatures: a "
           "classification, and the study has no features recipe yet."),
         s("{ tool: string }"),
         s("{ recipe: Recipe; needsFeatures: boolean }")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString tool = p.string("tool");
          if (!p.ok())
            return p.error();
          Error e;
          bool needs = false;
          const std::optional<Recipe> r = draftRecipe(tool, &needs, &e);
          if (!r)
            return e;
          return QJsonObject{{s("recipe"), toJson(*r)},
                             {s("needsFeatures"), needs}};
        });
  d.add({s("recipes.add"),
         s("Adds a recipe of a tool: its draft with the name and settings "
           "given."),
         s("{ tool: string; name?: string; settings?: Record<string, "
           "unknown> }"),
         s("Recipe")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString tool = p.string("tool");
          const QString name = p.string("name", QString());
          const QJsonObject settings = p.object("settings", {});
          if (!p.ok())
            return p.error();
          Error e;
          std::optional<Recipe> r = draftRecipe(tool, nullptr, &e);
          if (!r)
            return e;
          if (!name.trimmed().isEmpty())
            r->name = name.trimmed();
          const QVariantMap given = mapFromJson(settings);
          for (auto it = given.cbegin(); it != given.cend(); ++it) {
            QVariant value;
            if (!r->settings.contains(it.key()) ||
                !coerceSetting(r->settings.value(it.key()), it.value(), &value))
              return Result::fail(
                  s("recipes.invalidSetting"),
                  tr("%1: not a setting of this tool, or not the kind of "
                     "value it takes.")
                      .arg(it.key()),
                  {{s("key"), it.key()}});
            r->settings.insert(it.key(), value);
          }
          const QString id = addRecipe(*r, &e);
          if (id.isEmpty())
            return e;
          return toJson(*backend().store()->study().findRecipe(id));
        });
  d.add({s("recipes.update"),
         s("Saves a recipe's name and settings (those given). A changed "
           "setting raises its revision; one that makes finished runs stale "
           "is refused with recipes.makesStale (details.count) unless "
           "confirmStale."),
         s("{ id: string; name?: string; settings?: Record<string, unknown>; "
           "confirmStale?: boolean }"),
         s("{ recipe: Recipe; madeStale: number }")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString id = p.string("id");
          const QString name = p.string("name", QString());
          const QJsonObject settings = p.object("settings", {});
          const bool confirm = p.boolean("confirmStale", false);
          if (!p.ok())
            return p.error();
          if (!backend().store()->isOpen())
            return noStudy();
          const Recipe *now = backend().store()->study().findRecipe(id);
          if (!now)
            return Result::fail(errors::kNotFound,
                                tr("The study has no recipe %1.").arg(id),
                                {{s("id"), id}});
          Recipe edited = *now;
          edited.name = name;
          const QVariantMap given = mapFromJson(settings);
          for (auto it = given.cbegin(); it != given.cend(); ++it)
            edited.settings.insert(it.key(), it.value());
          Error e;
          int stale = 0;
          if (!updateRecipe(edited, confirm, &stale, &e))
            return e;
          return QJsonObject{
              {s("recipe"), toJson(*backend().store()->study().findRecipe(id))},
              {s("madeStale"), stale}};
        });
  d.add({s("recipes.rename"), s("Gives a recipe another name (its id stays)."),
         s("{ id: string; name: string }"), s("Recipe")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString id = p.string("id");
          const QString name = p.string("name");
          if (!p.ok())
            return p.error();
          Error e;
          if (!renameRecipe(id, name, &e))
            return e;
          return toJson(*backend().store()->study().findRecipe(id));
        });
  d.add({s("recipes.duplicate"),
         s("A copy of a recipe under a new name, as a new recipe (revision "
           "1)."),
         s("{ id: string; name: string }"), s("Recipe")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString id = p.string("id");
          const QString name = p.string("name");
          if (!p.ok())
            return p.error();
          Error e;
          const QString copy = duplicateRecipe(id, name, &e);
          if (copy.isEmpty())
            return e;
          return toJson(*backend().store()->study().findRecipe(copy));
        });
  d.add({s("recipes.remove"),
         s("Takes a recipe out of the study; the folders of its runs stay."),
         s("{ id: string }"), s("null")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString id = p.string("id");
          if (!p.ok())
            return p.error();
          Error e;
          if (!removeRecipe(id, &e))
            return e;
          return {};
        });
  d.add({s("recipes.dependants"),
         s("The names of the recipes that take their feature table from a "
           "recipe (and would wait after it is removed)."),
         s("{ id: string }"), s("string[]")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString id = p.string("id");
          if (!p.ok())
            return p.error();
          if (!backend().store()->isOpen())
            return noStudy();
          return jsonStrings(dependants(id));
        });
  d.add({s("recipes.lines"),
         s("A recipe's settings in words, with whether each is fitted per "
           "case."),
         s("{ id: string }"), s("RecipeLine[]")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString id = p.string("id");
          if (!p.ok())
            return p.error();
          if (!backend().store()->isOpen())
            return noStudy();
          if (!backend().store()->study().findRecipe(id))
            return Result::fail(errors::kNotFound,
                                tr("The study has no recipe %1.").arg(id),
                                {{s("id"), id}});
          QJsonArray out;
          for (const RecipeLine &l : recipeLines(id))
            out.append(l.toJson());
          return out;
        });
  d.add({s("recipes.sensorChoices"),
         s("The sensors a features recipe's channels setting can name, from "
           "the scanned waveforms of the cases' stations."),
         s("{}"), s("string[]")},
        [this](const QJsonObject &) -> Result {
          if (!backend().store()->isOpen())
            return noStudy();
          return jsonStrings(sensorChoices());
        });

  // ---- the matrix
  d.add({s("runs.matrix"),
         s("Every recipe on every row the filter shows, as last read from "
           "disk, with what goes on in each cell."),
         s("{}"), s("RunsMatrix")},
        [this](const QJsonObject &) -> Result {
          if (!backend().store()->isOpen())
            return noStudy();
          return matrixJson();
        });
  d.add({s("runs.setFilter"),
         s("Which rows the matrix shows: those whose case name or station "
           "contains text, of the kind show says."),
         s("{ text?: string; show?: RunsShow }"), s("RunsMatrix")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString text = p.string("text", filterText_);
          const QString show = p.string("show", showName(show_));
          const std::optional<RunsShow> which = showFromName(show);
          if (!which)
            p.invalid("show", tr("not one of all, attention, notDone, going"));
          if (!p.ok())
            return p.error();
          setFilter(text, *which);
          if (!backend().store()->isOpen())
            return noStudy();
          return matrixJson();
        });
  d.add({s("runs.refresh"),
         s("Reads every cell from disk again (runs.changed follows)."), s("{}"),
         s("null")},
        [this](const QJsonObject &) {
          refresh();
          return Result();
        });
  d.add({s("runs.cell"),
         s("One cell, also of a row the filter hides: its state, why, log, "
           "folder and what can be done with it."),
         s("RunsCellRef"), s("RunsCellInfo")},
        [this](const QJsonObject &params) -> Result {
          RunsCellRef ref;
          Error e;
          if (!RunsCellRef::fromJson(params, &ref, &e))
            return e;
          if (!backend().store()->isOpen())
            return noStudy();
          const std::optional<RunsCellInfo> info = cellInfo(ref);
          if (!info)
            return Result::fail(errors::kNotFound,
                                tr("The study has no such case or recipe."),
                                ref.toJson());
          return info->toJson();
        });

  // ---- the queue
  d.add({s("runs.status"), s("The queue and the runs, in numbers."), s("{}"),
         s("RunsStatus")},
        [this](const QJsonObject &) { return Result(status().toJson()); });
  d.add({s("runs.queued"), s("The cells in the queue, next first."), s("{}"),
         s("RunsCellRef[]")},
        [this](const QJsonObject &) {
          QJsonArray out;
          for (const RunsCellRef &r : queuedCells())
            out.append(r.toJson());
          return Result(out);
        });
  const auto readOptions = [](Params &p) {
    RunsQueueOptions o;
    o.fresh = p.boolean("fresh", false);
    o.bulk = p.boolean("bulk", false);
    o.confirmed = p.boolean("confirmed", false);
    o.littleSpaceOk = p.boolean("littleSpaceOk", false);
    return o;
  };
  d.add({s("runs.queue"),
         s("Queues the cells that can run of those given (not those that "
           "wait for something, run or are queued). Asks first through "
           "runs.confirm (bulk: several asked for as a group) or "
           "runs.confirmAgain (one with a finished run), answered by "
           "confirmed: true; runs.littleSpace, answered by littleSpaceOk: "
           "true. Refused with runs.locked, runs.nothingToRun, "
           "runs.noSpace."),
         s("{ cells: RunsCellRef[]; fresh?: boolean; bulk?: boolean; "
           "confirmed?: boolean; littleSpaceOk?: boolean }"),
         s("{ queued: number }")},
        [this, readOptions](const QJsonObject &params) -> Result {
          Params p(params);
          const QJsonArray list = p.array("cells");
          const RunsQueueOptions o = readOptions(p);
          if (!p.ok())
            return p.error();
          QList<RunsCellRef> cells;
          for (const QJsonValue &v : list) {
            RunsCellRef r;
            Error e;
            if (!v.isObject() || !RunsCellRef::fromJson(v.toObject(), &r, &e))
              return Result::fail(errors::kInvalidParams,
                                  tr("cells: each is a RunsCellRef"),
                                  {{s("param"), s("cells")}});
            cells << r;
          }
          Error e;
          const int n = queue(cells, o, &e);
          if (!e.code.isEmpty())
            return e;
          return QJsonObject{{s("queued"), n}};
        });
  d.add({s("runs.queueMissing"),
         s("\"Run missing and stale\": a batch of the shown rows' missing, "
           "stale and failed cells, which also takes those that become "
           "runnable on its way. Refused with runs.locked, runs.noSpace, "
           "runs.littleSpace (answered by littleSpaceOk: true)."),
         s("{ littleSpaceOk?: boolean }"), s("RunsStatus")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const bool little = p.boolean("littleSpaceOk", false);
          if (!p.ok())
            return p.error();
          Error e;
          if (!queueMissing(little, &e))
            return e;
          return status().toJson();
        });
  d.add({s("runs.queueRecipe"),
         s("A step's \"Run\": queues the missing, stale and failed cells of "
           "a recipe on every row of the study, of a case, or of one row "
           "(whatever the filter shows), with the questions of runs.queue."),
         s("{ recipeId: string; caseId?: string; station?: string; "
           "confirmed?: boolean; littleSpaceOk?: boolean }"),
         s("{ queued: number }")},
        [this, readOptions](const QJsonObject &params) -> Result {
          Params p(params);
          const QString recipe = p.string("recipeId");
          const QString caseId = p.string("caseId", QString());
          const QString station = p.string("station", QString());
          const RunsQueueOptions o = readOptions(p);
          if (!p.ok())
            return p.error();
          Error e;
          const int n = queueRecipe(recipe, caseId, station, o, &e);
          if (!e.code.isEmpty())
            return e;
          return QJsonObject{{s("queued"), n}};
        });
  d.add({s("runs.stop"),
         s("Stops these cells' runs or takes them out of the queue; the "
           "other runs and the queue go on."),
         s("{ cells: RunsCellRef[] }"), s("null")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QJsonArray list = p.array("cells");
          if (!p.ok())
            return p.error();
          QList<RunsCellRef> cells;
          for (const QJsonValue &v : list) {
            RunsCellRef r;
            if (!v.isObject() ||
                !RunsCellRef::fromJson(v.toObject(), &r, nullptr))
              return Result::fail(errors::kInvalidParams,
                                  tr("cells: each is a RunsCellRef"),
                                  {{s("param"), s("cells")}});
            cells << r;
          }
          stop(cells);
          return {};
        });
  d.add({s("runs.stopAll"),
         s("Stops every run started here and empties the queue; the waiting "
           "cells are what they were before."),
         s("{}"), s("null")},
        [this](const QJsonObject &) {
          stopAll();
          return Result();
        });

  // ---- what ran
  d.add({s("runs.activity"),
         s("Every attempt the run folders know of, latest first."), s("{}"),
         s("RunsActivity[]")},
        [this](const QJsonObject &) -> Result {
          if (!backend().store()->isOpen())
            return noStudy();
          QJsonArray out;
          for (const study::Activity &a : activity())
            out.append(activityJson(a));
          return out;
        });
  d.add({s("runs.log"),
         s("A cell's log (the running one's as it is written) from byte "
           "from on."),
         s("{ caseId: string; station?: string; recipeId: string; from?: "
           "number }"),
         s("RunsLogChunk")},
        [this](const QJsonObject &params) -> Result {
          RunsCellRef ref;
          Error e;
          if (!RunsCellRef::fromJson(params, &ref, &e))
            return e;
          Params p(params);
          const double from = p.number("from", 0);
          if (!p.ok())
            return p.error();
          if (!backend().store()->isOpen())
            return noStudy();
          const std::optional<RunsCellInfo> info = cellInfo(ref);
          if (!info)
            return Result::fail(errors::kNotFound,
                                tr("The study has no such case or recipe."),
                                ref.toJson());
          if (info->log.isEmpty())
            return Result::fail(errors::kNotFound,
                                tr("This cell has no log yet."), ref.toJson());
          return readLog(info->log, qint64(from)).toJson();
        });

  reload(); // the cells of a study already open
}

// ------------------------------------------------------------------ recipes

std::optional<Recipe> RunsService::draftRecipe(const QString &tool,
                                               bool *needsFeatures,
                                               Error *error) const {
  if (!backend().store()->isOpen()) {
    if (error)
      *error = noStudy().error();
    return std::nullopt;
  }
  if (!study::recipeTools().contains(tool)) {
    if (error)
      *error = Error{s("recipes.unknownTool"),
                     tr("There is no tool %1.").arg(tool),
                     {{s("tool"), tool}}};
    return std::nullopt;
  }
  QString features;
  for (const Recipe &o : backend().store()->study().recipes)
    if (o.tool == study::kToolFeatures) {
      features = o.id;
      break;
    }
  Recipe r = study::defaultRecipe(tool);
  if (tool == study::kToolClassification)
    r.settings.insert(kFeaturesKey, features);
  if (needsFeatures)
    *needsFeatures = tool == study::kToolClassification && features.isEmpty();
  return r;
}

QString RunsService::addRecipe(const Recipe &r, Error *error) {
  study::StudyStore *st = backend().store();
  if (!st->isOpen()) {
    if (error)
      *error = noStudy().error();
    return {};
  }
  if (!study::recipeTools().contains(r.tool)) {
    if (error)
      *error = Error{s("recipes.unknownTool"),
                     tr("There is no tool %1.").arg(r.tool),
                     {{s("tool"), r.tool}}};
    return {};
  }
  Recipe made = r;
  made.revision = 1;
  if (made.name.trimmed().isEmpty())
    made.name = study::defaultRecipe(r.tool).name;
  QString why;
  if (!st->update(
          [&made](Study &s) {
            made.id = s.freeRecipeId(made.name);
            s.recipes << made;
          },
          &why)) {
    if (error)
      *error = failed(why);
    return {};
  }
  return made.id;
}

namespace {
// `edited` as it would be saved over `original`: its name when it has one,
// its settings of their old kinds, the revision raised when one changed.
// False with the setting's key when one is not a setting of the recipe or
// not of its kind.
bool nextRecipe(const Recipe &original, const Recipe &edited, Recipe *out,
                QString *badKey) {
  Recipe next = original;
  if (!edited.name.trimmed().isEmpty())
    next.name = edited.name.trimmed();
  for (auto it = edited.settings.cbegin(); it != edited.settings.cend(); ++it) {
    QVariant value;
    if (!original.settings.contains(it.key()) ||
        !RunsService::coerceSetting(original.settings.value(it.key()),
                                    it.value(), &value)) {
      *badKey = it.key();
      return false;
    }
    next.settings.insert(it.key(), value);
  }
  next.revision = next.settings != original.settings ? original.revision + 1
                                                     : original.revision;
  *out = next;
  return true;
}

void replaceRecipe(Study &st, const Recipe &r) {
  for (Recipe &o : st.recipes)
    if (o.id == r.id)
      o = r;
}
} // namespace

int RunsService::staleAfter(const Recipe &edited) const {
  const study::StudyStore *st = backend().store();
  if (!st->isOpen())
    return 0;
  const Recipe *original = st->study().findRecipe(edited.id);
  Recipe next;
  QString bad;
  if (!original || !nextRecipe(*original, edited, &next, &bad) ||
      next.revision == original->revision)
    return 0;
  Study after = st->study();
  replaceRecipe(after, next);
  return study::runsMadeStale(st->study(), after);
}

bool RunsService::updateRecipe(const Recipe &edited, bool confirmStale,
                               int *madeStale, Error *error) {
  study::StudyStore *st = backend().store();
  if (madeStale)
    *madeStale = 0;
  if (!st->isOpen()) {
    if (error)
      *error = noStudy().error();
    return false;
  }
  const Recipe *original = st->study().findRecipe(edited.id);
  if (!original) {
    if (error)
      *error = Error{errors::kNotFound,
                     tr("The study has no recipe %1.").arg(edited.id),
                     {{s("id"), edited.id}}};
    return false;
  }
  Recipe next;
  QString bad;
  if (!nextRecipe(*original, edited, &next, &bad)) {
    if (error)
      *error = Error{s("recipes.invalidSetting"),
                     tr("%1: not a setting of this tool, or not the kind of "
                        "value it takes.")
                         .arg(bad),
                     {{s("key"), bad}}};
    return false;
  }
  // A changed setting makes finished runs stale: how many is said, and
  // asked about.
  const int stale = staleAfter(edited);
  if (madeStale)
    *madeStale = stale;
  if (stale > 0 && !confirmStale) {
    if (error)
      *error = Error{
          s("recipes.makesStale"),
          tr("Changing a setting of \"%1\" makes %n finished run(s) stale "
             "(its own, and those that build on them). They stay on disk "
             "until they are run again.\n\nSave the change?",
             nullptr, stale)
              .arg(next.name),
          {{s("count"), stale}}};
    return false;
  }
  QString why;
  if (!st->update([&next](Study &s) { replaceRecipe(s, next); }, &why)) {
    if (error)
      *error = failed(why);
    return false;
  }
  return true;
}

bool RunsService::renameRecipe(const QString &id, const QString &name,
                               Error *error) {
  study::StudyStore *st = backend().store();
  if (!st->isOpen()) {
    if (error)
      *error = noStudy().error();
    return false;
  }
  if (!st->study().findRecipe(id)) {
    if (error)
      *error = Error{errors::kNotFound,
                     tr("The study has no recipe %1.").arg(id),
                     {{s("id"), id}}};
    return false;
  }
  const QString n = name.trimmed();
  if (n.isEmpty()) {
    if (error)
      *error = Error{
          errors::kInvalidParams, tr("name: empty"), {{s("param"), s("name")}}};
    return false;
  }
  QString why;
  if (!st->update(
          [&id, &n](Study &s) {
            for (Recipe &r : s.recipes)
              if (r.id == id)
                r.name = n;
          },
          &why)) {
    if (error)
      *error = failed(why);
    return false;
  }
  return true;
}

QString RunsService::duplicateRecipe(const QString &id, const QString &name,
                                     Error *error) {
  study::StudyStore *st = backend().store();
  if (!st->isOpen()) {
    if (error)
      *error = noStudy().error();
    return {};
  }
  const Recipe *original = st->study().findRecipe(id);
  if (!original) {
    if (error)
      *error = Error{errors::kNotFound,
                     tr("The study has no recipe %1.").arg(id),
                     {{s("id"), id}}};
    return {};
  }
  const QString n = name.trimmed();
  if (n.isEmpty()) {
    if (error)
      *error = Error{
          errors::kInvalidParams, tr("name: empty"), {{s("param"), s("name")}}};
    return {};
  }
  Recipe copy = *original;
  copy.name = n;
  copy.revision = 1; // a new recipe: nothing has been run with it
  QString why;
  if (!st->update(
          [&copy](Study &s) {
            copy.id = s.freeRecipeId(copy.name);
            s.recipes << copy;
          },
          &why)) {
    if (error)
      *error = failed(why);
    return {};
  }
  return copy.id;
}

bool RunsService::removeRecipe(const QString &id, Error *error) {
  study::StudyStore *st = backend().store();
  if (!st->isOpen()) {
    if (error)
      *error = noStudy().error();
    return false;
  }
  if (!st->study().findRecipe(id)) {
    if (error)
      *error = Error{errors::kNotFound,
                     tr("The study has no recipe %1.").arg(id),
                     {{s("id"), id}}};
    return false;
  }
  QString why;
  if (!st->update(
          [&id](Study &s) {
            s.recipes.removeIf([&id](const Recipe &r) { return r.id == id; });
          },
          &why)) {
    if (error)
      *error = failed(why);
    return false;
  }
  return true;
}

QStringList RunsService::dependants(const QString &id) const {
  QStringList out;
  if (!backend().store()->isOpen())
    return out;
  for (const Recipe &r : backend().store()->study().recipes)
    if (r.tool == study::kToolClassification &&
        r.settings.value(kFeaturesKey).toString() == id)
      out << r.name;
  return out;
}

QList<RecipeLine> RunsService::recipeLines(const QString &id) const {
  QList<RecipeLine> lines;
  if (!backend().store()->isOpen())
    return lines;
  const Study &st = backend().store()->study();
  const Recipe *r = st.findRecipe(id);
  if (!r)
    return lines;
  for (auto it = r->settings.begin(); it != r->settings.end(); ++it) {
    QString value = settingText(it.value());
    if (r->tool == study::kToolClassification && it.key() == kFeaturesKey) {
      // The recipe by its name, not its id.
      const Recipe *f = st.findRecipe(it.value().toString());
      value =
          f ? f->name
          : it.value().toString().isEmpty()
              ? tr("⚠  none chosen")
              : tr("⚠  %1 (no longer in the study)").arg(it.value().toString());
    }
    if (r->tool == study::kToolFeatures && it.key() == kConfigKey &&
        it.value().toString().trimmed().isEmpty())
      value = tr("the defaults");
    lines << RecipeLine{it.key(), value, fittedPerCase(*r, it.key())};
  }
  if (r->tool == study::kToolFeatures) {
    // Said outright: which catalog the calibration reads.
    const QString own = study::calibrationOverride(*r);
    lines << RecipeLine{QStringLiteral("calibration catalog"),
                        own.isEmpty() ? tr("the study's")
                                      : tr("⚠  the configuration's own: %1")
                                            .arg(QDir::toNativeSeparators(own)),
                        false};
  }
  for (const QString &f : r->fitted)
    if (!r->settings.contains(f))
      lines << RecipeLine{f, QStringLiteral("–"), true};
  return lines;
}

QStringList RunsService::sensorChoices() const {
  if (!backend().store()->isOpen())
    return {};
  return study::sensorChoices(backend().store()->study());
}

QString RunsService::settingText(const QVariant &v) {
  switch (v.metaType().id()) {
  case QMetaType::Bool:
    return v.toBool() ? QStringLiteral("true") : QStringLiteral("false");
  case QMetaType::QVariantList:
  case QMetaType::QStringList: {
    QStringList parts;
    for (const QVariant &e : v.toList())
      parts << settingText(e);
    return parts.join(QStringLiteral(", "));
  }
  case QMetaType::Double:
    return QString::number(v.toDouble(), 'g', 10);
  default:
    break;
  }
  const QString text = v.toString();
  const qsizetype lines = text.count(QLatin1Char('\n')) + 1;
  if (lines > 1 || text.size() > 80)
    return tr("(text, %n line(s))", nullptr, int(lines));
  return text;
}

bool RunsService::isLongText(const QVariant &v) {
  if (v.metaType().id() != QMetaType::QString)
    return false;
  const QString text = v.toString();
  return text.contains(QLatin1Char('\n')) || text.size() > 80;
}

QVariant RunsService::parseSetting(const QVariant &old, const QString &text,
                                   bool *ok) {
  *ok = true;
  const QString t = text.trimmed();
  switch (old.metaType().id()) {
  case QMetaType::Bool: {
    const QString l = t.toLower();
    if (l == QLatin1String("true") || l == QLatin1String("yes") ||
        l == QLatin1String("1"))
      return true;
    if (l == QLatin1String("false") || l == QLatin1String("no") ||
        l == QLatin1String("0"))
      return false;
    *ok = false;
    return old;
  }
  case QMetaType::Int:
  case QMetaType::LongLong: {
    const qlonglong v = t.toLongLong(ok);
    return *ok ? QVariant(v) : old;
  }
  case QMetaType::Double: {
    const double v = t.toDouble(ok);
    return *ok ? QVariant(v) : old;
  }
  case QMetaType::QVariantList:
  case QMetaType::QStringList: {
    QVariantList list;
    for (const QString &part : t.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
      const QString p = part.trimmed();
      bool isInt = false, isDouble = false;
      const qlonglong i = p.toLongLong(&isInt);
      const double d = p.toDouble(&isDouble);
      if (isInt)
        list << i;
      else if (isDouble)
        list << d;
      else
        list << p;
    }
    return list;
  }
  default:
    return t;
  }
}

bool RunsService::coerceSetting(const QVariant &old, const QVariant &value,
                                QVariant *out) {
  const int was = old.metaType().id(), is = value.metaType().id();
  const auto integral = [](int id) {
    return id == QMetaType::Int || id == QMetaType::LongLong ||
           id == QMetaType::UInt || id == QMetaType::ULongLong;
  };
  switch (was) {
  case QMetaType::Bool:
    if (is != QMetaType::Bool)
      return false;
    *out = value;
    return true;
  case QMetaType::Int:
  case QMetaType::LongLong:
    if (integral(is)) {
      *out = value;
      return true;
    }
    if (is == QMetaType::Double) {
      // JSON has one kind of number: a whole one is taken as an integer.
      const double d = value.toDouble();
      if (d != std::floor(d) || !std::isfinite(d))
        return false;
      *out = QVariant(qlonglong(d));
      return true;
    }
    return false;
  case QMetaType::Double:
    if (is != QMetaType::Double && !integral(is))
      return false;
    *out = QVariant(value.toDouble());
    return true;
  case QMetaType::QVariantList:
  case QMetaType::QStringList:
    if (is != QMetaType::QVariantList && is != QMetaType::QStringList)
      return false;
    *out = value;
    return true;
  case QMetaType::QString:
    if (is != QMetaType::QString)
      return false;
    *out = value;
    return true;
  default:
    *out = value;
    return true;
  }
}

QString RunsService::withStudyCatalog(const QString &configJson) {
  QJsonObject o = QJsonDocument::fromJson(configJson.toUtf8()).object();
  QJsonObject cal = o.value(QStringLiteral("chaos_calibration")).toObject();
  if (cal.value(QStringLiteral("catalog")).toString().isEmpty())
    return configJson;
  cal.insert(QStringLiteral("catalog"), QString());
  o.insert(QStringLiteral("chaos_calibration"), cal);
  return QString::fromUtf8(QJsonDocument(o).toJson());
}

bool RunsService::fittedPerCase(const Recipe &r, const QString &key) {
  if (key == QLatin1String("mc"))
    return r.settings.value(QStringLiteral("estimate_mc")).toBool();
  return r.fitted.contains(key);
}

// ------------------------------------------------------------------ matrix

QString RunsService::key(const QString &caseId, const QString &station,
                         const QString &recipeId) {
  return caseId + QLatin1Char('|') + station + QLatin1Char('|') + recipeId;
}

bool RunsService::busy(const QString &k) const {
  if (const auto it = running_.constFind(k);
      it != running_.constEnd() && jobGoing(it.value()))
    return true;
  const auto it = working_.constFind(k);
  return it != working_.constEnd() && it.value()->load();
}

const Cell *RunsService::cellAt(int row, int column) const {
  if (row < 0 || row >= cells_.size() || column < 0 ||
      column >= cells_[row].size())
    return nullptr;
  return &cells_[row][column];
}

RunsCellRef RunsService::refAt(int row, int column) const {
  if (row < 0 || row >= rows_.size() || !backend().store()->isOpen())
    return {};
  const Study &st = backend().store()->study();
  if (column < 0 || column >= st.recipes.size())
    return {};
  return {rows_[row].caseId, rows_[row].station, st.recipes[column].id};
}

QString RunsService::keyAt(int row, int column) const {
  const RunsCellRef r = refAt(row, column);
  if (r.recipeId.isEmpty())
    return {};
  const Recipe *rec = backend().store()->study().findRecipe(r.recipeId);
  return key(r.caseId,
             rec && study::perStation(rec->tool) ? r.station : QString(),
             r.recipeId);
}

RunsLive RunsService::liveOf(const QString &caseId, const QString &station,
                             const Recipe &r, const Cell *cell) const {
  RunsLive m;
  const QString k =
      key(caseId, study::perStation(r.tool) ? station : QString(), r.id);
  const QStringList places = queued();
  if (const QPointer<Job> job = running_.value(k); jobGoing(job)) {
    m.running = true;
    m.jobId = job->id();
  } else if (const int at = int(places.indexOf(k)); at >= 0) {
    m.queued = true;
    m.place = at + 1;
  } else if (runAll_ && cell && cell->state == CellState::Blocked &&
             cell->fix == study::Fix::RunFirst && backend().store()->isOpen()) {
    // In a batch, a classification follows its features by itself: it is
    // in the queue too, behind the cell it stands on.
    const Recipe *f = backend().store()->study().findRecipe(
        r.settings.value(kFeaturesKey).toString());
    const QString up = f ? key(caseId, station, f->id) : QString();
    if (f && (places.contains(up) || busy(up)))
      m.waitsFor = station.isEmpty()
                       ? f->name
                       : f->name + QStringLiteral(" · ") + station;
  }
  return m;
}

RunsLive RunsService::liveAt(int row, int column) const {
  if (row < 0 || row >= rows_.size() || !backend().store()->isOpen())
    return {};
  const Study &st = backend().store()->study();
  if (column < 0 || column >= st.recipes.size())
    return {};
  return liveOf(rows_[row].caseId, rows_[row].station, st.recipes[column],
                cellAt(row, column));
}

std::optional<RunsCellInfo>
RunsService::cellInfo(const RunsCellRef &ref) const {
  const study::StudyStore *store = backend().store();
  if (!store->isOpen())
    return std::nullopt;
  const Study &st = store->study();
  const Case *c = st.findCase(ref.caseId);
  const Recipe *r = st.findRecipe(ref.recipeId);
  if (!c || !r)
    return std::nullopt;
  RunsCellInfo info;
  info.ref = ref;
  info.key =
      key(c->id, study::perStation(r->tool) ? ref.station : QString(), r->id);
  // As read with the matrix when the row is shown; else from disk now.
  const Cell *kept = nullptr;
  const int column = int(std::distance(
      st.recipes.cbegin(),
      std::find_if(st.recipes.cbegin(), st.recipes.cend(),
                   [&ref](const Recipe &o) { return o.id == ref.recipeId; })));
  for (int i = 0; i < int(rows_.size()) && !kept; ++i)
    if (rows_[i].caseId == ref.caseId && rows_[i].station == ref.station)
      kept = cellAt(i, column);
  info.cell = kept ? *kept : study::cellOf(st, *c, ref.station, *r);
  const Cell &cell = info.cell;
  info.live = liveOf(c->id, ref.station, *r, &cell);
  const bool running = info.live.running, queued = info.live.queued;
  info.log = cell.log;
  if (running) // a running cell writes its log in its working folder
    info.log = QDir(study::runTmpDir(cell.dir)).filePath(study::kRunLogName);
  if (!cell.dir.isEmpty() && QDir(cell.dir).exists())
    info.folder = cell.dir;
  else if (!cell.dir.isEmpty() && QDir(study::runFailedDir(cell.dir)).exists())
    info.folder = study::runFailedDir(cell.dir); // what the failed run left
  if (r->tool == study::kToolClassification)
    info.upstream = r->settings.value(kFeaturesKey).toString();
  const bool canStart = cell.state != CellState::Blocked &&
                        cell.state != CellState::NotApplicable &&
                        !busy(info.key);
  info.runnable = canStart && !queued;
  info.canRun = queued || running || canStart;
  if (!lockProblem().isEmpty()) // looking is allowed, running is not
    info.canRun = queued || running;
  info.recalibrate = r->tool == study::kToolFeatures && !cell.dir.isEmpty() &&
                     !QDir(study::runCalibrationDir(cell.dir))
                          .entryList({QStringLiteral("*.json")}, QDir::Files)
                          .isEmpty();
  return info;
}

QJsonObject RunsService::matrixJson() const {
  QJsonArray rows, cells, recipes;
  for (const RunsRow &r : rows_)
    rows.append(r.toJson());
  if (backend().store()->isOpen())
    for (const Recipe &r : backend().store()->study().recipes)
      recipes.append(r.id);
  for (int i = 0; i < int(rows_.size()); ++i) {
    QJsonArray line;
    for (int j = 0; j < int(recipes.size()); ++j) {
      const Cell *c = cellAt(i, j);
      const Cell none;
      const Cell &cell = c ? *c : none;
      line.append(QJsonObject{{s("state"), name(cell.state)},
                              {s("why"), cell.why},
                              {s("fix"), name(cell.fix)},
                              {s("warnings"), jsonStrings(cell.warnings)},
                              {s("live"), liveAt(i, j).toJson()}});
    }
    cells.append(line);
  }
  return {{s("rows"), rows},
          {s("allRows"), allRows_},
          {s("recipes"), recipes},
          {s("cells"), cells},
          {s("filter"), QJsonObject{{s("text"), filterText_},
                                    {s("show"), showName(show_)}}}};
}

void RunsService::setFilter(const QString &text, RunsShow show) {
  filterText_ = text;
  show_ = show;
  reload();
}

void RunsService::refresh() { reload(); }

void RunsService::prune() {
  // Jobs that have ended leave the running set; workers that are out leave
  // the working set.
  for (auto it = running_.begin(); it != running_.end();)
    it = jobGoing(it.value()) ? std::next(it) : running_.erase(it);
  for (auto it = working_.begin(); it != working_.end();)
    it = it.value()->load() ? std::next(it) : working_.erase(it);
}

void RunsService::reload() {
  prune();
  rows_.clear();
  cells_.clear();
  allRows_ = 0;
  const study::StudyStore *store = backend().store();
  if (!store->isOpen()) {
    // The study was closed: what waited for it does not wait any more.
    queue_.clear();
    runAll_ = false;
    syncLive();
    emit changed();
    emitEvent(s("runs.changed"));
    announceQueue();
    return;
  }
  const Study &st = store->study();
  const QString needle = filterText_.trimmed();
  const QStringList places = queued();
  for (const Case &c : st.cases) {
    QList<RunsRow> rows;
    if (c.stations.isEmpty())
      rows << RunsRow{c.id, QString()};
    for (const study::StationRef &sr : c.stations)
      rows << RunsRow{c.id, sr.code};
    for (const RunsRow &row : std::as_const(rows)) {
      ++allRows_;
      if (!needle.isEmpty() && !c.name.contains(needle, Qt::CaseInsensitive) &&
          !row.station.contains(needle, Qt::CaseInsensitive))
        continue;
      QList<Cell> line;
      bool attention = false, notDone = false, isGoing = false;
      for (const Recipe &r : st.recipes) {
        const Cell cell = study::cellOf(st, c, row.station, r);
        attention = attention || cell.state == CellState::Failed ||
                    cell.state == CellState::Blocked;
        notDone = notDone || (cell.state != CellState::Done &&
                              cell.state != CellState::NotApplicable);
        const QString k = key(
            c.id, study::perStation(r.tool) ? row.station : QString(), r.id);
        isGoing = isGoing || busy(k) || places.contains(k);
        line << cell;
      }
      if ((show_ == RunsShow::Attention && !attention) ||
          (show_ == RunsShow::NotDone && !notDone) ||
          (show_ == RunsShow::Going && !isGoing))
        continue;
      rows_ << row;
      cells_ << line;
    }
  }
  syncLive();
  emit changed();
  emitEvent(s("runs.changed"));
}

QList<QPair<RunsRow, QString>> RunsService::runnable() const {
  QList<QPair<RunsRow, QString>> out;
  if (!backend().store()->isOpen())
    return out;
  const Study &st = backend().store()->study();
  const QStringList places = queued();
  QSet<QString> seen; // a per-case tool appears on every station row once
  for (int i = 0; i < int(rows_.size()); ++i)
    for (int j = 0; j < int(st.recipes.size()); ++j) {
      const Cell *cell = cellAt(i, j);
      if (!cell)
        continue;
      const QString k = keyAt(i, j);
      if (seen.contains(k) || busy(k) || places.contains(k))
        continue;
      seen.insert(k);
      if (cell->state == CellState::Missing ||
          cell->state == CellState::Stale || cell->state == CellState::Failed)
        out << qMakePair(rows_[i], st.recipes[j].id);
    }
  return out;
}

// ------------------------------------------------------------------- queue

int RunsService::atOnce() const {
  const QSettings *set = backend().qsettings();
  const int n = set ? set->value(QLatin1String(defaults::kRunsAtOnceSetting),
                                 defaults::kRunsAtOnce)
                          .toInt()
                    : defaults::kRunsAtOnce;
  return std::clamp(n, 1, 16);
}

QString RunsService::lockProblem() const {
  const study::StudyStore *st = backend().store();
  if (!st->isOpen() || st->holdsLock())
    return {};
  return tr("⚠  Nothing can be run into this study now: its folder is not "
            "held by this window. Either the folder cannot be written "
            "(read-only media, a drive that is full or was unplugged), or "
            "the study is open in another window, which is where runs are "
            "started. Results that are there can still be looked at.");
}

int RunsService::going() const {
  int n = int(queue_.size());
  for (auto it = running_.cbegin(); it != running_.cend(); ++it)
    n += jobGoing(it.value()) ? 1 : 0;
  return n;
}

QStringList RunsService::queued() const {
  QStringList keys;
  for (const Queued &q : queue_)
    keys << q.key;
  return keys;
}

QList<RunsCellRef> RunsService::queuedCells() const {
  QList<RunsCellRef> out;
  for (const Queued &q : queue_)
    out << RunsCellRef{q.row.caseId, q.row.station, q.recipeId};
  return out;
}

int RunsService::waiting() const {
  int follow = 0;
  if (runAll_)
    for (int i = 0; i < int(rows_.size()); ++i)
      for (int j = 0; j < int(cells_.value(i).size()); ++j)
        follow += liveAt(i, j).waitsFor.isEmpty() ? 0 : 1;
  return int(queue_.size()) + follow;
}

RunsStatus RunsService::status() const {
  RunsStatus st;
  st.open = backend().store()->isOpen();
  st.locked = lockProblem();
  for (auto it = running_.cbegin(); it != running_.cend(); ++it)
    st.running += jobGoing(it.value()) ? 1 : 0;
  st.queued = waiting();
  st.queueLength = int(queue_.size());
  st.atOnce = atOnce();
  st.runnable = int(runnable().size());
  st.batch = runAll_;
  st.batchStarted = batchStarted_;
  st.batchDone = batchDone_;
  st.batchAsked = batchAsked_;
  st.batchMs = batchMs_;
  st.note = note_;
  return st;
}

void RunsService::announceQueue() {
  syncLive();
  emit queueChanged();
  emitEvent(s("runs.queueChanged"), {{s("status"), status().toJson()}});
}

QString RunsService::dirOf(const QString &k) const {
  if (!backend().store()->isOpen())
    return {};
  const Study &st = backend().store()->study();
  const QStringList parts = k.split(QLatin1Char('|'));
  if (parts.size() != 3)
    return {};
  const Case *c = st.findCase(parts[0]);
  const Recipe *r = st.findRecipe(parts[2]);
  return c && r ? study::runDir(st, *c, parts[1], *r) : QString();
}

void RunsService::syncLive() {
  // The folders of the cells that are running, winding down or queued: not
  // to be taken for leftovers by "Study on disk".
  QSet<QString> now;
  const auto take = [this, &now](const QString &k) {
    const QString dir = dirOf(k);
    if (!dir.isEmpty())
      now.insert(dir);
  };
  for (auto it = running_.constBegin(); it != running_.constEnd(); ++it)
    if (jobGoing(it.value()))
      take(it.key());
  for (auto it = working_.constBegin(); it != working_.constEnd(); ++it)
    if (it.value()->load())
      take(it.key());
  for (const Queued &q : std::as_const(queue_))
    take(q.key);
  for (const QString &dir : std::as_const(now))
    if (!live_.contains(dir))
      study::LiveRuns::enter(dir);
  for (const QString &dir : std::as_const(live_))
    if (!now.contains(dir))
      study::LiveRuns::leave(dir);
  live_ = now;
}

int RunsService::queue(const QList<RunsCellRef> &asked,
                       const RunsQueueOptions &options, Error *error) {
  const auto fail = [error](Error e) {
    if (error)
      *error = std::move(e);
    return 0;
  };
  study::StudyStore *store = backend().store();
  if (!store->isOpen())
    return fail(noStudy().error());
  if (const QString locked = lockProblem(); !locked.isEmpty())
    return fail(Error{s("runs.locked"), locked, {}});
  const Study &st = store->study();
  // What of it can run: not a cell that waits for something, is running or
  // queued already, or does not apply; a per-case tool once.
  QList<QPair<RunsRow, QString>> wants;
  QSet<QString> seen;
  int again = 0;
  QString oneName, oneCase;
  const QStringList places = queued();
  for (const RunsCellRef &w : asked) {
    const Recipe *r = st.findRecipe(w.recipeId);
    const Case *c = st.findCase(w.caseId);
    if (!r || !c)
      continue;
    const QString k =
        key(c->id, study::perStation(r->tool) ? w.station : QString(), r->id);
    if (seen.contains(k) || busy(k) || places.contains(k))
      continue;
    const Cell cell = study::cellOf(st, *c, w.station, *r);
    if (cell.state == CellState::Blocked ||
        cell.state == CellState::NotApplicable)
      continue;
    seen.insert(k);
    wants << qMakePair(RunsRow{w.caseId, w.station}, w.recipeId);
    if (cell.state == CellState::Done) {
      ++again;
      oneName = r->name;
      oneCase = c->name;
    }
  }
  if (wants.isEmpty()) {
    const QString none =
        tr("None of those cells can be run now: they are running, queued, "
           "or waiting for something.");
    if (options.bulk) {
      note_ = none;
      announceQueue();
    }
    return fail(Error{s("runs.nothingToRun"), none, {}});
  }
  if (!note_.isEmpty()) {
    note_.clear();
    announceQueue();
  }
  if (!options.bulk && again == 1 && !options.confirmed)
    return fail(Error{
        s("runs.confirmAgain"),
        tr("\"%1\" already has a finished run on %2. Run it again?\n\nThe "
           "finished results stay as they are until the new run has "
           "succeeded; a run that is stopped or fails leaves them "
           "untouched.")
            .arg(oneName, oneCase),
        {{s("recipe"), oneName}, {s("case"), oneCase}}});
  if (options.bulk && !options.confirmed) {
    // A group is confirmed with its count, and with what it will take.
    QList<qint64> needs;
    for (const auto &w : std::as_const(wants))
      needs << study::tempSpaceFor(st, *st.findCase(w.first.caseId),
                                   w.first.station, *st.findRecipe(w.second))
                   .bytes;
    const qint64 peak = study::peakNeed(needs, atOnce());
    QString text = tr("Run %n cell(s)?", nullptr, int(wants.size()));
    if (again > 0)
      text += QLatin1Char(' ') +
              tr("%n of them already have a finished run and are run again; "
                 "their results stay as they are until the new run has "
                 "succeeded.",
                 nullptr, again);
    text += QStringLiteral("\n\n") +
            tr("%1 run at a time; the others wait in the queue.").arg(atOnce());
    if (peak > 0)
      text += QLatin1Char(' ') +
              tr("While they run they need about %1 of temporary space for "
                 "unpacked archives.")
                  .arg(bytesText(peak));
    return fail(Error{s("runs.confirm"),
                      text,
                      {{s("count"), int(wants.size())},
                       {s("again"), again},
                       {s("peakBytes"), double(peak)},
                       {s("atOnce"), atOnce()}}});
  }
  if (!spaceAllows(wants, options.littleSpaceOk, error))
    return 0;
  // Through the same queue as a batch: a cell asked for while every slot is
  // taken waits its turn instead of running beside the others.
  const int before = going();
  for (const auto &w : std::as_const(wants))
    if (const Recipe *r = st.findRecipe(w.second))
      enqueue(w.first, *r, options.fresh);
  pump();
  return std::max(0, going() - before);
}

bool RunsService::spaceAllows(const QList<QPair<RunsRow, QString>> &wants,
                              bool littleSpaceOk, Error *error) {
  if (!backend().store()->isOpen() || !freeSpace)
    return true;
  const Study &st = backend().store()->study();
  QList<qint64> needs;
  for (const auto &w : wants) {
    const Recipe *r = st.findRecipe(w.second);
    const Case *c = st.findCase(w.first.caseId);
    if (r && c)
      needs << study::tempSpaceFor(st, *c, w.first.station, *r).bytes;
  }
  const qint64 peak = study::peakNeed(needs, atOnce());
  if (peak <= 0)
    return true;
  const qint64 free = freeSpace(st.dir);
  if (free < 0)
    return true; // unknown: the run itself will say if the disk fills
  const QString figures =
      tr("needs about %1 of temporary space for unpacked archives, and %2 "
         "are free on the study's disk")
          .arg(bytesText(peak), bytesText(free));
  const QJsonObject details{{s("needBytes"), double(peak)},
                            {s("freeBytes"), double(free)}};
  if (peak > free) {
    // Clearly not enough: nothing is started.
    note_ = tr("⚠  Not started: this %1. Free some space (\"Study on disk…\" "
               "lists leftovers), or run fewer cells at a time.")
                .arg(figures);
    announceQueue();
    if (error)
      *error = Error{s("runs.noSpace"), note_, details};
    return false;
  }
  if (double(peak) > 0.8 * double(free) && !littleSpaceOk) {
    if (error)
      *error = Error{s("runs.littleSpace"),
                     tr("This %1. That leaves little room for the results "
                        "themselves.\n\nRun all the same?")
                         .arg(figures),
                     details};
    return false;
  }
  return true;
}

bool RunsService::queueMissing(bool littleSpaceOk, Error *error) {
  if (!backend().store()->isOpen()) {
    if (error)
      *error = noStudy().error();
    return false;
  }
  if (const QString locked = lockProblem(); !locked.isEmpty()) {
    if (error)
      *error = Error{s("runs.locked"), locked, {}};
    return false;
  }
  // Room for what the first runs unpack is looked at before anything starts.
  if (!spaceAllows(runnable(), littleSpaceOk, error))
    return false;
  attempted_.clear();
  runAll_ = true;
  batchStarted_ = QDateTime::currentDateTimeUtc();
  batchDone_ = batchAsked_ = 0;
  batchMs_ = 0;
  pump();
  return true;
}

int RunsService::queueRecipe(const QString &recipeId, const QString &caseId,
                             const QString &station,
                             const RunsQueueOptions &options, Error *error) {
  const study::StudyStore *store = backend().store();
  if (!store->isOpen()) {
    if (error)
      *error = noStudy().error();
    return 0;
  }
  const Study &st = store->study();
  const Recipe *r = st.findRecipe(recipeId);
  if (!r) {
    if (error)
      *error = Error{errors::kNotFound,
                     tr("The study has no recipe %1.").arg(recipeId),
                     {{s("id"), recipeId}}};
    return 0;
  }
  // Every row of the study (not only those the filter shows), or the rows
  // of the case, or the one row; of them the cells "Run missing and stale"
  // would run.
  QList<RunsCellRef> wants;
  QSet<QString> seen; // a per-case tool is one cell on all its rows
  for (const Case &c : st.cases) {
    if (!caseId.isEmpty() && c.id != caseId)
      continue;
    QStringList rows;
    if (c.stations.isEmpty())
      rows << QString();
    for (const study::StationRef &sr : c.stations)
      if (station.isEmpty() || sr.code == station)
        rows << sr.code;
    for (const QString &code : std::as_const(rows)) {
      const QString k =
          key(c.id, study::perStation(r->tool) ? code : QString(), r->id);
      if (seen.contains(k))
        continue;
      seen.insert(k);
      const CellState state = study::cellOf(st, c, code, *r).state;
      if (state == CellState::Missing || state == CellState::Stale ||
          state == CellState::Failed)
        wants << RunsCellRef{c.id, code, r->id};
    }
  }
  if (wants.isEmpty())
    return 0;
  // A row or a case asks as "Run this recipe on every row" does; one cell
  // as "Run the selected cell".
  RunsQueueOptions o = options;
  o.bulk = wants.size() > 1;
  Error e;
  const int n = queue(wants, o, &e);
  if (!e.code.isEmpty() && e.code != QLatin1String("runs.nothingToRun") &&
      error)
    *error = e;
  return n;
}

void RunsService::stop(const QList<RunsCellRef> &cells) {
  const study::StudyStore *store = backend().store();
  QStringList keys;
  if (store->isOpen())
    for (const RunsCellRef &c : cells) {
      const Recipe *r = store->study().findRecipe(c.recipeId);
      if (r)
        keys << key(c.caseId,
                    study::perStation(r->tool) ? c.station : QString(), r->id);
    }
  keys.removeDuplicates();
  for (const QString &k : std::as_const(keys)) {
    if (dequeue(k))
      continue;
    if (const QPointer<Job> job = running_.value(k); jobGoing(job)) {
      stoppingOne_.insert(k); // the others, and the queue, go on
      job->cancel();
    }
  }
  announceQueue();
}

void RunsService::stopAll() {
  runAll_ = false;
  queue_.clear(); // the waiting cells are what they were before
  note_.clear();
  // The queue is empty now; the stopped runs' endings must not empty it
  // again, should cells be asked for before they have wound down.
  for (auto it = running_.constBegin(); it != running_.constEnd(); ++it)
    if (jobGoing(it.value())) {
      stoppingOne_.insert(it.key());
      it.value()->cancel();
    }
  announceQueue();
}

void RunsService::enqueue(const RunsRow &row, const Recipe &r, bool fresh) {
  const QString k = key(
      row.caseId, study::perStation(r.tool) ? row.station : QString(), r.id);
  if (busy(k) || queued().contains(k))
    return;
  queue_ << Queued{row, r.id, k, fresh};
  if (runAll_)
    ++batchAsked_;
}

bool RunsService::dequeue(const QString &k) {
  for (int i = 0; i < int(queue_.size()); ++i)
    if (queue_[i].key == k) {
      queue_.removeAt(i);
      return true;
    }
  return false;
}

bool RunsService::start(const RunsRow &row, const Recipe &recipe, bool fresh) {
  const Study study = backend().store()->study(); // a snapshot for the worker
  const Case *found = study.findCase(row.caseId);
  if (!found)
    return false;
  const Case c = *found;
  const QString station =
      study::perStation(recipe.tool) ? row.station : QString();
  const QString k = key(c.id, station, recipe.id);
  if (busy(k))
    return false;
  const QString version = QCoreApplication::applicationVersion();
  const QString name =
      station.isEmpty()
          ? QStringLiteral("%1 · %2").arg(recipe.name, c.name)
          : QStringLiteral("%1 · %2 · %3").arg(recipe.name, c.name, station);
  // Stays set until the worker has left the run, which after a cancel is
  // later than the job's state says.
  const auto working = std::make_shared<std::atomic<bool>>(true);
  auto *job = new TaskJob(
      name, recipe.tool,
      station.isEmpty() ? tr("recipe \"%1\" on %2").arg(recipe.name, c.name)
                        : tr("recipe \"%1\" on %2, station %3")
                              .arg(recipe.name, c.name, station),
      [study, c, station, recipe, version, working,
       fresh](TaskContext &t) -> int {
        struct Leave {
          std::shared_ptr<std::atomic<bool>> flag;
          ~Leave() { flag->store(false); }
        } leave{working};
        study::RunHooks hooks;
        hooks.log = [&t](const QString &l) { t.log(l); };
        hooks.shouldStop = [&t] { return t.cancelled(); };
        hooks.progress = [&t](double f, const QString &what) {
          t.progress(f, what);
        };
        hooks.freshCalibration = fresh;
        try {
          return study::runCell(study, c, station, recipe, version, hooks) ? 0
                                                                           : 1;
        } catch (const std::exception &e) {
          t.log(QStringLiteral("error: %1").arg(QString::fromUtf8(e.what())));
          return 1;
        }
      });
  attempted_.insert(k);
  working_.insert(k, working);
  const quint64 id = backend().jobs().start(job);
  const QPointer<Job> added = backend().jobs().find(id);
  running_.insert(k, added);
  connect(added, &Job::stateChanged, this, [this, added, k] {
    if (!added || jobGoing(added))
      return;
    // Cancelling a run in the jobs panel, or with Stop, ends the batch: the
    // next cell is not started behind the user's back. A run stopped by
    // itself leaves the others and the queue alone.
    if (added->state() == Job::State::Cancelled) {
      if (!stoppingOne_.remove(k)) {
        runAll_ = false;
        queue_.clear();
        announceQueue(); // said at once, not after the next look at the disk
      }
    } else {
      stoppingOne_.remove(k); // it ended by itself before the stop reached it
      if (batchStarted_.isValid()) {
        ++batchDone_;
        batchMs_ += added->elapsedMs();
      }
    }
    // After the job has settled: read the new state, start what is next.
    QTimer::singleShot(0, this, [this] {
      reload();
      pump();
    });
  });
  tick_.start();
  return true;
}

void RunsService::onTick() {
  const qsizetype before = working_.size();
  prune();
  if (working_.size() != before) {
    reload(); // a worker has left its run: its cell can be run again,
    pump();   // and its slot is free for the next in the queue
  }
  if (running_.isEmpty() && working_.isEmpty() && queue_.isEmpty())
    tick_.stop();
}

void RunsService::pump() {
  const study::StudyStore *store = backend().store();
  if (!store->isOpen() || !lockProblem().isEmpty()) {
    // No study, or one this window may not write into: nothing is started.
    queue_.clear();
    runAll_ = false;
    announceQueue();
    return;
  }
  const Study &st = store->study();
  if (runAll_) {
    // What is missing or stale now, and was not tried in this batch (a cell
    // that failed is not run in a loop), joins the queue: this is how a
    // classification follows the features it was waiting for.
    for (const auto &item : runnable()) {
      const Recipe *r = st.findRecipe(item.second);
      if (!r)
        continue;
      const QString k = key(
          item.first.caseId,
          study::perStation(r->tool) ? item.first.station : QString(), r->id);
      if (!attempted_.contains(k))
        enqueue(item.first, *r, false);
    }
  }
  if (noteWaits_) { // looked at afresh below
    note_.clear();
    noteWaits_ = false;
  }
  // A worker that is still leaving a cancelled run holds its slot too.
  prune();
  int active = 0;
  for (auto it = working_.constBegin(); it != working_.constEnd(); ++it)
    active += it.value()->load() ? 1 : 0;
  active = std::max(active, int(running_.size()));
  const int limit = atOnce();
  for (int i = 0; i < int(queue_.size()) && active < limit;) {
    const Queued q = queue_[i];
    const Recipe *r = st.findRecipe(q.recipeId);
    const Case *c = st.findCase(q.row.caseId);
    // The study may have changed while the cell waited: what can no longer
    // run (its case or recipe is gone, or it now waits for something)
    // leaves the queue.
    const Cell now = r && c ? study::cellOf(st, *c, q.row.station, *r) : Cell();
    if (!r || !c || now.state == CellState::Blocked ||
        now.state == CellState::NotApplicable) {
      queue_.removeAt(i);
      continue;
    }
    if (busy(q.key)) { // its earlier run is still winding down: later
      ++i;
      continue;
    }
    // The disk is looked at again when the cell's turn comes: what ran
    // before it may have filled it. With runs going on it waits for them;
    // with none it cannot start at all, and leaves the queue saying why.
    if (freeSpace) {
      const qint64 need = study::tempSpaceFor(st, *c, q.row.station, *r).bytes;
      const qint64 free = need > 0 ? freeSpace(st.dir) : -1;
      if (need > 0 && free >= 0 && need > free) {
        const QString what =
            q.row.station.isEmpty()
                ? QStringLiteral("%1 · %2").arg(r->name, c->name)
                : QStringLiteral("%1 · %2 · %3")
                      .arg(r->name, c->name, q.row.station);
        if (active > 0) {
          note_ = tr("⚠  %1 waits for disk space: it needs about %2 of "
                     "temporary space, %3 are free.")
                      .arg(what, bytesText(need), bytesText(free));
          noteWaits_ = true;
          ++i;
        } else {
          note_ = tr("⚠  %1 was not started: it needs about %2 of temporary "
                     "space and %3 are free on the study's disk.")
                      .arg(what, bytesText(need), bytesText(free));
          attempted_.insert(q.key);
          queue_.removeAt(i);
        }
        continue;
      }
    }
    queue_.removeAt(i);
    if (start(q.row, *r, q.fresh))
      ++active;
  }
  if (runAll_ && queue_.isEmpty() && active == 0)
    runAll_ = false;
  if (!runAll_ && queue_.isEmpty() && active == 0)
    batchStarted_ = QDateTime();
  announceQueue();
}

// ---------------------------------------------------------------- what ran

QList<study::Activity> RunsService::activity() const {
  if (!backend().store()->isOpen())
    return {};
  return study::activity(backend().store()->study());
}

RunsLogChunk RunsService::readLog(const QString &path, qint64 from) {
  RunsLogChunk c;
  c.path = path;
  c.next = from;
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly)) {
    c.exists = QFileInfo::exists(path);
    return c;
  }
  c.exists = c.readable = true;
  const qint64 size = f.size();
  if (size < from) { // a new run of the cell has started the file again
    c.restarted = true;
    from = 0;
    c.next = 0;
  }
  if (size == from)
    return c;
  if (from == 0 && size > kMostLog) {
    from = size - kMostLog;
    c.next = from;
    c.cut = true;
  }
  f.seek(from);
  QByteArray more = f.readAll();
  // Whole lines only: a line the run is in the middle of waits for its end.
  const qsizetype end = more.lastIndexOf('\n');
  if (end < 0 && size - from < 64 * 1024) {
    c.partial = true;
    return c;
  }
  if (end >= 0)
    more.truncate(end + 1);
  c.next = from + more.size();
  QString text = QString::fromUtf8(more);
  if (c.cut) // the first line is likely cut short
    text = text.mid(text.indexOf(QLatin1Char('\n')) + 1);
  if (text.endsWith(QLatin1Char('\n')))
    text.chop(1);
  c.text = text;
  return c;
}

} // namespace skg::api
