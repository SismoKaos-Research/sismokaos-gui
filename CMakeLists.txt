cmake_minimum_required(VERSION 3.21)
project(sismokaos-gui VERSION 0.4.0 LANGUAGES C CXX)
# A pre-release build names itself, e.g. -DSKG_VERSION_SUFFIX=-beta.1 gives
# 0.4.0-beta.1; the release workflow takes it from the tag.
set(SKG_VERSION_SUFFIX "" CACHE STRING "Appended to the version the application reports")

# The chaos features are O(n^2) per window; an unoptimised build is 10x slower.
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(Qt6 6.5 REQUIRED COMPONENTS Core Gui Widgets Network Svg LinguistTools)
qt_standard_project_setup(I18N_TRANSLATED_LANGUAGES tr en)

add_library(skg_warnings INTERFACE)
target_compile_options(skg_warnings INTERFACE
  $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic>
  $<$<CXX_COMPILER_ID:MSVC>:/W4>)

# Layered libraries, each in its own directory with its own CMakeLists.txt:
#   jobs    running external tools, progress, the jobs table and panel
#   tools   where the sismokaos/sfc/tdvms executables are and how to call them
#   tdvms   the C++ port of tdvms-pull (campaign ledger, portal, mail, fetch)
#   fx      the C++ port of sismokaos-cli / Sismokaos-featureExtract (features)
#   analysis the SCAP port: catalogs, faults, labelling, figures
#   sfc     the classification port (XGBoost, libsvm, own MLP)
#   ayzek   the launcher logic for the bundled ayzek (not a port; third_party/)
#   cbi     the catalog-based indicators port
#   density the SYAS density maps port (Haritalandirma)
#   study   studies: cases, recipes, the layout of runs, the comparison
#   api     the logic and state of the work as services, reachable as C++
#           and as JSON (docs/API.md); no Widgets at or below it
#   server  skg-core, the headless host of the API (JSON-RPC over stdio)
#   core    the Module interface, AppContext, registry, language switching
#   modules/<name>  one GUI module (a tab) per directory
#   app     the main window and main()
add_subdirectory(third_party)
add_subdirectory(src/text)
add_subdirectory(src/jobs)
add_subdirectory(src/tools)
add_subdirectory(src/tdvms)
add_subdirectory(src/fx)
add_subdirectory(src/analysis)
add_subdirectory(src/sfc)
add_subdirectory(src/ayzek)
add_subdirectory(src/cbi)
add_subdirectory(src/density)
add_subdirectory(src/study)
add_subdirectory(src/api)
add_subdirectory(src/server)
add_subdirectory(src/core)
add_subdirectory(src/studyui)
add_subdirectory(src/modules)
add_subdirectory(src/app)

# Translations: `cmake --build build --target update_translations` refreshes
# the .ts files from every target below; the .qm files are embedded at :/i18n/.
qt_add_translations(TARGETS sismokaos-gui ${SKG_TRANSLATED_TARGETS}
  TS_FILE_BASE sismokaos-gui
  TS_FILE_DIR translations
  RESOURCE_PREFIX "/i18n")

install(TARGETS sismokaos-gui RUNTIME DESTINATION bin BUNDLE DESTINATION .)
# The licence travels with every package: here for Linux (and the AppImage),
# in Contents/Resources on macOS (src/app/CMakeLists.txt), as LICENSE.txt in
# the Windows zip (release.yml).
if(UNIX AND NOT APPLE)
  install(FILES LICENSE DESTINATION share/doc/sismokaos-gui)
endif()
# The fault data files (data/faults) carry their own licences (CC BY 4.0 and
# CC BY-SA 4.0), so they ship as files beside the program, never as Qt
# resources: share/sismokaos-gui/data here for Linux (and the AppImage),
# Contents/Resources/data on macOS and data\ beside the executable on Windows
# (src/app/CMakeLists.txt). cbi::dataDirs() looks in those places;
# packaging/check_package.sh fails a package that lacks them.
if(UNIX AND NOT APPLE)
  install(DIRECTORY data/faults/ DESTINATION share/sismokaos-gui/data)
endif()

enable_testing()
add_subdirectory(tests)

# The API and its headless host link no Widgets (docs/API.md).
include(cmake/NoWidgets.cmake)
skg_check_no_widgets(skg_api skg-core)
