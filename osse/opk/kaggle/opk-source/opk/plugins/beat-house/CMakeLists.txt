# Beat House - port of the BeatHouse drum engine (E:\VST PLUGINS\BeatHouse).
#
# beat_house_engine is the JUCE-free DrumEngine package (vendored verbatim,
# see src/beathouse) plus the transport-synced DrumScheduler from the desktop
# app. The OPK instrument wraps it with procedural percussion voices.
add_library(beat_house_engine STATIC
  src/beathouse/Pads.cpp
  src/beathouse/GrooveEngine.cpp
  src/beathouse/StepSequencer.cpp
  src/beathouse/DrumSessionPlayer.cpp
  src/beathouse/DrumClip.cpp
  src/beathouse/ChopSlicer.cpp
  src/beathouse/MuteGroup.cpp
  src/beathouse/MpcPadBank.cpp
  src/beathouse/Core/DrumScheduler.cpp)
target_include_directories(beat_house_engine PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/beathouse")
target_compile_features(beat_house_engine PUBLIC cxx_std_20)

opk_add_vst3_plugin(opk_beat-house
  NAME "Beat House"
  ENTRY "${CMAKE_CURRENT_SOURCE_DIR}/vst3/BeatHouseVst3.cpp"
  INCLUDES
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/generated")
target_link_libraries(opk_beat-house PRIVATE beat_house_engine)

# Host-free tests (Catch2 is fetched by the top-level CMakeLists).
add_executable(opk_beat_house_tests src/BeatHousePluginTests.cpp)
target_link_libraries(opk_beat_house_tests PRIVATE
  opk_core
  beat_house_engine
  Catch2::Catch2WithMain)
target_include_directories(opk_beat_house_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
  "${CMAKE_CURRENT_SOURCE_DIR}/generated")
opk_apply_warnings(opk_beat_house_tests)

list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")
include(Catch)
catch_discover_tests(opk_beat_house_tests)
