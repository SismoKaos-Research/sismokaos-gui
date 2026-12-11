// The settings service through the dispatcher: the settings by group, what
// is checked when they are changed, the language (with Qt's own translation
// embedded where no Widgets are), the scan cache, the external tools, and
// the application's own: its version, the diagnostics and the look for a
// newer release (answered here, never from the network). Every answer and
// event is checked against its declared shape (apitest.h).
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QNetworkRequest>
#include <QTranslator>
#include <QtTest>

#include "api/backend.h"
#include "api/language.h"
#include "api/settingsservice.h"
#include "apitest.h"
#include "core/appsettings.h"
#include "core/defaults.h"
#include "study/scancache.h"
#include "study/waveindex.h"

using namespace skg;

namespace {

QString str(const char *s) { return QString::fromUtf8(s); }

// Makes the service's requests answer `body` (or fail with `error`) and
// keeps the last URL asked for.
void answerWith(api::SettingsService &service, const QByteArray &body,
                const QString &error, QUrl *asked) {
  service.fetch =
      [body, error,
       asked](const QNetworkRequest &request,
              std::function<void(const QByteArray &, const QString &)> done) {
        *asked = request.url();
        // Later, as the network would.
        QTimer::singleShot(0, [done, body, error] { done(body, error); });
      };
}

} // namespace

class TstApiSettings : public QObject {
  Q_OBJECT
private slots:
  void cleanup() {
    api::Language::instance().set(str("en"), nullptr);
    QCoreApplication::setApplicationVersion(QString());
  }
  void settingsByGroup();
  void valuesAreChecked();
  void language();
  void scanCache();
  void tools();
  void appInfoAndDiagnostics();
  void checkUpdate();
};

void TstApiSettings::settingsByGroup() {
  ApiFixture fx;
  API_CALL(r, fx, "settings.get", {});
  const QJsonObject o = r.value().toObject();
  QCOMPARE(at(o, "interface.look").toString(), str("system"));
  QVERIFY(!at(o, "interface.languages").toArray().isEmpty());
  QCOMPARE(at(o, "runs.atOnce").toInt(), defaults::kRunsAtOnce);
  QCOMPARE(at(o, "runs.max").toInt(), 16);
  QCOMPARE(at(o, "jobs.notify").toBool(), appsettings::kNotifyDefault);
  QCOMPARE(at(o, "jobs.notifyAfter").toInt(), appsettings::kNotifyAfterDefault);
  QCOMPARE(at(o, "jobs.keepAwake").toBool(), false);
  QCOMPARE(at(o, "scan.workers").toInt(), 0);
  QCOMPARE(at(o, "scan.automaticWorkers").toInt(), study::defaultScanWorkers());
  QCOMPARE(at(o, "updates.checkOnStart").toBool(), true);

  // Changed by group; each in the setting the window reads.
  const qsizetype before = fx.events.size();
  API_CALL(set, fx, "settings.set",
           {{"interface", QJsonObject{{"look", "dark"}}},
            {"runs", QJsonObject{{"atOnce", 4}}},
            {"jobs", QJsonObject{{"notify", false},
                                 {"notifyAfter", 0},
                                 {"keepAwake", true}}},
            {"scan", QJsonObject{{"workers", 3}}},
            {"updates", QJsonObject{{"checkOnStart", false}}}});
  QCOMPARE(at(set.value().toObject(), "runs.atOnce").toInt(), 4);
  QCOMPARE(fx.settings->value(str("ui/theme")).toString(), str("dark"));
  QCOMPARE(fx.settings->value(defaults::kRunsAtOnceSetting).toInt(), 4);
  QCOMPARE(fx.settings->value(appsettings::kNotifyKey).toBool(), false);
  QCOMPARE(fx.settings->value(appsettings::kNotifyAfterKey).toInt(), 0);
  QCOMPARE(fx.settings->value(appsettings::kKeepAwakeKey).toBool(), true);
  QCOMPARE(fx.settings->value(study::kScanWorkersSetting).toInt(), 3);
  QCOMPARE(fx.settings->value(str("updates/checkOnStart")).toBool(), false);
  const auto changed = fx.waitEvent(str("settings.changed"), 5000, {}, before);
  QVERIFY(changed);
  QCOMPARE(at(*changed, "settings.interface.look").toString(), str("dark"));
  QSignalSpy look(&fx.backend->settings(), &api::SettingsService::lookChanged);
  // Only what is given changes.
  API_CALL(again, fx, "settings.set",
           {{"interface", QJsonObject{{"look", "light"}}}});
  QCOMPARE(look.size(), 1);
  QCOMPARE(look.first().first().toString(), str("light"));
  QCOMPARE(at(again.value().toObject(), "scan.workers").toInt(), 3);
  API_CLEAN(fx);
}

