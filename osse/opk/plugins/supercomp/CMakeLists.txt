# SuperComp on OPK.
#
# The DSP core is a pinned copy of the upstream SuperComp library
# (C:\Users\Asus\Downloads\SuperComp\src\dsp) built as SuperComp::dsp; the OPK
# adapter supplies the VST3 shell, parameter model and WebView UI.

add_subdirectory(dsp)

# Embed the shipped calibration profiles as string literals. Configure-time:
# re-run CMake after changing calibration/*.json.
file(GLOB SUPERCOMP_CALIBRATION_FILES CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/calibration/*.json")
list(SORT SUPERCOMP_CALIBRATION_FILES)
if(NOT SUPERCOMP_CALIBRATION_FILES)
  message(FATAL_ERROR "SuperComp: no calibration profiles in calibration/*.json")
endif()
set(_supercomp_cal_header "${CMAKE_CURRENT_BINARY_DIR}/SuperCompCalibrationData.h")
set(_supercomp_cal_text "// Generated from calibration/*.json by CMake. Do not edit.
#pragma once

namespace opk::plugins::calibration {

struct EmbeddedProfile { const char* model; const char* json; };

inline constexpr EmbeddedProfile kProfiles[] = {
")
foreach(_file IN LISTS SUPERCOMP_CALIBRATION_FILES)
  get_filename_component(_model "${_file}" NAME_WE)
  file(READ "${_file}" _json)
  string(APPEND _supercomp_cal_text "    {\"${_model}\", R\"SUPERCOMPJSON(${_json})SUPERCOMPJSON\"},
")
endforeach()
string(APPEND _supercomp_cal_text "};

} // namespace opk::plugins::calibration
")
file(WRITE "${_supercomp_cal_header}" "${_supercomp_cal_text}")

opk_add_vst3_plugin(opk_supercomp
  NAME "SuperComp"
  ENTRY "${CMAKE_CURRENT_SOURCE_DIR}/vst3/SuperCompVst3.cpp"
  UI_BUNDLE "${CMAKE_CURRENT_SOURCE_DIR}/ui/index.html"
  INCLUDES
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/generated"
    "${CMAKE_CURRENT_BINARY_DIR}")

target_link_libraries(opk_supercomp PRIVATE SuperComp::dsp)

# Host-free plugin tests (Catch2 is fetched by the top-level CMakeLists).
add_executable(opk_supercomp_tests tests/SuperCompPluginTests.cpp)
target_include_directories(opk_supercomp_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
  "${CMAKE_CURRENT_SOURCE_DIR}/generated"
  "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(opk_supercomp_tests PRIVATE
  opk_core
  SuperComp::dsp
  Catch2::Catch2WithMain)
opk_apply_warnings(opk_supercomp_tests)

list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")
include(Catch)
catch_discover_tests(opk_supercomp_tests)
