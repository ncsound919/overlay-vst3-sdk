#include "selfsynth/components/sandbox_chain.hpp"

#include <cstddef>
#include <utility>

namespace selfsynth::components {

SandboxChain::SandboxChain(ComponentHost &host) : host_(&host) {}

void SandboxChain::set_chain(std::vector<std::string> ids) {
    slots_[static_cast<std::size_t>(write_slot_)] = std::move(ids);
    active_slot_.store(write_slot_, std::memory_order_release);
    write_slot_ = (write_slot_ + 1) % slot_count;
}

auto SandboxChain::chain() const -> std::vector<std::string> {
    return slots_[static_cast<std::size_t>(active_slot_.load(std::memory_order_acquire))];
}

void SandboxChain::process(engine::Sample *left, engine::Sample *right, int frames) noexcept {
    if (host_ == nullptr || left == nullptr || right == nullptr || frames <= 0) {
        return;
    }

    const auto &ids =
        slots_[static_cast<std::size_t>(active_slot_.load(std::memory_order_acquire))];
    const std::span<float> left_span{left, static_cast<std::size_t>(frames)};
    const std::span<float> right_span{right, static_cast<std::size_t>(frames)};

    // The sandbox owns budget, termination and output validation: a failed
    // component leaves the block untouched and the chain carries on, so one
    // hostile entry can never silence or corrupt the others.
    for (const auto &id : ids) {
        (void)host_->process(id, left_span, right_span);
    }
}

} // namespace selfsynth::components
