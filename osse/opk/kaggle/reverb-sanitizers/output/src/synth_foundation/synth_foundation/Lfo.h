#pragma once

#include <cmath>
#include <cstdint>

namespace synth_foundation {

class Lfo {
public:
    enum class Shape : uint8_t { Sine = 0, Triangle, Saw, Square, SampleHold };

    void setSampleRate(double sampleRate) noexcept {
        sampleRate_ = sampleRate > 0.0 ? sampleRate : 44100.0;
        updatePhaseInc();
    }

    void setRateHz(float hz) noexcept {
        rateHz_ = hz < 0.0f ? 0.0f : hz;
        updatePhaseInc();
    }

    void setShape(Shape shape) noexcept { shape_ = shape; }
    void reset(float phase01 = 0.0f) noexcept {
        phase_ = phase01 - std::floor(phase01);
        shValue_ = 0.0f;
        shHeld_ = false;
    }

    // Advance one sample and return value in -1..1 (S&H also -1..1).
    float next() noexcept {
        const float p = phase_;
        float out = 0.0f;
        switch (shape_) {
            case Shape::Sine:
                out = std::sin(p * 6.283185307179586f);
                break;
            case Shape::Triangle:
                out = 4.0f * std::abs(p - 0.5f) - 1.0f;
                break;
            case Shape::Saw:
                out = 2.0f * p - 1.0f;
                break;
            case Shape::Square:
                out = p < 0.5f ? 1.0f : -1.0f;
                break;
            case Shape::SampleHold:
                if (!shHeld_ || p < lastPhase_) {
                    // simple deterministic hash-ish from phase counter; caller can override by reseeding externally
                    shValue_ = nextShValue();
                    shHeld_ = true;
                }
                out = shValue_;
                break;
        }
        lastPhase_ = p;
        phase_ += phaseInc_;
        if (phase_ >= 1.0f) phase_ -= std::floor(phase_);
        return out;
    }

    // Unipolar 0..1 convenience.
    float nextUnipolar() noexcept { return 0.5f * (next() + 1.0f); }

    float phase() const noexcept { return phase_; }

private:
    float nextShValue() noexcept {
        // xorshift32 for deterministic, RT-safe pseudo-random S&H.
        rng_ ^= rng_ << 13;
        rng_ ^= rng_ >> 17;
        rng_ ^= rng_ << 5;
        const uint32_t v = rng_ & 0x00FFFFFFu;
        return (static_cast<float>(v) / static_cast<float>(0x007FFFFFu)) - 1.0f;
    }

    void updatePhaseInc() noexcept {
        phaseInc_ = sampleRate_ > 0.0 ? static_cast<float>(rateHz_ / sampleRate_) : 0.0f;
        if (phaseInc_ < 0.0f) phaseInc_ = 0.0f;
    }

    double sampleRate_ = 44100.0;
    float rateHz_ = 1.0f;
    float phaseInc_ = 1.0f / 44100.0f;
    float phase_ = 0.0f;
    float lastPhase_ = 0.0f;
    float shValue_ = 0.0f;
    bool shHeld_ = false;
    Shape shape_ = Shape::Sine;
    uint32_t rng_ = 2463534242u;
};

} // namespace synth_foundation
