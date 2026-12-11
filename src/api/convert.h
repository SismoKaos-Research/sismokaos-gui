// The library types the API carries as they are, with their JSON form: a
// study and its parts, a run's record and cell, a job. The library structs
// are the API's types; no copies of them are kept here. Each toJson() has a
// TypeScript declaration of the same shape, added by declareTypes(); the
// tests check the two against each other (Dispatcher::shapeProblems).
//
// A service with types of its own (a catalogue's events, a comparison's
// series) declares and converts them in its own files the same way.
#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

#include "api/json.h"
#include "study/runs.h"
#include "study/store.h"
#include "study/study.h"

namespace skg {
class Job;
} // namespace skg

namespace skg::api {

class Dispatcher;

// Adds the types below to the dispatcher (Backend does, once).
void declareTypes(Dispatcher &d);

QJsonObject toJson(const study::StationRef &s);
QJsonObject toJson(const study::Zone &z);
QJsonObject toJson(const study::Case &c);
QJsonObject toJson(const study::Recipe &r);
QJsonObject toJson(const study::WaveRoot &r);
QJsonObject toJson(const study::ExtraStation &s);
QJsonObject toJson(const study::MissingInput &m);
QJsonObject toJson(const study::Study &s);
QJsonObject toJson(const study::StudyStore::LockHolder &h);
QJsonObject toJson(const study::RunRecord &r);
QJsonObject toJson(const study::Cell &c);
QJsonObject toJson(const Job &j);

// From JSON, for what clients send back. Each fills `out` from the fields
// present (absent ones keep what `out` held, so an edit can send only what
// changes) and returns false with `error` set on a field of the wrong kind.
bool fromJson(const QJsonObject &o, study::StationRef *out, Error *error);
bool fromJson(const QJsonObject &o, study::Zone *out, Error *error);
bool fromJson(const QJsonObject &o, study::Case *out, Error *error);
bool fromJson(const QJsonObject &o, study::Recipe *out, Error *error);

// Enum values as the API names them.
QString name(study::CellState s); // "done", "missing", "stale", …
QString name(study::Fix f);       // "none", "cases", "recipe", "runFirst"
QString name(study::MissingInput::Kind k); // "catalog", "stationList", …
QString name(study::Zone::Kind k);         // "circle", "fault"
QString jobStateName(int state);           // Job::State: "queued", "running", …

} // namespace skg::api
