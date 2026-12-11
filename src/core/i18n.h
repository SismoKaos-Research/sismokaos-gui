// Language switching at run time, for the window: the process's language
// (api/language.h, which installs the translations and remembers the
// choice) with the window's settings, and its changes as a signal, also
// those asked for through the API (settings.setLanguage).
#pragma once

#include <QObject>
#include <QSettings>
#include <QString>
#include <QStringList>

namespace skg {

class I18n : public QObject {
  Q_OBJECT
public:
  explicit I18n(QSettings *settings, QObject *parent = nullptr);

  // "tr", "en"; the list is what the build embedded.
  static QStringList available();
  // Where the build embedded Qt's own translation for `code`, when the Qt it
  // was built with has one (src/api/CMakeLists.txt); the file may not exist.
  static QString qtTranslationResource(const QString &code);
  QString current() const;
  // The language last set ("en" before one is), for text that is cased by
  // language (ui::caps()).
  static QString uiLanguage();
  // Applies the saved language, or the system one when nothing is saved.
  void applySaved();
  void setLanguage(const QString &code);

signals:
  void languageChanged(const QString &code);

private:
  QSettings *settings_;
};

} // namespace skg
