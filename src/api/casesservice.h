// cases.*: the cases of the open study and the inputs they are made from:
// adding, editing and removing cases (by hand, from the catalogue, from the
// map's picks, reference dates), the stations of a case (candidates round the
// epicentre, the chosen ones, their waveform coverage), and the study's inputs
// (catalogue, station list, waveform folders, extra stations), with the scan
// of the waveform folders.
//
//   cases.removedChanged          the cases that can be put back changed
//   cases.scanChanged   { scan }  the waveform scan moved or ended
//   cases.inputs.catalogFetched   a catalogue download ended
//   cases.inputs.builtInRefreshed a refresh of the built-in lists ended
//
// Every edit goes through StudyStore::update, so it ends in study.changed.
// A change that would make finished runs stale is refused with
// cases.staleRuns (details: { count }) unless allowStale is set: the caller
// asks, then calls again.
//
// The computations the pages and dialogs show (the stations round an
// epicentre and what the waveform folders hold of them, the catalogue
// search, what picked earthquakes would be added as, a reference date's
// stations and warnings) are also static functions over a Study, so that a
// dialog working on a study it was handed uses the same rules.
//
// See api/service.h for the rules a service keeps and docs/API.md for the
// conventions of its methods and events.
#pragma once

#include <QDate>
#include <QDateTime>
#include <QElapsedTimer>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QPair>
#include <QPointer>
#include <QStringList>
#include <QVariantList>

#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include "analysis/events.h"
#include "api/service.h"
#include "study/catalogs.h"
#include "study/runinfo.h"
#include "study/study.h"
#include "study/waveindex.h"
#include "tdvms/http.h"

class QSettings;

namespace skg {
class Job;
class JobModel;
namespace study {
class StudyStore;
} // namespace study
} // namespace skg

namespace skg::api {

// ---- the scan of the waveform folders ----

// Scans every waveform folder of the open study as jobs: first which
// stations are there (fast), then the exact coverage. The index file in the
// study folder is rewritten as the scan goes; `updated` says when.
class WaveScan : public QObject {
  Q_OBJECT
public:
  WaveScan(study::StudyStore *store, JobModel *jobs, QSettings *settings,
           QObject *parent = nullptr);

  bool running() const { return !job_.isNull(); }
  // The running scan job's id, or 0.
  quint64 jobId() const;
  // Does nothing while a scan is running or no study is open. A folder that
  // is there but lists nothing (a drive that is not connected) keeps what
  // the index knows of it, unless `forgetEmpty` is set: only when the user
  // said its files are gone.
  void start(bool forgetEmpty = false);
  void cancel();
  // Stops a running scan and waits (the event loop keeps turning) until it
  // has ended and saved, at most `timeoutMs`. For changing the study's
  // waveform folders: no scan works on a list that is being edited. Not a
  // stop "by the user": start() may be called again right after. True when
  // no scan is running at the end.
  bool stopAndWait(int timeoutMs = 20000);
  // The waveform folders that are on disk but hold nothing now, while the
  // index knows files of them (absolute paths).
  QStringList unavailable() const;
  // Whether the last scan was stopped with cancel(): such a scan is not
  // taken up again behind the user's back.
  bool stoppedByUser() const { return stoppedByUser_; }
  // "Reading coverage: 12%, about 9 min left" while running, or how the last
  // scan ended. `detail` is the same with the amounts and the speed.
  QString status() const { return status_; }
  QString detail() const { return detail_; }

  // How many files the exact scan reads at once: the setting, or what suits
  // the machine when it is 0 (automatic).
  static int workers(const QSettings *settings);

signals:
  void updated(); // the index changed, or the status did

private:
  // What a running scan job may ask about, from its own thread: the ids of
  // the folders the study lists right now. A folder taken off the list
  // while the scan runs must not come back into the index with the scan's
  // next save.
  struct Live;
  void run(study::ScanPass pass);
  void studyChanged();
  QString rootsKey() const; // ids and paths of the study's folders

