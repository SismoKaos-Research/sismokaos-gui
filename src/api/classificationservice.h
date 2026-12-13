// classification.*: classifying windows by their time to the event (the sfc
// port): one set of settings (a project's project.toml), the labelled
// dataset they make of a feature table, the models and their grids, a run of
// the steps as a job, and the experiments a run leaves behind.
//
//   classification.projectChanged     { state }  the project folder or the
//                                                table read
//   classification.settingsChanged    { state }  the settings were replaced
//                                                (a project read, TOML, the
//                                                study's case, an edit)
//   classification.stepsChanged       { state }  the steps of a run, or Quick
//   classification.datasetChanged     {}         the dataset, or what is
//                                                said of it
//   classification.messageChanged     { message, warns }
//   classification.runningChanged     { state }  a run started or ended
//   classification.log                { cleared, lines }  the run's log
//   classification.experimentsChanged {}         a run ended, one was
//                                                deleted, the project moved
//   classification.cellChanged        { cell }   the study's classification
//                                                cell of the active case
//
// The data come from a study (the feature table of the active case's
// station, from its features recipe) or, "without a study", from a project
// folder and a table chosen by hand. Which one is the caller's choice
// (classification.useStudy); the window's steps follow their study bar.
//
// What was chosen last (project folder, table) is read when the steps are
// first looked at (classification.begin), not while the application
// starts.
//
// A run of the hand-made project is a job (classification.run). The study's
// own classification runs are cells of the matrix: runs.queueRecipe runs
// them, with classification.cell saying which recipe and how it stands.
#pragma once

#include <QJsonObject>
#include <QList>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QVariantMap>

#include <memory>
#include <optional>
#include <vector>

#include "api/service.h"
#include "fx/npy.h"
#include "sfc/dataset.h"
#include "sfc/experiments.h"
#include "sfc/settings.h"
#include "study/study.h"

namespace skg {
class Job;
} // namespace skg

namespace skg::api {

// A model that can be trained: its id (sfc's), its group (0 the baseline
// models, 1 the trees, 2 the network), its name and a line about it, and
// whether it is ticked.
struct ClassificationModel {
  QString id;
  int group = 0;
  QString name, description;
  bool on = false;
  QJsonObject toJson() const;
};

// A model's parameter grid as a run makes it (Quick's when on).
struct ClassificationGrid {
  QString model;
  QString grid;       // "C ∈ {1, 10} · gamma ∈ {scale, 1}"
  int candidates = 0; // the grid's combinations
  bool on = false;    // trained
  QJsonObject toJson() const;
};

// Days of one class (or of all) in training, validation and test.
struct ClassificationDays {
  int train = 0, val = 0, test = 0;
  QJsonObject toJson() const;
};

// The split by day: from the windows read, or as the class table plans it.
struct ClassificationSplit {
  bool fromData = false;
  double testShare = 0; // what training and validation leave
  ClassificationDays all;
  QList<QPair<int, ClassificationDays>> perClass; // by class
  QJsonObject toJson() const;
};

// What the dataset is, in numbers.
struct ClassificationSummary {
  bool read = false; // a dataset is read (else the days are planned ones)
  int windows = 0, features = 0;
  int days = 0;                           // every class's
  QList<QPair<int, int>> daysPerClass;    // class, days
  QList<QPair<int, int>> windowsPerClass; // class, windows (read only)
  bool balanced = true;  // the largest class has at most 1.2 × the smallest
  double sizeRatio = 1;  // largest over smallest
  bool weighted = false; // balanced class weights are on
  QJsonObject toJson() const;
};

// Where the data come from with the study: the features recipe, how many
// case-stations have a table, the bands there are.
struct ClassificationStudySource {
  bool usingStudy = false;
  QString featuresRecipe, featuresName; // empty without one
  int featuresRevision = 0;
  int caseStations = 0, withTables = 0;
  QStringList bands; // of the active station's features run
  QString table;     // the table read
  QJsonObject toJson() const;
};

// The study's classification recipe on the active case's station, as the
// context bar and the steps' run buttons say it.
struct ClassificationCell {
  bool study = false; // the study's inputs are used and it has the recipe
  QString recipeId, recipeName;
  QString state; // a CellState name, or "" without a case or recipe
  QString text;  // "Recipe · ✓ done"; empty when there is nothing to say
  int toRun = 0; // cells "Run missing and stale" would run
  bool canRunCell = false; // missing, stale or failed
  QJsonObject toJson() const;
};

// The experiments shown: a hand-made project's, or the study's run of the
// active case's station (read-only).
struct ClassificationExperiments {
  QString projectDir, modelsDir;
  bool readOnly = true;
  QString label; // "Pazarcık · KHMR"
  sfc::Settings settings;
  std::vector<sfc::RunSummary> runs;
  QJsonObject toJson() const;
};

class ClassificationService : public Service {
  Q_OBJECT
public:
  explicit ClassificationService(Backend &backend);
  void install(Dispatcher &d) override;
  void started() override;

  // ---- the project and the source
  void begin(); // reads what was chosen last, the first time
  QString projectDir() const { return projectDir_; }
  QString projectFile() const { return projectFile_; }
  // The folder chosen last (shown before it is read) and the table chosen.
  QString projectText() const { return projectText_; }
  QString sourceText() const { return sourceText_; }
  QString sourcePath() const { return sourcePath_; }
  void setProject(const QString &dir);
  void setSource(const QString &path);
  bool saveProject(Error *error);

