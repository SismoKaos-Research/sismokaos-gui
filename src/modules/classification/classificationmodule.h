// The machine-learning group's steps (the sfc port), four of them over one
// set of settings:
//
//   classification.dataset  the data (a study's feature tables, or a project
//                           folder and labelled windows), the classes, the
//                           feature columns, and the split by day;
//   classification.models   which models are trained, and how the features
//                           are scaled;
//   classification.tuning   how the best parameters are chosen, the steps of
//                           a run, the parameter grids (the whole project.toml
//                           as text, too);
//   classification.results  the scores of every case against the baseline
//                           (Compare's scores, modules/study/comparepage.h),
//                           then the experiments with their figures and
//                           report.
//
// The four steps share one ClassificationController: one sfc::Settings (the
// project's project.toml), the source, the labelled dataset and the run.
// Each step fills its own fields from the settings and reads them back; the
// controller reads every step's fields into one copy, checks it and keeps it,
// so the settings round-trip to project.toml whatever step a field is on.
//
// The old id "classification" lands on the first step.
#pragma once

#include <QWidget>

#include <functional>
#include <memory>
#include <optional>

#include <QPointer>
#include <QVariantMap>

#include "core/module.h"
#include "core/pill.h"
#include "fx/npy.h"
#include "sfc/dataset.h"
#include "sfc/settings.h"
#include "studyui/studyinputs.h"

class QPushButton;

namespace skg {

class Job;

// What the steps share.
struct ClassificationState {
  QString projectDir;
  QString projectFile; // <project>/project.toml
  sfc::Settings settings;
  QString sourcePath; // the CSV or table
  bool sourceIsSfcCsv = true;
  std::optional<fx::NpyTable> table;   // when the source is an fx table
  QStringList tableColumns;            // numeric columns of the table
  std::optional<sfc::Dataset> dataset; // labelled, before prepareClasses
  QStringList dataLog;
};

class ClassificationModule : public Module {
  Q_OBJECT
public:
  using Module::Module;
  QString id() const override { return QStringLiteral("classification"); }
  QString group() const override { return groups::kMl; }
  QString title() const override { return tr("Classification"); }
  QString description() const override {
    return tr("Classifying the windows by their time to the event: split by "
              "day, tuned models, metrics, "
              "experiments and reports");
  }
  // The four steps on one page, as tabs (for a caller that wants the module
  // as one widget).
  QWidget *createWidget(AppContext &ctx, QWidget *parent) override;
  // The four steps (see the top of this file), sharing one controller.
  QList<Step> createSteps(AppContext &ctx, QWidget *parent) override;
};

// The one set of settings, the data and the run that the four steps share.
class ClassificationController : public QObject {
  Q_OBJECT
public:
  explicit ClassificationController(const AppContext &ctx,
                                    QObject *parent = nullptr);

  const AppContext &ctx() const { return ctx_; }
  const std::shared_ptr<ClassificationState> &state() const { return state_; }

  // A step's fields: `fill` puts the settings into them, `read` reads them
  // back into the settings given (false, with a message, when a field is not
  // valid). `owner` going away takes the part out.
  struct Part {
    QPointer<QObject> owner;
    std::function<void(const sfc::Settings &)> fill;
    std::function<bool(sfc::Settings &, QString *)> read;
  };
  void addPart(QObject *owner,
               std::function<void(const sfc::Settings &)> fill,
               std::function<bool(sfc::Settings &, QString *)> read);
  // Every part from the settings.
  void fill();
  // Every part into one copy of the settings, checked (the class merge must
  // cover the labels), then kept; false with `error` and nothing kept.
  bool apply(QString *error = nullptr);
  // A field was changed: apply(), then the dataset again; a message when
  // the fields are not valid.
  void edited();

