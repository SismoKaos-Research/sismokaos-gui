#include "api/classificationservice.h"

#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QMetaType>
#include <QSet>
#include <QSettings>
#include <QTimeZone>
#include <QTimer>

#include <algorithm>
#include <climits>
#include <cmath>
#include <exception>

#include "analysis/label.h"
#include "api/backend.h"
#include "api/compareservice.h"
#include "api/convert.h"
#include "api/dispatcher.h"
#include "api/jobsservice.h"
#include "jobs/job.h"
#include "jobs/jobmodel.h"
#include "jobs/taskjob.h"
#include "sfc/run.h"
#include "study/activecase.h"
#include "study/runs.h"
#include "study/store.h"

namespace skg::api {

namespace {

QString s(const char *text) { return QString::fromLatin1(text); }

const QString kProject = QStringLiteral("classification/project");
const QString kSource = QStringLiteral("classification/source");
const QString kQuick = QStringLiteral("classification/quick");
const QString kBand = QStringLiteral("classification/band");

// The texts moved here from the steps keep their translation contexts, so
// that the translations already made still find them.
struct ClassificationControllerText {
  Q_DECLARE_TR_FUNCTIONS(skg::ClassificationController)
};
struct ModelsStepText {
  Q_DECLARE_TR_FUNCTIONS(skg::ModelsStep)
};
struct ExperimentsPaneText {
  Q_DECLARE_TR_FUNCTIONS(skg::ExperimentsPane)
};

struct ModelInfo {
  const char *id;
  int group; // 0 baseline, 1 trees, 2 network
};
const ModelInfo kModels[] = {{"logistic", 0},      {"svm_linear", 0},
                             {"svm_poly", 0},      {"svm_rbf", 0},
                             {"random_forest", 1}, {"gradient_boosting", 1},
                             {"xgboost", 1},       {"ann", 2}};

// The days of one class in training, validation and test, as sfc's split
// draws them (sfc/split.cpp): validation and training each at least one.
ClassificationDays splitDays(int n, double train, double val) {
  ClassificationDays d;
  if (n <= 0)
    return d;
  d.val = std::max(1, int(std::lround(n * val)));
  d.train = std::max(1, int(std::lround(n * train)));
  d.test = std::max(0, n - d.train - d.val);
  return d;
}

// A grid in a line: "C ∈ {1, 10} · gamma ∈ {scale, 1}".
QString gridText(const sfc::Grid &g, const QVariantMap &fixed = {}) {
  const auto value = [](const QVariant &v) -> QString {
    if (v.metaType().id() == QMetaType::QVariantList) {
      QStringList parts;
      for (const QVariant &e : v.toList())
        parts << e.toString();
      return QStringLiteral("(") + parts.join(QStringLiteral(", ")) +
             QStringLiteral(")");
    }
    return v.toString();
  };
  QStringList parts;
  for (auto it = g.cbegin(); it != g.cend(); ++it) {
    QStringList values;
    for (const QVariant &v : it.value())
      values << value(v);
    parts << (values.size() == 1
                  ? QStringLiteral("%1 %2").arg(it.key(), values.first())
                  : QStringLiteral("%1 ∈ {%2}")
                        .arg(it.key(), values.join(QStringLiteral(", "))));
  }
  for (auto it = fixed.cbegin(); it != fixed.cend(); ++it)
    parts << it.value().toString();
  return parts.join(QStringLiteral(" · "));
}

QJsonValue jsonOptional(const std::optional<double> &v) {
  return v ? QJsonValue(*v) : QJsonValue();
}

QJsonObject trialJson(const sfc::Trial &t) {
  return {{s("run"), t.run},
          {s("model"), t.model},
          {s("time"), t.time},
          {s("params"), t.params},
          {s("features"), t.features},
          {s("nFeatures"), t.nFeatures},
          {s("trainAcc"), jsonNumber(t.trainAcc)},
          {s("trainF1"), jsonNumber(t.trainF1)},
          {s("trainAuc"), jsonNumber(t.trainAuc)},
          {s("valAcc"), jsonNumber(t.valAcc)},
          {s("valF1"), jsonNumber(t.valF1)},
          {s("valAuc"), jsonNumber(t.valAuc)},
          {s("testAcc"), jsonNumber(t.testAcc)},
          {s("testF1"), jsonNumber(t.testF1)},
          {s("testAuc"), jsonNumber(t.testAuc)}};
}

QJsonObject runSummaryJson(const sfc::RunSummary &r) {
  return {{s("run"), r.run},
          {s("models"), r.models},
          {s("time"), r.time},
          {s("bestModel"), r.bestModel},
          {s("trainF1"), jsonNumber(r.trainF1)},
          {s("valF1"), jsonNumber(r.valF1)},
          {s("testF1"), jsonNumber(r.testF1)},
          {s("testAcc"), jsonNumber(r.testAcc)},
          {s("testAuc"), jsonNumber(r.testAuc)},
          {s("changes"),
           r.changes ? QJsonValue(jsonStrings(*r.changes)) : QJsonValue()}};
}

// The settings the steps edit, as JSON.
QJsonObject settingsJson(const sfc::Settings &st) {
  QJsonArray classes;
  for (const sfc::ClassRow &r : st.classTable)
    classes.append(
        QJsonObject{{s("label"), r.label},
                    {s("firstDay"), r.firstDay},
                    {s("lastDay"), r.lastDay},
                    {s("step"), r.step ? QJsonValue(*r.step) : QJsonValue()},
                    {s("days"), r.count}});
  QJsonValue merge;
  if (st.labelMerge) {
    QJsonArray m;
    for (const sfc::ClassRow &r : st.classTable)
      m.append(st.labelMerge->value(r.label));
    merge = m;
  }
  QJsonObject months;
  for (auto it = st.classMonths.cbegin(); it != st.classMonths.cend(); ++it) {
    QJsonArray m;
    for (int mo : it.value())
      m.append(mo);
    months.insert(QString::number(it.key()), m);
  }
  return {
      {s("station"), st.station},
      {s("eventName"), st.earthquakeName},
      {s("eventTime"), jsonTime(QDateTime(st.eqDate, QTime(st.eqCutoffHour, 0),
                                          QTimeZone::utc()))},
      {s("classTable"), classes},
      {s("labelMerge"), merge},
      {s("classMonths"), months},
      {s("featureColumns"), jsonStrings(st.featureColumns)},
      {s("trainShare"), st.trainSize},
      {s("valShare"), st.valSize},
      {s("scaler"), st.scaler},
      {s("clip"), jsonOptional(st.clipAfterScaling)},
      {s("balanced"), st.classWeight.has_value()},
      {s("saveModels"), st.saveModels},
      {s("models"), jsonStrings(st.modelsToRun + st.treeModelsToRun)},
      {s("runName"), st.runName},
      {s("selectBy"), st.selectBy},
      {s("cvFolds"), st.cvFolds ? QJsonValue(*st.cvFolds) : QJsonValue()},
      {s("randomSeed"), st.randomSeed},
      {s("annMaxEpochs"), st.annMaxEpochs},
      {s("annPatience"), st.annPatience},
      {s("annBalance"), st.annBalanceClasses}};
}

// The fields present in `o` laid over `st`; false with `error` on a field of
// the wrong kind.
bool settingsFromJson(const QJsonObject &o, sfc::Settings *st, Error *error) {
  Params p(o);
  sfc::Settings out = *st;
  out.station = p.string("station", out.station).trimmed().toUpper();
  out.earthquakeName = p.string("eventName", out.earthquakeName).trimmed();
  if (o.contains(s("eventTime"))) {
    const QDateTime t = p.time("eventTime");
    if (t.isValid()) {
      out.eqDate = t.toUTC().date();
      out.eqCutoffHour = t.toUTC().time().hour();
    } else {
      p.invalid("eventTime", QStringLiteral("not a time"));
    }
  }
  if (o.contains(s("classTable"))) {
    out.classTable.clear();
    for (const QJsonValue &v : p.array("classTable")) {
      Params row(v.toObject());
      sfc::ClassRow r;
      r.label = row.integer("label");
      r.firstDay = row.integer("firstDay");
      r.lastDay = row.integer("lastDay");
      if (row.has("step"))
        r.step = row.integer("step");
      r.count = row.integer("days");
      if (!v.isObject() || !row.ok()) {
        p.invalid("classTable",
                  QStringLiteral("each row needs label, firstDay, lastDay "
                                 "and days as numbers"));
        break;
      }
      out.classTable << r;
    }
  }
  if (o.contains(s("labelMerge"))) {
    const QJsonValue m = o.value(s("labelMerge"));
    if (m.isNull()) {
      out.labelMerge.reset();
    } else if (!m.isArray() || m.toArray().size() != out.classTable.size()) {
      p.invalid("labelMerge",
                QStringLiteral("one class per label of the class table"));
    } else {
      QMap<int, int> merge;
      const QJsonArray a = m.toArray();
      for (int i = 0; i < a.size(); ++i)
        merge.insert(out.classTable[i].label, a[i].toInt());
      out.labelMerge = merge;
    }
  }
  if (o.contains(s("classMonths"))) {
    out.classMonths.clear();
    const QJsonObject months = p.object("classMonths");
    for (auto it = months.begin(); it != months.end(); ++it) {
      QList<int> m;
      for (const QJsonValue &v : it.value().toArray())
        m << v.toInt();
      out.classMonths.insert(it.key().toInt(), m);
    }
  }
  out.featureColumns = p.strings("featureColumns", out.featureColumns);
  out.trainSize = p.number("trainShare", out.trainSize);
  out.valSize = p.number("valShare", out.valSize);
  out.scaler = p.string("scaler", out.scaler);
  if (o.contains(s("clip")))
    out.clipAfterScaling = o.value(s("clip")).isNull()
                               ? std::nullopt
                               : std::optional<double>(p.number("clip"));
  if (o.contains(s("balanced")))
    out.classWeight = p.boolean("balanced")
                          ? std::optional<QString>(QStringLiteral("balanced"))
                          : std::nullopt;
  out.saveModels = p.boolean("saveModels", out.saveModels);
  if (o.contains(s("models"))) {
    // In the order sfc lists them, whatever the order given.
    const QStringList models = p.strings("models");
    out.modelsToRun.clear();
    out.treeModelsToRun.clear();
    for (const ModelInfo &m : kModels)
      if (models.contains(QLatin1String(m.id))) {
        if (m.group == 0)
          out.modelsToRun << QLatin1String(m.id);
        else if (m.group == 1)
          out.treeModelsToRun << QLatin1String(m.id);
      }
  }
  const QString run = p.string("runName", out.runName).trimmed();
  out.runName = run.isEmpty() ? QStringLiteral("run_01") : run;
  out.selectBy = p.string("selectBy", out.selectBy);
  if (o.contains(s("cvFolds")))
    out.cvFolds = o.value(s("cvFolds")).isNull()
                      ? std::nullopt
                      : std::optional<int>(p.integer("cvFolds"));
  out.randomSeed = p.integer("randomSeed", out.randomSeed);
  out.annMaxEpochs = p.integer("annMaxEpochs", out.annMaxEpochs);
  out.annPatience = p.integer("annPatience", out.annPatience);
  out.annBalanceClasses = p.boolean("annBalance", out.annBalanceClasses);
  if (!p.ok()) {
    if (error)
      *error = p.error();
    return false;
  }
  *st = out;
  return true;
}

} // namespace

// ------------------------------------------------------------------ types

QJsonObject ClassificationModel::toJson() const {
  return {{s("id"), id},
          {s("group"), group},
          {s("name"), name},
          {s("description"), description},
          {s("on"), on}};
}

QJsonObject ClassificationGrid::toJson() const {
  return {{s("model"), model},
          {s("grid"), grid},
          {s("candidates"), candidates},
          {s("on"), on}};
}

QJsonObject ClassificationDays::toJson() const {
  return {{s("train"), train}, {s("val"), val}, {s("test"), test}};
}

QJsonObject ClassificationSplit::toJson() const {
  QJsonArray classes;
  for (const auto &[k, d] : perClass) {
    QJsonObject o = d.toJson();
    o.insert(s("class"), k);
    classes.append(o);
  }
  return {{s("fromData"), fromData},
          {s("testShare"), testShare},
          {s("all"), all.toJson()},
          {s("perClass"), classes}};
}

QJsonObject ClassificationSummary::toJson() const {
  QJsonArray days, windows;
  for (const auto &[k, n] : daysPerClass)
    days.append(QJsonObject{{s("class"), k}, {s("count"), n}});
  for (const auto &[k, n] : windowsPerClass)
    windows.append(QJsonObject{{s("class"), k}, {s("count"), n}});
  return {{s("read"), read},
          {s("windows"), windows},
          {s("windowCount"), this->windows},
          {s("features"), features},
          {s("days"), this->days},
          {s("daysPerClass"), days},
          {s("balanced"), balanced},
          {s("sizeRatio"), sizeRatio},
          {s("weighted"), weighted}};
}

QJsonObject ClassificationStudySource::toJson() const {
  return {{s("usingStudy"), usingStudy},
          {s("featuresRecipe"), featuresRecipe},
          {s("featuresName"), featuresName},
          {s("featuresRevision"), featuresRevision},
          {s("caseStations"), caseStations},
          {s("withTables"), withTables},
          {s("bands"), jsonStrings(bands)},
          {s("table"), table}};
}

QJsonObject ClassificationCell::toJson() const {
  return {{s("study"), study},
          {s("recipeId"), recipeId},
          {s("recipeName"), recipeName},
          {s("state"), state},
          {s("text"), text},
          {s("toRun"), toRun},
          {s("canRunCell"), canRunCell}};
}

QJsonObject ClassificationExperiments::toJson() const {
  QJsonArray list;
  for (const sfc::RunSummary &r : runs)
    list.append(runSummaryJson(r));
  return {{s("projectDir"), projectDir},
          {s("modelsDir"), modelsDir},
          {s("readOnly"), readOnly},
          {s("label"), label},
          {s("runs"), list}};
}

// ---------------------------------------------------------------- service

ClassificationService::ClassificationService(Backend &backend)
    : Service(backend), steps_(sfc::allSteps()) {
  if (QSettings *st = backend.qsettings()) {
    projectText_ = st->value(kProject).toString();
    sourceText_ = st->value(kSource).toString();
    quick_ = st->value(kQuick, false).toBool();
    band_ = st->value(kBand).toString();
  }
  // What the cell says follows the study, the active case, the recipe
  // chosen for the scores and the runs that end.
  connect(backend.store(), &study::StudyStore::changed, this,
          &ClassificationService::announceCell);
  connect(backend.active(), &study::ActiveCase::changed, this,
          &ClassificationService::announceCell);
  // (The compare service is made after this one: see started().)
  connect(backend.jobModel(), &JobModel::jobFinished, this, [this](Job *job) {
    if (job && job->tool() == study::kToolClassification)
      announceCell();
  });
}

void ClassificationService::started() {
  connect(&backend().compare(), &CompareService::choicesChanged, this,
          &ClassificationService::announceCell);
}

void ClassificationService::install(Dispatcher &d) {
  d.addType({s("ClassificationState"),
             s("{ projectDir: string; projectFile: string; source: string; "
               "sourceRead: string; usingStudy: boolean; caseId: string; "
               "station: string; band: string; steps: string[]; allSteps: "
               "string[]; quick: boolean; running: boolean; runJob: number | "
               "null; canRun: boolean; dataInfo: string; message: string; "
               "warns: boolean }"),
             s("The project, the table read, whether the study's inputs are "
               "used, the steps of a run, and the last message.")});
  d.addType({s("ClassificationClassRow"),
             s("{ label: number; firstDay: number; lastDay: number; step: "
               "number | null; days: number }"),
             s("A label of the class table: days before the event (first to "
               "last), every step-th day (null: fixed dates), how many.")});
  d.addType(
      {s("ClassificationSettings"),
       s("{ station: string; eventName: string; eventTime: string | null; "
         "classTable: ClassificationClassRow[]; labelMerge: number[] | null; "
         "classMonths: Record<string, number[]>; featureColumns: string[]; "
         "trainShare: number; valShare: number; scaler: string; clip: number "
         "| null; balanced: boolean; saveModels: boolean; models: string[]; "
         "runName: string; selectBy: string; cvFolds: number | null; "
         "randomSeed: number; annMaxEpochs: number; annPatience: number; "
         "annBalance: boolean }"),
       s("The settings the steps edit (the rest is in the TOML). "
         "labelMerge: the class of each label, in the class table's order. "
         "eventTime: the event day and hour, in UTC.")});
  d.addType({s("ClassificationModel"),
             s("{ id: string; group: number; name: string; description: "
               "string; on: boolean }"),
             s("A model that can be trained; group 0 the baseline models, 1 "
               "the trees, 2 the network.")});
  d.addType({s("ClassificationGrid"),
             s("{ model: string; grid: string; candidates: number; on: "
               "boolean }"),
             {}});
  d.addType({s("ClassificationDays"),
             s("{ train: number; val: number; test: number }"),
             {}});
  d.addType({s("ClassificationClassDays"),
             s("{ class: number; train: number; val: number; test: number }"),
             {}});
  d.addType({s("ClassificationSplit"),
             s("{ fromData: boolean; testShare: number; all: "
               "ClassificationDays; perClass: ClassificationClassDays[] }"),
             s("Days in training, validation and test: from the windows "
               "read, else as the class table plans them.")});
  d.addType(
      {s("ClassificationCount"), s("{ class: number; count: number }"), {}});
  d.addType({s("ClassificationSummary"),
             s("{ read: boolean; windowCount: number; windows: "
               "ClassificationCount[]; features: number; days: number; "
               "daysPerClass: ClassificationCount[]; balanced: boolean; "
               "sizeRatio: number; weighted: boolean }"),
             s("The dataset in numbers: windows (per class), features, days "
               "per class (planned while nothing is read), and whether the "
               "classes are about the same size.")});
  d.addType({s("ClassificationStudySource"),
             s("{ usingStudy: boolean; featuresRecipe: string; featuresName: "
               "string; featuresRevision: number; caseStations: number; "
               "withTables: number; bands: string[]; table: string }"),
             {}});
  d.addType({s("ClassificationCell"),
             s("{ study: boolean; recipeId: string; recipeName: string; "
               "state: string; text: string; toRun: number; canRunCell: "
               "boolean }"),
             s("The study's classification recipe on the active case's "
               "station; toRun: what runs.queueRecipe would run of it.")});
  d.addType({s("ClassificationRun"),
             s("{ run: string; models: number; time: string; bestModel: "
               "string; trainF1: number | null; valF1: number | null; testF1: "
               "number | null; testAcc: number | null; testAuc: number | "
               "null; changes: string[] | null }"),
             s("An experiment: its best model's scores and the settings it "
               "changed from the project's (null: it has no settings.toml).")});
  d.addType({s("ClassificationExperiments"),
             s("{ projectDir: string; modelsDir: string; readOnly: boolean; "
               "label: string; runs: ClassificationRun[] }"),
             {}});
  d.addType(
      {s("ClassificationTrial"),
       s("{ run: string; model: string; time: string; params: string; "
         "features: string; nFeatures: number; trainAcc: number | null; "
         "trainF1: number | null; trainAuc: number | null; valAcc: number | "
         "null; valF1: number | null; valAuc: number | null; testAcc: number "
         "| null; testF1: number | null; testAuc: number | null }"),
       s("A trained model of a run, with its scores per split.")});
  d.addType({s("ClassificationDataset"),
             s("{ info: string; log: string[]; candidates: string[]; "
               "summary: ClassificationSummary; split: ClassificationSplit }"),
             s("What the dataset is, in words and numbers, the columns a "
               "feature may be chosen from, and the split by day.")});

  const QString state = s("{ state: ClassificationState }");
  d.addEvent({s("classification.projectChanged"),
              s("The project folder or the table moved."), state});
  d.addEvent({s("classification.settingsChanged"),
              s("The settings were replaced or edited."), state});
  d.addEvent({s("classification.stepsChanged"),
              s("The steps of a run, or Quick, changed."), state});
  d.addEvent({s("classification.datasetChanged"),
              s("The dataset, or what is said of it, changed."), s("{}")});
  d.addEvent({s("classification.messageChanged"), s("A new message."),
              s("{ message: string; warns: boolean }")});
  d.addEvent({s("classification.runningChanged"), s("A run started or ended."),
              state});
  d.addEvent({s("classification.log"),
              s("Lines of the run's log; cleared: a new run began."),
              s("{ cleared: boolean; lines: string[] }")});
  d.addEvent({s("classification.experimentsChanged"),
              s("The experiments shown may have changed."), s("{}")});
  d.addEvent({s("classification.cellChanged"),
              s("The study's classification cell of the active case, or "
                "what can be run of the recipe, changed."),
              s("{ cell: ClassificationCell }")});

  d.add({s("classification.state"), s("The project, the source, the run."),
         s("{}"), s("ClassificationState")},
        [this](const QJsonObject &) { return Result(stateJson()); });
  d.add({s("classification.begin"),
         s("Reads the project folder and the table chosen last, the first "
           "time (the window does it when a step is first shown); the "
           "*Changed events follow."),
         s("{}"), s("null")},
        [this](const QJsonObject &) {
          begin();
          return Result();
        });
  d.add({s("classification.setProject"),
         s("The project folder (project.toml lives there; results under "
           "it). A new folder starts from the defaults."),
         s("{ dir: string }"), s("ClassificationState")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString dir = p.string("dir");
          if (!p.ok())
            return p.error();
          setProject(dir);
          return stateJson();
        });
  d.add({s("classification.setSource"),
         s("The labelled windows: sfc's <STATION>_N_features_labeled.csv, or "
           "a feature table the class table labels (read as a job)."),
         s("{ path: string }"), s("ClassificationState")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString path = p.string("path");
          if (!p.ok())
            return p.error();
          setSource(path);
          return stateJson();
        });
  d.add({s("classification.saveProject"),
         s("Writes the settings to project.toml. Refused with "
           "classification.noProject or classification.writeFailed."),
         s("{}"), s("{ path: string }")},
        [this](const QJsonObject &) -> Result {
          Error e;
          if (!saveProject(&e))
            return e;
          return QJsonObject{{s("path"), projectFile_}};
        });
  d.add({s("classification.useStudy"),
         s("Whether the study's inputs are used, and with which case and "
           "station (its feature table, its event and station)."),
         s("{ use: boolean; caseId?: string; station?: string }"),
         s("ClassificationState")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const bool use = p.boolean("use");
          const QString caseId = p.string("caseId", QString());
          const QString station = p.string("station", QString());
          if (!p.ok())
            return p.error();
          if (use && !backend().store()->isOpen())
            return noStudy();
          if (use && !backend().store()->study().findCase(caseId)) {
            p.invalid("caseId", tr("no such case"));
            return p.error();
          }
          useStudy(use, caseId, station);
          return stateJson();
        });
  d.add({s("classification.takeStation"),
         s("A station chosen elsewhere (the map) becomes the active one when "
           "the study's inputs are used and a case has it; otherwise "
           "classification.messageChanged says why not."),
         s("{ station: string }"), s("{ taken: boolean }")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString station = p.string("station");
          if (!p.ok())
            return p.error();
          return QJsonObject{{s("taken"), takeStation(station)}};
        });
  d.add({s("classification.cell"),
         s("The study's classification recipe on the active case's station."),
         s("{}"), s("ClassificationCell")},
        [this](const QJsonObject &) { return Result(cell().toJson()); });
  d.add({s("classification.studySource"),
         s("Where the study's feature tables come from, and the bands."),
         s("{}"), s("ClassificationStudySource")},
        [this](const QJsonObject &) { return Result(studySource().toJson()); });
  d.add({s("classification.setBand"),
         s("The band of the features run's table that is read (empty: every "
           "band)."),
         s("{ band: string }"), s("ClassificationState")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString band = p.string("band");
          if (!p.ok())
            return p.error();
          setBand(band);
          return stateJson();
        });
  d.add({s("classification.recipeSettings"),
         s("The settings as a study recipe's (for recipes.add)."), s("{}"),
         s("{ settings: Record<string, unknown> }")},
        [this](const QJsonObject &) {
          return Result(
              QJsonObject{{s("settings"), jsonMap(recipeSettings())}});
        });
  d.add({s("classification.noteQueued"),
         s("Says how a request to run the recipe went: `added` cells were "
           "started or queued (as the steps' message)."),
         s("{ added: number }"), s("{ message: string }")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const int added = p.integer("added");
          if (!p.ok())
            return p.error();
          noteQueued(added);
          return QJsonObject{{s("message"), message_}};
        });
  d.add(
      {s("classification.settings"), s("The settings the steps edit."), s("{}"),
       s("ClassificationSettings")},
      [this](const QJsonObject &) { return Result(settingsJson(settings_)); });
  d.add({s("classification.setSettings"),
         s("Lays the fields given over the settings, checks them (the merge "
           "must cover the labels: classification.invalidSettings) and builds "
           "the dataset again."),
         s("{ settings: Partial<ClassificationSettings> }"),
         s("ClassificationSettings")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QJsonObject o = p.object("settings");
          if (!p.ok())
            return p.error();
          sfc::Settings next = settings_;
          Error e;
          if (!settingsFromJson(o, &next, &e))
            return e;
          if (!setSettings(next, &e))
            return e;
          rebuildDataset();
          return settingsJson(settings_);
        });
  d.add({s("classification.toml"),
         s("Every setting as text, the layout of sfc's project.toml."), s("{}"),
         s("{ toml: string }")},
        [this](const QJsonObject &) {
          return Result(QJsonObject{{s("toml"), toml()}});
        });
  d.add({s("classification.setToml"),
         s("Replaces the settings with TOML text (refused with "
           "classification.badToml; nothing changes then)."),
         s("{ toml: string }"), s("ClassificationSettings")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString text = p.string("toml");
          if (!p.ok())
            return p.error();
          Error e;
          if (!setToml(text, &e))
            return e;
          return settingsJson(settings_);
        });
  d.add({s("classification.setStep"),
         s("Ticks or unticks a step of a run (allSteps lists them)."),
         s("{ step: string; on: boolean }"), s("ClassificationState")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString step = p.string("step");
          const bool on = p.boolean("on");
          if (!p.ok())
            return p.error();
          if (!sfc::allSteps().contains(step)) {
            p.invalid("step", tr("no such step"));
            return p.error();
          }
          setStepOn(step, on);
          return stateJson();
        });
  d.add({s("classification.setQuick"),
         s("Quick: one small setting per model in place of the grids."),
         s("{ on: boolean }"), s("ClassificationState")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const bool on = p.boolean("on");
          if (!p.ok())
            return p.error();
          setQuick(on);
          return stateJson();
        });
  d.add({s("classification.models"), s("The models that can be trained."),
         s("{}"), s("ClassificationModel[]")},
        [this](const QJsonObject &) {
          QJsonArray out;
          for (const ClassificationModel &m : models())
            out.append(m.toJson());
          return Result(out);
        });
  d.add({s("classification.grids"),
         s("Every model's parameter grid as a run makes it, and the "
           "candidates to train."),
         s("{}"), s("{ grids: ClassificationGrid[]; candidates: number }")},
        [this](const QJsonObject &) {
          QJsonArray out;
          int candidates = 0;
          for (const ClassificationGrid &g : grids()) {
            out.append(g.toJson());
            candidates += g.on ? g.candidates : 0;
          }
          return Result(
              QJsonObject{{s("grids"), out}, {s("candidates"), candidates}});
        });
  d.add({s("classification.dataset"),
         s("The dataset: what it is, the feature columns to choose from, and "
           "the split by day (with these shares, else the settings')."),
         s("{ trainShare?: number; valShare?: number }"),
         s("ClassificationDataset")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const double train = p.number("trainShare", settings_.trainSize);
          const double val = p.number("valShare", settings_.valSize);
          if (!p.ok())
            return p.error();
          return QJsonObject{
              {s("info"), dataInfo_},
              {s("log"), jsonStrings(dataLog_)},
              {s("candidates"), jsonStrings(featureCandidates())},
              {s("summary"), summary().toJson()},
              {s("split"), split(train, val).toJson()}};
        });
  d.add({s("classification.run"),
         s("Runs the ticked steps on the hand-made project as a job. Refused "
           "with classification.running, .noProject, .noData, .noSteps or "
           ".prepareFailed."),
         s("{}"), s("{ jobId: number }")},
        [this](const QJsonObject &) -> Result {
          Error e;
          const quint64 id = run(&e);
          if (!id)
            return e;
          return QJsonObject{{s("jobId"), double(id)}};
        });
  d.add({s("classification.stop"), s("Stops the run."), s("{}"), s("null")},
        [this](const QJsonObject &) {
          stop();
          return Result();
        });
  d.add({s("classification.runLog"), s("The log of the last run."), s("{}"),
         s("{ lines: string[] }")},
        [this](const QJsonObject &) {
          return Result(QJsonObject{{s("lines"), jsonStrings(log_)}});
        });
  d.add({s("classification.experiments"),
         s("The experiments shown: the hand-made project's, or with the study "
           "the run of the active case's station (read-only)."),
         s("{}"), s("ClassificationExperiments")},
        [this](const QJsonObject &) { return Result(experiments().toJson()); });
  d.add({s("classification.trials"),
         s("The models of an experiment, best on the validation days first."),
         s("{ run: string }"), s("ClassificationTrial[]")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString run = p.string("run");
          if (!p.ok())
            return p.error();
          QJsonArray out;
          for (const sfc::Trial &t : trials(run))
            out.append(trialJson(t));
          return out;
        });
  d.add({s("classification.runFiles"),
         s("An experiment's figures (PNG, drawn by the run) and text files."),
         s("{ run: string }"), s("string[]")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString run = p.string("run");
          if (!p.ok())
            return p.error();
          return jsonStrings(runFiles(run));
        });
  d.add({s("classification.fileText"),
         s("A text file of the experiments shown (its first two "
           "megabytes)."),
         s("{ path: string }"), s("{ text: string }")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString path = p.string("path");
          if (!p.ok())
            return p.error();
          Error e;
          const QString text = fileText(path, &e);
          if (!e.code.isEmpty())
            return e;
          return QJsonObject{{s("text"), text}};
        });
  d.add({s("classification.removeExperiment"),
         s("Deletes an experiment of the hand-made project: its folder and "
           "its rows (classification.readOnly for the study's)."),
         s("{ run: string }"), s("null")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString run = p.string("run");
          if (!p.ok())
            return p.error();
          Error e;
          if (!removeExperiment(run, &e))
            return e;
          return {};
        });
  d.add({s("classification.writeReport"),
         s("Writes one HTML page with every experiment's scores and figures."),
         s("{}"), s("{ path: string }")},
        [this](const QJsonObject &) -> Result {
          Error e;
          const QString path = writeReport(&e);
          if (path.isEmpty())
            return e;
          return QJsonObject{{s("path"), path}};
        });
}

// ------------------------------------------------------------- announcing

QJsonObject ClassificationService::stateJson() const {
  return {
      {s("projectDir"), projectDir_},
      {s("projectFile"), projectFile_},
      {s("source"), sourceText_},
      {s("sourceRead"), sourcePath_},
      {s("usingStudy"), usingStudy()},
      {s("caseId"), caseId_},
      {s("station"), station_},
      {s("band"), band_},
      {s("steps"), jsonStrings(steps_)},
      {s("allSteps"), jsonStrings(sfc::allSteps())},
      {s("quick"), quick_},
      {s("running"), running()},
      {s("runJob"), running() ? QJsonValue(double(runJob())) : QJsonValue()},
      {s("canRun"), canRun()},
      {s("dataInfo"), dataInfo_},
      {s("message"), message_},
      {s("warns"), warns_}};
}

void ClassificationService::announceProject() {
  emit projectChanged();
  emitEvent(s("classification.projectChanged"), {{s("state"), stateJson()}});
}

void ClassificationService::announceSettings() {
  emit settingsChanged();
  emitEvent(s("classification.settingsChanged"), {{s("state"), stateJson()}});
}

void ClassificationService::announceSteps() {
  emit stepsChanged();
  emitEvent(s("classification.stepsChanged"), {{s("state"), stateJson()}});
}

void ClassificationService::announceDataset() {
  emit datasetChanged();
  emitEvent(s("classification.datasetChanged"));
}

void ClassificationService::announceRunning() {
  emit runningChanged();
  emitEvent(s("classification.runningChanged"), {{s("state"), stateJson()}});
}

void ClassificationService::announceExperiments() {
  emit experimentsChanged();
  emitEvent(s("classification.experimentsChanged"));
}

void ClassificationService::announceCell() {
  emit cellChanged();
  emitEvent(s("classification.cellChanged"), {{s("cell"), cell().toJson()}});
}

void ClassificationService::say(const QString &message, bool warning) {
  message_ = message;
  warns_ = warning;
  emit messageChanged();
  emitEvent(s("classification.messageChanged"),
            {{s("message"), message_}, {s("warns"), warns_}});
}

void ClassificationService::addLog(const QStringList &lines) {
  log_ << lines;
  emit logLines(lines);
  emitEvent(s("classification.log"),
            {{s("cleared"), false}, {s("lines"), jsonStrings(lines)}});
}

// ------------------------------------------------------------ the study

const study::Case *ClassificationService::studyCase() const {
  const study::StudyStore *store = backend().store();
  if (!useStudy_ || !store->isOpen())
    return nullptr;
  const study::Case *c = store->study().findCase(caseId_);
  if (!c)
    return nullptr;
  for (const study::StationRef &st : c->stations)
    if (st.code == station_)
      return c;
  return nullptr;
}

bool ClassificationService::usingStudy() const {
  const study::StudyStore *store = backend().store();
  if (!useStudy_ || !store->isOpen())
    return false;
  for (const study::Case &c : store->study().cases)
    if (!c.stations.isEmpty())
      return true;
  return false;
}

bool ClassificationService::takeStation(const QString &station) {
  const QString code = station.trimmed().toUpper();
  if (code.isEmpty())
    return false;
  if (!usingStudy()) {
    say(ClassificationControllerText::tr(
            "%1 was not chosen: the steps read the labelled windows chosen "
            "here, not a station. Open a study whose cases tick %1 (and use "
            "its inputs) to work on its feature table.")
            .arg(code),
        true);
    return false;
  }
  study::ActiveCase *a = backend().active()
                             ? backend().active()
                             : study::ActiveCase::of(backend().store());
  if (a && a->selectStation(code))
    return true;
  say(ClassificationControllerText::tr(
          "%1 is in none of the study's cases, so it has no feature table "
          "here. Tick it in a case on the Cases step and run the features "
          "recipe first.")
          .arg(code),
      true);
  return false;
}

void ClassificationService::useStudy(bool use, const QString &caseId,
                                     const QString &station) {
  const bool was = usingStudy();
  useStudy_ = use;
  caseId_ = caseId;
  station_ = station;
  applyStudyInputs();
  if (was != usingStudy())
    announceProject();
  announceCell();
}

QString ClassificationService::recipeId() const {
  const study::StudyStore *store = backend().store();
  if (!store->isOpen())
    return {};
  const study::Study &st = store->study();
  if (const study::Recipe *r = st.findRecipe(backend().compare().scoreRecipe());
      r && r->tool == study::kToolClassification)
    return r->id;
  for (const study::Recipe &r : st.recipes)
    if (r.tool == study::kToolClassification)
      return r.id;
  return {};
}

ClassificationCell ClassificationService::cell() const {
  ClassificationCell out;
  out.canRunCell = true;
  const study::StudyStore *store = backend().store();
  if (!store->isOpen())
    return out;
  const study::Study &st = store->study();
  const study::Recipe *r = st.findRecipe(recipeId());
  out.study = usingStudy() && r;
  if (!r) {
    out.text = ClassificationControllerText::tr("no classification recipe yet");
    return out;
  }
  out.recipeId = r->id;
  out.recipeName = r->name;
  for (const study::Case &c : st.cases)
    for (const study::StationRef &sr : c.stations) {
      const study::CellState state = study::cellOf(st, c, sr.code, *r).state;
      out.toRun += state == study::CellState::Missing ||
                           state == study::CellState::Stale ||
                           state == study::CellState::Failed
                       ? 1
                       : 0;
    }
  const study::ActiveCase *a = backend().active();
  const study::Case *c = a ? a->currentCase() : nullptr;
  if (!c || a->station().isEmpty())
    return out;
  const study::Cell cell = study::cellOf(st, *c, a->station(), *r);
  out.state = name(cell.state);
  out.canRunCell = cell.state != study::CellState::Done;
  QString word;
  switch (cell.state) {
  case study::CellState::Done:
    word = ClassificationControllerText::tr("✓ done");
    break;
  case study::CellState::Stale:
    word = ClassificationControllerText::tr("↻ stale");
    break;
  case study::CellState::Failed:
    word = ClassificationControllerText::tr("✕ failed");
    break;
  case study::CellState::Blocked:
    word = ClassificationControllerText::tr("⏸ waiting");
    break;
  case study::CellState::Missing:
    word = ClassificationControllerText::tr("○ missing");
    break;
  case study::CellState::NotApplicable:
    out.state.clear();
    return out;
  }
  out.text = ClassificationControllerText::tr("%1 · %2").arg(r->name, word);
  return out;
}

QString ClassificationService::studyTable() const {
  const study::Case *c = studyCase();
  if (!c)
    return {};
  const study::Study &st = backend().store()->study();
  // The features recipe the classification recipe builds on, else the
  // first whose run on this station is finished.
  QString wanted;
  if (const study::Recipe *r = st.findRecipe(recipeId()))
    wanted = r->settings.value(QStringLiteral("features_recipe")).toString();
  const QString table = band_.isEmpty() ? QStringLiteral("features")
                                        : QStringLiteral("features_") + band_;
  for (int pass = 0; pass < 2; ++pass)
    for (const study::Recipe &r : st.recipes) {
      if (r.tool != study::kToolFeatures || (pass == 0 && r.id != wanted) ||
          (pass == 1 && r.id == wanted))
        continue;
      const study::Cell cell = study::cellOf(st, *c, station_, r);
      if (cell.state != study::CellState::Done || !cell.record)
        continue;
      const QString rel = cell.record->outputs.value(table).toString();
      if (!rel.isEmpty())
        return QDir(cell.dir).filePath(rel);
    }
  return {};
}

ClassificationStudySource ClassificationService::studySource() const {
  ClassificationStudySource out;
  out.usingStudy = usingStudy();
  out.table = sourceText_;
  if (!out.usingStudy)
    return out;
  const study::Study &st = backend().store()->study();
  // The bands the features run of the active station has tables for.
  if (const study::Case *c = studyCase())
    for (const study::Recipe &r : st.recipes) {
      if (r.tool != study::kToolFeatures)
        continue;
      const study::Cell cell = study::cellOf(st, *c, station_, r);
      if (!cell.record)
        continue;
      for (auto it = cell.record->outputs.cbegin();
           it != cell.record->outputs.cend(); ++it)
        if (it.key().startsWith(QLatin1String("features_")))
          out.bands << it.key().mid(9);
    }
  out.bands.removeDuplicates();
  out.bands.sort();
  if (!band_.isEmpty() && !out.bands.contains(band_))
    out.bands.prepend(band_);
  // Which features recipe the tables come from, and how many case-stations
  // have one.
  QString fid;
  if (const study::Recipe *r = st.findRecipe(recipeId()))
    fid = r->settings.value(QStringLiteral("features_recipe")).toString();
  const study::Recipe *features = st.findRecipe(fid);
  if (!features)
    for (const study::Recipe &r : st.recipes)
      if (r.tool == study::kToolFeatures) {
        features = &r;
        break;
      }
  if (!features)
    return out;
  out.featuresRecipe = features->id;
  out.featuresName = features->name;
  out.featuresRevision = features->revision;
  for (const study::Case &c : st.cases)
    for (const study::StationRef &sr : c.stations) {
      ++out.caseStations;
      out.withTables += study::cellOf(st, c, sr.code, *features).state ==
                                study::CellState::Done
                            ? 1
                            : 0;
    }
  return out;
}

void ClassificationService::setBand(const QString &band) {
  if (band == band_)
    return;
  band_ = band;
  if (QSettings *st = backend().qsettings())
    st->setValue(kBand, band_);
  applyStudyInputs();
  announceProject();
}

void ClassificationService::applyStudyInputs() {
  const study::Case *c = studyCase();
  if (!c) {
    // On one's own again: the table chosen by hand comes back in place of
    // the study's (or of none).
    if (sourceFromStudy_ && !usingStudy()) {
      sourceFromStudy_ = false;
      QSettings *st = backend().qsettings();
      sourceText_ = st ? st->value(kSource).toString() : QString();
      announceProject();
      if (begun_)
        loadSource();
    }
    return;
  }
  // The event and the station are the case's.
  settings_.station = station_;
  settings_.earthquakeName = c->id;
  settings_.eqDate = c->time.date();
  settings_.eqCutoffHour = c->time.time().hour();
  announceSettings();
  // The table is the study's, or none while the case's station has no
  // finished features run: one chosen by hand earlier belongs to another
  // station and is neither shown nor read under this case's name.
  const QString table = studyTable();
  if (sourceText_ != table) {
    sourceText_ = table;
    sourceFromStudy_ = true;
    announceProject();
    if (begun_)
      loadSource();
  } else if (begun_) {
    rebuildDataset();
  }
}

QVariantMap ClassificationService::recipeSettings() const {
  const sfc::Settings &st = settings_;
  QVariantList classes, models, columns;
  int perClass = 0;
  for (const sfc::ClassRow &row : st.classTable) {
    classes << QStringLiteral("%1-%2").arg(row.firstDay).arg(row.lastDay);
    perClass = std::max(perClass, row.count);
  }
  // Every model that is ticked: the baseline, the trees, and the network
  // when its step is on.
  for (const QString &m : st.modelsToRun + st.treeModelsToRun)
    models << m;
  if (steps_.contains(QStringLiteral("ann")))
    models << QStringLiteral("ann");
  for (const QString &c : st.featureColumns)
    columns << c;
  QVariantMap out{{QStringLiteral("classes"), classes},
                  {QStringLiteral("days_per_class"), std::max(1, perClass)},
                  {QStringLiteral("models"), models},
                  {QStringLiteral("feature_columns"), columns},
                  {QStringLiteral("train_size"), st.trainSize},
                  {QStringLiteral("val_size"), st.valSize},
                  {QStringLiteral("scaler"), st.scaler},
                  {QStringLiteral("random_seed"), st.randomSeed},
                  {QStringLiteral("cv_folds"), st.cvFolds.value_or(0)},
                  {QStringLiteral("quick"), quick_},
                  {QStringLiteral("band"), band_}};
  // It builds on the study's features recipe, when there is one already.
  if (usingStudy())
    for (const study::Recipe &r : backend().store()->study().recipes)
      if (r.tool == study::kToolFeatures) {
        out.insert(QStringLiteral("features_recipe"), r.id);
        break;
      }
  return out;
}

void ClassificationService::noteQueued(int added) {
  const QString id = recipeId();
  const study::Recipe *r = backend().store()->isOpen()
                               ? backend().store()->study().findRecipe(id)
                               : nullptr;
  const QString name = r ? r->name : id;
  if (added > 0)
    say(ClassificationControllerText::tr(
            "\"%1\": %n cell(s) started or queued. The strip at the bottom "
            "shows how they go; Home's Runs tab has every cell.",
            nullptr, added)
            .arg(name));
  else
    say(ClassificationControllerText::tr(
            "\"%1\": nothing was started. The cells are done, running, "
            "queued or waiting for something (Home's Runs tab says what).")
            .arg(name));
  announceCell();
}

// -------------------------------------------------------- the hand project

void ClassificationService::setProject(const QString &dir) {
  projectText_ = dir.trimmed();
  projectDir_ = projectText_;
  projectFile_ =
      projectDir_.isEmpty()
          ? QString()
          : QDir(projectDir_).filePath(QStringLiteral("project.toml"));
  if (!projectDir_.isEmpty())
    if (QSettings *st = backend().qsettings())
      st->setValue(kProject, projectDir_);
  if (!projectFile_.isEmpty() && QFileInfo::exists(projectFile_)) {
    try {
      settings_ = sfc::Settings::load(projectFile_);
      // Said for the hand-made project only; with the study it is behind
      // the "without a study" switch.
      if (!usingStudy())
        say(ClassificationControllerText::tr("Loaded %1").arg(projectFile_));
    } catch (const std::exception &e) {
      say(ClassificationControllerText::tr("Cannot read %1: %2")
              .arg(projectFile_, QString::fromUtf8(e.what())),
          true);
    }
  } else if (!projectDir_.isEmpty() && !usingStudy()) {
    say(ClassificationControllerText::tr(
        "New project: the settings are the defaults until you save "
        "project.toml."));
  }
  announceProject();
  // sfc's own feature table, when the project has one
  const QString table = sfc::resultsDir(projectDir_, settings_) + '/' +
                        settings_.station +
                        QStringLiteral("_N_features_labeled.csv");
  if (sourceText_.isEmpty() && QFileInfo::exists(table)) {
    sourceText_ = table;
    loadSource();
  } else {
    rebuildDataset();
  }
  announceSettings();
  announceExperiments();
  announceRunning(); // what can be run
}

void ClassificationService::setSource(const QString &path) {
  sourceText_ = path.trimmed();
  announceProject();
  loadSource();
}

void ClassificationService::loadSource() {
  const QString path = sourceText_;
  sourcePath_ = path;
  table_.reset();
  tableColumns_.clear();
  dataset_.reset();
  if (path.isEmpty() || !QFileInfo::exists(path)) {
    rebuildDataset();
    return;
  }
  if (!usingStudy())
    if (QSettings *st = backend().qsettings())
      st->setValue(kSource, path);
  sourceIsSfcCsv_ = path.endsWith(QLatin1String("_features_labeled.csv"));
  if (sourceIsSfcCsv_) {
    announceSettings();
    rebuildDataset();
    return;
  }
  // A feature table can be hundreds of megabytes: read it as a job, not on
  // the interface's thread.
  dataInfo_ = ClassificationControllerText::tr("Reading %1…")
                  .arg(QFileInfo(path).fileName());
  announceDataset();
  QPointer<ClassificationService> self(this);
  auto table = std::make_shared<std::optional<fx::NpyTable>>();
  backend().jobs().start(
      new TaskJob(ClassificationControllerText::tr("Read the feature table"),
                  QStringLiteral("sfc"), QFileInfo(path).fileName(),
                  [self, path, table](TaskContext &ctx) -> int {
                    QString error;
                    try {
                      *table = analysis::loadTable(path);
                    } catch (const std::exception &e) {
                      error = QString::fromUtf8(e.what());
                      ctx.log(error);
                    }
                    QMetaObject::invokeMethod(
                        self.data(),
                        [self, path, table, error] {
                          if (self)
                            self->sourceLoaded(path, table, error);
                        },
                        Qt::QueuedConnection);
                    return error.isEmpty() ? 0 : 1;
                  }));
}

void ClassificationService::sourceLoaded(
    const QString &path, std::shared_ptr<std::optional<fx::NpyTable>> table,
    const QString &error) {
  if (sourcePath_ != path)
    return; // another source was chosen meanwhile
  if (!error.isEmpty() || !table->has_value()) {
    say(ClassificationControllerText::tr("Cannot read %1: %2").arg(path, error),
        true);
  } else {
    table_ = std::move(*table);
    for (const fx::NpyField &f : table_->fields)
      if (!f.dtype.contains('U') && f.name != QLatin1String("Zaman_Dk"))
        tableColumns_ << f.name;
    // Default features for an fx table: the N component's own features.
    bool anyKnown = false;
    for (const QString &f : settings_.featureColumns)
      anyKnown = anyKnown || tableColumns_.contains(f);
    if (!anyKnown) {
      QStringList defaults;
      for (const QString &c : tableColumns_)
        if (c.startsWith(QLatin1String("N_")) &&
            !c.endsWith(QLatin1String("_DEV")) &&
            !c.endsWith(QLatin1String("_INTERP_FRAC")))
          defaults << c;
      if (!defaults.isEmpty())
        settings_.featureColumns = defaults;
    }
  }
  announceSettings();
  rebuildDataset();
}

void ClassificationService::begin() {
  if (begun_)
    return;
  begun_ = true;
  // What was open last is read when a step is first looked at, not while
  // the application starts.
  QTimer::singleShot(0, this, [this] {
    QSettings *st = backend().qsettings();
    const QString saved = st ? st->value(kProject).toString() : QString();
    if (!saved.isEmpty())
      setProject(saved);
    if (sourceText_.isEmpty() && st)
      sourceText_ = st->value(kSource).toString();
    applyStudyInputs();
    if (!sourceText_.isEmpty() && sourcePath_ != sourceText_)
      loadSource();
    announceProject();
    announceRunning();
  });
}

void ClassificationService::rebuildDataset() {
  dataset_.reset();
  dataLog_.clear();
  const sfc::Settings &st = settings_;
  if (sourcePath_.isEmpty() || !QFileInfo::exists(sourcePath_)) {
    dataInfo_ =
        usingStudy()
            ? ClassificationControllerText::tr(
                  "No feature table for this station yet: run the study's "
                  "features recipe on it (Home's Runs tab), or choose "
                  "another station above.")
            : ClassificationControllerText::tr(
                  "Choose the labelled windows: sfc's "
                  "<STATION>_N_features_labeled.csv, or a feature table "
                  "from the Features tab, which the class table around the "
                  "event then labels.");
    announceDataset();
    announceRunning();
    return;
  }
  try {
    if (sourceIsSfcCsv_) {
      dataset_ = sfc::loadSfcCsv(sourcePath_, st);
      dataLog_ << ClassificationControllerText::tr("sfc table: %n window(s)",
                                                   nullptr, dataset_->rows());
    } else if (table_) {
      const QMap<QDate, int> perDay = sfc::fxWindowsPerDay(*table_);
      int typical = 0;
      for (int n : perDay)
        typical = std::max(typical, n);
      const sfc::DaySelection sel =
          sfc::selectDays(st, perDay, int(typical * st.minDayHours / 24.0));
      dataLog_ << sel.log;
      dataset_ = sfc::fromFxTable(*table_, st, sel, st.featureColumns);
      dataLog_ << ClassificationControllerText::tr(
                      "%n selected day(s) -> %1 windows", nullptr,
                      int(sel.rows.size()))
                      .arg(dataset_->rows());
    }
  } catch (const std::exception &e) {
    dataInfo_ = ClassificationControllerText::tr("Cannot build the dataset: %1")
                    .arg(QString::fromUtf8(e.what()));
    announceDataset();
    announceRunning();
    return;
  }
  if (dataset_) {
    const sfc::Dataset &d = *dataset_;
    QMap<int, QSet<QDate>> days;
    for (int r = 0; r < d.rows(); ++r)
      days[d.label[size_t(r)]].insert(d.date[size_t(r)]);
    QStringList perLabel;
    for (auto it = days.begin(); it != days.end(); ++it)
      perLabel << QStringLiteral("%1: %2").arg(it.key()).arg(it.value().size());
    dataInfo_ =
        ClassificationControllerText::tr(
            "%n window(s), %1 features; days per label %2", nullptr, d.rows())
            .arg(d.nFeatures())
            .arg(perLabel.join(QStringLiteral(", ")));
  }
  announceDataset();
  announceRunning();
}

bool ClassificationService::saveProject(Error *error) {
  if (projectFile_.isEmpty()) {
    const QString why =
        ClassificationControllerText::tr("Choose the project folder first.");
    say(why, true);
    if (error)
      *error = Error{s("classification.noProject"), why, {}};
    return false;
  }
  QDir().mkpath(projectDir_);
  const bool ok = settings_.save(projectFile_);
  if (ok)
    say(ClassificationControllerText::tr("Saved %1").arg(projectFile_));
  else
    say(ClassificationControllerText::tr("Cannot write %1").arg(projectFile_),
        true);
  announceExperiments();
  if (!ok && error)
    *error = Error{s("classification.writeFailed"), message_,
                   QJsonObject{{s("path"), projectFile_}}};
  return ok;
}

// ------------------------------------------------------------ the settings

bool ClassificationService::setSettings(const sfc::Settings &next,
                                        Error *error) {
  try {
    next.labelToClass();
  } catch (const std::exception &e) {
    if (error)
      *error = Error{
          s("classification.invalidSettings"), QString::fromUtf8(e.what()), {}};
    return false;
  }
  const bool changed =
      next.toToml() != settings_.toToml() || next.station != settings_.station;
  settings_ = next;
  if (changed)
    announceSettings();
  return true;
}

bool ClassificationService::setToml(const QString &text, Error *error) {
  try {
    settings_ = sfc::Settings::fromToml(text);
  } catch (const std::exception &e) {
    if (error)
      *error =
          Error{s("classification.badToml"), QString::fromUtf8(e.what()), {}};
    return false;
  }
  announceSettings();
  // As an edit of the fields: a merge that does not cover the labels is
  // said, and the dataset is built again otherwise.
  try {
    settings_.labelToClass();
  } catch (const std::exception &e) {
    say(QString::fromUtf8(e.what()), true);
    return true;
  }
  rebuildDataset();
  return true;
}

void ClassificationService::setStepOn(const QString &step, bool on) {
  QStringList next;
  for (const QString &st : sfc::allSteps())
    if (st == step ? on : steps_.contains(st))
      next << st;
  if (next == steps_)
    return;
  steps_ = next;
  announceSteps();
}

void ClassificationService::setQuick(bool on) {
  if (on == quick_)
    return;
  quick_ = on;
  if (QSettings *st = backend().qsettings())
    st->setValue(kQuick, on);
  announceSteps(); // the grids a run is made with are others
}

sfc::Settings ClassificationService::effectiveSettings() const {
  sfc::Settings st = settings_;
  if (quick_)
    sfc::useQuickGrids(st);
  return st;
}

QList<ClassificationModel> ClassificationService::models() const {
  QList<ClassificationModel> out;
  for (const ModelInfo &m : kModels) {
    ClassificationModel x;
    x.id = QLatin1String(m.id);
    x.group = m.group;
    x.on = x.id == QLatin1String("ann")
               ? steps_.contains(QStringLiteral("ann"))
               : settings_.modelsToRun.contains(x.id) ||
                     settings_.treeModelsToRun.contains(x.id);
    if (x.id == QLatin1String("logistic")) {
      x.name = ModelsStepText::tr("Logistic regression");
      x.description =
          ModelsStepText::tr("Linear and fast: the first line to look at.");
    } else if (x.id == QLatin1String("svm_linear")) {
      x.name = ModelsStepText::tr("Linear SVM");
      x.description =
          ModelsStepText::tr("A linear boundary with a wide margin.");
    } else if (x.id == QLatin1String("svm_poly")) {
      x.name = ModelsStepText::tr("Polynomial SVM");
      x.description = ModelsStepText::tr("A kernel of degree 3.");
    } else if (x.id == QLatin1String("svm_rbf")) {
      x.name = ModelsStepText::tr("RBF SVM");
      x.description = ModelsStepText::tr("Boundaries that bend; libsvm.");
    } else if (x.id == QLatin1String("random_forest")) {
      x.name = ModelsStepText::tr("Random forest");
      x.description = ModelsStepText::tr("Many deep trees; robust to noise.");
    } else if (x.id == QLatin1String("gradient_boosting")) {
      x.name = ModelsStepText::tr("Gradient boosting");
      x.description = ModelsStepText::tr("Shallow trees in sequence.");
    } else if (x.id == QLatin1String("xgboost")) {
      x.name = ModelsStepText::tr("XGBoost");
      x.description = ModelsStepText::tr("Regularized gradient boosting.");
    } else if (x.id == QLatin1String("ann")) {
      x.name = ModelsStepText::tr("Multilayer perceptron");
      x.description =
          ModelsStepText::tr("Hidden layers (16) or (32, 16); stops early. "
                             "Its step (ann) is ticked on Tuning too.");
    }
    out << x;
  }
  return out;
}

QList<ClassificationGrid> ClassificationService::grids() const {
  // The grids a run is made with (Quick's when it is on), every model.
  const sfc::Settings st = effectiveSettings();
  struct Line {
    QString model;
    sfc::Grid grid;
    QVariantMap fixed;
    bool on;
  };
  QList<Line> lines;
  lines << Line{QStringLiteral("logistic"),
                st.logisticGrid,
                {},
                st.modelsToRun.contains(QStringLiteral("logistic"))};
  for (const char *m : {"svm_linear", "svm_poly", "svm_rbf"})
    lines << Line{QLatin1String(m),
                  st.svmGrids.value(QLatin1String(m)),
                  {},
                  st.modelsToRun.contains(QLatin1String(m))};
  lines << Line{QStringLiteral("ann"), st.annGrid, st.annFixed,
                steps_.contains(QStringLiteral("ann"))};
  for (const char *m : {"random_forest", "gradient_boosting", "xgboost"})
    lines << Line{QLatin1String(m),
                  st.treeGrids.value(QLatin1String(m)),
                  {},
                  st.treeModelsToRun.contains(QLatin1String(m))};
  QList<ClassificationGrid> out;
  for (const Line &l : lines)
    out << ClassificationGrid{l.model, gridText(l.grid, l.fixed),
                              int(sfc::expandGrid(l.grid).size()), l.on};
  return out;
}

// ------------------------------------------------------------ the dataset

QStringList ClassificationService::featureCandidates() const {
  // The source's numeric columns, then the dataset's, then the settings'.
  QStringList candidates = tableColumns_;
  if (dataset_)
    for (const QString &col : dataset_->featureNames + dataset_->extraColumns)
      if (!candidates.contains(col))
        candidates << col;
  for (const QString &f : settings_.featureColumns)
    if (!candidates.contains(f))
      candidates << f;
  return candidates;
}

ClassificationSummary ClassificationService::summary() const {
  ClassificationSummary out;
  const std::optional<sfc::Dataset> &d = dataset_;
  out.read = d.has_value();
  out.windows = d ? d->rows() : 0;
  out.features = d ? d->nFeatures() : 0;
  out.weighted = settings_.classWeight.has_value();
  QMap<int, int> classOf;
  try {
    classOf = settings_.labelToClass();
  } catch (...) {
  }
  // Days per class, as they are in the data (or as planned in the class
  // table while there is none).
  QMap<int, QSet<QDate>> daysOf;
  QMap<int, int> windowsOf;
  if (d)
    for (int r = 0; r < d->rows(); ++r) {
      const int k = classOf.value(d->label[size_t(r)], d->label[size_t(r)]);
      daysOf[k].insert(d->date[size_t(r)]);
      ++windowsOf[k];
    }
  if (d) {
    for (auto it = daysOf.cbegin(); it != daysOf.cend(); ++it) {
      out.daysPerClass << qMakePair(it.key(), int(it.value().size()));
      out.days += int(it.value().size());
    }
  } else {
    QMap<int, int> planned;
    for (const sfc::ClassRow &r : settings_.classTable)
      planned[classOf.value(r.label, r.label)] += r.count;
    for (auto it = planned.cbegin(); it != planned.cend(); ++it) {
      out.daysPerClass << qMakePair(it.key(), it.value());
      out.days += it.value();
    }
  }
  // Whether the classes are balanced, from the counts.
  int least = INT_MAX, most = 0;
  for (auto it = windowsOf.cbegin(); it != windowsOf.cend(); ++it) {
    out.windowsPerClass << qMakePair(it.key(), it.value());
    least = std::min(least, it.value());
    most = std::max(most, it.value());
  }
  if (!windowsOf.isEmpty()) {
    out.balanced = most <= least * 1.2;
    out.sizeRatio = least > 0 ? double(most) / least : 0;
  }
  return out;
}

ClassificationSplit ClassificationService::split(double train,
                                                 double val) const {
  ClassificationSplit out;
  out.testShare = std::max(0.0, 1.0 - train - val);
  QMap<int, int> classOf;
  try {
    classOf = settings_.labelToClass();
  } catch (...) {
  }
  // The days of each label: in the data when it is read (sfc splits the
  // days each label has), else as the class table plans them.
  QMap<int, int> days;
  if (dataset_) {
    QMap<int, QSet<QDate>> byLabel;
    for (int r = 0; r < dataset_->rows(); ++r)
      byLabel[dataset_->label[size_t(r)]].insert(dataset_->date[size_t(r)]);
    for (auto it = byLabel.cbegin(); it != byLabel.cend(); ++it)
      days[it.key()] = int(it.value().size());
    out.fromData = true;
  } else {
    for (const sfc::ClassRow &r : settings_.classTable)
      days[r.label] = r.count;
  }
  QMap<int, ClassificationDays> perClass;
  for (auto it = days.cbegin(); it != days.cend(); ++it) {
    const ClassificationDays one = splitDays(it.value(), train, val);
    ClassificationDays &k = perClass[classOf.value(it.key(), it.key())];
    k.train += one.train;
    k.val += one.val;
    k.test += one.test;
    out.all.train += one.train;
    out.all.val += one.val;
    out.all.test += one.test;
  }
  for (auto it = perClass.cbegin(); it != perClass.cend(); ++it)
    out.perClass << qMakePair(it.key(), it.value());
  return out;
}

// ------------------------------------------------------------------ a run

bool ClassificationService::canRun() const {
  return !running_ && dataset_ && !projectDir_.isEmpty();
}

quint64 ClassificationService::runJob() const {
  return running_ ? running_->id() : 0;
}

quint64 ClassificationService::run(Error *error) {
  const auto refuse = [&](const char *code, const QString &why) -> quint64 {
    say(why, true);
    if (error)
      *error = Error{QString::fromLatin1(code), why, {}};
    return 0;
  };
  if (running_) {
    if (error)
      *error = Error{s("classification.running"), tr("A run is going on."), {}};
    return 0;
  }
  rebuildDataset();
  if (projectDir_.isEmpty())
    return refuse(
        "classification.noProject",
        ClassificationControllerText::tr("Choose the project folder first."));
  if (!dataset_ || dataset_->rows() == 0)
    return refuse(
        "classification.noData",
        ClassificationControllerText::tr("No labelled windows to train on."));
  const QStringList steps = steps_;
  if (steps.isEmpty())
    return refuse("classification.noSteps",
                  ClassificationControllerText::tr("Tick at least one step."));
  const sfc::Settings st = effectiveSettings();
  sfc::Dataset d = *dataset_;
  QStringList prepLog;
  try {
    sfc::prepareClasses(d, st, &prepLog);
  } catch (const std::exception &e) {
    return refuse("classification.prepareFailed", QString::fromUtf8(e.what()));
  }
  if (d.rows() == 0)
    return refuse("classification.noData",
                  ClassificationControllerText::tr(
                      "Every window has a NaN feature; nothing to train on."));
  // The dataset in sfc's own layout beside the results, so the Python tool
  // can read it too.
  if (!sourceIsSfcCsv_) {
    const QString dir = sfc::resultsDir(projectDir_, st);
    QDir().mkpath(dir);
    sfc::saveSfcCsv(dir + '/' + st.station +
                        QStringLiteral("_N_features_labeled.csv"),
                    *dataset_, st);
  }
  log_.clear();
  emit logCleared();
  emitEvent(s("classification.log"),
            {{s("cleared"), true}, {s("lines"), QJsonArray()}});
  addLog(dataLog_ + prepLog);
  const QString projectDir = projectDir_;
  auto *job = new TaskJob(
      ClassificationControllerText::tr("sfc run %1").arg(st.runName),
      QStringLiteral("sfc"),
      ClassificationControllerText::tr("%1 on %n window(s)", nullptr, d.rows())
          .arg(steps.join(QStringLiteral(", "))),
      [=](TaskContext &ctx) -> int {
        sfc::RunHooks hooks;
        hooks.log = [&](const QString &m) { ctx.log(m); };
        hooks.shouldStop = [&] { return ctx.cancelled(); };
        hooks.progress = [&](int done, int total, const QString &what) {
          if (total > 0)
            ctx.progress(double(done) / total, what);
        };
        const auto outcomes = sfc::runSteps(projectDir, st, d, steps, hooks);
        bool ok = true;
        for (const sfc::StepOutcome &o : outcomes)
          ok = ok && o.status == QLatin1String("OK");
        return ok ? 0 : 1;
      });
  const quint64 id = backend().jobs().start(job);
  running_ = backend().jobs().find(id);
  connect(running_, &Job::lineReceived, this,
          [this](const QString &l) { addLog({l}); });
  connect(running_, &Job::stateChanged, this, [this] {
    if (running_ && running_->state() != Job::State::Running) {
      running_ = nullptr;
      announceExperiments();
      announceRunning();
    }
  });
  announceRunning();
  return id;
}

void ClassificationService::stop() {
  if (running_)
    running_->cancel();
}

// -------------------------------------------------------- the experiments

ClassificationExperiments ClassificationService::experiments() const {
  ClassificationExperiments out = experimentsSource();
  if (!out.modelsDir.isEmpty())
    out.runs = sfc::summarize(out.modelsDir, out.settings.asMap());
  return out;
}

ClassificationExperiments ClassificationService::experimentsSource() const {
  ClassificationExperiments out;
  if (usingStudy()) {
    // With the study: the run of the active case's station, read as it is.
    const study::Study &st = backend().store()->study();
    const study::Recipe *r = st.findRecipe(recipeId());
    const study::ActiveCase *a = backend().active();
    const study::Case *cs = a ? a->currentCase() : nullptr;
    if (!r || !cs || a->station().isEmpty())
      return out;
    out.projectDir = study::runDir(st, *cs, a->station(), *r);
    sfc::Settings run;
    run.station = a->station();
    run.earthquakeName = cs->id;
    run.runName = QStringLiteral("run");
    // The run's own settings, so the table shows no differences of its own
    // making.
    const QString own = sfc::modelsDir(out.projectDir, run) +
                        QStringLiteral("/run/settings.toml");
    if (QFileInfo::exists(own)) {
      try {
        run = sfc::Settings::load(own, run);
        run.station = a->station();
        run.earthquakeName = cs->id;
      } catch (...) {
      }
    }
    out.settings = run;
    out.label = QStringLiteral("%1 · %2").arg(cs->name, a->station());
  } else {
    out.projectDir = projectDir_;
    out.settings = settings_;
    out.readOnly = false;
    out.label = settings_.station;
  }
  out.modelsDir = out.projectDir.isEmpty()
                      ? QString()
                      : sfc::modelsDir(out.projectDir, out.settings);
  return out;
}

std::vector<sfc::Trial>
ClassificationService::trials(const QString &run) const {
  const QString dir = experimentsSource().modelsDir;
  std::vector<sfc::Trial> mine;
  if (dir.isEmpty())
    return mine;
  for (const sfc::Trial &t :
       sfc::loadTrials(dir + QStringLiteral("/experiments.csv")))
    if (t.run == run)
      mine.push_back(t);
  std::sort(mine.begin(), mine.end(),
            [](const sfc::Trial &a, const sfc::Trial &b) {
              return a.valF1 > b.valF1;
            });
  return mine;
}

QStringList ClassificationService::runFiles(const QString &run) const {
  const QString dir = experimentsSource().modelsDir;
  if (dir.isEmpty() || run.isEmpty())
    return {};
  const QString folder = dir + '/' + run;
  QStringList paths;
  QDirIterator it(folder,
                  {QStringLiteral("*.png"), QStringLiteral("*.txt"),
                   QStringLiteral("*.csv"), QStringLiteral("*.toml")},
                  QDir::Files, QDirIterator::Subdirectories);
  while (it.hasNext())
    paths << it.next();
  std::sort(paths.begin(), paths.end());
  return paths;
}

bool ClassificationService::knowsExperiment(const QString &path) const {
  const QString dir = experimentsSource().modelsDir;
  if (dir.isEmpty())
    return false;
  const QString root = QDir(dir).canonicalPath();
  const QString file = QFileInfo(path).canonicalFilePath();
  return !root.isEmpty() && file.startsWith(root + QLatin1Char('/'));
}

QString ClassificationService::fileText(const QString &path,
                                        Error *error) const {
  if (!knowsExperiment(path)) {
    if (error)
      *error = Error{errors::kNotFound,
                     tr("%1 is not a file of the experiments shown.").arg(path),
                     QJsonObject{{s("path"), path}}};
    return {};
  }
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly))
    return ExperimentsPaneText::tr("Cannot read %1").arg(path);
  return QString::fromUtf8(f.read(2 << 20));
}

bool ClassificationService::removeExperiment(const QString &run, Error *error) {
  const ClassificationExperiments x = experiments();
  if (x.readOnly) {
    if (error)
      *error = Error{s("classification.readOnly"),
                     tr("The study's runs are not deleted here."),
                     {}};
    return false;
  }
  bool known = false;
  for (const sfc::RunSummary &r : x.runs)
    known = known || r.run == run;
  if (!known) {
    if (error)
      *error = Error{errors::kNotFound, tr("There is no run %1.").arg(run),
                     QJsonObject{{s("run"), run}}};
    return false;
  }
  sfc::removeRun(x.modelsDir, run);
  announceExperiments();
  return true;
}

QString ClassificationService::writeReport(Error *error) {
  const ClassificationExperiments x = experimentsSource();
  const QString path = x.modelsDir.isEmpty()
                           ? QString()
                           : sfc::writeHtmlReport(x.projectDir, x.settings);
  if (path.isEmpty() || !QFileInfo::exists(path)) {
    if (error)
      *error = Error{s("classification.reportFailed"),
                     ExperimentsPaneText::tr("Could not write the report."),
                     {}};
    return {};
  }
  return path;
}

} // namespace skg::api
