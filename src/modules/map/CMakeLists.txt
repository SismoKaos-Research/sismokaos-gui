qt_add_library(skg_mod_map STATIC
  mapdata.cpp  mapdata.h
  quakemap.cpp quakemap.h
  mappage.cpp  mappage.h
  stationinfo.cpp stationinfo.h
)
target_link_libraries(skg_mod_map PUBLIC skg_core skg_study skg_studyui skg_tdvms skg_jobs skg_analysis skg_cbi PRIVATE skg_warnings)
list(APPEND SKG_MODULE_TARGETS skg_mod_map)
list(APPEND SKG_TRANSLATED_TARGETS skg_mod_map)
set(SKG_MODULE_TARGETS ${SKG_MODULE_TARGETS} PARENT_SCOPE)
set(SKG_TRANSLATED_TARGETS ${SKG_TRANSLATED_TARGETS} PARENT_SCOPE)
