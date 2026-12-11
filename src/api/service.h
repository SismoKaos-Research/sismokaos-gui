// A service: one area of the API (the study, its cases, the runs, …). It
// holds that area's logic and state, offers it as C++ methods to the Qt
// window, and declares the same as dispatcher methods and events for every
// other front end. The rules every service keeps (docs/API.md):
//
//   - no Widgets: a service runs in the headless host skg-core as well
//   - what crosses the API is JSON-able: library structs with a toJson()
//     (api/convert.h, or the service's own), never a QVariant or a model
//   - work longer than a moment is a Job (jobs/job.h), started by a method
//     that answers with its id at once; its progress and end come as job
//     events (JobsService), the service's own result events after that
//   - every state a page shows and another page or a client could change
//     has a "<area>.changed" event (or a finer one)
//   - a service never asks the user anything: it answers with an Error
//     whose code says what to ask ("study.locked"), and the caller asks
#pragma once

#include <QObject>

#include "api/json.h"

namespace skg::api {

class Backend;
class Dispatcher;

class Service : public QObject {
  Q_OBJECT
public:
  explicit Service(Backend &backend);

  // Declares the service's methods, events and types (once, by Backend).
  virtual void install(Dispatcher &d) = 0;
  // Called once every service is installed, so every event is declared:
  // where a service does its first reading or sends its first events.
  // Nothing by default.
  virtual void started() {}

protected:
  Backend &backend() const { return backend_; }
  // Sends an event through the backend's dispatcher.
  void emitEvent(const QString &name, const QJsonObject &payload = {});
  // study.notOpen, for a method that needs an open study.
  static Result noStudy();

private:
  Backend &backend_;
};

} // namespace skg::api
