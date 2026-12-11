// The Figures step ("analysis.figures", 2. Waveforms): a station's feature
// table and what the SCAP port draws of it, in four tabs: the earthquakes
// around the station in the table's period with the map (Around the
// station), the labelled windows (Labels), the metric figures (Figures)
// and the station comparison grid (Grid).
//
// Its inputs are the table, the station (its code, and its position from a
// station list or typed) and optional fault lines; the earthquakes come from
// the Catalog step's catalog. With a study open they follow the active case
// and station (the station's place from the study, the table from the
// study's features run of it) and their fields are hidden; the study bar's
// tick brings them back.
//
// The table, the station and what follows from them are the catalog
// service's (api/catalogservice.h); the step chooses and shows.
#pragma once

#include <QWidget>

#include "api/catalogservice.h"
#include "core/module.h"

class QCheckBox;
class QDoubleSpinBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QPushButton;
class QTabWidget;

namespace skg {

class Card;
class CatalogPane;
class FiguresPane;
class GridPane;
class LabelsPane;
class StepStrip;
class StudyInputsBar;

class FiguresStep : public QWidget {
  Q_OBJECT
public:
  explicit FiguresStep(AppContext ctx, QWidget *parent = nullptr);

protected:
  void changeEvent(QEvent *e) override;
  void showEvent(QShowEvent *e) override;

private:
  void applyStudyInputs();
  void retranslate();
  void loadTable();
  // The service read a table: its station, unless the study names it.
  void tableLoaded();
  void resolveStation();
  void showMessage();
  void refreshPanes();
  void showStatus();

  AppContext ctx_;
  api::CatalogService *cat_;
  bool shownOnce_ = false;
  StudyInputsBar *studyBar_;
  StepStrip *strip_;
  QPushButton *toCatalog_;
  Card *inputsCard_;
  QFormLayout *form_;
  QLabel *follow_, *status_;
  QLineEdit *table_, *stations_, *faults_, *stationCode_;
  QPushButton *tableBrowse_, *stationsBrowse_, *faultsBrowse_;
  QCheckBox *manualPosition_;
  QDoubleSpinBox *lat_, *lon_;
  QWidget *tableRow_, *stationsRow_, *stationRow_, *faultsRow_;
  QTabWidget *tabs_;
  CatalogPane *catalogPane_;
  LabelsPane *labelsPane_;
  FiguresPane *figuresPane_;
  GridPane *gridPane_;
};

} // namespace skg
