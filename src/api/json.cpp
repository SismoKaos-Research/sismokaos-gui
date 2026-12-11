#include "api/json.h"

#include <QCoreApplication>
#include <QTimeZone>

#include <cmath>
#include <limits>

namespace skg::api {

namespace {
QString tr(const char *s) {
  // lupdate: called as tr("…") inside Params, read in its context.
  return QCoreApplication::translate("skg::api::Params", s);
}
} // namespace

QJsonObject Error::toJson() const {
  QJsonObject o{{QStringLiteral("code"), code},
                {QStringLiteral("message"), message}};
  if (!details.isEmpty())
    o.insert(QStringLiteral("details"), details);
  return o;
}

bool Params::has(const char *key) const {
  const QJsonValue v = o_.value(QLatin1StringView(key));
  return !v.isUndefined() && !v.isNull();
}

QJsonValue Params::get(const char *key, bool required, QJsonValue::Type type,
                       const char *typeName) {
  const QJsonValue v = o_.value(QLatin1StringView(key));
  if (v.isUndefined() || v.isNull()) {
    if (required && problem_.isEmpty()) {
      key_ = QLatin1StringView(key);
      problem_ = tr("missing");
    }
    return {};
  }
  if (v.type() != type) {
    if (problem_.isEmpty()) {
      key_ = QLatin1StringView(key);
      problem_ = tr("expected %1").arg(QLatin1StringView(typeName));
    }
    return {};
  }
  return v;
}

QString Params::string(const char *key) {
  return get(key, true, QJsonValue::String, "a string").toString();
}
QString Params::string(const char *key, const QString &fallback) {
  const QJsonValue v = get(key, false, QJsonValue::String, "a string");
  return v.isString() ? v.toString() : fallback;
}
double Params::number(const char *key) {
  return get(key, true, QJsonValue::Double, "a number").toDouble();
}
double Params::number(const char *key, double fallback) {
  const QJsonValue v = get(key, false, QJsonValue::Double, "a number");
  return v.isDouble() ? v.toDouble() : fallback;
}
int Params::integer(const char *key) {
  return int(get(key, true, QJsonValue::Double, "a number").toInteger());
}
int Params::integer(const char *key, int fallback) {
  const QJsonValue v = get(key, false, QJsonValue::Double, "a number");
  return v.isDouble() ? int(v.toInteger()) : fallback;
}
qint64 Params::integer64(const char *key) {
  return get(key, true, QJsonValue::Double, "a number").toInteger();
}
bool Params::boolean(const char *key) {
  return get(key, true, QJsonValue::Bool, "true or false").toBool();
}
bool Params::boolean(const char *key, bool fallback) {
  const QJsonValue v = get(key, false, QJsonValue::Bool, "true or false");
  return v.isBool() ? v.toBool() : fallback;
}
QStringList Params::strings(const char *key) {
  const QJsonValue v = get(key, true, QJsonValue::Array, "a list of strings");
  for (const QJsonValue &e : v.toArray())
    if (!e.isString() && problem_.isEmpty()) {
      key_ = QLatin1StringView(key);
      problem_ = tr("expected a list of strings");
    }
  return stringsFromJson(v);
}
QStringList Params::strings(const char *key, const QStringList &fallback) {
  return has(key) ? strings(key) : fallback;
}
QDateTime Params::time(const char *key) {
  const QJsonValue v = get(key, true, QJsonValue::String, "a time");
  if (!v.isString())
    return {};
  const QDateTime t = timeFromJson(v);
  if (!t.isValid() && problem_.isEmpty()) {
    key_ = QLatin1StringView(key);
    problem_ = tr("not an ISO 8601 time");
  }
  return t;
}
QDateTime Params::time(const char *key, const QDateTime &fallback) {
  return has(key) ? time(key) : fallback;
}
QJsonObject Params::object(const char *key) {
  return get(key, true, QJsonValue::Object, "an object").toObject();
}
QJsonObject Params::object(const char *key, const QJsonObject &fallback) {
  const QJsonValue v = get(key, false, QJsonValue::Object, "an object");
  return v.isObject() ? v.toObject() : fallback;
}
QJsonArray Params::array(const char *key) {
  return get(key, true, QJsonValue::Array, "a list").toArray();
}
QJsonArray Params::array(const char *key, const QJsonArray &fallback) {
  const QJsonValue v = get(key, false, QJsonValue::Array, "a list");
  return v.isArray() ? v.toArray() : fallback;
}

void Params::invalid(const char *key, const QString &why) {
  if (!problem_.isEmpty())
    return;
  key_ = QLatin1StringView(key);
  problem_ = why;
}

Error Params::error() const {
  return Error{errors::kInvalidParams,
               QStringLiteral("%1: %2").arg(key_, problem_),
               QJsonObject{{QStringLiteral("param"), key_}}};
}

QJsonValue jsonTime(const QDateTime &t) {
  if (!t.isValid())
    return QJsonValue::Null;
  return t.toUTC().toString(Qt::ISODateWithMs);
}

QDateTime timeFromJson(const QJsonValue &v) {
  if (!v.isString())
    return {};
  QDateTime t = QDateTime::fromString(v.toString(), Qt::ISODateWithMs);
  if (!t.isValid())
    t = QDateTime::fromString(v.toString(), Qt::ISODate);
  if (!t.isValid())
    return {};
  // No offset given: the API's times are UTC.
  if (t.timeSpec() == Qt::LocalTime)
    t.setTimeZone(QTimeZone::UTC);
  return t.toUTC();
}

QJsonValue jsonNumber(double v) {
  return std::isfinite(v) ? QJsonValue(v) : QJsonValue(QJsonValue::Null);
}

double numberFromJson(const QJsonValue &v) {
  return v.isDouble() ? v.toDouble() : std::numeric_limits<double>::quiet_NaN();
}

QJsonArray jsonStrings(const QStringList &l) {
  return QJsonArray::fromStringList(l);
}

QStringList stringsFromJson(const QJsonValue &v) {
  QStringList out;
  for (const QJsonValue &e : v.toArray())
    if (e.isString())
      out << e.toString();
  return out;
}

QJsonObject jsonMap(const QVariantMap &m) {
  return QJsonObject::fromVariantMap(m);
}

QVariantMap mapFromJson(const QJsonObject &o) { return o.toVariantMap(); }

} // namespace skg::api
