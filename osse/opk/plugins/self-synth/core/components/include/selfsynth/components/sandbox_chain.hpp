#pragma once

#include "selfsynth/components/component_host.hpp"
#include "selfsynth/engine/engine.hpp"

#include <array>
#include <atomic>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace selfsynth::components {

/// Presents a `ComponentHost` as an engine audio chain, so sandboxed components
/// actually process the rendered mix.
///
/// Threading: `set_chain` hands the audio thread a new list without locking.
/// The list is written into the idle slot and published with a single atomic
/// store; the audio thread reads the active slot, which is only rewritten two
/// publications later (the same discipline the engine uses for progressions).
class SandboxChain final : public engine::IAudioChain {
  public:
    explicit SandboxChain(ComponentHost &host);

    SandboxChain(const SandboxChain &) = delete;
    auto operator=(const SandboxChain &) -> SandboxChain & = delete;

    /// Installs the ordered chain. Call from a non-audio thread; the audio thread
    /// picks the new list up on its next block.
    void set_chain(std::vector<std::string> ids);

    /// The list the audio thread is currently running.
    [[nodiscard]] auto chain() const -> std::vector<std::string>;

    void process(engine::Sample *left, engine::Sample *right, int frames) noexcept override;

  private:
    static constexpr int slot_count = 3;

    ComponentHost *host_{nullptr};
    std::array<std::vector<std::string>, slot_count> slots_{};
    std::atomic<int> active_slot_{0};
    int write_slot_{1};
};

} // namespace selfsynth::components
