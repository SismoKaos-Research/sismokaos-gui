// map.*: what the Map page draws: the catalogue's earthquakes as columns sorted
// by time (for the time slider), the stations with the dates they operated,
// counts by year, and what lies in a picked area.
//
// See api/service.h for the rules a service keeps and docs/API.md for the
// conventions of its methods and events.
#pragma once

#include "api/service.h"

namespace skg::api {

class MapService : public Service {
  Q_OBJECT
public:
  using Service::Service;
  void install(Dispatcher &d) override;
};

} // namespace skg::api
