cmake_minimum_required(VERSION 3.24)
project(opk VERSION 0.1.0 LANGUAGES CXX)

# include/opk/version.h is what plugin entry points report to hosts. Keep it in
# lockstep with the CMake project version instead of letting the two drift.
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/include/opk/version.h" _opk_version_header)
if(NOT _opk_version_header MATCHES "OPK_VERSION_STRING \"${PROJECT_VERSION}\"")
  message(FATAL_ERROR
    "OPK: include/opk/version.h does not match the project version ${PROJECT_VERSION}. "
    "Update OPK_VERSION_MAJOR/MINOR/PATCH and OPK_VERSION_STRING.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Debug CACHE STRING "Build type" FORCE)
endif()

if(MSVC)
  # The VST3 SDK (and most hosts) use the dynamic CRT. The static option is
  # available for standalone/embedded builds, but mixing the two inside one
  # plugin DLL is not safe, so VST3 builds keep this off.
  option(OPK_STATIC_CRT "Link the MSVC runtime statically" OFF)
  if(OPK_STATIC_CRT)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
  endif()
endif()

# ---------------------------------------------------------------------------
# Optional build accelerators. See docs/SPEED-TOOLS.md.
# ---------------------------------------------------------------------------
option(OPK_USE_CCACHE "Wrap the compiler with ccache when available" OFF)
if(OPK_USE_CCACHE)
  find_program(OPK_CCACHE_EXECUTABLE NAMES ccache)
  if(OPK_CCACHE_EXECUTABLE)
    set(CMAKE_CXX_COMPILER_LAUNCHER "${OPK_CCACHE_EXECUTABLE}")
    message(STATUS "OPK: ccache = ${OPK_CCACHE_EXECUTABLE}")
  else()
    message(STATUS "OPK: ccache requested but not found")
  endif()
endif()

option(OPK_UNITY_BUILD "Merge translation units to speed up the C++ build" OFF)
if(OPK_UNITY_BUILD)
  set(CMAKE_UNITY_BUILD ON)
  message(STATUS "OPK: unity build enabled")
endif()

# ---------------------------------------------------------------------------
# Optional developer tooling. Everything below is off by default so a normal
# build stays lean; presets turn the relevant combination on.
# ---------------------------------------------------------------------------
option(OPK_BUILD_BENCHMARKS "Build Google Benchmark micro-benchmarks" OFF)
option(OPK_BUILD_FUZZERS "Build libFuzzer targets (requires Clang)" OFF)
option(OPK_ENABLE_TRACY "Enable Tracy profiler instrumentation" OFF)
option(OPK_ENABLE_ASAN "Build with AddressSanitizer" OFF)
option(OPK_ENABLE_UBSAN "Build with UndefinedBehaviorSanitizer" OFF)
option(OPK_ENABLE_TSAN "Build with ThreadSanitizer" OFF)
option(OPK_ENABLE_RTSAN "Build with RealtimeSanitizer (Clang, non-Windows)" OFF)

# ---------------------------------------------------------------------------
# Sanitizers. At most one at a time: ASan/UBSan/TSan/RTSan do not compose.
# ---------------------------------------------------------------------------
set(_opk_sanitizer_count 0)
foreach(_san ASAN UBSAN TSAN RTSAN)
  if(OPK_ENABLE_${_san})
    math(EXPR _opk_sanitizer_count "${_opk_sanitizer_count} + 1")
  endif()
endforeach()
if(_opk_sanitizer_count GREATER 1)
  message(FATAL_ERROR "OPK: enable at most one of ASan/UBSan/TSan/RTSan at a time.")
endif()

if(OPK_ENABLE_ASAN)
  if(MSVC)
    add_compile_options(/fsanitize=address)
  else()
    add_compile_options(-fsanitize=address -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address)
  endif()
  message(STATUS "OPK: AddressSanitizer enabled")
endif()

if(OPK_ENABLE_UBSAN)
  if(MSVC)
    message(FATAL_ERROR "OPK: UBSan requires GCC or Clang, not MSVC.")
  endif()
  add_compile_options(-fsanitize=undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)
  add_link_options(-fsanitize=undefined)
  message(STATUS "OPK: UndefinedBehaviorSanitizer enabled")
endif()

if(OPK_ENABLE_TSAN)
  if(MSVC)
    message(FATAL_ERROR "OPK: TSan requires GCC or Clang, not MSVC.")
  endif()
  add_compile_options(-fsanitize=thread -fno-omit-frame-pointer)
  add_link_options(-fsanitize=thread)
  message(STATUS "OPK: ThreadSanitizer enabled")
endif()

if(OPK_ENABLE_RTSAN)
  if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    message(FATAL_ERROR "OPK: RTSan requires Clang (-fsanitize=realtime).")
  elseif(WIN32)
    message(FATAL_ERROR
      "OPK: Clang does not support -fsanitize=realtime for Windows targets.\n"
      "Run the rtsan preset under WSL, Linux or macOS.")
  endif()
  add_compile_options(-fsanitize=realtime -fno-omit-frame-pointer)
  add_link_options(-fsanitize=realtime)
  message(STATUS "OPK: RealtimeSanitizer enabled")
endif()

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(OpkWorkspace)

# On Windows the ASan runtime is a DLL; copy it next to a target so the
# executable runs without extra PATH setup.
function(opk_copy_windows_asan_runtime target)
  if(NOT WIN32)
    return()
  endif()
  get_filename_component(_opk_clang_bin "${CMAKE_CXX_COMPILER}" DIRECTORY)
  file(GLOB _opk_asan_dll
    "${_opk_clang_bin}/../lib/clang/*/lib/windows/clang_rt.asan_dynamic-x86_64.dll")
  if(NOT _opk_asan_dll)
    return()
  endif()
  list(GET _opk_asan_dll 0 _opk_asan_dll)
  add_custom_command(TARGET ${target} POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      "${_opk_asan_dll}" "$<TARGET_FILE_DIR:${target}>")
endfunction()

include(FetchContent)

# Catch2 v3: used by both the core tests and the example tests.
FetchContent_Declare(
  Catch2
  GIT_REPOSITORY https://github.com/catchorg/Catch2.git
  GIT_TAG v3.8.1
  GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(Catch2)

# ---------------------------------------------------------------------------
# opk_profile: Tracy when enabled, a no-op interface otherwise. Code uses the
# OPK_PROFILE_* macros from opk/profile.h and never includes Tracy directly.
# ---------------------------------------------------------------------------
add_library(opk_profile INTERFACE)
if(OPK_ENABLE_TRACY)
  FetchContent_Declare(
    tracy
    GIT_REPOSITORY https://github.com/wolfpld/tracy.git
    GIT_TAG v0.11.1
    GIT_SHALLOW TRUE
  )
  set(TRACY_ENABLE ON CACHE BOOL "" FORCE)
  set(TRACY_ON_DEMAND OFF CACHE BOOL "" FORCE)
  FetchContent_MakeAvailable(tracy)
  target_link_libraries(opk_profile INTERFACE Tracy::TracyClient)
  target_compile_definitions(opk_profile INTERFACE OPK_TRACY_ENABLE=1)
  message(STATUS "OPK: Tracy instrumentation enabled")
endif()

# ---------------------------------------------------------------------------
# opk_core: format-neutral plugin model. Never includes JUCE or Steinberg code.
# ---------------------------------------------------------------------------
function(opk_apply_warnings target)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /permissive-)
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
  endif()
endfunction()

add_library(opk_core STATIC
  src/meters.cpp
  src/modulation.cpp
  src/params.cpp
  src/response.cpp
  src/scope.cpp
  src/state.cpp
  src/rt.cpp
)
target_include_directories(opk_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(opk_core PUBLIC synth_foundation opk_profile)
target_compile_features(opk_core PUBLIC cxx_std_20)
opk_apply_warnings(opk_core)

# ---------------------------------------------------------------------------
# opk_app_host: platform layer for standalone applications (audio device, MIDI
# input, app window, plugin hosting). Kept out of opk_core so the core stays
# platform-neutral.
# ---------------------------------------------------------------------------
add_library(opk_app_host STATIC
  src/app/NullAppBackends.cpp
)
if(WIN32)
  target_sources(opk_app_host PRIVATE
    src/app/win/AudioDeviceWasapi.cpp
    src/app/win/MidiInputWinmm.cpp
  )
  target_link_libraries(opk_app_host PRIVATE ole32 uuid winmm avrt propsys)
endif()
if(WIN32 AND MSVC)
  # Native app window over the shared WebView2 UI host (opk_webview2 is defined
  # further down in ui/host/win; CMake resolves the target by name at generate).
  target_sources(opk_app_host PRIVATE src/app/win/AppWindowWin.cpp)
  target_link_libraries(opk_app_host PRIVATE opk_webview2)
endif()
target_link_libraries(opk_app_host PUBLIC opk_core)
target_compile_features(opk_app_host PUBLIC cxx_std_20)
opk_apply_warnings(opk_app_host)

# Analog character layer from the workspace (header-only, JUCE-free).
add_library(opk_analog INTERFACE)
target_include_directories(opk_analog INTERFACE "${OPK_ANALOG_DIR}")
target_link_libraries(opk_analog INTERFACE opk_core)

enable_testing()
add_subdirectory(tests)
add_subdirectory(examples/hello_analog)

# ---------------------------------------------------------------------------
# Parameter codegen. Generated files are committed so the SDK builds without
# Bun; these targets regenerate them or verify they are current.
# ---------------------------------------------------------------------------
find_program(OPK_BUN_EXECUTABLE bun)
if(OPK_BUN_EXECUTABLE)
  add_custom_target(opk_codegen
    COMMAND "${OPK_BUN_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/opk-codegen/codegen.ts"
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    COMMENT "Regenerating OPK parameter code"
    VERBATIM)
  add_custom_target(opk_codegen_check
    COMMAND "${OPK_BUN_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/opk-codegen/codegen.ts" --check
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    COMMENT "Checking OPK generated parameter code"
    VERBATIM)
else()
  message(STATUS "OPK: bun not found; opk_codegen targets disabled")
endif()

option(OPK_BUILD_VST3 "Build the VST3 adapter" ON)
option(OPK_BUILD_CLAP "Build the CLAP adapter" ON)

# Shared WebView2 UI host used by both plugin adapters (MSVC on Windows:
# the WebView2 static loader is an MSVC library).
if(WIN32 AND MSVC AND (OPK_BUILD_VST3 OR OPK_BUILD_CLAP))
  add_subdirectory(ui/host/win)
endif()

# ---------------------------------------------------------------------------
# VST3 adapter: the only Steinberg dependency. MinGW cannot build it in this
# workspace, so the portable core still builds everywhere.
# ---------------------------------------------------------------------------
if(OPK_BUILD_VST3)
  if(WIN32 AND NOT MSVC)
    message(STATUS "OPK: VST3 adapter skipped (MinGW build); use the MSVC preset")
  else()
    add_subdirectory(adapters/vst3)
    add_subdirectory(plugins)
  endif()
endif()

# ---------------------------------------------------------------------------
# CLAP adapter: pure C ABI, builds with any C++20 compiler.
# ---------------------------------------------------------------------------
if(OPK_BUILD_CLAP)
  add_subdirectory(adapters/clap)
endif()

# ---------------------------------------------------------------------------
# AAX adapter: Pro Tools only (Windows/macOS, MSVC/Xcode). The SDK is not
# vendored: point OPK_AAX_SDK_DIR at your copy. Off by default because the
# SDK has to be downloaded from Avid (or github.com/audiosdk/aax) first.
# ---------------------------------------------------------------------------
option(OPK_BUILD_AAX "Build the AAX adapter (requires the AAX SDK)" OFF)
if(OPK_BUILD_AAX)
  add_subdirectory(adapters/aax)
endif()

# ---------------------------------------------------------------------------
# Benchmarks: DSP and state hot paths with regression budgets.
# ---------------------------------------------------------------------------
if(OPK_BUILD_BENCHMARKS)
  FetchContent_Declare(
    google_benchmark
    GIT_REPOSITORY https://github.com/google/benchmark.git
    GIT_TAG v1.9.1
    GIT_SHALLOW TRUE
  )
  set(BENCHMARK_ENABLE_TESTING OFF CACHE BOOL "" FORCE)
  set(BENCHMARK_ENABLE_GTEST_TESTS OFF CACHE BOOL "" FORCE)
  set(BENCHMARK_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
  set(BENCHMARK_ENABLE_WERROR OFF CACHE BOOL "" FORCE)
  FetchContent_MakeAvailable(google_benchmark)
  add_subdirectory(benchmarks)
endif()

# ---------------------------------------------------------------------------
# libFuzzer targets: untrusted state chunks and plugin loadState.
# ---------------------------------------------------------------------------
if(OPK_BUILD_FUZZERS)
  add_subdirectory(fuzz)
endif()
