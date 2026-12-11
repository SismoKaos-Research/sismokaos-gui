#include "app/diagnostics.h"

#include "api/settingsservice.h"

namespace skg {

// The report and its rules are the settings service's (app.diagnostics),
// so that another front end gives the same; the window passes its own
// language and look.
QString diagnosticsText(const DiagnosticsInput &in) {
  return api::SettingsService::diagnosticsText(in.jobs, in.study, in.language,
                                               in.theme);
}

QString scrubbed(QString text, QString home, QString user) {
  return api::SettingsService::scrubbed(std::move(text), std::move(home),
                                        std::move(user));
}

QString manualUrl() { return api::SettingsService::manualUrl(); }

QString reportUrl() { return api::SettingsService::reportUrl(); }

} // namespace skg
