# Temporal Delay: OPK plugin wrapping Temporal-Delay's DelayEngine.

set(OPK_TEMPORAL_DELAY_DIR
  "${CMAKE_CURRENT_SOURCE_DIR}/../../../../Temporal-Delay/source/temporal-delay"
  CACHE PATH "Path to Temporal-Delay/source/temporal-delay")

if(NOT EXISTS "${OPK_TEMPORAL_DELAY_DIR}/Source/Dsp/DelayEngine.h")
  message(FATAL_ERROR
    "OPK: Temporal Delay engine not found at OPK_TEMPORAL_DELAY_DIR='${OPK_TEMPORAL_DELAY_DIR}'.")
endif()

add_library(temporal_delay_engine INTERFACE)
target_include_directories(temporal_delay_engine INTERFACE
  "${OPK_TEMPORAL_DELAY_DIR}/Source/Dsp")
target_link_libraries(temporal_delay_engine INTERFACE opk_core)

# The local src/Csdsp.h shadows the engine's JUCE-based dependency.
opk_add_vst3_plugin(opk_temporal-delay
  NAME "Temporal Delay"
  ENTRY "${CMAKE_CURRENT_SOURCE_DIR}/vst3/TemporalDelayVst3.cpp"
  INCLUDES
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/generated")
target_link_libraries(opk_temporal-delay PRIVATE temporal_delay_engine)

add_executable(opk_temporal_delay_tests src/TemporalDelayPluginTests.cpp)
target_link_libraries(opk_temporal_delay_tests PRIVATE
  opk_core
  temporal_delay_engine
  Catch2::Catch2WithMain)
target_include_directories(opk_temporal_delay_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
  "${CMAKE_CURRENT_SOURCE_DIR}/generated")
opk_apply_warnings(opk_temporal_delay_tests)

list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")
include(Catch)
catch_discover_tests(opk_temporal_delay_tests)
