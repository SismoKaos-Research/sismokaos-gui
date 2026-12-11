#include "api/rpc.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>

#include "api/dispatcher.h"

namespace skg::api {

namespace {

QString s(const char *text) { return QString::fromLatin1(text); }

QByteArray line(const QJsonObject &o) {
  return QJsonDocument(o).toJson(QJsonDocument::Compact);
}

QJsonObject protocolError(const QJsonValue &id, int code,
                          const QString &message) {
  return {
      {s("jsonrpc"), s("2.0")},
      {s("id"), id},
      {s("error"), QJsonObject{{s("code"), code}, {s("message"), message}}}};
}

// The JSON-RPC number for an API error.
int rpcCode(const QString &apiCode) {
  if (apiCode == errors::kUnknownMethod)
    return -32601;
  if (apiCode == errors::kInvalidParams)
    return -32602;
  return -32000;
}

} // namespace

RpcSession::RpcSession(Dispatcher *dispatcher, QObject *parent)
    : QObject(parent), dispatcher_(dispatcher) {
  connect(dispatcher, &Dispatcher::eventEmitted, this,
          [this](const QString &name, const QJsonObject &payload) {
            emit send(
                line({{s("jsonrpc"), s("2.0")},
                      {s("method"), s("event")},
                      {s("params"), QJsonObject{{s("name"), name},
                                                {s("payload"), payload}}}}));
          });
}

void RpcSession::receive(const QByteArray &text) {
  if (text.trimmed().isEmpty())
    return;
  QJsonParseError parseError;
  const QJsonDocument doc = QJsonDocument::fromJson(text, &parseError);
  if (parseError.error != QJsonParseError::NoError) {
    emit send(line(
        protocolError(QJsonValue::Null, -32700, parseError.errorString())));
    return;
  }
  if (!doc.isObject()) {
    emit send(line(protocolError(QJsonValue::Null, -32600,
                                 s("expected one request object"))));
    return;
  }
  const QJsonObject req = doc.object();
  const bool notification = !req.contains(s("id"));
  const QJsonValue id = req.value(s("id"));
  const QJsonValue method = req.value(s("method"));
  const QJsonValue params = req.value(s("params"));
  if (req.value(s("jsonrpc")) != s("2.0") || !method.isString() ||
      (!id.isUndefined() && !id.isString() && !id.isDouble() && !id.isNull())) {
    if (!notification)
      emit send(
          line(protocolError(id, -32600, s("not a JSON-RPC 2.0 request"))));
    return;
  }
  if (!params.isUndefined() && !params.isObject()) {
    if (!notification)
      emit send(line(protocolError(id, -32602, s("params must be an object"))));
    return;
  }
  // The session may be gone by the time an async method answers.
  QPointer<RpcSession> self(this);
  dispatcher_->call(
      method.toString(), params.toObject(),
      [self, id, notification](const Result &r) {
        if (!self || notification)
          return;
        QJsonObject out{{s("jsonrpc"), s("2.0")}, {s("id"), id}};
        if (r.ok()) {
          out.insert(s("result"), r.value().isUndefined()
                                      ? QJsonValue(QJsonValue::Null)
                                      : r.value());
        } else {
          out.insert(s("error"),
                     QJsonObject{{s("code"), rpcCode(r.error().code)},
                                 {s("message"), r.error().message},
                                 {s("data"), r.error().toJson()}});
        }
        emit self->send(line(out));
      });
}

} // namespace skg::api
