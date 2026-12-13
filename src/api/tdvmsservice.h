// tdvms.*: getting waveforms. Two ways through it:
//
//  - the guide: what a case needs (the arguments the Cases page sends,
//    cases.waveformRequest), what the study's waveform folders already hold
//    of it, and one step that keeps a download for the study (under
//    <study>/downloads), writes the requests for every station, registers
//    the folders with the study and starts the transfers as jobs; an
//    unfinished download of the study is offered again;
//  - the expert view: campaigns under a root folder, their ledgers (the
//    requests, one per station and window), planning a station's windows,
//    the run that submits and fetches (the supervisor, as a job), FDSN
//    pulls, the coverage of the archives, the mailbox and the catalogues.
//
//   tdvms.guideChanged    {}                 tdvms.guide has news
//   tdvms.downloadChanged { ledger }         the study's download was made
//                                            or written to
//   tdvms.ledgerChanged   { ledger }         a ledger was written (a plan,
//                                            an FDSN pull, a reset)
//   tdvms.runChanged      { state }          a run or a pull started or ended
//   tdvms.coverageReady   { coverage }       a coverage reading ended
//   tdvms.stationsChanged {}                 the station list or its dates
//                                            were fetched again
//   tdvms.notice          { title, body, urgent }  a run wants attention (the
//                                            window shows it on the desktop)
//
// Secrets go in and never come out: the mailbox password can be set
// (tdvms.setMailbox) and is used by the runs and the login check, but no
// method answers with it; tdvms.mailbox says whether one is set.
//
// What reaches outside the program (HTTP, the portal run, the mailbox, the
// login check) goes through hooks the tests replace (setHooks), so no test
// touches a network.
//
// See api/service.h for the rules a service keeps and docs/API.md for the
// conventions of its methods and events.
#pragma once

#include <QDate>
#include <QDateTime>
#include <QJsonObject>
#include <QList>
#include <QMap>
#include <QPair>
#include <QPointer>
#include <QStringList>

#include <functional>
#include <memory>

#include "api/service.h"
#include "jobs/taskjob.h"
#include "tdvms/campaign.h"
#include "tdvms/catalog.h"
#include "tdvms/coverage.h"
#include "tdvms/fdsn.h"
#include "tdvms/guide.h"
#include "tdvms/http.h"
#include "tdvms/ledger.h"
#include "tdvms/runner.h"
#include "tdvms/settings.h"

class QTimer;

namespace skg {
class Job;
} // namespace skg

