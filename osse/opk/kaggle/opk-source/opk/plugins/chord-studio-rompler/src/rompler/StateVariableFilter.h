#pragma once

// Topology-preserving state-variable filter (Zavalishin TPT SVF), the
// framework-free replacement for juce::dsp::StateVariableTPTFilter in the
// port. One instance holds both channels' integrator state.

#include <algorithm>
#include <array>
#include <cmath>

namespace romp {

class StateVariableFilter {
  public:
    enum Type { lowpass = 0, bandpass = 1, highpass = 2 };

    void prepare(double sampleRate) noexcept {
        sampleRate_ = sampleRate > 0.0 ? sampleRate : 44100.0;
        reset();
        update();
    }

    void reset() noexcept {
        for (auto& s : state_) s = {0.0f, 0.0f};
    }

    void setType(int type) noexcept { type_ = std::clamp(type, 0, 2); }

    void setCutoff(float hz) noexcept {
        cutoff_ = std::clamp(hz, 10.0f, static_cast<float>(sampleRate_ * 0.49));
        update();
    }

    void setResonance(float q) noexcept {
        resonance_ = std::clamp(q, 0.05f, 20.0f);
        update();
    }

    // Processes one sample of `channel` (0 or 1).
    float processSample(int channel, float x) noexcept {
        auto& st = state_[static_cast<std::size_t>(std::clamp(channel, 0, 1))];
        const float v3 = x - st.ic2;
        const float v1 = a1_ * st.ic1 + a2_ * v3;
        const float v2 = st.ic2 + a2_ * st.ic1 + a3_ * v3;
        st.ic1 = 2.0f * v1 - st.ic1;
        st.ic2 = 2.0f * v2 - st.ic2;

        switch (type_) {
            case bandpass: return v1;
            case highpass: return x - k_ * v1 - v2;
            case lowpass:
            default: return v2;
        }
    }

  private:
    void update() noexcept {
        const double wd = 2.0 * 3.14159265358979323846 * static_cast<double>(cutoff_) / sampleRate_;
        const float g = static_cast<float>(std::tan(std::min(wd * 0.5, 1.55)));
        k_ = 1.0f / resonance_;
        a1_ = 1.0f / (1.0f + g * (g + k_));
        a2_ = g * a1_;
        a3_ = g * a2_;
    }

    struct ChannelState {
        float ic1 = 0.0f;
        float ic2 = 0.0f;
    };

    std::array<ChannelState, 2> state_{};
    double sampleRate_ = 44100.0;
    float cutoff_ = 18000.0f;
    float resonance_ = 0.7f;
    float k_ = 1.0f;
    float a1_ = 0.0f;
    float a2_ = 0.0f;
    float a3_ = 0.0f;
    int type_ = lowpass;
};

} // namespace romp