  // ---- the study
  // Whether the study's inputs are used, and which case and station; the
  // event and the station of the settings become the case's.
  void useStudy(bool use, const QString &caseId, const QString &station);
  bool usingStudy() const;
  // A station chosen elsewhere (the Map): the data the steps read is the
  // feature table of the active case's station, so with the study's inputs
  // in use the station becomes the active one when a case of the study has
  // it. False, with a message saying why, otherwise (without a study the
  // dataset is the labelled windows chosen by hand and the Station field
  // only names the results folder, so it is not changed).
  bool takeStation(const QString &station);
  QString studyCaseId() const { return caseId_; }
  QString studyStation() const { return station_; }
  // The classification recipe the steps run and show: the one whose scores
  // are shown (compare.*), else the study's first; empty without.
  QString recipeId() const;
  ClassificationCell cell() const;
  ClassificationStudySource studySource() const;
  QString band() const { return band_; }
  void setBand(const QString &band);
  // The settings as a study recipe's (study/runs.h lists the keys).
  QVariantMap recipeSettings() const;
  // A request to run the recipe went to the Runs page and started or queued
  // `added` cells: the steps say so.
  void noteQueued(int added);

  // ---- the settings
  const sfc::Settings &settings() const { return settings_; }
  // Takes `s` as the settings once it is checked (the class merge must
  // cover the labels), then builds the dataset again.
  bool setSettings(const sfc::Settings &s, Error *error);
  // The whole of project.toml as text.
  QString toml() const { return settings_.toToml(); }
  bool setToml(const QString &text, Error *error);
  QStringList steps() const { return steps_; }
  void setStepOn(const QString &step, bool on);
  bool quick() const { return quick_; }
  void setQuick(bool on);
  // The settings a run is made with: these, with Quick's grids when on.
  sfc::Settings effectiveSettings() const;
  QList<ClassificationModel> models() const;
  QList<ClassificationGrid> grids() const;

  // ---- the dataset
  const std::optional<sfc::Dataset> &dataset() const { return dataset_; }
  QStringList dataLog() const { return dataLog_; }
  QString dataInfo() const { return dataInfo_; }
  // The columns a feature may be chosen from: the table's numeric ones, the
  // dataset's, and those the settings name.
  QStringList featureCandidates() const;
  ClassificationSummary summary() const;
  // The split by day with these shares (the fields' values before they are
  // read into the settings).
  ClassificationSplit split(double train, double val) const;
  void rebuildDataset();

  // ---- a run of the hand-made project
  bool canRun() const;
  bool running() const { return running_ != nullptr; }
  quint64 runJob() const;
  // Starts the ticked steps as a job; its id, 0 with `error` set when it
  // cannot start.
  quint64 run(Error *error);
  void stop();
  QStringList runLog() const { return log_; }

  // ---- messages
  QString message() const { return message_; }
  bool messageWarns() const { return warns_; }

  // ---- the experiments
  ClassificationExperiments experiments() const;
  // The models of a run, best on the validation days first.
  std::vector<sfc::Trial> trials(const QString &run) const;
  // A run's figures and text files, sorted.
  QStringList runFiles(const QString &run) const;
  // A text file of the experiments shown (its first two megabytes).
  QString fileText(const QString &path, Error *error) const;
  // Deletes a run of the hand-made project (its folder and its rows).
  bool removeExperiment(const QString &run, Error *error);
  // The HTML report of the experiments shown; its path.
  QString writeReport(Error *error);

  QJsonObject stateJson() const;

signals:
  void projectChanged();
  void settingsChanged();
  void datasetChanged();
  void messageChanged();
  void runningChanged();
  void stepsChanged(); // the steps of a run, or Quick
  void logCleared();
  void logLines(const QStringList &lines);
  void experimentsChanged();
  void cellChanged();

private:
  void loadSource();
  void sourceLoaded(const QString &path,
                    std::shared_ptr<std::optional<fx::NpyTable>> table,
                    const QString &error);
  void applyStudyInputs();
  void say(const QString &message, bool warning = false);
  QString studyTable() const;
  const study::Case *studyCase() const;
  bool knowsExperiment(const QString &path) const;
  ClassificationExperiments experimentsSource() const; // without the runs
  void announceProject();
  void announceSettings();
  void announceDataset();
  void announceRunning();
  void announceSteps();
  void announceExperiments();
  void announceCell();
  void addLog(const QStringList &lines);

  sfc::Settings settings_;
  QString projectDir_, projectFile_;
  QString projectText_; // the folder chosen last (read on begin())
  QString sourceText_;  // the table chosen
  // It is the study's (or none, for the study): the one chosen by hand is
  // in the settings and comes back when the study is left.
  bool sourceFromStudy_ = false;
  QString sourcePath_;  // the table read
  bool sourceIsSfcCsv_ = true;
  std::optional<fx::NpyTable> table_;
  QStringList tableColumns_;
  std::optional<sfc::Dataset> dataset_;
  QStringList dataLog_;
  QString dataInfo_;
  bool useStudy_ = false;
  QString caseId_, station_;
  bool begun_ = false;
  QPointer<Job> running_;
  QStringList steps_;
  bool quick_ = false;
  QString band_;
  QString message_;
  bool warns_ = false;
  QStringList log_;
};

} // namespace skg::api
