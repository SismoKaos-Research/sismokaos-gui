// catalog.*: the earthquake catalogue the catalogue tools read, and what is
// made of it:
//
//  - the catalogue: which one (the study's, the built-in list or a file of
//    one's own), read as a job; one file is read once for every service
//    that asks for it (readEvents(): the Map and the Indicators use it too)
//  - the filter the Catalog step applies (dates, magnitude, depth, a fault
//    zone, a circle or an area, homogenised magnitudes, declustering), the
//    events it keeps (as columns, or a range of rows for a table), their
//    summary and their export; the Map page's area as a call (applyArea)
//  - the fault lines the figures and the regions draw
//  - a station's feature table (the Figures step): the earthquakes around
//    the station in the table's period, the labelled windows, the metric
//    figures and the station comparison grid
//  - the sub-regions run (SOM, SOM + Mean Shift) and its maps
//
// Figures are drawn here into files (PNG or SVG) and the answer names the
// file; a client shows it.
//
//   catalog.changed         { state }     read, filtered, a message, faults
//   catalog.stationChanged  { station }   the table, the station, its events
//   catalog.gridChanged     { grid }      a comparison grid was built
//   catalog.regionsChanged  { regions }   a regions run started or ended
#pragma once

#include <QDate>
#include <QDateTime>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QPointer>
#include <QSize>
#include <QStringList>
#include <QTemporaryDir>
#include <QVariantMap>

#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include "analysis/events.h"
#include "analysis/faults.h"
#include "analysis/regionrun.h"
#include "api/service.h"
#include "cbi/table.h"
#include "fx/npy.h"

namespace skg {

class Job;

// Which catalogue the catalogue tools read.
enum class CatalogSource { Study, BuiltIn, File };

// Which events of the catalogue the Catalog step keeps: the Indicators'
// selection (a fault zone, a circle, a rectangle or polygons, homogenised
// magnitudes, declustering) and limits of its own.
struct CatalogFilter {
  cbi::CatalogSelection selection; // its `start` is not used: see `from`
  std::optional<QDate> from, to;   // UTC days, both included
  double minMag = 0;               // 0: every magnitude
  double maxDepthKm = 0;           // 0: every depth
  CatalogFilter() { selection.zone = cbi::CatalogSelection::Zone::None; }
  // Something is dropped.
  bool active() const;
  // "36.80–39.10° N · 36.20–40.10° E · from 2014-01-01 · M ≥ 2.0".
  QString text() const;
};
// The events `filter` keeps, oldest first; `log` gets a line per step.
// Throws std::runtime_error (a zone file that cannot be read).
std::vector<analysis::Event>
applyCatalogFilter(const std::vector<analysis::Event> &events,
                   const CatalogFilter &filter, QStringList *log = nullptr);

namespace api {

// The events of a catalogue, shared by everyone who reads the same file.
using CatalogEvents = std::shared_ptr<const std::vector<analysis::Event>>;

// Zones as the API (and the navigation contracts) name them: "none",
// "eafz", "geojson", "circle", "rect", "polygon".
QString zoneName(cbi::CatalogSelection::Zone z);
std::optional<cbi::CatalogSelection::Zone> zoneFromName(const QString &name);

QJsonObject toJson(const CatalogFilter &f);
// Fills `out` from the fields present; false with `error` set on a field of
// the wrong kind.
bool fromJson(const QJsonObject &o, CatalogFilter *out, Error *error);

class CatalogService : public Service {
  Q_OBJECT
public:
  explicit CatalogService(Backend &backend);
  ~CatalogService() override;
  void install(Dispatcher &d) override;

  // ---- reading a catalogue file once ----

  struct Read {
    CatalogEvents events;
    QString error;   // empty when read
    int points = -1; // a table of coordinates only: how many
  };
  using ReadDone = std::function<void(const Read &)>;
  // Reads a catalogue file as a job named `jobName`, or answers from what
  // was read before while the file is unchanged. `done` is called in this
  // thread unless `context` has gone: at once when the events are at hand
  // or `wait`, else when the job ends. Answers the job's id, or 0.
  quint64 readEvents(const QString &path, double utcOffsetHours, bool wait,
                     QObject *context, ReadDone done, const QString &jobName,
                     const QString &tool);
  // The events of a file read before and unchanged since, or null; and
  // events read elsewhere (a job of another service), kept for the next.
  CatalogEvents cached(const QString &path, double utcOffsetHours) const;
  void keep(const QString &path, double utcOffsetHours,
            const CatalogEvents &events);

