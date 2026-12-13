# Supa Level spectral engine (copied verbatim from the JUCE plugin; it never
# included JUCE) as a static library shared by the plugin and its tests.
file(GLOB_RECURSE SUPA_LEVEL_DSP_SOURCES CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/src/dsp/*.cpp")
add_library(supa_level_dsp STATIC ${SUPA_LEVEL_DSP_SOURCES})
target_include_directories(supa_level_dsp PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(supa_level_dsp PUBLIC cxx_std_20)
opk_apply_warnings(supa_level_dsp)

opk_add_vst3_plugin(opk_supa-level
  NAME "Supa Level"
  ENTRY "${CMAKE_CURRENT_SOURCE_DIR}/vst3/SupaLevelVst3.cpp"
  INCLUDES
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/generated")
target_link_libraries(opk_supa-level PRIVATE supa_level_dsp)

# Host-free tests (Catch2 is fetched by the top-level CMakeLists).
add_executable(opk_supa_level_tests src/SupaLevelPluginTests.cpp)
target_link_libraries(opk_supa_level_tests PRIVATE
  opk_core
  supa_level_dsp
  Catch2::Catch2WithMain)
target_include_directories(opk_supa_level_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
  "${CMAKE_CURRENT_SOURCE_DIR}/generated")
opk_apply_warnings(opk_supa_level_tests)

list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")
include(Catch)
catch_discover_tests(opk_supa_level_tests)
