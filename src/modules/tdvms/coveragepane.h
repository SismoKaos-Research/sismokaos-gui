// Coverage of a campaign's archives: per station and channel, the fraction
// present, the gaps with their reasons, and a timeline across the request.
#pragma once

#include <QWidget>

#include "api/tdvmsservice.h"

class QTableWidget;
class QPlainTextEdit;
class QPushButton;
class QCheckBox;
class QLabel;

namespace skg {

namespace api {
class TdvmsService;
}

class CoveragePane : public QWidget {
  Q_OBJECT
public:
  explicit CoveragePane(api::TdvmsService *service, QWidget *parent = nullptr);
  void setCampaign(const QString &ledgerPath, const QString &raw);

protected:
  void changeEvent(QEvent *e) override;

private:
  void compute();
  void show(const api::TdvmsCoverage &report);
  void showGaps(int row);
  void retranslate();

  api::TdvmsService *service_;
  QString ledgerPath_, raw_;
  api::TdvmsCoverage report_;
  QList<QPair<int, int>> rowIndex_; // table row -> (station, channel)
  QTableWidget *table_;
  QPlainTextEdit *gaps_;
  QPushButton *compute_;
  QCheckBox *refresh_;
  QLabel *summary_;
};

} // namespace skg
