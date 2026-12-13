# Runtime-dispatched convolution MAC: SSE2 baseline, AVX2 in its own TU.
set(_overlay_dsp_sources
  "${CMAKE_CURRENT_SOURCE_DIR}/src/dsp/ConvolutionMac.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/dsp/ConvolutionMac.h")

set(_overlay_has_avx2 FALSE)
if(MSVC AND CMAKE_SIZEOF_VOID_P EQUAL 8)
  set(_overlay_has_avx2 TRUE)
  list(APPEND _overlay_dsp_sources
    "${CMAKE_CURRENT_SOURCE_DIR}/src/dsp/ConvolutionMacAvx2.cpp")
  set_source_files_properties(
    "${CMAKE_CURRENT_SOURCE_DIR}/src/dsp/ConvolutionMacAvx2.cpp"
    PROPERTIES COMPILE_OPTIONS "/arch:AVX2")
endif()

opk_add_vst3_plugin(opk_overlay-reverb
  NAME "Overlay Reverb"
  ENTRY "${CMAKE_CURRENT_SOURCE_DIR}/vst3/OverlayReverbVst3.cpp"
  INCLUDES
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/generated")
target_sources(opk_overlay-reverb PRIVATE ${_overlay_dsp_sources})

# Host-free tests (Catch2 is fetched by the top-level CMakeLists).
add_executable(opk_overlay_reverb_tests
  src/OverlayReverbPluginTests.cpp
  ${_overlay_dsp_sources})
target_link_libraries(opk_overlay_reverb_tests PRIVATE
  opk_core
  Catch2::Catch2WithMain)
target_include_directories(opk_overlay_reverb_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
  "${CMAKE_CURRENT_SOURCE_DIR}/generated")
opk_apply_warnings(opk_overlay_reverb_tests)

if(_overlay_has_avx2)
  target_compile_definitions(opk_overlay-reverb PRIVATE OVERLAY_HAVE_AVX2=1)
  target_compile_definitions(opk_overlay_reverb_tests PRIVATE OVERLAY_HAVE_AVX2=1)
endif()

list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")
include(Catch)
catch_discover_tests(opk_overlay_reverb_tests)
