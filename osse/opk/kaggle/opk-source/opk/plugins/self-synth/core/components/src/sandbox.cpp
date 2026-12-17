#include "selfsynth/components/sandbox.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <utility>
#include <vector>

namespace selfsynth::components {

SandboxHost::SandboxHost(SandboxLimits limits) : limits_(limits) {}

SandboxHost::~SandboxHost() = default;

auto SandboxHost::load(std::string id, std::unique_ptr<IComponentRuntime> runtime,
                       const Manifest &manifest, double sample_rate, int max_frames) -> bool {
    if (id.empty() || runtime == nullptr || !(sample_rate > 0.0) || max_frames <= 0 ||
        max_frames > limits_.max_frames) {
        return false;
    }
    if ((manifest.capabilities.mask & ~all_capabilities) != 0U) {
        return false;
    }
    if (!runtime->prepare(sample_rate, max_frames)) {
        return false;
    }

    Entry entry;
    entry.runtime = std::move(runtime);
    entry.manifest = manifest;
    entry.sample_rate = sample_rate;
    entry.budget_percent = manifest.cpu_budget_percent > 0.0 ? manifest.cpu_budget_percent
                                                             : limits_.default_cpu_budget_percent;
    entry.max_frames = max_frames;
    entry.scratch_left.assign(static_cast<std::size_t>(max_frames), 0.0F);
    entry.scratch_right.assign(static_cast<std::size_t>(max_frames), 0.0F);

    entries_[std::move(id)] = std::move(entry);
    return true;
}

auto SandboxHost::unload(std::string_view id) -> bool {
    return entries_.erase(std::string{id}) > 0U;
}

auto SandboxHost::process(std::string_view id, std::span<float> left,
                          std::span<float> right) -> SandboxStatus {
    const auto found = entries_.find(id);
    if (found == entries_.end()) {
        return SandboxStatus::not_found;
    }

    auto &entry = found->second;
    if (entry.stats.terminated) {
        return SandboxStatus::terminated;
    }

    const auto frames = left.size();
    if (frames == 0 || frames != right.size() ||
        frames > static_cast<std::size_t>(entry.max_frames)) {
        return SandboxStatus::not_found;
    }

    // A component writes only into scratch. Nothing reaches the caller's
    // buffers until the block has passed both the budget and output checks.
    std::copy(left.begin(), left.end(), entry.scratch_left.begin());
    std::copy(right.begin(), right.end(), entry.scratch_right.begin());

    const auto start = std::chrono::steady_clock::now();
    entry.runtime->process(std::span<float>{entry.scratch_left.data(), frames},
                           std::span<float>{entry.scratch_right.data(), frames});
    const auto elapsed =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();

    ++entry.stats.blocks;

    double worst = 0.0;
    for (std::size_t index = 0; index < frames; ++index) {
        const auto left_sample = entry.scratch_left[index];
        const auto right_sample = entry.scratch_right[index];
        const auto finite = std::isfinite(left_sample) && std::isfinite(right_sample);
        const auto bounded = std::abs(left_sample) <= 16.0F && std::abs(right_sample) <= 16.0F;
        worst = std::max({worst, std::abs(static_cast<double>(left_sample)),
                          std::abs(static_cast<double>(right_sample))});
        if (!finite || !bounded) {
            entry.stats.invalid_output = true;
            entry.stats.terminated = true;
            entry.runtime.reset();
            return SandboxStatus::invalid_output;
        }
    }

    const auto allowed_ms =
        static_cast<double>(frames) / entry.sample_rate * 1000.0 * (entry.budget_percent / 100.0);
    if (elapsed > allowed_ms) {
        ++entry.stats.overruns;
        entry.stats.worst_block_ms = std::max(entry.stats.worst_block_ms, elapsed);
        if (entry.stats.overruns > limits_.max_overruns) {
            entry.stats.terminated = true;
            entry.runtime.reset();
            return SandboxStatus::terminated;
        }
        return SandboxStatus::over_budget;
    }

    // A block inside budget clears the streak: `max_overruns` tolerates
    // consecutive overruns, not a lifetime total, so a component that recovers
    // is never retired for overruns it already recovered from.
    entry.stats.overruns = 0;
    entry.stats.worst_block_ms = std::max(entry.stats.worst_block_ms, elapsed);
    std::copy(entry.scratch_left.begin(), entry.scratch_left.begin() + frames, left.begin());
    std::copy(entry.scratch_right.begin(), entry.scratch_right.begin() + frames, right.begin());
    return SandboxStatus::ok;
}

auto SandboxHost::stats(std::string_view id) const -> const SandboxStats * {
    const auto found = entries_.find(id);
    return found == entries_.end() ? nullptr : &found->second.stats;
}

auto SandboxHost::is_active(std::string_view id) const -> bool {
    const auto found = entries_.find(id);
    return found != entries_.end() && found->second.runtime != nullptr &&
           !found->second.stats.terminated;
}

auto SandboxHost::active_count() const noexcept -> std::size_t {
    std::size_t count = 0;
    for (const auto &[id, entry] : entries_) {
        (void)id;
        if (entry.runtime != nullptr && !entry.stats.terminated) {
            ++count;
        }
    }
    return count;
}

auto SandboxHost::capabilities(std::string_view id) const -> CapabilitySet {
    const auto found = entries_.find(id);
    return found == entries_.end() ? CapabilitySet{} : found->second.manifest.capabilities;
}

} // namespace selfsynth::components