  // ---- which catalogue ----

  struct Choice {
    CatalogSource source = CatalogSource::File;
    QString path; // for File; Study reads the open study's own
    double utcOffsetHours = 0;
  };
  // The user's own choice, remembered between sessions.
  Choice savedChoice() const;
  // The catalogue to read from now on (`remember`: as the user's own);
  // read at once when someone already wanted it.
  void choose(const Choice &c, bool remember);
  Choice choice() const { return choice_; }
  // The catalogue is needed: reads the chosen one (once). Without a choice
  // choiceNeeded() is emitted first (the Catalog step answers with
  // choose()), then the remembered one is used. Answers the job's id, or 0.
  quint64 want(bool wait = false);
  bool wanted() const { return wanted_; }
  // choose() and read, again when `force`.
  quint64 open(const Choice &c, bool remember, bool force, bool wait = false);

  bool loading() const { return loading_; }
  CatalogSource source() const { return source_; }
  // The file read, when it gave events; the file chosen, also when it holds
  // only coordinates (the Regions step reads those); a name in sentences.
  QString path() const { return path_; }
  QString file() const { return file_; }
  QString name() const { return name_; }
  double utcOffsetHours() const { return offset_; }
  CatalogEvents events() const { return events_; }
  QString message() const { return message_; }
  bool messageIsWarning() const { return warning_; }

  // ---- the filter and what it keeps ----

  // The filter (the one last set, remembered between sessions).
  CatalogFilter filter() const { return filter_; }
  // Sets the filter and, with `apply`, keeps its events (as a job for a
  // large catalogue unless `wait`); jobId gets the job's id or 0. A fault
  // zone without its file is catalog.zoneFileMissing, a polygon zone
  // without rings catalog.polygonMissing.
  bool setFilter(const CatalogFilter &f, bool apply, Error *error,
                 quint64 *jobId = nullptr, bool wait = false);
  // The Map page's area as the filter's zone, applied (the navigation
  // contract "analysis.catalog" {area: [latMin, latMax, lonMin, lonMax]}).
  bool applyArea(double latMin, double latMax, double lonMin, double lonMax,
                 Error *error, quint64 *jobId = nullptr, bool wait = false);
  bool filtering() const { return filtering_; }
  bool selectionReady() const { return selectionReady_; }
  // The events kept, oldest first.
  CatalogEvents kept() const { return kept_; }

  struct Summary {
    int kept = 0, total = 0;
    std::optional<double> mc;   // maximum curvature
    double first = 0, last = 0; // epochs of the first and last kept
    // The kept events start well above the small earthquakes.
    bool sparse = false;
    double floor = 0;
    int floorEvents = 0;
  };
  Summary summary() const;
  // Writes the kept events in the AFAD layout.
  bool exportCsv(const QString &path, int *count, Error *error) const;
  // Whether the kept events can go on to the Indicators (a file, not the
  // built-in list), and what goes ("indicators" navigation args).
  bool canHandOn() const;
  QVariantMap indicatorsArgs() const;

  // ---- fault lines ----

  QString savedFaultsPath() const;
  // Reads a fault shapefile (empty: none) as a job unless `wait`.
  void setFaults(const QString &path, bool wait = false);
  QString faultsPath() const { return faultsPath_; }
  const analysis::FaultIndex &faults() const { return *faults_; }

  // ---- a station's feature table ----

