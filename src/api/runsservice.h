// runs.* and recipes.*: the recipes, and the matrix of runs: the cell of
// every recipe on every case and station, the queue of cells waiting to run,
// starting and stopping runs, and their logs.
//
//   runs.changed       {}           the cells were read again from disk (the
//                                   study changed, a run ended, a refresh, a
//                                   new filter): runs.matrix has news
//   runs.queueChanged  { status }   the queue, the running cells, the batch or
//                                   the note about them moved
//
// The cells are read from disk when something that can change them happens
// and kept; runs.matrix answers from what was read. The rows are those the
// filter (runs.setFilter) lets through; "Run missing and stale" and the
// counts act on those rows, a step's request (runs.queueRecipe) on every row
// of the study.
//
// Cells run as jobs (study::runCell in a TaskJob), at most "runs/atOnce" at
// a time; the others wait in the queue, in the order they were asked for. A
// batch (runs.queueMissing) also takes the cells that become runnable on its
// way (a classification after its features). Stopping a run on its own
// leaves the queue; cancelling one otherwise (the jobs panel, runs.stopAll)
// ends the batch and empties the queue.
//
// The service never asks: a request that needs a yes first answers with an
// error whose code says what to ask (runs.confirm, runs.confirmAgain,
// runs.littleSpace, recipes.makesStale) and whose message is the question;
// the caller asks and calls again with the answer.
#pragma once

#include <QDateTime>
#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVariant>

#include <atomic>
#include <functional>
#include <memory>
#include <optional>

#include "api/service.h"
#include "study/runinfo.h"
#include "study/runs.h"
#include "study/study.h"

namespace skg {
class Job;
} // namespace skg

namespace skg::api {

// A row of the matrix: a case, and one of its stations (empty for a case
// without stations).
struct RunsRow {
  QString caseId, station;
  QJsonObject toJson() const;
};

// One cell: a recipe on a case and station. The station of a per-case tool
// (indicators) is empty: one cell serves every station row of the case.
struct RunsCellRef {
  QString caseId, station, recipeId;
  QJsonObject toJson() const;
  static bool fromJson(const QJsonObject &o, RunsCellRef *out, Error *error);
};

// What goes on in a cell beside what its folder says.
struct RunsLive {
  bool running = false;
  quint64 jobId = 0;   // running: its job
  bool queued = false; // waits in the queue
  int place = 0;       // queued: its place, 1 is next
  // In a batch, a cell that waits for another (a classification for its
  // features) and follows it by itself: that cell, in words.
  QString waitsFor;
  QJsonObject toJson() const;
};

// One cell, with everything that can be done with it.
struct RunsCellInfo {
  RunsCellRef ref;
  QString key; // "case|station|recipe"
  study::Cell cell;
  RunsLive live;
  QString log;      // the log to show: the working folder's while running
  QString folder;   // the run's folder, else the failed run's; empty if none
  QString upstream; // a classification: the features recipe it reads
  bool runnable = false; // can be queued now
  // The cell's button does something: runs it, stops it, or takes it out
  // of the queue (also when the study may not be run into).
  bool canRun = false;
  bool recalibrate = false; // features: a kept calibration can be made anew
  QJsonObject toJson() const;
};

// The queue and what runs, in numbers.
struct RunsStatus {
  bool open = false;
  // Why nothing can be run into the study now, or empty.
  QString locked;
  int running = 0;
  // Cells waiting: the queue, and in a batch those that follow another.
  int queued = 0;
  int queueLength = 0; // the queue alone
  int atOnce = 1;
  int runnable = 0; // what "Run missing and stale" would queue now
  bool batch = false;
  QDateTime batchStarted; // invalid when no batch is counted
  int batchDone = 0, batchAsked = 0;
  qint64 batchMs = 0; // how long the finished runs of the batch took
  // About the last request or the next cell: too little disk space, nothing
  // that could run.
  QString note;
  QJsonObject toJson() const;
};

// A piece of a run's log, read on from where the reader was.
struct RunsLogChunk {
  QString path;
  bool exists = false, readable = false;
  qint64 next = 0;        // where to read on from
  bool restarted = false; // the file became shorter: read again from its start
  bool cut = false;       // its beginning was left out (a very long log)
  bool partial = false;   // only a line not yet ended came: nothing to show
  QString text;           // whole lines, without the last line break
  QJsonObject toJson() const;
};

// A setting of a recipe as the recipe table shows it.
struct RecipeLine {
  QString key, value;
  bool fitted = false; // fitted per case rather than fixed
  QJsonObject toJson() const;
};

struct RunsQueueOptions {
  bool fresh = false;         // features: compute the calibration anew
  bool bulk = false;          // asked for as a group: confirmed with its count
  bool confirmed = false;     // runs.confirm / runs.confirmAgain answered yes
  bool littleSpaceOk = false; // runs.littleSpace answered yes
};

enum class RunsShow { All, Attention, NotDone, Going };

class RunsService : public Service {
  Q_OBJECT
public:
  explicit RunsService(Backend &backend);
  ~RunsService() override;
  void install(Dispatcher &d) override;