  study::StudyStore *store_;
  JobModel *jobs_;
  QSettings *settings_;
  QPointer<Job> job_;
  QString status_, detail_;
  QElapsedTimer sinceUpdate_;
  bool stoppedByUser_ = false;
  bool halting_ = false;     // stopAndWait(): do not go on to the next pass
  bool again_ = false;       // the folders changed under the scan: once more
  bool forgetEmpty_ = false; // of the scan that is running
  QString scannedRoots_;     // rootsKey() when the running scan started
  std::shared_ptr<Live> live_;
};

// ---- what the pages show, as plain values ----

// A row of the cases table: what the waveform folders hold of the ticked
// stations in the span, and how many runs are finished and current.
struct CasesRow {
  QString id;
  int stations = 0, withData = 0; // ticked; with waveforms in the span
  int runsDone = 0, runsTotal = 0;
  QJsonObject toJson() const;
};

// A station offered for a case, and what the study's waveform folders hold
// of it in the case's span.
struct CasesCandidate {
  study::StationRef station;
  bool ticked = false;
  // Share of the span's days with data, 0..1; -1 when nothing is known of
  // it from the index (an own folder, a station the folders do not hold).
  double coverage = -1;
  QString waveforms;       // the cell's words (waveformCell)
  bool hasData = false;    // the folders hold anything of it
  bool dataInSpan = false; // ... in the span
  // Some sensor has all of E, N and Z (true when nothing is known).
  bool threeComponents = true;
  QStringList channels; // what the files hold, when known
  QJsonObject toJson() const;
};

enum class CasesStationOrder { Ticked, Distance, Coverage };

// The selected case on the Cases page: its candidates (its own stations
// first, then the nearest of the list), and what is wrong with them.
struct CasesDetail {
  QString caseId;
  QList<CasesCandidate> candidates;
  int withoutData = 0; // ticked, with no waveforms at all
  int outsideSpan = 0; // ticked, with waveforms but none in the span
  // Some ticked station lacks waveforms in the span: the next step is
  // getting them.
  bool lacking = false;
  QJsonObject toJson() const;
};

// A change to one case; what is not set stays.
struct CasesEdit {
  std::optional<QString> name, place;
  std::optional<QDateTime> time;
  std::optional<double> lat, lon, depthKm, magnitude;
  // Station codes, in the order they are to be kept; each is looked up
  // among the case's candidates and keeps what the case knew of it.
  std::optional<QStringList> stations;
  std::optional<study::Zone::Kind> zone;
  std::optional<double> zoneKm; // the circle's radius, or the fault buffer
  std::optional<int> spanDays;
};

// A case taken out of the study in this session, with where it was.
struct CasesRemoved {
  study::Case c;
  int position = 0;
};

// What the catalogue of the study is picked from, worked out once for a
// study: the station list, and the stations the waveform folders hold.
struct CasesPickContext {
  std::vector<analysis::Station> stations; // list and extra stations
  QStringList haveData; // codes found in the waveform folders, sorted
  std::vector<analysis::Station> haveStations;   // of those, with places
  QHash<QString, QPair<QDate, QDate>> haveRange; // their data, first to last
  bool estimated = false; // the exact scan has not read every file
  static CasesPickContext of(const study::Study &s);
};

// The filters of the add-from-catalogue list.
struct CasesFilter {
  double minMagnitude = 5.0;
  QString place;         // the place contains this (folded)
  QDate from, to;        // UTC days, both included; invalid: no limit
  double maxDepthKm = 0; // 0: any depth
  // Only earthquakes a station with waveforms (within stationKm) covers in
  // the span before them.
  bool covered = false;
  QStringList nearStations; // only within nearKm of one of these codes
  double nearKm = 100;
  double stationKm = 150;
  int spanDays = 365;
  // 0 time, 1 magnitude, 2 depth, 3 nearest filter station, 4 place.
  int sortColumn = 1;
  bool descending = true;
};

struct CasesSearch {
  std::vector<int> passing; // indices into the events, in the order asked
  std::vector<analysis::Station> filterStations; // the codes resolved
  QStringList unknown; // codes typed that the list does not have
  bool byStation = false;
  // Per event (all of them): the nearest filter station and its distance.
  std::vector<QString> nearestCode;
  std::vector<double> nearestKm;
};

// What to do with a chosen earthquake that is already a case of the study.
enum class CasesDuplicates { Skip, Replace, AddAgain };

// One chosen earthquake.
struct CasesPick {
  int event = -1; // index into the events
  QString name;   // empty: named after its place and year
  // Codes to tick; unset: the rule (filter stations, else the nearest with
  // data in the span).
  std::optional<QStringList> stations;
};

struct CasesPlanOptions {
  int spanDays = 365;
  int nearestN = 3;
  double stationKm = 150;
  double nearKm = 100;
  std::vector<analysis::Station> filterStations;
  CasesDuplicates duplicates = CasesDuplicates::Skip;
  bool given = false;   // the events were handed over (from the map)
  bool builtIn = false; // the events are the built-in list
};

struct CasesPlanItem {
  int event = -1;
  study::Case c;       // as it would be added
  QString existingId;  // the case this earthquake already is, or empty
  QStringList unknown; // codes typed that the list does not have
  QStringList notes;   // what is wrong with it, for its row
};

struct CasesPlan {
  QList<CasesPlanItem> items;
  QList<study::Case> toAdd; // after the duplicates rule
  int already = 0;          // chosen earthquakes that are cases already
  QStringList warnings;     // under the tables
  QJsonObject toJson() const;
};

// The stations offered for one chosen earthquake.
struct CasesEventStations {
  QList<study::StationRef> near; // the nearest (and ticked ones further)
  QStringList ticked;
  int within = 0; // stations within the radius
  double radiusKm = 0;
};

struct CasesReferenceDraft {
  QString name; // empty: "Reference"
  QDateTime time;
  double lat = 0, lon = 0;
  QString placeOf; // a case whose place, zone and stations are borrowed
  int spanDays = 365;
};

struct CasesReferencePlan {
  study::Case c; // without stations
  QList<study::StationRef> candidates;
  QStringList ticked; // what is ticked (to start with, or as given)
  QStringList notes;
  QJsonObject toJson() const;
};

struct CasesCoverageStation {
  QString code;
  double lat = 0, lon = 0;
};

struct CasesCoverageResult {
  // Indices into the events given, of those with magnitude >= minMag.
  std::vector<int> covered, missed;
  int considered() const { return int(covered.size() + missed.size()); }
};

// The question before a catalogue file is taken: what it holds.
struct CasesCatalogFacts {
  bool ok = false;
  int events = 0;
  QDate first, last;
  double floor = 0;
  bool sparse = false; // too thin for the indicators and the calibration
  QJsonObject toJson() const;
};

using HttpFactory = std::function<std::unique_ptr<tdvms::Http>()>;

class CasesService : public Service {
  Q_OBJECT
public:
  explicit CasesService(Backend &backend);
  void install(Dispatcher &d) override;

