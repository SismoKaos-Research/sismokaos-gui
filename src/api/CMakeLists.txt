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
)
target_include_directories(skg_api PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(skg_api PUBLIC Qt6::Core Qt6::Gui Qt6::Svg skg_jobs skg_tools skg_study skg_ayzek
                              PRIVATE skg_warnings)
list(APPEND SKG_TRANSLATED_TARGETS skg_api)
set(SKG_TRANSLATED_TARGETS ${SKG_TRANSLATED_TARGETS} PARENT_SCOPE)
