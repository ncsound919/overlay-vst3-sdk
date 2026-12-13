# Ambios Pad: OPK synth plugin wrapping the Ambios PadEngine.

set(OPK_AMBIOS_DIR
  "${CMAKE_CURRENT_SOURCE_DIR}/../../../../Ambios"
  CACHE PATH "Path to the Ambios source tree (PadEngine.h)")

if(NOT EXISTS "${OPK_AMBIOS_DIR}/PadEngine.h")
  message(FATAL_ERROR
    "OPK: Ambios engine not found at OPK_AMBIOS_DIR='${OPK_AMBIOS_DIR}'.\n"
    "Pass -DOPK_AMBIOS_DIR=<path to Ambios>.")
endif()

add_library(ambios_engine INTERFACE)
target_include_directories(ambios_engine INTERFACE "${OPK_AMBIOS_DIR}")

opk_add_vst3_plugin(opk_ambios-pad
  NAME "Ambios Pad"
  ENTRY "${CMAKE_CURRENT_SOURCE_DIR}/vst3/AmbiosPadVst3.cpp"
  INCLUDES
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/generated")
target_link_libraries(opk_ambios-pad PRIVATE ambios_engine)

# Host-free tests (Catch2 is fetched by the top-level CMakeLists).
add_executable(opk_ambios_pad_tests src/AmbiosPadPluginTests.cpp)
target_link_libraries(opk_ambios_pad_tests PRIVATE
  opk_core
  ambios_engine
  Catch2::Catch2WithMain)
target_include_directories(opk_ambios_pad_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
  "${CMAKE_CURRENT_SOURCE_DIR}/generated")
opk_apply_warnings(opk_ambios_pad_tests)

list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")
include(Catch)
catch_discover_tests(opk_ambios_pad_tests)
