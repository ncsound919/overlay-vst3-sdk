# Chord Studio Rompler - port of the JUCE Rompler VST3 from
# E:\VST PLUGINS\chord-studio-rompler. The standalone target, the DX7 factory
# ROM tests and the drum assets stay with the original project; this port is the
# Rompler plugin (engine + chord engine + web UI surface).

set(ROMPLER_SOURCES
  "${CMAKE_CURRENT_SOURCE_DIR}/src/ChordStudioRomplerPlugin.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/rompler/BandCoordinator.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/rompler/ChordProgression.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/rompler/GrainCloud.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/rompler/PackLibrary.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/rompler/RomplerSynthesiser.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/rompler/SampleAnalysis.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/rompler/SamplePlayerVoice.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/rompler/SampleSource.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/rompler/StretchStage.cpp")

opk_add_vst3_plugin(opk_chord-studio-rompler
  NAME "Chord Studio Rompler"
  ENTRY "${CMAKE_CURRENT_SOURCE_DIR}/vst3/ChordStudioRomplerVst3.cpp"
  INCLUDES
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/generated"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/rompler/third_party")

target_sources(opk_chord-studio-rompler PRIVATE ${ROMPLER_SOURCES})
target_link_libraries(opk_chord-studio-rompler PRIVATE opk_analog)

# Host-free tests (Catch2 is fetched by the top-level CMakeLists).
add_executable(opk_chord_studio_rompler_tests
  src/ChordStudioRomplerPluginTests.cpp
  ${ROMPLER_SOURCES})
target_link_libraries(opk_chord_studio_rompler_tests PRIVATE
  opk_core
  opk_analog
  Catch2::Catch2WithMain)
target_include_directories(opk_chord_studio_rompler_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
  "${CMAKE_CURRENT_SOURCE_DIR}/generated"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/rompler/third_party")
opk_apply_warnings(opk_chord_studio_rompler_tests)

list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")
include(Catch)
catch_discover_tests(opk_chord_studio_rompler_tests)
