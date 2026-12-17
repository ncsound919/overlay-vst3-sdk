opk_add_vst3_plugin(opk_chop-station
  NAME "Chop Station"
  ENTRY "${CMAKE_CURRENT_SOURCE_DIR}/vst3/ChopStationVst3.cpp"
  INCLUDES
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/generated")

# Host-free Catch2 tests: the original ChopTests suite re-expressed on
# opk::Plugin, plus determinism, extremes, state and block-size checks.
add_executable(opk_chop_station_tests
  src/ChopStationPluginTests.cpp)
target_link_libraries(opk_chop_station_tests PRIVATE
  opk_core
  Catch2::Catch2WithMain)
target_include_directories(opk_chop_station_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
  "${CMAKE_CURRENT_SOURCE_DIR}/generated")
opk_apply_warnings(opk_chop_station_tests)

list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")
include(Catch)
catch_discover_tests(opk_chop_station_tests)
