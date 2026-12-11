qt_add_library(skg_mod_analysis STATIC
  analysismodule.cpp analysismodule.h
  catalogstep.cpp    catalogstep.h
  figuresstep.cpp    figuresstep.h
  figureview.cpp     figureview.h
  catalogpane.cpp    catalogpane.h
  labelspane.cpp     labelspane.h
  figurespane.cpp    figurespane.h
  gridpane.cpp       gridpane.h
  regionspane.cpp    regionspane.h
)
target_link_libraries(skg_mod_analysis PUBLIC skg_core skg_analysis skg_cbi skg_study skg_studyui skg_jobs skg_api skg_mod_features PRIVATE skg_warnings)
list(APPEND SKG_MODULE_TARGETS skg_mod_analysis)
list(APPEND SKG_TRANSLATED_TARGETS skg_mod_analysis)
set(SKG_MODULE_TARGETS ${SKG_MODULE_TARGETS} PARENT_SCOPE)
set(SKG_TRANSLATED_TARGETS ${SKG_TRANSLATED_TARGETS} PARENT_SCOPE)
