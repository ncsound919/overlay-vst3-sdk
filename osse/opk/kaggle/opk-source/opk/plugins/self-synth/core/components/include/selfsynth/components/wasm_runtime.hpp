#pragma once

#include "selfsynth/components/sandbox.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace selfsynth::components {

/// A component runtime that executes a WebAssembly module inside the WAMR
/// classic interpreter, behind the same `IComponentRuntime` contract the
/// native runtimes use.
///
/// Sandbox contract, enforced at `prepare()` time:
/// - the module must declare **no imports** (no WASI, no host calls, so no
///   file, network, clock or entropy access from inside the sandbox);
/// - the module must export linear memory `"memory"` and a function
///   `"process"` with signature `(i32 left_ptr, i32 right_ptr, i32 frames)`.
/// Audio is copied into linear memory before the call and back out after it.
/// A trap leaves the host buffers untouched, so the block degrades to
/// passthrough and the host's budget/NaN checks still apply.
///
/// Threading: the runtime is used from the preparing thread and the audio
/// thread. Per-thread WAMR state is set up lazily; the first audio block
/// pays a one-time setup cost.
class WasmComponentRuntime : public IComponentRuntime {
  public:
    explicit WasmComponentRuntime(std::vector<std::uint8_t> module_bytes);
    ~WasmComponentRuntime() override;

    WasmComponentRuntime(const WasmComponentRuntime &) = delete;
    auto operator=(const WasmComponentRuntime &) -> WasmComponentRuntime & = delete;
    WasmComponentRuntime(WasmComponentRuntime &&) = delete;
    auto operator=(WasmComponentRuntime &&) -> WasmComponentRuntime & = delete;

    [[nodiscard]] auto prepare(double sample_rate, int max_frames) -> bool override;
    void process(std::span<float> left, std::span<float> right) noexcept override;

    /// True once a module is loaded, validated and instantiated.
    [[nodiscard]] auto valid() const noexcept -> bool;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace selfsynth::components
