// The metric figures: one day, all days, or a window around the main event,
// for any plottable column; export of the shown figure, or of every daily
// figure into a folder as a job.
#pragma once

#include <QWidget>

#include "api/catalogservice.h"

class QComboBox;
class QDateEdit;
class QSpinBox;
class QDoubleSpinBox;
class QCheckBox;
class QPushButton;
class QLabel;

namespace skg {

class FigureView;

class FiguresPane : public QWidget {
  Q_OBJECT
public:
  explicit FiguresPane(api::CatalogService *cat, QWidget *parent = nullptr);
  void refresh();

protected:
  void changeEvent(QEvent *e) override;

private:
  enum Mode { Daily, Combined, Centred };
  void retranslate();
  void redraw();
  void exportShown(bool svg);
  void exportAllDaily();
  void updateControls();
  // The figure the controls describe.
  api::CatalogService::Figure figure() const;

  api::CatalogService *cat_;
  QComboBox *column_, *mode_, *channel_;
  QDateEdit *day_;
  QSpinBox *windowDays_, *dpi_;
  QCheckBox *autoRange_;
  QDoubleSpinBox *yMin_, *yMax_;
  QPushButton *exportPng_, *exportSvg_, *exportAll_;
  QLabel *note_;
  FigureView *view_;
};

} // namespace skg