  // ---- reading ----

  // The station list with the study's extra stations; read again only when
  // either changes. Empty when it cannot be read.
  const std::vector<analysis::Station> &stationList();
  QList<CasesRow> rows() const;
  // Null when there is no such case.
  std::optional<CasesDetail>
  detail(const QString &caseId,
         CasesStationOrder order = CasesStationOrder::Ticked);
  // Finished runs of the cases (what leaves the tables with them), and
  // their names.
  int finishedRuns(const QStringList &ids, QStringList *names = nullptr) const;

  // ---- editing ----

  // Adds the cases; one whose id names an existing case replaces that
  // case's name, span and stations and keeps its folder. `ids` gets the ids
  // of the cases added or replaced.
  bool add(const QList<study::Case> &cases, bool allowStale, QStringList *ids,
           Error *error);
  // True with nothing saved when the edit changes nothing.
  bool edit(const QString &id, const CasesEdit &change, bool allowStale,
            Error *error);
  // Takes the cases out; they can be put back with restore() until the
  // study is closed. Their result folders are not touched.
  bool remove(const QStringList &ids, Error *error);
  const QList<CasesRemoved> &removed() const { return removed_; }
  // Puts back removed()[index]; `id` gets its id (its own again, unless
  // another case took it meanwhile).
  bool restore(int index, QString *id, Error *error);
  QString duplicate(const QString &id, Error *error); // the copy's id
  bool setSpan(const QStringList &ids, int days, bool allowStale, Error *error);
  // For each case: the nearest `n` stations within `km` that have
  // waveforms in its span (stationsToStartWith).
  bool applyStationRule(const QStringList &ids, int n, double km,
                        bool allowStale, Error *error);
  // Ticks the three nearest candidates with waveforms in the span that are
  // not ticked yet; cases.noStationWithData when there is none.
  bool tickNearest(const QString &id, bool allowStale, Error *error);
  // The folder a ticked station's files are read from; empty: the study's
  // waveform folders.
  bool setStationFolder(const QString &id, const QString &code,
                        const QString &path, Error *error);
  QString freeCaseId(const QString &name) const;
  // Adds a reference date with the ticked stations; returns its id.
  QString addReference(const CasesReferenceDraft &draft,
                       const QStringList &ticked, Error *error);
  // The earthquakes picked on the map (the Cases page's "addEvents"
  // request), added with their default name, span and stations.
  bool addEvents(const std::vector<analysis::Event> &events,
                 const CasesPlanOptions &options, QStringList *ids,
                 Error *error);
  // What the Data page needs to get the waveforms of these cases (the
  // arguments of Navigator::show("tdvms", …)); empty with `error` set when
  // there is nothing to get.
  QJsonObject waveformRequest(const QStringList &ids, Error *error) const;

