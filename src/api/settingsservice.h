// settings.* and app.*: the application's settings a client may read and
// change (language, look, how many runs at once, long jobs, the waveform
// scan, where the external tools are), and what the application says of
// itself (its version, the diagnostics for a problem report, whether a
// newer release is out). Secrets (the TDVMS mailbox password) are never
// returned.
//
//   settings.changed          { settings }  a value of settings.get changed
//   settings.languageChanged  { code }      another language (also one set
//                                           by the window)
//   settings.toolChanged      { tool }      a tool's place or version
//
// The look is stored by name ("system", "light", "dark"); its colours and
// style sheet are the window's (core/theme.h), which applies the name.
// Every value is checked here: one out of its range is params.invalid,
// naming it ("runs.atOnce").
//
// See api/service.h for the rules a service keeps and docs/API.md for the
// conventions of its methods and events.
#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QNetworkRequest>
#include <QString>
#include <QStringList>

#include <functional>
#include <memory>
#include <optional>

#include "api/service.h"

class QNetworkAccessManager;

namespace skg {
class JobModel;
class ToolRegistry;
namespace study {
class StudyStore;
}
} // namespace skg

namespace skg::api {

// What settings.set changes; what is not set stays.
struct SettingsPatch {
  std::optional<QString> look; // "system", "light", "dark"
  std::optional<int> runsAtOnce;
  std::optional<bool> notify;
  std::optional<int> notifyAfter; // seconds
  std::optional<bool> keepAwake;
  std::optional<int> scanWorkers; // 0: automatic
  std::optional<bool> checkUpdatesOnStart;
  // The user's copy of the MTA Active Fault Map as GeoJSON; empty: none.
  std::optional<QString> mtaFaultsFile;
};

// What the scan cache, kept for all studies of this user, holds.
struct SettingsScanCache {
  bool kept = false; // a cache is kept in this session
  QString dir;
  qint64 files = 0, bytes = 0;
  QJsonObject toJson() const;
};

// The answer of a look for a newer release.
struct AppUpdate {
  QString current;      // this build's version
  bool reached = false; // GitHub answered
  QString error;        // why it did not, else empty
  bool anyRelease = false;
  bool newer = false; // `latest` is newer than this build
  QString latest;     // the tag of the newest release this build is offered
  QString url, notes; // its page and its release notes
  QString updater;    // the updater script beside the installation, or ""
  QString message;    // for people: what came of it
  QJsonObject toJson() const;
};

class SettingsService : public Service {
  Q_OBJECT
public:
  explicit SettingsService(Backend &backend);
  ~SettingsService() override;
  void install(Dispatcher &d) override;

  // ---- the settings

  // The ranges of the numbers (as the Settings page offers them).
  static constexpr int kAtOnceMin = 1, kAtOnceMax = 16;
  static constexpr int kNotifyAfterMax = 86400;
  static constexpr int kScanWorkersMax = 32;
  static const QStringList &looks(); // "system", "light", "dark"

  QString language() const; // the process's (api/language.h)
  QString look() const;
  int runsAtOnce() const;
  bool notify() const;
  int notifyAfter() const;
  bool keepAwake() const;
  int scanWorkers() const; // 0: automatic
  bool checkUpdatesOnStart() const;
  // The file the Map draws its faults from instead of the shipped ones
  // (the user's copy of the MTA map; never shipped); empty: none.
  QString mtaFaultsFile() const;
  // Settings, as settings.get answers.
  QJsonObject toJson() const;

  // Checks every value first; nothing is changed when one is wrong
  // (params.invalid, naming it).
  bool set(const SettingsPatch &patch, Error *error);
  // A language the build has (settings.unknownLanguage otherwise).
  bool setLanguage(const QString &code, Error *error);
  // "SetThreadExecutionState", "caffeinate", "systemd-inhibit", or empty when
  // this system offers no way to keep the computer awake; and the helper
  // program the last two run (core/keepawake.h).
  static QString keepAwakeMechanism();
  static QString keepAwakeHelper();

  SettingsScanCache scanCache() const;
  // Empties the scan cache; false when some of it could not be removed.
  bool clearScanCache();

  // ---- the tools

  ToolRegistry &tools() const { return *tools_; }
  // SettingsTool: where the tool is configured, found and its last version.
  QJsonObject tool(const QString &id) const;
  QJsonArray toolList() const;
  // Each null `executable` / `projectDir` stays; notFound for no such tool.
  bool setTool(const QString &id, const std::optional<QString> &executable,
               const std::optional<QString> &projectDir, Error *error);
  // Runs the tool once for its version (synchronously, at most 8 s);
  // notFound for no such tool, settings.toolNotFound when it is nowhere.
  bool probeTool(const QString &id, Error *error);

  // ---- the application

  // AppInfo: the version, Qt's, where the manual and the report form are.
  QJsonObject info() const;
  static QString manualUrl();
  static QString reportUrl();
  // The text for a problem report: the version, the system, and the size of
  // the open study and the jobs; nothing personal (see scrubbed()). The
  // window passes its language and look; the API's are the settings'.
  QString diagnostics() const;
  static QString diagnosticsText(const JobModel *jobs,
                                 const study::StudyStore *study,
                                 const QString &language, const QString &look);
  // `text` with the home folder as "~", e-mail addresses as "<address>" and
  // the user's login name, where it stands as a path part, as "<user>".
  // `home` and `user` default to this user's.
  static QString scrubbed(QString text, QString home = {}, QString user = {});

  // Releases.
  static const QString kRepo; // "SismoKaos-Research/sismokaos-gui"
  static const QString kCheckOnStartSetting;
  // True when `latest` is a higher version than `current` ("1.2.0",
  // "v1.2.0"). A pre-release is older than its release and than a later
  // pre-release of it: 0.4.0-beta.1 < 0.4.0-beta.2 < 0.4.0-rc.1 < 0.4.0.
  static bool isNewer(const QString &latest, const QString &current);
  static bool isPreRelease(const QString &version);
  // The newest of `tags` that this build should be offered, or empty: for a
  // released build pre-releases are left out.
  static QString bestOffer(const QStringList &tags, const QString &current);
  // The updater script beside the installation, or empty.
  static QString updaterPath();
  // What to ask GitHub (a released build: the latest release; a
  // pre-release: the list, where the pre-releases are too), and what its
  // answer means for `current`; `networkError` empty when it answered.
  static QNetworkRequest updateRequest(const QString &current);
  static AppUpdate readUpdate(const QByteArray &body,
                              const QString &networkError,
                              const QString &current);

  // How a request goes out: GitHub by default, a test answers instead.
  using Fetch = std::function<void(
      const QNetworkRequest &request,
      std::function<void(const QByteArray &body, const QString &error)> done)>;
  Fetch fetch;
  // Asks for the newest release; `done` gets the answer, later.
  void checkUpdate(std::function<void(const AppUpdate &)> done);

signals:
  void changed();                            // settings.changed
  void languageChanged(const QString &code); // settings.languageChanged
  void lookChanged(const QString &look);     // part of settings.changed
  void toolChanged(const QString &id);       // settings.toolChanged

private:
  bool toolExists(const QString &id, Error *error) const;
  void announce();
  std::unique_ptr<ToolRegistry> tools_;
  QNetworkAccessManager *net_ = nullptr; // made when first needed
};

} // namespace skg::api
