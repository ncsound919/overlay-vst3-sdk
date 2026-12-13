opk_add_vst3_plugin(opk_wavechip
  NAME "Wavechip"
  ENTRY "${CMAKE_CURRENT_SOURCE_DIR}/vst3/WavechipVst3.cpp"
  INCLUDES
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/generated")

# JUCE-free DSP vendored from E:\VST PLUGINS\wavechip\native\DSP (see PROVENANCE).
set(WAVECHIP_DSP_SOURCES
  "${CMAKE_CURRENT_SOURCE_DIR}/src/wavechip/ChipCore.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/wavechip/FxRack.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/wavechip/Wavetable.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/wavechip/WavetableVoice.cpp")

target_sources(opk_wavechip PRIVATE ${WAVECHIP_DSP_SOURCES})

# Host-free tests (Catch2 is fetched by the top-level CMakeLists).
add_executable(opk_wavechip_tests
  src/WavechipPluginTests.cpp
  ${WAVECHIP_DSP_SOURCES})
target_link_libraries(opk_wavechip_tests PRIVATE
  opk_core
  Catch2::Catch2WithMain)
target_include_directories(opk_wavechip_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
  "${CMAKE_CURRENT_SOURCE_DIR}/generated")
opk_apply_warnings(opk_wavechip_tests)

list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")
include(Catch)
catch_discover_tests(opk_wavechip_tests)
