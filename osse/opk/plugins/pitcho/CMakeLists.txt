# ui/dist/ui.html is the single-file PitchO UI (npm run build in ui/: tsc,
# vite, then assemble.mjs inlines the assets).
opk_add_vst3_plugin(opk_pitcho
  NAME "PitchO"
  ENTRY "${CMAKE_CURRENT_SOURCE_DIR}/vst3/PitchoVst3.cpp"
  UI_BUNDLE "${CMAKE_CURRENT_SOURCE_DIR}/ui/dist/ui.html"
  INCLUDES
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/generated")

# Host-free tests (Catch2 is fetched by the top-level CMakeLists).
add_executable(opk_pitcho_tests src/PitchoPluginTests.cpp)
target_link_libraries(opk_pitcho_tests PRIVATE
  opk_core
  Catch2::Catch2WithMain)
target_include_directories(opk_pitcho_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
  "${CMAKE_CURRENT_SOURCE_DIR}/generated")
opk_apply_warnings(opk_pitcho_tests)

list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")
include(Catch)
catch_discover_tests(opk_pitcho_tests)
