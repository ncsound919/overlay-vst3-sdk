# DrumO - old-school drum machine rompler on OPK.
#
# The 24 factory kits are embedded at build time: tools/embed-samples.mjs turns
# the curated WAV/AIFF files in samples/ into mono 16-bit PCM, base64-encodes the
# blob and emits chunked C++ translation units (the same technique the UI
# bundle uses, one TU per chunk so MSVC never runs out of heap).

find_program(DRUMO_NODE node REQUIRED)

# The shipped build keeps the FX bank empty (users load their own WAVs into
# the 8 FX slots). Personal builds can embed the Beat Butcha pack with
# -DDRUMO_EMBED_FX=ON.
option(DRUMO_EMBED_FX "Embed the Beat Butcha FX bank into the binary" OFF)
if(DRUMO_EMBED_FX)
  set(DRUMO_FX_FLAG 1)
else()
  set(DRUMO_FX_FLAG 0)
endif()

set(DRUMO_CHUNKS 16)
set(DRUMO_GEN_DIR "${CMAKE_CURRENT_BINARY_DIR}/drumo-samples")
set(DRUMO_MANIFEST "${CMAKE_CURRENT_SOURCE_DIR}/samples/manifest.json")
set(DRUMO_EMBED_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/tools/embed-samples.mjs")

file(GLOB_RECURSE DRUMO_SAMPLE_FILES CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/samples/*.wav"
  "${CMAKE_CURRENT_SOURCE_DIR}/samples/*.aif"
  "${CMAKE_CURRENT_SOURCE_DIR}/samples/*.aiff")

set(DRUMO_EMBED_OUTPUTS
  "${DRUMO_GEN_DIR}/DrumoSampleBank.generated.h"
  "${DRUMO_GEN_DIR}/DrumoSampleBank.cpp")
math(EXPR _drumo_last_chunk "${DRUMO_CHUNKS} - 1")
foreach(_i RANGE 0 ${_drumo_last_chunk})
  list(APPEND DRUMO_EMBED_OUTPUTS "${DRUMO_GEN_DIR}/DrumoSampleData_${_i}.cpp")
endforeach()

add_custom_command(
  OUTPUT ${DRUMO_EMBED_OUTPUTS}
  COMMAND "${DRUMO_NODE}" "${DRUMO_EMBED_SCRIPT}"
    --manifest "${DRUMO_MANIFEST}"
    --out "${DRUMO_GEN_DIR}"
    --chunks ${DRUMO_CHUNKS}
    --fx ${DRUMO_FX_FLAG}
  DEPENDS "${DRUMO_MANIFEST}" "${DRUMO_EMBED_SCRIPT}" ${DRUMO_SAMPLE_FILES}
  COMMENT "Embedding DrumO sample bank"
  VERBATIM)

add_library(drumo_core STATIC
  ${DRUMO_EMBED_OUTPUTS}
  # Mic preamp models, copied JUCE-free from Overlay Lo-Fi / Vocal Prep.
  src/drumo/preamp/Preamp.cpp
  src/drumo/preamp/Biquad.cpp
  src/drumo/preamp/MpmModel.cpp
  src/drumo/preamp/mpm/GearbaseModels.cpp
  src/drumo/preamp/mpm/Oversampler.cpp
  src/drumo/preamp/mpm/SaturationStage.cpp)
# The generated chunk sources are produced by the custom command above.
set_source_files_properties(${DRUMO_EMBED_OUTPUTS} PROPERTIES GENERATED TRUE)
target_include_directories(drumo_core PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/drumo/preamp"
  "${DRUMO_GEN_DIR}")
target_compile_features(drumo_core PUBLIC cxx_std_20)
target_link_libraries(drumo_core PUBLIC opk_core opk_analog)
opk_apply_warnings(drumo_core)

opk_add_vst3_plugin(opk_drumo
  NAME "DrumO"
  ENTRY "${CMAKE_CURRENT_SOURCE_DIR}/vst3/DrumoVst3.cpp"
  # DrumO ships its own SuperSynth-based editor (Tailwind + React) instead of
  # the shared OPK surface. Build it with:
  #   cd ui && bun install && bun run build
  UI_BUNDLE "${CMAKE_CURRENT_SOURCE_DIR}/ui/dist/index.html"
  INCLUDES
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/generated"
    "${DRUMO_GEN_DIR}")
target_link_libraries(opk_drumo PRIVATE drumo_core)

# Windows version resource: product/version metadata in the PE (audit A-03).
if(WIN32)
  target_sources(opk_drumo PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src/DrumOVersion.rc")
endif()

# Host-free tests (Catch2 is fetched by the top-level CMakeLists).
add_executable(opk_drumo_tests src/DrumOPluginTests.cpp)
target_link_libraries(opk_drumo_tests PRIVATE
  drumo_core
  Catch2::Catch2WithMain)
target_include_directories(opk_drumo_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
  "${CMAKE_CURRENT_SOURCE_DIR}/generated"
  "${DRUMO_GEN_DIR}")
opk_apply_warnings(opk_drumo_tests)

list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")
include(Catch)
catch_discover_tests(opk_drumo_tests)
