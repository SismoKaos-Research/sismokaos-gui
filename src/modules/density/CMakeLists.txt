qt_add_library(skg_mod_density STATIC
  densitymodule.cpp densitymodule.h
  legend.cpp        legend.h
  selection.cpp     selection.h
)
target_link_libraries(skg_mod_density PUBLIC skg_core skg_density skg_studyui skg_mod_analysis PRIVATE skg_warnings)
list(APPEND SKG_MODULE_TARGETS skg_mod_density)
list(APPEND SKG_TRANSLATED_TARGETS skg_mod_density)
set(SKG_MODULE_TARGETS ${SKG_MODULE_TARGETS} PARENT_SCOPE)
set(SKG_TRANSLATED_TARGETS ${SKG_TRANSLATED_TARGETS} PARENT_SCOPE)
