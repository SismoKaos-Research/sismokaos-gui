// Whole days from an FDSN service (KOERI by default) beside a campaign.
#pragma once

#include <QWidget>

#include "tdvms/campaign.h"

class QLineEdit;
class QDateEdit;
class QSpinBox;
class QCheckBox;
class QPushButton;
class QTableView;
class QLabel;

namespace skg {

class LedgerModel;
namespace api {
class TdvmsService;
}

class FdsnPane : public QWidget {
  Q_OBJECT
public:
  explicit FdsnPane(api::TdvmsService *service, QWidget *parent = nullptr);
  void setCampaign(const tdvms::Campaign &c);
  void reload();
  // Fills the form (a case's station and span, sent from the Cases page).
  // An empty network keeps the one in the form.
  void prefill(const QString &station, const QString &network,
               const QDate &firstDay, const QDate &dayAfterLast);
  // The station code in the form, as typed.
  QString station() const;
  // The service address and the channel pattern in the form.
  QString service() const;
  QString channels() const;
  // Why Fetch cannot be pressed now, or nothing.
  QString blockedReason() const;

signals:
  // The station code in the form changed.
  void stationChanged(const QString &code);
  // The service or the channel pattern changed.
  void defaultsChanged();

protected:
  void changeEvent(QEvent *e) override;

private:
  void start();
  void retranslate();
  void updateButtons();

  api::TdvmsService *api_;
  tdvms::Campaign campaign_;
  bool running() const;
  LedgerModel *model_;
  QTableView *table_;
  QLineEdit *station_;
  QLineEdit *network_;
  QLineEdit *channels_;
  QLineEdit *service_;
  QDateEdit *start_;
  QDateEdit *end_;
  QSpinBox *retries_;
  QCheckBox *planOnly_;
  QCheckBox *retryFailed_;
  QPushButton *go_;
  QPushButton *stop_;
  QLabel *where_;
  QLabel *why_;
};

} // namespace skg
