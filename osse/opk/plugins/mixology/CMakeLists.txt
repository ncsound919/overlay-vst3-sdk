# Mixology DSP: the plugin's own JUCE-free DSP and assistant engine, ported
# from the JUCE plugin at E:\VST PLUGINS\Mixology (see README.md).
file(GLOB MIXOLOGY_DSP_SOURCES CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/src/mixology/*/*.cpp")
add_library(mixology_dsp STATIC ${MIXOLOGY_DSP_SOURCES})
target_include_directories(mixology_dsp PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/mixology"
  "${CMAKE_CURRENT_SOURCE_DIR}/generated")
target_link_libraries(mixology_dsp PUBLIC opk_core opk_app_host)
target_compile_features(mixology_dsp PUBLIC cxx_std_20)
opk_apply_warnings(mixology_dsp)

opk_add_vst3_plugin(opk_mixology
  NAME "Mixology"
  ENTRY "${CMAKE_CURRENT_SOURCE_DIR}/vst3/MixologyVst3.cpp"
  INCLUDES
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/mixology"
    "${CMAKE_CURRENT_SOURCE_DIR}/generated")
target_link_libraries(opk_mixology PRIVATE mixology_dsp)

# Host-free tests (Catch2 is fetched by the top-level CMakeLists).
add_executable(opk_mixology_tests src/MixologyPluginTests.cpp)
target_link_libraries(opk_mixology_tests PRIVATE
  opk_core
  mixology_dsp
  Catch2::Catch2WithMain)
target_include_directories(opk_mixology_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/mixology"
  "${CMAKE_CURRENT_SOURCE_DIR}/generated")
opk_apply_warnings(opk_mixology_tests)

list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")
include(Catch)
catch_discover_tests(opk_mixology_tests)
