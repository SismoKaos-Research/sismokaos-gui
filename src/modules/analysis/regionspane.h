// The Sub-regions step ("analysis.regions"): split the events the Catalog
// step keeps into seismic regions by epicentre (a linear SOM, and a SOM
// grouped by Mean Shift), as a job that writes the maps and one catalog per
// region; the summary table and the maps are shown here. Port of
// earthquake-clustering-eafz.
//
// Settings on the left, the regions on the right. A region chosen in the
// table goes on to the Indicators: its own catalog file (the run writes one
// per region) becomes the Indicators' catalog, with every event of it kept
// (Navigator::show("indicators", {{"regionCatalog", path}, {"regionName",
// name}})).
#pragma once

#include <QPointer>
#include <QWidget>

#include <memory>
#include <utility>
#include <vector>

#include "analysis/regionrun.h"
#include "core/module.h"
#include "modules/analysis/analysismodule.h"

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QSpinBox;
class QTableWidget;

namespace skg {

class Card;
class FigureView;
class Job;
class StepStrip;

class RegionsPane : public QWidget {
  Q_OBJECT
public:
  RegionsPane(AnalysisShared *shared, QWidget *parent = nullptr);
  void refresh();
  // The catalog file the run wrote for the region chosen in the table, and
  // its name ("SOM, region 3"); empty when none is chosen.
  QString selectedRegionCatalog(QString *name = nullptr) const;

protected:
  void changeEvent(QEvent *e) override;
  void showEvent(QShowEvent *e) override;

private:
  // What the job fills; read here once the job has finished.
  struct Run {
    analysis::RegionRunOptions options;
    analysis::RegionRunResult result;
    bool done = false;
  };

  void retranslate();
  void run();
  void finished(bool ok);
  bool options(analysis::RegionRunOptions *o, QString *error);
  void showResult();
  void showMap();
  void updateControls();
  void say(const QString &message, bool warning = false);
  void save();
  void showStatus();
  QLabel *label(const char *source);

  QPointer<AnalysisShared> shared_;
  AppContext ctx_;
  std::shared_ptr<AnalysisState> state_;
  std::shared_ptr<Run> run_;
  // The kept events, written for the run when they are not the file.
  std::shared_ptr<const std::vector<analysis::Event>> selection_;
  Job *running_ = nullptr;
  // Layers read from files, kept while their path stays the same.
  QString provincesPath_, citiesPath_;
  std::shared_ptr<const analysis::ShapeLayer> provinces_;
  std::vector<analysis::City> cities_;

  std::vector<std::pair<QLabel *, const char *>> labels_;
  StepStrip *strip_;
  QPushButton *continue_;
  Card *settingsCard_, *resultsCard_;
  QLabel *methodHeading_, *mapHeading_;
  QLineEdit *faults_;
  QPushButton *faultsBrowse_;
  QComboBox *methods_, *mapChoice_;
  QSpinBox *regions_, *gridRows_, *gridCols_, *iterations_, *seed_, *dpi_;
  QDoubleSpinBox *quantile_, *markerLat_, *markerLon_;
  QLineEdit *area_, *markerLabel_, *provincesEdit_, *citiesEdit_, *outDir_;
  QCheckBox *marker_, *showCountries_, *showFaults_, *showCities_, *maps_,
      *svg_;
  QPushButton *provincesBrowse_, *citiesBrowse_, *outBrowse_, *start_, *stop_,
      *open_;
  QLabel *status_, *catalog_;
  QTableWidget *table_;
  QPlainTextEdit *log_;
  FigureView *view_;
};

} // namespace skg
