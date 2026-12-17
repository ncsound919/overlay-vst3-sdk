# DrumCore - port of the JUCE plugin DrumCore (E:\VST PLUGINS\DrumCore).
#
# drumcore_core is DrumCore's JUCE-free DSP core (voice renderers, patch model,
# factory presets, WAV/sample loading), copied verbatim from
# source/core under src/drumcore (see PROVENANCE.md). The OPK plugin shell in
# src/DrumcorePlugin.h drives it through the realtime player in
# src/drumcore/DrumKitEngine.h.

add_library(drumcore_core STATIC
  src/drumcore/dmath.cpp
  src/drumcore/rng.cpp
  src/drumcore/json.cpp
  src/drumcore/wav.cpp
  src/drumcore/dsp.cpp
  src/drumcore/spec.cpp
  src/drumcore/voices.cpp
  src/drumcore/samples.cpp
  src/drumcore/presets.cpp)
target_include_directories(drumcore_core PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/src/drumcore")
target_compile_features(drumcore_core PUBLIC cxx_std_20)
opk_apply_warnings(drumcore_core)
if(MSVC)
  # Same as the upstream core build (fopen/getenv in the verbatim sources).
  target_compile_definitions(drumcore_core PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()

opk_add_vst3_plugin(opk_drumcore
  NAME "DrumCore"
  ENTRY "${CMAKE_CURRENT_SOURCE_DIR}/vst3/DrumcoreVst3.cpp"
  INCLUDES
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/generated")
target_link_libraries(opk_drumcore PRIVATE drumcore_core)

# Host-free tests (Catch2 is fetched by the top-level CMakeLists).
add_executable(opk_drumcore_tests src/DrumcorePluginTests.cpp)
target_link_libraries(opk_drumcore_tests PRIVATE
  opk_core
  drumcore_core
  Catch2::Catch2WithMain)
target_include_directories(opk_drumcore_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
  "${CMAKE_CURRENT_SOURCE_DIR}/generated")
opk_apply_warnings(opk_drumcore_tests)

list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")
include(Catch)
catch_discover_tests(opk_drumcore_tests)
