#include "selfsynth/engine/sample_player.hpp"

#include <algorithm>
#include <cmath>

namespace selfsynth::engine {

auto default_oneshot_buffer() noexcept -> OneShotBuffer & {
    static OneShotBuffer instance{};
    return instance;
}

void SamplePlayer::prepare(double sample_rate) noexcept {
    sample_rate_ = std::max(1.0, sample_rate);
    if (buffer_ == nullptr) {
        buffer_ = &default_oneshot_buffer();
    }
}

void SamplePlayer::load(const float *data, std::size_t count, double root_midi) noexcept {
    auto *target =
        buffer_ != nullptr ? const_cast<OneShotBuffer *>(buffer_) : &default_oneshot_buffer();
    if (data == nullptr || count == 0) {
        target->count.store(0, std::memory_order_release);
        return;
    }
    target->root_midi = root_midi;
    const auto frames = std::min(count, OneShotBuffer::max_samples);
    for (std::size_t i = 0; i < frames; ++i) {
        target->samples[i] = data[i];
    }
    target->count.store(frames, std::memory_order_release);
}

auto SamplePlayer::ready() const noexcept -> bool {
    const auto *buf = buffer_ != nullptr ? buffer_ : &default_oneshot_buffer();
    return buf->count.load(std::memory_order_acquire) > 0;
}

void SamplePlayer::note_on(double midi, float velocity) noexcept {
    const auto *buf = buffer_ != nullptr ? buffer_ : &default_oneshot_buffer();
    const auto count = buf->count.load(std::memory_order_acquire);
    if (count == 0) {
        active_ = false;
        return;
    }
    velocity_ = std::clamp(velocity, 0.0F, 1.0F);
    root_midi_ = buf->root_midi;
    const auto semitones = midi - root_midi_;
    increment_ = std::pow(2.0, semitones / 12.0);
    position_ = 0.0;
    active_ = true;
}

void SamplePlayer::kill() noexcept {
    active_ = false;
    position_ = 0.0;
}

auto SamplePlayer::next() noexcept -> Sample {
    if (!active_) {
        return 0.0F;
    }
    const auto *buf = buffer_ != nullptr ? buffer_ : &default_oneshot_buffer();
    const auto count = static_cast<double>(buf->count.load(std::memory_order_acquire));
    if (position_ >= count || count == 0.0) {
        active_ = false;
        return 0.0F;
    }

    const auto int_pos = static_cast<std::size_t>(position_);
    const auto frac = position_ - static_cast<double>(int_pos);
    const auto next_idx = (int_pos + 1 < static_cast<std::size_t>(count)) ? int_pos + 1 : int_pos;
    const auto s = buf->samples[int_pos] +
                   static_cast<float>(frac) * (buf->samples[next_idx] - buf->samples[int_pos]);

    position_ += increment_;
    return sanitise(static_cast<Sample>(static_cast<double>(s) * static_cast<double>(velocity_)));
}

void SamplePlayer::render_add(Sample *left, Sample *right, int frames) noexcept {
    if (!active_ || left == nullptr || right == nullptr) {
        return;
    }
    for (int frame = 0; frame < frames; ++frame) {
        if (!active_) {
            break;
        }
        const auto s = next();
        left[frame] += s;
        right[frame] += s;
    }
}

} // namespace selfsynth::engine
