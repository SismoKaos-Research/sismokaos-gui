// The application's language: which ones the build has, and switching to
// one at run time, which installs the application's translation and Qt's
// own (both embedded at :/i18n/ and :/qt-i18n/) and remembers the choice
// in the settings ("ui/language").
//
// Qt's translators belong to the whole process, so the language does too:
// there is one Language (instance()), which the window (core/i18n.h) and
// the settings service (settings.setLanguage) both use. Every switch,
// whoever asked for it, ends in changed().
#pragma once

#include <QObject>
#include <QString>
#include <QStringList>
#include <QTranslator>

class QSettings;

namespace skg::api {

class Language : public QObject {
  Q_OBJECT
public:
  static Language &instance();

  // "en", "tr"; what the build embedded, and English, sorted.
  static QStringList available();
  // Where the build embedded Qt's own translation for `code`, when the Qt
  // it was built with has one (src/api/CMakeLists.txt); the file may not
  // exist.
  static QString qtTranslationResource(const QString &code);
  // The language last set ("en" before one is), for text that is cased or
  // drawn by language.
  QString current() const { return current_; }
  // The language saved in `settings`, else the system's when the build has
  // it, else English.
  static QString saved(const QSettings *settings);

  // Installs the translations of `code` (English: none) and remembers it in
  // `settings` when given. Every call ends in changed(), also for the
  // language already set (a window made since then may want it).
  void set(const QString &code, QSettings *settings);
  // set(saved(settings), settings).
  void applySaved(QSettings *settings);

signals:
  void changed(const QString &code);

private:
  Language() = default;
  QTranslator app_;
  QTranslator qt_;
  QString current_ = QStringLiteral("en");
};

} // namespace skg::api
