// The Catalog step ("analysis.catalog"): which earthquake catalog the
// catalog steps read (the study's, the built-in list or a file of one's
// own) and which of its events are kept, on the left; what is kept, on the
// right: a summary with the completeness magnitude and a warning when the
// catalog is sparse, the events, a CSV export and the way to the Map page.
//
// The step strip leads on: the kept events straight to the Indicators, or
// to the Sub-regions step first. An area drawn on the Map page arrives as
// Navigator::show("analysis.catalog", {{"area", {latMin, latMax, lonMin,
// lonMax}}}) and becomes the step's event selection; so do {"circle":
// [lat, lon, radiusKm]} and {"polygons": [[[lon, lat], ...], ...],
// "areaName": "Elazığ + Malatya"} (the polygon area).
#pragma once

#include <QAbstractTableModel>
#include <QPolygonF>
#include <QVariantMap>
#include <QWidget>

#include <vector>

#include "analysis/events.h"
#include "core/module.h"
#include "modules/analysis/analysismodule.h"

class QCheckBox;
class QComboBox;
class QDateEdit;
class QDoubleSpinBox;
class QFormLayout;
class QFrame;
class QLabel;
class QLineEdit;
class QPushButton;
class QRadioButton;
class QSortFilterProxyModel;
class QTableView;

namespace skg {

class Card;
class StepStrip;
class StudyInputsBar;

class CatalogEventsModel : public QAbstractTableModel {
  Q_OBJECT
public:
  enum Column { Time, Lat, Lon, Depth, Mag, Place, ColumnCount };
  explicit CatalogEventsModel(QObject *parent = nullptr);
  void setEvents(std::vector<analysis::Event> events);
  int rowCount(const QModelIndex &parent = {}) const override;
  int columnCount(const QModelIndex &parent = {}) const override;
  QVariant data(const QModelIndex &index, int role) const override;
  QVariant headerData(int section, Qt::Orientation o, int role) const override;

private:
  std::vector<analysis::Event> events_;
};

class CatalogStep : public QWidget {
  Q_OBJECT
public:
  // `shared` null: the step makes the one the other steps share.
  CatalogStep(AppContext ctx, AnalysisShared *shared,
              QWidget *parent = nullptr);
  AnalysisShared *shared() const { return shared_; }

  // The filter the fields describe.
  CatalogFilter filter() const;
  // The source the fields (or the study) name.
  CatalogSource source() const;
  // Applies an area from the Map page as the event selection.
  void setArea(double latMin, double latMax, double lonMin, double lonMax);
  // The same for a circle, and for polygons (x = longitude, y = latitude;
  // provinces or a drawn polygon) with the name sentences use.
  void setCircle(double lat, double lon, double radiusKm);
  void setPolygons(const std::vector<QPolygonF> &rings, const QString &name);
  // What "Use directly → Indicators" sends to the Indicators step.
  QVariantMap indicatorsArgs() const;
  // Adds a downloaded catalog file to the shelf of added catalogs
  // (analysis/catalogshelf.h) and, once added, reads it from there. `wait`:
  // in this thread (the tests), not as a job.
  void addCatalog(const QString &file, bool wait = false);
  // The catalog file the steps read: the shelf's when it is chosen.
  QString chosenFile() const;
  // What the Density maps step reads: indicatorsArgs() with the catalog
  // file as chosen ("catalog", "offsetHours", or "builtIn"), and "end",
  // "minMag", "maxDepthKm". Sent to it, without bringing it forward, when it
  // asks with Navigator::show("analysis.catalog", {{"reply", "density"}}).
  QVariantMap densityArgs() const;

protected:
  void changeEvent(QEvent *e) override;
  void showEvent(QShowEvent *e) override;

private:
  void retranslate();
  void loadSettings();
  void saveSettings();
  void applyStudyInputs();
  void pushCatalog();
  void apply();
  void updateControls();
  void showSelection();
  void showStatus();
  void exportCsv();
  void fillShelf(const QString &select = QString());
  void showCoverage();

  AppContext ctx_;
  AnalysisShared *shared_;
  StudyInputsBar *studyBar_;
  StepStrip *strip_;
  QPushButton *toIndicators_, *toRegions_;
  Card *settingsCard_, *resultsCard_;
  QLabel *follow_, *sourceHeading_, *status_;
  QWidget *sources_;
  QFrame *optStudy_, *optBuiltIn_, *optFile_, *optShelf_;
  QRadioButton *srcStudy_, *srcBuiltIn_, *srcFile_, *srcShelf_;
  QLabel *descStudy_, *descBuiltIn_, *descFile_, *descShelf_;
  // The added catalogs (one per agency) and the button that adds a file.
  QComboBox *shelf_;
  QPushButton *shelfAdd_;
  bool shelfBusy_ = false;
  // Said when the chosen days reach past the catalog's events.
  QFrame *coverage_;
  QLabel *coverageText_;
  QLineEdit *file_, *zoneFile_, *strands_;
  QPushButton *fileBrowse_, *zoneBrowse_, *onMap_, *apply_, *showMap_,
      *saveCsv_;
  QFormLayout *form_;
  QComboBox *tz_, *zone_;
  QDateEdit *from_, *to_;
  QDoubleSpinBox *minMag_, *maxDepth_, *buffer_, *lat_, *lon_, *radius_;
  QDoubleSpinBox *latMin_, *latMax_, *lonMin_, *lonMax_;
  QWidget *zoneFileRow_, *circleRow_, *areaRow_, *polyRow_;
  QLabel *polyText_;
  QPushButton *polyMap_;
  // Zone::Polygon: taken from the Map page (not typed here).
  std::vector<QPolygonF> polygons_;
  QString areaName_;
  QCheckBox *decluster_, *homogenize_;
  QLabel *tileCaption_[3], *tileValue_[3];
  QFrame *sparse_;
  QLabel *sparseText_, *note_;
  CatalogEventsModel *model_;
  QSortFilterProxyModel *sorted_;
  QTableView *table_;
};

} // namespace skg
