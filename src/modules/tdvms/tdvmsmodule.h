// The Data page. With a study open it starts from what a case needs: the
// guided panel (casedownloads.h) lists the case's stations, what the study
// has and what is missing, and downloads the rest in one step. Below it,
// under "All downloads", is the expert view: campaigns under a root folder,
// the chunk table, the run controls, and the Coverage, FDSN and Map panes.
// The work is TdvmsService's (api/tdvmsservice.h): the page shows it and
// asks the questions. Everything runs in-process; nothing shells out.
#pragma once

#include <QDate>
#include <QSystemTrayIcon>
#include <QVariantMap>
#include <QWidget>

#include "core/module.h"
#include "tdvms/campaign.h"

class QComboBox;
class QLineEdit;
class QSpinBox;
class QCheckBox;
class QPushButton;
class QPlainTextEdit;
class QTableView;
class QTabWidget;
class QLabel;
class QSortFilterProxyModel;
class QTimer;
class QVBoxLayout;

namespace skg {

namespace study {
class ActiveCase;
class Study;
struct Case;
} // namespace study
class Card;
class Job;
class LedgerModel;
namespace api {
class TdvmsService;
}
class CoveragePane;
class FdsnPane;

class TdvmsModule : public Module {
  Q_OBJECT
public:
  using Module::Module;
  QString id() const override { return QStringLiteral("tdvms"); }
  QString group() const override { return groups::kWaveform; }
  QString title() const override { return tr("Data"); }
  QString description() const override {
    return tr("AFAD/TDVMS download campaigns and FDSN pulls");
  }
  // The second step of a study: getting the waveforms of its cases.
  Section section() const override { return Section::Study; }
  QStringList requiredTools() const override { return {}; }
  QWidget *createWidget(AppContext &ctx, QWidget *parent) override;
  // One step, second of the waveform group (order 20).
  QList<Step> createSteps(AppContext &ctx, QWidget *parent) override {
    QList<Step> steps = Module::createSteps(ctx, parent);
    for (Step &s : steps)
      s.order = 20;
    return steps;
  }
};

class StationPickMap;
class CaseDownloads;

class TdvmsWidget : public QWidget {
  Q_OBJECT
public:
  TdvmsWidget(AppContext ctx, QWidget *parent = nullptr);

  // What a case needs (sent by the Cases page through the Navigator): keys
  // "stations" (list of codes), "start" and "end" (ISO UTC), and optionally
  // "network" and "case" (its name, shown). Fills the FDSN form and the plan
  // dialog; the bar at the top says what is wanted.
  void setWanted(const QVariantMap &args);
  // The folder a download files its archives under becomes one of the open
  // study's waveform folders, so the Cases and Runs pages find them. True
  // when the study did not know it yet.
  bool registerDownloadFolder(const QString &dir);
  // The guided panel (for tests, which replace what it reaches outside
  // with).
  CaseDownloads *guide() const { return guide_; }
  // The address requests are made with, in full; the field shows it masked
  // unless it is being edited.
  QString address() const;
  // A single station from the Map ("station", "network", "lat", "lon"; no
  // case, no dates) as setWanted()'s keys (the service's stationRequest()):
  // the station alone, its place as "stationLat"/"stationLon" (drawn when
  // the portal's list lacks it), the period left to the form.
  static QVariantMap stationRequest(const QVariantMap &args);

protected:
  void changeEvent(QEvent *e) override;
  bool eventFilter(QObject *o, QEvent *e) override;
  void showEvent(QShowEvent *e) override;

private:
  void retranslate();
  api::TdvmsService &svc() const;
  // What is wanted (the service's) into the bar, its station list (on
  // `current`, or the first), the forms and the map.
  void showWanted(int current = 0);
  void updateMapStations();
  bool running() const; // the expert run
  // The guided panel takes the active case of the open study.
  study::ActiveCase *active() const;
  void followActive();
  // What the context bar says of the active case's waveforms.
  void updateStatus();
  void chooseRoot();
  void setRoot(const QString &root, bool remember = true);
  // Guided or expert: which parts of the page show.
  void updateMode();
  void showDownload(const tdvms::Campaign &download);
  void setAddress(const QString &address);
  void refreshCampaigns();
  void selectCampaign(int index);
  void reloadLedger();
  void newCampaign();
  void plan();
  void applyWanted();
  // The map tab: a click adds a station to what is wanted or takes it out.
  void toggleStation(const QString &code);
  void updateStationMap();
  void ingest();
  void resetSelected();
  void startRun();
  void stopRun();
  void mailbox();
  void refreshCatalogs();
  void refreshStationDates();
  void updateControls();
  void notifyDesktop(const QString &title, const QString &body, bool urgent);
  tdvms::Campaign current() const;

  AppContext ctx_;
  QList<tdvms::Campaign> campaigns_;
  QTimer *ticker_;

  QLineEdit *root_;
  QPushButton *rootBrowse_;
  QComboBox *campaign_;
  QPushButton *newCampaign_;
  QPushButton *plan_;
  QPushButton *ingest_;
  QPushButton *refresh_;
  QPushButton *catalogs_;
  QPushButton *dates_;

  QLineEdit *address_;
  QSpinBox *slots_;
  QSpinBox *interval_;
  QCheckBox *exitWhenDone_;
  QCheckBox *dryRun_;
  QCheckBox *once_;
  QPushButton *mailbox_;
  QPushButton *start_;
  QPushButton *stop_;
  QLabel *runNote_;
  QPlainTextEdit *status_;

  QTabWidget *tabs_;
  LedgerModel *ledger_;
  QSortFilterProxyModel *filter_;
  QComboBox *stateFilter_;
  QTableView *table_;
  QPushButton *reset_;
  CoveragePane *coverage_;
  FdsnPane *fdsn_;
  StationPickMap *stationMap_;
  QString planStation_; // the station in the open plan dialog
  QSystemTrayIcon *tray_ = nullptr;

  QWidget *wantedBar_;
  QLabel *wantedText_;
  QComboBox *wantedStation_;
  QPushButton *wantedPlan_;
  QPushButton *wantedFdsn_;
  QPushButton *wantedClose_;
  QPushButton *showJobs_;

  CaseDownloads *guide_;
  bool followPending_ = false; // the active case changed while away
  Card *advancedCard_;         // the expert view
  QWidget *split_;             // its run controls and tabs
  QVBoxLayout *pageLayout_;
  QPushButton *advanced_; // "All downloads": shows the expert view
  QWidget *topBar_;
  QWidget *left_;
  QLabel *why_;          // why buttons of the expert view are off
  QString addressValue_; // what address_ stands for while it shows a mask
};

} // namespace skg
