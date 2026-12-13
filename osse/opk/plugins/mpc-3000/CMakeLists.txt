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

opk_add_vst3_plugin(opk_mpc-3000
  NAME "MPC 3000"
  ENTRY "${CMAKE_CURRENT_SOURCE_DIR}/vst3/Mpc3000Vst3.cpp"
  INCLUDES
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/generated")
target_link_libraries(opk_mpc-3000 PRIVATE mpc3000_engine)

# Host-free tests (Catch2 is fetched by the top-level CMakeLists).
add_executable(opk_mpc_3000_tests src/Mpc3000PluginTests.cpp)
target_link_libraries(opk_mpc_3000_tests PRIVATE
  opk_core
  mpc3000_engine
  Catch2::Catch2WithMain)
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