void TstApiSettings::valuesAreChecked() {
  ApiFixture fx;
  const auto refused = [&fx](const QJsonObject &params) {
    const api::Result r = fx.d().callAndWait(str("settings.set"), params);
    return r.ok() ? QString() : r.error().details[str("param")].toString();
  };
  QCOMPARE(refused({{"runs", QJsonObject{{"atOnce", 0}}}}), str("runs.atOnce"));
  QCOMPARE(refused({{"runs", QJsonObject{{"atOnce", 17}}}}),
           str("runs.atOnce"));
  QCOMPARE(refused({{"jobs", QJsonObject{{"notifyAfter", -1}}}}),
           str("jobs.notifyAfter"));
  QCOMPARE(refused({{"scan", QJsonObject{{"workers", 33}}}}),
           str("scan.workers"));
  QCOMPARE(refused({{"interface", QJsonObject{{"look", "purple"}}}}),
           str("interface.look"));
  QCOMPARE(refused({{"jobs", QJsonObject{{"notify", "yes"}}}}),
           str("jobs.notify"));
  QCOMPARE(refused({{"runs", 3}}), str("runs"));
  // One wrong value changes nothing, also of what was right.
  API_FAILS(fx, "params.invalid", "settings.set",
            {{"runs", QJsonObject{{"atOnce", 3}}},
             {"scan", QJsonObject{{"workers", 99}}}});
  QVERIFY(!fx.settings->contains(defaults::kRunsAtOnceSetting));
  QVERIFY(fx.eventsNamed(str("settings.changed")).isEmpty());
  API_CLEAN(fx);
}

void TstApiSettings::language() {
  ApiFixture fx;
  API_CALL(r, fx, "settings.get", {});
  QStringList codes;
  for (const QJsonValue &l :
       at(r.value().toObject(), "interface.languages").toArray())
    codes << l.toObject()["code"].toString();
  QCOMPARE(codes, api::Language::available());
  QVERIFY(codes.contains(str("en")));
  API_FAILS(fx, "settings.unknownLanguage", "settings.setLanguage",
            {{"code", "xx"}});
  API_FAILS(fx, "params.invalid", "settings.setLanguage", {});
  if (!codes.contains(str("tr")))
    QSKIP("this build has no Turkish");
  const qsizetype before = fx.events.size();
  API_CALL(tr, fx, "settings.setLanguage", {{"code", "tr"}});
  QCOMPARE(at(tr.value().toObject(), "interface.language").toString(),
           str("tr"));
  QCOMPARE(api::Language::instance().current(), str("tr"));
  QCOMPARE(fx.settings->value(str("ui/language")).toString(), str("tr"));
  const auto changed =
      fx.waitEvent(str("settings.languageChanged"), 5000, {}, before);
  QVERIFY(changed);
  QCOMPARE((*changed)["code"].toString(), str("tr"));
  // What the backend says is said in it.
  API_FAILS(fx, "settings.unknownLanguage", "settings.setLanguage",
            {{"code", "xx"}});
  // Qt's own translation travels with the API (no Widgets needed for it).
  const QString qm = api::Language::qtTranslationResource(str("tr"));
  if (QFileInfo::exists(qm)) {
    QTranslator t;
    QVERIFY(t.load(qm));
  }
  // The saved one is applied again at start (as skg-core does).
  API_CALL(en, fx, "settings.setLanguage", {{"code", "en"}});
  fx.settings->setValue(str("ui/language"), str("tr"));
  api::Language::instance().applySaved(fx.settings.get());
  QCOMPARE(api::Language::instance().current(), str("tr"));
  API_CLEAN(fx);
}

