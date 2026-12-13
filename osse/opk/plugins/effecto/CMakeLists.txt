opk_add_vst3_plugin(opk_effecto
  NAME "Effecto"
  ENTRY "${CMAKE_CURRENT_SOURCE_DIR}/vst3/EffectoVst3.cpp"
  INCLUDES
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/generated")

# Host-free Catch2 tests: the original Effecto engine tests re-expressed on the
# OPK port, plus plugin-contract, determinism, extremes and state checks.
add_executable(opk_effecto_tests
  src/EffectoPluginTests.cpp)
target_link_libraries(opk_effecto_tests PRIVATE
  opk_core
  Catch2::Catch2WithMain)
target_include_directories(opk_effecto_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
  "${CMAKE_CURRENT_SOURCE_DIR}/generated")
opk_apply_warnings(opk_effecto_tests)

list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")
include(Catch)
catch_discover_tests(opk_effecto_tests)
