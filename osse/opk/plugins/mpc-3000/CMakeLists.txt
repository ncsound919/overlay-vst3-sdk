# MPC 3000 - port of the MPC3000 VST3 plugin's engine (E:\VST PLUGINS\MPC3000).
#
# mpc3000_engine is the JUCE-free engine package from the MPC3000 repository,
# vendored verbatim under src/mpc3000 (see PROVENANCE.md). The OPK plugin wraps
# it with the plugin's 54-parameter host surface; the standalone DAW shell,
# WebView2 editor and VST3 hosting stay in the original project.

add_library(mpc3000_engine STATIC
  src/mpc3000/src/channel_strip.cpp
  src/mpc3000/src/dsp.cpp
  src/mpc3000/src/engine.cpp
  src/mpc3000/src/engine_host.cpp
  src/mpc3000/src/neve_stage.cpp
  src/mpc3000/src/notation.cpp
  src/mpc3000/src/chord_engine.cpp
  src/mpc3000/src/session_player.cpp
  src/mpc3000/src/panel_mailbox.cpp
  src/mpc3000/src/parameters.cpp
  src/mpc3000/src/peaks.cpp
  src/mpc3000/src/cpu/nec/nec.cpp
  src/mpc3000/src/cpu/v53_cpu.cpp
  src/mpc3000/src/peripherals.cpp
  src/mpc3000/src/panel_protocol.cpp
  src/mpc3000/src/protocol_bridge.cpp
  src/mpc3000/src/output_stage.cpp
  src/mpc3000/src/wav_reader.cpp)
target_include_directories(mpc3000_engine
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src/mpc3000/include"
  PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src/mpc3000/src/cpu/nec")
target_include_directories(mpc3000_engine SYSTEM PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/src/mpc3000/vendor")
target_compile_features(mpc3000_engine PUBLIC cxx_std_20)

set(MPC3000_UI_BUNDLE "${CMAKE_CURRENT_SOURCE_DIR}/ui/dist/index.html")

opk_add_vst3_plugin(opk_mpc-3000
  NAME "MPC 3000"
  ENTRY "${CMAKE_CURRENT_SOURCE_DIR}/vst3/Mpc3000Vst3.cpp"
  UI_BUNDLE "${MPC3000_UI_BUNDLE}"
  INCLUDES
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/generated")
target_link_libraries(opk_mpc-3000 PRIVATE mpc3000_engine opk_app_host nlohmann_json::nlohmann_json)

# Host-free tests (Catch2 is fetched by the top-level CMakeLists).
add_executable(opk_mpc_3000_tests src/Mpc3000PluginTests.cpp)
target_link_libraries(opk_mpc_3000_tests PRIVATE
  opk_core
  mpc3000_engine
  opk_app_host
  nlohmann_json::nlohmann_json
  Catch2::Catch2WithMain)
if(WIN32)
  target_link_libraries(opk_mpc_3000_tests PRIVATE comdlg32)
endif()
target_include_directories(opk_mpc_3000_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
  "${CMAKE_CURRENT_SOURCE_DIR}/generated")
opk_apply_warnings(opk_mpc_3000_tests)
# The MPC3000 engine keeps multi-megabyte DSP state (the original engine tests
# link with the same 8 MB stack). Test cases construct the plugin on the heap,
# but give the test binary the upstream stack budget too.
if(MSVC)
  target_link_options(opk_mpc_3000_tests PRIVATE /STACK:8388608)
elseif(MINGW)
  target_link_options(opk_mpc_3000_tests PRIVATE -Wl,--stack,8388608)
endif()

list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")
include(Catch)
catch_discover_tests(opk_mpc_3000_tests)

# ---------------------------------------------------------------------------
# Standalone application shell: the JUCE standalone's core (audio device, MIDI
# input, editor window) on the OPK app layer. Windows only: it needs WASAPI,
# WinMM and the WebView2 UI host.
# ---------------------------------------------------------------------------
if(WIN32 AND MSVC)
  # The standalone shell serves the same MPC React bundle as the VST3 editor
  # (the shared OPK surface bundle is only for generic OPK plugins).
  set(_mpc_standalone_bundle_cpp "${CMAKE_CURRENT_BINARY_DIR}/mpc3000_standalone_ui_bundle.cpp")
  set(_mpc_standalone_chunks 16)
  set(_mpc_standalone_bundle_sources "${_mpc_standalone_bundle_cpp}")
  set(_mpc_standalone_bundle_outputs "${_mpc_standalone_bundle_cpp}")
  math(EXPR _mpc_last_chunk "${_mpc_standalone_chunks} - 1")
  foreach(_i RANGE 0 ${_mpc_last_chunk})
    set(_chunk "${CMAKE_CURRENT_BINARY_DIR}/mpc3000_standalone_ui_bundle_${_i}.cpp")
    list(APPEND _mpc_standalone_bundle_sources "${_chunk}")
    list(APPEND _mpc_standalone_bundle_outputs "${_chunk}")
  endforeach()
  add_custom_command(OUTPUT ${_mpc_standalone_bundle_outputs}
    COMMAND "${CMAKE_COMMAND}"
      "-DOPK_UI_INPUT=${MPC3000_UI_BUNDLE}"
      "-DOPK_UI_OUTPUT=${_mpc_standalone_bundle_cpp}"
      "-DOPK_UI_CHUNKS=${_mpc_standalone_chunks}"
      -P "${PROJECT_SOURCE_DIR}/ui/host/win/EmbedUi.cmake"
    DEPENDS "${MPC3000_UI_BUNDLE}" "${PROJECT_SOURCE_DIR}/ui/host/win/EmbedUi.cmake"
    COMMENT "Embedding MPC 3000 UI for the standalone"
    VERBATIM)
  add_library(mpc3000_ui_bundle STATIC ${_mpc_standalone_bundle_sources})
  target_include_directories(mpc3000_ui_bundle PUBLIC
    "${PROJECT_SOURCE_DIR}/ui/host/win")

  add_executable(opk_mpc-3000-standalone WIN32 standalone/main.cpp)
  target_include_directories(opk_mpc-3000-standalone PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/generated")
  target_link_libraries(opk_mpc-3000-standalone PRIVATE
    opk_app_host
    opk_webview2
    mpc3000_ui_bundle
    mpc3000_engine
    nlohmann_json::nlohmann_json
    comdlg32)
  target_compile_features(opk_mpc-3000-standalone PRIVATE cxx_std_20)
  opk_apply_warnings(opk_mpc-3000-standalone)
endif()
