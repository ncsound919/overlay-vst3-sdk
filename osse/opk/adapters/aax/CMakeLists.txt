# AAX adapter. Pro Tools only: Windows/macOS with MSVC/Xcode.
#
# The AAX SDK is not vendored (Avid agreement or GPLv3). Point OPK_AAX_SDK_DIR
# at an unpacked SDK; see README.md in this directory.

if(NOT EXISTS "${OPK_AAX_SDK_DIR}/Interfaces/AAX.h")
  message(FATAL_ERROR
    "OPK: AAX SDK not found at OPK_AAX_SDK_DIR='${OPK_AAX_SDK_DIR}'.\n"
    "Download it from developer.avid.com/aax (or github.com/audiosdk/aax),\n"
    "then pass -DOPK_AAX_SDK_DIR=<path>.")
endif()

# The SDK ships Visual Studio and Xcode projects, not CMake. Compile the
# AAXLibrary sources ourselves so a plain CMake checkout works.
file(GLOB_RECURSE _opk_aax_sources CONFIGURE_DEPENDS
  "${OPK_AAX_SDK_DIR}/Libs/AAXLibrary/source/*.cpp")
if(NOT _opk_aax_sources)
  message(FATAL_ERROR
    "OPK: no AAXLibrary sources under '${OPK_AAX_SDK_DIR}/Libs/AAXLibrary/source'.\n"
    "Check that OPK_AAX_SDK_DIR is the SDK root (the directory containing Interfaces/).")
endif()

add_library(opk_aax_sdk STATIC ${_opk_aax_sources})
target_include_directories(opk_aax_sdk PUBLIC
  "${OPK_AAX_SDK_DIR}/Interfaces"
  "${OPK_AAX_SDK_DIR}/Interfaces/ACF"
  "${OPK_AAX_SDK_DIR}/Libs/AAXLibrary/include")
target_link_libraries(opk_aax_sdk PUBLIC opk_core)
target_compile_features(opk_aax_sdk PUBLIC cxx_std_20)
opk_apply_warnings(opk_aax_sdk)

if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  # The SDK still uses the pre-C++17 'register' keyword (AAX_Atomic.h).
  target_compile_options(opk_aax_sdk PRIVATE -Wno-register)
endif()

# Per-SDK-version hooks. Set these on the command line if the local SDK needs
# more than the defaults (definitions, extra include roots, system libraries).
set(OPK_AAX_DEFINITIONS "" CACHE STRING "Extra compile definitions for the AAX SDK")
set(OPK_AAX_EXTRA_INCLUDE_DIRS "" CACHE STRING "Extra include directories for the AAX SDK")
set(OPK_AAX_LINK_LIBRARIES "" CACHE STRING "Extra libraries the AAX SDK links")

if(OPK_AAX_DEFINITIONS)
  target_compile_definitions(opk_aax_sdk PUBLIC ${OPK_AAX_DEFINITIONS})
endif()
if(OPK_AAX_EXTRA_INCLUDE_DIRS)
  target_include_directories(opk_aax_sdk PUBLIC ${OPK_AAX_EXTRA_INCLUDE_DIRS})
endif()
if(OPK_AAX_LINK_LIBRARIES)
  target_link_libraries(opk_aax_sdk PUBLIC ${OPK_AAX_LINK_LIBRARIES})
endif()

# Public AAX adapter target used by plugin entry points.
add_library(opk_aax INTERFACE)
target_link_libraries(opk_aax INTERFACE opk_core opk_aax_sdk)

# Adapter implementation, shared by the plug-in and the host-free tests.
add_library(opk_aax_adapter STATIC
  OpkAaxProcessor.cpp
  OpkAaxProcessor.h
)
target_link_libraries(opk_aax_adapter PUBLIC opk_aax)
opk_apply_warnings(opk_aax_adapter)

# ---------------------------------------------------------------------------
# Hello Analog AAX plug-in bundle.
#   <bundle>/Contents/X64/Hello Analog.aaxplugin   (DLL on Windows)
# ---------------------------------------------------------------------------
add_library(opk_hello_analog_aax SHARED
  HelloAnalogAax.cpp
  "${OPK_AAX_SDK_DIR}/Interfaces/AAX_Exports.cpp"
)
target_link_libraries(opk_hello_analog_aax PRIVATE opk_aax_adapter opk_analog)
target_include_directories(opk_hello_analog_aax PRIVATE
  "${CMAKE_SOURCE_DIR}/examples/hello_analog"
  "${CMAKE_SOURCE_DIR}/examples/hello_analog/generated")
