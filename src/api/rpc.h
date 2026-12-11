// JSON-RPC 2.0 over lines: how a front end in another process reaches the
// dispatcher. One message per line, UTF-8, no batches.
//
//   → {"jsonrpc":"2.0","id":1,"method":"study.open","params":{"dir":"…"}}
//   ← {"jsonrpc":"2.0","id":1,"result":{…}}
//   ← {"jsonrpc":"2.0","id":2,"error":{"code":-32000,"message":"…",
//                                       "data":{"code":"study.locked",…}}}
//   ← {"jsonrpc":"2.0","method":"event","params":{"name":"job.changed",
//                                                  "payload":{…}}}
//
// An API error is JSON-RPC error -32000 with the API's own Error (code,
// message, details) in `data`; the protocol's own errors keep their
// numbers (-32700 unreadable, -32600 not a request, -32601 no such method,
// -32602 bad params). A request without an id is a notification: it runs
// and gets no answer.
//
// The session does no input or output itself: feed it lines with receive()
// and send what it emits. skg-core (src/server) wires it to stdin and
// stdout; the tests call it directly.
#pragma once

#include <QByteArray>
#include <QObject>

namespace skg::api {

class Dispatcher;

class RpcSession : public QObject {
  Q_OBJECT
public:
  // Forwards every event of `dispatcher` from now on.
  explicit RpcSession(Dispatcher *dispatcher, QObject *parent = nullptr);

  // One message (a line, without its newline).
  void receive(const QByteArray &line);

signals:
  // One message to send, without a newline (it never holds one).
  void send(const QByteArray &line);

private:
  Dispatcher *dispatcher_;
};

} // namespace skg::api
