# libspecbleach (pinned copy under src/specbleach): the spectral denoiser the
# JUCE plugin used. Built as a static library so the VST3 needs no DLL side-car.
# LGPL note: a side-by-side DLL is not a reliable 6b mechanism for VST3 hosts
# (the SDK loads modules with plain LoadLibraryW), so distributions use the
# static link plus the 6a/6c materials described in THIRD_PARTY_NOTICES.md.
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
  src/dsp/mpm/GearbaseModels.cpp
  # SuperComp dynamics core (dual compressor stage).
  src/dsp/supercomp/core/OversamplingManager.cpp
  src/dsp/supercomp/calibration/CalibrationLoader.cpp
  src/dsp/supercomp/calibration/CalibrationSchema.cpp
  src/dsp/supercomp/dynamics/GainComputer.cpp
  src/dsp/supercomp/dynamics/Detector.cpp
  src/dsp/supercomp/dynamics/LookaheadDelay.cpp
  src/dsp/supercomp/dynamics/SidechainFilter.cpp
  src/dsp/supercomp/elements/FetVvr.cpp
  src/dsp/supercomp/elements/OptoLdr.cpp
  src/dsp/supercomp/elements/VariMu.cpp
  src/dsp/supercomp/elements/VcaGain.cpp
  src/dsp/supercomp/elements/DiodeBridge.cpp
  src/dsp/supercomp/color/TransformerSaturator.cpp
  src/dsp/supercomp/models/ModelRegistry.cpp
  src/dsp/supercomp/models/ModelModeTables.cpp
  src/dsp/supercomp/models/Ua1176Model.cpp
  src/dsp/supercomp/models/La2aModel.cpp
  src/dsp/supercomp/models/La3aModel.cpp
  src/dsp/supercomp/models/Cl1bModel.cpp
  src/dsp/supercomp/models/Fairchild670Model.cpp
  src/dsp/supercomp/models/ManleyVariMuModel.cpp
  src/dsp/supercomp/models/SslGBusModel.cpp
  src/dsp/supercomp/models/Dbx160Model.cpp
  src/dsp/supercomp/models/Api2500Model.cpp
  src/dsp/supercomp/models/Neve33609Model.cpp)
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

# Windows version resource: the DLL's file/product version follows params.json.
if(MSVC AND WIN32)
  file(READ "${CMAKE_CURRENT_SOURCE_DIR}/params.json" _vocalprep_params)
  if(_vocalprep_params MATCHES "\"version\"[ \t]*:[ \t]*\"([0-9]+)\\.([0-9]+)\\.([0-9]+)\"")
    set(VOCALPREP_VERSION_MAJOR "${CMAKE_MATCH_1}")
    set(VOCALPREP_VERSION_MINOR "${CMAKE_MATCH_2}")
    set(VOCALPREP_VERSION_PATCH "${CMAKE_MATCH_3}")
  else()
    set(VOCALPREP_VERSION_MAJOR 0)
    set(VOCALPREP_VERSION_MINOR 0)
    set(VOCALPREP_VERSION_PATCH 0)
  endif()
  configure_file("${CMAKE_CURRENT_SOURCE_DIR}/vst3/vocalprep_version.rc.in"
                 "${CMAKE_CURRENT_BINARY_DIR}/vocalprep_version.rc" @ONLY)
  target_sources(opk_vocal-prep PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/vocalprep_version.rc")
endif()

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
# The plugin object is ~200 KB; tests that hold several instances need more
# than the 1 MB default stack. Hosts allocate plugins on the heap.
if(MSVC)
  target_link_options(opk_vocal_prep_tests PRIVATE /STACK:8388608)
endif()

list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")
include(Catch)
catch_discover_tests(opk_vocal_prep_tests)
