# VE-1 Vinyl: OPK plugin wrapping the JUCE-free vinyl engine from VE-1.

set(OPK_VE1_VINYL_DIR
  "${CMAKE_CURRENT_SOURCE_DIR}/../../../../VE-1/vinyl-engine"
  CACHE PATH "Path to the VE-1 vinyl-engine source tree")

if(NOT EXISTS "${OPK_VE1_VINYL_DIR}/include/vinyl/transport/PlaybackPhase.h")
  message(FATAL_ERROR
    "OPK: vinyl engine not found at OPK_VE1_VINYL_DIR='${OPK_VE1_VINYL_DIR}'.\n"
    "Pass -DOPK_VE1_VINYL_DIR=<path to VE-1/vinyl-engine>.")
endif()

# Engine core: header-only subsystems plus the compiled tracing solver.
add_library(ve1_vinyl_core STATIC
  "${OPK_VE1_VINYL_DIR}/src/tracing/TracingSolver.cpp")
target_include_directories(ve1_vinyl_core PUBLIC
  "${OPK_VE1_VINYL_DIR}/include")

opk_add_vst3_plugin(opk_ve-1-vinyl
  NAME "VE-1 Vinyl"
  ENTRY "${CMAKE_CURRENT_SOURCE_DIR}/vst3/Ve1VinylVst3.cpp"
  INCLUDES
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/generated")
target_link_libraries(opk_ve-1-vinyl PRIVATE ve1_vinyl_core)

# Host-free tests (Catch2 is fetched by the top-level CMakeLists).
add_executable(opk_ve1_vinyl_tests src/Ve1VinylPluginTests.cpp)
target_link_libraries(opk_ve1_vinyl_tests PRIVATE
  opk_core
  ve1_vinyl_core
  Catch2::Catch2WithMain)
target_include_directories(opk_ve1_vinyl_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
  "${CMAKE_CURRENT_SOURCE_DIR}/generated")
opk_apply_warnings(opk_ve1_vinyl_tests)

list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")
include(Catch)
catch_discover_tests(opk_ve1_vinyl_tests)
