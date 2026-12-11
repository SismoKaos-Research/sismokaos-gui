# The API: the application's logic and state as services, reachable as C++
# (by the Qt window) and as JSON through one dispatcher (by skg-core, the
# tests, and any later front end). No Widgets here or below: the root
# CMakeLists checks (cmake/NoWidgets.cmake). See docs/API.md.
qt_add_library(skg_api STATIC
  json.cpp        json.h
  dispatcher.cpp  dispatcher.h
  convert.cpp     convert.h
  rpc.cpp         rpc.h
  service.cpp     service.h
  backend.cpp     backend.h
  jobsservice.cpp jobsservice.h
  studyservice.cpp studyservice.h
  casesservice.cpp casesservice.h
  runsservice.cpp runsservice.h
  catalogservice.cpp catalogservice.h
  mapservice.cpp  mapservice.h
  indicatorsservice.cpp indicatorsservice.h
  tdvmsservice.cpp tdvmsservice.h
  featuresservice.cpp featuresservice.h
  classificationservice.cpp classificationservice.h
  compareservice.cpp compareservice.h
  homeservice.cpp homeservice.h
  settingsservice.cpp settingsservice.h
  earlywarningservice.cpp earlywarningservice.h
  language.cpp    language.h
)
target_include_directories(skg_api PUBLIC ${CMAKE_SOURCE_DIR}/src)
# Qt's own translations (the standard buttons, the file dialog) for the
# languages of the application, embedded at :/qt-i18n/ so that every package
# has them without a deployment step: macdeployqt copies none, windeployqt
# renames them. A Qt without the file gives a build whose standard buttons
# stay English, and says so here.
file(GLOB SKG_APP_TS CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/translations/sismokaos-gui_*.ts)
# Where this Qt keeps them: asked of Qt itself (qtpaths, else qmake), which
# knows better than the prefix CMake found the packages under.
set(SKG_QT_TRANSLATIONS "")
foreach(tool Qt6::qtpaths Qt6::qmake)
  if(NOT SKG_QT_TRANSLATIONS AND TARGET ${tool})
    get_target_property(tool_path ${tool} IMPORTED_LOCATION)
    if(tool_path)
      execute_process(COMMAND "${tool_path}" -query QT_INSTALL_TRANSLATIONS
        OUTPUT_VARIABLE SKG_QT_TRANSLATIONS OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET)
    endif()
  endif()
endforeach()
if(NOT SKG_QT_TRANSLATIONS OR NOT IS_DIRECTORY "${SKG_QT_TRANSLATIONS}")
  set(SKG_QT_TRANSLATIONS "${QT6_INSTALL_PREFIX}/${QT6_INSTALL_TRANSLATIONS}")
endif()
file(TO_CMAKE_PATH "${SKG_QT_TRANSLATIONS}" SKG_QT_TRANSLATIONS)
set(SKG_QT_QM "")
foreach(ts IN LISTS SKG_APP_TS)
  get_filename_component(ts_name ${ts} NAME_WE)            # sismokaos-gui_tr
  string(REGEX REPLACE "^.*_" "" ts_lang "${ts_name}")     # tr
  if(ts_lang STREQUAL "en")
    continue()
  endif()
  set(qm "${SKG_QT_TRANSLATIONS}/qtbase_${ts_lang}.qm")
  if(EXISTS "${qm}")
    file(COPY "${qm}" DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/qt-i18n")
    list(APPEND SKG_QT_QM "${CMAKE_CURRENT_BINARY_DIR}/qt-i18n/qtbase_${ts_lang}.qm")
    message(STATUS "Qt's own '${ts_lang}' translation: embedded from ${qm}")
  else()
    message(WARNING "Qt's own '${ts_lang}' translation was not found at ${qm}: "
                    "the standard buttons stay English unless the Qt at run time has it")
  endif()
endforeach()
if(SKG_QT_QM)
  qt_add_resources(skg_api "qt_i18n" PREFIX "/qt-i18n"
    BASE "${CMAKE_CURRENT_BINARY_DIR}/qt-i18n" FILES ${SKG_QT_QM})
endif()
target_link_libraries(skg_api PUBLIC Qt6::Core Qt6::Gui Qt6::Svg Qt6::Network skg_jobs skg_tools skg_study skg_ayzek
                              PRIVATE skg_warnings)
# What the diagnostics (app.diagnostics) say the build was.
target_compile_definitions(skg_api PRIVATE SKG_BUILD_TYPE="${CMAKE_BUILD_TYPE}")
list(APPEND SKG_TRANSLATED_TARGETS skg_api)
set(SKG_TRANSLATED_TARGETS ${SKG_TRANSLATED_TARGETS} PARENT_SCOPE)
