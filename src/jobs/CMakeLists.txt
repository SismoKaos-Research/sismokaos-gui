# The jobs themselves (no Widgets, so the API and a headless host can run
# them) and, apart, the panel that shows them in the window.
qt_add_library(skg_jobs STATIC
  progress.cpp   progress.h
  job.cpp        job.h
  processjob.cpp processjob.h
  taskjob.cpp    taskjob.h
  jobmodel.cpp   jobmodel.h
)
target_include_directories(skg_jobs PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(skg_jobs PUBLIC Qt6::Core Qt6::Gui PRIVATE skg_warnings)

qt_add_library(skg_jobsui STATIC
  jobspanel.cpp  jobspanel.h
)
target_link_libraries(skg_jobsui PUBLIC skg_jobs Qt6::Widgets PRIVATE skg_warnings)

list(APPEND SKG_TRANSLATED_TARGETS skg_jobs skg_jobsui)
set(SKG_TRANSLATED_TARGETS ${SKG_TRANSLATED_TARGETS} PARENT_SCOPE)