  QString savedTablePath() const;
  // Reads a feature table (a job unless `wait`); `remember` it as the
  // user's own. An empty or missing path clears it.
  quint64 setTable(const QString &path, bool remember, bool wait = false);
  bool tableLoading() const { return tableLoading_; }
  QString tablePath() const { return tablePath_; }
  std::shared_ptr<const fx::NpyTable> table() const { return table_; }
  bool hasTable() const { return table_ && table_->rows > 0; }
  double winSec() const { return winSec_; }
  // What the table's run metadata names as its station, and what a SCAP
  // folder (<results>/<STATION>/<event>/<channel>/) names.
  QString tableStation() const { return tableStation_; }
  QString folderStation() const { return folderStation_; }
  // The station: by hand (`position` given) or looked up in `stationList`
  // (empty: the built-in AFAD list). Answers its position, if known.
  std::optional<analysis::Station>
  setStation(const QString &code, std::optional<analysis::Station> position,
             const QString &stationList);
  QString station() const { return station_; }
  std::optional<analysis::Station> position() const { return position_; }
  // The table's span, UTC seconds; zero without a table.
  double spanStart() const { return spanStart_; }
  double spanEnd() const { return spanEnd_; }
  const std::vector<analysis::EventAtStation> &eventsAtStation() const {
    return eventsAtStation_;
  }
  std::optional<analysis::EventAtStation> mainEvent() const {
    return mainEvent_;
  }
  QString stationMessage() const { return stationMessage_; }
  bool stationMessageIsWarning() const { return stationWarning_; }
  // The events around the station with the fault nearest to each.
  struct StationEvent {
    analysis::EventAtStation e;
    QString faultName, faultSide;
    double faultKm = -1; // -1: no fault lines
  };
  std::vector<StationEvent> stationEvents() const;
  // The fault nearest to the station, when there are fault lines.
  struct FaultNear {
    QString name, side, type, slip;
    double km = 0;
  };
  std::optional<FaultNear> stationFault() const;
  QStringList plottableColumns() const;
  // The figure language ("tr", "en").
  QString lang() const;
  QJsonObject stationState() const;
  QJsonArray stationEventsJson() const;
  bool exportStationEvents(const QString &path, int *count, Error *error) const;

  // ---- figures ----

  struct Figure {
    enum class Kind { StationMap, Daily, Combined, Centred, Region };
    Kind kind = Kind::Daily;
    QString column, channel;
    QDate day;
    int windowDays = 7;
    std::optional<double> yMin, yMax; // both, or the automatic range
    double extentKm = 0;              // StationMap: 0 fits
    bool showFaults = true;           // StationMap
    int map = 0;                      // Region: regionMaps()' id
  };
  struct FigureFile {
    QString path;
    QSize size;   // pixels (PNG) or points (SVG)
    QString note; // a line on what is drawn
  };
  // Draws `f` into `path` (empty: a file of the service's own, overwritten
  // by the next figure of the same kind), as SVG at its natural size or as
  // PNG at `scale` times it.
  bool renderFigure(const Figure &f, const QString &path, bool svg,
                    double scale, FigureFile *out, Error *error) const;
  // Writes the daily figure of every day and the combined one into `dir`
  // as a job.
  quint64 exportDailyFigures(const Figure &f, const QString &dir, double scale,
                             Error *error);

  // ---- labels and the comparison grid ----

  struct Labels {
    int windows = 0, withEvents = 0;
    QString csvPath, npyPath;
  };
  // Labels the table's windows with the catalogue's earthquakes and writes
  // <stem>_etiketli.csv and .npy beside it.
  bool labelWindows(double winSec, Labels *out, Error *error);
  // Daily figures of several tables, stations down and days across, as one
  // picture (a job).
  quint64 buildGrid(const QStringList &tables, const QString &column,
                    int maxDays, Error *error);
  struct Grid {
    QString path; // empty: none built yet
    QSize size;
    int stations = 0, days = 0;
  };
  Grid grid() const { return grid_; }
  bool saveGrid(const QString &path, Error *error) const;

  // ---- sub-regions ----

  struct RegionsSettings {
    int methods = 0; // 0 both, 1 SOM, 2 SOM + Mean Shift
    int regions = 5, gridRows = 10, gridCols = 10, iterations = 5000;
    double quantile = 0.15;
    int seed = 42;
    QString area;
    bool marker = false;
    double markerLat = 0, markerLon = 0;
    QString markerLabel, provinces, cities;
    bool showCountries = true, showFaults = true, showCities = true;
    bool maps = true, svg = false;
    int dpi = 200;
    QString outDir;
  };
  RegionsSettings regionsSettings() const;
  // Remembers the settings and starts the run on the kept events (or the
  // catalogue file) as a job. Refused while one runs (catalog.busy) or when
  // the settings cannot be used.
  quint64 runRegions(const RegionsSettings &s, Error *error);
  bool regionsRunning() const { return regionsJob_ != nullptr; }
  quint64 regionsJobId() const;
  void stopRegions();
  // Whether a run can start: a catalogue file, or kept events.
  bool canRunRegions() const;
  struct RegionRow {
    QString method; // "SOM", "SOM–Mean Shift"
    int id = 0;
    double centerLat = 0, centerLon = 0;
    double latMin = 0, latMax = 0, lonMin = 0, lonMax = 0;
    int count = 0;
    QString file, path; // the region's own catalogue
  };
  // The last finished run: its folder, regions and maps.
  bool regionsDone() const;
  QString regionsOutDir() const;
  QList<RegionRow> regionRows() const;
  QList<QPair<int, QString>> regionMaps() const;
  // The catalogue file of row `row` when it is there, and its name ("SOM,
  // region 3").
  QString regionCatalog(int row, QString *name = nullptr) const;
  QString regionsMessage() const { return regionsMessage_; }
  bool regionsMessageIsWarning() const { return regionsWarning_; }
  QJsonObject regionsState() const;

