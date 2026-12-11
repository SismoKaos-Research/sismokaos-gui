// cases.*: the cases of the open study and the inputs they are made from:
// adding, editing and removing cases (by hand, from the catalogue, from the
// map's picks, reference dates), the stations of a case (candidates round the
// epicentre, the chosen ones, their waveform coverage), and the study's inputs
// (catalogue, station list, waveform folders, extra stations).
//
// See api/service.h for the rules a service keeps and docs/API.md for the
// conventions of its methods and events.
#pragma once

#include "api/service.h"

namespace skg::api {

class CasesService : public Service {
  Q_OBJECT
public:
  using Service::Service;
  void install(Dispatcher &d) override;
};

} // namespace skg::api
