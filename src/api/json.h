// The API's plain values: what a method answers (a Result: a value or an
// Error), how a method reads its parameters (Params), and how the Qt values
// the libraries use become JSON and back.
//
// Conventions (docs/API.md has them all):
//   - times are ISO 8601 in UTC with milliseconds, "2023-02-06T01:17:34.000Z";
//     an invalid time is null
//   - a number that is not a number (NaN, an unknown depth) is null
//   - keys are camelCase; enum values are lower camelCase strings
//   - an Error's `code` is stable and dotted ("study.notOpen"); its
//     `message` is for people, in the application's language
#pragma once

#include <QDateTime>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <QStringList>
#include <QVariantMap>

#include <optional>

namespace skg::api {

// Codes every service may answer with. A service's own codes start with its
// name ("study.locked", "runs.busy").
namespace errors {
inline const QString kUnknownMethod = QStringLiteral("rpc.unknownMethod");
inline const QString kInvalidParams = QStringLiteral("params.invalid");
inline const QString kNotFound = QStringLiteral("notFound");
inline const QString kNoStudy = QStringLiteral("study.notOpen");
inline const QString kFailed = QStringLiteral("failed");
} // namespace errors

struct Error {
  QString code;
  QString message;
  QJsonObject details; // whatever helps a client act on it; may be empty

  QJsonObject toJson() const;
};

// What a method answers.
class Result {
public:
  Result() = default; // null: done, nothing to say
  Result(const QJsonValue &v) : value_(v) {}
  Result(const QJsonObject &o) : value_(o) {}
  Result(const QJsonArray &a) : value_(a) {}
  Result(Error e) : error_(std::move(e)) {}

  static Result fail(const QString &code, const QString &message,
                     const QJsonObject &details = {}) {
    return Result(Error{code, message, details});
  }

  bool ok() const { return !error_.has_value(); }
  const QJsonValue &value() const { return value_; }
  // Only when !ok().
  const Error &error() const { return *error_; }

private:
  QJsonValue value_;
  std::optional<Error> error_;
};

// Reads a method's parameters and keeps the first problem met, so a handler
// reads everything it needs and then asks ok() once:
//
//   Params p(params);
//   const QString dir = p.string("dir");
//   const bool force = p.boolean("breakLock", false);
//   if (!p.ok())
//     return p.error();
//
// The accessors without a fallback are for required parameters: a missing
// one is a problem. Those with a fallback return it when the key is absent
// or null; a value of the wrong type is a problem either way.
class Params {
public:
  explicit Params(const QJsonObject &o) : o_(o) {}

  bool has(const char *key) const;

  QString string(const char *key);
  QString string(const char *key, const QString &fallback);
  double number(const char *key);
  double number(const char *key, double fallback);
  int integer(const char *key);
  int integer(const char *key, int fallback);
  qint64 integer64(const char *key);
  bool boolean(const char *key);
  bool boolean(const char *key, bool fallback);
  QStringList strings(const char *key);
  QStringList strings(const char *key, const QStringList &fallback);
  // An ISO 8601 time; one without an offset is taken as UTC.
  QDateTime time(const char *key);
  QDateTime time(const char *key, const QDateTime &fallback);
  QJsonObject object(const char *key);
  QJsonObject object(const char *key, const QJsonObject &fallback);
  QJsonArray array(const char *key);
  QJsonArray array(const char *key, const QJsonArray &fallback);

  // A problem of the caller's own making, found after reading ("caseId:
  // no such case"): reported like a parameter problem.
  void invalid(const char *key, const QString &why);

  bool ok() const { return problem_.isEmpty(); }
  // params.invalid, naming the parameter.
  Error error() const;

private:
  QJsonValue get(const char *key, bool required, QJsonValue::Type type,
                 const char *typeName);
  QJsonObject o_;
  QString problem_, key_;
};

// Qt values to JSON and back.
QJsonValue jsonTime(const QDateTime &t);
QDateTime timeFromJson(const QJsonValue &v); // invalid for null or junk
QJsonValue jsonNumber(double v);
double numberFromJson(const QJsonValue &v); // NaN for null
QJsonArray jsonStrings(const QStringList &l);
QStringList stringsFromJson(const QJsonValue &v);
// Strings, numbers, booleans, lists and maps of those (recipe settings, the
// inputs of a run record).
QJsonObject jsonMap(const QVariantMap &m);
QVariantMap mapFromJson(const QJsonObject &o);

} // namespace skg::api
