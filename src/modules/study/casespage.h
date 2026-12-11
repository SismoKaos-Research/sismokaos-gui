// The Cases page: the study's inputs (the catalog and the waveform folders),
// the list of cases, and the selected case with its map, its stations and
// what the waveform folders hold of each, its catalog zone and its span.
//
// Laid out as cards: a toolbar (add from the map, from the catalog, a
// reference date, More, the filter), the study's inputs, the cases table
// and the map of where they are on the left, the selected case on the
// right. The selected case is the study's active case (study/activecase.h):
// choosing a row chooses it for every page, and a case chosen in the
// context bar is selected here.
//
// Navigator::show("cases", args) selects args "case" (and "station"); with
// args "addEvents" (a list of maps with "id", "time" as a UTC QDateTime,
// "lat", "lon", "depth" in km, "m" and "place": what the Map page hands
// over) it opens the add-from-catalog dialog on exactly those earthquakes,
// all chosen, for the user to confirm their names, span and stations.
//
// What the page does to the study, and what it shows of the cases and their
// stations, is the cases service's (api/casesservice.h, through ctx.api):
// the page lays it out, asks the questions the service answers with an
// error code (cases.staleRuns, cases.inputs.shiftsCases), and calls again.
#pragma once

#include <QSet>
#include <QWidget>

#include <functional>
#include <vector>

#include "analysis/events.h"
#include "api/casesservice.h"
#include "core/module.h"
#include "study/study.h"

class QComboBox;
class QDialog;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;
class QStackedWidget;
class QTableWidget;
class QToolButton;
class QMenu;

namespace skg {

namespace study {
class ActiveCase;
}
class Card;
class CaseMap;

class CasesPage : public QWidget {
  Q_OBJECT
public:
  CasesPage(AppContext &ctx, QWidget *parent = nullptr);

  // Asks the user a yes/no question before a change that costs something
  // (finished runs going stale). Tests replace it; the default is a message
  // box.
  static std::function<bool(QWidget *parent, const QString &title,
                            const QString &text)>
      confirm;

  // How many finished runs of the case would no longer be current after the
  // change from `before` to `after`.
  static int runsMadeStale(const study::Study &before,
                           const study::Study &after, const QString &caseId);

