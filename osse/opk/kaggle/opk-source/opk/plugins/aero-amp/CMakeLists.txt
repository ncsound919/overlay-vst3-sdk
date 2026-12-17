# Aero Amp on OPK. The DSP under src/aero/ is the original JUCE-free DSP
# copied verbatim (see PROVENANCE.md at the opk root).
opk_add_vst3_plugin(opk_aero-amp
  NAME "Aero Amp"
  ENTRY "${CMAKE_CURRENT_SOURCE_DIR}/vst3/AeroAmpVst3.cpp"
  INCLUDES
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/generated")

# Host-free tests (Catch2 is fetched by the top-level CMakeLists).
add_executable(opk_aero_amp_tests src/AeroAmpPluginTests.cpp)
target_link_libraries(opk_aero_amp_tests PRIVATE
  opk_core
  Catch2::Catch2WithMain)
target_include_directories(opk_aero_amp_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
  "${CMAKE_CURRENT_SOURCE_DIR}/generated")
opk_apply_warnings(opk_aero_amp_tests)

list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")
include(Catch)
catch_discover_tests(opk_aero_amp_tests)
