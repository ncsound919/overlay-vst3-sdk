# Resonance Piano: OPK synth plugin wrapping the Resonance piano engine.

set(OPK_RESONANCE_DIR
  "${CMAKE_CURRENT_SOURCE_DIR}/../../../../resonance/plugin/Source"
  CACHE PATH "Path to resonance/plugin/Source")

if(NOT EXISTS "${OPK_RESONANCE_DIR}/PianoEngine.hpp")
  message(FATAL_ERROR
    "OPK: Resonance engine not found at OPK_RESONANCE_DIR='${OPK_RESONANCE_DIR}'.\n"
    "Pass -DOPK_RESONANCE_DIR=<path to resonance/plugin/Source>.")
endif()

add_library(resonance_engine INTERFACE)
target_include_directories(resonance_engine INTERFACE "${OPK_RESONANCE_DIR}")

opk_add_vst3_plugin(opk_resonance-piano
  NAME "Resonance Piano"
  ENTRY "${CMAKE_CURRENT_SOURCE_DIR}/vst3/ResonancePianoVst3.cpp"
  INCLUDES
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/generated")
target_link_libraries(opk_resonance-piano PRIVATE resonance_engine)

# Host-free tests (Catch2 is fetched by the top-level CMakeLists).
add_executable(opk_resonance_piano_tests src/ResonancePianoPluginTests.cpp)
target_link_libraries(opk_resonance_piano_tests PRIVATE
  opk_core
  resonance_engine
  Catch2::Catch2WithMain)
target_include_directories(opk_resonance_piano_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
  "${CMAKE_CURRENT_SOURCE_DIR}/generated")
opk_apply_warnings(opk_resonance_piano_tests)

list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")
include(Catch)
catch_discover_tests(opk_resonance_piano_tests)
