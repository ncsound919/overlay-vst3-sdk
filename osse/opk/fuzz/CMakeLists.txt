if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  message(FATAL_ERROR "OPK: OPK_BUILD_FUZZERS requires Clang (libFuzzer).")
endif()

# On Windows, run CMake from a vcvars64 shell so the MSVC runtime and Windows
# SDK libraries are on the link line (same requirement as the msvc preset).
set(OPK_FUZZ_SANITIZERS fuzzer,address)
if(NOT WIN32)
  set(OPK_FUZZ_SANITIZERS fuzzer,address,undefined)
endif()

add_executable(opk_state_fuzzer state_fuzz.cpp)
target_link_libraries(opk_state_fuzzer PRIVATE opk_analog)
target_include_directories(opk_state_fuzzer PRIVATE
  "${CMAKE_SOURCE_DIR}/examples/hello_analog"
  "${CMAKE_SOURCE_DIR}/examples/hello_analog/generated")
opk_apply_warnings(opk_state_fuzzer)
target_compile_options(opk_state_fuzzer PRIVATE
  "-fsanitize=${OPK_FUZZ_SANITIZERS}" -fno-omit-frame-pointer)
target_link_options(opk_state_fuzzer PRIVATE "-fsanitize=${OPK_FUZZ_SANITIZERS}")

# libFuzzer always links ASan here, so the runtime DLL is needed regardless of
# OPK_ENABLE_ASAN.
opk_copy_windows_asan_runtime(opk_state_fuzzer)
