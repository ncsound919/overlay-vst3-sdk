# Overlay Lo-Fi: the JUCE effect re-expressed on OPK. The codec uses the
# vendored shine MP3 encoder (C) plus minimp3 (header, implemented in
# Mp3Codec.cpp), so this directory enables C in a C++-only project.
enable_language(C)

set(_lofi_shine_dir "${CMAKE_CURRENT_SOURCE_DIR}/src/codec/shine")
set(_lofi_shine_sources
  "${_lofi_shine_dir}/bitstream.c"
  "${_lofi_shine_dir}/huffman.c"
  "${_lofi_shine_dir}/info.c"
  "${_lofi_shine_dir}/kernels.c"
  "${_lofi_shine_dir}/kernels_arm.c"
  "${_lofi_shine_dir}/kernels_x86.c"
  "${_lofi_shine_dir}/l3bitstream.c"
  "${_lofi_shine_dir}/l3loop.c"
  "${_lofi_shine_dir}/l3mdct.c"
  "${_lofi_shine_dir}/l3subband.c"
  "${_lofi_shine_dir}/layer3.c"
  "${_lofi_shine_dir}/precomputed_tables.c"
  "${_lofi_shine_dir}/psy.c"
  "${_lofi_shine_dir}/resample.c"
  "${_lofi_shine_dir}/reservoir.c"
  "${_lofi_shine_dir}/tables.c")

# Third-party C encoder: keep its warnings out of the build.
if(MSVC)
  set_source_files_properties(${_lofi_shine_sources} PROPERTIES COMPILE_OPTIONS "/W0")
else()
  set_source_files_properties(${_lofi_shine_sources} PROPERTIES COMPILE_OPTIONS "-w")
endif()

set(_lofi_codec_sources
  "${CMAKE_CURRENT_SOURCE_DIR}/src/codec/Mp3Codec.cpp"
  ${_lofi_shine_sources})

# Mic preamp copied from Vocal Prep under src/preamp. Self-contained: its
# quoted includes ("Biquad.h", "mpm/Types.h", "gearbase/AnalogCore.hpp") resolve
# inside src/preamp first, so src/preamp is on the include path as well as src.
file(GLOB_RECURSE _lofi_preamp_sources CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/src/preamp/*.cpp")
add_library(overlay_lofi_preamp STATIC ${_lofi_preamp_sources})
target_include_directories(overlay_lofi_preamp PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/preamp")
target_compile_features(overlay_lofi_preamp PUBLIC cxx_std_20)
opk_apply_warnings(overlay_lofi_preamp)

opk_add_vst3_plugin(opk_overlay-lo-fi
  NAME "Overlay Lo-Fi"
  ENTRY "${CMAKE_CURRENT_SOURCE_DIR}/vst3/OverlayLoFiVst3.cpp"
  INCLUDES
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/codec"
    "${CMAKE_CURRENT_SOURCE_DIR}/generated")
target_sources(opk_overlay-lo-fi PRIVATE ${_lofi_codec_sources})
target_link_libraries(opk_overlay-lo-fi PRIVATE overlay_lofi_preamp)

# Host-free tests (Catch2 is fetched by the top-level CMakeLists).
add_executable(opk_overlay_lo_fi_tests
  src/OverlayLoFiPluginTests.cpp
  ${_lofi_codec_sources})
target_link_libraries(opk_overlay_lo_fi_tests PRIVATE
  opk_core
  overlay_lofi_preamp
  Catch2::Catch2WithMain)
target_include_directories(opk_overlay_lo_fi_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/codec"
  "${CMAKE_CURRENT_SOURCE_DIR}/generated")
opk_apply_warnings(opk_overlay_lo_fi_tests)

list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")
include(Catch)
catch_discover_tests(opk_overlay_lo_fi_tests)
