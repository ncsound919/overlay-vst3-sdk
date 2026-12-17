# libspecbleach (pinned copy under src/specbleach): the spectral denoiser the
# JUCE plugin used. Built as a static library so the VST3 needs no DLL side-car.
set(BUILD_SHARED_LIBS OFF CACHE BOOL "Build static libraries" FORCE)
set(ENABLE_AVX OFF CACHE BOOL "libspecbleach AVX path" FORCE)
set(ENABLE_TESTS OFF CACHE BOOL "libspecbleach tests" FORCE)
set(ENABLE_EXAMPLES OFF CACHE BOOL "libspecbleach examples" FORCE)
set(SPECBLEACH_INSTALL OFF CACHE BOOL "Skip libspecbleach install rules" FORCE)
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/src/specbleach"
                 "${CMAKE_CURRENT_BINARY_DIR}/specbleach")
# libspecbleach uses C11 atomics; MSVC needs this flag explicitly for C17.
if(MSVC)
  target_compile_options(libspecbleach PRIVATE /experimental:c11atomics)
endif()

# Vocal Prep DSP: JUCE-free Biquad/Rider/Preamp/NoiseReducer/SpectrumTap.
add_library(vocal_prep_dsp STATIC
  src/dsp/Biquad.cpp
  src/dsp/Rider.cpp
  src/dsp/Preamp.cpp
  src/dsp/NoiseReducer.cpp
  src/dsp/SpectrumTap.cpp
  src/dsp/Analyzer.cpp
  src/dsp/ResonanceDetector.cpp
  src/dsp/ResonanceSuppressor.cpp
  src/dsp/StaticResonance.cpp
  src/dsp/SmartEngine.cpp
  src/dsp/Modeling/MicModel.cpp
  src/dsp/MpmModel.cpp
  src/dsp/mpm/Oversampler.cpp
  src/dsp/mpm/SaturationStage.cpp
  src/dsp/mpm/GearbaseModels.cpp)
target_include_directories(vocal_prep_dsp PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src"
                                                 "${CMAKE_CURRENT_SOURCE_DIR}/src/dsp")
target_link_libraries(vocal_prep_dsp PUBLIC libspecbleach)
target_compile_features(vocal_prep_dsp PUBLIC cxx_std_20)
opk_apply_warnings(vocal_prep_dsp)

opk_add_vst3_plugin(opk_vocal-prep
  NAME "Vocal Prep"
  ENTRY "${CMAKE_CURRENT_SOURCE_DIR}/vst3/VocalPrepVst3.cpp"
  INCLUDES
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/generated")
target_link_libraries(opk_vocal-prep PRIVATE vocal_prep_dsp)

# Host-free tests (Catch2 is fetched by the top-level CMakeLists).
add_executable(opk_vocal_prep_tests src/VocalPrepPluginTests.cpp)
target_link_libraries(opk_vocal_prep_tests PRIVATE
  opk_core
  vocal_prep_dsp
  Catch2::Catch2WithMain)
target_include_directories(opk_vocal_prep_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
  "${CMAKE_CURRENT_SOURCE_DIR}/generated")
opk_apply_warnings(opk_vocal_prep_tests)

list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")
include(Catch)
catch_discover_tests(opk_vocal_prep_tests)
