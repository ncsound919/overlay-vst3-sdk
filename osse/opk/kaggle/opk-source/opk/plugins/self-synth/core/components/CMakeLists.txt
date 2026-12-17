# Component packaging, signing and sandbox budget (SELF-SYNTH §7).
#
# Ed25519: orlp/ed25519, zlib licence (Tier A). Pinned by commit and compiled
# from source here because the upstream repository ships no CMake project.
CPMAddPackage(
  NAME ed25519
  GITHUB_REPOSITORY orlp/ed25519
  GIT_TAG b1f19fab4aebe607805620d25a5e42566ce46a0e
  DOWNLOAD_ONLY YES
)

add_library(selfsynth_ed25519 STATIC
  ${ed25519_SOURCE_DIR}/src/fe.c
  ${ed25519_SOURCE_DIR}/src/ge.c
  ${ed25519_SOURCE_DIR}/src/keypair.c
  ${ed25519_SOURCE_DIR}/src/sc.c
  ${ed25519_SOURCE_DIR}/src/sha512.c
  ${ed25519_SOURCE_DIR}/src/sign.c
  ${ed25519_SOURCE_DIR}/src/verify.c
)

target_include_directories(selfsynth_ed25519 PUBLIC ${ed25519_SOURCE_DIR}/src)

# Third-party C: keep the repo's -Werror policy off this target only.
if(MSVC)
  target_compile_options(selfsynth_ed25519 PRIVATE /W3)
endif()

# WAMR: WebAssembly Micro Runtime (Apache-2.0, Tier A) — the component sandbox
# runtime. Classic interpreter only: no AOT/JIT (needs LLVM), no SIMD (needs the
# SIMDe submodule), no WASI/libc-builtin (sandboxed DSP modules import nothing).
# The vmlib target is wired below after inspecting runtime_lib.cmake.
CPMAddPackage(
  NAME wamr
  GITHUB_REPOSITORY bytecodealliance/wasm-micro-runtime
  GIT_TAG WAMR-2.4.5
  DOWNLOAD_ONLY YES
)

# vmcore static library: classic interpreter only. Platform/target follow the
# host; AOT/JIT need LLVM, SIMD needs the SIMDe submodule, and sandboxed DSP
# modules must not import WASI/libc at all.
if(CMAKE_SYSTEM_NAME STREQUAL "Android")
  set(_selfsynth_wamr_platform "android")
elseif(WIN32)
  set(_selfsynth_wamr_platform "windows")
elseif(APPLE)
  set(_selfsynth_wamr_platform "darwin")
else()
  set(_selfsynth_wamr_platform "linux")
endif()
set(WAMR_BUILD_PLATFORM "${_selfsynth_wamr_platform}")
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64|ARM64)$")
  set(WAMR_BUILD_TARGET "AARCH64")
elseif(CMAKE_SIZEOF_VOID_P EQUAL 8)
  set(WAMR_BUILD_TARGET "X86_64")
else()
  set(WAMR_BUILD_TARGET "X86_32")
endif()
set(WAMR_BUILD_INTERP 1)
set(WAMR_BUILD_FAST_INTERP 0)
set(WAMR_BUILD_AOT 0)
set(WAMR_BUILD_JIT 0)
set(WAMR_BUILD_FAST_JIT 0)
set(WAMR_BUILD_SIMD 0)
set(WAMR_BUILD_LIBC_BUILTIN 0)
set(WAMR_BUILD_LIBC_WASI 0)
set(WAMR_BUILD_LIBC_UVWASI 0)
set(WAMR_BUILD_LIB_PTHREAD 0)
set(WAMR_BUILD_THREAD_MGR 0)
set(WAMR_BUILD_DEBUG_INTERP 0)
if(MINGW)
  # MinGW GCC does not support MSVC __try/__except SEH used by WAMR HW bound checks.
  set(WAMR_DISABLE_HW_BOUND_CHECK 1)
endif()
set(WAMR_ROOT_DIR "${wamr_SOURCE_DIR}")
include("${wamr_SOURCE_DIR}/build-scripts/runtime_lib.cmake")
add_library(selfsynth_wamr STATIC ${WAMR_RUNTIME_LIB_SOURCE})
target_include_directories(selfsynth_wamr PUBLIC "${wamr_SOURCE_DIR}/core/iwasm/include")
unset(_selfsynth_wamr_platform)

# Third-party C: keep the repo's -Werror policy off this target only.
if(MSVC)
  target_compile_options(selfsynth_wamr PRIVATE /W1)
else()
  target_compile_options(selfsynth_wamr PRIVATE -w)
endif()

add_library(selfsynth_components STATIC
  src/component_host.cpp
  src/manifest.cpp
  src/sandbox_chain.cpp
  src/registry.cpp
  src/sandbox.cpp
  src/signature.cpp
  src/version.cpp
  src/wasm_runtime.cpp
)

target_include_directories(selfsynth_components PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(selfsynth_components
  PRIVATE
    selfsynth_ed25519
    selfsynth_wamr
    nlohmann_json::nlohmann_json
  # `SandboxChain` implements the engine's `IAudioChain`, so the engine header is
  # part of this module's public surface. The engine does not depend back on
  # components, so there is no cycle.
  PUBLIC
    selfsynth_engine
)

target_compile_features(selfsynth_components PUBLIC cxx_std_20)

if(MSVC)
  target_compile_options(selfsynth_components PRIVATE /W4 /WX /permissive-)
else()
  target_compile_options(selfsynth_components PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
