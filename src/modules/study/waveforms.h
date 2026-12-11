// Importing waveforms the user already has: the dialog that lists the
// study's waveform folders and shows what was found in them before any of it
// is used. The scan itself, and every change to the folders, is the cases
// service's (api/casesservice.h).
#pragma once

#include <QDialog>
#include <QObject>

#include <functional>
#include <vector>

#include "analysis/events.h"
#include "api/casesservice.h"
#include "core/module.h"
#include "study/study.h"
#include "study/waveindex.h"

class QLabel;
class QListWidget;
class QPushButton;
class QTableWidget;

namespace skg {

// A scan over the parts of an AppContext, for a test (or a tool) that wants
// one of its own; the pages use the service's (CasesService::scan()).
class WaveScan : public api::WaveScan {
  Q_OBJECT
public:
  explicit WaveScan(AppContext ctx, QObject *parent = nullptr)
      : api::WaveScan(ctx.study, ctx.jobs, ctx.settings, parent) {}
};

class WaveformsDialog : public QDialog {
  Q_OBJECT
public:
  // Works on the service's scan (ctx.api).
  explicit WaveformsDialog(AppContext ctx, QWidget *parent = nullptr);
  // The stations selected when "Find earthquakes near these…" closed the
  // dialog; empty otherwise.
  QStringList findNear() const { return findNear_; }
  // Adds the folders (none twice, none inside another) and scans them.
  void addFolders(const QStringList &paths);
  // "Scan again" asks before it forgets a folder that is there but lists
  // nothing; the answer comes from here (a message box unless a test sets
  // it). The text names the folders.
  std::function<bool(const QString &question)> confirmForget;

protected:
  void dragEnterEvent(QDragEnterEvent *e) override;
  void dropEvent(QDropEvent *e) override;

private:
  void refresh();
  void addFolder();
  void repoint();
  void removeFolder();
  void rescan();
  void typeCoordinates();
  void loadStationXml();
  void showSkipped();
  // Says what a refused change of the service was.
  void refused(const api::Error &e);

  AppContext ctx_;
  api::WaveScan *scan_;
  std::vector<analysis::Station> listed_; // the station list alone
  QString listedFrom_;
  QLabel *intro_, *status_, *problem_;
  QListWidget *folders_;
  QPushButton *add_, *repoint_, *remove_, *rescan_, *stop_;
  QTableWidget *table_;
  QPushButton *coords_, *xml_, *skipped_, *near_;
  QPushButton *coverage_; // what the selected stations cover, on a map
  QStringList findNear_;
};

} // namespace skg
