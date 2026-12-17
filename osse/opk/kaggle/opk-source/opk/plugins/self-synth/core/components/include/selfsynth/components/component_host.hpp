#pragma once

#include "selfsynth/components/registry.hpp"
#include "selfsynth/components/sandbox.hpp"

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace selfsynth::components {

struct ActivationResult {
    bool ok{false};
    std::string error{};

    friend auto operator==(const ActivationResult &,
                           const ActivationResult &) noexcept -> bool = default;
};

/// Connects an installed record to a running sandbox runtime: reads the
/// component payload from disk, wraps it in `WasmComponentRuntime` and loads it
/// into a `SandboxHost` under the component id.
///
/// Lifecycle calls (`activate`, `deactivate`, `audio_chain`) read files and
/// allocate, so call them from a worker thread. `process` is the audio-thread
/// entry point and does neither; it is a straight forward to the sandbox, which
/// owns the budget, scratch buffers and output validation.
class ComponentHost {
  public:
    explicit ComponentHost(ComponentRegistry &registry, SandboxLimits limits = {});

    ComponentHost(const ComponentHost &) = delete;
    auto operator=(const ComponentHost &) -> ComponentHost & = delete;
    ComponentHost(ComponentHost &&) = delete;
    auto operator=(ComponentHost &&) -> ComponentHost & = delete;

    /// Loads `id` from the registry and starts it in the sandbox. Activating the
    /// same id again replaces the previous instance. Refuses components that do
    /// not declare the audio capability, whose payload is missing or unreadable,
    /// or whose module the sandbox rejects.
    [[nodiscard]] auto activate(std::string_view id, double sample_rate,
                                int max_frames) -> ActivationResult;

    [[nodiscard]] auto deactivate(std::string_view id) -> bool;

    [[nodiscard]] auto process(std::string_view id, std::span<float> left,
                               std::span<float> right) -> SandboxStatus;

    [[nodiscard]] auto sandbox() noexcept -> SandboxHost & { return sandbox_; }
    [[nodiscard]] auto sandbox() const noexcept -> const SandboxHost & { return sandbox_; }

    /// Every installed component that declares the audio capability, in
    /// dependency-first order: the chain the engine should run.
    [[nodiscard]] auto audio_chain() const -> std::vector<std::string>;

  private:
    ComponentRegistry *registry_{nullptr};
    SandboxHost sandbox_;
};

} // namespace selfsynth::components
