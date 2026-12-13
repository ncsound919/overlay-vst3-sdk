# Speed tools

What is installed on this machine, what OPK uses, and what to add.

## Available now

| Tool | Where | Licence | Use in OPK |
|---|---|---|---|
| Ninja | WinGet | MIT | default generator; already wired in the presets |
| CMake presets | CMake 4.4 | BSD-3 | one command per toolchain |
| ccache | WinLibs MinGW | GPL-3.0 | cache C++ objects: `-DOPK_USE_CCACHE=ON` |
| lld-link | `C:\Program Files\LLVM\bin` | Apache-2.0 (LLVM) | much faster MSVC linking: pass `-DCMAKE_LINKER="C:/Program Files/LLVM/bin/lld-link.exe"` |
| hyperfine | WinGet | Apache-2.0 | measure build/render/CLI commands before optimizing |
| watchexec | WinGet | Apache-2.0 | rebuild/test loops on file changes |
| Bun | `C:\tools\bun` | MIT | codegen, verify harness, UI package manager |
| Vite / esbuild | UI package | MIT | fast single-file React builds |

## Useful commands

```powershell
# faster C++ rebuilds (GCC/MinGW)
cmake -S opk -B opk/build/debug -G Ninja -DOPK_USE_CCACHE=ON

# faster MSVC linking
cmd /c 'call "...\vcvars64.bat" && cmake -S opk -B opk/build/msvc -G Ninja -DCMAKE_LINKER="C:/Program Files/LLVM/bin/lld-link.exe"'

# rebuild + verify whenever C++, TS or schema files change
watchexec -e h,cpp,ts,tsx,json -- bun tools/opk-verify/verify.ts --build-dir build/msvc

# measure before changing anything
hyperfine --warmup 1 "cmake --build opk/build/msvc --target opk_hello_analog"

# unity builds when the C++ core grows
cmake -S opk -B opk/build/debug -DOPK_UNITY_BUILD=ON
```

## Not installed, worth adding

| Tool | Licence | Why |
|---|---|---|
| sccache | Apache-2.0 | shared/remote object cache; better than ccache for MSVC and CI |
| mold | MIT | fastest ELF linker on Linux builds |
| ccache-action / sccache-action | MIT | cache the compiler in GitHub Actions |
| just | MIT | a small task runner if `opk verify` verbs grow |

## Already integrated

- `opk verify` is the fast feedback loop: one command for codegen, tests,
  cppcheck, UI build, bundle, validator and pluginval.
- `opk_codegen` / `opk_codegen_check` CMake targets regenerate or check the
  declarative outputs.
- Codegen outputs are committed, so an SDK build never needs Bun.
