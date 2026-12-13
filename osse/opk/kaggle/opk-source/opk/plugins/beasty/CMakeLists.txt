# Beasty: OPK synth plugin wrapping the Beasty DSP engine.

set(OPK_BEASTY_DIR
  "${CMAKE_CURRENT_SOURCE_DIR}/../../../../beasty"
  CACHE PATH "Path to the Beasty source tree")

if(NOT EXISTS "${OPK_BEASTY_DIR}/plugin/Source/Dsp.h")
  message(FATAL_ERROR
    "OPK: Beasty engine not found at OPK_BEASTY_DIR='${OPK_BEASTY_DIR}'.\n"
    "Pass -DOPK_BEASTY_DIR=<path to beasty>.")
endif()

add_library(beasty_engine INTERFACE)
target_include_directories(beasty_engine INTERFACE "${OPK_BEASTY_DIR}/plugin/Source")
target_link_libraries(beasty_engine INTERFACE opk_analog)

opk_add_vst3_plugin(opk_beasty
  NAME "Beasty"
  ENTRY "${CMAKE_CURRENT_SOURCE_DIR}/vst3/BeastyVst3.cpp"
  INCLUDES
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/generated")
target_link_libraries(opk_beasty PRIVATE beasty_engine)

# Host-free tests (Catch2 is fetched by the top-level CMakeLists).
add_executable(opk_beasty_tests src/BeastyPluginTests.cpp)
target_link_libraries(opk_beasty_tests PRIVATE
  opk_core
  beasty_engine
  Catch2::Catch2WithMain)
target_include_directories(opk_beasty_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
  "${CMAKE_CURRENT_SOURCE_DIR}/generated")
opk_apply_warnings(opk_beasty_tests)

list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")
include(Catch)
catch_discover_tests(opk_beasty_tests)
