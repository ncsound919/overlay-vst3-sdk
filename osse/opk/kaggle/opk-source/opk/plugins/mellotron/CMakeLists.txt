# Mellotron - port of the JUCE plugin at E:\VST PLUGINS\Mellotron\plugin.
# The engine is JUCE-free under src/mellotron/; the plugin shell implements
# opk::Plugin in MellotronPlugin.{h,cpp}. Samples are loaded from files at
# runtime (no binary resources), see README.md.

set(MELLOTRON_SOURCES
  "${CMAKE_CURRENT_SOURCE_DIR}/src/MellotronPlugin.cpp")

opk_add_vst3_plugin(opk_mellotron
  NAME "Mellotron"
  ENTRY "${CMAKE_CURRENT_SOURCE_DIR}/vst3/MellotronVst3.cpp"
  INCLUDES
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/generated")

target_sources(opk_mellotron PRIVATE ${MELLOTRON_SOURCES})

# Host-free tests (Catch2 is fetched by the top-level CMakeLists).
add_executable(opk_mellotron_tests
  src/MellotronPluginTests.cpp
  ${MELLOTRON_SOURCES})
target_link_libraries(opk_mellotron_tests PRIVATE
  opk_core
  Catch2::Catch2WithMain)
target_include_directories(opk_mellotron_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
  "${CMAKE_CURRENT_SOURCE_DIR}/generated")
opk_apply_warnings(opk_mellotron_tests)

list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")
include(Catch)
catch_discover_tests(opk_mellotron_tests)
