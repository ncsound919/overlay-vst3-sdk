#pragma once

// Low-frequency oscillator with the six shapes the Modulator exposes.
// Bipolar output in [-1, 1]. Framework-free port of shared/fx/Lfo.h.

#include <cmath>
#include <cstdint>

namespace overlay::modulator::dsp {

class Lfo {
  public:
    enum class Wave { sine, triangle, sawUp, sawDown, square, sampleHold };

    void prepare(double sampleRate) noexcept {
        sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;
        reset();
    }

    void reset() noexcept {
        phase_ = 0.0;
        hold_ = 0.0f;
    }

    void setRate(float hz) noexcept { rate_ = hz < 0.0f ? 0.0f : hz; }
    void setWave(Wave wave) noexcept { wave_ = wave; }
    void setPhase(double phase) noexcept { phase_ = phase - std::floor(phase); }

    // Constant offset (cycles) added when reading the shape. Unlike setPhase
    // it does not touch the running phase, so a stereo pair keeps R locked at
    // a fixed offset from L.
    void setPhaseOffset(double offset) noexcept { phaseOffset_ = offset - std::floor(offset); }

    float process() noexcept {
        const float value = shape();
        if (rate_ > 0.0f) {
            phase_ += static_cast<double>(rate_) / sampleRate_;
            if (phase_ >= 1.0) {
                phase_ -= std::floor(phase_);
                rng_ ^= rng_ << 13;
                rng_ ^= rng_ >> 17;
                rng_ ^= rng_ << 5;
                hold_ = (static_cast<float>(rng_) / static_cast<float>(0xFFFFFFFFu)) * 2.0f - 1.0f;
            }
        }
        return value;
    }

  private:
    float shape() const noexcept {
        double phase = phase_ + phaseOffset_;
        phase -= std::floor(phase);
        const float p = static_cast<float>(phase);

        switch (wave_) {
            case Wave::triangle:
                return 4.0f * std::fabs(p - 0.5f) - 1.0f;
            case Wave::sawUp:
                return 2.0f * p - 1.0f;
            case Wave::sawDown:
                return 1.0f - 2.0f * p;
            case Wave::square:
                return p < 0.5f ? 1.0f : -1.0f;
            case Wave::sampleHold:
                return hold_;
            case Wave::sine:
            default:
                return std::sin(2.0f * 3.14159265f * p);
        }
    }

    double sampleRate_ = 48000.0;
    double phase_ = 0.0;
    double phaseOffset_ = 0.0;
    float rate_ = 1.0f;
    float hold_ = 0.0f;
    Wave wave_ = Wave::sine;
    std::uint32_t rng_ = 0x1234567u;
};

} // namespace overlay::modulator::dsp
