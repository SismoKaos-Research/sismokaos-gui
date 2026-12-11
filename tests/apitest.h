// For the API's tests (tst_api_*): a standalone backend over a throwaway
// settings file, whose every answer and event is checked against the
// shape the API declares for it. A test that calls a method through the
// fixture thereby also checks that method's declaration, so the
// TypeScript a client compiles against stays true.
//
//   ApiFixture fx;
//   API_CALL(r, fx, "study.create", {{"dir", dir}, {"name", "Test"}});
//   QCOMPARE(r.value()["open"].toBool(), true);
//   QVERIFY(fx.waitEvent("study.changed"));
//   API_CLEAN(fx); // no shape problems, no undeclared events (in cleanup())
#pragma once

#include <QDeadlineTimer>
#include <QJsonDocument>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <functional>
#include <memory>
#include <optional>

#include "api/backend.h"
#include "api/dispatcher.h"
#include "study/scancache.h"

struct ApiFixture {
  QTemporaryDir tmp;
  std::unique_ptr<QSettings> settings;
  std::unique_ptr<skg::api::Backend> backend;
  QList<QPair<QString, QJsonObject>> events;
  // Every shape problem met in an answer or an event.
  QStringList problems;

  ApiFixture() {
    settings = std::make_unique<QSettings>(
        tmp.filePath(QStringLiteral("settings.ini")), QSettings::IniFormat);
    skg::study::ScanCache::setSharedDir(
        tmp.filePath(QStringLiteral("scan-cache")));
    backend = skg::api::Backend::standalone(settings.get());
    QObject::connect(&d(), &skg::api::Dispatcher::eventEmitted,
                     [this](const QString &name, const QJsonObject &payload) {
                       events.append({name, payload});
                       for (const skg::api::EventInfo &e : d().events())
                         if (e.name == name)
                           problems << d().shapeProblems(e.payload, payload);
                     });
  }

  skg::api::Dispatcher &d() const { return backend->dispatcher(); }

  // Calls (waiting for an async answer) and checks a successful answer
  // against the method's declared result.
  skg::api::Result call(const QString &method, const QJsonObject &params = {},
                        int timeoutMs = 30000) {
    const skg::api::Result r = d().callAndWait(method, params, timeoutMs);
    if (r.ok())
      for (const skg::api::MethodInfo &m : d().methods())
        if (m.name == method && m.result != QStringLiteral("null"))
          problems << d().shapeProblems(m.result, r.value());
    return r;
  }

  QList<QJsonObject> eventsNamed(const QString &name) const {
    QList<QJsonObject> out;
    for (const auto &e : events)
      if (e.first == name)
        out << e.second;
    return out;
  }

  // The first event named `name` from the `from`-th event on that `accept`
  // takes, waiting up to `timeoutMs` for it.
  std::optional<QJsonObject>
  waitEvent(const QString &name, int timeoutMs = 10000,
            const std::function<bool(const QJsonObject &)> &accept = {},
            qsizetype from = 0) {
    QDeadlineTimer deadline(timeoutMs);
    for (;;) {
      for (qsizetype i = from; i < events.size(); ++i)
        if (events[i].first == name && (!accept || accept(events[i].second)))
          return events[i].second;
      if (deadline.hasExpired())
        return std::nullopt;
      QTest::qWait(10);
    }
  }
};

// The value at a dotted path in `o` ("error.data.code"); undefined when a
// step is missing.
inline QJsonValue at(const QJsonObject &o, const char *path) {
  QJsonValue v = o;
  for (const QString &k : QString::fromLatin1(path).split(QLatin1Char('.')))
    v = v.toObject().value(k);
  return v;
}

inline QString apiErrorText(const skg::api::Result &r) {
  return r.ok() ? QString()
                : r.error().code + QStringLiteral(": ") + r.error().message;
}

// Calls `method` and fails the test unless it succeeded.
#define API_CALL(var, fx, method, ...)                                         \
  const skg::api::Result var = (fx).call(QStringLiteral(method), __VA_ARGS__); \
  QVERIFY2(var.ok(), qPrintable(apiErrorText(var)))

// Fails the test unless `method` failed with error code `code`.
#define API_FAILS(fx, errCode, method, ...)                                    \
  do {                                                                         \
    const skg::api::Result r_ =                                                \
        (fx).call(QStringLiteral(method), __VA_ARGS__);                        \
    QVERIFY2(!r_.ok(), method " succeeded");                                   \
    QCOMPARE(r_.error().code, QStringLiteral(errCode));                        \
  } while (false)

// No shape problems and no undeclared events so far.
#define API_CLEAN(fx)                                                          \
  do {                                                                         \
    QVERIFY2((fx).problems.isEmpty(),                                          \
             qPrintable((fx).problems.join(QLatin1Char('\n'))));               \
    QCOMPARE((fx).d().undeclaredEvents(), 0);                                  \
  } while (false)
