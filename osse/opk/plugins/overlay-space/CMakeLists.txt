# Overlay Space: Reverb + Delay in one split-screen plugin. Each engine is
# compiled in its own static library so their generated parameter headers and
# dsp names never meet in one translation unit.

# --- Reverb section ---------------------------------------------------------
set(_space_reverb_sources
  "${CMAKE_CURRENT_SOURCE_DIR}/src/ReverbSection.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/../overlay-reverb/src/dsp/ConvolutionMac.cpp")

set(_space_has_avx2 FALSE)
if(MSVC AND CMAKE_SIZEOF_VOID_P EQUAL 8)
  set(_space_has_avx2 TRUE)
  list(APPEND _space_reverb_sources
    "${CMAKE_CURRENT_SOURCE_DIR}/../overlay-reverb/src/dsp/ConvolutionMacAvx2.cpp")
  set_source_files_properties(
    "${CMAKE_CURRENT_SOURCE_DIR}/../overlay-reverb/src/dsp/ConvolutionMacAvx2.cpp"
    PROPERTIES COMPILE_OPTIONS "/arch:AVX2")
endif()

add_library(space_reverb_section STATIC ${_space_reverb_sources})
target_include_directories(space_reverb_section PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_include_directories(space_reverb_section PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/src/reverb"
  "${CMAKE_CURRENT_SOURCE_DIR}/../overlay-reverb/src")
target_link_libraries(space_reverb_section PUBLIC opk_core)
target_compile_features(space_reverb_section PUBLIC cxx_std_20)
opk_apply_warnings(space_reverb_section)
if(_space_has_avx2)
  target_compile_definitions(space_reverb_section PRIVATE OVERLAY_HAVE_AVX2=1)
endif()

# --- Delay section ----------------------------------------------------------
add_library(space_delay_section STATIC
  "${CMAKE_CURRENT_SOURCE_DIR}/src/DelaySection.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/../overlay-delay/src/sync/ChordSync.cpp")
target_include_directories(space_delay_section PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_include_directories(space_delay_section PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/src/delay"
  "${CMAKE_CURRENT_SOURCE_DIR}/../overlay-delay/src"
  "${CMAKE_CURRENT_SOURCE_DIR}/../overlay-delay/src/dsp")
target_link_libraries(space_delay_section PUBLIC opk_core)
target_compile_features(space_delay_section PUBLIC cxx_std_20)
opk_apply_warnings(space_delay_section)

# --- Combined plugin --------------------------------------------------------
opk_add_vst3_plugin(opk_overlay-space
  NAME "Overlay Space"
  ENTRY "${CMAKE_CURRENT_SOURCE_DIR}/vst3/OverlaySpaceVst3.cpp"
  INCLUDES
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/generated")
target_link_libraries(opk_overlay-space PRIVATE
  space_reverb_section
  space_delay_section)

# Host-free tests (Catch2 is fetched by the top-level CMakeLists).
add_executable(opk_overlay_space_tests src/OverlaySpacePluginTests.cpp)
target_link_libraries(opk_overlay_space_tests PRIVATE
  opk_core
  space_reverb_section
  space_delay_section
  Catch2::Catch2WithMain)
target_include_directories(opk_overlay_space_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
  "${CMAKE_CURRENT_SOURCE_DIR}/generated")
opk_apply_warnings(opk_overlay_space_tests)
# Both engines plus their state live in one object; give tests stack room.
if(MSVC)
  target_link_options(opk_overlay_space_tests PRIVATE /STACK:8388608)
endif()

list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")
include(Catch)
catch_discover_tests(opk_overlay_space_tests)
