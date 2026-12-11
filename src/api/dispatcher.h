// The API as one table of named methods and events, each with a JSON shape,
// so that any front end can reach the whole of it through one call:
//
//   dispatcher.call("study.open", {{"dir", "/data/kahramanmaras"}}, done);
//
// The Qt window calls the services' C++ methods directly (api/backend.h);
// the dispatcher is how anything else does: the headless host skg-core
// (src/server, JSON-RPC over stdin and stdout, see api/rpc.h), and the
// tests, which go through it so that no method exists in C++ only.
//
// Every method, event and type is declared with its shape in TypeScript
// notation. That is the contract: typescript() writes it out as a
// declaration file a TypeScript client compiles against (skg-core
// --typescript), and shapeProblems() lets a test check that a JSON value
// has the fields its type declares, so the declarations cannot drift from
// what the code sends.
#pragma once

#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>

#include <functional>

#include "api/json.h"

namespace skg::api {

struct MethodInfo {
  QString name;    // "area.verb", e.g. "cases.add"
  QString summary; // one sentence, for the generated declarations
  // TypeScript: the params object and the result, e.g.
  // "{ dir: string; breakLock?: boolean }" and "StudyState". Use "{}" for
  // no params and "null" for no result.
  QString params = QStringLiteral("{}");
  QString result = QStringLiteral("null");
};

struct EventInfo {
  QString name; // "area.what", e.g. "job.changed"
  QString summary;
  QString payload; // TypeScript, as MethodInfo::result
};

struct TypeInfo {
  QString name;       // "Case"
  QString definition; // "{ id: string; name: string; … }" or a union
  QString summary;
};

// A part of the API: the methods and events whose names start with `name.`
// ("cases.add"; events may use the singular, "job.changed" for "jobs"),
// and the types whose names start with its title-cased name ("Cases…",
// "Case"). Only for the reference (markdown()).
struct AreaInfo {
  QString name;    // "cases"
  QString title;   // "Cases and study inputs"
  QString summary; // a sentence or two
};

class Dispatcher : public QObject {
  Q_OBJECT
public:
  using Done = std::function<void(const Result &)>;
  using Sync = std::function<Result(const QJsonObject &params)>;
  using Async = std::function<void(const QJsonObject &params, Done done)>;

  explicit Dispatcher(QObject *parent = nullptr);

  // A method that answers at once.
  void add(const MethodInfo &info, Sync handler);
  // A method that answers later (once, through `done`). Most long work is
  // better a job: answer at once with the job's id and let the job's
  // events tell the rest (see JobsService).
  void addAsync(const MethodInfo &info, Async handler);
  void addEvent(const EventInfo &info);
  void addType(const TypeInfo &info);
  void addArea(const AreaInfo &info);

  bool hasMethod(const QString &name) const;
  QList<MethodInfo> methods() const;
  QList<EventInfo> events() const;
  QList<TypeInfo> types() const;
  QList<AreaInfo> areas() const;
  // The area a method or event belongs to, or empty.
  QString areaOf(const QString &name) const;

  // Calls `method`; `done` gets the answer, possibly before call() returns.
  // An unknown method answers rpc.unknownMethod.
  void call(const QString &method, const QJsonObject &params, Done done);
  // For tests and the window: calls and, for an async method, waits (with
  // an event loop) up to `timeoutMs` for the answer.
  Result callAndWait(const QString &method, const QJsonObject &params = {},
                     int timeoutMs = 30000);

  // For the services: sends an event. One not declared with addEvent() is
  // still sent, with a warning, and counted (a test checks for none).
  void emitEvent(const QString &name, const QJsonObject &payload = {});
  int undeclaredEvents() const { return undeclared_; }

  // The whole contract as JSON (the method rpc.describe) and as a
  // TypeScript declaration file.
  QJsonObject describe() const;
  QString typescript() const;
  // The same as a reference for people, in Markdown: the areas in their
  // order, each with its methods, events and types (docs/api-reference.md).
  QString markdown() const;

  // The problems of `value` as `type` (a declared type's name, or any
  // declaration: "Case[]", "{ id: number }"): fields the declaration
  // requires that are missing, fields it does not declare, a list or an
  // object where the other is declared. Nested declared types, lists of
  // them and "X | null" are checked all the way down; other unions,
  // Record<…> and the primitive types are not looked into.
  QStringList shapeProblems(const QString &type, const QJsonValue &value) const;

signals:
  void eventEmitted(const QString &name, const QJsonObject &payload);

private:
  QString definitionOf(const QString &type) const;
  void checkValue(const QString &typeText, const QJsonValue &value,
                  const QString &path, int depth, QStringList *problems) const;
  struct Method {
    MethodInfo info;
    Async handler;
  };
  QHash<QString, Method> methods_;
  QStringList order_; // methods in the order added
  QList<EventInfo> events_;
  QList<TypeInfo> types_;
  QList<AreaInfo> areas_;
  int undeclared_ = 0;
};

// The fields of a TypeScript object type ("{ a: string; b?: number }"),
// with whether each is optional and its type; empty for anything else.
struct FieldInfo {
  QString name;
  bool optional = false;
  QString type;
};
QList<FieldInfo> objectFields(const QString &definition);

} // namespace skg::api
