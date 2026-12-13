add_executable(opk_hello_analog_tests hello_analog_test.cpp)
target_include_directories(opk_hello_analog_tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/generated")
target_link_libraries(opk_hello_analog_tests PRIVATE opk_analog Catch2::Catch2WithMain)
opk_apply_warnings(opk_hello_analog_tests)
if(OPK_ENABLE_ASAN)
  opk_copy_windows_asan_runtime(opk_hello_analog_tests)
endif()

list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")
include(Catch)
catch_discover_tests(opk_hello_analog_tests)
