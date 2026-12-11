// settings.*: the application's settings a client may read and change
// (language, look, defaults, where external tools are). Secrets (the TDVMS
// mailbox password) are never returned.
//
// See api/service.h for the rules a service keeps and docs/API.md for the
// conventions of its methods and events.
#pragma once

#include "api/service.h"

namespace skg::api {

class SettingsService : public Service {
  Q_OBJECT
public:
  using Service::Service;
  void install(Dispatcher &d) override;
};

} // namespace skg::api