  // The study bar of the dataset step ("use the study", "Save as study
  // recipe…"); null until that step is made.
  void setStudyBar(StudyInputsBar *bar);
  StudyInputsBar *studyBar() const { return studyBar_; }
  // A study is open and its inputs are used (the hand-typed folders are
  // tucked away).
  bool usingStudy() const;
  // A station sent from the Map (Navigator "classification" or one of its
  // steps, with "station"): the data the steps read is the feature table of
  // the active case's station, so with the study's inputs in use the
  // station becomes the active one when a case of the study has it. False,
  // with a message saying why, otherwise (without a study the dataset is
  // the labelled windows chosen by hand and the Station field only names
  // the results folder, so it is not changed).
  bool takeStation(const QVariantMap &args);
  // The classification recipe the steps run and show: the one whose scores
  // are shown (Compare's choice), else the study's first; empty without.
  QString recipeId() const;
  // The active case's station's cell of that recipe, as the context bar
  // says it; empty text without a study, a case or a recipe.
  QString cellStatus(Pill::Kind *kind) const;
  // How many cells of the recipe "Run missing and stale" would run.
  int cellsToRun() const;
  // Contract with the Runs page: queues the recipe's missing and stale
  // cells (every row, or with `oneCell` the active case's station), and
  // leaves the user where they are.
  void runRecipe(bool oneCell);

  // The hand-made project (no study). The fields show projectText() and
  // sourceText(): what was chosen last, read on the first look.
  QString projectText() const { return projectText_; }
  QString sourceText() const { return sourceText_; }
  void setProject(const QString &dir);
  void setSource(const QString &path);
  void rebuildDataset();
  void saveProject();
  // Runs the steps as a job in the project folder.
  void startRun();
  void stop();
  bool running() const { return running_ != nullptr; }
  bool canRun() const;
  // The steps of a run (sfc::allSteps(), in that order) that are ticked.
  QStringList steps() const { return steps_; }
  void setStepOn(const QString &step, bool on);
  // Quick: one small setting per model in place of the grids (sfc's
  // useQuickGrids), at run time and in a recipe saved from here.
  bool quick() const { return quick_; }
  void setQuick(bool on);
  // The settings a run is made with: these, with Quick's grids when on.
  sfc::Settings effectiveSettings() const;

  // The settings as a study recipe's (study/runs.h lists the keys). The
  // station and the event are the case's, so they are left out.
  QVariantMap recipeSettings() const;
  // The band of the features recipe's table the steps read ("": every
  // band); kept in the recipe saved from here.
  QString band() const { return band_; }
  void setBand(const QString &band);

  // What the dataset is, in words; the last message and whether it warns.
  QString dataInfo() const { return dataInfo_; }
  QString message() const { return message_; }
  bool messageWarns() const { return warns_; }
  // The first look at any of the steps: the last project and table are read
  // then, not while the application starts.
  void shown();

signals:
  void projectChanged();  // the folder or the source path
  void settingsFilled();  // the fields were filled from the settings
  void datasetChanged();  // the dataset (or what is said of it)
  void messageChanged();
  void runningChanged();
  void stepsChanged();
  void logCleared();
  void logLine(const QString &line);
  void experimentsChanged();
  // The study, the active case, the recipe or a run of it changed: the
  // status and the run buttons say it again.
  void cellsChanged();

private:
  void loadSource();
  void sourceLoaded(const QString &path,
                    std::shared_ptr<std::optional<fx::NpyTable>> table,
                    const QString &error);
  void applyStudyInputs();
  void say(const QString &message, bool warning = false);
  QString studyTable() const; // the band's table of the active station

  AppContext ctx_;
  std::shared_ptr<ClassificationState> state_;
  QList<Part> parts_;
  QPointer<StudyInputsBar> studyBar_; // the dataset step's; it may go first
  bool shownOnce_ = false;
  Job *running_ = nullptr;
  QStringList steps_;
  bool quick_ = false;
  QString band_;
  QString projectText_, sourceText_;
  QString dataInfo_, message_;
  bool warns_ = false;
};

} // namespace skg
