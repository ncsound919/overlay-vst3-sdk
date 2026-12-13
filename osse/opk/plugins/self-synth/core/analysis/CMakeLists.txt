# chowdsp_fft: PFFFT-based FFT (FFTPACK/UCAR permissive licence — see docs/oss/_index.md).
# Standalone CMake, no JUCE; forces its own Debug /O2 unless told otherwise, so
# CHOWDSP_FFT_TOTAL_DEBUG skips its global CMAKE_C_FLAGS_DEBUG rewrite (RTC strip).
# chowdsp_fft calls juce_add_module when JUCE_MODULES_DIR exists, but JUCE
# loads later (shells/vst), when the function exists. Hide the cache variable
# while fetching so the plain static library configures; JUCE re-sets it later.
set(_selfsynth_saved_juce_modules_dir "${JUCE_MODULES_DIR}")
unset(JUCE_MODULES_DIR CACHE)
CPMAddPackage(
  NAME chowdsp_fft
  GITHUB_REPOSITORY Chowdhury-DSP/chowdsp_fft
  GIT_TAG d951429994ef1095fc2bfe9d2573ed6dcfcff44d
  OPTIONS "CHOWDSP_FFT_TOTAL_DEBUG ON"
)
set(JUCE_MODULES_DIR "${_selfsynth_saved_juce_modules_dir}" CACHE INTERNAL "" FORCE)
unset(_selfsynth_saved_juce_modules_dir)

add_library(selfsynth_analysis STATIC
  src/analyzer.cpp
  src/features.cpp
  src/key.cpp
  src/profile.cpp
  src/similarity.cpp
  src/spectrum.cpp
  src/tempo.cpp
)

target_include_directories(selfsynth_analysis PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(selfsynth_analysis PUBLIC
  selfsynth_common
  selfsynth_music
  selfsynth_taste
  chowdsp_fft
)

target_compile_features(selfsynth_analysis PUBLIC cxx_std_20)

if(MSVC)
  target_compile_options(selfsynth_analysis PRIVATE /W4 /WX /permissive-)
else()
  target_compile_options(selfsynth_analysis PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
