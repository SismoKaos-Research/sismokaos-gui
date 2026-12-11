#include "core/i18n.h"

#include "api/language.h"

namespace skg {

using api::Language;

QString I18n::uiLanguage() { return Language::instance().current(); }

I18n::I18n(QSettings *settings, QObject *parent)
    : QObject(parent), settings_(settings) {
  connect(&Language::instance(), &Language::changed, this,
          &I18n::languageChanged);
}

QStringList I18n::available() { return Language::available(); }

QString I18n::qtTranslationResource(const QString &code) {
  return Language::qtTranslationResource(code);
}

QString I18n::current() const { return Language::instance().current(); }

void I18n::applySaved() { Language::instance().applySaved(settings_); }

void I18n::setLanguage(const QString &code) {
  Language::instance().set(code, settings_);
}

} // namespace skg