void TstApiSettings::scanCache() {
  ApiFixture fx;
  // The fixture keeps the cache in its folder; something in it.
  const QString dir = study::ScanCache::sharedDir();
  QVERIFY(!dir.isEmpty());
  API_CALL(before, fx, "settings.get", {});
  QCOMPARE(at(before.value().toObject(), "scan.cache.kept").toBool(), true);
  QCOMPARE(at(before.value().toObject(), "scan.cache.dir").toString(), dir);
  API_CALL(cleared, fx, "settings.clearScanCache", {});
  QCOMPARE(cleared.value()["complete"].toBool(), true);
  QCOMPARE(at(cleared.value().toObject(), "cache.files").toInt(), 0);
  QVERIFY(fx.waitEvent(str("settings.changed")));
  API_CLEAN(fx);
}

void TstApiSettings::tools() {
  ApiFixture fx;
  API_CALL(list, fx, "settings.tools", {});
  QStringList ids;
  for (const QJsonValue &t : list.value().toArray())
    ids << t.toObject()["id"].toString();
  QVERIFY2(ids.contains(str("ayzek")) && ids.contains(str("sfc")),
           qPrintable(ids.join(' ')));
  // A configured path that is not there: said, and not asked.
  const QString missing = fx.tmp.filePath(str("nowhere/sfc"));
  qsizetype before = fx.events.size();
  API_CALL(gone, fx, "settings.setTool",
           {{"id", "sfc"}, {"executable", missing}});
  QCOMPARE(gone.value()["executable"].toString(), missing);
  QCOMPARE(gone.value()["found"].toBool(), false);
  QCOMPARE(gone.value()["source"].toString(), str("none"));
  QVERIFY(fx.waitEvent(str("settings.toolChanged"), 5000, {}, before));
  API_FAILS(fx, "settings.toolNotFound", "settings.probeTool", {{"id", "sfc"}});
  // One that is: asked for its version, which is kept.
  API_CALL(found, fx, "settings.setTool",
           {{"id", "sfc"},
            {"executable", str(SKG_TEST_HELPER)},
            {"projectDir", fx.tmp.path()}});
  QCOMPARE(found.value()["source"].toString(), str("explicit"));
  QCOMPARE(found.value()["projectDir"].toString(), fx.tmp.path());
  API_CALL(probed, fx, "settings.probeTool", {{"id", "sfc"}});
  QVERIFY2(probed.value()["version"].toString().contains(str("9.9 fake")),
           qPrintable(probed.value()["version"].toString()));
  // Only what is given changes.
  API_CALL(dir, fx, "settings.setTool", {{"id", "sfc"}, {"projectDir", ""}});
  QCOMPARE(dir.value()["executable"].toString(), str(SKG_TEST_HELPER));
  QVERIFY(dir.value()["projectDir"].toString().isEmpty());
  API_FAILS(fx, "notFound", "settings.setTool", {{"id", "nosuch"}});
  API_FAILS(fx, "notFound", "settings.probeTool", {{"id", "nosuch"}});
  API_FAILS(fx, "params.invalid", "settings.probeTool", {});
  API_CLEAN(fx);
}

