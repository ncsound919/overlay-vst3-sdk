# VST3 adapter. The only place in OPK that links the Steinberg SDK.
#
# opk_vst3_support   shared glue (processor, parameter bridge, WebView2 host)
# opk_add_vst3_plugin(<target> NAME <display> ENTRY <cpp> [INCLUDES <dirs...>])
#   every OPK plugin is one MODULE built by this function.

if(NOT EXISTS "${OPK_VST3_SDK_DIR}/CMakeLists.txt")
  message(FATAL_ERROR
    "OPK: VST3 SDK not found at OPK_VST3_SDK_DIR='${OPK_VST3_SDK_DIR}'.\n"
    "Clone it under opk/external/vst3sdk or pass -DOPK_VST3_SDK_DIR=<path>.")
endif()

# Build only what OPK needs from the SDK.
set(SMTG_ENABLE_VST3_PLUGIN_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SMTG_ENABLE_VST3_HOSTING_EXAMPLES ON CACHE BOOL "" FORCE) # provides the validator
set(SMTG_ENABLE_VSTGUI_SUPPORT OFF CACHE BOOL "" FORCE)
set(SMTG_CREATE_PLUGIN_LINK OFF CACHE BOOL "" FORCE)
set(SMTG_RUN_VST_VALIDATOR OFF CACHE BOOL "" FORCE)

add_subdirectory("${OPK_VST3_SDK_DIR}" "${CMAKE_BINARY_DIR}/_opk_vst3sdk" EXCLUDE_FROM_ALL)

# ---------------------------------------------------------------------------
# Shared adapter support library.
# ---------------------------------------------------------------------------
set(OPK_VST3_SUPPORT_SOURCES
  OpkParameter.cpp
  OpkParameter.h
  OpkVst3Processor.cpp
  OpkVst3Processor.h
  Vst3ParamId.h
  # SDK helper not compiled into the sdk library by default.
  "${OPK_VST3_SDK_DIR}/public.sdk/source/vst/vstsinglecomponenteffect.cpp"
)

if(WIN32)
  list(APPEND OPK_VST3_SUPPORT_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/../../ui/host/win/WebView2Host.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../ui/host/win/WebView2Host.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../ui/host/win/WebView2View.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../ui/host/win/WebView2View.h"
  )
endif()

add_library(opk_vst3_support STATIC ${OPK_VST3_SUPPORT_SOURCES})
target_include_directories(opk_vst3_support PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}"
  "${CMAKE_BINARY_DIR}/generated")
target_link_libraries(opk_vst3_support PUBLIC sdk opk_core opk_analog)
target_compile_features(opk_vst3_support PUBLIC cxx_std_20)
if(MSVC)
  target_compile_options(opk_vst3_support PRIVATE /W4 /permissive-)
else()
  target_compile_options(opk_vst3_support PRIVATE -Wall -Wextra -Wpedantic)
endif()

# Shared WebView2 UI host (opk_webview2, added by the top-level CMake) plus
# the Windows file dialog used by UI actions.
if(WIN32)
  target_link_libraries(opk_vst3_support PUBLIC opk_webview2 comdlg32)
endif()

