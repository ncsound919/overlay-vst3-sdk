#pragma once

#include "selfsynth/components/manifest.hpp"

#include <cstddef>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace selfsynth::components {

enum class SandboxStatus {
    ok = 0,
    /// The block exceeded the declared CPU budget; the block was discarded.
    over_budget,
    /// The component was terminated (repeated overruns or invalid output).
    terminated,
    /// The component wrote non-finite or out-of-range samples.
    invalid_output,
    not_found,
};

struct SandboxLimits {
    /// Used when a manifest declares no budget.
    double default_cpu_budget_percent{2.0};
    /// Consecutive overruns tolerated before termination.
    int max_overruns{3};
    int max_frames{1024};
};

struct SandboxStats {
    int blocks{0};
    int overruns{0};
    double worst_block_ms{0.0};
    bool terminated{false};
    bool invalid_output{false};
};

/// The audio-side contract a component runtime implements. `process` must not
/// allocate, lock, block or touch the filesystem; the host enforces that with a
/// per-block budget and an output check.
class IComponentRuntime {
  public:
    virtual ~IComponentRuntime() = default;

    [[nodiscard]] virtual auto prepare(double sample_rate, int max_frames) -> bool = 0;
    virtual void process(std::span<float> left, std::span<float> right) noexcept = 0;
};

/// Runs component runtimes with a hard per-block budget and output validation.
///
/// Audio safety: a component writes into preallocated scratch buffers. The block
/// is only copied back when it finished inside budget and produced finite,
/// in-range samples, so a hostile or over-budget component can never alter what
/// the user hears.
class SandboxHost {
  public:
    explicit SandboxHost(SandboxLimits limits = {});
    ~SandboxHost();

    SandboxHost(const SandboxHost &) = delete;
    auto operator=(const SandboxHost &) -> SandboxHost & = delete;

    [[nodiscard]] auto load(std::string id, std::unique_ptr<IComponentRuntime> runtime,
                            const Manifest &manifest, double sample_rate, int max_frames) -> bool;

    [[nodiscard]] auto unload(std::string_view id) -> bool;

    [[nodiscard]] auto process(std::string_view id, std::span<float> left,
                               std::span<float> right) -> SandboxStatus;

    [[nodiscard]] auto stats(std::string_view id) const -> const SandboxStats *;
    [[nodiscard]] auto is_active(std::string_view id) const -> bool;
    [[nodiscard]] auto active_count() const noexcept -> std::size_t;
    [[nodiscard]] auto capabilities(std::string_view id) const -> CapabilitySet;

  private:
    struct Entry {
        std::unique_ptr<IComponentRuntime> runtime{};
        Manifest manifest{};
        SandboxStats stats{};
        std::vector<float> scratch_left{};
        std::vector<float> scratch_right{};
        double sample_rate{48000.0};
        double budget_percent{2.0};
        int max_frames{0};
    };

    std::map<std::string, Entry, std::less<>> entries_{};
    SandboxLimits limits_{};
};

} // namespace selfsynth::components