  // Free bytes on the disk that holds a folder (-1: unknown); the disk is
  // asked by default, a test answers instead.
  std::function<qint64(const QString &dir)> freeSpace;

  // ---- recipes

  // The recipe a new one of `tool` starts from: its defaults, a
  // classification bound to the study's first features recipe.
  // `needsFeatures`: a classification, and the study has no features recipe
  // to take its table from.
  std::optional<study::Recipe>
  draftRecipe(const QString &tool, bool *needsFeatures, Error *error) const;
  // Adds `r` as a new recipe (revision 1, an id made from its name); its id.
  QString addRecipe(const study::Recipe &r, Error *error);
  // Saves the name and settings of the recipe `edited.id`. A changed setting
  // raises the revision; when that makes finished runs stale, refused with
  // recipes.makesStale (details.count) unless `confirmStale`. A setting of
  // another kind than it had: recipes.invalidSetting.
  bool updateRecipe(const study::Recipe &edited, bool confirmStale,
                    int *madeStale, Error *error);
  // How many finished runs saving `edited` would make stale.
  int staleAfter(const study::Recipe &edited) const;
  bool renameRecipe(const QString &id, const QString &name, Error *error);
  // A copy under a new name, revision 1; the copy's id.
  QString duplicateRecipe(const QString &id, const QString &name, Error *error);
  bool removeRecipe(const QString &id, Error *error);
  // The names of the recipes that take their table from `id`.
  QStringList dependants(const QString &id) const;
  // The recipe's settings as the page lists them.
  QList<RecipeLine> recipeLines(const QString &id) const;
  // The sensors a features recipe's "channels" may name (study::sensorChoices).
  QStringList sensorChoices() const;

  // A setting's value as one line of text; text of several lines or a long
  // one is said as "(text, N lines)".
  static QString settingText(const QVariant &v);
  static bool isLongText(const QVariant &v);
  // Text typed for a setting, as the kind the setting had (`old`).
  static QVariant parseSetting(const QVariant &old, const QString &text,
                               bool *ok);
  // A value given for a setting, as the kind it had; false when it is of
  // another kind.
  static bool coerceSetting(const QVariant &old, const QVariant &value,
                            QVariant *out);
  // A features configuration with its own calibration catalog taken out.
  static QString withStudyCatalog(const QString &configJson);
  static bool fittedPerCase(const study::Recipe &r, const QString &key);

  // ---- the matrix

  void setFilter(const QString &text, RunsShow show);
  QString filterText() const { return filterText_; }
  RunsShow filterShow() const { return show_; }
  // Reads every cell from disk again.
  void refresh();
  const QList<RunsRow> &rows() const { return rows_; }
  int allRows() const { return allRows_; }
  // The cell of a shown row and a recipe column (the study's order).
  const study::Cell *cellAt(int row, int column) const;
  RunsLive liveAt(int row, int column) const;
  RunsCellRef refAt(int row, int column) const;
  QString keyAt(int row, int column) const;
  // One cell, also of a row the filter hides.
  std::optional<RunsCellInfo> cellInfo(const RunsCellRef &ref) const;
  QJsonObject matrixJson() const;

