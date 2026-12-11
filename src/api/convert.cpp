#include "api/convert.h"

#include "api/dispatcher.h"
#include "jobs/job.h"

namespace skg::api {

namespace {
QString s(const char *text) { return QString::fromLatin1(text); }
} // namespace

void declareTypes(Dispatcher &d) {
  d.addType({s("StationRef"),
             s("{ code: string; lat: number; lon: number; distanceKm: "
               "number; azimuthDeg: number; dataDir: string }"),
             s("A station of a case: where it is, and how far and in which "
               "direction from the epicentre. dataDir empty: its files are "
               "found through the waveform index.")});
  d.addType({s("ZoneKind"), s("\"circle\" | \"fault\""), {}});
  d.addType({s("Zone"),
             s("{ kind: ZoneKind; radiusKm: number; faultGeoJson: string; "
               "strands: string[]; bufferKm: number }"),
             s("The area of a case whose earthquakes the catalogue tools "
               "read: a circle round the epicentre, or a band along fault "
               "traces.")});
  d.addType({s("Case"),
             s("{ id: string; name: string; reference: boolean; time: "
               "string | null; lat: number; lon: number; depthKm: number | "
               "null; magnitude: number | null; place: string; spanDays: "
               "number; spanStart: string | null; zone: Zone; stations: "
               "StationRef[] }"),
             s("An earthquake (or, reference: true, a date with none) the "
               "study analyses over the spanDays before it.")});
  d.addType({s("Recipe"),
             s("{ id: string; name: string; tool: string; revision: number; "
               "fitted: string[]; settings: Record<string, unknown> }"),
             s("A tool's settings, run the same way on every case.")});
  d.addType({s("WaveRoot"),
             s("{ id: string; path: string; absolutePath?: string }"),
             s("A folder of waveforms; path as stored (relative to the study "
               "folder or absolute).")});
  d.addType({s("ExtraStation"),
             s("{ code: string; network: string; lat: number; lon: number; "
               "source: string }"),
             {}});
  d.addType({s("MissingInputKind"),
             s("\"catalog\" | \"stationList\" | \"waveformRoot\" | "
               "\"stationData\" | \"faultFile\""),
             {}});
  d.addType({s("MissingInput"), s("{ kind: MissingInputKind; path: string }"),
             s("An input the study names that is not on disk.")});
  d.addType({s("Study"),
             s("{ dir: string; name: string; catalog: string; catalogPath: "
               "string; catalogUtcOffsetHours: number; stationList: string; "
               "stationListPath: string; waveRoots: WaveRoot[]; "
               "extraStations: ExtraStation[]; cases: Case[]; recipes: "
               "Recipe[] }"),
             s("The open study as study.toml has it, with its paths also "
               "resolved (catalogPath, stationListPath, "
               "WaveRoot.absolutePath).")});
  d.addType({s("LockHolder"),
             s("{ refused: boolean; pid: number; host: string; app: string; "
               "otherHost: boolean }"),
             s("Who holds a study's lock; otherHost: from another computer, "
               "so it may be broken on request.")});
  d.addType({s("RunRecord"),
             s("{ tool: string; recipe: string; caseId: string; station: "
               "string; revision: number; caseSignature: string; catalogSha: "
               "string; upstream: string; waveStamp: string; waveFiles: "
               "string[]; waveEstimated: boolean; appVersion: string; "
               "started: string | null; finished: string | null; ok: "
               "boolean; error: string; errorReason: string; warnings: "
               "string[]; calibrationKey: string; calibrationReused: "
               "boolean; channelsUsed: string[]; channelsDropped: string[]; "
               "settings: Record<string, unknown>; inputs: Record<string, "
               "unknown>; fitted: Record<string, unknown>; outputs: "
               "Record<string, unknown> }"),
             s("A run's run.json: what it ran on and made.")});
  d.addType({s("CellState"),
             s("\"done\" | \"missing\" | \"stale\" | \"failed\" | \"blocked\" "
               "| \"notApplicable\""),
             {}});
  d.addType({s("Fix"), s("\"none\" | \"cases\" | \"recipe\" | \"runFirst\""),
             s("Where a blocked or failed cell is put right.")});
  d.addType({s("Cell"),
             s("{ state: CellState; why: string; fix: Fix; dir: string; "
               "record?: RunRecord; note: string; log: string; warnings: "
               "string[] }"),
             s("One recipe on one case (and station): its state and why.")});
  d.addType({s("JobState"),
             s("\"queued\" | \"running\" | \"done\" | \"failed\" | "
               "\"cancelled\""),
             {}});
  d.addType({s("Progress"),
             s("{ fraction: number | null; text: string; stage: string }"),
             s("fraction in [0, 1], null while unknown.")});
  d.addType({s("Job"),
             s("{ id: number; name: string; tool: string; description: "
               "string; state: JobState; exitCode: number; startedAt: string "
               "| null; elapsedMs: number; progress: Progress; logLines: "
               "number }"),
             s("A unit of work of this session: a tool run, a fetch, a "
               "scan.")});
}

QJsonObject toJson(const study::StationRef &st) {
  return {{s("code"), st.code},
          {s("lat"), st.lat},
          {s("lon"), st.lon},
          {s("distanceKm"), st.distanceKm},
          {s("azimuthDeg"), st.azimuthDeg},
          {s("dataDir"), st.dataDir}};
}

QJsonObject toJson(const study::Zone &z) {
  return {{s("kind"), name(z.kind)},
          {s("radiusKm"), z.radiusKm},
          {s("faultGeoJson"), z.faultGeoJson},
          {s("strands"), jsonStrings(z.strands)},
          {s("bufferKm"), z.bufferKm}};
}

QJsonObject toJson(const study::Case &c) {
  QJsonArray stations;
  for (const study::StationRef &st : c.stations)
    stations.append(toJson(st));
  return {{s("id"), c.id},
          {s("name"), c.name},
          {s("reference"), c.reference},
          {s("time"), jsonTime(c.time)},
          {s("lat"), c.lat},
          {s("lon"), c.lon},
          {s("depthKm"), jsonNumber(c.depthKm)},
          {s("magnitude"), jsonNumber(c.magnitude)},
          {s("place"), c.place},
          {s("spanDays"), c.spanDays},
          {s("spanStart"),
           jsonTime(c.time.isValid() ? c.spanStart() : QDateTime())},
          {s("zone"), toJson(c.zone)},
          {s("stations"), stations}};
}

QJsonObject toJson(const study::Recipe &r) {
  return {{s("id"), r.id},
          {s("name"), r.name},
          {s("tool"), r.tool},
          {s("revision"), r.revision},
          {s("fitted"), jsonStrings(r.fitted)},
          {s("settings"), jsonMap(r.settings)}};
}

QJsonObject toJson(const study::WaveRoot &r) {
  return {{s("id"), r.id}, {s("path"), r.path}};
}

QJsonObject toJson(const study::ExtraStation &e) {
  return {{s("code"), e.code},
          {s("network"), e.network},
          {s("lat"), e.lat},
          {s("lon"), e.lon},
          {s("source"), e.source}};
}

QJsonObject toJson(const study::MissingInput &m) {
  return {{s("kind"), name(m.kind)}, {s("path"), m.path}};
}

QJsonObject toJson(const study::Study &st) {
  QJsonArray roots, extras, cases, recipes;
  for (const study::WaveRoot &r : st.waveRoots) {
    QJsonObject o = toJson(r);
    o.insert(s("absolutePath"), st.waveRootPath(r.id));
    roots.append(o);
  }
  for (const study::ExtraStation &e : st.extraStations)
    extras.append(toJson(e));
  for (const study::Case &c : st.cases)
    cases.append(toJson(c));
  for (const study::Recipe &r : st.recipes)
    recipes.append(toJson(r));
  return {{s("dir"), st.dir},
          {s("name"), st.name},
          {s("catalog"), st.catalog},
          {s("catalogPath"),
           st.catalog.isEmpty() ? QString() : st.resolved(st.catalog)},
          {s("catalogUtcOffsetHours"), st.catalogUtcOffsetHours},
          {s("stationList"), st.stationList},
          {s("stationListPath"), st.stationListPath()},
          {s("waveRoots"), roots},
          {s("extraStations"), extras},
          {s("cases"), cases},
          {s("recipes"), recipes}};
}

QJsonObject toJson(const study::StudyStore::LockHolder &h) {
  return {{s("refused"), h.refused},
          {s("pid"), double(h.pid)},
          {s("host"), h.host},
          {s("app"), h.app},
          {s("otherHost"), h.otherHost}};
}

QJsonObject toJson(const study::RunRecord &r) {
  return {{s("tool"), r.tool},
          {s("recipe"), r.recipe},
          {s("caseId"), r.caseId},
          {s("station"), r.station},
          {s("revision"), r.revision},
          {s("caseSignature"), r.caseSignature},
          {s("catalogSha"), r.catalogSha},
          {s("upstream"), r.upstream},
          {s("waveStamp"), r.waveStamp},
          {s("waveFiles"), jsonStrings(r.waveFiles)},
          {s("waveEstimated"), r.waveEstimated},
          {s("appVersion"), r.appVersion},
          {s("started"), jsonTime(r.started)},
          {s("finished"), jsonTime(r.finished)},
          {s("ok"), r.ok},
          {s("error"), r.error},
          {s("errorReason"), r.errorReason},
          {s("warnings"), jsonStrings(r.warnings)},
          {s("calibrationKey"), r.calibrationKey},
          {s("calibrationReused"), r.calibrationReused},
          {s("channelsUsed"), jsonStrings(r.channelsUsed)},
          {s("channelsDropped"), jsonStrings(r.channelsDropped)},
          {s("settings"), jsonMap(r.settings)},
          {s("inputs"), jsonMap(r.inputs)},
          {s("fitted"), jsonMap(r.fitted)},
          {s("outputs"), jsonMap(r.outputs)}};
}

QJsonObject toJson(const study::Cell &c) {
  QJsonObject o{{s("state"), name(c.state)},
                {s("why"), c.why},
                {s("fix"), name(c.fix)},
                {s("dir"), c.dir},
                {s("note"), c.note},
                {s("log"), c.log},
                {s("warnings"), jsonStrings(c.warnings)}};
  if (c.record)
    o.insert(s("record"), toJson(*c.record));
  return o;
}

QJsonObject toJson(const Job &j) {
  const ProgressState &p = j.progress();
  return {
      {s("id"), double(j.id())},
      {s("name"), j.name()},
      {s("tool"), j.tool()},
      {s("description"), j.description()},
      {s("state"), jobStateName(int(j.state()))},
      {s("exitCode"), j.exitCode()},
      {s("startedAt"), jsonTime(j.startedAt())},
      {s("elapsedMs"), double(j.elapsedMs())},
      {s("progress"),
       QJsonObject{{s("fraction"), p.fraction < 0 ? QJsonValue(QJsonValue::Null)
                                                  : QJsonValue(p.fraction)},
                   {s("text"), p.text},
                   {s("stage"), p.stage}}},
      {s("logLines"), int(j.log().size())}};
}

namespace {

// Reads `o` into `out` with Params, keeping absent fields as they are.
template <typename F> bool readInto(const QJsonObject &o, Error *error, F f) {
  Params p(o);
  f(p);
  if (!p.ok() && error)
    *error = p.error();
  return p.ok();
}

} // namespace

bool fromJson(const QJsonObject &o, study::StationRef *out, Error *error) {
  return readInto(o, error, [&](Params &p) {
    out->code = p.string("code", out->code);
    out->lat = p.number("lat", out->lat);
    out->lon = p.number("lon", out->lon);
    out->distanceKm = p.number("distanceKm", out->distanceKm);
    out->azimuthDeg = p.number("azimuthDeg", out->azimuthDeg);
    out->dataDir = p.string("dataDir", out->dataDir);
  });
}

bool fromJson(const QJsonObject &o, study::Zone *out, Error *error) {
  return readInto(o, error, [&](Params &p) {
    if (p.has("kind")) {
      const QString k = p.string("kind");
      if (k == name(study::Zone::Kind::Circle))
        out->kind = study::Zone::Kind::Circle;
      else if (k == name(study::Zone::Kind::Fault))
        out->kind = study::Zone::Kind::Fault;
      else
        p.invalid("kind", s("expected \"circle\" or \"fault\""));
    }
    out->radiusKm = p.number("radiusKm", out->radiusKm);
    out->faultGeoJson = p.string("faultGeoJson", out->faultGeoJson);
    out->strands = p.strings("strands", out->strands);
    out->bufferKm = p.number("bufferKm", out->bufferKm);
  });
}

bool fromJson(const QJsonObject &o, study::Case *out, Error *error) {
  Error inner;
  const bool ok = readInto(o, error, [&](Params &p) {
    out->id = p.string("id", out->id);
    out->name = p.string("name", out->name);
    out->reference = p.boolean("reference", out->reference);
    out->time = p.time("time", out->time);
    out->lat = p.number("lat", out->lat);
    out->lon = p.number("lon", out->lon);
    // null is a value here (unknown), not "keep".
    if (o.contains(s("depthKm")))
      out->depthKm = numberFromJson(o.value(s("depthKm")));
    if (o.contains(s("magnitude")))
      out->magnitude = numberFromJson(o.value(s("magnitude")));
    out->place = p.string("place", out->place);
    out->spanDays = p.integer("spanDays", out->spanDays);
    if (p.has("zone") && !fromJson(p.object("zone"), &out->zone, &inner))
      p.invalid("zone", inner.message);
    if (p.has("stations")) {
      QList<study::StationRef> stations;
      for (const QJsonValue &v : p.array("stations")) {
        study::StationRef st;
        if (!fromJson(v.toObject(), &st, &inner))
          p.invalid("stations", inner.message);
        stations << st;
      }
      out->stations = stations;
    }
  });
  return ok;
}

bool fromJson(const QJsonObject &o, study::Recipe *out, Error *error) {
  return readInto(o, error, [&](Params &p) {
    out->id = p.string("id", out->id);
    out->name = p.string("name", out->name);
    out->tool = p.string("tool", out->tool);
    out->revision = p.integer("revision", out->revision);
    out->fitted = p.strings("fitted", out->fitted);
    if (p.has("settings"))
      out->settings = mapFromJson(p.object("settings"));
  });
}

QString name(study::CellState st) {
  using S = study::CellState;
  switch (st) {
  case S::Done:
    return s("done");
  case S::Missing:
    return s("missing");
  case S::Stale:
    return s("stale");
  case S::Failed:
    return s("failed");
  case S::Blocked:
    return s("blocked");
  case S::NotApplicable:
    return s("notApplicable");
  }
  return {};
}

QString name(study::Fix f) {
  using F = study::Fix;
  switch (f) {
  case F::None:
    return s("none");
  case F::Cases:
    return s("cases");
  case F::Recipe:
    return s("recipe");
  case F::RunFirst:
    return s("runFirst");
  }
  return {};
}

QString name(study::MissingInput::Kind k) {
  using K = study::MissingInput::Kind;
  switch (k) {
  case K::Catalog:
    return s("catalog");
  case K::StationList:
    return s("stationList");
  case K::WaveformRoot:
    return s("waveformRoot");
  case K::StationData:
    return s("stationData");
  case K::FaultFile:
    return s("faultFile");
  }
  return {};
}

QString name(study::Zone::Kind k) {
  return k == study::Zone::Kind::Fault ? s("fault") : s("circle");
}

QString jobStateName(int state) {
  switch (Job::State(state)) {
  case Job::State::Queued:
    return s("queued");
  case Job::State::Running:
    return s("running");
  case Job::State::Done:
    return s("done");
  case Job::State::Failed:
    return s("failed");
  case Job::State::Cancelled:
    return s("cancelled");
  }
  return {};
}

} // namespace skg::api