namespace skg::api {

// ---- what reaches outside, replaceable ----

struct TdvmsHooks {
  std::function<std::unique_ptr<tdvms::Http>()> http;
  std::function<TaskJob::Work(const tdvms::Campaign &,
                              const tdvms::RunOptions &, const tdvms::Notify &)>
      portalRun;
  std::function<tdvms::Credentials()> credentials;
  std::function<QString()> address; // the address the guide asks AFAD with
  std::function<bool(const QString &)> addressBusy; // another run holds it
  // Logs in once; empty on success with `messages` set, else why not.
  std::function<QString(const QString &host, const QString &user,
                        const QString &password, int *messages)>
      mailboxLogin;
  tdvms::FdsnOptions fdsn; // tries and pauses of the guide's FDSN transfers
};

// ---- the expert view ----

struct TdvmsStationInfo {
  tdvms::CatalogStation station;
  QString operating; // when it was operating, as AFAD's page has it
  // Against the days asked about: it cannot have data on any of them, and
  // why.
  bool ruledOut = false;
  QString note;
  QJsonObject toJson() const;
};

struct TdvmsPlanRequest {
  QString station;
  QDate start, end;
  int chunkDays = 21;
  int everyDays = 0; // 0: cover the period
  bool verify = true;
};

struct TdvmsPlanCheck {
  QString problem; // why it cannot be planned, or empty
  int windows = 0;
  // Why the windows cannot be laid out (a window longer than its stride);
  // the plan would fail with it.
  QString windowError;
  QString warning; // what earlier campaigns learnt of the station
  QJsonObject toJson() const;
};

struct TdvmsRunRequest {
  QString address;
  int slotCount = tdvms::kDefaultSlots;
  int intervalSeconds = 60;
  bool once = false;
  bool exitWhenDone = false;
  bool dryRun = false;
};

struct TdvmsFdsnRequest {
  QString station, network, channels, service;
  QDate first, dayAfterLast;
  int retries = 5;
  bool planOnly = false;
  bool retryFailed = false;
};

struct TdvmsMailbox {
  QString host, user;
  bool passwordSet = false;
  int slotCount = tdvms::kDefaultSlots;
  QStringList notify;
  QStringList sources; // "VAR: where it comes from"
  QString credentialsPath, settingsPath;
  QString address; // the address requests are made with by default
  bool complete = false;
  QJsonObject toJson() const;
};

struct TdvmsCoverageChannel {
  QString label;
  double fraction = 0, requested = 0;
  QList<tdvms::Gap> gaps; // of a second or more
  QString timeline;       // 48 glyphs across the request
  QJsonObject toJson() const;
};

struct TdvmsCoverage {
  QString ledger, raw;
  struct Station {
    QString code;
    QList<TdvmsCoverageChannel> channels;
  };
  QList<Station> stations;
  QJsonObject toJson() const;
};

// Which runs go on: the expert run, an FDSN pull of the expert view, and
// the guide's transfers.
struct TdvmsRunState {
  quint64 run = 0, fdsn = 0; // their jobs, or 0
  QString runLedger;
  bool guideRunning = false, guidePortal = false;
  // The folder last made one of the study's waveform folders by a run or a
  // pull, or empty.
  QString registered;
  QJsonObject toJson() const;
};

// ---- the guide ----

enum class TdvmsGuideMode {
  Off,    // no study open
  Idle,   // a study, nothing asked for
  Case,   // the stations and span of a case
  Resume, // an unfinished download of the study, no case in hand
};

using TdvmsSpans = QList<QPair<QDateTime, QDateTime>>; // [from, to) each

// One station of the guide: what the study has of the span, what pressing
// the button would ask for, how far its requests have come, and the words
// for each.
struct TdvmsGuideRow {
  QString code, network;
  tdvms::Source source = tdvms::Source::Portal;
  bool known = false; // the portal's list holds it
  int have = 0, spanDays = 0;
  bool approximate = false, atLeast = false;
  bool indexed = false, thin = false;
  QDate dataFirst, dataLast;
  QList<QDate> missing;
  int notOperating = 0;
  QString datesNote;
  QList<QPair<QString, QString>> windows; // new portal requests
  QList<QDate> fdsnDays;                  // new FDSN days
  tdvms::RequestProgress progress;
  // The texts of its row.
  QString nameTip, haveText, haveTip, toGet, toGetTip, state, stateTip;
  QJsonObject toJson() const;
};

struct TdvmsGuide {
  TdvmsGuideMode mode = TdvmsGuideMode::Off;
  QString caseName;
  QStringList stations;
  QDate first, end; // the UTC days of the span; end exclusive
  QList<TdvmsGuideRow> rows;
  qint64 portalBytes = 0, fdsnBytes = 0, freeBytes = -1;
  QString diskNote;
  bool running = false, portalRunning = false;
  bool holdsStudy = false, mailboxReady = false;
  int newRequests = 0, openRequests = 0, newDays = 0, openDays = 0;
  int failed = 0, portalStations = 0;
  QString download; // the study's download's ledger, or empty
  // The words of the panel.
  QString title, hint, cardTitle, cardHint, summary, summaryTip, mailNote,
      mailButton, goText, blocked, finished;
  // What the "why" line says (the reason, or that it downloads), and the
  // help of the source choice.
  QString why, sourceHelp;
  QJsonObject toJson() const;
};

// What a case needs, as the Cases page sends it (cases.waveformRequest):
// the stations, the period, and where the case is.
struct TdvmsWanted {
  QStringList stations;
  QDate first, dayAfterLast; // whole days; invalid when not said
  QString network, caseName;
  bool hasPlace = false;
  double lat = 0, lon = 0, zoneKm = 0;
  // Where the first station stands, when the sender said so (a station
  // sent from the Map that the portal's list may not hold).
  bool hasStationPlace = false;
  double stationLat = 0, stationLon = 0;
  QJsonObject toJson() const;
};

struct TdvmsPlanned {
  int portalRequests = 0, fdsnDays = 0;
};

class TdvmsService : public Service {
  Q_OBJECT
public:
  explicit TdvmsService(Backend &backend);
  ~TdvmsService() override;
  void install(Dispatcher &d) override;
  void started() override;

