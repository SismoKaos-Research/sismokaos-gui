qt_add_library(skg_mod_home STATIC
  homemodule.cpp homemodule.h
)
target_link_libraries(skg_mod_home PUBLIC skg_core skg_study skg_api PRIVATE skg_warnings)
list(APPEND SKG_MODULE_TARGETS skg_mod_home)
list(APPEND SKG_TRANSLATED_TARGETS skg_mod_home)
set(SKG_MODULE_TARGETS ${SKG_MODULE_TARGETS} PARENT_SCOPE)
set(SKG_TRANSLATED_TARGETS ${SKG_TRANSLATED_TARGETS} PARENT_SCOPE)
