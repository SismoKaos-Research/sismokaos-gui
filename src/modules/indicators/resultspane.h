// The result of an indicators run, shown from its output folder (so an
// older run can be opened too): one button per indicator (b-value,
// a-value, ΔM, E^(1/2), η, μ, M_mean, and the rest) switching the figure,
// the figure's variants (plain, each moving average, Bollinger bands), the
// window table on demand, and the export of the shown figure. The folder
// shown, its table and figures are the indicators service's; the pane is
// their view.
#pragma once

#include <QAbstractTableModel>
#include <QList>
#include <QWidget>

#include "api/indicatorsservice.h"

class QButtonGroup;
class QComboBox;
class QLabel;
class QPushButton;
class QTableView;

namespace skg {

class FigureView;

class IndicatorTableModel : public QAbstractTableModel {
  Q_OBJECT
public:
  IndicatorTableModel(const api::IndicatorsService *svc,
                      QObject *parent = nullptr);
  // The service shows another table.
  void reset();
  int rowCount(const QModelIndex &parent = {}) const override;
  int columnCount(const QModelIndex &parent = {}) const override;
  QVariant data(const QModelIndex &index, int role) const override;
  QVariant headerData(int section, Qt::Orientation o, int role) const override;

private:
  const cbi::IndicatorTable &table() const { return svc_->shown().table; }
  const api::IndicatorsService *svc_;
};

class IndicatorsResultsPane : public QWidget {
  Q_OBJECT
public:
  IndicatorsResultsPane(api::IndicatorsService *svc, QWidget *parent = nullptr);
  // Shows what the service shows.
  void refresh();
  // Shows an output folder: its *_pencereler.csv and PNGs.
  void showFolder(const QString &dir);
  // Shows nothing: no table, no figure, "No run yet".
  void clear();
  // The folder shown, or empty.
  QString shownFolder() const { return svc_->shown().dir; }
  // The indicator buttons' keys, in order: the start of the figure names
  // each one shows ("" for the rest).
  static QStringList indicatorKeys();
  // Shows the figures of indicator `index` (of indicatorKeys()).
  void showIndicator(int index);
  // The figure shown, or empty.
  QString shownFigure() const { return shown_; }
  int figureCount() const { return int(svc_->shown().figures.size()); }

protected:
  void changeEvent(QEvent *e) override;

private:
  void retranslate();
  void showFigure(const QString &path);
  void openFolder();
  void chooseFolder();
  void exportFigure();

  api::IndicatorsService *svc_;
  QString shown_;
  IndicatorTableModel *model_;
  QTableView *table_;
  QButtonGroup *chips_;
  QList<QPushButton *> chipButtons_;
  QComboBox *variant_;
  FigureView *view_;
  QLabel *info_;
  QPushButton *tableToggle_, *export_, *open_, *choose_;
};

} // namespace skg
