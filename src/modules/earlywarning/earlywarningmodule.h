// The Early warning tab: a launcher for ayzek (third_party/ayzek, GPL-3.0-
// or-later), which is shipped beside the application and not ported. The
// tab is the form of a run; the early-warning service (api/
// earlywarningservice.h) checks it, runs ayzek as a job and reads the
// alarms, magnitudes and locations it prints, which the tab shows as a
// table beside the full log, with the counts of its final report.
#pragma once

#include <QAbstractTableModel>
#include <QWidget>

#include "api/earlywarningservice.h"
#include "core/module.h"

class QComboBox;
class QCheckBox;
class QDoubleSpinBox;
class QGroupBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QPushButton;
class QSpinBox;
class QTabWidget;
class QTableView;

namespace skg {

class Job;

class EarlyWarningModule : public Module {
  Q_OBJECT
public:
  using Module::Module;
  QString id() const override { return QStringLiteral("earlywarning"); }
  QString title() const override { return tr("Early warning"); }
  QString description() const override {
    return tr("Runs ayzek, the earthquake early-warning pipeline, on "
              "replayed miniSEED files or a live SeedLink stream");
  }
  QStringList requiredTools() const override {
    return {QStringLiteral("ayzek")};
  }
  QWidget *createWidget(AppContext &ctx, QWidget *parent) override;
};

// The tagged lines of a run (ALARM, PLOC, PDMAG, LOCATE, ...), newest last:
// a view of the service's events.
class AyzekEventsModel : public QAbstractTableModel {
  Q_OBJECT
public:
  enum Column { Tag, Alarm, Time, Text, ColumnCount };
  explicit AyzekEventsModel(api::EarlyWarningService *service,
                            QObject *parent = nullptr);
  int rowCount(const QModelIndex &parent = {}) const override;
  int columnCount(const QModelIndex &parent = {}) const override;
  QVariant data(const QModelIndex &index, int role) const override;
  QVariant headerData(int section, Qt::Orientation o, int role) const override;

private:
  api::EarlyWarningService *service_;
  int shown_ = 0; // the service's events announced so far
};

class EarlyWarningWidget : public QWidget {
  Q_OBJECT
public:
  EarlyWarningWidget(AppContext ctx, QWidget *parent = nullptr);
  // A station sent from the Map (Navigator "earlywarning" with "station"
  // and "network"): a replay reads files, not a station, so the input
  // becomes the live stream and NET.STA joins its streams. Without a
  // network, or while a run goes on, nothing changes and the status says
  // why. True when the station was taken.
  bool takeStation(const QVariantMap &args);
  QString streams() const;
  bool live() const;

protected:
  void changeEvent(QEvent *e) override;

private:
  void retranslate();
  api::EarlyWarningService &ew() const;
  void refreshInstall();
  void chooseExecutable();
  void addFiles();
  void removeFiles();
  void browseInto(QLineEdit *field, bool directory, const QString &filter);
  // The form as the fields have it, and the fields from a form.
  api::EarlyWarningForm form() const;
  void fill(const api::EarlyWarningForm &f);
  void modeChanged();
  void run();
  void stop();
  void onLine(const QString &line);
  void serviceChanged();
  void openOutputDir();
  void say(const QString &message, bool warning = false);
  void updateControls();

  AppContext ctx_;
  bool wasRunning_ = false;

  // Installation
  QLabel *installLabel_, *install_;
  QPushButton *installBrowse_, *installReset_;
  // Run
  QTabWidget *tabs_;
  QLabel *modeLabel_;
  QComboBox *mode_;
  QGroupBox *replayBox_, *liveBox_, *commonBox_;
  QListWidget *files_;
  QPushButton *addFiles_, *removeFiles_;
  QLabel *speedLabel_, *fromLabel_, *catalogLabel_;
  QDoubleSpinBox *speed_;
  QLineEdit *from_, *catalog_;
  QPushButton *catalogBrowse_;
  QLabel *serverLabel_, *streamsLabel_, *archiveLabel_, *durationLabel_;
  QLineEdit *server_, *streams_, *archive_;
  QPushButton *archiveBrowse_;
  QSpinBox *duration_;
  QLabel *detectorLabel_, *minStationsLabel_, *thresholdLabel_,
      *triggerWindowsLabel_, *instantLabel_, *releaseLabel_, *locateLabel_,
      *outputLabel_, *sitesLabel_, *stationsLabel_, *modelsLabel_, *extraLabel_;
  QComboBox *detector_, *locate_;
  QSpinBox *minStations_, *triggerWindows_;
  QDoubleSpinBox *threshold_, *instant_, *release_;
  QCheckBox *assess_, *scores_, *verbose_, *noMagnitude_;
  QLineEdit *output_, *stations_, *models_, *extra_;
  QPushButton *outputBrowse_, *stationsBrowse_, *modelsBrowse_;
  QPlainTextEdit *sites_;
  QPushButton *run_, *stop_;
  QLabel *status_;
  // Results
  AyzekEventsModel *events_;
  QTableView *eventsView_;
  QLabel *summary_;
  QPlainTextEdit *log_;
  QPushButton *openOutput_;
  QLabel *licence_;
};

} // namespace skg
