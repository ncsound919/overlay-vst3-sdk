# SmokinMelody - port of the JUCE plugin E:\VST PLUGINS\SmokinMelody.
#
# The JUCE-free engine in src/smokin is the original core copied verbatim
# (harmony generator, strain blend, arranger, music theory, SMF writer). The
# plugin shell in src/SmokinmelodyPlugin.h re-expresses the JUCE processor on
# opk::Plugin; the WebView editor becomes the declarative surface.json.

set(SMOKINMELODY_ENGINE_SOURCES
  src/smokin/arrange/arranger.cpp
  src/smokin/common/rng.cpp
  src/smokin/harmony/agents.cpp
  src/smokin/harmony/blend.cpp
  src/smokin/harmony/coherence.cpp
  src/smokin/harmony/generator.cpp
  src/smokin/harmony/reharmonize.cpp
  src/smokin/harmony/song.cpp
  src/smokin/harmony/strain.cpp
  src/smokin/midi/midi.cpp
  src/smokin/music/arrangement.cpp
  src/smokin/music/arrangement_style.cpp
  src/smokin/music/chord.cpp
  src/smokin/music/form.cpp
  src/smokin/music/jazz.cpp
  src/smokin/music/key.cpp
  src/smokin/music/motif.cpp
  src/smokin/music/performance.cpp
  src/smokin/music/pitch.cpp
  src/smokin/music/progression.cpp
  src/smokin/music/progression_profile.cpp
  src/smokin/music/serialization.cpp
  src/smokin/music/style.cpp
  src/smokin/music/syncopation.cpp
  src/smokin/music/theory.cpp
  src/smokin/music/voicing.cpp)

opk_add_vst3_plugin(opk_smokinmelody
  NAME "SmokinMelody"
  ENTRY "${CMAKE_CURRENT_SOURCE_DIR}/vst3/SmokinmelodyVst3.cpp"
  INCLUDES
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/generated")

target_sources(opk_smokinmelody PRIVATE ${SMOKINMELODY_ENGINE_SOURCES})
if(MSVC)
  # The plugin header pulls the whole engine plus the generated schema into one
  # TU; 32-bit cl needs a bigger internal heap for it.
  target_compile_options(opk_smokinmelody PRIVATE /Zm2000)
endif()

# Host-free tests (Catch2 is fetched by the top-level CMakeLists).
add_executable(opk_smokinmelody_tests
  src/SmokinmelodyPluginTests.cpp
  src/mixer/MixerTests.cpp
  ${SMOKINMELODY_ENGINE_SOURCES})
target_link_libraries(opk_smokinmelody_tests PRIVATE
  opk_core
  Catch2::Catch2WithMain)
target_include_directories(opk_smokinmelody_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
  "${CMAKE_CURRENT_SOURCE_DIR}/generated")
opk_apply_warnings(opk_smokinmelody_tests)
if(MSVC)
  target_compile_options(opk_smokinmelody_tests PRIVATE /Zm2000)
endif()

list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")
include(Catch)
catch_discover_tests(opk_smokinmelody_tests)
