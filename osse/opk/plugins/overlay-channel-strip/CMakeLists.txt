# SuperComp dynamics engine (adopted from the user's SuperComp project).
file(GLOB_RECURSE SUPERCOMP_SOURCES CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/src/supercomp/*.cpp")
add_library(overlay_strip_supercomp STATIC ${SUPERCOMP_SOURCES})
target_include_directories(overlay_strip_supercomp PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(overlay_strip_supercomp PUBLIC cxx_std_20)

# Supa Level spectral engine (absorbed from the standalone plugin).
file(GLOB_RECURSE STRIP_SUPALEVEL_SOURCES CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/src/supalevel/*.cpp")
add_library(overlay_strip_supalevel STATIC ${STRIP_SUPALEVEL_SOURCES})
target_include_directories(overlay_strip_supalevel PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(overlay_strip_supalevel PUBLIC cxx_std_20)

# Vocal-grade extras ported from Vocal Prep (analyzer, resonance suppressor,
# rider, Smart policy, hardware EQ laws).
file(GLOB_RECURSE STRIP_VOCAL_SOURCES CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/src/vocal/*.cpp")
add_library(overlay_strip_vocal STATIC ${STRIP_VOCAL_SOURCES})
target_include_directories(overlay_strip_vocal PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(overlay_strip_vocal PUBLIC cxx_std_20)

opk_add_vst3_plugin(opk_overlay-channel-strip
  NAME "Overlay Channel Strip"
  ENTRY "${CMAKE_CURRENT_SOURCE_DIR}/vst3/OverlayChannelStripVst3.cpp"
  INCLUDES
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/generated")
target_link_libraries(opk_overlay-channel-strip PRIVATE
  overlay_strip_supercomp
  overlay_strip_supalevel
  overlay_strip_vocal)

# Host-free tests (Catch2 is fetched by the top-level CMakeLists).
add_executable(opk_overlay_channel_strip_tests src/OverlayChannelStripPluginTests.cpp)
target_link_libraries(opk_overlay_channel_strip_tests PRIVATE
  opk_core
  overlay_strip_supercomp
  overlay_strip_supalevel
  overlay_strip_vocal
  Catch2::Catch2WithMain)
target_include_directories(opk_overlay_channel_strip_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
  "${CMAKE_CURRENT_SOURCE_DIR}/generated")
opk_apply_warnings(opk_overlay_channel_strip_tests)
# The plugin object holds two SuperComp model banks, the Supa engine and the
# analyzer; tests that hold one on the stack need more than the 1 MB default.
if(MSVC)
  target_link_options(opk_overlay_channel_strip_tests PRIVATE /STACK:16777216)
endif()

list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")
include(Catch)
catch_discover_tests(opk_overlay_channel_strip_tests)
