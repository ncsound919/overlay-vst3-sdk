# Self-Synth on OPK.
#
# The portable core is vendored unchanged under core/ (the owner relicensed
# Self-Synth for OPK; see ../../specs/self-synth.md). Each core module keeps its
# upstream CMakeLists.txt and target name (selfsynth_*). Third-party
# dependencies are the same pinned packages as upstream; for offline builds
# point -DSELF_SYNTH_DEPS_DIR at a directory containing <dep>-src folders
# (e.g. an existing Self-Synth build/_deps).

# The core pulls in C dependencies (sqlite, ed25519, WAMR); OPK itself is C++.
if(NOT CMAKE_C_COMPILER_LOADED)
  enable_language(C)
endif()

if(SELF_SYNTH_DEPS_DIR)
  foreach(_dep chowdsp_fft sqlite_amalgamation nlohmann_json ed25519 wamr)
    string(TOUPPER "${_dep}" _dep_upper)
    if(EXISTS "${SELF_SYNTH_DEPS_DIR}/${_dep}-src")
      set(FETCHCONTENT_SOURCE_DIR_${_dep_upper}
          "${SELF_SYNTH_DEPS_DIR}/${_dep}-src" CACHE PATH "" FORCE)
    endif()
  endforeach()
endif()

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/cpm.cmake")

add_subdirectory(core)

# ---------------------------------------------------------------------------
# The OPK plugin: the core behind opk::Plugin, UI protocol via uiAction.
# ---------------------------------------------------------------------------
# ui/dist/index.html is the single-file Self-Synth UI (built from ui/ by
# `bun install && vite build` in ui/apps/plugin-ui, then `node ui/assemble.mjs`).
opk_add_vst3_plugin(opk_self-synth
  NAME "Self-Synth"
  ENTRY "${CMAKE_CURRENT_SOURCE_DIR}/vst3/SelfSynthVst3.cpp"
  UI_BUNDLE "${CMAKE_CURRENT_SOURCE_DIR}/ui/dist/index.html"
  INCLUDES
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/generated")

target_link_libraries(opk_self-synth PRIVATE
  selfsynth_core
  nlohmann_json::nlohmann_json)
target_compile_definitions(opk_self-synth PRIVATE _CRT_SECURE_NO_WARNINGS)

# ---------------------------------------------------------------------------
# Host-free tests: the upstream core suite against the vendored core.
# ---------------------------------------------------------------------------
set(SELF_SYNTH_GOLDEN_DIR "${CMAKE_CURRENT_SOURCE_DIR}/tests/golden" CACHE PATH
    "Self-Synth golden reference data")
set(SELF_SYNTH_MODELS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/models" CACHE PATH
    "Self-Synth model fixtures")
set(SELF_SYNTH_PACKS_DIR "" CACHE PATH
    "Self-Synth packs directory; when empty the pack scaffold test is skipped")

add_executable(opk_self_synth_tests
  tests/analysis/analysis_test.cpp
  tests/common/ids_test.cpp
  tests/common/rng_test.cpp
  tests/components/components_test.cpp
  tests/engine/drum_manifest_test.cpp
  tests/engine/engine_test.cpp
  tests/engine/fx_test.cpp
  tests/engine/ladder_test.cpp
  tests/engine/mixer_test.cpp
  tests/engine/modulation_test.cpp
  tests/engine/part_test.cpp
  tests/engine/extended_synths_test.cpp
  tests/engine/rack_fx_test.cpp
  tests/engine/tape_oversample_test.cpp
  tests/engine/layers_test.cpp
  tests/engine/pack_test.cpp
  tests/engine/style_test.cpp
  tests/engine/voice_test.cpp
  tests/engine/wavetable_test.cpp
  tests/generator/backends_test.cpp
  tests/generator/generator_test.cpp
  tests/generator/jazz_test.cpp
  tests/harness/harness_test.cpp
  tests/log/log_test.cpp
  tests/session/session_test.cpp
  tests/taste/feedback_test.cpp
  tests/taste/taste_test.cpp
  tests/bridge/bridge_contract_test.cpp
  tests/music/arrangement_test.cpp
  tests/music/chord_test.cpp
  tests/music/form_test.cpp
  tests/music/jazz_test.cpp
  tests/music/key_test.cpp
  tests/music/motif_test.cpp
  tests/music/pitch_test.cpp
  tests/music/progression_profile_test.cpp
  tests/music/progression_test.cpp
  tests/music/style_test.cpp
  tests/music/syncopation_test.cpp
  tests/music/voicing_test.cpp
)

target_link_libraries(opk_self_synth_tests PRIVATE
  selfsynth_core
  Catch2::Catch2WithMain)
target_include_directories(opk_self_synth_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/tests")
target_compile_definitions(opk_self_synth_tests PRIVATE
  SELF_SYNTH_GOLDEN_DIR="${SELF_SYNTH_GOLDEN_DIR}"
  SELF_SYNTH_MODELS_DIR="${SELF_SYNTH_MODELS_DIR}"
  _CRT_SECURE_NO_WARNINGS)
opk_apply_warnings(opk_self_synth_tests)

# The pack scaffold test needs the (user-local, not vendored) packs tree.
if(SELF_SYNTH_PACKS_DIR)
  target_sources(opk_self_synth_tests PRIVATE tests/packs/genre_seed_test.cpp)
  target_compile_definitions(opk_self_synth_tests PRIVATE
    SELF_SYNTH_PACKS_DIR="${SELF_SYNTH_PACKS_DIR}")
endif()

include(Catch)
# The golden WAV predates the current upstream engine (it mismatches by the same
# amount in Debug and Release). Keep the case in the binary, out of ctest until
# the fixture is regenerated upstream.
catch_discover_tests(opk_self_synth_tests TEST_SPEC "~[golden]")

# ---------------------------------------------------------------------------
# Host-free tests for the OPK shell (opk::Plugin, no host).
# ---------------------------------------------------------------------------
add_executable(opk_self_synth_plugin_tests src/SelfSynthPluginTests.cpp)
target_link_libraries(opk_self_synth_plugin_tests PRIVATE
  opk_core
  selfsynth_core
  nlohmann_json::nlohmann_json
  Catch2::Catch2WithMain)
target_include_directories(opk_self_synth_plugin_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
  "${CMAKE_CURRENT_SOURCE_DIR}/generated")
target_compile_definitions(opk_self_synth_plugin_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
opk_apply_warnings(opk_self_synth_plugin_tests)
catch_discover_tests(opk_self_synth_plugin_tests)
