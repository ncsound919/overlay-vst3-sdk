add_executable(opk_benchmarks opk_benchmarks.cpp)
target_link_libraries(opk_benchmarks PRIVATE opk_analog benchmark::benchmark)
target_include_directories(opk_benchmarks PRIVATE "${CMAKE_SOURCE_DIR}/examples/hello_analog")
opk_apply_warnings(opk_benchmarks)