# ---------------------------------------------------------------------------
# opk_add_vst3_plugin(<target> NAME <display> ENTRY <cpp>
#                     [UI_BUNDLE <index.html>] [INCLUDES <dirs...>])
#
# UI_BUNDLE replaces the shared OPK React UI with a plugin-specific single-file
# HTML bundle (the plugin then implements the whole UI protocol itself).
# ---------------------------------------------------------------------------
function(opk_add_vst3_plugin target)
  cmake_parse_arguments(ARG "" "NAME;ENTRY;UI_BUNDLE" "INCLUDES" ${ARGN})
  if(NOT ARG_ENTRY)
    message(FATAL_ERROR "opk_add_vst3_plugin(${target}): ENTRY is required")
  endif()
  set(_name "${ARG_NAME}")
  if(_name STREQUAL "")
    set(_name "${target}")
  endif()

  smtg_add_vst3plugin(${target} PACKAGE_NAME "${_name}" SOURCES_LIST "${ARG_ENTRY}")

  target_include_directories(${target} PRIVATE ${ARG_INCLUDES})
  target_link_libraries(${target} PRIVATE opk_vst3_support)
  target_compile_features(${target} PRIVATE cxx_std_20)
  opk_apply_warnings(${target})

  # Exactly one UI bundle per plugin binary: the shared OPK UI by default, or
  # the plugin's own single-file build.
  if(ARG_UI_BUNDLE)
    set(_bundle_cpp "${CMAKE_CURRENT_BINARY_DIR}/${target}_OpkUiBundle.cpp")
    add_custom_command(OUTPUT "${_bundle_cpp}"
      COMMAND "${CMAKE_COMMAND}"
        "-DOPK_UI_INPUT=${ARG_UI_BUNDLE}"
        "-DOPK_UI_OUTPUT=${_bundle_cpp}"
        -P "${PROJECT_SOURCE_DIR}/ui/host/win/EmbedUi.cmake"
      DEPENDS "${ARG_UI_BUNDLE}" "${PROJECT_SOURCE_DIR}/ui/host/win/EmbedUi.cmake"
      COMMENT "Embedding UI bundle for ${target}"
      VERBATIM)
    target_sources(${target} PRIVATE "${_bundle_cpp}")
    target_include_directories(${target} PRIVATE
      "${PROJECT_SOURCE_DIR}/ui/host/win")
  elseif(TARGET opk_ui_bundle_default)
    target_link_libraries(${target} PRIVATE opk_ui_bundle_default)
  endif()

  # Incremental linking drops a .ilk next to the DLL, inside the bundle.
  if(MSVC)
    target_link_options(${target} PRIVATE /INCREMENTAL:NO)
  endif()

  # The SDK only fills LIBRARY_OUTPUT_DIRECTORY_<CONFIG> for multi-config
  # generators. Ninja is single-config here, so place the binary ourselves or
  # moduleinfotool cannot load it.
  if(WIN32)
    get_target_property(_pkg_name ${target} SMTG_PLUGIN_PACKAGE_NAME)
    get_target_property(_pkg_contents ${target} SMTG_PLUGIN_PACKAGE_CONTENTS)
    get_target_property(_win_arch ${target} SMTG_WIN_ARCHITECTURE_NAME)
    get_target_property(_bin_dir ${target} SMTG_PLUGIN_BINARY_DIR)
    string(TOUPPER "${CMAKE_BUILD_TYPE}" _config_upper)
    set_target_properties(${target} PROPERTIES
      LIBRARY_OUTPUT_DIRECTORY_${_config_upper}
        "${_bin_dir}/${CMAKE_BUILD_TYPE}/${_pkg_name}/${_pkg_contents}/${_win_arch}")
  endif()
endfunction()

# ---------------------------------------------------------------------------
# Bridge integration tests (mock host, no DAW)
# ---------------------------------------------------------------------------
add_executable(opk_vst3_tests OpkVst3ProcessorTests.cpp)
target_include_directories(opk_vst3_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/../../examples/hello_analog"
  "${CMAKE_CURRENT_SOURCE_DIR}/../../examples/hello_analog/generated")
target_link_libraries(opk_vst3_tests PRIVATE opk_vst3_support Catch2::Catch2WithMain)
# The adapter tests instantiate the WebView host, so they need a UI bundle.
if(TARGET opk_ui_bundle_default)
  target_link_libraries(opk_vst3_tests PRIVATE opk_ui_bundle_default)
endif()
opk_apply_warnings(opk_vst3_tests)
list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")
include(Catch)
catch_discover_tests(opk_vst3_tests)

# ---------------------------------------------------------------------------
# Workspace plugins.
# ---------------------------------------------------------------------------
opk_add_vst3_plugin(opk_hello_analog
  NAME "Hello Analog"
  ENTRY HelloAnalogVst3.cpp
  INCLUDES
    "${CMAKE_CURRENT_SOURCE_DIR}/../../examples/hello_analog"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../examples/hello_analog/generated")

