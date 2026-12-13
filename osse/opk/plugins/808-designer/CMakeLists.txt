# 808 Designer - port of the JUCE plugin E:\VST PLUGINS\808-Designer.
#
# The plugin is one VST3 MODULE built by opk_add_vst3_plugin; the host-free
# tests drive the same opk::Plugin class with Catch2.
opk_add_vst3_plugin(opk_808-designer
  NAME "808 Designer"
  ENTRY "${CMAKE_CURRENT_SOURCE_DIR}/vst3/Designer808Vst3.cpp"
  INCLUDES
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/generated")

# Host-free tests (Catch2 is fetched by the top-level CMakeLists).
add_executable(opk_808_designer_tests src/Drum808PluginTests.cpp)
target_link_libraries(opk_808_designer_tests PRIVATE
  opk_core
  opk_analog
  Catch2::Catch2WithMain)
target_include_directories(opk_808_designer_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
  "${CMAKE_CURRENT_SOURCE_DIR}/generated")
opk_apply_warnings(opk_808_designer_tests)

list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")
include(Catch)
catch_discover_tests(opk_808_designer_tests)
