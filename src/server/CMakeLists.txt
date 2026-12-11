# skg-core: the application without its window, as a program another front
# end starts and talks to with JSON-RPC over stdin and stdout (api/rpc.h).
# Built and tested, not packaged yet. See docs/API.md.
qt_add_executable(skg-core main.cpp)
target_link_libraries(skg-core PRIVATE skg_api Qt6::Gui skg_warnings)
target_compile_definitions(skg-core PRIVATE
  SKG_VERSION="${PROJECT_VERSION}${SKG_VERSION_SUFFIX}")

# docs/api.d.ts (the API as TypeScript, for a front end written in it) and
# docs/api-reference.md (the same for people): `cmake --build build --target
# api_docs` writes both again; tst_api_core fails while either differs from
# what the services declare.
add_custom_target(api_docs
  COMMAND skg-core --typescript --output ${CMAKE_SOURCE_DIR}/docs/api.d.ts
  COMMAND skg-core --markdown --output ${CMAKE_SOURCE_DIR}/docs/api-reference.md
  DEPENDS skg-core
  COMMENT "Writing docs/api.d.ts and docs/api-reference.md"
  VERBATIM)
