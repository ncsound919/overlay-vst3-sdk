include(FetchContent)

# Catch2 is fetched once by the top-level CMakeLists.
add_executable(opk_core_tests opk_core_tests.cpp)
target_link_libraries(opk_core_tests PRIVATE opk_core Catch2::Catch2WithMain)
opk_apply_warnings(opk_core_tests)
if(OPK_ENABLE_ASAN)
  opk_copy_windows_asan_runtime(opk_core_tests)
endif()

# Register each TEST_CASE with CTest so failures are reported individually.
list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")
include(Catch)
catch_discover_tests(opk_core_tests)

# Host-side app interfaces (audio device, MIDI, settings, plugin host, window).
add_executable(opk_app_contract_tests opk_app_contract_tests.cpp)
target_link_libraries(opk_app_contract_tests PRIVATE opk_core Catch2::Catch2WithMain)
opk_apply_warnings(opk_app_contract_tests)
if(OPK_ENABLE_ASAN)
  opk_copy_windows_asan_runtime(opk_app_contract_tests)
endif()
catch_discover_tests(opk_app_contract_tests)

# Real platform backends: enumerates devices and runs a short silent render.
if(WIN32)
  add_executable(opk_app_host_smoke opk_app_host_smoke.cpp)
  target_link_libraries(opk_app_host_smoke PRIVATE opk_app_host Catch2::Catch2WithMain)
  target_compile_definitions(opk_app_host_smoke PRIVATE
    OPK_TEST_VST3_PLUGIN="${CMAKE_BINARY_DIR}/VST3/Release/Hello Analog.vst3")
  opk_apply_warnings(opk_app_host_smoke)
  if(OPK_ENABLE_ASAN)
    opk_copy_windows_asan_runtime(opk_app_host_smoke)
  endif()
  catch_discover_tests(opk_app_host_smoke)
endif()
