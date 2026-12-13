opk_add_vst3_plugin(opk_nexus-reverb
  NAME "Nexus Reverb"
  ENTRY "${CMAKE_CURRENT_SOURCE_DIR}/vst3/NexusReverbVst3.cpp"
  INCLUDES
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/generated")

# Host-free tests (Catch2 is fetched by the top-level CMakeLists).
add_executable(opk_nexus_reverb_tests
  src/NexusReverbPluginTests.cpp)
target_link_libraries(opk_nexus_reverb_tests PRIVATE
  opk_core
  Catch2::Catch2WithMain)
target_include_directories(opk_nexus_reverb_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
  "${CMAKE_CURRENT_SOURCE_DIR}/generated")
opk_apply_warnings(opk_nexus_reverb_tests)

list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")
include(Catch)
catch_discover_tests(opk_nexus_reverb_tests)
