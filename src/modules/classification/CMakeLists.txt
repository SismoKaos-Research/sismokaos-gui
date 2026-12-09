qt_add_library(skg_mod_classification STATIC
  classificationmodule.cpp classificationmodule.h
  classificationsteps.cpp  classificationsteps.h
  experimentspane.cpp      experimentspane.h
)
target_link_libraries(skg_mod_classification PUBLIC skg_core skg_sfc skg_study skg_studyui skg_mod_analysis skg_mod_study PRIVATE skg_warnings)
list(APPEND SKG_MODULE_TARGETS skg_mod_classification)
list(APPEND SKG_TRANSLATED_TARGETS skg_mod_classification)
set(SKG_MODULE_TARGETS ${SKG_MODULE_TARGETS} PARENT_SCOPE)
set(SKG_TRANSLATED_TARGETS ${SKG_TRANSLATED_TARGETS} PARENT_SCOPE)
