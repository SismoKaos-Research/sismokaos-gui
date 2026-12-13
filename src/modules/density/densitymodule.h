// The Density maps step ("density", 1. Catalog, after the Indicators): the
// seismic density maps of SYAS (Haritalandırma) over the events the
// "Catalog and area" step keeps. Settings and the run on one side, the map
// with the current window's layer, its colour scale, the window slider and
// Play on the other (stacked when the step is narrow), and the saving of the
// maps as PNG and of the grids and summary in SYAS's formats.
//
// Where the events come from: when shown, the step asks the Catalog step
// for its selection (Navigator::show("analysis.catalog", {{"reply",
// "density"}, {kNavShow, false}})), which answers with
// Navigator::show("density", CatalogStep::densityArgs() + {kNavShow,
// false}); the step reads that catalog again in the background and keeps
// the events inside the area's shape. The map's extent is the area's
// bounding box. The last selection is remembered in the settings.
#pragma once

#include <QDate>
#include <QImage>
#include <QVariantMap>
#include <QWidget>

#include <functional>
#include <memory>
#include <vector>

#include "core/module.h"
#include "density/density.h"
#include "modules/density/selection.h"

class QBoxLayout;
class QCheckBox;
class QComboBox;
class QDateEdit;
class QDoubleSpinBox;
class QLabel;
class QPlainTextEdit;
class QPushButton;
class QSlider;
class QSpinBox;
class QTimer;

namespace skg {

class Card;
class DensityLegend;
class GeoMap;
class Job;
class StepStrip;

class DensityModule : public Module {
  Q_OBJECT
public:
  using Module::Module;
  QString id() const override { return QStringLiteral("density"); }
  QString group() const override { return groups::kCatalog; }
  QString title() const override { return tr("Density maps"); }
  QString description() const override {
    return tr("Seismic density maps over sliding time windows of the kept "
              "events, as SYAS draws them, with a slider and Play, saved as "
              "pictures and grids");
  }
  QWidget *createWidget(AppContext &ctx, QWidget *parent) override;
  // After the Indicators (order 30).
  QList<Step> createSteps(AppContext &ctx, QWidget *parent) override {
    QList<Step> steps = Module::createSteps(ctx, parent);
    for (Step &s : steps)
      s.order = 40;
    return steps;
  }
};

class DensityStep : public QWidget {
  Q_OBJECT
public:
  explicit DensityStep(AppContext ctx, QWidget *parent = nullptr);
  ~DensityStep() override;

  // The Catalog step's selection (CatalogStep::densityArgs()); read at once
  // when `load` (in the background when there is a jobs model), otherwise
  // when the step is next shown.
  void takeSelection(const QVariantMap &args, bool load = true);
  // The events and the area as if read from a selection (tests).
  void setArea(const DensityArea &area);
  const DensityArea &area() const { return area_; }
  bool loading() const { return loadJob_ != nullptr; }

  // The settings as the run takes them.
  density::Options options() const;
  // Starts the run as a job (synchronously without a jobs model).
  void run();
  void stop();
  bool running() const { return runJob_ != nullptr; }

  // A result as if run (tests), shown from its first window.
  void setResult(density::Result result);
  // Drops the maps (a selection that changed: they are of the one before).
  void clearResult();
  const density::Result &result() const { return *result_; }
  bool hasResult() const { return !result_->windows.empty(); }
  // The report of the last run: "N maps · …".
  QString summaryText() const;

  // The window shown (an index into result().windows; -1: none).
  int currentWindow() const { return current_; }
  void showWindow(int index);
  void next();
  void previous();
  void play();
  void pause();
  bool playing() const;
  // The density layer over the map.
  void setLayerVisible(bool on);
  bool layerVisible() const;
  GeoMap *map() const { return map_; }
  DensityLegend *legend() const { return legend_; }
  // The current window as a sentence (dates, events, hot spots).
  QString windowText() const;

  // The map of window `index` as saved: the map with its layer, the title
  // and the dates, and the colour scale.
  QImage renderWindow(int index, const QSize &size = {1600, 1200}) const;
  // Every Ok window as <dir>/NNN.png; returns how many were written, or -1
  // with `error` set.
  int saveMaps(const QString &dir, QString *error);
  // density::writeAll(dir, result).
  bool saveGrids(const QString &dir, QStringList *written, QString *error);
  // Chooses the folder for the two above (tests replace it).
  std::function<QString(const QString &title)> pickFolder;
  // Where a save into `dir` goes: `dir` itself, or a new subfolder
  // density_<stamp> when `dir` already holds an earlier save's files (maps
  // NNN.png, or with `grids` windows.csv, hotspots.csv, maps_data/NNN.npy),
  // so two runs are never mixed and nothing is deleted.
  static QString freshFolder(const QString &dir, bool grids);

protected:
  void changeEvent(QEvent *e) override;
  void showEvent(QShowEvent *e) override;
  void resizeEvent(QResizeEvent *e) override;
public:
  QSize minimumSizeHint() const override;
protected:
  bool eventFilter(QObject *o, QEvent *e) override;

private:
  void retranslate();
  void loadSettings();
  void saveSettings();
  void requestSelection();
  void loadArea();
  void fitArea();
  void updateControls();
  void updateSource();
  void showStatus();
  void refreshMap();
  void say(const QString &message, bool warning = false);
  void runFinished(bool ok, bool stopped);
  QString legendCaption() const;
  void saveMapsClicked();
  void saveGridsClicked();

  AppContext ctx_;
  QVariantMap selectionArgs_;
  DensitySelection selection_;
  DensityArea area_;
  bool areaLoaded_ = false;
  Job *loadJob_ = nullptr;
  Job *runJob_ = nullptr;
  std::shared_ptr<density::Result> result_;
  int current_ = -1;
  bool needFit_ = true;
  // The period is set from the events once read (a new selection, or none
  // remembered).
  bool periodFromEvents_ = true;

  StepStrip *strip_;
  QPushButton *run_, *stop_, *toCatalog_;
  Card *settingsCard_, *mapCard_;
  QBoxLayout *cards_;
  QWidget *left_;
  QLabel *source_, *status_;
  QLabel *fromLabel_, *toLabel_, *windowLabel_, *shiftLabel_, *gridLabel_,
      *scaleLabel_, *capLabel_, *minMagLabel_;
  QDateEdit *from_, *to_;
  QSpinBox *windowDays_, *shiftDays_;
  QDoubleSpinBox *gridDeg_, *maxDensity_, *minMag_;
  QComboBox *scale_;
  QPlainTextEdit *log_;
  GeoMap *map_;
  QCheckBox *layer_;
  DensityLegend *legend_;
  QPushButton *prev_, *play_, *next_, *saveMaps_, *saveGrids_;
  QSlider *slider_;
  QLabel *position_, *windowInfo_;
  QTimer *timer_;
};

} // namespace skg
