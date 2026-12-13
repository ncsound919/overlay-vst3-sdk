# Locates the workspace libraries OPK builds on. Every path is a cache
# variable so a clean checkout can point at its own copies.
#
# Defaults assume OPK lives at <workspace>/osse/opk and the shared libraries
# at <workspace>/analog and <workspace>/shared/synth-foundation.

# Pinned, known-good AnalogCore.hpp. The canonical analog/AnalogCore.hpp is
# currently newer but does not compile (declaration order), so OPK vendors a
# working copy until it is re-synced. Override to point at analog/ directly.
set(OPK_ANALOG_DIR
  "${CMAKE_CURRENT_LIST_DIR}/../third_party/analog"
  CACHE PATH "Path containing AnalogCore.hpp")

set(OPK_SYNTH_FOUNDATION_DIR
  "${CMAKE_CURRENT_LIST_DIR}/../../../shared/synth-foundation"
  CACHE PATH "Path to shared/synth-foundation")

set(OPK_VST3_SDK_DIR
  ""
  CACHE PATH "Path to the VST3 SDK (only needed by adapters/vst3)")

set(OPK_AAX_SDK_DIR
  ""
  CACHE PATH "Path to the AAX SDK (only needed by adapters/aax)")

# WebView2 SDK (UI host on Windows). Discovered from the NuGet cache unless set.
set(OPK_WEBVIEW2_DIR "" CACHE PATH "Path to the Microsoft.Web.WebView2 NuGet package")
if(NOT OPK_WEBVIEW2_DIR)
  file(GLOB _opk_webview2_candidates LIST_DIRECTORIES true
    "C:/Users/Asus/AppData/Local/PackageManagement/NuGet/Packages/Microsoft.Web.WebView2.*")
  if(_opk_webview2_candidates)
    list(SORT _opk_webview2_candidates)
    list(GET _opk_webview2_candidates -1 _opk_webview2_latest)
    set(OPK_WEBVIEW2_DIR "${_opk_webview2_latest}" CACHE PATH
      "Path to the Microsoft.Web.WebView2 NuGet package" FORCE)
  endif()
endif()

get_filename_component(OPK_ANALOG_DIR "${OPK_ANALOG_DIR}" ABSOLUTE)
get_filename_component(OPK_SYNTH_FOUNDATION_DIR "${OPK_SYNTH_FOUNDATION_DIR}" ABSOLUTE)

if(NOT EXISTS "${OPK_ANALOG_DIR}/AnalogCore.hpp")
  message(FATAL_ERROR
    "OPK: AnalogCore.hpp not found in OPK_ANALOG_DIR='${OPK_ANALOG_DIR}'.\n"
    "Pass -DOPK_ANALOG_DIR=<workspace>/analog.")
endif()

if(NOT EXISTS "${OPK_SYNTH_FOUNDATION_DIR}/CMakeLists.txt")
  message(FATAL_ERROR
    "OPK: synth-foundation not found in OPK_SYNTH_FOUNDATION_DIR='${OPK_SYNTH_FOUNDATION_DIR}'.\n"
    "Pass -DOPK_SYNTH_FOUNDATION_DIR=<workspace>/shared/synth-foundation.")
endif()

if(NOT TARGET synth_foundation)
  add_subdirectory("${OPK_SYNTH_FOUNDATION_DIR}"
    "${CMAKE_BINARY_DIR}/_opk_deps/synth_foundation"
    EXCLUDE_FROM_ALL)
endif()

message(STATUS "OPK: analog       = ${OPK_ANALOG_DIR}")
message(STATUS "OPK: synth-foundation = ${OPK_SYNTH_FOUNDATION_DIR}")
