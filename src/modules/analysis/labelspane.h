// Earthquake labels for the loaded table: writes <stem>_etiketli.csv and
// .npy beside it and previews the result.
#pragma once

#include <QWidget>

#include "api/catalogservice.h"

class QLabel;
class QPushButton;
class QTableView;
class QDoubleSpinBox;

namespace skg {

class NpyModel;

class LabelsPane : public QWidget {
  Q_OBJECT
public:
  explicit LabelsPane(api::CatalogService *cat, QWidget *parent = nullptr);
  void refresh();

protected:
  void changeEvent(QEvent *e) override;

private:
  void retranslate();
  void run();

  api::CatalogService *cat_;
  QLabel *info_, *result_;
  QDoubleSpinBox *winSec_;
  QPushButton *run_;
  NpyModel *model_;
  QTableView *preview_;
};

} // namespace skg
