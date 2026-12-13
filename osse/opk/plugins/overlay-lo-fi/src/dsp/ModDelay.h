#pragma once

// Stereo modulated delay used for wobble/chorus. JUCE-free replacement for
// fx::ModDelay (Overlay shared fx): same controls, same read-before-write
// semantics, fractional linear interpolation and the startup handoff fade.

#include <algorithm>
#include <cmath>
#include <vector>

namespace fx {

class ModDelay {
  public:
    void prepare(double sampleRate, float maxDelayMs) {
        sr = sampleRate > 0.0 ? sampleRate : 48000.0;
        const int maxSamples = static_cast<int>(maxDelayMs * 0.001 * sr) + 8;
        lineL.assign(static_cast<std::size_t>(std::max(maxSamples, 8)), 0.0f);
        lineR.assign(static_cast<std::size_t>(std::max(maxSamples, 8)), 0.0f);
        write = 0;
        reset();
    }

    void reset() {
        std::fill(lineL.begin(), lineL.end(), 0.0f);
        std::fill(lineR.begin(), lineR.end(), 0.0f);
        write = 0;
        sinceReset = 0;
    }

    void setStartupFadeMs(float ms) noexcept {
        fadeSamples = std::max(0, static_cast<int>(ms * 0.001f * static_cast<float>(sr)));
    }

    void setTimeMs(float baseMs, float depthMs) noexcept {
        baseSamples = baseMs * 0.001f * static_cast<float>(sr);
        depthSamples = depthMs * 0.001f * static_cast<float>(sr);
    }

    void setFeedback(float fb) noexcept { feedback = std::clamp(fb, -0.95f, 0.95f); }
    void setMix(float m) noexcept { mix = std::clamp(m, 0.0f, 1.0f); }

    // modL / modR are LFO values in [-1, 1].
    void process(float& l, float& r, float modL, float modR) noexcept {
        const int size = static_cast<int>(lineL.size());
        if (size < 4) return;

        const float dL = std::max(1.0f, baseSamples + depthSamples * modL);
        const float dR = std::max(1.0f, baseSamples + depthSamples * modR);

        float wetGain = 1.0f;
        if (fadeSamples > 0) {
            const int filled =
                static_cast<int>(std::ceil(baseSamples + depthSamples)) + 2;
            if (sinceReset < filled)
                wetGain = 0.0f;
            else if (sinceReset < filled + fadeSamples)
                wetGain = static_cast<float>(sinceReset - filled) /
                          static_cast<float>(fadeSamples);
        }

        const auto read = [this, size](const std::vector<float>& line,
                                       float delay) noexcept {
            float rp = static_cast<float>(write) - delay;
            while (rp < 0.0f) rp += static_cast<float>(size);
            const int i0 = static_cast<int>(rp);
            const int i1 = (i0 + 1) % size;
            const float f = rp - static_cast<float>(i0);
            return line[static_cast<std::size_t>(i0)] +
                   (line[static_cast<std::size_t>(i1)] -
                    line[static_cast<std::size_t>(i0)]) * f;
        };

        const float wetL = read(lineL, dL);
        const float wetR = read(lineR, dR);

        lineL[static_cast<std::size_t>(write)] = l + wetL * feedback;
        lineR[static_cast<std::size_t>(write)] = r + wetR * feedback;
        if (++write >= size) write = 0;

        const float wetMix = mix * wetGain;
        l = l * (1.0f - wetMix) + wetL * wetMix;
        r = r * (1.0f - wetMix) + wetR * wetMix;

        if (sinceReset < 0x40000000) ++sinceReset;
    }

  private:
    std::vector<float> lineL, lineR;
    int write { 0 };
    double sr { 48000.0 };
    float baseSamples { 0.0f }, depthSamples { 0.0f };
    float feedback { 0.0f }, mix { 0.0f };
    int fadeSamples { 0 }, sinceReset { 0 };
};

} // namespace fx