  // ---- the study's inputs ----

  QJsonObject inputs(); // CasesInputs
  // Empty: the built-in list.
  bool setCatalog(const QString &path, Error *error);
  // Moves the earthquake cases to the same events read with the new
  // offset; cases.inputs.shiftsCases (details: { cases, hours }) unless
  // allowShift. `lost` gets the cases not found at the shifted time.
  bool setUtcOffset(double hours, bool allowShift, int *lost, Error *error);
  // The setup dialog's choices at once: the catalogue (empty: built-in,
  // which also puts the offset back to 0) and the list of waveform folders
  // as it is to be.
  bool applySetup(const QString &catalog, double hours,
                  const QStringList &folders, Error *error);
  // Adds waveform folders (none twice, none inside another) and scans.
  bool addWaveRoots(const QStringList &paths, study::Study::RootsAdded *added,
                    Error *error);
  bool removeWaveRoot(const QString &id, Error *error);
  // The folder now lives at `path`; whatever else the study names under
  // the old place follows it.
  bool moveWaveRoot(const QString &id, const QString &path, Error *error);
  bool setStationCoordinates(const QString &code, const QString &network,
                             double lat, double lon, Error *error);
  // Coordinates from a StationXML file. With `onlyIndexed`, only stations
  // the waveform folders hold are taken. `taken` and `read` get the counts.
  bool addStationXml(const QString &path, bool onlyIndexed, int *taken,
                     int *read, Error *error);
  bool setStationList(const QString &path, Error *error);
  // The user found `oldPath` at `newPath` (Study::relocate).
  int relocate(const QString &oldPath, const QString &newPath, Error *error);
  static CasesCatalogFacts catalogFacts(const QString &path,
                                        double utcOffsetHours);
  // Downloads a catalogue as a job. Without `outDir` a study must be open:
  // the file goes into its folder and, when the job ends well, becomes the
  // study's catalogue (times in UTC). Null with `error` set when it cannot
  // start. With `outDir` the file goes there and no study is touched or
  // needed. `catalogFetchEnded` says how it went, and the file written.
  Job *fetchCatalog(const study::CatalogQuery &query, const QString &serviceId,
                    Error *error, HttpFactory http = {},
                    const QString &outDir = {});
  // The period, area and magnitude the cases need, as the download dialog
  // proposes them (whole days; a default area and period without cases).
  study::CatalogQuery proposedFetch() const;
  static study::CatalogQuery proposedFetchFor(const study::Study &s);
  // The waveform folders `listed` would become with `paths` added
  // (Study::addWaveRoots' rule), without touching a study.
  static QStringList previewWaveRoots(const QString &studyDir,
                                      const QStringList &listed,
                                      const QStringList &paths,
                                      study::Study::RootsAdded *added);
  // Why a request cannot be sent (empty when it can). `custom`: the address
  // was typed, not chosen.
  static QString fetchProblem(const study::CatalogQuery &q, bool custom);
  // Brings the built-in station and earthquake lists up to date as a job.
  Job *refreshBuiltIn(Error *error);
  // Measures the study's run folders off this thread; `done` gets the
  // items and the free bytes of its disk (-1 when unknown).
  void measureDisk(
      std::function<void(const QList<study::DiskItem> &, qint64 freeBytes)>
          done);
  // Removes those of `paths` that are leftovers; returns the bytes freed.
  qint64 cleanUpDisk(const QStringList &paths, QStringList *failed,
                     Error *error);
  static QList<study::DiskItem> leftovers(const QList<study::DiskItem> &all);

  // The HTTP client the downloads use (the catalogue, the built-in lists);
  // unset: the application's own. Tests give a stand-in.
  void setHttp(HttpFactory http) { http_ = std::move(http); }

  // ---- the waveform scan ----

  WaveScan &scan() { return *scan_; }
  // Scans the folders that were never scanned or changed since (a
  // download on the Data page), and takes up an exact scan that was cut
  // short; does nothing otherwise.
  void scanIfChanged();
  QJsonObject scanState() const; // CasesScanState

  // ---- the rules, over a study ----

