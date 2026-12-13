# KR-106: OPK synth plugin wrapping the Ultramaster KR-106 (Juno-106) DSP.

set(OPK_KR106_DIR
  "${CMAKE_CURRENT_SOURCE_DIR}/../../../../ultramaster_kr106"
  CACHE PATH "Path to the ultramaster_kr106 source tree")

if(NOT EXISTS "${OPK_KR106_DIR}/Source/DSP/KR106_DSP.h")
  message(FATAL_ERROR
    "OPK: KR-106 engine not found at OPK_KR106_DIR='${OPK_KR106_DIR}'.\n"
    "Pass -DOPK_KR106_DIR=<path to ultramaster_kr106>.")
endif()

add_library(kr106_engine INTERFACE)
target_include_directories(kr106_engine INTERFACE "${OPK_KR106_DIR}/Source/DSP")
target_compile_definitions(kr106_engine INTERFACE _USE_MATH_DEFINES)

opk_add_vst3_plugin(opk_kr106
  NAME "KR-106"
  ENTRY "${CMAKE_CURRENT_SOURCE_DIR}/vst3/Kr106Vst3.cpp"
  INCLUDES
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/generated")
target_link_libraries(opk_kr106 PRIVATE kr106_engine)

# Host-free tests (Catch2 is fetched by the top-level CMakeLists).
add_executable(opk_kr106_tests src/Kr106PluginTests.cpp)
target_link_libraries(opk_kr106_tests PRIVATE
  opk_core
  kr106_engine
  Catch2::Catch2WithMain)
target_include_directories(opk_kr106_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
  "${CMAKE_CURRENT_SOURCE_DIR}/generated")
opk_apply_warnings(opk_kr106_tests)

list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")
include(Catch)
catch_discover_tests(opk_kr106_tests)