  QJsonObject state() const;

signals:
  // want() has no choice yet: the Catalog step answers with choose().
  void choiceNeeded();
  void loadingChanged();
  void catalogChanged();
  void selectionChanged();
  void filterChanged();
  void messageChanged();
  void faultsChanged();
  void stationChanged();
  // A feature table was read (or cleared).
  void tableLoaded();
  void gridChanged();
  void regionsChanged();

private:
  struct Pending {
    quint64 job = 0;
    struct Waiter {
      QPointer<QObject> context;
      bool hasContext = false;
      ReadDone done;
    };
    std::vector<Waiter> waiters;
  };
  struct Cached {
    QString key;
    qint64 size = 0;
    QDateTime modified;
    CatalogEvents events;
  };
  struct RegionsRun {
    analysis::RegionRunOptions options;
    analysis::RegionRunResult result;
    bool done = false;
  };
  void remember(const QString &key, qint64 size, const QDateTime &modified,
                const CatalogEvents &events);
  quint64 load(const Choice &c, bool wait, bool force);
  quint64 applyFilter(const CatalogFilter &f, bool wait);
  void recompute();
  void say(const QString &message, bool warning = false);
  void sayStation(const QString &message, bool warning = false);
  void sayRegions(const QString &message, bool warning = false);
  void changed();
  void stationChangedNow();
  void saveFilter() const;
  void saveChoice(const Choice &c) const;
  bool regionOptions(const RegionsSettings &s, analysis::RegionRunOptions *o,
                     std::shared_ptr<const std::vector<analysis::Event>> *sel,
                     QString *error);
  QString figurePath(const QString &slot, bool svg) const;

  // Reading.
  QHash<QString, std::shared_ptr<Pending>> pending_;
  std::vector<Cached> cache_; // the latest first
  // The catalogue.
  Choice choice_;
  bool hasChoice_ = false, wanted_ = false, loading_ = false;
  QString key_;
  CatalogSource source_ = CatalogSource::File;
  QString path_, file_, name_;
  double offset_ = 0;
  CatalogEvents events_, kept_;
  CatalogFilter filter_;
  bool filtering_ = false, selectionReady_ = false;
  int filterSerial_ = 0;
  QString message_;
  bool warning_ = false;
  // Faults.
  QString faultsPath_;
  std::shared_ptr<const analysis::FaultIndex> faults_;
  // The station.
  QString tablePath_, tableStation_, folderStation_;
  std::shared_ptr<const fx::NpyTable> table_;
  bool tableLoading_ = false;
  int tableSerial_ = 0;
  double winSec_ = 200;
  QString station_;
  std::optional<analysis::Station> position_;
  std::vector<analysis::EventAtStation> eventsAtStation_;
  std::optional<analysis::EventAtStation> mainEvent_;
  double spanStart_ = 0, spanEnd_ = 0;
  QString stationMessage_;
  bool stationWarning_ = false;
  // The grid.
  Grid grid_;
  // Regions.
  std::shared_ptr<RegionsRun> regions_;
  QPointer<Job> regionsJob_;
  QString regionsMessage_;
  bool regionsWarning_ = false;
  QString provincesPath_, citiesPath_;
  std::shared_ptr<const analysis::ShapeLayer> provinces_;
  std::vector<analysis::City> cities_;
  // Figures drawn for a client.
  std::unique_ptr<QTemporaryDir> figures_;
};

QString name(CatalogSource s); // "study", "builtIn", "file"

} // namespace api
} // namespace skg
