# CLAP adapter: MIT, pure C ABI, no Steinberg or JUCE code.

set(OPK_CLAP_DIR
  "${CMAKE_CURRENT_SOURCE_DIR}/../../external/clap"
  CACHE PATH "Path to the CLAP headers")
if(NOT EXISTS "${OPK_CLAP_DIR}/include/clap/clap.h")
  message(FATAL_ERROR
    "OPK: CLAP headers not found at OPK_CLAP_DIR='${OPK_CLAP_DIR}'.\n"
    "Expected include/clap/clap.h.")
endif()

add_library(opk_clap_support STATIC
  OpkClapPlugin.cpp
  OpkClapPlugin.h)
target_include_directories(opk_clap_support PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}"
  "${OPK_CLAP_DIR}/include")
target_link_libraries(opk_clap_support PUBLIC opk_core)
target_compile_features(opk_clap_support PUBLIC cxx_std_20)
opk_apply_warnings(opk_clap_support)

# The UI bridge speaks JSON on every platform, GUI or not.
include(FetchContent)
if(NOT TARGET nlohmann_json::nlohmann_json)
  FetchContent_Declare(nlohmann_json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG v3.11.3
    GIT_SHALLOW TRUE)
  FetchContent_MakeAvailable(nlohmann_json)
endif()
target_link_libraries(opk_clap_support PUBLIC nlohmann_json::nlohmann_json)

# opk_add_clap_plugin(<target> NAME <display> ENTRY <cpp> [INCLUDES <dirs...>])
function(opk_add_clap_plugin target)
  cmake_parse_arguments(ARG "" "NAME;ENTRY" "INCLUDES" ${ARGN})
  if(NOT ARG_ENTRY)
    message(FATAL_ERROR "opk_add_clap_plugin(${target}): ENTRY is required")
  endif()
  set(_name "${ARG_NAME}")
  if(_name STREQUAL "")
    set(_name "${target}")
  endif()

  add_library(${target} MODULE "${ARG_ENTRY}")
  set_target_properties(${target} PROPERTIES
    PREFIX ""
    SUFFIX ".clap"
    OUTPUT_NAME "${_name}"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/CLAP")
  target_include_directories(${target} PRIVATE ${ARG_INCLUDES})
  target_link_libraries(${target} PRIVATE opk_clap_support)
  target_compile_features(${target} PRIVATE cxx_std_20)
  opk_apply_warnings(${target})
endfunction()

opk_add_clap_plugin(opk_hello_analog_clap
  NAME "Hello Analog"
  ENTRY HelloAnalogClap.cpp
  INCLUDES
    "${CMAKE_CURRENT_SOURCE_DIR}/../../examples/hello_analog"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../examples/hello_analog/generated")
target_link_libraries(opk_hello_analog_clap PRIVATE opk_analog)

# The WebView2 GUI needs the MSVC-only WebView2 loader; CLAP audio still
# builds with any compiler.
if(WIN32 AND MSVC)
  target_link_libraries(opk_clap_support PUBLIC opk_webview2)
  # The shared UI bundle; CLAP plugins do not take a custom bundle today.
  if(TARGET opk_ui_bundle_default)
    target_link_libraries(opk_clap_support PUBLIC opk_ui_bundle_default)
  endif()
  target_compile_definitions(opk_clap_support PUBLIC OPK_CLAP_GUI=1)
endif()

# Headless host smoke test: loads the built .clap and exercises the ABI.
add_executable(opk_clap_smoke ClapHostSmoke.cpp)
target_include_directories(opk_clap_smoke PRIVATE "${OPK_CLAP_DIR}/include")
target_link_libraries(opk_clap_smoke PRIVATE opk_core)
opk_apply_warnings(opk_clap_smoke)
add_dependencies(opk_clap_smoke opk_hello_analog_clap)
add_test(NAME opk_clap_smoke COMMAND opk_clap_smoke "$<TARGET_FILE:opk_hello_analog_clap>")
