// The Indicators step (the catalog-based-indicators port): an AFAD catalog,
// which events to keep (fault zone, circle, an area drawn on the Map page,
// start date, homogenised magnitudes, declustering), the window and
// smoothing settings, the run as a job, and the resulting table and
// figures. Settings on the left, results on the right.
//
// It takes from other steps (Navigator::show("indicators", args)):
//   {"area": [latMin, latMax, lonMin, lonMax]}   the Map page's rectangle;
//   {"catalog", "zone", "zoneFile", "strands", "bufferKm", "lat", "lon",
//    "radiusKm", "start", "homogenize", "decluster"}   the Catalog step's;
//   {"regionCatalog": path, "regionName": text}  a region's own catalog
//                                                 (the Sub-regions step).
// With a study open, "Run for this case" and "Run for every case" hand the
// study's indicators recipe to the Runs page (Navigator::show("runs",
// {"runRecipe": id[, "case": id]})).
#pragma once

#include <QPolygonF>
#include <vector>

#include <QWidget>

#include <memory>

#include <QVariantMap>

#include "cbi/run.h"
#include "core/module.h"

class QCheckBox;
class QComboBox;
class QDateEdit;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QSpinBox;
class QFrame;
class QScrollArea;

namespace skg {

class Card;
class Job;
class Pill;
class StepStrip;
class IndicatorsResultsPane;

// What the panes share: the last run's result.
struct IndicatorsState {
  cbi::RunResult result;
  bool hasResult = false;
};

class StudyInputsBar;

class IndicatorsModule : public Module {
  Q_OBJECT
public:
  using Module::Module;
  QString id() const override { return QStringLiteral("indicators"); }
  QString group() const override { return groups::kCatalog; }
  QString title() const override { return tr("Indicators"); }
  QString description() const override {
    return tr("Sliding-window seismicity indicators from an earthquake "
              "catalog: b- and a-value, magnitude deficit, energy release, "
              "η, μ, with moving averages and Bollinger bands");
  }
  QWidget *createWidget(AppContext &ctx, QWidget *parent) override;
  // One step, third in the catalog group (after Catalog and Sub-regions).
  QList<Step> createSteps(AppContext &ctx, QWidget *parent) override {
    QList<Step> steps = Module::createSteps(ctx, parent);
    for (Step &s : steps)
      s.order = 30;
    return steps;
  }
};

class IndicatorsWidget : public QWidget {
  Q_OBJECT
public:
  IndicatorsWidget(AppContext ctx, QWidget *parent = nullptr);

  // The page's settings as a study recipe's (study/runs.h lists the keys).
  // The catalog, the zone and the dates are the case's, so they are left
  // out. Empty with `error` set when a setting has no recipe form (a window
  // that is not in months).
  QVariantMap recipeSettings(QString *error) const;

  // Takes what another step sends (see the top of this file).
  void takeArgs(const QVariantMap &args);
  // The recipe "Run for this case" and "Run for every case" use: the
  // chosen one of the study's indicators recipes, or empty.
  QString recipeId() const;
  // With the study's inputs used and nothing run on the page: the active
  // case's finished run of the study's recipe, in the results.
  void showCaseRun();

protected:
  void changeEvent(QEvent *e) override;
  void showEvent(QShowEvent *e) override;

private:
  void retranslate();
  void refreshStudyRuns();
  void runInStudy(bool everyCase);
  void showStatus();
  void applyStudyInputs();
  void loadSettings();
  void saveSettings();
  bool options(cbi::RunOptions *o, QString *err) const;
  void browse(QLineEdit *edit, const QString &filter, bool dir = false);
  void describeCatalog();
  void estimateMc();
  void fitConversion();
  void startRun();
  void stop();
  void updateControls();
  void say(const QString &message, bool warning = false);

  AppContext ctx_;
  StudyInputsBar *studyBar_;
  std::shared_ptr<IndicatorsState> state_;
  Job *running_ = nullptr;
  QString caseRunDir_; // the study run the results show, if any

  QLineEdit *catalog_, *zoneFile_, *strands_, *conversion_, *ma_, *outRoot_;
  QPushButton *catalogBrowse_, *zoneBrowse_, *conversionBrowse_, *outBrowse_,
      *describe_, *estimateMc_, *fit_, *run_, *stop_;
  QComboBox *zone_, *windowUnit_, *stepUnit_, *recipe_;
  QDoubleSpinBox *buffer_, *lat_, *lon_, *radius_, *mc_, *magBin_, *sigma_,
      *bbK_, *labelMag_, *latMin_, *latMax_, *lonMin_, *lonMax_;
  QSpinBox *window_, *step_, *bbWindow_, *labelDays_, *dpi_;
  QCheckBox *useStart_, *homogenize_, *decluster_, *maCombined_, *bollinger_,
      *plots_;
  QDateEdit *start_;
  QLabel *catalogLabel_, *zoneLabel_, *zoneFileLabel_, *strandsLabel_,
      *bufferLabel_, *circleLabel_, *startLabel_, *conversionLabel_, *mcLabel_,
      *magBinLabel_, *windowLabel_, *stepLabel_, *sigmaLabel_, *maLabel_,
      *bbLabel_, *labelLabel_, *outLabel_, *dpiLabel_, *status_;
  QWidget *circleRow_, *windowRow_, *stepRow_, *bbRow_, *labelRow_, *areaRow_;
  QLabel *areaLabel_, *polyLabel_, *polyText_;
  // The polygon area (zone "polygon", from the Catalog step): rings with
  // x = longitude, y = latitude, and its name.
  std::vector<QPolygonF> polygons_;
  QString areaName_;
  IndicatorsResultsPane *results_;
  QPlainTextEdit *log_;
  StepStrip *strip_;
  QPushButton *runCase_, *runAll_, *compare_, *regionClear_;
  Pill *done_;
  Card *catalogCard_, *settingsCard_, *resultsCard_;
  QFrame *regionNote_;
  QLabel *regionText_;
  // A region's own catalog (the Sub-regions step), read instead of the
  // catalog field while set.
  QString regionCatalog_, regionName_;
};

} // namespace skg