  // ---- the queue

  RunsStatus status() const;
  // How many cells wait (the queue and the cells that follow another): what
  // the window counts outside the jobs table.
  int waiting() const;
  // The cells in the queue, in order ("case|station|recipe").
  QStringList queued() const;
  QList<RunsCellRef> queuedCells() const;
  bool batchRunning() const { return runAll_; }
  int atOnce() const;
  QString lockProblem() const;

  // Queues those of `cells` that can run. Returns how many more cells are
  // queued or running than before. Errors: study.notOpen, runs.locked,
  // runs.nothingToRun, runs.confirmAgain / runs.confirm (unless
  // options.confirmed), runs.noSpace, runs.littleSpace (unless
  // options.littleSpaceOk).
  int queue(const QList<RunsCellRef> &cells, const RunsQueueOptions &options,
            Error *error);
  // "Run missing and stale": a batch of every missing, stale or failed cell
  // of the shown rows, and of those that become runnable on the way.
  bool queueMissing(bool littleSpaceOk, Error *error);
  // A step's "Run": the missing, stale and failed cells of a recipe on every
  // row of the study, of a case, or of one row; asked for as a group when
  // there are several. Returns how many more cells are queued or running.
  int queueRecipe(const QString &recipeId, const QString &caseId,
                  const QString &station, const RunsQueueOptions &options,
                  Error *error);
  // Stops these cells' runs, or takes them out of the queue; the other runs
  // and the queue go on.
  void stop(const QList<RunsCellRef> &cells);
  // Stops every run started here and empties the queue.
  void stopAll();

  // ---- what ran

  QList<study::Activity> activity() const;
  // Reads `path` on from `from` (0: from the start; a very long log from its
  // last two megabytes).
  static RunsLogChunk readLog(const QString &path, qint64 from);

  static QString key(const QString &caseId, const QString &station,
                     const QString &recipeId);

signals:
  void changed();      // runs.changed
  void queueChanged(); // runs.queueChanged

private:
  struct Queued {
    RunsRow row;
    QString recipeId, key;
    bool fresh = false;
  };
  void reload();
  void prune();
  void syncLive();
  void announceQueue();
  void onTick();
  bool busy(const QString &key) const;
  RunsLive liveOf(const QString &caseId, const QString &station,
                  const study::Recipe &r, const study::Cell *cell) const;
  QList<QPair<RunsRow, QString>> runnable() const;
  bool spaceAllows(const QList<QPair<RunsRow, QString>> &wants,
                   bool littleSpaceOk, Error *error);
  void enqueue(const RunsRow &row, const study::Recipe &r, bool fresh);
  bool dequeue(const QString &key);
  bool start(const RunsRow &row, const study::Recipe &r, bool fresh);
  void pump();
  QString dirOf(const QString &key) const;
  int going() const; // cells queued or running

  QString filterText_;
  RunsShow show_ = RunsShow::All;
  QList<RunsRow> rows_;
  QList<QList<study::Cell>> cells_; // rows_ by the study's recipes
  int allRows_ = 0;

  QHash<QString, QPointer<Job>> running_;
  // Set while a cell's worker is still in its run, also after the job was
  // cancelled: the same cell is not started twice.
  QHash<QString, std::shared_ptr<std::atomic<bool>>> working_;
  QSet<QString> attempted_;
  bool runAll_ = false;
  QList<Queued> queue_;
  // Runs stopped one by one: their ending does not end the batch.
  QSet<QString> stoppingOne_;
  QSet<QString> live_; // the run folders entered in LiveRuns
  // The batch going on: when it began, what it has finished, and how long
  // those took together.
  QDateTime batchStarted_;
  int batchDone_ = 0, batchAsked_ = 0;
  qint64 batchMs_ = 0;
  QString note_;           // see RunsStatus::note
  bool noteWaits_ = false; // the note is about a cell still in the queue
  QTimer tick_;            // while workers run: notices that they have left
};

} // namespace skg::api
