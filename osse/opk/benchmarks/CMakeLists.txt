add_executable(opk_benchmarks opk_benchmarks.cpp)
target_link_libraries(opk_benchmarks PRIVATE opk_analog benchmark::benchmark)
target_include_directories(opk_benchmarks PRIVATE
  "${CMAKE_SOURCE_DIR}/examples/hello_analog"
  "${CMAKE_SOURCE_DIR}/examples/hello_analog/generated")
opk_apply_warnings(opk_benchmarks)

# ---------------------------------------------------------------------------
# Plugin process benchmarks. Each one compiles a plugin exactly like its
# host-free tests do (opk_core + the plugin's own sources) and runs the shared
# plugin_process_benchmark.cpp through it.
#
#   opk_add_plugin_benchmark(<target suffix>
#     CLASS <opk::plugins::Class> HEADER <PluginHeader.h>
#     INCLUDES <dir>... [SOURCES <file>...] [DEFINITIONS <def>...])
#
# Add a plugin to OPK_PLUGIN_BENCHMARKS below to put its process loop under the
# budget gate. Keep the list short: every entry is a full plugin compile.
# ---------------------------------------------------------------------------
function(opk_add_plugin_benchmark slug)
  cmake_parse_arguments(ARG "" "CLASS;HEADER" "INCLUDES;SOURCES;DEFINITIONS" ${ARGN})
  add_executable(opk_bench_${slug} plugin_process_benchmark.cpp ${ARG_SOURCES})
  target_link_libraries(opk_bench_${slug} PRIVATE opk_core benchmark::benchmark)
  target_include_directories(opk_bench_${slug} PRIVATE ${ARG_INCLUDES})
  target_compile_definitions(opk_bench_${slug} PRIVATE
    OPK_BENCH_PLUGIN_HEADER="${ARG_HEADER}"
    OPK_BENCH_PLUGIN_CLASS=${ARG_CLASS}
    OPK_BENCH_PLUGIN_NAME="BM_PluginProcess_${slug}"
    ${ARG_DEFINITIONS})
  opk_apply_warnings(opk_bench_${slug})
endfunction()

set(OPK_PLUGIN_BENCHMARKS
  overlay-modulator
  overlay-master
  CACHE STRING "Plugins whose process loop is benchmarked (semicolon list)")

# Every listed plugin needs its opk_add_plugin_benchmark() block below. Fail
# loudly instead of silently building nothing for a name added to the list.
set(_opk_known_plugin_benchmarks overlay-modulator overlay-master)
foreach(_plugin IN LISTS OPK_PLUGIN_BENCHMARKS)
  if(NOT _plugin IN_LIST _opk_known_plugin_benchmarks)
    message(FATAL_ERROR
      "OPK: no benchmark target for plugin '${_plugin}'. "
      "Add an opk_add_plugin_benchmark() block in benchmarks/CMakeLists.txt "
      "or remove it from OPK_PLUGIN_BENCHMARKS.")
  endif()
endforeach()

if("overlay-modulator" IN_LIST OPK_PLUGIN_BENCHMARKS)
  opk_add_plugin_benchmark(overlay_modulator
    CLASS opk::plugins::OverlayModulatorPlugin
    HEADER OverlayModulatorPlugin.h
    INCLUDES
      "${CMAKE_SOURCE_DIR}/plugins/overlay-modulator/src"
      "${CMAKE_SOURCE_DIR}/plugins/overlay-modulator/generated")
endif()

if("overlay-master" IN_LIST OPK_PLUGIN_BENCHMARKS)
  opk_add_plugin_benchmark(overlay_master
    CLASS opk::plugins::OverlayMasterPlugin
    HEADER OverlayMasterPlugin.h
    INCLUDES
      "${CMAKE_SOURCE_DIR}/plugins/overlay-master/src"
      "${CMAKE_SOURCE_DIR}/plugins/overlay-master/src/dsp"
      "${CMAKE_SOURCE_DIR}/plugins/overlay-master/generated")
endif()
