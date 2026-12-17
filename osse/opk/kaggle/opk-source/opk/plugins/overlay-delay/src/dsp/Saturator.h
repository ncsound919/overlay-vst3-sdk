#pragma once

// JUCE-free waveshaping saturation used by the echo stages. Port of the
// shared fx::Saturator's per-sample path: drive, mix, bias, tone tilt, DC
// blocker and the five component curves. The oversampled block path is not
// needed here (the echo stage runs it at the host rate by design).

#include <algorithm>
#include <cmath>
#include <vector>

namespace fx {

class Saturator {
  public:
    enum class Mode { tape, tube, diode, transistor, transformer };

    void prepare(double sampleRate, int maxBlockSize = 512, int numChannels = 2) {
        (void)maxBlockSize;
        sr = sampleRate > 0.0 ? sampleRate : 48000.0;
        channels = std::max(1, numChannels);
        dcCoeff = std::exp(-2.0f * 3.14159265f * 20.0f / static_cast<float>(sr));
        tiltCoeff = std::exp(-2.0f * 3.14159265f * 1000.0f / static_cast<float>(sr));
        dcState.assign(static_cast<std::size_t>(channels), 0.0f);
        tiltPreState.assign(static_cast<std::size_t>(channels), 0.0f);
        tiltPostState.assign(static_cast<std::size_t>(channels), 0.0f);
        updateTiltGains();
    }

    void reset() noexcept {
        std::fill(dcState.begin(), dcState.end(), 0.0f);
        std::fill(tiltPreState.begin(), tiltPreState.end(), 0.0f);
        std::fill(tiltPostState.begin(), tiltPostState.end(), 0.0f);
    }

    void setDriveDb(float db) noexcept {
        driveDb = db;
        preGain = std::pow(10.0f, db / 20.0f);
        postGain = 1.0f / std::max(1.0f, std::sqrt(preGain));
    }

    void setMix(float m) noexcept { mix = std::clamp(m, 0.0f, 1.0f); }
    void setMode(Mode m) noexcept { mode = m; }
    void setBias(float b) noexcept { bias = std::clamp(b, -1.0f, 1.0f); }
    void setOversample(bool) noexcept {}

    void setTone(float t) noexcept {
        tone = std::clamp(t, -1.0f, 1.0f);
        updateTiltGains();
    }

    void process(float& l, float& r) noexcept {
        if (mix <= 0.0f) return;

        activeTiltCoeff = tiltCoeff;

        const auto dl = l, dr = r;
        const auto wl = shapeChannel(0, l * preGain) * postGain;
        const auto wr = shapeChannel(channels > 1 ? 1 : 0, r * preGain) * postGain;

        l = dl * (1.0f - mix) + wl * mix;
        r = dr * (1.0f - mix) + wr * mix;

        blockDc(l, 0);
        blockDc(r, channels > 1 ? 1 : 0);
    }

  private:
    void updateTiltGains() noexcept {
        const auto tiltDb = tone * 6.0f;
        lowTiltGain = std::pow(10.0f, -tiltDb / 20.0f);
        highTiltGain = std::pow(10.0f, tiltDb / 20.0f);
    }

    float shapeChannel(int ch, float x) noexcept {
        if (ch < 0) ch = 0;
        if (ch >= static_cast<int>(tiltPreState.size())) return shape(x);

        x += bias;

        if (tone != 0.0f) {
            auto& lowState = tiltPreState[static_cast<std::size_t>(ch)];
            lowState += activeTiltCoeff * (x - lowState);
            const auto low = lowState;
            const auto high = x - low;
            x = low * lowTiltGain + high * highTiltGain;
        }

        auto y = shape(x);

        if (tone != 0.0f) {
            auto& lowState = tiltPostState[static_cast<std::size_t>(ch)];
            lowState += activeTiltCoeff * (y - lowState);
            const auto low = lowState;
            const auto high = y - low;
            y = low / lowTiltGain + high / highTiltGain;
        }

        return y;
    }

    void blockDc(float& v, int ch) noexcept {
        if (ch < 0 || ch >= static_cast<int>(dcState.size())) return;
        auto& s = dcState[static_cast<std::size_t>(ch)];
        s = v * (1.0f - dcCoeff) + s * dcCoeff;
        v -= s;
    }

    float shape(float x) const noexcept {
        switch (mode) {
            case Mode::tube: {
                const auto y = std::tanh(x * 0.85f + 0.12f * x * x);
                return y - std::tanh(0.0f);
            }
            case Mode::diode: {
                const auto y = std::tanh(x) + 0.5f * std::tanh(x * 0.5f);
                return y / 1.5f;
            }
            case Mode::transistor: {
                const auto a = x * 1.4f;
                const auto y = a / (1.0f + std::abs(a));
                return std::tanh(y * 1.3f + 0.04f * x * x);
            }
            case Mode::transformer:
                return 0.7f * std::tanh(x * 1.1f) + 0.3f * std::tanh(x * 2.2f);
            case Mode::tape:
            default:
                return std::tanh(x);
        }
    }

    double sr { 48000.0 };
    int channels { 2 };
    float preGain { 1.0f }, postGain { 1.0f }, mix { 0.0f };
    float driveDb { 0.0f };
    float bias { 0.0f }, tone { 0.0f };
    float lowTiltGain { 1.0f }, highTiltGain { 1.0f };
    Mode mode { Mode::tape };

    float dcCoeff { 0.999f }, tiltCoeff { 0.87f }, activeTiltCoeff { 0.87f };
    std::vector<float> dcState, tiltPreState, tiltPostState;
};

} // namespace fx
