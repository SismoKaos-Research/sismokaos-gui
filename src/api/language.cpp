#include "api/language.h"

#include <QCoreApplication>
#include <QDir>
#include <QLibraryInfo>
#include <QLocale>
#include <QSettings>

namespace skg::api {

namespace {
const QString kSetting = QStringLiteral("ui/language");
} // namespace

Language &Language::instance() {
  // Never deleted: the translators stay installed until the process ends,
  // whatever is destroyed first at exit.
  static Language *const language = new Language;
  return *language;
}

QStringList Language::available() {
  QStringList out;
  const QDir dir(QStringLiteral(":/i18n"));
  for (const QString &f : dir.entryList({QStringLiteral("*.qm")})) {
    // sismokaos-gui_tr.qm -> tr
    const int us = f.lastIndexOf('_');
    const int dot = f.lastIndexOf('.');
    if (us >= 0 && dot > us)
      out << f.mid(us + 1, dot - us - 1);
  }
  if (!out.contains(QStringLiteral("en")))
    out << QStringLiteral("en"); // the source language
  out.removeDuplicates();
  out.sort();
  return out;
}

QString Language::qtTranslationResource(const QString &code) {
  return QStringLiteral(":/qt-i18n/qtbase_") + code + QStringLiteral(".qm");
}

QString Language::saved(const QSettings *settings) {
  QString code = settings ? settings->value(kSetting).toString() : QString();
  if (code.isEmpty()) {
    const QString sys = QLocale::system().name().left(2);
    code = available().contains(sys) ? sys : QStringLiteral("en");
  }
  return code;
}

void Language::applySaved(QSettings *settings) {
  set(saved(settings), settings);
}

void Language::set(const QString &code, QSettings *settings) {
  QCoreApplication::removeTranslator(&app_);
  QCoreApplication::removeTranslator(&qt_);
  // English too: its file holds the singular and plural of every counted
  // text ("1 station", "3 stations"); the rest is the source text itself.
  if (app_.load(QStringLiteral(":/i18n/sismokaos-gui_") + code))
    QCoreApplication::installTranslator(&app_);
  if (code != QLatin1String("en")) {
    // Qt's own texts (the standard buttons, the file dialog): the copy the
    // build embedded, so a package needs no deployment step to have it; a
    // Qt installation's own copy otherwise.
    if (qt_.load(qtTranslationResource(code)) ||
        qt_.load(QLocale(code), QStringLiteral("qtbase"), QStringLiteral("_"),
                 QLibraryInfo::path(QLibraryInfo::TranslationsPath)))
      QCoreApplication::installTranslator(&qt_);
  }
  current_ = code;
  if (settings)
    settings->setValue(kSetting, code);
  emit changed(code);
}

} // namespace skg::api
