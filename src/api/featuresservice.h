// features.*: feature extraction. The configuration the two Features steps
// edit (Filter and window, Chaos features) is one, held here: its settings
// and bands, the folders a run outside the study reads and writes, the
// calibration to reuse. With a study, a case and station give the station,
// its folder, its position, the period read and the study's catalogue
// (applyCase); a run of the study's recipe goes through the Runs page
// (runs.*), a run here is the one "without a study".
//
//   features.changed        {}                the configuration or the folders
//   features.runChanged     { jobId }         a run started (its job) or
//                                             ended (null)
//   features.resultsChanged { dir }           a run wrote into the output
//                                             folder
//
// Also here: the checks before a run, the dry run, a preview of one hour of
// a station's traces as the features see them, the files of the output
// folder and their contents, and the rules the editor shows (windows a day,
// the columns a run writes).
//
// The configuration crosses the API in the layout of config.json (the file
// the Rust and Python tools read), with its own snake_case keys.
//
// See api/service.h for the rules a service keeps and docs/API.md for the
// conventions of its methods and events.
#pragma once

#include <QJsonObject>
#include <QList>
#include <QPointer>
#include <QStringList>
#include <QVariantMap>

#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include "api/service.h"
#include "fx/config.h"

class QSettings;

namespace skg {
class Job;
namespace study {
struct Recipe;
} // namespace study
} // namespace skg

namespace skg::api {

// The strips of the steps: the study's features recipe, how many cells of
// it are still to run, and the active cell's state.
struct FeaturesRecipeState {
  QString recipeId, recipeName;
  int revision = 0;
  int toRun = 0;
  QString cell;         // the cell's state (CellState), or empty
  bool running = false; // the cell runs now
  QJsonObject toJson() const;
};

// One hour of a station, filtered and decimated as the features see it.
struct FeaturesPreview {
  std::vector<double> e, n, z;
  double fs = 0, startEpoch = 0;
  double freqmin = 0, freqmax = 0;
  QJsonObject toJson() const;
};

struct FeaturesColumns {
  QStringList chaos, stats, cross;
  QJsonObject toJson() const;
};

struct FeaturesResultFile {
  QString name, path;
  qint64 bytes = 0;
  QJsonObject toJson() const;
};

// A file of the output folder, read for showing: a table (the feature
// tables) or a text (a calibration, a stream's sidecar, anything else).
struct FeaturesResult {
  bool table = false;
  QString summary;
  QStringList columns;
  QList<QStringList> rows; // the first maxRows
  int totalRows = 0;
  QString text;
  QJsonObject toJson() const;
};

class FeaturesService : public Service {
  Q_OBJECT
public:
  explicit FeaturesService(Backend &backend);
  ~FeaturesService() override;
  void install(Dispatcher &d) override;

  // ---- the configuration ----

  // The settings both steps edit, without the folders (read from the
  // config file remembered, the first time).
  const fx::Config &config();
  void setConfig(const fx::Config &cfg);
  // A band copying the single-band settings.
  void addBand();
  bool setBand(int index, const fx::Band &band, Error *error);
  void removeBands(const QList<int> &indices);

  // The folders and the calibration of a run here, remembered.
  QString dataDir() const;
  QString outDir() const;
  QString configPath() const;
  QString calibrationFile() const;
  bool reuseCalibration() const { return reuseCalibration_; }
  QString bandFilter() const { return bandFilter_; }
  // An empty output folder becomes "results" under the data folder.
  void setDataDir(const QString &dir);
  void setOutDir(const QString &dir);
  void setCalibrationFile(const QString &path);
  void setReuseCalibration(bool on);
  void setBandFilter(const QString &names);
  // features.unreadable, features.notObject.
  bool loadConfig(const QString &path, Error *error);
  // `path` empty: the config file remembered; features.noPath when there
  // is none. `saved` gets where it went.
  bool saveConfig(const QString &path, QString *saved, Error *error);
  QJsonObject state(); // FeaturesState

  // ---- the study ----

  // The station, its folder and position, the period read (the case's
  // span) and the study's catalogue from a case of the open study. Without
  // a station only the period. False when there is no such case.
  bool applyCase(const QString &caseId, const QString &station, Error *error);
  // The settings as a study recipe's: the config as text, without what
  // belongs to a station, a case or the study.
  QVariantMap recipeSettings();
  // The study's features recipe (the first of the tool), or null.
  const study::Recipe *recipe() const;
  FeaturesRecipeState recipeState(const QString &caseId,
                                  const QString &station) const;

  // ---- a run here ----

  // The config of a run: the settings, the folders, the calibration, the
  // bands asked for.
  fx::Config assembled();
  // The checks before a run: features.noDataDir, features.noOutDir,
  // features.badBands, features.invalid (details.problems),
  // features.noCalibration (a full run without a catalogue or a
  // calibration). `warnings` gets what is worth saying anyway.
  bool check(bool full, QList<fx::Config> *runs, QStringList *warnings,
             Error *error);
  // What a run would do, as lines.
  QStringList dryRun(Error *error);
  // `warnings` gets what is worth saying anyway, also when it does not
  // start.
  quint64 run(bool preprocessOnly, QStringList *warnings, Error *error);
  bool stop();
  quint64 runningJob() const;

  // ---- the preview ----

  // The config the preview of a case's station reads (its files, as a run
  // of the case would choose them); the assembled one without a case.
  fx::Config previewConfig(const QString &caseId, const QString &station);
  // Reads the first hour-long block of `cfg`'s data off this thread;
  // `done` gets it (or an error: features.previewNothing,
  // features.previewFailed, features.previewStopped) unless another preview
  // started meanwhile. Stopped by stopPreview().
  void
  preview(const fx::Config &cfg,
          std::function<void(const FeaturesPreview &, const Error &)> done);
  void stopPreview();

  // ---- results ----

  static QList<FeaturesResultFile> results(const QString &dir);
  static FeaturesResult readResult(const QString &path, int maxRows = 2000);
  // A .npy or .csv table; false with `error` set when it cannot be read.
  static bool readTable(const QString &path, int maxRows, QStringList *columns,
                        QList<QStringList> *rows, int *total, QString *error);

  // ---- the rules the editor shows ----

  // Windows in a day without gaps (fx::windowStarts' count).
  static int windowsPerDay(int winSec, int stepSec);
  // Days the period read spans; 0 when it is open.
  static int periodDays(const QString &fromIso, const QString &toIso);
  // The columns a run writes, per component and between them.
  static FeaturesColumns columns(bool chaosOnly);

signals:
  void changed();
  void runChanged();
  void resultsChanged(const QString &dir);

private:
  void emitChanged();
  void emitRun();
  QSettings *settings() const;

  std::optional<fx::Config> config_;
  bool reuseCalibration_ = false;
  QString bandFilter_;
  QPointer<Job> running_;
  std::shared_ptr<std::atomic_bool> previewStop_;
};

} // namespace skg::api
