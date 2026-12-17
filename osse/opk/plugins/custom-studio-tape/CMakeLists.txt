# Custom Studio Tape: OPK port of the JUCE tape machine.
#
# The DSP lives in a static library so the VST3 module and the host-free test
# executable compile it once.

set(OPK_CUSTOM_STUDIO_TAPE_SOURCES
  src/CustomStudioTapePlugin.cpp
  src/dsp/ComponentSpec.cpp
  src/dsp/MachineData.cpp
  src/dsp/ComponentFactory.cpp
  src/dsp/ChassisComponent.cpp
  src/dsp/TransportComponent.cpp
  src/dsp/CapstanComponent.cpp
  src/dsp/EraseHeadComponent.cpp
  src/dsp/RecordHeadComponent.cpp
  src/dsp/PlayHeadComponent.cpp
  src/dsp/PreampInComponent.cpp
  src/dsp/PreampOutComponent.cpp
  src/dsp/ReplayEqComponent.cpp
  src/dsp/TapeFormulaComponent.cpp
  src/dsp/MeterBridgeComponent.cpp
  src/dsp/KnobSetComponent.cpp
  src/dsp/SummingMaster.cpp
  src/dsp/NeuralCapture.cpp)

# nlohmann/json is already fetched by the WebView2 host (a dependency of the
# VST3 adapter); the plugin reuses that target instead of vendoring a copy.
if(NOT TARGET nlohmann_json::nlohmann_json)
  message(FATAL_ERROR "Custom Studio Tape needs nlohmann_json (built with the VST3 adapter).")
endif()

add_library(opk_custom_studio_tape_dsp STATIC ${OPK_CUSTOM_STUDIO_TAPE_SOURCES})
target_include_directories(opk_custom_studio_tape_dsp PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
  "${CMAKE_CURRENT_SOURCE_DIR}/generated")
target_link_libraries(opk_custom_studio_tape_dsp PUBLIC
  opk_core
  nlohmann_json::nlohmann_json)
opk_apply_warnings(opk_custom_studio_tape_dsp)

opk_add_vst3_plugin(opk_custom-studio-tape
  NAME "Custom Studio Tape"
  ENTRY "${CMAKE_CURRENT_SOURCE_DIR}/vst3/CustomStudioTapeVst3.cpp"
  INCLUDES
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/generated")
target_link_libraries(opk_custom-studio-tape PRIVATE opk_custom_studio_tape_dsp)

# Host-free tests (Catch2 is fetched by the top-level CMakeLists).
add_executable(opk_custom_studio_tape_tests src/CustomStudioTapePluginTests.cpp)
target_link_libraries(opk_custom_studio_tape_tests PRIVATE
  opk_custom_studio_tape_dsp
  Catch2::Catch2WithMain)
opk_apply_warnings(opk_custom_studio_tape_tests)

list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")
include(Catch)
catch_discover_tests(opk_custom_studio_tape_tests)
