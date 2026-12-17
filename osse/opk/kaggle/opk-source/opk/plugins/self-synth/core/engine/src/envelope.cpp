#include "selfsynth/engine/envelope.hpp"

#include <algorithm>
#include <cmath>

namespace selfsynth::engine {

auto AdsrEnvelope::coefficient(double sample_rate, double seconds) noexcept -> double {
    const auto samples = std::max(1.0, sample_rate * std::max(0.0001, seconds));
    return 1.0 - std::exp(-4.0 / samples);
}

void AdsrEnvelope::prepare(double sample_rate) noexcept {
    sample_rate_ = std::max(1.0, sample_rate);
    set_attack(attack_seconds_);
    set_decay(decay_seconds_);
    set_release(release_seconds_);
}

void AdsrEnvelope::reset() noexcept {
    level_ = 0.0;
    stage_ = EnvelopeStage::idle;
}

void AdsrEnvelope::set_attack(double seconds) noexcept {
    attack_seconds_ = std::max(0.0, seconds);
    attack_increment_ = attack_seconds_ <= 0.0 ? 1.0 : 1.0 / (attack_seconds_ * sample_rate_);
}

void AdsrEnvelope::set_decay(double seconds) noexcept {
    decay_seconds_ = std::max(0.0001, seconds);
    decay_coefficient_ = coefficient(sample_rate_, decay_seconds_);
}

void AdsrEnvelope::set_sustain(double level) noexcept {
    sustain_ = std::clamp(level, 0.0, 1.0);
}

void AdsrEnvelope::set_release(double seconds) noexcept {
    release_seconds_ = std::max(0.0001, seconds);
    release_coefficient_ = coefficient(sample_rate_, release_seconds_);
}

void AdsrEnvelope::note_on() noexcept {
    stage_ = EnvelopeStage::attack;
}

void AdsrEnvelope::note_off() noexcept {
    if (stage_ != EnvelopeStage::idle) {
        stage_ = EnvelopeStage::release;
    }
}

auto AdsrEnvelope::next() noexcept -> Sample {
    switch (stage_) {
    case EnvelopeStage::idle:
        return 0.0F;
    case EnvelopeStage::attack:
        level_ += attack_increment_;
        if (level_ >= 1.0) {
            level_ = 1.0;
            stage_ = EnvelopeStage::decay;
        }
        break;
    case EnvelopeStage::decay:
        level_ += (sustain_ - level_) * decay_coefficient_;
        if (std::abs(level_ - sustain_) < 0.0005) {
            level_ = sustain_;
            stage_ = EnvelopeStage::sustain;
        }
        break;
    case EnvelopeStage::sustain:
        level_ = sustain_;
        break;
    case EnvelopeStage::release:
        level_ += (0.0 - level_) * release_coefficient_;
        if (level_ < 0.00005) {
            level_ = 0.0;
            stage_ = EnvelopeStage::idle;
        }
        break;
    }
    return static_cast<Sample>(level_);
}

} // namespace selfsynth::engine
