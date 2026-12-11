// runs.*: the recipes (recipes.*) and the matrix of runs: the cell of every
// recipe on every case and station, the queue of cells waiting to run, starting
// and cancelling runs, and their logs.
//
// See api/service.h for the rules a service keeps and docs/API.md for the
// conventions of its methods and events.
#pragma once

#include "api/service.h"

namespace skg::api {

class RunsService : public Service {
  Q_OBJECT
public:
  using Service::Service;
  void install(Dispatcher &d) override;
};

} // namespace skg::api
