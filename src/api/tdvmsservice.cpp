#include "api/tdvmsservice.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QSet>
#include <QSettings>
#include <QTimeZone>
#include <QTimer>

#include <algorithm>
#include <exception>
#include <stdexcept>

#include "api/backend.h"
#include "api/casesservice.h"
#include "api/dispatcher.h"
#include "api/jobsservice.h"
#include "core/defaults.h"
#include "jobs/job.h"
#include "study/activecase.h"
#include "study/runs.h"
#include "study/store.h"
#include "study/waveindex.h"
#include "tdvms/disk.h"
#include "tdvms/fetch.h"
#include "tdvms/history.h"
#include "tdvms/imap.h"
#include "tdvms/plan.h"
#include "tdvms/portal.h"
#include "tdvms/report.h"
#include "tdvms/slots.h"
#include "tdvms/stationdates.h"

namespace skg::api {

using namespace tdvms;

namespace {

QString s(const char *text) { return QString::fromLatin1(text); }

// The texts keep the contexts of the pages they were written for, so their
// translations stay with them.
struct CaseDownloadsText {
  Q_DECLARE_TR_FUNCTIONS(skg::CaseDownloads)
};
struct TdvmsWidgetText {
  Q_DECLARE_TR_FUNCTIONS(skg::TdvmsWidget)
};
struct FdsnPaneText {
  Q_DECLARE_TR_FUNCTIONS(skg::FdsnPane)
};
struct CoveragePaneText {
  Q_DECLARE_TR_FUNCTIONS(skg::CoveragePane)
};
struct MailboxDialogText {
  Q_DECLARE_TR_FUNCTIONS(skg::MailboxDialog)
};
struct PlanDialogText {
  Q_DECLARE_TR_FUNCTIONS(skg::PlanDialog)
};

QDateTime dayStartUtc(const QDate &d) {
  return QDateTime(d, QTime(0, 0), QTimeZone::utc());
}

QString sizeText(qint64 bytes) {
  return QLocale().formattedDataSize(bytes, 1, QLocale::DataSizeSIFormat);
}

QJsonValue jsonDate(const QDate &d) {
  return d.isValid() ? QJsonValue(d.toString(Qt::ISODate))
                     : QJsonValue(QJsonValue::Null);
}

QDate dateFromJson(const QJsonValue &v) {
  return QDate::fromString(v.toString().left(10), Qt::ISODate);
}

int daysIn(const QList<QPair<QString, QString>> &windows) {
  int n = 0;
  for (const auto &[a, b] : windows) {
    const QDate from = QDate::fromString(a.left(10), Qt::ISODate);
    const QDate to = QDate::fromString(b.left(10), Qt::ISODate);
    if (from.isValid() && to.isValid())
      n += int(from.daysTo(to));
  }
  return n;
}

bool ended(const Job *job) {
  return job->state() != Job::State::Running &&
         job->state() != Job::State::Queued;
}

// A ledger's stamp ("2019-03-20T00:00:00", or with "+00:00") as an API time.
QJsonValue stampJson(const QString &stamp) {
  if (stamp.isEmpty())
    return QJsonValue(QJsonValue::Null);
  QDateTime t = parseStamp(stamp);
  if (!t.isValid())
    t = naiveUtc(stamp);
  return jsonTime(t);
}

QJsonObject chunkJson(const Row &r) {
  return {{s("id"), chunkId(r)},
          {s("station"), str(r, "station")},
          {s("start"), stampJson(str(r, "start"))},
          {s("end"), stampJson(str(r, "end"))},
          {s("state"), str(r, "state")},
          // Which slot holds the request; the person's address stays off
          // screen.
          {s("slot"), maskAddress(str(r, "email"))},
          {s("attempts"), intOf(r, "attempts")},
          {s("bytes"), double(bytesOf(r))},
          {s("note"), str(r, "note")},
          {s("submittedAt"), stampJson(str(r, "submitted_at"))},
          {s("fetchedAt"), stampJson(str(r, "fetched_at"))}};
}

QJsonObject campaignJson(const Campaign &c) {
  return {{s("name"), c.name},
          {s("ledger"), c.ledgerPath},
          {s("raw"), c.raw},
          {s("log"), c.log}};
}

std::optional<Source> sourceFromName(const QString &n) {
  if (n == QLatin1String("portal"))
    return Source::Portal;
  if (n == QLatin1String("fdsn"))
    return Source::Fdsn;
  if (n == QLatin1String("none"))
    return Source::None;
  return std::nullopt;
}

QString defaultMailboxLogin(const QString &host, const QString &user,
                            const QString &password, int *messages) {
  try {
    ImapClient c(20000);
    c.connectToHost(host);
    c.login(user, password);
    const int n = c.select(QStringLiteral("INBOX"), true);
    if (messages)
      *messages = n;
    c.logout();
    return {};
  } catch (const std::exception &e) {
    return QString::fromUtf8(e.what());
  }
}

} // namespace

QString name(TdvmsGuideMode m) {
  switch (m) {
  case TdvmsGuideMode::Off:
    return s("off");
  case TdvmsGuideMode::Idle:
    return s("idle");
  case TdvmsGuideMode::Case:
    return s("case");
  case TdvmsGuideMode::Resume:
    return s("resume");
  }
  return s("off");
}

QString name(Source src) {
  switch (src) {
  case Source::Portal:
    return s("portal");
  case Source::Fdsn:
    return s("fdsn");
  case Source::None:
    return s("none");
  }
  return s("none");
}

// ---- JSON forms ----

QJsonObject TdvmsStationInfo::toJson() const {
  return {{s("code"), station.code},
          {s("network"), station.network},
          {s("lat"), station.latitude},
          {s("lon"), station.longitude},
          {s("devices"), station.devices},
          {s("requestable"), station.requestable()},
          {s("operating"), operating},
          {s("ruledOut"), ruledOut},
          {s("note"), note}};
}

QJsonObject TdvmsPlanCheck::toJson() const {
  return {{s("problem"), problem},
          {s("windows"), windows},
          {s("windowError"), windowError},
          {s("warning"), warning}};
}

QJsonObject TdvmsMailbox::toJson() const {
  return {{s("host"), host},
          {s("user"), user},
          {s("passwordSet"), passwordSet},
          {s("slots"), slotCount},
          {s("notify"), jsonStrings(notify)},
          {s("sources"), jsonStrings(sources)},
          {s("credentialsPath"), credentialsPath},
          {s("settingsPath"), settingsPath},
          {s("address"), address},
          {s("complete"), complete}};
}

QJsonObject TdvmsCoverageChannel::toJson() const {
  QJsonArray g;
  int largest = -1;
  for (int i = 0; i < gaps.size(); ++i) {
    const Gap &x = gaps[i];
    g.append(QJsonObject{
        {s("start"), jsonTime(QDateTime::fromMSecsSinceEpoch(
                         qint64(x.start * 1000), QTimeZone::utc()))},
        {s("end"), jsonTime(QDateTime::fromMSecsSinceEpoch(qint64(x.end * 1000),
                                                           QTimeZone::utc()))},
        {s("seconds"), x.seconds()},
        {s("why"), x.why}});
    if (x.seconds() >= 1 &&
        (largest < 0 || x.seconds() > gaps[largest].seconds()))
      largest = i;
  }
  return {{s("label"), label},         {s("fraction"), fraction},
          {s("requested"), requested}, {s("gaps"), g},
          {s("largest"), largest},     {s("timeline"), timeline}};
}

QJsonObject TdvmsCoverage::toJson() const {
  QJsonArray st;
  for (const Station &x : stations) {
    QJsonArray ch;
    for (const TdvmsCoverageChannel &c : x.channels)
      ch.append(c.toJson());
    st.append(QJsonObject{{s("code"), x.code}, {s("channels"), ch}});
  }
  return {{s("ledger"), ledger}, {s("raw"), raw}, {s("stations"), st}};
}

QJsonObject TdvmsRunState::toJson() const {
  return {{s("run"), run ? QJsonValue(double(run)) : QJsonValue()},
          {s("fdsn"), fdsn ? QJsonValue(double(fdsn)) : QJsonValue()},
          {s("runLedger"), runLedger},
          {s("guideRunning"), guideRunning},
          {s("guidePortal"), guidePortal},
          {s("registered"), registered}};
}

QJsonObject TdvmsGuideRow::toJson() const {
  QJsonArray w;
  for (const auto &[a, b] : windows)
    w.append(QJsonObject{{s("start"), stampJson(a)}, {s("end"), stampJson(b)}});
  QJsonArray days;
  for (const QDate &d : fdsnDays)
    days.append(d.toString(Qt::ISODate));
  QJsonArray miss;
  for (const QDate &d : missing)
    miss.append(d.toString(Qt::ISODate));
  return {{s("code"), code},
          {s("network"), network},
          {s("source"), name(source)},
          {s("known"), known},
          {s("have"), have},
          {s("spanDays"), spanDays},
          {s("approximate"), approximate},
          {s("atLeast"), atLeast},
          {s("indexed"), indexed},
          {s("thin"), thin},
          {s("dataFirst"), jsonDate(dataFirst)},
          {s("dataLast"), jsonDate(dataLast)},
          {s("missing"), miss},
          {s("notOperating"), notOperating},
          {s("datesNote"), datesNote},
          {s("windows"), w},
          {s("fdsnDays"), days},
          {s("progress"),
           QJsonObject{{s("total"), progress.total},
                       {s("waiting"), progress.waiting},
                       {s("underWay"), progress.underWay},
                       {s("fetched"), progress.fetched},
                       {s("noData"), progress.noData},
                       {s("failed"), progress.failed},
                       {s("bytes"), double(progress.bytes)},
                       {s("failures"), jsonStrings(progress.failures)}}},
          {s("nameTip"), nameTip},
          {s("haveText"), haveText},
          {s("haveTip"), haveTip},
          {s("toGet"), toGet},
          {s("toGetTip"), toGetTip},
          {s("state"), state},
          {s("stateTip"), stateTip}};
}

QJsonObject TdvmsGuide::toJson() const {
  QJsonArray r;
  for (const TdvmsGuideRow &x : rows)
    r.append(x.toJson());
  return {{s("mode"), name(mode)},
          {s("caseName"), caseName},
          {s("stations"), jsonStrings(stations)},
          {s("first"), jsonDate(first)},
          {s("end"), jsonDate(end)},
          {s("rows"), r},
          {s("portalBytes"), double(portalBytes)},
          {s("fdsnBytes"), double(fdsnBytes)},
          {s("freeBytes"),
           freeBytes >= 0 ? QJsonValue(double(freeBytes)) : QJsonValue()},
          {s("diskNote"), diskNote},
          {s("running"), running},
          {s("portalRunning"), portalRunning},
          {s("holdsStudy"), holdsStudy},
          {s("mailboxReady"), mailboxReady},
          {s("newRequests"), newRequests},
          {s("openRequests"), openRequests},
          {s("newDays"), newDays},
          {s("openDays"), openDays},
          {s("failed"), failed},
          {s("portalStations"), portalStations},
          {s("download"), download},
          {s("title"), title},
          {s("hint"), hint},
          {s("cardTitle"), cardTitle},
          {s("cardHint"), cardHint},
          {s("summary"), summary},
          {s("summaryTip"), summaryTip},
          {s("mailNote"), mailNote},
          {s("mailButton"), mailButton},
          {s("goText"), goText},
          {s("blocked"), blocked},
          {s("finished"), finished},
          {s("why"), why},
          {s("sourceHelp"), sourceHelp}};
}

QJsonObject TdvmsWanted::toJson() const {
  QJsonObject o{{s("stations"), jsonStrings(stations)},
                {s("first"), jsonDate(first)},
                {s("dayAfterLast"), jsonDate(dayAfterLast)},
                {s("network"), network},
                {s("caseName"), caseName}};
  if (hasPlace) {
    o.insert(s("lat"), lat);
    o.insert(s("lon"), lon);
    o.insert(s("zoneKm"), zoneKm);
  }
  if (hasStationPlace) {
    o.insert(s("stationLat"), stationLat);
    o.insert(s("stationLon"), stationLon);
  }
  return o;
}

// ---- the service ----

TdvmsService::TdvmsService(Backend &backend)
    : Service(backend), ticker_(new QTimer(this)) {
  hooks_.http = [] { return makeQtHttp(); };
  hooks_.portalRun = [](const Campaign &c, const RunOptions &o,
                        const Notify &n) { return campaignWork(c, o, n); };
  hooks_.credentials = [] { return credentials(); };
  hooks_.address = [] { return baseAddress(); };
  hooks_.addressBusy = [](const QString &address) {
    return !address.isEmpty() && !PoolLock::holder(address).isEmpty();
  };
  hooks_.mailboxLogin = defaultMailboxLogin;
  fdsnService_ = kKoeri;
  fdsnChannels_ = QStringLiteral("BH?");
  ticker_->setInterval(2000);
  connect(ticker_, &QTimer::timeout, this, &TdvmsService::refreshGuide);
}

TdvmsService::~TdvmsService() = default;

void TdvmsService::started() {
  // No list: every station is then asked for at the FDSN service unless the
  // user says otherwise.
  portal_ = catalogStations();
  study::StudyStore *store = backend().store();
  studyDir_ = studyDir();
  connect(store, &study::StudyStore::changed, this, [this] {
    // Another study: what was asked for belonged to the one before.
    if (studyDir() != studyDir_) {
      case_.clear();
      stations_.clear();
      chosen_.clear();
      first_ = end_ = QDate();
      from_ = to_ = QDateTime();
      spans_.clear();
      finished_.clear();
      studyDir_ = studyDir();
    }
    refreshGuide();
  });
  refreshGuide();
}

void TdvmsService::setHooks(const TdvmsHooks &hooks) {
  if (hooks.http)
    hooks_.http = hooks.http;
  if (hooks.portalRun)
    hooks_.portalRun = hooks.portalRun;
  if (hooks.credentials)
    hooks_.credentials = hooks.credentials;
  if (hooks.address)
    hooks_.address = hooks.address;
  if (hooks.addressBusy)
    hooks_.addressBusy = hooks.addressBusy;
  if (hooks.mailboxLogin)
    hooks_.mailboxLogin = hooks.mailboxLogin;
  hooks_.fdsn = hooks.fdsn;
  refreshGuide();
}

void TdvmsService::setPortalStations(const QList<CatalogStation> &stations) {
  portal_ = stations;
  refreshGuide();
}

bool TdvmsService::studyOpen() const { return backend().store()->isOpen(); }

QString TdvmsService::studyDir() const {
  return studyOpen() ? backend().store()->study().dir : QString();
}

bool TdvmsService::holdsStudy() const {
  return studyOpen() && backend().store()->holdsLock();
}

bool TdvmsService::mailboxReady() const {
  return hooks_.credentials().complete() &&
         !hooks_.address().trimmed().isEmpty();
}

void TdvmsService::emitRun() {
  emit runChanged();
  emitEvent(s("tdvms.runChanged"), {{s("state"), runState().toJson()}});
}

void TdvmsService::emitLedger(const QString &ledger) {
  emit ledgerChanged(ledger);
  emitEvent(s("tdvms.ledgerChanged"), {{s("ledger"), ledger}});
}

void TdvmsService::notify(const QString &title, const QString &body,
                          bool urgent) {
  emit notice(title, body, urgent);
  emitEvent(s("tdvms.notice"),
            {{s("title"), title}, {s("body"), body}, {s("urgent"), urgent}});
}

// The desktop sink of a run, called from its thread. A run that ends by
// itself ends as a job, and the end of jobs is announced by the window: its
// "complete" note is left to that.
Notify TdvmsService::notifier(bool dropComplete) {
  QPointer<TdvmsService> self(this);
  return [self, dropComplete](const QString &t, const QString &b, bool u) {
    if (dropComplete && t.endsWith(kCompleteSuffix))
      return;
    QMetaObject::invokeMethod(
        self.data(),
        [self, t, b, u] {
          if (self)
            self->notify(t, b, u);
        },
        Qt::QueuedConnection);
  };
}

// ---- campaigns and ledgers ----

QString TdvmsService::root() const {
  const QString saved =
      backend().qsettings()->value(QStringLiteral("tdvms/root")).toString();
  return saved.isEmpty() ? QDir::homePath() : saved;
}

void TdvmsService::setRoot(const QString &root) {
  backend().qsettings()->setValue(QStringLiteral("tdvms/root"), root);
}

QList<Campaign> TdvmsService::campaigns(const QString &root) {
  return discoverCampaigns(root);
}

bool TdvmsService::newCampaign(const QString &root, const QString &name,
                               const QString &target, Campaign *made,
                               Error *error) {
  try {
    const Campaign c = tdvms::newCampaign(root, name, target);
    // A campaign is found by its ledger file; a new one has none until the
    // first station is planned, so it would not show up. Start it empty.
    if (!QFileInfo::exists(c.ledgerPath)) {
      QFile ledger(c.ledgerPath);
      if (!ledger.open(QIODevice::WriteOnly))
        throw std::runtime_error(TdvmsWidgetText::tr("cannot create %1")
                                     .arg(c.ledgerPath)
                                     .toStdString());
    }
    if (made)
      *made = c;
    return true;
  } catch (const std::exception &e) {
    if (error)
      *error =
          Error{s("tdvms.campaignFailed"), QString::fromUtf8(e.what()), {}};
    return false;
  }
}

QList<Row> TdvmsService::ledgerRows(const QString &ledger) {
  return ledger.isEmpty() ? QList<Row>{} : Ledger(ledger).rows();
}

QList<QJsonObject> TdvmsService::chunks(const QString &ledger) {
  QList<QJsonObject> out;
  for (const Row &r : ledgerRows(ledger))
    out << chunkJson(r);
  return out;
}

QStringList TdvmsService::status(const QString &ledgerPath,
                                 const QString &address, int slotCount) const {
  if (ledgerPath.isEmpty())
    return {};
  Ledger ledger(ledgerPath);
  if (ledger.rows().isEmpty())
    return {};
  QStringList lines;
  try {
    Pool pool(address, slotCount);
    lines = summarise(ledger, &pool);
  } catch (const std::exception &) {
    lines = summarise(ledger, nullptr);
  }
  const QJsonObject who = PoolLock::holder(address);
  if (!who.isEmpty())
    lines.prepend(TdvmsWidgetText::tr("A run holds %1: pid %2, ledger %3")
                      .arg(maskAddress(address),
                           who.value("pid").toVariant().toString(),
                           who.value("ledger").toString()) +
                  '\n');
  // The report names the slot addresses; on screen they are masked.
  return maskAddresses(lines.join('\n')).split('\n');
}

int TdvmsService::resetChunks(const QString &ledgerPath, const QStringList &ids,
                              Error *error) {
  if (ledgerPath.isEmpty() || !QFileInfo::exists(ledgerPath)) {
    if (error)
      *error =
          Error{errors::kNotFound,
                TdvmsWidgetText::tr("%1 has no chunks yet. Plan a station.")
                    .arg(ledgerPath),
                {}};
    return 0;
  }
  Ledger ledger(ledgerPath);
  int n = 0;
  for (const QString &cid : ids)
    n += ledger.release(cid, TdvmsWidgetText::tr("reset by hand")) ? 1 : 0;
  emitLedger(ledgerPath);
  return n;
}

QString TdvmsService::ingest(const QString &ledgerPath, const QString &file,
                             bool overwrite, Error *error) {
  const Campaign c = campaignForLedger(ledgerPath);
  Ledger ledger(ledgerPath);
  IngestResult r = ingestFromDisk(ledger, file, c.raw, overwrite);
  if (!r.ok && !overwrite &&
      r.message.contains(QLatin1String("matches no chunk; kept as"))) {
    if (error)
      *error = Error{s("tdvms.ingest.exists"),
                     TdvmsWidgetText::tr("%1\nOverwrite the existing archive?")
                         .arg(r.message),
                     {}};
    return {};
  }
  emitLedger(ledgerPath);
  if (!r.ok) {
    if (error)
      *error = Error{s("tdvms.ingestFailed"), r.message, {}};
    return {};
  }
  return r.message;
}

// ---- planning ----

QList<CatalogStation> TdvmsService::catalogStations() {
  try {
    return loadStations();
  } catch (const std::exception &) {
    return {};
  }
}

TdvmsPlanCheck TdvmsService::planCheck(const QString &ledger,
                                       const TdvmsPlanRequest &r) {
  TdvmsPlanCheck out;
  const QString station = normaliseStation(r.station);
  if (station.isEmpty())
    out.problem = PlanDialogText::tr("Choose the station to plan.");
  else if (!r.start.isValid() || !r.end.isValid() || r.start >= r.end)
    out.problem = PlanDialogText::tr("\"To\" must be later than \"From\".");
  if (!out.problem.isEmpty())
    return out;
  try {
    out.windows = int(planWindows(r.start.toString(Qt::ISODate),
                                  r.end.toString(Qt::ISODate), r.chunkDays,
                                  r.everyDays > 0 ? r.everyDays : -1)
                          .size());
  } catch (const std::exception &e) {
    out.windowError = QString::fromUtf8(e.what());
  }
  const auto hist = gatherHistory(campaignsAround(ledger));
  if (hist.contains(station)) {
    const QString w = hist[station].warning();
    if (!w.isEmpty())
      out.warning =
          PlanDialogText::tr("Earlier campaigns: %1. Planned anyway if you "
                             "continue; no-data is "
                             "about a period, not forever.")
              .arg(w);
  }
  return out;
}

quint64 TdvmsService::plan(const QString &ledgerPath, const TdvmsPlanRequest &r,
                           Error *error) {
  if (ledgerPath.isEmpty()) {
    if (error)
      *error = Error{errors::kInvalidParams,
                     PlanDialogText::tr("Choose the station to plan."),
                     QJsonObject{{s("param"), s("ledger")}}};
    return 0;
  }
  const TdvmsPlanCheck check = planCheck(ledgerPath, r);
  if (!check.problem.isEmpty()) {
    if (error)
      *error = Error{s("tdvms.planInvalid"), check.problem, {}};
    return 0;
  }
  TdvmsPlanRequest req = r;
  req.station = normaliseStation(r.station);
  const QString startIso = req.start.toString(Qt::ISODate),
                endIso = req.end.toString(Qt::ISODate);
  const auto makeHttp = hooks_.http;
  auto *job = new TaskJob(
      TdvmsWidgetText::tr("plan %1").arg(req.station), QStringLiteral("tdvms"),
      TdvmsWidgetText::tr("%1 from %2 to %3 in %4-day windows")
          .arg(req.station, startIso, endIso)
          .arg(req.chunkDays),
      [req, startIso, endIso, ledgerPath, makeHttp](TaskContext &ctx) -> int {
        if (req.verify) {
          auto http = makeHttp();
          TdvmsPortal portal(http.get(), 30000);
          try {
            const QStringList codes = portal.stationCodes();
            if (!codes.contains(req.station)) {
              QStringList near;
              for (const QString &c : codes)
                if (c.startsWith(req.station.left(2)) && near.size() < 8)
                  near << c;
              ctx.log(TdvmsWidgetText::tr(
                          "the portal does not list '%1'. It lists %2 "
                          "stations as bare codes. "
                          "Closest by prefix: %3. Untick the check to plan "
                          "it anyway.")
                          .arg(req.station)
                          .arg(codes.size())
                          .arg(near.isEmpty() ? TdvmsWidgetText::tr("(none)")
                                              : near.join(", ")));
              return 1;
            }
            const QString net = portal.stationNetwork(req.station);
            const QString dev = portal.deviceCode(req.station);
            if (net != QLatin1String("TU") || dev != QLatin1String("H"))
              ctx.log(TdvmsWidgetText::tr("%1 is network %2, instrument %3%4")
                          .arg(req.station, net, dev,
                               kStrongMotion.contains(net)
                                   ? TdvmsWidgetText::tr(
                                         " -- strong motion, an "
                                         "accelerometer rather than a "
                                         "broadband")
                                   : QString()));
          } catch (const std::exception &e) {
            ctx.log(TdvmsWidgetText::tr(
                        "could not reach the station list (%1); planning "
                        "%2 unverified")
                        .arg(e.what(), req.station));
          }
        }
        Ledger ledger(ledgerPath);
        try {
          const int added = enumerateChunks(
              ledger, req.station, startIso, endIso, req.chunkDays,
              req.everyDays > 0 ? req.everyDays : -1);
          const int pending =
              ledger.inState({QStringLiteral("pending")}).size();
          ctx.log(TdvmsWidgetText::tr(
                      "planned %1 new chunk(s) for %2; ledger holds %3 "
                      "chunk(s), %4 pending")
                      .arg(added)
                      .arg(req.station)
                      .arg(ledger.rows().size())
                      .arg(pending));
        } catch (const std::exception &e) {
          ctx.log(QString::fromUtf8(e.what()));
          return 1;
        }
        return 0;
      });
  const quint64 id = backend().jobs().start(job);
  const QPointer<TdvmsService> self(this);
  connect(job, &Job::stateChanged, this, [self, job, ledgerPath] {
    if (self && ended(job) && job->state() == Job::State::Done)
      self->emitLedger(ledgerPath);
  });
  return id;
}

QList<TdvmsStationInfo> TdvmsService::stations(const QDate &from,
                                               const QDate &to) const {
  QList<TdvmsStationInfo> out;
  const bool span = from.isValid() && to.isValid();
  for (const CatalogStation &st : portal_) {
    TdvmsStationInfo i;
    i.station = st;
    // When it was operating, as AFAD's station page has it; against the
    // days wanted, whether anything can be there at all.
    i.operating = operatingRange(st.code, st.network);
    i.ruledOut = span && StationDates::shared().during(
                             st.code, from, to, st.network) == Operating::None;
    if (i.ruledOut)
      i.note = operatingNote(st.code, from, to, st.network);
    out << i;
  }
  return out;
}

// ---- the run ----

quint64 TdvmsService::run(const QString &ledgerPath, const TdvmsRunRequest &r,
                          bool allowNoMailbox, Error *error) {
  const auto fail = [error](const QString &code, const QString &message) {
    if (error)
      *error = Error{code, message, {}};
    return quint64(0);
  };
  if (ledgerPath.isEmpty())
    return fail(errors::kInvalidParams,
                TdvmsWidgetText::tr(
                    "Plan station, Ingest archive, Reset and Fetch need a "
                    "campaign: choose one in the list above, or make one "
                    "with New campaign…. For a case of the open study, the "
                    "panel at the top does all of this in one step."));
  if (runJob_ && !ended(runJob_))
    return fail(s("tdvms.busy"),
                TdvmsWidgetText::tr(
                    "A run is in progress: Fetch and the run settings are "
                    "off until it ends or you press Stop."));
  RunOptions opt;
  opt.address = r.address.trimmed();
  opt.slotCount = r.slotCount;
  opt.intervalSeconds = r.intervalSeconds;
  opt.once = r.once;
  opt.exitWhenDone = r.exitWhenDone;
  opt.supervisor.dryRun = r.dryRun;
  opt.mailbox = hooks_.credentials();
  opt.notifyTargets = notifyTargets();
  if (opt.address.isEmpty())
    return fail(s("tdvms.noAddress"),
                TdvmsWidgetText::tr(
                    "A base address is needed (the mailbox user, usually)."));
  try {
    poolAddresses(opt.address, opt.slotCount);
  } catch (const std::exception &e) {
    return fail(s("tdvms.badSlots"), QString::fromUtf8(e.what()));
  }
  if (!opt.mailbox.complete() && !opt.supervisor.dryRun && !allowNoMailbox)
    return fail(s("tdvms.noMailbox"),
                TdvmsWidgetText::tr(
                    "No mailbox credentials are set, so links cannot be "
                    "read and nothing will be downloaded. Submit anyway?"));
  const Campaign c = campaignForLedger(ledgerPath);
  // What this run downloads belongs to the open study.
  if (!opt.supervisor.dryRun)
    registerFolder(c.raw);
  // A run that ends by itself when everything is answered ends as a job,
  // and the end of jobs is announced by the window (once, for all pages):
  // its "complete" note is left to that. A run that keeps cycling has no
  // such end, so its note is shown.
  auto *job = new TaskJob(TdvmsWidgetText::tr("run %1").arg(c.name),
                          QStringLiteral("tdvms"),
                          TdvmsWidgetText::tr("%1 slot(s) from %2 on %3")
                              .arg(opt.slotCount)
                              .arg(maskAddress(opt.address), c.name),
                          hooks_.portalRun(c, opt, notifier(opt.exitWhenDone)));
  runJob_ = job;
  runLedger_ = ledgerPath;
  const quint64 id = backend().jobs().start(job);
  const QPointer<TdvmsService> self(this);
  connect(job, &Job::stateChanged, this, [self, job, ledgerPath] {
    if (!self || !ended(job))
      return;
    self->emitLedger(ledgerPath);
    self->emitRun();
  });
  emitRun();
  return id;
}

bool TdvmsService::stopRun() {
  if (!runJob_ || ended(runJob_))
    return false;
  runJob_->cancel();
  return true;
}

TdvmsRunState TdvmsService::runState() const {
  TdvmsRunState st;
  if (runJob_ && !ended(runJob_)) {
    st.run = runJob_->id();
    st.runLedger = runLedger_;
  }
  if (fdsnJob_ && !ended(fdsnJob_))
    st.fdsn = fdsnJob_->id();
  st.guideRunning = guideRunning();
  st.guidePortal = guidePortalRunning();
  st.registered = registered_;
  return st;
}

// ---- the mailbox ----

TdvmsMailbox TdvmsService::mailbox() const {
  TdvmsMailbox m;
  const auto got = resolveCredentials();
  m.host = got.value(kCredentialVars[0]).value;
  m.user = got.value(kCredentialVars[1]).value;
  m.passwordSet = !got.value(kCredentialVars[2]).value.isEmpty();
  try {
    m.slotCount = slotCount();
  } catch (const std::exception &) {
  }
  m.notify = notifyTargets();
  for (const QString &v : kCredentialVars)
    if (!got.value(v).source.isEmpty())
      m.sources << QStringLiteral("%1: %2").arg(v, got.value(v).source);
  m.credentialsPath = credentialsPath();
  m.settingsPath = settingsPath();
  m.address = baseAddress();
  m.complete = credentials().complete();
  return m;
}

bool TdvmsService::setMailbox(const QString &host, const QString &user,
                              const QString &password, int slotCount,
                              const QString &notifyText, Error *error) {
  Credentials c{host.trimmed(), user.trimmed(), password};
  // A password left empty is the one saved (never shown, so never typed
  // again).
  if (c.password.isEmpty())
    c.password = credentials().password;
  if (!saveCredentials(c)) {
    if (error)
      *error = Error{
          s("tdvms.saveFailed"),
          MailboxDialogText::tr("Could not write %1.").arg(credentialsPath()),
          {}};
    return false;
  }
  if (!saveSettings({{kSlotsVar, QString::number(slotCount)},
                     {kNotifyVar, notifyText.trimmed()}})) {
    if (error)
      *error = Error{
          s("tdvms.saveFailed"),
          MailboxDialogText::tr("Could not write %1.").arg(settingsPath()),
          {}};
    return false;
  }
  refreshGuide();
  emitRun();
  return true;
}

quint64 TdvmsService::checkMailbox(const QString &hostIn, const QString &userIn,
                                   const QString &passwordIn, Error *error) {
  const QString host = hostIn.trimmed(), user = userIn.trimmed();
  const QString password =
      passwordIn.isEmpty() ? credentials().password : passwordIn;
  if (host.isEmpty() || user.isEmpty() || password.isEmpty()) {
    if (error)
      *error = Error{
          s("tdvms.mailboxIncomplete"),
          MailboxDialogText::tr("Host, user and password are all needed."),
          {}};
    return 0;
  }
  const auto login = hooks_.mailboxLogin;
  return backend().jobs().start(new TaskJob(
      MailboxDialogText::tr("mailbox check"), QStringLiteral("tdvms"),
      MailboxDialogText::tr("log in to %1 as %2").arg(host, user),
      [host, user, password, login](TaskContext &ctx) -> int {
        int n = 0;
        const QString why = login(host, user, password, &n);
        if (!why.isEmpty()) {
          ctx.log(why);
          return 1;
        }
        ctx.log(MailboxDialogText::tr(
                    "logged in as %1; INBOX holds %n message(s)", nullptr, n)
                    .arg(user));
        return 0;
      }));
}

// ---- the catalogues and the station dates ----

quint64 TdvmsService::refreshCatalogs(Error *) {
  const auto makeHttp = hooks_.http;
  auto *job = new TaskJob(
      TdvmsWidgetText::tr("catalog refresh"), QStringLiteral("tdvms"),
      TdvmsWidgetText::tr("stations from the portal, M5+ events from USGS"),
      [makeHttp](TaskContext &ctx) -> int {
        try {
          auto http = makeHttp();
          const auto [stations, events] = tdvms::refreshCatalogs(*http);
          ctx.log(TdvmsWidgetText::tr("%1: %2 stations; %3: %4 events")
                      .arg(stationsPath())
                      .arg(stations)
                      .arg(eventsPath())
                      .arg(events));
          return 0;
        } catch (const std::exception &e) {
          ctx.log(QString::fromUtf8(e.what()));
          return 1;
        }
      });
  const quint64 id = backend().jobs().start(job);
  const QPointer<TdvmsService> self(this);
  connect(job, &Job::stateChanged, this, [self, job] {
    if (!self || !ended(job) || job->state() != Job::State::Done)
      return;
    self->portal_ = catalogStations();
    emit self->stationsChanged();
    self->emitEvent(s("tdvms.stationsChanged"));
    self->refreshGuide();
  });
  return id;
}

TdvmsService::DatesInfo TdvmsService::stationDatesInfo() {
  DatesInfo i;
  const StationDates &dates = StationDates::shared();
  int without = 0;
  for (const CatalogStation &st : catalogStations()) {
    ++i.total;
    without += dates.known(st.code, st.network) ? 0 : 1;
  }
  i.known = i.total - without;
  // One request a second and a half apart.
  i.missingMinutes = std::max(1, without * 25 / 600);
  i.allMinutes = std::max(1, i.total * 25 / 600);
  return i;
}

quint64 TdvmsService::refreshStationDates(bool everything, Error *) {
  const auto makeHttp = hooks_.http;
  auto *job = new TaskJob(
      TdvmsWidgetText::tr("station dates"), QStringLiteral("tdvms"),
      TdvmsWidgetText::tr("opening and closing dates from AFAD's station page"),
      [everything, makeHttp](TaskContext &ctx) -> int {
        try {
          auto http = makeHttp();
          const DatesRefresh r = tdvms::refreshStationDates(
              *http, everything, 1500,
              [&ctx](int done, int of, const QString &station) {
                ctx.progress(of > 0 ? double(done) / of : 1.0,
                             station.isEmpty() ? QString()
                                               : QStringLiteral("%1 (%2/%3)")
                                                     .arg(station)
                                                     .arg(done + 1)
                                                     .arg(of));
              },
              [&ctx] { return ctx.cancelled(); });
          ctx.log(TdvmsWidgetText::tr(
                      "%1: asked for %2 station(s), %3 newly dated, %4 "
                      "failed; %5 of the list are not on AFAD's page%6")
                      .arg(stationDatesPath())
                      .arg(r.asked)
                      .arg(r.learned)
                      .arg(r.failed)
                      .arg(r.notListed)
                      .arg(r.stopped ? TdvmsWidgetText::tr(" (stopped early)")
                                     : QString()));
          return 0;
        } catch (const std::exception &e) {
          ctx.log(QString::fromUtf8(e.what()));
          return 1;
        }
      });
  const quint64 id = backend().jobs().start(job);
  const QPointer<TdvmsService> self(this);
  connect(job, &Job::stateChanged, this, [self, job] {
    if (!self || !ended(job))
      return;
    emit self->stationsChanged();
    self->emitEvent(s("tdvms.stationsChanged"));
    self->refreshGuide();
  });
  return id;
}

// ---- FDSN ----

QString TdvmsService::fdsnProblem(const QString &ledger, const QString &station,
                                  const QDate &first,
                                  const QDate &dayAfterLast) {
  if (ledger.isEmpty())
    return FdsnPaneText::tr(
        "Choose or create a campaign first: the days are recorded "
        "in it.");
  if (normaliseStation(station).isEmpty())
    return FdsnPaneText::tr("Give the station code.");
  if (!first.isValid() || !dayAfterLast.isValid() || first >= dayAfterLast)
    return FdsnPaneText::tr(
        "The day after the last must be later than the first day.");
  return {};
}

quint64 TdvmsService::fdsnFetch(const QString &ledgerPath,
                                const TdvmsFdsnRequest &r, QString *outDirOut,
                                Error *error) {
  const QString problem =
      fdsnProblem(ledgerPath, r.station, r.first, r.dayAfterLast);
  if (!problem.isEmpty()) {
    if (error)
      *error = Error{s("tdvms.fdsnInvalid"), problem, {}};
    return 0;
  }
  if (fdsnJob_ && !ended(fdsnJob_)) {
    if (error)
      *error = Error{s("tdvms.busy"),
                     FdsnPaneText::tr("Stops the pull; the days not yet "
                                      "fetched stay pending."),
                     {}};
    return 0;
  }
  const Campaign c = campaignForLedger(ledgerPath);
  const QString station = normaliseStation(r.station);
  const QString statePath = fdsnStatePath(c), outDir = fdsnDefaultOut(c);
  const QString network = r.network.trimmed().toUpper(),
                channels = r.channels.trimmed(), service = r.service.trimmed();
  const QList<QDate> days = daysBetween(r.first, r.dayAfterLast);
  FdsnOptions opt;
  opt.retries = r.retries;
  const bool planOnly = r.planOnly, retryFailed = r.retryFailed;
  const auto makeHttp = hooks_.http;
  const QPointer<TdvmsService> self(this);
  auto *job = new TaskJob(
      FdsnPaneText::tr("fdsn %1").arg(station), QStringLiteral("tdvms"),
      FdsnPaneText::tr("%n day(s) of %1 from %2", nullptr, int(days.size()))
          .arg(station, service),
      [=](TaskContext &ctx) -> int {
        Ledger ledger(statePath);
        const int added =
            fdsnPlan(ledger, station, days, network, channels, service);
        int back = fdsnReclaim(ledger);
        if (retryFailed)
          back += fdsnRetryFailed(ledger, station);
        const int adopted = fdsnAdopt(ledger, outDir);
        const int pending = ledger.inState({QStringLiteral("pending")}).size();
        ctx.log(FdsnPaneText::tr(
                    "%1: %2 day(s) added, %3 already on disk, %4 back to "
                    "pending; %5 to fetch "
                    "from %6 into %7")
                    .arg(statePath)
                    .arg(added)
                    .arg(adopted)
                    .arg(back)
                    .arg(pending)
                    .arg(service, outDir));
        auto refresh = [self, statePath] {
          QMetaObject::invokeMethod(
              self.data(),
              [self, statePath] {
                if (self)
                  self->emitLedger(statePath);
              },
              Qt::QueuedConnection);
        };
        refresh();
        if (planOnly)
          return 0;
        auto http = makeHttp();
        const auto counts = fdsnWork(
            ledger, outDir, *http, opt,
            [&](const QString &m) {
              ctx.log(m);
              refresh();
            },
            [&] { return ctx.cancelled(); },
            [&](int done, int total) {
              if (total)
                ctx.progress(double(done) / total,
                             QStringLiteral("%1/%2").arg(done).arg(total));
            });
        QStringList bits;
        for (auto it = counts.begin(); it != counts.end(); ++it)
          bits << QStringLiteral("%1 %2").arg(it.value()).arg(it.key());
        ctx.log(FdsnPaneText::tr("done: %1").arg(bits.join(", ")));
        refresh();
        return 0;
      });
  // The folder the days are filed under is one of the study's.
  registerFolder(outDir);
  if (outDirOut)
    *outDirOut = outDir;
  fdsnJob_ = job;
  const quint64 id = backend().jobs().start(job);
  connect(job, &Job::stateChanged, this, [self, job, statePath] {
    if (!self || !ended(job))
      return;
    self->emitLedger(statePath);
    self->emitRun();
  });
  emitRun();
  return id;
}

bool TdvmsService::stopFdsn() {
  if (!fdsnJob_ || ended(fdsnJob_))
    return false;
  fdsnJob_->cancel();
  return true;
}

// ---- coverage ----

quint64 TdvmsService::coverage(const QString &ledgerPath, bool ignoreCache,
                               Error *error) {
  if (ledgerPath.isEmpty()) {
    if (error)
      *error = Error{errors::kInvalidParams,
                     CoveragePaneText::tr("Read the archives"),
                     QJsonObject{{s("param"), s("ledger")}}};
    return 0;
  }
  const QString raw = campaignForLedger(ledgerPath).raw;
  auto result = std::make_shared<TdvmsCoverage>();
  result->ledger = ledgerPath;
  result->raw = raw;
  auto *job = new TaskJob(
      CoveragePaneText::tr("coverage"), QStringLiteral("tdvms"),
      CoveragePaneText::tr("read the archives under %1").arg(raw),
      [ledgerPath, raw, ignoreCache, result](TaskContext &ctx) -> int {
        Ledger ledger(ledgerPath);
        const auto report = coverageReport(
            ledger, raw, {}, ignoreCache,
            [&](int done, int total, const QString &name) {
              if (total)
                ctx.progress(
                    double(done) / total,
                    name.isEmpty()
                        ? CoveragePaneText::tr("done")
                        : CoveragePaneText::tr("reading %1").arg(name));
            });
        int channels = 0;
        for (const StationCoverage &st : report) {
          channels += st.channels.size();
          TdvmsCoverage::Station out;
          out.code = st.code;
          for (const ChannelCoverage &ch : st.channels) {
            TdvmsCoverageChannel c;
            c.label = ch.label();
            c.fraction = ch.fraction();
            c.requested = ch.requested;
            c.gaps = ch.gaps;
            for (const TimelineCell &cell : timeline(st, &ch, 48))
              c.timeline += cell.glyph;
            out.channels << c;
          }
          result->stations << out;
        }
        ctx.log(CoveragePaneText::tr("%n station(s), %1 channel(s)", nullptr,
                                     int(report.size()))
                    .arg(channels));
        return 0;
      });
  const quint64 id = backend().jobs().start(job);
  const QPointer<TdvmsService> self(this);
  connect(job, &Job::stateChanged, this, [self, job, result] {
    if (!self || !ended(job) || job->state() != Job::State::Done)
      return;
    emit self->coverageReady(*result);
    self->emitEvent(s("tdvms.coverageReady"),
                    {{s("coverage"), result->toJson()}});
  });
  return id;
}

// ---- the study ----

bool TdvmsService::registerFolder(const QString &dir) {
  if (dir.isEmpty() || !studyOpen())
    return false;
  bool added = false;
  backend().store()->update(
      [&](study::Study &st) { added = st.addWaveformRoot(dir); });
  if (added) {
    registered_ = dir;
    emitRun();
  }
  return added;
}

QString TdvmsService::caseStatus(int *with, int *of, QString *text) const {
  const auto put = [&](const QString &kind, const QString &words, int w = 0,
                       int n = 0) {
    if (with)
      *with = w;
    if (of)
      *of = n;
    if (text)
      *text = words;
    return kind;
  };
  const study::ActiveCase *a = backend().active();
  const study::Case *c = a ? a->currentCase() : nullptr;
  if (!c || !studyOpen())
    return put(s("none"), QString());
  if (guideRunning())
    return put(s("running"), TdvmsWidgetText::tr("downloading"));
  if (c->stations.isEmpty())
    return put(s("noStation"), TdvmsWidgetText::tr("no station ticked"));
  // What a Features run of the case would find: the Cases page's Data
  // column.
  const study::Study &st = backend().store()->study();
  const auto index = study::WaveIndex::shared(st.dir);
  int n = 0;
  for (const study::StationRef &x : c->stations)
    n += study::hasWaveforms(st, x) &&
                 !study::chooseWaveFiles(st, *index, x, c->spanStart(), c->time)
                      .files.isEmpty()
             ? 1
             : 0;
  const int total = int(c->stations.size());
  return put(
      n == total ? s("ok")
      : n == 0   ? s("missing")
                 : s("partial"),
      TdvmsWidgetText::tr("waveforms for %1 of %n station(s)", nullptr, total)
          .arg(n),
      n, total);
}

// ---- the guide ----

Campaign TdvmsService::download() const {
  return studyOpen() ? studyDownload(studyDir(), false) : Campaign{};
}

bool TdvmsService::guidePortalRunning() const {
  return portalJob_ && portalJob_->state() == Job::State::Running;
}

bool TdvmsService::guideRunning() const {
  return guidePortalRunning() ||
         (guideFdsnJob_ && guideFdsnJob_->state() == Job::State::Running);
}

void TdvmsService::setWanted(const QJsonObject &args) {
  wanted_ = TdvmsWanted{};
  wanted_.stations = stringsFromJson(args.value(s("stations")));
  const QDateTime start =
      QDateTime::fromString(args.value(s("start")).toString(), Qt::ISODate);
  const QDateTime end =
      QDateTime::fromString(args.value(s("end")).toString(), Qt::ISODate);
  wanted_.first = start.isValid() ? start.toUTC().date() : QDate();
  // Whole days are downloaded: include the day the span ends on.
  wanted_.dayAfterLast =
      end.isValid() ? end.toUTC().date().addDays(1) : QDate();
  wanted_.network = args.value(s("network")).toString();
  wanted_.caseName = args.value(s("case")).toString();
  // Where the case is, when the sender said so.
  if (args.contains(s("lat")) && args.contains(s("lon"))) {
    wanted_.hasPlace = true;
    wanted_.lat = args.value(s("lat")).toDouble();
    wanted_.lon = args.value(s("lon")).toDouble();
    wanted_.zoneKm = args.value(s("zone_km")).toDouble();
  }
  // Where a station not in the portal's list stands (from the Map).
  if (args.contains(s("stationLat")) && args.contains(s("stationLon")) &&
      !wanted_.stations.isEmpty()) {
    wanted_.hasStationPlace = true;
    wanted_.stationLat = args.value(s("stationLat")).toDouble();
    wanted_.stationLon = args.value(s("stationLon")).toDouble();
  }
  // With a study open the guide takes the case; without one the expert
  // view's forms do.
  if (studyOpen())
    setCase(wanted_.caseName, wanted_.stations, start, end, wanted_.network);
  // Several cases: "requests" says what each needs, so that a station is
  // asked for the spans of the cases that tick it, not for everything from
  // the earliest span to the latest event.
  const QJsonArray requests = args.value(s("requests")).toArray();
  if (studyOpen() && requests.size() > 1) {
    QMap<QString, TdvmsSpans> spans;
    for (const QJsonValue &v : requests) {
      const QJsonObject one = v.toObject();
      const QDateTime from =
          QDateTime::fromString(one.value(s("start")).toString(), Qt::ISODate);
      const QDateTime to =
          QDateTime::fromString(one.value(s("end")).toString(), Qt::ISODate);
      for (const QString &code : stringsFromJson(one.value(s("stations"))))
        spans[code] << qMakePair(from, to);
    }
    setSpans(spans);
  }
  refreshGuide();
}

QJsonObject TdvmsService::stationRequest(const QJsonObject &args) {
  const QString code = args.value(s("station")).toString().trimmed();
  QJsonObject out{{s("stations"),
                   jsonStrings(code.isEmpty() ? QStringList()
                                              : QStringList{code})}};
  const QString net = args.value(s("network")).toString();
  if (!net.isEmpty())
    out.insert(s("network"), net);
  if (args.contains(s("lat")) && args.contains(s("lon"))) {
    out.insert(s("stationLat"), args.value(s("lat")));
    out.insert(s("stationLon"), args.value(s("lon")));
  }
  return out;
}

bool TdvmsService::followActive() {
  const study::ActiveCase *a = backend().active();
  const study::Case *c = a ? a->currentCase() : nullptr;
  if (!c || !studyOpen() || c->stations.isEmpty())
    return false;
  // A download going on keeps its case in view.
  if (guideRunning())
    return false;
  Error e;
  const QJsonObject args = backend().cases().waveformRequest({c->id}, &e);
  if (args.isEmpty())
    return false;
  setWanted(args);
  return true;
}

void TdvmsService::setCase(const QString &name, const QStringList &stations,
                           const QDateTime &from, const QDateTime &to,
                           const QString &network) {
  from_ = from.toUTC();
  to_ = to.toUTC();
  // Whole days are downloaded: from the day the span starts on to the day
  // it ends on, that one included.
  first_ = from_.isValid() ? from_.date() : QDate();
  end_ = to_.isValid() ? (to_.time() == QTime(0, 0) && to_ > from_
                              ? to_.date()
                              : to_.date().addDays(1))
                       : QDate();
  case_ = name;
  stations_.clear();
  for (const QString &st : stations) {
    const QString code = normaliseStation(st);
    if (!code.isEmpty() && !stations_.contains(code))
      stations_ << code;
  }
  network_ = network.trimmed().toUpper();
  finished_.clear();
  spans_.clear();
  refreshGuide();
}

void TdvmsService::setSpans(const QMap<QString, TdvmsSpans> &perStation) {
  spans_.clear();
  for (auto it = perStation.begin(); it != perStation.end(); ++it) {
    const QString code = normaliseStation(it.key());
    if (code.isEmpty())
      continue;
    for (const auto &span : it.value())
      if (span.first.isValid() && span.second.isValid() &&
          span.second > span.first)
        spans_[code] << qMakePair(span.first.toUTC(), span.second.toUTC());
  }
  cover_.clear();
  refreshGuide();
}

void TdvmsService::setStations(const QStringList &stations) {
  QStringList next;
  for (const QString &st : stations) {
    const QString code = normaliseStation(st);
    if (!code.isEmpty() && !next.contains(code))
      next << code;
  }
  if (next == stations_)
    return;
  stations_ = next;
  refreshGuide();
}

bool TdvmsService::toggleWanted(const QString &code) {
  int at = -1;
  for (int i = 0; i < wanted_.stations.size(); ++i)
    if (wanted_.stations[i].compare(code, Qt::CaseInsensitive) == 0)
      at = i;
  if (at >= 0)
    wanted_.stations.removeAt(at);
  else
    wanted_.stations << code;
  // The guide's list follows the map.
  if (guide_.mode == TdvmsGuideMode::Case)
    setStations(wanted_.stations);
  else
    refreshGuide();
  return at < 0;
}

void TdvmsService::clearWanted() {
  wanted_.stations.clear();
  wanted_.hasPlace = false;
  refreshGuide();
}

void TdvmsService::setSource(const QString &code, Source source) {
  chosen_.insert(normaliseStation(code), source);
  refreshGuide();
}

void TdvmsService::setFdsnDefaults(const QString &service,
                                   const QString &channels) {
  if (!service.trimmed().isEmpty())
    fdsnService_ = service.trimmed();
  if (!channels.trimmed().isEmpty())
    fdsnChannels_ = channels.trimmed();
  refreshGuide();
}

void TdvmsService::dismiss() {
  case_.clear();
  stations_.clear();
  chosen_.clear();
  first_ = end_ = QDate();
  from_ = to_ = QDateTime();
  spans_.clear();
  finished_.clear();
  wanted_ = TdvmsWanted{};
  refreshGuide();
  emit guideDismissed();
}

void TdvmsService::refreshGuide() {
  computeGuide();
  textsOfGuide();
  emit guideChanged();
  emitEvent(s("tdvms.guideChanged"));
}

// What is there, what is missing, what would be asked for.
void TdvmsService::computeGuide() {
  const TdvmsGuideMode before = guide_.mode;
  TdvmsGuide g;
  g.caseName = case_;
  g.stations = stations_;
  g.first = first_;
  g.end = end_;
  g.running = guideRunning();
  g.portalRunning = guidePortalRunning();
  g.holdsStudy = holdsStudy();
  g.mailboxReady = mailboxReady();
  g.finished = finished_;
  if (!studyOpen()) {
    g.mode = TdvmsGuideMode::Off;
    guide_ = g;
    if (before != g.mode)
      emit guideModeChanged();
    return;
  }
  const Campaign c = download();
  g.download = c.ledgerPath;
  const QList<Row> portalRows =
      c.ledgerPath.isEmpty() ? QList<Row>() : Ledger(c.ledgerPath).rows();
  const QList<Row> fdsnRows =
      c.ledgerPath.isEmpty() ? QList<Row>() : Ledger(fdsnStatePath(c)).rows();

  const int spanDays =
      first_.isValid() && end_.isValid() ? int(first_.daysTo(end_)) : 0;
  const bool haveCase = !stations_.isEmpty() && spanDays > 0;
  QStringList codes = stations_;
  if (!haveCase) {
    // No case in hand: the stations whose requests are not all answered.
    codes.clear();
    for (const QString &st : stationsOf(portalRows) + stationsOf(fdsnRows))
      if (!codes.contains(st) && (progressOf(portalRows, st).open() > 0 ||
                                  progressOf(fdsnRows, st).open() > 0 ||
                                  progressOf(portalRows, st).failed > 0 ||
                                  progressOf(fdsnRows, st).failed > 0))
        codes << st;
  }
  g.mode = haveCase ? TdvmsGuideMode::Case
                    : (codes.isEmpty() ? TdvmsGuideMode::Idle
                                       : TdvmsGuideMode::Resume);

  const auto index = study::WaveIndex::shared(studyDir());
  const QString key = studyDir() + QLatin1Char('|') +
                      from_.toString(Qt::ISODate) + QLatin1Char('|') +
                      to_.toString(Qt::ISODate);
  if (indexSeen_ != index || coverKey_ != key) {
    indexSeen_ = index;
    coverKey_ = key;
    cover_.clear();
  }
  const QList<study::WaveStation> indexed = index->stations();
  const QList<QDate> days =
      haveCase ? daysBetween(first_, end_) : QList<QDate>();
  int portalDays = 0, fdsnDays = 0;
  for (const QString &code : codes) {
    TdvmsGuideRow row;
    row.code = code;
    row.known = defaultSource(code, portal_) == Source::Portal;
    row.network = portalNetwork(code, portal_);
    if (row.network.isEmpty())
      for (const study::WaveStation &w : indexed)
        if (w.code.compare(code, Qt::CaseInsensitive) == 0)
          row.network = w.network;
    const RequestProgress pp = progressOf(portalRows, code);
    const RequestProgress fp = progressOf(fdsnRows, code);
    if (chosen_.contains(code))
      row.source = chosen_.value(code);
    else if (!haveCase)
      row.source = pp.empty() && !fp.empty() ? Source::Fdsn : Source::Portal;
    else
      row.source = defaultSource(code, portal_);
    if (row.network.isEmpty())
      row.network =
          !network_.isEmpty() && row.source == Source::Fdsn
              ? network_
              : (row.source == Source::Fdsn ? QStringLiteral("KO") : QString());
    if (haveCase) {
      if (!cover_.contains(code)) {
        // What the study has of the span: study::spanData, the function
        // the Cases page and the Runs cells count with, on the same span.
        Cover cv;
        const study::SpanData span = study::spanData(*index, code, from_, to_);
        cv.have = span.days;
        cv.spanDays = span.spanDays;
        cv.approximate = span.approximate;
        cv.atLeast = span.atLeast;
        cv.indexed = span.known;
        cv.thin = span.thin();
        cv.dataFirst = span.first;
        cv.dataLast = span.last;
        // Which whole days to ask for: the ones of the span with no data.
        if (spans_.contains(code)) {
          // Several cases: the days of the spans of those that tick this
          // station, each day once, and nothing between them.
          QList<QDate> own;
          cv.approximate = cv.atLeast = false;
          for (const auto &one : spans_.value(code)) {
            const study::SpanData d =
                study::spanData(*index, code, one.first, one.second);
            cv.approximate = cv.approximate || d.approximate;
            cv.atLeast = cv.atLeast || d.atLeast;
            const QDate last = one.second.addMSecs(-1).date();
            for (QDate day = one.first.date(); day <= last;
                 day = day.addDays(1))
              if (!own.contains(day))
                own << day;
          }
          std::sort(own.begin(), own.end());
          for (const QDate &d : std::as_const(own))
            if (index->daysCovered(code, dayStartUtc(d),
                                   dayStartUtc(d.addDays(1))) == 0)
              cv.missing << d;
          cv.spanDays = int(own.size());
          cv.have = cv.spanDays - int(cv.missing.size());
          cv.thin = cv.have > 0 &&
                    double(cv.have) <
                        defaults::kMinSpanCoverage * double(cv.spanDays);
        } else if (cv.have == 0)
          cv.missing = days;
        else
          for (const QDate &d : days)
            if (index->daysCovered(code, dayStartUtc(d),
                                   dayStartUtc(d.addDays(1))) == 0)
              cv.missing << d;
        cover_.insert(code, cv);
      }
      const Cover &cv = cover_[code];
      row.have = cv.have;
      row.spanDays = cv.spanDays;
      row.approximate = cv.approximate;
      row.atLeast = cv.atLeast;
      row.indexed = cv.indexed;
      row.thin = cv.thin;
      row.dataFirst = cv.dataFirst;
      row.dataLast = cv.dataLast;
      row.missing = cv.missing;
      // Days the station did not exist on are not asked for: the source
      // could only answer "no data", one request at a time.
      QList<QDate> askable = row.missing;
      {
        const StationDates &dates = StationDates::shared();
        const QString net =
            dates.known(code, row.network) ? row.network : QString();
        if (dates.known(code, net)) {
          askable.clear();
          for (const QDate &d : std::as_const(row.missing))
            if (dates.mayHaveData(code, d, net))
              askable << d;
          row.notOperating = int(row.missing.size() - askable.size());
          if (row.notOperating > 0 && !row.missing.isEmpty())
            row.datesNote = operatingNote(code, row.missing.first(),
                                          row.missing.last(), net);
        }
      }
      // What would be new: days nothing asks for yet. A request that
      // failed is not written a second time; Retry failed puts it back.
      const auto known = [&code](const QList<Row> &rows) {
        QSet<QString> ids;
        for (const Row &r : rows)
          if (str(r, "station").compare(code, Qt::CaseInsensitive) == 0)
            ids.insert(str(r, "start").left(10));
        return ids;
      };
      if (row.source == Source::Portal) {
        const QSet<QString> have = known(portalRows);
        for (const auto &w : windowsForDays(
                 first_, end_, daysNotRequested(askable, portalRows, code),
                 kChunkDays))
          if (!have.contains(w.first.left(10)))
            row.windows << w;
      } else if (row.source == Source::Fdsn) {
        const QSet<QString> have = known(fdsnRows);
        for (const QDate &d : daysNotRequested(askable, fdsnRows, code))
          if (!have.contains(d.toString(Qt::ISODate)))
            row.fdsnDays << d;
      }
    }
    row.progress = row.source == Source::Fdsn ? fp : pp;
    if (row.source == Source::Portal) {
      portalDays += daysIn(row.windows);
      for (const Row &r : portalRows)
        if (str(r, "station").compare(code, Qt::CaseInsensitive) == 0 &&
            (str(r, "state") == QLatin1String("pending") ||
             kInFlight.contains(str(r, "state"))))
          portalDays += daysIn({{str(r, "start"), str(r, "end")}});
    } else if (row.source == Source::Fdsn) {
      fdsnDays += int(row.fdsnDays.size()) + fp.open();
    }
    g.rows << row;
  }
  g.portalBytes = estimateBytes(portalRows, portalDays, kPortalBytesPerDay);
  g.fdsnBytes = estimateBytes(fdsnRows, fdsnDays, kFdsnBytesPerDay);
  if (g.mode != TdvmsGuideMode::Idle) {
    const QString where =
        c.ledgerPath.isEmpty() ? studyDir() : QFileInfo(c.ledgerPath).path();
    g.freeBytes = tdvms::freeBytes(where);
    g.diskNote = diskCheck(where, portalRows, std::nullopt);
  }
  for (const TdvmsGuideRow &r : g.rows) {
    g.failed += r.progress.failed;
    if (r.source == Source::Portal) {
      ++g.portalStations;
      g.newRequests += int(r.windows.size());
      g.openRequests += r.progress.open();
    } else if (r.source == Source::Fdsn) {
      g.newDays += int(r.fdsnDays.size());
      g.openDays += r.progress.open();
    }
  }
  guide_ = g;
  if (before != g.mode)
    emit guideModeChanged();
}

QString TdvmsService::blockedReason() const {
  const TdvmsGuide &g = guide_;
  if (g.mode != TdvmsGuideMode::Case && g.mode != TdvmsGuideMode::Resume)
    return {};
  if (guideRunning())
    return CaseDownloadsText::tr(
        "The download is running. Stop it to change what is asked "
        "for.");
  // A study this window does not hold (its folder cannot be written to, so
  // no lock could be taken) is looked at here, not downloaded into.
  if (!holdsStudy())
    return CaseDownloadsText::tr(
        "This study's folder cannot be written to, so the "
        "application does not hold the study and nothing is "
        "downloaded into it. Open it from a place you can write to.");
  int toPlan = 0, open = 0, portalOpen = 0, fdsnWork = 0;
  for (const TdvmsGuideRow &r : g.rows) {
    if (r.source == Source::None)
      continue;
    toPlan += int(r.windows.size()) + int(r.fdsnDays.size());
    open += r.progress.open();
    if (r.source == Source::Portal)
      portalOpen += int(r.windows.size()) + r.progress.open();
    else
      fdsnWork += int(r.fdsnDays.size()) + r.progress.open();
  }
  if (toPlan + open == 0) {
    int failed = 0;
    for (const TdvmsGuideRow &r : g.rows)
      failed += r.progress.failed;
    if (failed > 0)
      return CaseDownloadsText::tr(
          "Nothing is waiting. %n request(s) failed: press Retry "
          "failed to ask for them again.",
          nullptr, failed);
    return g.mode == TdvmsGuideMode::Case
               ? CaseDownloadsText::tr(
                     "Nothing to download: the study has every day of the "
                     "span for these stations, or it has been asked for "
                     "already.")
               : CaseDownloadsText::tr("Nothing is waiting to be downloaded.");
  }
  const qint64 need = g.portalBytes + g.fdsnBytes;
  if (g.freeBytes >= 0 && need > 0 &&
      need + qint64(kFloorGb * 1e9) > g.freeBytes)
    return CaseDownloadsText::tr(
               "Not enough room on the disk of the study: about %1 are "
               "needed and %2 are free. Free some space, or set \"Do not "
               "download\" for some stations.")
        .arg(sizeText(need), sizeText(g.freeBytes));
  if (fdsnWork == 0 && portalOpen > 0) {
    if (!mailboxReady())
      return CaseDownloadsText::tr(
          "These stations are asked for at AFAD, which answers by "
          "e-mail: set up the mailbox first.");
    if (hooks_.addressBusy(hooks_.address()))
      return CaseDownloadsText::tr(
          "Another download is using the mailbox address right "
          "now. It has to end before this one can ask AFAD.");
  }
  return {};
}

// The words of the panel and of each row.
void TdvmsService::textsOfGuide() {
  TdvmsGuide &g = guide_;
  const bool isRunning = g.running;
  g.sourceHelp =
      CaseDownloadsText::tr(
          "Where this station's waveforms are asked for. The rule: a "
          "station that AFAD's portal lists with an instrument is asked "
          "for there, in requests of %1 days that AFAD answers by e-mail; "
          "any other station is asked for at an FDSN service (%2, "
          "channels %3; both can be changed in the FDSN form under All "
          "downloads), one file per day and no mailbox. Change it here if "
          "you know better, or leave a station out.")
          .arg(kChunkDays)
          .arg(fdsnService_, fdsnChannels_);
  for (TdvmsGuideRow &r : g.rows) {
    if (!r.known && r.source != Source::None)
      r.nameTip = CaseDownloadsText::tr(
                      "AFAD's portal does not list %1 with an instrument, "
                      "so it is asked for at the FDSN service.")
                      .arg(r.code);
    // What the study has.
    QString have = QStringLiteral("—");
    QString haveTip;
    if (g.mode == TdvmsGuideMode::Case) {
      const int of = r.spanDays;
      if (r.have == 0 && !r.atLeast && r.dataFirst.isValid()) {
        // Data, but none of it in the span: not the same as no data.
        have = CaseDownloadsText::tr("⚠ none in the span (it has %1 to %2)")
                   .arg(r.dataFirst.toString(Qt::ISODate),
                        r.dataLast.toString(Qt::ISODate));
      } else {
        have = r.have == 0
                   ? CaseDownloadsText::tr("none of %n day(s)", nullptr, of)
               : r.atLeast ? CaseDownloadsText::tr("at least %1 of %n day(s)",
                                                   nullptr, of)
                                 .arg(r.have)
               : r.approximate
                   ? CaseDownloadsText::tr("about %1 of %n day(s)", nullptr, of)
                         .arg(r.have)
                   : CaseDownloadsText::tr("%1 of %n day(s)", nullptr, of)
                         .arg(r.have);
        if (r.thin) {
          have = CaseDownloadsText::tr("⚠ %1: too little to run on").arg(have);
          haveTip = CaseDownloadsText::tr(
              "The station has data on only a small part of the "
              "span; a run on it would rest on very little.");
        }
      }
      if (r.approximate || r.atLeast)
        haveTip += (haveTip.isEmpty() ? QString() : QStringLiteral(" ")) +
                   CaseDownloadsText::tr(
                       "Some of this station's files have only been looked "
                       "at quickly; the exact count follows when the study "
                       "has read them.");
    }
    r.haveText = have;
    r.haveTip = haveTip;

    // What is still to get.
    QString toGet;
    const int toCome = int(r.missing.size()) - r.notOperating;
    if (r.source == Source::None)
      toGet = QStringLiteral("—");
    else if (g.mode != TdvmsGuideMode::Case)
      toGet = r.source == Source::Portal
                  ? CaseDownloadsText::tr("%n request(s) open", nullptr,
                                          r.progress.open())
                  : CaseDownloadsText::tr("%n day(s) open", nullptr,
                                          r.progress.open());
    else if (r.missing.isEmpty())
      toGet = CaseDownloadsText::tr("nothing: all there");
    else if (r.notOperating == int(r.missing.size()))
      // Nothing can be had: the station opened later or closed earlier.
      toGet =
          CaseDownloadsText::tr("nothing: %1")
              .arg(r.datesNote.isEmpty()
                       ? CaseDownloadsText::tr("the station was not operating")
                       : r.datesNote);
    else if (r.windows.isEmpty() && r.fdsnDays.isEmpty() &&
             r.progress.failed == 0 && r.progress.open() == 0 &&
             r.progress.fetched > 0)
      // Downloaded; the count on the left follows when the study has read
      // the new files.
      toGet = CaseDownloadsText::tr(
          "fetched; the study has not read the files yet");
    else if (r.windows.isEmpty() && r.fdsnDays.isEmpty() &&
             r.progress.failed > 0)
      toGet = CaseDownloadsText::tr(
          "%n day(s) to get; what failed can be asked for again", nullptr,
          toCome);
    else if (r.source == Source::Portal)
      toGet = r.windows.isEmpty()
                  ? CaseDownloadsText::tr("%n day(s) to get, asked for already",
                                          nullptr, toCome)
                  : CaseDownloadsText::tr("%1 day(s) to get: %n new request(s)",
                                          nullptr, int(r.windows.size()))
                        .arg(toCome);
    else
      toGet = r.fdsnDays.isEmpty()
                  ? CaseDownloadsText::tr("%n day(s) to get, asked for already",
                                          nullptr, toCome)
                  : CaseDownloadsText::tr(
                        "%1 day(s) to get: %n new day(s) to ask for", nullptr,
                        int(r.fdsnDays.size()))
                        .arg(toCome);
    r.toGetTip.clear();
    if (r.notOperating > 0 && g.mode == TdvmsGuideMode::Case &&
        r.source != Source::None) {
      if (r.notOperating < int(r.missing.size()))
        toGet += QStringLiteral(" · ") +
                 CaseDownloadsText::tr("%n day(s) left out: not operating",
                                       nullptr, r.notOperating);
      r.toGetTip =
          CaseDownloadsText::tr(
              "AFAD's station page gives the dates %1 was operating (%2). "
              "Days outside them are not asked for. The dates say when the "
              "station existed, not that it has data on every day between "
              "them.")
              .arg(r.code, operatingRange(r.code));
    }
    r.toGet = toGet;

    // How far its requests have come.
    const RequestProgress &p = r.progress;
    const bool portal = r.source == Source::Portal;
    QString state;
    if (r.source == Source::None) {
      state = CaseDownloadsText::tr("left out");
    } else if (!p.empty()) {
      QStringList bits;
      if (p.open() > 0 || p.done() < p.total) {
        bits << (portal ? CaseDownloadsText::tr("%1 of %n request(s) answered",
                                                nullptr, p.total)
                              .arg(p.done())
                        : CaseDownloadsText::tr("%1 of %n day(s) done", nullptr,
                                                p.total)
                              .arg(p.done()));
        if (portal && !isRunning && !g.mailboxReady)
          bits << CaseDownloadsText::tr("waiting for the mailbox");
      } else {
        bits << (portal ? CaseDownloadsText::tr("%n request(s) fetched",
                                                nullptr, p.fetched)
                        : CaseDownloadsText::tr("%n day(s) fetched", nullptr,
                                                p.fetched));
      }
      if (p.noData > 0)
        bits << CaseDownloadsText::tr("%n without data at the source", nullptr,
                                      p.noData);
      if (p.failed > 0)
        bits << CaseDownloadsText::tr("%n failed (%1)", nullptr, p.failed)
                    .arg(p.failures.isEmpty()
                             ? CaseDownloadsText::tr("no reason given")
                             : p.failures.first());
      state = bits.join(QStringLiteral(" · "));
    }
    r.state = state;
    r.stateTip =
        p.failures.isEmpty()
            ? QString()
            : CaseDownloadsText::tr("Failed: %1")
                  .arg(p.failures.mid(0, 12).join(QStringLiteral("; ")));
  }

  // The panel.
  g.title = g.hint = g.cardTitle = g.cardHint = g.summary = g.summaryTip =
      g.mailNote = g.mailButton = g.goText = QString();
  if (g.mode == TdvmsGuideMode::Idle) {
    g.title = CaseDownloadsText::tr("Waveforms for a case");
    g.hint = CaseDownloadsText::tr(
        "To download what a case needs, select the case on "
        "the Cases page and press \"Next: get waveforms\". "
        "This page then lists its stations, what the study "
        "already has and what is missing.");
  }
  g.blocked = blockedReason();
  g.why = isRunning
              ? CaseDownloadsText::tr("Downloading. The table follows the "
                                      "requests; the full log is in the Jobs "
                                      "panel.")
              : g.blocked;
  if (g.mode != TdvmsGuideMode::Case && g.mode != TdvmsGuideMode::Resume)
    return;
  const int spanDays =
      first_.isValid() && end_.isValid() ? int(first_.daysTo(end_)) : 0;
  const QString period = spanDays > 0
                             ? CaseDownloadsText::tr("%1 to %2")
                                   .arg(first_.toString(Qt::ISODate),
                                        end_.addDays(-1).toString(Qt::ISODate))
                             : QString();
  g.cardTitle = CaseDownloadsText::tr("Stations and sources");
  if (g.mode == TdvmsGuideMode::Case) {
    g.title = case_.isEmpty()
                  ? CaseDownloadsText::tr("Missing waveforms")
                  : CaseDownloadsText::tr("Missing waveforms: %1").arg(case_);
    g.hint = CaseDownloadsText::tr(
        "The table says what the study's waveform folders "
        "hold for these days and what is missing. One button "
        "asks for all of it and files it in the study.");
    g.cardHint = CaseDownloadsText::tr("%n station(s) · span %1", nullptr,
                                       int(g.rows.size()))
                     .arg(period);
  } else {
    g.title = CaseDownloadsText::tr("An unfinished download of this study");
    g.hint = CaseDownloadsText::tr(
        "Requests made earlier for this study are still "
        "open. Resume to go on where it stopped; nothing is "
        "asked for twice.");
    g.cardHint =
        CaseDownloadsText::tr("%n station(s)", nullptr, int(g.rows.size()));
  }

  // What the button would do, and what it costs.
  QStringList parts;
  if (g.newRequests + g.openRequests > 0)
    parts << CaseDownloadsText::tr("%n request(s) to AFAD (about %1)", nullptr,
                                   g.newRequests + g.openRequests)
                 .arg(sizeText(g.portalBytes));
  if (g.newDays + g.openDays > 0)
    parts << CaseDownloadsText::tr("%n day(s) from the FDSN service (about %1)",
                                   nullptr, g.newDays + g.openDays)
                 .arg(sizeText(g.fdsnBytes));
  QString summary = parts.isEmpty()
                        ? QString()
                        : CaseDownloadsText::tr("To download: %1.")
                              .arg(parts.join(CaseDownloadsText::tr("; ")));
  if (g.freeBytes >= 0 && !parts.isEmpty())
    summary += QLatin1Char(' ') +
               CaseDownloadsText::tr("Free on the study's disk: %1.")
                   .arg(sizeText(g.freeBytes));
  if (!g.diskNote.isEmpty())
    summary += QLatin1Char(' ') + g.diskNote;
  // The folder is named by what it is, not by its path: this page ends up
  // in screenshots, and the path is in the tooltip.
  if (!parts.isEmpty())
    summary += QLatin1Char(' ') +
               CaseDownloadsText::tr(
                   "The files go into the study's folder, under \"%1\".")
                   .arg(QLatin1String(kStudyDownloadsDir));
  g.summary = summary;
  g.summaryTip =
      CaseDownloadsText::tr(
          "Sizes are rough: what this download has fetched per day so far, "
          "or, before anything was fetched, %1 per station and day from "
          "AFAD and %2 from an FDSN service. The folder is %3.")
          .arg(sizeText(kPortalBytesPerDay), sizeText(kFdsnBytesPerDay),
               QDir::toNativeSeparators(studyDownloadsRoot(studyDir())));

  // The mailbox: only AFAD needs it.
  if (g.portalStations > 0) {
    g.mailNote =
        g.mailboxReady
            ? CaseDownloadsText::tr("Mailbox for AFAD's links: %1.")
                  .arg(maskAddress(hooks_.address()))
            : CaseDownloadsText::tr(
                  "AFAD's portal does not hand out files directly: it "
                  "e-mails a link for each request. The application reads "
                  "those e-mails from a mailbox you set up once. Until "
                  "then the %n station(s) asked for at AFAD wait; stations "
                  "from the FDSN service are fetched right away.",
                  nullptr, g.portalStations);
    g.mailButton = g.mailboxReady
                       ? CaseDownloadsText::tr("Change the mailbox…")
                       : CaseDownloadsText::tr("Set up the mailbox…");
  }
  g.goText = g.newRequests + g.newDays == 0 && g.openRequests + g.openDays > 0
                 ? CaseDownloadsText::tr("Resume the download")
                 : CaseDownloadsText::tr("Download the missing data");
}

// ---- the one click ----

TdvmsPlanned TdvmsService::planGuide() {
  TdvmsPlanned out;
  if (!holdsStudy())
    return out;
  computeGuide();
  bool any = false;
  for (const TdvmsGuideRow &r : guide_.rows)
    any = any || !r.windows.isEmpty() || !r.fdsnDays.isEmpty();
  if (!any)
    return out;
  const Campaign c = studyDownload(studyDir(), true);
  Ledger portal(c.ledgerPath);
  Ledger fdsn(fdsnStatePath(c));
  for (const TdvmsGuideRow &r : guide_.rows) {
    if (r.source == Source::Portal && !r.windows.isEmpty())
      out.portalRequests += addChunks(portal, r.code, r.windows);
    else if (r.source == Source::Fdsn && !r.fdsnDays.isEmpty())
      out.fdsnDays += fdsnPlan(fdsn, r.code, r.fdsnDays, r.network,
                               fdsnChannels_, fdsnService_);
  }
  emit downloadChanged(c.ledgerPath);
  emitEvent(s("tdvms.downloadChanged"), {{s("ledger"), c.ledgerPath}});
  return out;
}

void TdvmsService::nudgeStudy() {
  // The folders the transfers file under are the study's waveform folders.
  // Saving the study, even unchanged, is what makes the Cases page look at
  // them again and read the new files.
  const Campaign c = download();
  if (c.ledgerPath.isEmpty() || !holdsStudy())
    return;
  QStringList dirs;
  if (!Ledger(c.ledgerPath).rows().isEmpty())
    dirs << c.raw;
  if (!Ledger(fdsnStatePath(c)).rows().isEmpty())
    dirs << fdsnDefaultOut(c);
  for (const QString &d : dirs)
    QDir().mkpath(d);
  backend().store()->update([&dirs](study::Study &st) {
    for (const QString &d : dirs)
      st.addWaveformRoot(d);
  });
}

void TdvmsService::startGuide() {
  if (!holdsStudy() || guideRunning())
    return;
  const Campaign c = download();
  if (c.ledgerPath.isEmpty())
    return;
  nudgeStudy();
  const QString studyName = backend().store()->study().name;
  const QPointer<TdvmsService> self(this);
  const auto watch = [this, self](Job *job) {
    connect(job, &Job::stateChanged, this, [self, job] {
      if (self && ended(job))
        self->guideJobEnded();
    });
  };

  // AFAD: one run that works through every request still open.
  Ledger portal(c.ledgerPath);
  const bool portalOpen =
      !portal.inState(QStringList{QStringLiteral("pending")} + kInFlight)
           .isEmpty();
  if (portalOpen && mailboxReady() && !hooks_.addressBusy(hooks_.address())) {
    RunOptions opt;
    opt.address = hooks_.address().trimmed();
    try {
      opt.slotCount = slotCount();
    } catch (const std::exception &) {
      opt.slotCount = kDefaultSlots;
    }
    opt.exitWhenDone = true;
    opt.mailbox = hooks_.credentials();
    opt.notifyTargets = notifyTargets();
    // The guided download always ends by itself: its "complete" note is the
    // end of its job.
    auto *job = new TaskJob(
        CaseDownloadsText::tr("waveforms from AFAD: %1").arg(studyName),
        QStringLiteral("tdvms"),
        CaseDownloadsText::tr("%1 request slot(s) from %2")
            .arg(opt.slotCount)
            .arg(maskAddress(opt.address)),
        hooks_.portalRun(c, opt, notifier(true)));
    portalJob_ = job;
    backend().jobs().start(job);
    watch(job);
  }

  // FDSN: every waiting day, oldest first.
  const QString statePath = fdsnStatePath(c), outDir = fdsnDefaultOut(c);
  if (!Ledger(statePath)
           .inState({QStringLiteral("pending"), QStringLiteral("claimed")})
           .isEmpty()) {
    const auto makeHttp = hooks_.http;
    const FdsnOptions options = hooks_.fdsn;
    auto *job = new TaskJob(
        CaseDownloadsText::tr("waveforms from FDSN: %1").arg(studyName),
        QStringLiteral("tdvms"),
        CaseDownloadsText::tr(
            "the waiting days, into the study's downloads folder"),
        [statePath, outDir, makeHttp, options](TaskContext &ctx) -> int {
          try {
            Ledger ledger(statePath);
            fdsnReclaim(ledger);
            const int adopted = fdsnAdopt(ledger, outDir);
            if (adopted > 0)
              ctx.log(CaseDownloadsText::tr("%n day(s) were on disk already",
                                            nullptr, adopted));
            auto http = makeHttp();
            const auto counts = fdsnWork(
                ledger, outDir, *http, options,
                [&](const QString &m) { ctx.log(m); },
                [&] { return ctx.cancelled(); },
                [&](int done, int total) {
                  if (total)
                    ctx.progress(double(done) / total,
                                 QStringLiteral("%1/%2").arg(done).arg(total));
                });
            QStringList bits;
            for (auto it = counts.begin(); it != counts.end(); ++it)
              bits << QStringLiteral("%1 %2").arg(it.value()).arg(it.key());
            ctx.log(CaseDownloadsText::tr("done: %1").arg(bits.join(", ")));
            return counts.value(QStringLiteral("failed")) > 0 ? 1 : 0;
          } catch (const std::exception &e) {
            ctx.log(QString::fromUtf8(e.what()));
            return 1;
          }
        });
    guideFdsnJob_ = job;
    backend().jobs().start(job);
    watch(job);
  }
  finished_.clear();
  if (guideRunning())
    ticker_->start();
  refreshGuide();
  emit guideRunningChanged();
  emitRun();
}

bool TdvmsService::downloadGuide(TdvmsPlanned *planned, Error *error) {
  computeGuide();
  const QString why = blockedReason();
  if (!why.isEmpty()) {
    if (error)
      *error = Error{s("tdvms.blocked"), why, {}};
    return false;
  }
  try {
    const TdvmsPlanned p = planGuide();
    if (planned)
      *planned = p;
  } catch (const std::exception &e) {
    finished_ = CaseDownloadsText::tr("The download could not be prepared: %1")
                    .arg(QString::fromUtf8(e.what()));
    refreshGuide();
    if (error)
      *error = Error{errors::kFailed, finished_, {}};
    return false;
  }
  startGuide();
  return true;
}

void TdvmsService::stopGuide() {
  if (portalJob_ && portalJob_->state() == Job::State::Running)
    portalJob_->cancel();
  if (guideFdsnJob_ && guideFdsnJob_->state() == Job::State::Running)
    guideFdsnJob_->cancel();
}

void TdvmsService::retryGuide() {
  const Campaign c = download();
  if (c.ledgerPath.isEmpty() || guideRunning() || !holdsStudy())
    return;
  Ledger portal(c.ledgerPath);
  Ledger fdsn(fdsnStatePath(c));
  for (const TdvmsGuideRow &r : guide_.rows) {
    retryFailed(portal, r.code);
    fdsnRetryFailed(fdsn, r.code);
  }
  emit downloadChanged(c.ledgerPath);
  emitEvent(s("tdvms.downloadChanged"), {{s("ledger"), c.ledgerPath}});
  startGuide();
}

void TdvmsService::guideJobEnded() {
  if (guideRunning())
    return;
  ticker_->stop();
  computeGuide();
  int failed = 0, open = 0;
  for (const TdvmsGuideRow &r : guide_.rows) {
    failed += r.progress.failed;
    open += r.progress.open();
  }
  const bool cancelled =
      (portalJob_ && portalJob_->state() == Job::State::Cancelled) ||
      (guideFdsnJob_ && guideFdsnJob_->state() == Job::State::Cancelled);
  if (cancelled)
    finished_ = CaseDownloadsText::tr(
        "Stopped. What was not fetched yet stays asked for: "
        "press the button again to go on.");
  else if (open > 0)
    finished_ = CaseDownloadsText::tr(
        "The download ended with %n request(s) still open; see "
        "the Jobs panel for why, then press the button again.",
        nullptr, open);
  else if (failed > 0)
    finished_ = CaseDownloadsText::tr(
        "Finished, but %n request(s) failed. The table says "
        "which and why; Retry failed asks for them again.",
        nullptr, failed);
  else
    finished_ = CaseDownloadsText::tr(
        "Finished. The study reads the new files now; the "
        "Cases page shows them when it has.");
  // The Cases page scans the folders again when the study is saved.
  nudgeStudy();
  refreshGuide();
  emit guideRunningChanged();
  emitRun();
}

// ---- the declarations ----

void TdvmsService::install(Dispatcher &d) {
  d.addType({s("TdvmsCampaign"),
             s("{ name: string; ledger: string; raw: string; log: string }"),
             s("A download campaign: its ledger (the list of requests), "
               "where its archives are filed, and its run log.")});
  d.addType({s("TdvmsChunk"),
             s("{ id: string; station: string; start: string | null; end: "
               "string | null; state: string; slot: string; attempts: number; "
               "bytes: number; note: string; submittedAt: string | null; "
               "fetchedAt: string | null }"),
             s("One request of a ledger: a station's window, its state "
               "(pending, claimed, submitted, fetched, nodata, failed, "
               "retired) and the slot holding it, masked.")});
  d.addType({s("TdvmsStation"),
             s("{ code: string; network: string; lat: number; lon: number; "
               "devices: string; requestable: boolean; operating: string; "
               "ruledOut: boolean; note: string }"),
             s("A station of the portal's list, with when it was operating; "
               "ruledOut when it cannot have data on the days asked about, "
               "and note says why.")});
  d.addType({s("TdvmsPlanCheck"),
             s("{ problem: string; windows: number; windowError: string; "
               "warning: string }"),
             s("Whether a station's windows can be planned (problem empty), "
               "how many (or why they cannot be laid out), and what earlier "
               "campaigns learnt of it.")});
  d.addType({s("TdvmsMailbox"),
             s("{ host: string; user: string; passwordSet: boolean; slots: "
               "number; notify: string[]; sources: string[]; "
               "credentialsPath: string; settingsPath: string; address: "
               "string; complete: boolean }"),
             s("The mailbox AFAD's links arrive in and the run defaults. The "
               "password is never given: passwordSet says whether one is "
               "saved.")});
  d.addType({s("TdvmsGap"),
             s("{ start: string | null; end: string | null; seconds: number; "
               "why: string }"),
             s("A gap in a channel's archives, and why.")});
  d.addType({s("TdvmsCoverageChannel"),
             s("{ label: string; fraction: number; requested: number; gaps: "
               "TdvmsGap[]; largest: number; timeline: string }"),
             s("A channel's coverage of the requested time: the share "
               "present, the seconds asked for, its gaps (largest: the "
               "index of the largest of a second or more, -1 when none) and "
               "a timeline of 48 glyphs.")});
  d.addType({s("TdvmsCoverageStation"),
             s("{ code: string; channels: TdvmsCoverageChannel[] }"),
             s("A station's channels; none when it has no archives.")});
  d.addType({s("TdvmsCoverage"),
             s("{ ledger: string; raw: string; stations: "
               "TdvmsCoverageStation[] }"),
             s("The coverage of a campaign's archives.")});
  d.addType({s("TdvmsRunState"),
             s("{ run: number | null; fdsn: number | null; runLedger: string; "
               "guideRunning: boolean; guidePortal: boolean; registered: "
               "string }"),
             s("The jobs of the expert run and FDSN pull (null when none), "
               "whether the guide downloads (and asks AFAD), and the folder "
               "last made one of the study's waveform folders.")});
  d.addType({s("TdvmsSource"), s("\"portal\" | \"fdsn\" | \"none\""),
             s("Where a station's waveforms are asked for.")});
  d.addType({s("TdvmsGuideMode"),
             s("\"off\" | \"idle\" | \"case\" | \"resume\""),
             s("No study; a study and nothing asked for; a case's stations; "
               "an unfinished download of the study.")});
  d.addType({s("TdvmsProgress"),
             s("{ total: number; waiting: number; underWay: number; fetched: "
               "number; noData: number; failed: number; bytes: number; "
               "failures: string[] }"),
             s("How far a station's requests have come.")});
  d.addType({s("TdvmsWindow"),
             s("{ start: string | null; end: string | null }"),
             s("A request's window.")});
  d.addType({s("TdvmsGuideRow"),
             s("{ code: string; network: string; source: TdvmsSource; known: "
               "boolean; have: number; spanDays: number; approximate: boolean; "
               "atLeast: boolean; indexed: boolean; thin: boolean; dataFirst: "
               "string | null; dataLast: string | null; missing: string[]; "
               "notOperating: number; datesNote: string; windows: "
               "TdvmsWindow[]; fdsnDays: string[]; progress: TdvmsProgress; "
               "nameTip: string; haveText: string; haveTip: string; toGet: "
               "string; toGetTip: string; state: string; stateTip: string }"),
             s("A station of the guide: what the study has of the span, the "
               "days missing, what the button would ask for, how far its "
               "requests have come, and the words of its row.")});
  d.addType({s("TdvmsGuide"),
             s("{ mode: TdvmsGuideMode; caseName: string; stations: string[]; "
               "first: string | null; end: string | null; rows: "
               "TdvmsGuideRow[]; portalBytes: number; fdsnBytes: number; "
               "freeBytes: number | null; diskNote: string; running: boolean; "
               "portalRunning: boolean; holdsStudy: boolean; mailboxReady: "
               "boolean; newRequests: number; openRequests: number; newDays: "
               "number; openDays: number; failed: number; portalStations: "
               "number; download: string; title: string; hint: string; "
               "cardTitle: string; cardHint: string; summary: string; "
               "summaryTip: string; mailNote: string; mailButton: string; "
               "goText: string; blocked: string; finished: string; why: "
               "string; sourceHelp: string }"),
             s("The guide: what a case needs and what the study has, the "
               "cost, why the button is off (blocked), how the last "
               "transfers ended, and the words of the panel.")});
  d.addType({s("TdvmsWanted"),
             s("{ stations: string[]; first: string | null; dayAfterLast: "
               "string | null; network: string; caseName: string; lat?: "
               "number; lon?: number; zoneKm?: number; stationLat?: number; "
               "stationLon?: number }"),
             s("What was asked for: the stations, the whole days, where "
               "the case is when known, and where the first station stands "
               "when the sender said so.")});

  d.addEvent({s("tdvms.guideChanged"), s("tdvms.guide has news."), s("{}")});
  d.addEvent({s("tdvms.downloadChanged"),
              s("The study's download was made or written to."),
              s("{ ledger: string }")});
  d.addEvent({s("tdvms.ledgerChanged"),
              s("A ledger was written: a plan, an FDSN pull, a reset, an "
                "ingest, a run."),
              s("{ ledger: string }")});
  d.addEvent({s("tdvms.runChanged"),
              s("A run, a pull or the guide's transfers started or ended."),
              s("{ state: TdvmsRunState }")});
  d.addEvent({s("tdvms.coverageReady"), s("A coverage reading ended."),
              s("{ coverage: TdvmsCoverage }")});
  d.addEvent({s("tdvms.stationsChanged"),
              s("The station list or its dates were fetched again."), s("{}")});
  d.addEvent({s("tdvms.notice"),
              s("A run wants attention (the window shows it on the "
                "desktop)."),
              s("{ title: string; body: string; urgent: boolean }")});

  installExpert(d);
  installGuide(d);
}

void TdvmsService::installExpert(Dispatcher &d) {
  d.add({s("tdvms.campaigns"),
         s("The campaigns under a root folder (the remembered one when none "
           "is given)."),
         s("{ root?: string }"),
         s("{ root: string; campaigns: TdvmsCampaign[] }")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString r = p.string("root", root());
          if (!p.ok())
            return p.error();
          QJsonArray out;
          for (const Campaign &c : campaigns(r))
            out.append(campaignJson(c));
          return QJsonObject{{s("root"), r}, {s("campaigns"), out}};
        });
  d.add({s("tdvms.setRoot"),
         s("Remembers the folder the expert view lists campaigns under."),
         s("{ root: string }"), s("null")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString r = p.string("root");
          if (!p.ok())
            return p.error();
          setRoot(r);
          return {};
        });
  d.add({s("tdvms.newCampaign"),
         s("Makes a campaign under root, its archives under target when "
           "given."),
         s("{ root: string; name: string; target?: string }"),
         s("TdvmsCampaign")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString r = p.string("root"), n = p.string("name"),
                        target = p.string("target", QString());
          if (!p.ok())
            return p.error();
          Campaign c;
          Error e;
          if (!newCampaign(r, n, target, &c, &e))
            return e;
          return campaignJson(c);
        });
  d.add({s("tdvms.ledger"),
         s("The requests of a campaign's ledger, or of its FDSN ledger."),
         s("{ ledger: string; fdsn?: boolean }"),
         s("{ path: string; rows: TdvmsChunk[] }")},
        [](const QJsonObject &params) -> Result {
          Params p(params);
          const QString ledger = p.string("ledger");
          const bool fdsn = p.boolean("fdsn", false);
          if (!p.ok())
            return p.error();
          const QString path =
              fdsn ? fdsnStatePath(campaignForLedger(ledger)) : ledger;
          QJsonArray rows;
          for (const QJsonObject &r : chunks(path))
            rows.append(r);
          return QJsonObject{{s("path"), path}, {s("rows"), rows}};
        });
  d.add({s("tdvms.status"),
         s("Where a campaign stands, as lines of text (addresses masked); "
           "empty when it has no chunks yet."),
         s("{ ledger: string; address?: string; slots?: number }"),
         s("string[]")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString ledger = p.string("ledger");
          const QString address = p.string("address", baseAddress());
          const int count = p.integer("slots", kDefaultSlots);
          if (!p.ok())
            return p.error();
          return jsonStrings(status(ledger, address, count));
        });
  d.add({s("tdvms.resetChunks"), s("Puts requests back to pending."),
         s("{ ledger: string; ids: string[] }"), s("{ reset: number }")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString ledger = p.string("ledger");
          const QStringList ids = p.strings("ids");
          if (!p.ok())
            return p.error();
          Error e;
          const int n = resetChunks(ledger, ids, &e);
          if (!e.code.isEmpty())
            return e;
          return QJsonObject{{s("reset"), n}};
        });
  d.add({s("tdvms.ingest"),
         s("Files an archive obtained by other means against the request "
           "whose window it matches; tdvms.ingest.exists asks whether to "
           "overwrite."),
         s("{ ledger: string; file: string; overwrite?: boolean }"),
         s("{ message: string }")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString ledger = p.string("ledger"), file = p.string("file");
          const bool overwrite = p.boolean("overwrite", false);
          if (!p.ok())
            return p.error();
          Error e;
          const QString message = ingest(ledger, file, overwrite, &e);
          if (!e.code.isEmpty())
            return e;
          return QJsonObject{{s("message"), message}};
        });
  const auto planOf = [](Params &p) {
    TdvmsPlanRequest r;
    r.station = p.string("station");
    r.start = p.time("start").toUTC().date();
    r.end = p.time("end").toUTC().date();
    r.chunkDays = p.integer("chunkDays", kChunkDays);
    r.everyDays = p.integer("everyDays", 0);
    r.verify = p.boolean("verify", true);
    return r;
  };
  d.add({s("tdvms.planCheck"),
         s("Whether a station's windows can be planned, how many, and what "
           "earlier campaigns learnt of the station."),
         s("{ ledger: string; station: string; start: string; end: string; "
           "chunkDays?: number; everyDays?: number }"),
         s("TdvmsPlanCheck")},
        [planOf](const QJsonObject &params) -> Result {
          Params p(params);
          const QString ledger = p.string("ledger");
          const TdvmsPlanRequest r = planOf(p);
          if (!p.ok())
            return p.error();
          return planCheck(ledger, r).toJson();
        });
  d.add({s("tdvms.plan"),
         s("Writes a station's windows into a campaign as a job, checking "
           "first that the portal lists it (verify); tdvms.ledgerChanged "
           "when done."),
         s("{ ledger: string; station: string; start: string; end: string; "
           "chunkDays?: number; everyDays?: number; verify?: boolean }"),
         s("{ jobId: number }")},
        [this, planOf](const QJsonObject &params) -> Result {
          Params p(params);
          const QString ledger = p.string("ledger");
          const TdvmsPlanRequest r = planOf(p);
          if (!p.ok())
            return p.error();
          Error e;
          const quint64 id = plan(ledger, r, &e);
          if (!id)
            return e;
          return QJsonObject{{s("jobId"), double(id)}};
        });
  d.add({s("tdvms.stations"),
         s("The portal's stations, with when each was operating against the "
           "days from and to (both included) when given."),
         s("{ from?: string; to?: string }"), s("TdvmsStation[]")},
        [this](const QJsonObject &params) -> Result {
          const QDate from = dateFromJson(params.value(s("from")));
          const QDate to = dateFromJson(params.value(s("to")));
          QJsonArray out;
          for (const TdvmsStationInfo &i : stations(from, to))
            out.append(i.toJson());
          return out;
        });
  d.add({s("tdvms.run"),
         s("Starts a campaign's run (submit, read the mailbox, fetch) as a "
           "job. tdvms.noMailbox asks whether to submit without one."),
         s("{ ledger: string; address: string; slots?: number; interval?: "
           "number; once?: boolean; exitWhenDone?: boolean; dryRun?: "
           "boolean; allowNoMailbox?: boolean }"),
         s("{ jobId: number }")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString ledger = p.string("ledger");
          TdvmsRunRequest r;
          r.address = p.string("address");
          r.slotCount = p.integer("slots", kDefaultSlots);
          r.intervalSeconds = p.integer("interval", 60);
          r.once = p.boolean("once", false);
          r.exitWhenDone = p.boolean("exitWhenDone", false);
          r.dryRun = p.boolean("dryRun", false);
          const bool allow = p.boolean("allowNoMailbox", false);
          if (!p.ok())
            return p.error();
          Error e;
          const quint64 id = run(ledger, r, allow, &e);
          if (!id)
            return e;
          return QJsonObject{{s("jobId"), double(id)}};
        });
  d.add({s("tdvms.stopRun"), s("Ends the run after the current cycle."),
         s("{}"), s("{ stopped: boolean }")},
        [this](const QJsonObject &) -> Result {
          return QJsonObject{{s("stopped"), stopRun()}};
        });
  d.add({s("tdvms.runState"),
         s("Which runs go on: the expert run, an FDSN pull, the guide's "
           "transfers."),
         s("{}"), s("TdvmsRunState")},
        [this](const QJsonObject &) -> Result { return runState().toJson(); });
  d.add({s("tdvms.mailbox"),
         s("The mailbox and the run defaults; never the password."), s("{}"),
         s("TdvmsMailbox")},
        [this](const QJsonObject &) -> Result { return mailbox().toJson(); });
  d.add({s("tdvms.setMailbox"),
         s("Saves the mailbox and the run defaults; an empty or missing "
           "password keeps the one saved."),
         s("{ host: string; user: string; password?: string; slots: number; "
           "notify: string }"),
         s("TdvmsMailbox")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString host = p.string("host"), user = p.string("user"),
                        password = p.string("password", QString()),
                        notifyText = p.string("notify");
          const int count = p.integer("slots");
          if (!p.ok())
            return p.error();
          Error e;
          if (!setMailbox(host, user, password, count, notifyText, &e))
            return e;
          return mailbox().toJson();
        });
  d.add({s("tdvms.checkMailbox"),
         s("Logs in to the mailbox once, as a job; a missing password is the "
           "one saved."),
         s("{ host: string; user: string; password?: string }"),
         s("{ jobId: number }")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString host = p.string("host"), user = p.string("user"),
                        password = p.string("password", QString());
          if (!p.ok())
            return p.error();
          Error e;
          const quint64 id = checkMailbox(host, user, password, &e);
          if (!id)
            return e;
          return QJsonObject{{s("jobId"), double(id)}};
        });
  d.add({s("tdvms.refreshCatalogs"),
         s("Downloads the portal's station list and the M5+ events from "
           "USGS, as a job; tdvms.stationsChanged when done."),
         s("{}"), s("{ jobId: number }")},
        [this](const QJsonObject &) -> Result {
          Error e;
          return QJsonObject{{s("jobId"), double(refreshCatalogs(&e))}};
        });
  d.add({s("tdvms.stationDatesInfo"),
         s("For how many stations opening and closing dates are known, and "
           "how long asking for the rest, or all, takes."),
         s("{}"),
         s("{ total: number; known: number; missingMinutes: number; "
           "allMinutes: number }")},
        [](const QJsonObject &) -> Result {
          const DatesInfo i = stationDatesInfo();
          return QJsonObject{{s("total"), i.total},
                             {s("known"), i.known},
                             {s("missingMinutes"), i.missingMinutes},
                             {s("allMinutes"), i.allMinutes}};
        });
  d.add({s("tdvms.refreshStationDates"),
         s("Asks AFAD's station page for the dates of the stations without "
           "(or of all), as a job; tdvms.stationsChanged when it ends."),
         s("{ everything?: boolean }"), s("{ jobId: number }")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const bool everything = p.boolean("everything", false);
          if (!p.ok())
            return p.error();
          Error e;
          return QJsonObject{
              {s("jobId"), double(refreshStationDates(everything, &e))}};
        });
  d.add({s("tdvms.fdsnDefaults"),
         s("What FDSN days are asked with: the service, the channel pattern, "
           "the network and the tries per day."),
         s("{}"),
         s("{ service: string; channels: string; network: string; retries: "
           "number }")},
        [this](const QJsonObject &) -> Result {
          return QJsonObject{{s("service"), fdsnService_},
                             {s("channels"), fdsnChannels_},
                             {s("network"), s("KO")},
                             {s("retries"), FdsnOptions{}.retries}};
        });
  d.add({s("tdvms.setFdsnDefaults"),
         s("The service and channel pattern the guide asks FDSN days with."),
         s("{ service?: string; channels?: string }"), s("null")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString service = p.string("service", QString()),
                        channels = p.string("channels", QString());
          if (!p.ok())
            return p.error();
          setFdsnDefaults(service, channels);
          return {};
        });
  d.add({s("tdvms.fdsnCheck"),
         s("Why an FDSN pull cannot start, or an empty problem."),
         s("{ ledger: string; station: string; first: string; "
           "dayAfterLast: string }"),
         s("{ problem: string }")},
        [](const QJsonObject &params) -> Result {
          Params p(params);
          const QString ledger = p.string("ledger"),
                        station = p.string("station");
          if (!p.ok())
            return p.error();
          return QJsonObject{
              {s("problem"),
               fdsnProblem(ledger, station,
                           dateFromJson(params.value(s("first"))),
                           dateFromJson(params.value(s("dayAfterLast"))))}};
        });
  d.add({s("tdvms.fdsnFetch"),
         s("Adds whole days of a station to the campaign's FDSN ledger and "
           "fetches the pending ones as a job (planOnly: only adds them); "
           "the folder they go to becomes one of the study's."),
         s("{ ledger: string; station: string; network?: string; channels?: "
           "string; service?: string; first: string; dayAfterLast: string; "
           "retries?: number; planOnly?: boolean; retryFailed?: boolean }"),
         s("{ jobId: number; outDir: string }")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString ledger = p.string("ledger");
          TdvmsFdsnRequest r;
          r.station = p.string("station");
          r.network = p.string("network", QStringLiteral("KO"));
          r.channels = p.string("channels", fdsnChannels_);
          r.service = p.string("service", fdsnService_);
          r.retries = p.integer("retries", 5);
          r.planOnly = p.boolean("planOnly", false);
          r.retryFailed = p.boolean("retryFailed", false);
          const QString first = p.string("first"),
                        after = p.string("dayAfterLast");
          if (!p.ok())
            return p.error();
          r.first = dateFromJson(first);
          r.dayAfterLast = dateFromJson(after);
          QString out;
          Error e;
          const quint64 id = fdsnFetch(ledger, r, &out, &e);
          if (!id)
            return e;
          return QJsonObject{{s("jobId"), double(id)}, {s("outDir"), out}};
        });
  d.add({s("tdvms.stopFdsn"),
         s("Stops the FDSN pull; the days not fetched stay pending."), s("{}"),
         s("{ stopped: boolean }")},
        [this](const QJsonObject &) -> Result {
          return QJsonObject{{s("stopped"), stopFdsn()}};
        });
  d.add({s("tdvms.coverage"),
         s("Reads the headers of a campaign's archives as a job; "
           "tdvms.coverageReady when done."),
         s("{ ledger: string; ignoreCache?: boolean }"),
         s("{ jobId: number }")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString ledger = p.string("ledger");
          const bool ignore = p.boolean("ignoreCache", false);
          if (!p.ok())
            return p.error();
          Error e;
          const quint64 id = coverage(ledger, ignore, &e);
          if (!id)
            return e;
          return QJsonObject{{s("jobId"), double(id)}};
        });
  d.add({s("tdvms.registerFolder"),
         s("Makes a download folder one of the open study's waveform "
           "folders; added is false when the study knew it or none is "
           "open."),
         s("{ dir: string }"), s("{ added: boolean }")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString dir = p.string("dir");
          if (!p.ok())
            return p.error();
          return QJsonObject{{s("added"), registerFolder(dir)}};
        });
  d.add({s("tdvms.caseStatus"),
         s("What the active case's waveforms are: kind is none, running, "
           "noStation, ok, partial or missing."),
         s("{}"),
         s("{ kind: string; with: number; of: number; text: string }")},
        [this](const QJsonObject &) -> Result {
          int with = 0, of = 0;
          QString text;
          const QString kind = caseStatus(&with, &of, &text);
          return QJsonObject{{s("kind"), kind},
                             {s("with"), with},
                             {s("of"), of},
                             {s("text"), text}};
        });
}

void TdvmsService::installGuide(Dispatcher &d) {
  d.add({s("tdvms.guide"),
         s("What the case asked for needs, what the study has, and what "
           "the one button would do."),
         s("{}"), s("TdvmsGuide")},
        [this](const QJsonObject &) -> Result { return guide_.toJson(); });
  d.add({s("tdvms.wanted"), s("What was asked for last."), s("{}"),
         s("TdvmsWanted")},
        [this](const QJsonObject &) -> Result { return wanted_.toJson(); });
  d.add({s("tdvms.setWanted"),
         s("Takes what the Cases page asks for (the args of "
           "cases.waveformRequest): the guide shows it."),
         s("{ args: Record<string, unknown> }"), s("TdvmsGuide")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QJsonObject args = p.object("args");
          if (!p.ok())
            return p.error();
          setWanted(args);
          return guide_.toJson();
        });
  d.add({s("tdvms.followActive"),
         s("Asks for what the active case needs, unless the guide downloads "
           "or the case ticks no station."),
         s("{}"), s("{ followed: boolean }")},
        [this](const QJsonObject &) -> Result {
          return QJsonObject{{s("followed"), followActive()}};
        });
  d.add({s("tdvms.setStations"), s("The guide's stations, as they are to be."),
         s("{ stations: string[] }"), s("TdvmsGuide")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QStringList st = p.strings("stations");
          if (!p.ok())
            return p.error();
          setStations(st);
          return guide_.toJson();
        });
  d.add({s("tdvms.toggleWanted"),
         s("A station chosen on the map joins what is wanted, or leaves it."),
         s("{ code: string }"), s("{ added: boolean }")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString code = p.string("code");
          if (!p.ok())
            return p.error();
          return QJsonObject{{s("added"), toggleWanted(code)}};
        });
  d.add({s("tdvms.clearWanted"),
         s("Forgets the stations wanted, not the guide's case."), s("{}"),
         s("null")},
        [this](const QJsonObject &) -> Result {
          clearWanted();
          return {};
        });
  d.add({s("tdvms.setSource"), s("Where a station of the guide is asked for."),
         s("{ station: string; source: TdvmsSource }"), s("TdvmsGuide")},
        [this](const QJsonObject &params) -> Result {
          Params p(params);
          const QString station = p.string("station");
          const QString src = p.string("source");
          const auto source = sourceFromName(src);
          if (p.ok() && !source)
            p.invalid("source", tr("not portal, fdsn or none"));
          if (!p.ok())
            return p.error();
          setSource(station, *source);
          return guide_.toJson();
        });
  d.add({s("tdvms.dismiss"),
         s("Forgets the case; an unfinished download is offered again."),
         s("{}"), s("null")},
        [this](const QJsonObject &) -> Result {
          dismiss();
          return {};
        });
  d.add({s("tdvms.download"),
         s("Writes the requests for every station of the guide and starts "
           "the transfers as jobs; tdvms.blocked says why not."),
         s("{}"), s("{ portalRequests: number; fdsnDays: number }")},
        [this](const QJsonObject &) -> Result {
          TdvmsPlanned planned;
          Error e;
          if (!downloadGuide(&planned, &e))
            return e;
          return QJsonObject{{s("portalRequests"), planned.portalRequests},
                             {s("fdsnDays"), planned.fdsnDays}};
        });
  d.add({s("tdvms.stop"),
         s("Stops the guide's transfers; what was not fetched stays asked "
           "for."),
         s("{}"), s("null")},
        [this](const QJsonObject &) -> Result {
          stopGuide();
          return {};
        });
  d.add({s("tdvms.retry"),
         s("Puts the failed requests of the guide's stations back in line "
           "and starts the transfers again."),
         s("{}"), s("null")},
        [this](const QJsonObject &) -> Result {
          retryGuide();
          return {};
        });
}

} // namespace skg::api
