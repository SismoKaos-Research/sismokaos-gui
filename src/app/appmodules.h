// The application's modules, registered in one place so that main.cpp and
// the test of the whole window (tests/tst_app_steps.cpp) build the same
// pages and steps.
#pragma once

#include <QString>

namespace skg {

class I18n;
class ModuleRegistry;
class Theme;

// Adds every module in its order: within a group, steps of equal order come
// in the order registered here (core/module.h). `manualUrl` is where Home's
// first steps send a new user to read on.
void registerModules(ModuleRegistry &modules, I18n *i18n, Theme *theme,
                     const QString &manualUrl);

} // namespace skg