void TstApiSettings::appInfoAndDiagnostics() {
  ApiFixture fx;
  QCoreApplication::setApplicationVersion(str("0.4.0"));
  API_CALL(info, fx, "app.info", {});
  QCOMPARE(info.value()["version"].toString(), str("0.4.0"));
  QCOMPARE(info.value()["qt"].toString(), QString::fromLatin1(qVersion()));
  QVERIFY(info.value()["manualUrl"].toString().contains(str("/v0.4.0/")));
  QVERIFY(info.value()["reportUrl"].toString().startsWith(str("https://")));

  API_CALL(none, fx, "app.diagnostics", {});
  QString text = none.value()["text"].toString();
  QVERIFY2(text.startsWith(str("sismokaos-gui 0.4.0")), qPrintable(text));
  QVERIFY(text.contains(str("Study: none open")));
  QVERIFY(text.contains(str("Jobs this session: 0 running")));

  // An open study: its folder's name, never where it is.
  const QString dir = fx.tmp.filePath(str("private-place/study"));
  API_CALL(created, fx, "study.create", {{"dir", dir}, {"name", "Mine"}});
  API_CALL(open, fx, "app.diagnostics", {});
  text = open.value()["text"].toString();
  QVERIFY2(text.contains(str("Study: \"Mine\" (folder study)")),
           qPrintable(text));
  QVERIFY2(!text.contains(str("private-place")), qPrintable(text));
  QVERIFY(!text.contains(QDir::homePath()));
  // The rules of the scrubbing.
  QCOMPARE(api::SettingsService::scrubbed(
               str("/home/ayse/x and /media/ayse/disk, ayse@example.org"),
               str("/home/ayse")),
           str("~/x and /media/<user>/disk, <address>"));
  API_CLEAN(fx);
}

void TstApiSettings::checkUpdate() {
  ApiFixture fx;
  api::SettingsService &service = fx.backend->settings();
  QUrl asked;
  // A released build asks for the latest release.
  QCoreApplication::setApplicationVersion(str("0.4.0"));
  answerWith(service,
             R"({"tag_name":"v0.5.0","html_url":"https://example.org/r",)"
             R"("body":"Faster."})",
             {}, &asked);
  API_CALL(newer, fx, "app.checkUpdate", {});
  QVERIFY(asked.toString().endsWith(str("/releases/latest")));
  QCOMPARE(newer.value()["reached"].toBool(), true);
  QCOMPARE(newer.value()["newer"].toBool(), true);
  QCOMPARE(newer.value()["latest"].toString(), str("v0.5.0"));
  QCOMPARE(newer.value()["url"].toString(), str("https://example.org/r"));
  QCOMPARE(newer.value()["notes"].toString(), str("Faster."));
  // The same version: nothing newer.
  answerWith(service, R"({"tag_name":"v0.4.0"})", {}, &asked);
  API_CALL(same, fx, "app.checkUpdate", {});
  QCOMPARE(same.value()["newer"].toBool(), false);
  QVERIFY(same.value()["message"].toString().contains(str("latest version")));
  // No release at all, and no answer.
  answerWith(service, "{}", {}, &asked);
  API_CALL(empty, fx, "app.checkUpdate", {});
  QCOMPARE(empty.value()["anyRelease"].toBool(), false);
  answerWith(service, {}, str("Host not found"), &asked);
  API_CALL(down, fx, "app.checkUpdate", {});
  QCOMPARE(down.value()["reached"].toBool(), false);
  QCOMPARE(down.value()["error"].toString(), str("Host not found"));
  QVERIFY(down.value()["message"].toString().contains(str("Host not found")));
  // A pre-release reads the list and is offered the newest it may take.
  QCoreApplication::setApplicationVersion(str("0.4.0-beta.1"));
  answerWith(service,
             R"([{"tag_name":"v0.4.0-beta.2","html_url":"b2"},)"
             R"({"tag_name":"v0.4.0-rc.1","html_url":"rc1"},)"
             R"({"tag_name":"v0.5.0-beta.1","html_url":"x","draft":true}])",
             {}, &asked);
  API_CALL(pre, fx, "app.checkUpdate", {});
  QVERIFY(asked.toString().contains(str("per_page=20")));
  QCOMPARE(pre.value()["latest"].toString(), str("v0.4.0-rc.1"));
  QCOMPARE(pre.value()["url"].toString(), str("rc1"));
  API_CLEAN(fx);
}

QTEST_GUILESS_MAIN(TstApiSettings)
#include "tst_api_settings.moc"
