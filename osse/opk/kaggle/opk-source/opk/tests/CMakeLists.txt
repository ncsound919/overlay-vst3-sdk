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