  // What reaches outside; a hook left unset keeps the one there.
  void setHooks(const TdvmsHooks &hooks);
  // The portal's station list (loaded at start; tests give their own).
  void setPortalStations(const QList<tdvms::CatalogStation> &stations);
  const QList<tdvms::CatalogStation> &portalStations() const { return portal_; }

  // ---- campaigns and ledgers ----

  // The root remembered for the expert view (the home folder at first).
  QString root() const;
  void setRoot(const QString &root);
  static QList<tdvms::Campaign> campaigns(const QString &root);
  // A new campaign under `root`, its archives under `target` when given.
  // It starts with an empty ledger, so that it is found.
  bool newCampaign(const QString &root, const QString &name,
                   const QString &target, tdvms::Campaign *made, Error *error);
  static QList<tdvms::Row> ledgerRows(const QString &ledger);
  // The same as TdvmsChunk objects: stamps as API times, the slot masked.
  static QList<QJsonObject> chunks(const QString &ledger);
  // The `tdvms status` text of a campaign, the run holding the address
  // first; addresses masked. Empty when the ledger has no chunks yet (the
  // page says so).
  QStringList status(const QString &ledger, const QString &address,
                     int slotCount) const;
  // Puts chunks back to pending; returns how many.
  int resetChunks(const QString &ledger, const QStringList &ids, Error *error);
  // Files an archive against the chunk whose window it matches.
  // tdvms.ingest.exists when an archive of that name is there already and
  // `overwrite` is not set: the caller asks, then calls again.
  QString ingest(const QString &ledger, const QString &file, bool overwrite,
                 Error *error);

  // ---- planning ----

  // The portal's station list as shipped or last fetched; empty when it
  // cannot be read.
  static QList<tdvms::CatalogStation> catalogStations();
  static TdvmsPlanCheck planCheck(const QString &ledger,
                                  const TdvmsPlanRequest &request);
  // Checks the station at the portal (when asked) and writes its windows,
  // as a job; tdvms.ledgerChanged when it is done.
  quint64 plan(const QString &ledger, const TdvmsPlanRequest &request,
               Error *error);
  // The portal's stations with when each was operating, against the days
  // [from, to] when both are valid.
  QList<TdvmsStationInfo> stations(const QDate &from = {},
                                   const QDate &to = {}) const;

  // ---- the run ----

  // tdvms.noAddress, tdvms.badSlots, tdvms.busy; tdvms.noMailbox (no
  // credentials: nothing will be downloaded) unless allowNoMailbox.
  quint64 run(const QString &ledger, const TdvmsRunRequest &request,
              bool allowNoMailbox, Error *error);
  bool stopRun();
  TdvmsRunState runState() const;

  // ---- the mailbox ----

  TdvmsMailbox mailbox() const;
  // An empty password keeps the one saved.
  bool setMailbox(const QString &host, const QString &user,
                  const QString &password, int slotCount, const QString &notify,
                  Error *error);
  // Logs in once, as a job; an empty password is the saved one.
  quint64 checkMailbox(const QString &host, const QString &user,
                       const QString &password, Error *error);

  // ---- the catalogues and the station dates ----

  quint64 refreshCatalogs(Error *error);
  struct DatesInfo {
    int total = 0, known = 0;
    int missingMinutes = 1, allMinutes = 1;
  };
  static DatesInfo stationDatesInfo();
  quint64 refreshStationDates(bool everything, Error *error);

  // ---- FDSN ----

  static QString fdsnProblem(const QString &ledger, const QString &station,
                             const QDate &first, const QDate &dayAfterLast);
  // Plans the days into the campaign's FDSN ledger and fetches them as a
  // job; the folder they are filed under becomes one of the open study's
  // waveform folders. `outDir` gets that folder.
  quint64 fdsnFetch(const QString &ledger, const TdvmsFdsnRequest &request,
                    QString *outDir, Error *error);
  bool stopFdsn();

  // ---- coverage ----

  // Reads the archives' headers as a job; tdvms.coverageReady at the end.
  quint64 coverage(const QString &ledger, bool ignoreCache, Error *error);

  // ---- the study ----

  // The folder becomes one of the open study's waveform folders; true when
  // the study did not know it yet.
  bool registerFolder(const QString &dir);
  // What the context bar says of the active case's waveforms: "none" (no
  // case), "running", "noStation", "ok", "partial" or "missing", with the
  // count.
  QString caseStatus(int *with, int *of, QString *text) const;

  // ---- the guide ----

