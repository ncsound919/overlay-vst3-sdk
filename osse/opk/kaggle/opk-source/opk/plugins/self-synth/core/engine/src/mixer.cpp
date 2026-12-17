#include "selfsynth/engine/mixer.hpp"

#include <algorithm>

namespace selfsynth::engine {
namespace {

/// Sensible starting balance for a generated 80s-style arrangement: the pad
/// sits behind, the bass and lead carry the front, the kit fills the middle.
constexpr std::array<double, part_count> default_gains{0.70, 0.72, 0.90, 0.64, 0.78, 0.52, 0.46};
constexpr std::array<double, part_count> default_pans{-0.22, 0.18, 0.0, 0.28, 0.0, -0.34, 0.32};
/// Musical starting sends: the lead and pad get space, the bass stays dry. The
/// delay bus itself ships bypassed, so these change nothing until it is engaged.
constexpr std::array<double, part_count> default_delay_sends{0.18, 0.12, 0.0, 0.22,
                                                             0.0,  0.10, 0.16};

} // namespace

void Mixer::reset() noexcept {
    for (int index = 0; index < part_count; ++index) {
        gain_[static_cast<std::size_t>(index)].store(default_gains[static_cast<std::size_t>(index)],
                                                     std::memory_order_relaxed);
        pan_[static_cast<std::size_t>(index)].store(default_pans[static_cast<std::size_t>(index)],
                                                    std::memory_order_relaxed);
        muted_[static_cast<std::size_t>(index)].store(false, std::memory_order_relaxed);
        solo_[static_cast<std::size_t>(index)].store(false, std::memory_order_relaxed);
        delay_send_[static_cast<std::size_t>(index)].store(
            default_delay_sends[static_cast<std::size_t>(index)], std::memory_order_relaxed);
        peak_[static_cast<std::size_t>(index)].store(0.0F, std::memory_order_relaxed);
        rms_[static_cast<std::size_t>(index)].store(0.0F, std::memory_order_relaxed);
    }
    master_peak_.store(0.0F, std::memory_order_relaxed);
    master_rms_.store(0.0F, std::memory_order_relaxed);
}

void Mixer::set_gain(PartId part, double gain) noexcept {
    gain_[static_cast<std::size_t>(index_of(part))].store(std::clamp(gain, 0.0, 1.5),
                                                          std::memory_order_relaxed);
}

void Mixer::set_pan(PartId part, double pan) noexcept {
    pan_[static_cast<std::size_t>(index_of(part))].store(std::clamp(pan, -1.0, 1.0),
                                                         std::memory_order_relaxed);
}

void Mixer::set_muted(PartId part, bool muted) noexcept {
    muted_[static_cast<std::size_t>(index_of(part))].store(muted, std::memory_order_relaxed);
}

void Mixer::set_solo(PartId part, bool solo) noexcept {
    solo_[static_cast<std::size_t>(index_of(part))].store(solo, std::memory_order_relaxed);
}

void Mixer::set_delay_send(PartId part, double send) noexcept {
    delay_send_[static_cast<std::size_t>(index_of(part))].store(std::clamp(send, 0.0, 1.0),
                                                                std::memory_order_relaxed);
}

auto Mixer::channel(PartId part) const noexcept -> PartMixSnapshot {
    const auto index = static_cast<std::size_t>(index_of(part));
    PartMixSnapshot snapshot;
    snapshot.gain = gain_[index].load(std::memory_order_relaxed);
    snapshot.pan = pan_[index].load(std::memory_order_relaxed);
    snapshot.muted = muted_[index].load(std::memory_order_relaxed);
    snapshot.solo = solo_[index].load(std::memory_order_relaxed);
    snapshot.delay_send = delay_send_[index].load(std::memory_order_relaxed);
    return snapshot;
}

auto Mixer::any_solo() const noexcept -> bool {
    for (const auto &solo : solo_) {
        if (solo.load(std::memory_order_relaxed)) {
            return true;
        }
    }
    return false;
}

void Mixer::store_peak(PartId part, float peak) noexcept {
    peak_[static_cast<std::size_t>(index_of(part))].store(peak, std::memory_order_relaxed);
}

auto Mixer::peak(PartId part) const noexcept -> float {
    return peak_[static_cast<std::size_t>(index_of(part))].load(std::memory_order_relaxed);
}

void Mixer::store_master_peak(float peak) noexcept {
    master_peak_.store(peak, std::memory_order_relaxed);
}

auto Mixer::master_peak() const noexcept -> float {
    return master_peak_.load(std::memory_order_relaxed);
}

void Mixer::store_rms(PartId part, float rms) noexcept {
    rms_[static_cast<std::size_t>(index_of(part))].store(rms, std::memory_order_relaxed);
}

auto Mixer::rms(PartId part) const noexcept -> float {
    return rms_[static_cast<std::size_t>(index_of(part))].load(std::memory_order_relaxed);
}

void Mixer::store_master_rms(float rms) noexcept {
    master_rms_.store(rms, std::memory_order_relaxed);
}

auto Mixer::master_rms() const noexcept -> float {
    return master_rms_.load(std::memory_order_relaxed);
}

} // namespace selfsynth::engine
