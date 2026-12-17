# Supa Level spectral engine (absorbed from the standalone plugin).
file(GLOB_RECURSE MASTER_SUPALEVEL_SOURCES CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/src/supalevel/*.cpp")
add_library(overlay_master_supalevel STATIC ${MASTER_SUPALEVEL_SOURCES})
target_include_directories(overlay_master_supalevel PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(overlay_master_supalevel PUBLIC cxx_std_20)

opk_add_vst3_plugin(opk_overlay-master
  NAME "Overlay Master"
  ENTRY "${CMAKE_CURRENT_SOURCE_DIR}/vst3/OverlayMasterVst3.cpp"
  INCLUDES
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/dsp"
    "${CMAKE_CURRENT_SOURCE_DIR}/generated")
target_link_libraries(opk_overlay-master PRIVATE overlay_master_supalevel)

# Host-free tests (Catch2 is fetched by the top-level CMakeLists).
add_executable(opk_overlay_master_tests
  src/OverlayMasterPluginTests.cpp)
target_link_libraries(opk_overlay_master_tests PRIVATE
  opk_core
  overlay_master_supalevel
  Catch2::Catch2WithMain)
target_include_directories(opk_overlay_master_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/dsp"
  "${CMAKE_CURRENT_SOURCE_DIR}/generated")
opk_apply_warnings(opk_overlay_master_tests)

list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")
include(Catch)
catch_discover_tests(opk_overlay_master_tests)
