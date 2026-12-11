# skg-core: the application without its window, as a program another front
# end starts and talks to with JSON-RPC over stdin and stdout (api/rpc.h).
# Built and tested, not packaged yet. See docs/API.md.
qt_add_executable(skg-core main.cpp)
target_link_libraries(skg-core PRIVATE skg_api Qt6::Gui skg_warnings)
target_compile_definitions(skg-core PRIVATE
  SKG_VERSION="${PROJECT_VERSION}${SKG_VERSION_SUFFIX}")
