cmake_minimum_required(VERSION 3.20)
project(synth_foundation LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_library(synth_foundation INTERFACE)
target_include_directories(synth_foundation INTERFACE
  ${CMAKE_CURRENT_SOURCE_DIR}/include
)

if(CMAKE_SOURCE_DIR STREQUAL PROJECT_SOURCE_DIR)
  enable_testing()
  add_executable(synth_foundation_tests
    tests/synth_foundation_tests.cpp
  )
  target_link_libraries(synth_foundation_tests PRIVATE synth_foundation)
  add_test(NAME synth_foundation_tests COMMAND synth_foundation_tests)
endif()
