#include "selfsynth/engine/drums.hpp"

#include <algorithm>
#include <cmath>

namespace selfsynth::engine {
namespace {

constexpr double two_pi = 6.28318530717958647692;

constexpr auto shot_index(DrumType drum) noexcept -> std::size_t {
    return static_cast<std::size_t>(drum);
}

} // namespace

void DrumKit::prepare(double sample_rate, std::uint64_t seed) noexcept {
    sample_rate_ = std::max(1.0, sample_rate);
    rng_.reseed(seed == 0 ? 1 : seed);
    load_kit(default_drum_kit());
    for (auto &voice : voices_) {
        voice = Voice{};
        voice.noise_filter.prepare(sample_rate_);
        voice.noise_filter.set_mode(FilterMode::highpass);
        voice.noise_filter.set_cutoff(std::min(character_.noise_cutoff, sample_rate_ * 0.45));
        voice.noise_filter.set_resonance(0.1);
    }
    next_voice_ = 0;
}

void DrumKit::reset() noexcept {
    for (auto &voice : voices_) {
        voice = Voice{};
        voice.noise_filter.prepare(sample_rate_);
        voice.noise_filter.set_mode(FilterMode::highpass);
        voice.noise_filter.set_cutoff(std::min(character_.noise_cutoff, sample_rate_ * 0.45));
    }
    next_voice_ = 0;
}

void DrumKit::load_kit(const DrumKitSpec &kit) noexcept {
    shots_ = kit.shots;
    kit_id_ = kit.id;
    for (auto &voice : voices_) {
        voice.noise_filter.set_cutoff(
            std::min(shots_[shot_index(voice.type)].cutoff_hz, sample_rate_ * 0.45));
    }
}

void DrumKit::load_user_sample(DrumType drum, std::span<const float> samples,
                               double source_rate) noexcept {
    if (samples.empty() || !(source_rate > 0.0) || !(sample_rate_ > 0.0)) {
        return;
    }

    const auto index = shot_index(drum);
    const auto active = user_slot_[index].load(std::memory_order_relaxed);
    const auto next = 1 - active;
    auto &target = user_[index][static_cast<std::size_t>(next)];
    if (target.samples.size() < static_cast<std::size_t>(max_user_sample_frames)) {
        target.samples.resize(static_cast<std::size_t>(max_user_sample_frames), 0.0F);
    }

    const auto ratio = source_rate / sample_rate_;
    const auto wanted = static_cast<int>(std::min<double>(
        static_cast<double>(samples.size()) / ratio, static_cast<double>(max_user_sample_frames)));

    for (int frame = 0; frame < wanted; ++frame) {
        const auto position = static_cast<double>(frame) * ratio;
        const auto lower = static_cast<std::size_t>(position);
        const auto upper = std::min(lower + 1, samples.size() - 1);
        const auto fraction = static_cast<float>(position - static_cast<double>(lower));
        const auto value = samples[lower] + (samples[upper] - samples[lower]) * fraction;
        target.samples[static_cast<std::size_t>(frame)] = sanitise(value);
    }
    target.length = wanted;

    // Publish only after the buffer is complete.
    user_slot_[index].store(next, std::memory_order_release);
}

auto DrumKit::user_sample_frames(DrumType drum) const noexcept -> int {
    const auto index = shot_index(drum);
    const auto slot = user_slot_[index].load(std::memory_order_acquire);
    return user_[index][static_cast<std::size_t>(slot)].length;
}

void DrumKit::set_character(const DrumCharacter &character) noexcept {
    character_ = character;
    for (auto &voice : voices_) {
        voice.noise_filter.set_cutoff(std::min(character_.noise_cutoff, sample_rate_ * 0.45));
    }
}

void DrumKit::trigger(DrumType drum, float velocity) noexcept {
    auto &voice = voices_[static_cast<std::size_t>(next_voice_)];
    voice = Voice{};
    voice.noise_filter.prepare(sample_rate_);
    voice.noise_filter.set_mode(FilterMode::highpass);
    voice.noise_filter.set_resonance(0.1);
    const auto &shot = shots_[shot_index(drum)];
    voice.type = drum;

    const auto sample_slot = user_slot_[shot_index(drum)].load(std::memory_order_acquire);
    const auto sample_length =
        user_[shot_index(drum)][static_cast<std::size_t>(sample_slot)].length;
    if (sample_length > 0) {
        voice.user_slot = sample_slot;
        voice.user_length = sample_length;
        voice.user_pos = 0;
    }
    voice.active = true;
    voice.fresh = true;
    voice.velocity = std::clamp(velocity, 0.0F, 1.0F);
    voice.pan = shot.pan;
    voice.noise_mix = std::clamp(shot.noise_mix, 0.0, 1.0);
    voice.drive = shot.drive * character_.drive;
    next_voice_ = (next_voice_ + 1) % voice_count;

    const auto tuning = character_.tuning;
    const auto decay_scale = std::max(0.1, character_.decay_scale);
    voice.frequency = std::max(20.0, shot.pitch_hz * tuning);
    voice.decay = std::exp(-1.0 / (std::max(0.01, shot.decay_s) * decay_scale * sample_rate_));
    voice.noise_filter.set_cutoff(
        std::min(shot.cutoff_hz * character_.noise_cutoff / 6000.0, sample_rate_ * 0.45));
    switch (drum) {
    case DrumType::kick:
    case DrumType::snare:
    case DrumType::hat:
    case DrumType::clap:
        break;
    }
}

auto DrumKit::render_voice(Voice &voice) noexcept -> Sample {
    if (!voice.active) {
        return 0.0F;
    }

    if (voice.user_length > 0) {
        if (voice.user_pos >= voice.user_length) {
            voice.active = false;
            return 0.0F;
        }
        const auto &slot = user_[shot_index(voice.type)][static_cast<std::size_t>(voice.user_slot)];
        const auto sample =
            static_cast<double>(slot.samples[static_cast<std::size_t>(voice.user_pos)]) *
            static_cast<double>(voice.velocity);
        ++voice.user_pos;
        ++voice.age;
        return sanitise(static_cast<Sample>(std::tanh(sample * voice.drive)));
    }

    const auto noise = static_cast<double>(rng_.uniform(65536)) / 32767.5 - 1.0;
    double value = 0.0;

    const auto noise_sample =
        static_cast<double>(voice.noise_filter.process(static_cast<Sample>(noise)));

    switch (voice.type) {
    case DrumType::kick: {
        const auto sweep = 42.0 * character_.tuning + (voice.frequency - 42.0 * character_.tuning) *
                                                          std::exp(-voice.age / 1800.0);
        voice.phase += sweep / sample_rate_;
        value = std::sin(voice.phase * two_pi) * 0.9 * (1.0 - voice.noise_mix) +
                noise_sample * 0.35 * voice.noise_mix;
        break;
    }
    case DrumType::snare: {
        voice.phase += voice.frequency / sample_rate_;
        const auto body = std::sin(voice.phase * two_pi) * 0.3;
        value = body * (1.0 - voice.noise_mix) + noise_sample * 0.85 * voice.noise_mix;
        break;
    }
    case DrumType::hat:
        value = noise_sample * 0.55;
        break;
    case DrumType::clap: {
        const auto burst = std::fmod(static_cast<double>(voice.age), 0.021 * sample_rate_);
        const auto gate = burst < 0.006 * sample_rate_ ? 1.0 : 0.15;
        value = noise * 0.55 * gate;
        break;
    }
    }

    if (voice.phase >= 1.0) {
        voice.phase -= std::floor(voice.phase);
    }
    value *= voice.decay;
    value *= voice.velocity;
    ++voice.age;

    if (voice.fresh) {
        // First sample of a hit: no need to wait for the decay test.
        voice.fresh = false;
    } else if (std::abs(value) < 0.00002) {
        voice.active = false;
    }
    return sanitise(static_cast<Sample>(std::tanh(value * voice.drive)));
}

void DrumKit::render(Sample *left, Sample *right, int frames) noexcept {
    if (left == nullptr || right == nullptr) {
        return;
    }
    for (int frame = 0; frame < frames; ++frame) {
        Sample sum_left = 0.0F;
        Sample sum_right = 0.0F;
        for (auto &voice : voices_) {
            const auto value = render_voice(voice);
            if (value == 0.0F) {
                continue;
            }
            const auto angle = (voice.pan + 1.0) * 0.25 * 3.14159265358979323846;
            sum_left += static_cast<Sample>(static_cast<double>(value) * std::cos(angle));
            sum_right += static_cast<Sample>(static_cast<double>(value) * std::sin(angle));
        }
        left[frame] += sanitise(sum_left);
        right[frame] += sanitise(sum_right);
    }
}

} // namespace selfsynth::engine