  // How many finished runs of the case would no longer be current after
  // the change from `before` to `after`.
  static int staleRuns(const study::Study &before, const study::Study &after,
                       const QString &caseId);
  static bool hasWaveformsOf(const study::Study &s,
                             const study::StationRef &st);
  static bool hasWaveformsIn(const study::Study &s, const study::StationRef &st,
                             const QDateTime &from, const QDateTime &to);
  static bool operatingIn(const study::StationRef &st, const QDateTime &from,
                          const QDateTime &to);
  static QString waveformNote(const study::Study &s,
                              const study::StationRef &st,
                              const QDateTime &from, const QDateTime &to);
  static QString waveformCell(const study::Study &s,
                              const study::StationRef &st,
                              const QDateTime &from, const QDateTime &to);
  static QStringList stationsWithWaveforms(const study::Study &s);
  static QStringList stationsToStartWith(const study::Study &s,
                                         const QList<study::StationRef> &near,
                                         const QDateTime &from,
                                         const QDateTime &to, int n);
  static QList<CasesRow> rowsOf(const study::Study &s);
  static std::optional<CasesDetail>
  detailOf(const study::Study &s,
           const std::vector<analysis::Station> &stations,
           const QString &caseId, CasesStationOrder order);
  // The candidates of a case: its own stations, then the nearest of the
  // list it does not tick.
  static QList<study::StationRef>
  candidatesOf(const study::Case &c,
               const std::vector<analysis::Station> &stations);

  // The add-from-catalogue dialog.
  static CasesSearch search(const study::Study &s, const CasesPickContext &ctx,
                            const std::vector<analysis::Event> &events,
                            const CasesFilter &filter, bool given);
  static CasesEventStations eventStations(const study::Study &s,
                                          const CasesPickContext &ctx,
                                          const analysis::Event &e,
                                          const CasesPlanOptions &options,
                                          const QStringList &keepTicked);
  static CasesPlan plan(const study::Study &s, const CasesPickContext &ctx,
                        const std::vector<analysis::Event> &events,
                        const QList<CasesPick> &picks,
                        const CasesPlanOptions &options);
  // The case `e` already is, or empty.
  static QString existingCase(const study::Study &s, const analysis::Event &e);
  // The "addEvents" list of a request, as events; an item without a valid
  // time is left out.
  static std::vector<analysis::Event> eventsFromArgs(const QVariantList &list);

  // The add-a-reference-date dialog: the case as the fields have it, the
  // stations offered, what is ticked (to start with when `ticked` is
  // unset), and what is wrong.
  static CasesReferencePlan
  referencePlan(const study::Study &s,
                const std::vector<analysis::Station> &stations,
                const CasesReferenceDraft &draft,
                const std::optional<QStringList> &ticked = std::nullopt);

  // What the stations cover: the stations the waveform folders hold, with
  // coordinates from the list or the study (codes with none go to
  // `without`); the stations ticked in any case; the study's catalogue or
  // the built-in list (`source` says which; reads the file).
  static QList<CasesCoverageStation>
  coverageStationsWithWaveforms(const study::Study &s,
                                QStringList *without = nullptr);
  static QList<CasesCoverageStation>
  coverageStationsOfCases(const study::Study &s);
  static std::vector<analysis::Event> coverageEvents(const study::Study &s,
                                                     QString *source);
  // An earthquake is covered when its epicentre lies within radiusKm of at
  // least one station (great-circle distance).
  static CasesCoverageResult
  stationCoverage(const std::vector<analysis::Event> &events,
                  const QList<CasesCoverageStation> &stations, double radiusKm,
                  double minMag);

signals:
  void removedChanged();
  // `path`: the file written, empty when none was.
  void catalogFetchEnded(quint64 jobId, bool ok, const QString &text,
                         const QString &path);
  void builtInRefreshEnded(quint64 jobId, bool ok, const QString &text);

private:
  bool editStudy(const std::function<void(study::Study &)> &change,
                 Error *error);
  bool needOpen(Error *error) const;
  bool needCase(const QString &id, Error *error) const;
  // cases.staleRuns when the edit makes finished runs of `ids` stale and
  // that is not allowed.
  bool staleCheck(const std::function<void(study::Study &)> &change,
                  const QStringList &ids, bool allowStale, Error *error) const;
  const std::vector<analysis::Event> &pickingEvents(Error *error);
  void installCases(Dispatcher &d);
  void installInputs(Dispatcher &d);

  WaveScan *scan_;
  HttpFactory http_;
  QList<CasesRemoved> removed_;
  QString removedFrom_; // the study they belong to
  QStringList resumed_; // studies whose cut-short scan was taken up again
  QString stationsFrom_;
  std::vector<analysis::Station> stations_;
  QString eventsFrom_;
  std::vector<analysis::Event> events_;
};

} // namespace skg::api