  // What the buttons and menus do, also for tests. Each asks through
  // `confirm` before a change that costs finished runs.
  // The ids of the selected cases, in the order of the table.
  QStringList selectedIds() const;
  // Adds the cases; one whose id names an existing case replaces that
  // case's name, span and stations and keeps its folder.
  bool addCases(const QList<study::Case> &cases);
  // Removes the selected cases. They can be put back with restoreRemoved()
  // until the study is closed; their result folders are not touched, so
  // their runs come back with them.
  void removeCase();
  QStringList removedCases() const; // names, the last removed first
  bool restoreRemoved(int index = 0);
  bool setSpanOf(const QStringList &ids, int days);
  // For each case: the nearest `n` stations within `km` that have waveforms
  // in its span (stationsToStartWith).
  bool applyStationRule(const QStringList &ids, int n, double km);
  QString duplicateCase(const QString &id); // the new case's id
  // Sends the Data page the stations and the period of these cases.
  void getWaveformsFor(const QStringList &ids);
  // Opens the add-from-catalog dialog on exactly these earthquakes, all
  // chosen (the "addEvents" request above). Returns whether cases were
  // added.
  bool addEvents(const std::vector<analysis::Event> &events);
  // The "addEvents" list of a request, as events; an item without a valid
  // time is left out.
  static std::vector<analysis::Event> eventsFromArgs(const QVariantList &list);
  // How the add-from-catalog dialog is shown (default: exec()); tests
  // replace it. Returns the dialog's result.
  static std::function<int(QDialog *)> runDialog;
  // Files and folders dropped on the page: a catalog (asked first, with
  // what it holds), waveform folders, or a StationXML file.
  void handleDrop(const QStringList &paths);

protected:
  void changeEvent(QEvent *e) override;
  void showEvent(QShowEvent *e) override;
  bool eventFilter(QObject *o, QEvent *e) override;
  void dragEnterEvent(QDragEnterEvent *e) override;
  void dropEvent(QDropEvent *e) override;

private:
  void retranslate();
  void refresh();  // the study changed
  void showCase(); // the selection changed
  void saveCase(); // the detail fields changed
  void addFromCatalog();
  void addNear(const QStringList &stations); // the same, filtered to these
  // The dialog on `events` as its whole list, or on the study's catalog.
  bool openAddDialog(const QStringList &stations,
                     const std::vector<analysis::Event> *events);
  // The study's active case (null in tests that make none), followed both
  // ways.
  study::ActiveCase *active() const;
  void followActive();
  void selectCase(const QString &id);
  // What the context bar says of the active case's waveforms.
  void updateStatus();
  void setSummary(const QString &text);
  void getCatalog();
  void updateBuiltIn();
  void openSetup();
  void addReference();
  void chooseCatalog();
  void applyFilter();
  // Whether the study can be changed from this window (it holds its lock).
  bool editable() const;
  void updateEditable();
  void fillMenu(QMenu *menu);
  void saveTableState();
  void fitColumns();
  void tickNearest();
  void untickAll();
  void offsetChosen(int index);
  void openWaveforms();
  void chooseStationFolder();
  void clearStationFolder();
  void getWaveforms();
  void updateWaveSummary();
  void updateStationButtons();
  api::CasesService &cases() const;
  // A refusal of the service: the banner says why; a save that failed also
  // puts the page back to what is saved. Returns false.
  bool failed(const api::Error &e);
  void saved(); // a change was saved: a save error shown before goes
  // Calls `call` without, and after the question with, leave to make
  // finished runs stale; `question` gets how many.
  bool withStale(const std::function<bool(bool allowStale, api::Error *)> &call,
                 const QString &title,
                 const std::function<QString(int)> &question);
  void selectRows(const QStringList &ids);
  void showBanner(const QString &text);
  QString currentId() const;
  QString selectedStation() const;

  AppContext ctx_;
  api::WaveScan *scan_;    // the service's
  quint64 refreshJob_ = 0; // the refresh of the built-in lists going on
  bool updating_ = false;
  QList<study::StationRef> candidates_;

  QStackedWidget *stack_;
  QLabel *noStudy_;
  QLabel *banner_;
  QLabel *lockNote_;   // why nothing can be changed, when nothing can
  QPushButton *reload_; // the study file changed on disk: read it again
  QWidget *inputs_;
  QLabel *catalogLabel_, *dataLabel_, *waveSummary_;
  QLineEdit *catalog_;
  QLabel *catalogFacts_; // how many events, how far down the magnitudes go
  QPushButton *catalogBrowse_, *waveButton_;
  QPushButton *catalogGet_, *catalogUpdate_, *setup_;
  QComboBox *catalogTime_;
  QPushButton *fromMap_, *add_, *addRef_, *remove_, *coverageButton_;
  QPushButton *more_;
  QLineEdit *filter_;
  QPushButton *scanJob_, *tickNearest_, *untickAll_;
  QString tableStateOf_; // the study whose column widths are applied
  int stationSort_ = 0;  // 0 ticked first then nearest, 2 distance, 4 coverage
  bool choosing_ = false; // the active case is being set from here
  Card *inputsCard_, *casesCard_, *mapCard_, *detailCard_;
  QTableWidget *table_;
  QWidget *detail_;
  QLineEdit *name_;
  QLabel *facts_;
  CaseMap *map_;
  QLabel *stationsTitle_, *stationHint_;
  QTableWidget *stationTable_;
  QPushButton *folder_, *folderClear_, *getWave_, *next_;
  QLabel *zoneLabel_, *spanLabel_;
  QComboBox *zone_;
  QDoubleSpinBox *radius_;
  QSpinBox *span_;
};

} // namespace skg
