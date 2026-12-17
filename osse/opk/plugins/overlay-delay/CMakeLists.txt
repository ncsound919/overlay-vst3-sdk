# ChordSync's OS layer (shared-memory clock) is a separate TU.
set(_delay_extra_sources
  "${CMAKE_CURRENT_SOURCE_DIR}/src/sync/ChordSync.cpp")

# Retired as a standalone plugin: the delay engine ships inside Overlay Space
# (plugins/overlay-space). Only the engine sources and host-free tests remain.

# Host-free tests (Catch2 is fetched by the top-level CMakeLists).
add_executable(opk_overlay_delay_tests
  src/OverlayDelayPluginTests.cpp
  ${_delay_extra_sources})
target_link_libraries(opk_overlay_delay_tests PRIVATE
  opk_core
  Catch2::Catch2WithMain)
target_include_directories(opk_overlay_delay_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/dsp"
  "${CMAKE_CURRENT_SOURCE_DIR}/generated")
opk_apply_warnings(opk_overlay_delay_tests)

list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")
include(Catch)
catch_discover_tests(opk_overlay_delay_tests)
