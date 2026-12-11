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
//
// The run, its settings and its result are the catalog service's
// (api/catalogservice.h); the step sets, starts and shows.
#pragma once

#include <QWidget>

#include <utility>
#include <vector>

#include "api/catalogservice.h"
#include "core/module.h"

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
  explicit RegionsPane(AppContext ctx, QWidget *parent = nullptr);
  void refresh();
  // The catalog file the run wrote for the region chosen in the table, and
  // its name ("SOM, region 3"); empty when none is chosen.
  QString selectedRegionCatalog(QString *name = nullptr) const;

protected:
  void changeEvent(QEvent *e) override;
  void showEvent(QShowEvent *e) override;

private:
  void retranslate();
  void run();
  // The service's run started or ended.
  void runChanged();
  // The settings the fields describe.
  api::CatalogService::RegionsSettings settings() const;
  void showResult();
  void showMap();
  void updateControls();
  void say(const QString &message, bool warning = false);
  void showStatus();
  QLabel *label(const char *source);

  AppContext ctx_;
  api::CatalogService *cat_;
  // The run whose log is shown.
  quint64 logged_ = 0;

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