opk_apply_warnings(opk_hello_analog_aax)

if(WIN32)
  target_compile_definitions(opk_hello_analog_aax PRIVATE
    WINDOWS_VERSION
    _CRT_SECURE_NO_DEPRECATE
    _SCL_SECURE_NO_DEPRECATE)
  target_link_libraries(opk_hello_analog_aax PRIVATE odbc32 odbccp32 psapi)
  if(MSVC)
    # Keep incremental-link artifacts out of the bundle.
    target_link_options(opk_hello_analog_aax PRIVATE /INCREMENTAL:NO)
    set_target_properties(opk_hello_analog_aax PROPERTIES
      PDB_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/aax/pdb"
      COMPILE_PDB_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/aax/pdb")
  endif()

  set(_opk_aax_bundle "${CMAKE_BINARY_DIR}/aax/Hello Analog.aaxplugin")
  set_target_properties(opk_hello_analog_aax PROPERTIES
    PREFIX ""
    OUTPUT_NAME "Hello Analog"
    SUFFIX ".aaxplugin"
    RUNTIME_OUTPUT_DIRECTORY "${_opk_aax_bundle}/Contents/X64"
    LIBRARY_OUTPUT_DIRECTORY "${_opk_aax_bundle}/Contents/X64")
  add_custom_command(TARGET opk_hello_analog_aax POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "${_opk_aax_bundle}/Contents/Resources")
endif()

# ---------------------------------------------------------------------------
# Validator hook. Avid's DigiShell / AAX Validator replaces pluginval for AAX.
# DigiShell is only distributed through the Avid developer downloads, so it is
# not installed here; set these once it is:
#   cmake ... -DOPK_AAX_VALIDATOR_EXECUTABLE=".../DigiShell.exe" \
#             -DOPK_AAX_VALIDATOR_ARGS="<validator flags>" \
#             -DOPK_AAX_BUNDLE=".../Hello Analog.aaxplugin"
# ---------------------------------------------------------------------------
set(OPK_AAX_VALIDATOR_EXECUTABLE "" CACHE FILEPATH "Path to the AAX Validator / DigiShell executable")
set(OPK_AAX_VALIDATOR_ARGS "" CACHE STRING "Arguments passed to the validator before the bundle path")
set(OPK_AAX_BUNDLE "" CACHE PATH "Path to the .aaxplugin bundle to validate")

if(OPK_AAX_VALIDATOR_EXECUTABLE AND OPK_AAX_BUNDLE)
  add_custom_target(opk_aax_validate
    COMMAND "${OPK_AAX_VALIDATOR_EXECUTABLE}" ${OPK_AAX_VALIDATOR_ARGS} "${OPK_AAX_BUNDLE}"
    COMMENT "Validating AAX bundle: ${OPK_AAX_BUNDLE}"
    VERBATIM)
elseif(OPK_AAX_VALIDATOR_EXECUTABLE)
  message(STATUS "OPK: AAX validator found, but OPK_AAX_BUNDLE is not set")
endif()

message(STATUS "OPK: AAX SDK        = ${OPK_AAX_SDK_DIR}")

# ---------------------------------------------------------------------------
# Host-free tests of the adapter's audio bridge (Catch2, no Pro Tools needed).
# ---------------------------------------------------------------------------
add_executable(opk_aax_tests OpkAaxProcessorTests.cpp)
target_link_libraries(opk_aax_tests PRIVATE opk_aax_adapter opk_analog Catch2::Catch2WithMain)
target_include_directories(opk_aax_tests PRIVATE
  "${CMAKE_SOURCE_DIR}/examples/hello_analog"
  "${CMAKE_SOURCE_DIR}/examples/hello_analog/generated")
opk_apply_warnings(opk_aax_tests)
if(OPK_ENABLE_ASAN)
  opk_copy_windows_asan_runtime(opk_aax_tests)
endif()

list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")
include(Catch)
catch_discover_tests(opk_aax_tests)
