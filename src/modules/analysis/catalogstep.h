// The Catalog step ("analysis.catalog"): which earthquake catalog the
// catalog steps read (the study's, the built-in list, a file of one's own,
// one of the catalogs added to the shelf: analysis/catalogshelf.h, or one
// downloaded here from an FDSN event service: studyui/catalogfetch.h)
// and which of its events are kept, on the left; what is kept, on the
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

#include "analysis/catalogshelf.h"
#include "api/catalogservice.h"
#include "core/module.h"
#include "studyui/catalogfetch.h"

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
  void setEvents(api::CatalogEvents events);
  int rowCount(const QModelIndex &parent = {}) const override;
  int columnCount(const QModelIndex &parent = {}) const override;
  QVariant data(const QModelIndex &index, int role) const override;
  QVariant headerData(int section, Qt::Orientation o, int role) const override;

private:
  api::CatalogEvents events_;
};

class CatalogStep : public QWidget {
  Q_OBJECT
public:
  explicit CatalogStep(AppContext ctx, QWidget *parent = nullptr);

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
  // Downloads a catalog as a job: with a study open into its folder, where
  // it becomes the study's catalog; else into `dir`, and the file is then
  // the one read here. Null when it could not start (the step says why).
  Job *startDownload(const study::CatalogQuery &query,
                     const QString &serviceId, const QString &dir = {},
                     HttpFactory http = {});
  // Adds a downloaded catalog file to the shelf of added catalogs
  // (analysis/catalogshelf.h) and, once added, reads it from there. `wait`:
  // in this thread (the tests), not as a job. `options`: the catalog it
  // goes into and the file's time zone, as the user confirmed them
  // (askShelfOptions()); default: what the file tells, times in UTC.
  void addCatalog(const QString &file, bool wait = false,
                  const analysis::ShelfAddOptions &options = {});
  // Asks which catalog `file` is added to (suggesting what its rows tell)
  // and whether its times are UTC or Turkey time. False when cancelled or
  // the file cannot be read (the step says why).
  bool askShelfOptions(const QString &file, analysis::ShelfAddOptions *options);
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
  // The fields from the service's filter.
  void loadFilter();
  void applyStudyInputs();
  void pushCatalog();
  void apply();
  void updateControls();
  void showSelection();
  void showStatus();
  void exportCsv();
  // Asks for the request (and, without a study, the folder), then
  // startDownload().
  void download();
  // A file of the user's own as the open study's catalog.
  void chooseStudyFile();
  void say(const QString &text, bool warning = false);
  void fillShelf(const QString &select = QString());
  void showCoverage();
  void showPolygon();

  AppContext ctx_;
  api::CatalogService *cat_;
  StudyInputsBar *studyBar_;
  StepStrip *strip_;
  QPushButton *toIndicators_, *toRegions_;
  Card *settingsCard_, *resultsCard_;
  QLabel *follow_, *sourceHeading_, *status_;
  QWidget *sources_;
  QFrame *optStudy_, *optBuiltIn_, *optFile_, *optShelf_, *optFetch_;
  QRadioButton *srcStudy_, *srcBuiltIn_, *srcFile_, *srcShelf_;
  QLabel *descStudy_, *descBuiltIn_, *descFile_, *descShelf_, *fetchTitle_,
      *descFetch_;
  // The study's catalog, changed from here while the step follows the study.
  QWidget *studyGet_;
  // The added catalogs (one per agency) and the button that adds a file.
  QComboBox *shelf_;
  QPushButton *shelfAdd_;
  bool shelfBusy_ = false;
  // Said when the chosen days reach past the catalog's events.
  // The span of the events the coverage warning was last worked out for.
  api::CatalogEvents spanOf_;
  analysis::EventSpan span_;
  QFrame *coverage_;
  QLabel *coverageText_;
  QLineEdit *file_, *zoneFile_, *strands_;
  QPushButton *fileBrowse_, *zoneBrowse_, *onMap_, *apply_, *showMap_,
      *saveCsv_;
  QPushButton *fetch_, *studyFetch_, *studyOwn_, *sparseFetch_;
  QFormLayout *form_;
  QComboBox *tz_, *zone_;
  QDateEdit *from_, *to_;
  QDoubleSpinBox *minMag_, *maxDepth_, *buffer_, *lat_, *lon_, *radius_;
  QDoubleSpinBox *latMin_, *latMax_, *lonMin_, *lonMax_;
  QWidget *zoneFileRow_, *circleRow_, *areaRow_, *polyRow_;
  QLabel *polyText_;
  QPushButton *polyMap_;
  // Zone::Polygon: taken from the Map page (not typed here); they follow
  // the service's filter.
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
