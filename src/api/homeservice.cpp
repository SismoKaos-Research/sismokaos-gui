#include "api/homeservice.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QJsonArray>
#include <QSettings>

#include "api/backend.h"
#include "api/casesservice.h"
#include "api/dispatcher.h"
#include "api/runsservice.h"
#include "core/appsettings.h"
#include "jobs/jobmodel.h"
#include "study/runs.h"
#include "study/store.h"

namespace skg::api {

namespace {

QString s(const char *text) { return QString::fromLatin1(text); }

// The texts Home showed before they came from here: under the page's
// context, so they keep their translations.
QString homeText(const char *text, int n = -1) {
  return QCoreApplication::translate("skg::HomePage", text, nullptr, n);
}

QJsonObject toolJson(const HomeSummary::Tool &t) {
  return {{s("total"), t.total},     {s("done"), t.done},
          {s("missing"), t.missing}, {s("stale"), t.stale},
          {s("failed"), t.failed},   {s("blocked"), t.blocked}};
}

} // namespace

HomeService::HomeService(Backend &backend) : Service(backend) {
  announce_.setSingleShot(true);
  announce_.setInterval(0);
  connect(&announce_, &QTimer::timeout, this, [this] {
    emit changed();
    emitEvent(s("home.changed"));
  });
  // The cells are read again by the Runs service when the study changes, a
  // run ends or it is refreshed; a job that ends may have saved the
  // waveform index (a scan).
  connect(&backend.runs(), &RunsService::changed, this,
          &HomeService::markChanged);
  connect(backend.jobModel(), &JobModel::jobFinished, this,
          &HomeService::markChanged);
}

void HomeService::install(Dispatcher &d) {
  d.addType({s("HomeNext"),
             s("\"openStudy\" | \"addCases\" | \"getData\" | \"run\" | "
               "\"compare\""),
             s("The first thing missing: a study, cases, the waveforms of a "
               "case's stations, runs; else the comparison.")});
  d.addType({s("HomeToolCounts"),
             s("{ total: number; done: number; missing: number; stale: "
               "number; failed: number; blocked: number }"),
             s("The cells of the recipes of one tool.")});
  d.addType(
      {s("HomeSummary"),
       s("{ open: boolean; name: string; dir: string; catalog: string; "
         "cases: number; earthquakes: number; references: number; "
         "stationRows: number; rowsWithData: number; caseMissingData: string; "
         "caseMissingDataName: string; stationsMissingData: string[]; "
         "recipes: number; cellsTotal: number; cellsDone: number; "
         "cellsMissing: number; cellsStale: number; cellsFailed: number; "
         "cellsBlocked: number; tools: Record<string, HomeToolCounts>; "
         "next: HomeNext; nextText: string; dataRequest: Record<string, "
         "unknown> | null; showFirstSteps: boolean }"),
       s("Where the open study stands: its cases (earthquakes and "
         "reference dates), the ticked stations (rows) and those with "
         "waveforms in their case's span, the first case lacking some, and "
         "the cells of the recipes in all and by tool; the next step, and "
         "for getData what the Data page needs (its navigation arguments). "
         "showFirstSteps: no study is open and the first steps were not "
         "dismissed.")});

  d.addEvent({s("home.changed"),
              s("Something the summary counts may have changed: "
                "home.summary has news."),
              s("{}")});

  d.add({s("home.summary"),
         s("Where the open study stands, and the next step."), s("{}"),
         s("HomeSummary")},
        [this](const QJsonObject &) { return Result(toJson(summary())); });
  d.add({s("home.dismissFirstSteps"),
         s("Hides a new user's first steps for good."), s("{}"), s("null")},
        [this](const QJsonObject &) {
          dismissFirstSteps();
          return Result();
        });
}

void HomeService::markChanged() {
  dirty_ = true;
  announce_.start();
}

const HomeSummary &HomeService::summary() {
  if (dirty_) {
    summary_ = count();
    dirty_ = false;
  }
  return summary_;
}

HomeSummary HomeService::count() const {
  HomeSummary out;
  const study::StudyStore *store = backend().store();
  if (!store->isOpen())
    return out;
  const study::Study &st = store->study();
  const RunsService &runs = backend().runs();
  out.open = true;
  out.name = st.name;
  out.dir = st.dir;
  out.catalog =
      st.catalog.isEmpty() ? QString() : QFileInfo(st.catalog).fileName();
  out.cases = int(st.cases.size());
  out.recipes = int(st.recipes.size());
  for (const study::Case &c : st.cases) {
    ++(c.reference ? out.references : out.earthquakes);
    QStringList missing, codes;
    for (const study::StationRef &station : c.stations) {
      ++out.stationRows;
      codes << station.code;
      if (CasesService::hasWaveformsIn(st, station, c.spanStart(), c.time))
        ++out.rowsWithData;
      else
        missing << station.code;
    }
    if (!missing.isEmpty() && out.caseMissingData.isEmpty()) {
      out.caseMissingData = c.id;
      out.caseMissingDataName = c.name;
      out.stationsMissingData = missing;
    }
    for (const study::Recipe &r : st.recipes) {
      const QStringList rows = study::perStation(r.tool) && !codes.isEmpty()
                                   ? codes
                                   : QStringList{QString()};
      HomeSummary::Tool &t = out.tools[r.tool];
      for (const QString &station : rows) {
        const std::optional<RunsCellInfo> info =
            runs.cellInfo(RunsCellRef{c.id, station, r.id});
        switch (info ? info->cell.state : study::CellState::NotApplicable) {
        case study::CellState::NotApplicable:
          continue;
        case study::CellState::Done:
          ++t.done;
          ++out.cellsDone;
          break;
        case study::CellState::Missing:
          ++t.missing;
          ++out.cellsMissing;
          break;
        case study::CellState::Stale:
          ++t.stale;
          ++out.cellsStale;
          break;
        case study::CellState::Failed:
          ++t.failed;
          ++out.cellsFailed;
          break;
        case study::CellState::Blocked:
          ++t.blocked;
          ++out.cellsBlocked;
          break;
        }
        ++t.total;
        ++out.cellsTotal;
      }
    }
  }
  return out;
}

HomeNext HomeService::nextStep(const HomeSummary &s) {
  if (!s.open)
    return HomeNext::OpenStudy;
  if (s.cases == 0)
    return HomeNext::AddCases;
  if (!s.caseMissingData.isEmpty())
    return HomeNext::GetData;
  if (s.recipes == 0 || s.cellsMissing + s.cellsStale + s.cellsFailed > 0)
    return HomeNext::Run;
  return HomeNext::Compare;
}

QString HomeService::nextName(HomeNext n) {
  switch (n) {
  case HomeNext::OpenStudy:
    break;
  case HomeNext::AddCases:
    return s("addCases");
  case HomeNext::GetData:
    return s("getData");
  case HomeNext::Run:
    return s("run");
  case HomeNext::Compare:
    return s("compare");
  }
  return s("openStudy");
}

QString HomeService::nextText(const HomeSummary &s) {
  switch (nextStep(s)) {
  case HomeNext::OpenStudy:
    return homeText("No study is open. Start one in an empty folder, or open "
                    "one you have.");
  case HomeNext::AddCases:
    return homeText("The study has no cases yet: add the earthquakes to "
                    "compare, and a reference date if you want one.");
  case HomeNext::GetData:
    return homeText("%1: %n ticked station(s) have no waveforms in the span "
                    "(%2).",
                    int(s.stationsMissingData.size()))
        .arg(s.caseMissingDataName.isEmpty() ? s.caseMissingData
                                             : s.caseMissingDataName,
             s.stationsMissingData.join(QStringLiteral(", ")));
  case HomeNext::Run:
    if (s.recipes == 0)
      return homeText("The study has no recipe yet: create one on Runs and "
                      "run it on every case.");
    return homeText("%n cell(s) are missing, stale or failed: run them on "
                    "Runs.",
                    s.cellsMissing + s.cellsStale + s.cellsFailed);
  case HomeNext::Compare:
    return homeText("Every recipe has been run on every case: compare the "
                    "results side by side.");
  }
  return {};
}

QJsonObject HomeService::dataRequest(const HomeSummary &sum) const {
  const study::StudyStore *store = backend().store();
  if (nextStep(sum) != HomeNext::GetData || !store->isOpen())
    return {};
  const study::Case *c = store->study().findCase(sum.caseMissingData);
  if (!c)
    return {};
  // What the Cases page's "Get waveforms" sends for one case (see
  // DEVELOPING), for the stations that have nothing in the span.
  const QString start = c->spanStart().toUTC().toString(Qt::ISODate);
  const QString end = c->time.toUTC().toString(Qt::ISODate);
  const QJsonArray stations = jsonStrings(sum.stationsMissingData);
  return {{s("stations"), stations},
          {s("start"), start},
          {s("end"), end},
          {s("case"), c->name},
          {s("cases"), QJsonArray{c->name}},
          {s("requests"), QJsonArray{QJsonObject{{s("case"), c->name},
                                                 {s("stations"), stations},
                                                 {s("start"), start},
                                                 {s("end"), end}}}},
          {s("lat"), c->lat},
          {s("lon"), c->lon},
          {s("zone_km"),
           c->zone.kind == study::Zone::Kind::Circle ? c->zone.radiusKm : 0.0}};
}

bool HomeService::firstStepsDismissed() const {
  return backend()
      .qsettings()
      ->value(QLatin1String(appsettings::kFirstRunDismissedKey))
      .toBool();
}

void HomeService::dismissFirstSteps() {
  backend().qsettings()->setValue(
      QLatin1String(appsettings::kFirstRunDismissedKey), true);
  markChanged();
}

QJsonObject HomeService::toJson(const HomeSummary &sum) const {
  QJsonObject tools;
  for (auto it = sum.tools.cbegin(); it != sum.tools.cend(); ++it)
    tools.insert(it.key(), toolJson(it.value()));
  const QJsonObject request = dataRequest(sum);
  return {{s("open"), sum.open},
          {s("name"), sum.name},
          {s("dir"), sum.dir},
          {s("catalog"), sum.catalog},
          {s("cases"), sum.cases},
          {s("earthquakes"), sum.earthquakes},
          {s("references"), sum.references},
          {s("stationRows"), sum.stationRows},
          {s("rowsWithData"), sum.rowsWithData},
          {s("caseMissingData"), sum.caseMissingData},
          {s("caseMissingDataName"), sum.caseMissingDataName},
          {s("stationsMissingData"), jsonStrings(sum.stationsMissingData)},
          {s("recipes"), sum.recipes},
          {s("cellsTotal"), sum.cellsTotal},
          {s("cellsDone"), sum.cellsDone},
          {s("cellsMissing"), sum.cellsMissing},
          {s("cellsStale"), sum.cellsStale},
          {s("cellsFailed"), sum.cellsFailed},
          {s("cellsBlocked"), sum.cellsBlocked},
          {s("tools"), tools},
          {s("next"), nextName(nextStep(sum))},
          {s("nextText"), nextText(sum)},
          {s("dataRequest"),
           request.isEmpty() ? QJsonValue(QJsonValue::Null) : request},
          {s("showFirstSteps"), !sum.open && !firstStepsDismissed()}};
}

} // namespace skg::api