  const TdvmsGuide &guide() const { return guide_; }
  const TdvmsWanted &wanted() const { return wanted_; }
  // The arguments of Navigator::show("tdvms", …) (cases.waveformRequest):
  // the wanted stations and days, and with a study open the guide's case
  // and, for several cases, each station's own spans. "stationLat" and
  // "stationLon" say where the first station stands (stationRequest()).
  void setWanted(const QJsonObject &args);
  // A single station from the Map ("station", "network", "lat", "lon"; no
  // case, no dates) as setWanted()'s arguments: the station alone, its
  // place as "stationLat"/"stationLon" (drawn when the portal's list lacks
  // it), the period left to the form.
  static QJsonObject stationRequest(const QJsonObject &args);
  // The active case of the study, as the Cases page would send it; does
  // nothing while the guide downloads, or the case ticks no station.
  bool followActive();
  // The guide's case directly (setWanted does this): name, stations, the
  // span [from, to), the network; forgets the spans of an earlier request.
  void setCase(const QString &name, const QStringList &stations,
               const QDateTime &from, const QDateTime &to,
               const QString &network);
  void setSpans(const QMap<QString, TdvmsSpans> &perStation);
  void setStations(const QStringList &stations);
  // A station clicked on the map: it joins what is wanted, or leaves it.
  // True when it joined.
  bool toggleWanted(const QString &code);
  void setSource(const QString &code, tdvms::Source source);
  // The service and channel pattern FDSN days are asked with.
  void setFdsnDefaults(const QString &service, const QString &channels);
  QString fdsnService() const { return fdsnService_; }
  QString fdsnChannels() const { return fdsnChannels_; }
  // Forgets the case and what is wanted; an unfinished download is offered
  // again.
  void dismiss();
  // Forgets what is wanted, not the guide's case (the bar of the expert
  // view, without a study).
  void clearWanted();
  void refreshGuide();
  // The study's own download (its ledgerPath empty when there is none).
  tdvms::Campaign download() const;
  // Writes the requests the guide's rows would add.
  TdvmsPlanned planGuide();
  // Starts the transfers of what is open.
  void startGuide();
  // tdvms.blocked (the message says why) when nothing can be started now.
  bool downloadGuide(TdvmsPlanned *planned, Error *error);
  void stopGuide();
  void retryGuide();
  bool guideRunning() const;
  bool guidePortalRunning() const;

signals:
  void guideChanged();
  void guideModeChanged();
  void guideRunningChanged();
  void guideDismissed();
  void downloadChanged(const QString &ledger);
  void ledgerChanged(const QString &ledger);
  void runChanged();
  void coverageReady(const skg::api::TdvmsCoverage &coverage);
  void stationsChanged();
  void notice(const QString &title, const QString &body, bool urgent);

private:
  void installExpert(Dispatcher &d);
  void installGuide(Dispatcher &d);
  void computeGuide();
  void textsOfGuide();
  void guideJobEnded();
  void nudgeStudy();
  bool studyOpen() const;
  bool holdsStudy() const;
  QString studyDir() const;
  bool mailboxReady() const;
  QString blockedReason() const;
  void emitRun();
  void emitLedger(const QString &ledger);
  void notify(const QString &title, const QString &body, bool urgent);
  tdvms::Notify notifier(bool dropComplete);

  TdvmsHooks hooks_;
  QList<tdvms::CatalogStation> portal_;
  QString fdsnService_, fdsnChannels_;

  // The expert view's work.
  QPointer<Job> runJob_, fdsnJob_;
  QString runLedger_;
  QString registered_;

  // The guide.
  TdvmsWanted wanted_;
  TdvmsGuide guide_;
  QString case_;
  QStringList stations_;
  QDateTime from_, to_;
  QDate first_, end_;
  QMap<QString, TdvmsSpans> spans_;
  QString network_;
  QMap<QString, tdvms::Source> chosen_;
  QString finished_;
  QString studyDir_; // the study the guide's case belongs to
  struct Cover {
    int have = 0, spanDays = 0;
    bool approximate = false, atLeast = false;
    bool indexed = false, thin = false;
    QDate dataFirst, dataLast;
    QList<QDate> missing;
  };
  std::shared_ptr<const void> indexSeen_;
  QString coverKey_;
  QMap<QString, Cover> cover_;
  QPointer<Job> portalJob_, guideFdsnJob_;
  QTimer *ticker_;
};

QString name(TdvmsGuideMode m);
QString name(tdvms::Source s);

} // namespace skg::api
