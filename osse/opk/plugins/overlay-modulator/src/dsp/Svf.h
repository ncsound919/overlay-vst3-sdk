#pragma once

// Topology-preserving state-variable filter (Zavalishin), the framework-free
// equivalent of juce::dsp::StateVariableTPTFilter. One channel per instance.

#include <algorithm>
#include <cmath>

namespace overlay::modulator::dsp {

class StateVariableFilter {
  public:
    enum class Type { lowPass, highPass, bandPass };

    void prepare(double sampleRate, int /*maxBlock*/ = 1) noexcept {
        sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;
        reset();
    }

    void reset() noexcept { s1_ = 0.0f; s2_ = 0.0f; }

    void setType(Type type) noexcept { type_ = type; }
    void setResonance(float q) noexcept { q_ = std::max(0.05f, q); }
    void setCutoffFrequency(float hz) noexcept {
        cutoff_ = std::clamp(hz, 20.0f, static_cast<float>(sampleRate_ * 0.49));
    }

    float processSample(float x) noexcept {
        const float g = std::tan(3.14159265358979323846f * cutoff_ /
                                 static_cast<float>(sampleRate_));
        const float k = 1.0f / q_;
        const float a1 = 1.0f / (1.0f + g * (g + k));
        const float a2 = g * a1;
        const float a3 = g * a2;

        const float v3 = x - s2_;
        const float v1 = a1 * s1_ + a2 * v3;
        const float v2 = s2_ + a2 * s1_ + a3 * v3;

        s1_ = 2.0f * v1 - s1_;
        s2_ = 2.0f * v2 - s2_;

        switch (type_) {
            case Type::highPass:
                return x - k * v1 - v2;
            case Type::bandPass:
                return v1;
            case Type::lowPass:
            default:
                return v2;
        }
    }

  private:
    double sampleRate_ = 48000.0;
    float cutoff_ = 1000.0f;
    float q_ = 0.707f;
    float s1_ = 0.0f;
    float s2_ = 0.0f;
    Type type_ = Type::lowPass;
};

// First-order all-pass, the phaser stage (shared/fx/Lfo.h AllPass1).
class AllPass1 {
  public:
    void setFrequency(double sampleRate, double frequency) noexcept {
        const double t = std::tan(3.14159265358979323846 * frequency / sampleRate);
        a_ = static_cast<float>((t - 1.0) / (t + 1.0));
    }

    void reset() noexcept { z_ = 0.0f; }

    float process(float x) noexcept {
        const float y = a_ * x + z_;
        z_ = x - a_ * y;
        return y;
    }

  private:
    float a_ = 0.0f;
    float z_ = 0.0f;
};

} // namespace overlay::modulator::dsp
