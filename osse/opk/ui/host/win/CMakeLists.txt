# Shared WebView2 UI host for the VST3 and CLAP adapters (Windows only).
# No VST3 or CLAP types live here: adapters implement opk::UiHost.

if(NOT EXISTS "${OPK_WEBVIEW2_DIR}/build/native/include/WebView2.h")
  message(FATAL_ERROR
    "OPK: WebView2 SDK not found at OPK_WEBVIEW2_DIR='${OPK_WEBVIEW2_DIR}'.\n"
    "Install Microsoft.Web.WebView2 or pass -DOPK_WEBVIEW2_DIR=<nuget package>.")
endif()

add_library(opk_webview2 STATIC
  WebView2Host.cpp
  WebView2Host.h)

target_include_directories(opk_webview2 PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}"
  "${CMAKE_BINARY_DIR}/generated"
  "${OPK_WEBVIEW2_DIR}/build/native/include")

target_link_libraries(opk_webview2 PUBLIC
  opk_core
  "${OPK_WEBVIEW2_DIR}/build/native/x64/WebView2LoaderStatic.lib"
  ole32 oleaut32 user32 shell32 version)

target_compile_features(opk_webview2 PUBLIC cxx_std_20)

if(MSVC)
  target_compile_options(opk_webview2 PRIVATE /W4 /permissive-)
else()
  target_compile_options(opk_webview2 PRIVATE -Wall -Wextra -Wpedantic)
endif()

include(FetchContent)
if(NOT TARGET nlohmann_json::nlohmann_json)
  FetchContent_Declare(nlohmann_json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG v3.11.3
    GIT_SHALLOW TRUE)
  FetchContent_MakeAvailable(nlohmann_json)
endif()
target_link_libraries(opk_webview2 PUBLIC nlohmann_json::nlohmann_json)

# One shared UI bundle for every OPK plugin by default: the React app selects
# the surface by the plugin id sent in the bridge init message. A plugin can
# link its own bundle instead (opk_add_vst3_plugin(... UI_BUNDLE <index.html>)).
set(_opk_ui_dist "${CMAKE_CURRENT_SOURCE_DIR}/../../packages/opk-ui/dist/index.html")
set(_opk_ui_bundle_cpp "${CMAKE_BINARY_DIR}/generated/OpkUiBundleDefault.cpp")
# The bundle is ~1 MB of HTML. MSVC runs out of heap compiling it as one
# translation unit (C1060), so EmbedUi.cmake spreads it over this many parts.
set(_opk_ui_chunks 24)
set(_opk_ui_bundle_sources "${_opk_ui_bundle_cpp}")
set(_opk_ui_byproducts "${_opk_ui_bundle_cpp}")
math(EXPR _opk_ui_last_chunk "${_opk_ui_chunks} - 1")
foreach(_i RANGE 0 ${_opk_ui_last_chunk})
  set(_chunk "${CMAKE_BINARY_DIR}/generated/OpkUiBundleDefault_${_i}.cpp")
  list(APPEND _opk_ui_bundle_sources "${_chunk}")
  list(APPEND _opk_ui_byproducts "${_chunk}")
endforeach()
add_custom_target(opk_ui_assets
  COMMAND "${CMAKE_COMMAND}"
    "-DOPK_UI_INPUT=${_opk_ui_dist}"
    "-DOPK_UI_OUTPUT=${_opk_ui_bundle_cpp}"
    "-DOPK_UI_CHUNKS=${_opk_ui_chunks}"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/EmbedUi.cmake"
  BYPRODUCTS ${_opk_ui_byproducts}
  COMMENT "Embedding OPK React UI"
  VERBATIM)
add_library(opk_ui_bundle_default STATIC ${_opk_ui_bundle_sources})
add_dependencies(opk_ui_bundle_default opk_ui_assets)
target_include_directories(opk_ui_bundle_default PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}")
