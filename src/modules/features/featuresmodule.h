// The Features steps: preprocessing and feature extraction from miniSEED
// (and zips), everything in-process through skg_fx as a TaskJob. The work
// and the configuration are FeaturesService's (api/featuresservice.h); the
// steps show them.
//
// Two steps of the waveform group edit the one configuration (ConfigPane):
//  - "features.preprocess", Filter and window: the station, the channels,
//    the period read, the sampling rate, the bandpass, the window and step,
//    STA/LTA, the spectral split and the bands; "Preprocess only";
//  - "features.chaos", Chaos features: the chaos parameters, the
//    calibration on quiet periods, the columns written; Run, Dry run, Stop,
//    and the run's log and results.
// The old id "features" lands on the first. A change on one step is a
// change of the configuration the other reads, and "Save as study recipe"
// saves both.
//
// With a study open and its inputs used (the bar's tick: unticked is the
// page "without a study"), the station, its folder and the period come
// from the active case and station (the context bar over the page), the
// folder fields are hidden, and the strips offer "Run for this case" and
// "Run missing for every case" of the study's features recipe on the Runs
// page (Navigator::show("runs", {"runRecipe", …})), or "Save as recipe"
// first when the study has none.
#pragma once

#include <QPointer>
#include <QVariantMap>
#include <QWidget>

#include "api/featuresservice.h"
#include "core/module.h"
#include "fx/config.h"

class QCheckBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QTabWidget;

namespace skg {

class Card;
class ConfigPane;
class Job;
class Pill;
class PreviewPane;
class ResultsPane;
class StepStrip;
class StudyInputsBar;
namespace study {
struct Recipe;
}

class FeaturesModule : public Module {
  Q_OBJECT
public:
  using Module::Module;
  QString id() const override { return QStringLiteral("features"); }
  QString group() const override { return groups::kWaveform; }
  QString title() const override { return tr("Features"); }
  QString description() const override {
    return tr("Preprocessing and feature extraction from miniSEED, with the "
              "chaos parameters "
              "calibrated on quiet periods");
  }
  QStringList requiredTools() const override { return {}; }
  // Both steps on one page (for a window without steps, and for tests).
  QWidget *createWidget(AppContext &ctx, QWidget *parent) override;
  // "features.preprocess" (order 30) and "features.chaos" (order 35).
  QList<Step> createSteps(AppContext &ctx, QWidget *parent) override;
};

class FeaturesWidget : public QWidget {
  Q_OBJECT
public:
  // `split`: the widget is the "Filter and window" step and chaosPage() is
  // the other step, to be placed by the caller; otherwise both are on this
  // widget, one under the other.
  explicit FeaturesWidget(AppContext ctx, QWidget *parent = nullptr,
                          bool split = false);

  // The page's settings as a study recipe's: the config as text, without
  // what belongs to one station (its folder and position), to one case (the
  // period read) or to the study (the catalog); a run takes those, and the
  // station code, from the case.
  QVariantMap recipeSettings() const;
  // The "Chaos features" step (a child of this widget unless split).
  QWidget *chaosPage() const { return chaosPage_; }
  // The configuration both steps edit.
  ConfigPane *config() const { return config_; }
  // The study's features recipe the strips run (the first of the tool), or
  // null.
  const study::Recipe *recipe() const;
  // A station sent from the Map (Navigator "features" or
  // "features.preprocess" with "station", optional "lat", "lon"): with the
  // study's inputs in use it becomes the active station when a case of the
  // study has it; otherwise it fills the station field (and its position).
  // Held to a case that lacks it, the page says why and changes nothing.
  void takeStation(const QVariantMap &args);

protected:
  void changeEvent(QEvent *e) override;
  void showEvent(QShowEvent *e) override;
  bool eventFilter(QObject *o, QEvent *e) override;

private:
  enum class Mode { Run, PreprocessOnly, DryRun };
  void retranslate();
  void applyStudyInputs();
  void chooseDir(QLineEdit *target);
  void loadConfig();
  void saveConfig();
  void start(Mode mode);
  void stop();
  void updateControls();
  // The strips: the recipe, the run buttons, the state of the active cell.
  void updateStudyActions();
  void updateStatus();
  void updateColumns();
  void runOnRunsPage(bool thisCase);
  void say(const QString &line);
  bool held() const; // the inputs come from the study's case
  api::FeaturesService &svc() const;
  // The service's folders into the fields.
  void showPaths();
  // The study's features recipe and the bar's cell, while the study's
  // inputs are used.
  api::FeaturesRecipeState recipeState() const;
  Job *runningJob() const; // the run of this page, or null

  AppContext ctx_;
  quint64 shownJob_ = 0; // the run whose log the Status tab follows
  StudyInputsBar *studyBar_;
  ConfigPane *config_;
  QPointer<QWidget> chaosPage_;

  // Filter and window.
  StepStrip *prepStrip_;
  QPushButton *preprocess_, *nextChaos_;
  Pill *prepPill_;
  QWidget *paths_;
  QLineEdit *dataDir_, *outDir_, *configPath_;
  QPushButton *dataBrowse_, *outBrowse_, *configLoad_, *configSave_;
  QLabel *dataLabel_, *outLabel_, *configLabel_;
  PreviewPane *preview_;

  // Chaos features.
  StepStrip *chaosStrip_;
  Pill *chaosPill_;
  QPushButton *runCase_, *runMissing_, *saveRecipe_;
  Card *runCard_, *columnsCard_;
  QLabel *columns_;
  QLabel *folders_; // where a run reads and writes, without a study
  QCheckBox *reuseCalibration_;
  QLineEdit *calibrationFile_;
  QPushButton *calibrationBrowse_;
  QLineEdit *bandFilter_;
  QLabel *bandsLabel_;
  QPushButton *run_, *dryRun_, *stop_;
  QLabel *runNote_;
  QPlainTextEdit *status_;
  ResultsPane *results_;
  QTabWidget *tabs_;
};

} // namespace skg
