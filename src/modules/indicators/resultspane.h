// The result of an indicators run, shown from its output folder (so an
// older run can be opened too): one button per indicator (b-value,
// a-value, ΔM, E^(1/2), η, μ, M_mean, and the rest) switching the figure,
// the figure's variants (plain, each moving average, Bollinger bands), the
// window table on demand, and the export of the shown figure.
#pragma once

#include <QAbstractTableModel>
#include <QList>
#include <QWidget>

#include <memory>

#include "cbi/table.h"
#include "modules/indicators/indicatorsmodule.h"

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
  explicit IndicatorTableModel(QObject *parent = nullptr);
  void setTable(cbi::IndicatorTable table);
  int rowCount(const QModelIndex &parent = {}) const override;
  int columnCount(const QModelIndex &parent = {}) const override;
  QVariant data(const QModelIndex &index, int role) const override;
  QVariant headerData(int section, Qt::Orientation o, int role) const override;

private:
  cbi::IndicatorTable table_;
};

class IndicatorsResultsPane : public QWidget {
  Q_OBJECT
public:
  IndicatorsResultsPane(std::shared_ptr<IndicatorsState> state,
                        QWidget *parent = nullptr);
  // Shows the state's result.
  void refresh();
  // Shows an output folder: its *_pencereler.csv and PNGs.
  void showFolder(const QString &dir);
  // Shows nothing: no table, no figure, "No run yet".
  void clear();
  // The folder shown, or empty.
  QString shownFolder() const { return dir_; }
  // The indicator buttons' keys, in order: the start of the figure names
  // each one shows ("" for the rest).
  static QStringList indicatorKeys();
  // Shows the figures of indicator `index` (of indicatorKeys()).
  void showIndicator(int index);
  // The figure shown, or empty.
  QString shownFigure() const { return shown_; }
  int figureCount() const { return int(figures_.size()); }

protected:
  void changeEvent(QEvent *e) override;

private:
  struct Figure {
    QString label; // "b_value", "b_value  ·  MA 7"
    QString key;   // the name without the run's prefix
    QString path;
  };
  void retranslate();
  void showFigure(const QString &path);
  void openFolder();
  void chooseFolder();
  void exportFigure();

  std::shared_ptr<IndicatorsState> state_;
  QString dir_, shown_;
  QList<Figure> figures_;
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
