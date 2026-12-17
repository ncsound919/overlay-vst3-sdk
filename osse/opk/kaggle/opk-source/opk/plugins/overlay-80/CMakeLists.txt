# Overlay 80 DSP: the JUCE-free engine headers and sources adopted from the
# source plugin, shared by the VST3 target and the host-free tests.
file(GLOB_RECURSE OVERLAY80_DSP_SOURCES CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/src/dsp/*.cpp")

add_library(overlay80_dsp STATIC ${OVERLAY80_DSP_SOURCES})
target_include_directories(overlay80_dsp PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
  "${CMAKE_CURRENT_SOURCE_DIR}/generated")
target_link_libraries(overlay80_dsp PUBLIC opk_core)
target_compile_features(overlay80_dsp PUBLIC cxx_std_20)
opk_apply_warnings(overlay80_dsp)

opk_add_vst3_plugin(opk_overlay-80
  NAME "Overlay 80"
  ENTRY "${CMAKE_CURRENT_SOURCE_DIR}/vst3/Overlay80Vst3.cpp"
  INCLUDES
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/generated")
target_link_libraries(opk_overlay-80 PRIVATE overlay80_dsp)

# Host-free tests (Catch2 is fetched by the top-level CMakeLists).
add_executable(opk_overlay_80_tests src/Overlay80PluginTests.cpp)
target_link_libraries(opk_overlay_80_tests PRIVATE
  overlay80_dsp
  Catch2::Catch2WithMain)
opk_apply_warnings(opk_overlay_80_tests)

list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")
include(Catch)
catch_discover_tests(opk_overlay_80_tests)
