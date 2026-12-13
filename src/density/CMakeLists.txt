# The SYAS density maps port (Haritalandirma): time windows, counting per
# cell, linear interpolation, the common scale, outputs (.npy, CSV) and the
# colour layer. Library only (QtGui for the layer image, no Widgets); the
# step in src/modules/density drives it.
qt_add_library(skg_density STATIC
  density.cpp     density.h
  triangulate.cpp triangulate.h
  output.cpp
  layer.cpp       layer.h
)
target_include_directories(skg_density PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(skg_density PUBLIC Qt6::Core Qt6::Gui PRIVATE skg_warnings)
# No fused multiply-adds: the grid coordinates and the barycentric weights
# must round as numpy and scipy round them (clang fuses by default).
target_compile_options(skg_density PRIVATE
  $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-ffp-contract=off>)
list(APPEND SKG_TRANSLATED_TARGETS skg_density)
set(SKG_TRANSLATED_TARGETS ${SKG_TRANSLATED_TARGETS} PARENT_SCOPE)
