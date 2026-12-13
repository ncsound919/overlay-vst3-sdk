#pragma once

// Stereo modulated delay with feedback (chorus / flanger), ported from
// shared/fx/ModDelay.h without JUCE's DelayLine.

#include <algorithm>
#include <cmath>
#include <vector>

namespace overlay::modulator::dsp {

class ModDelay {
  public:
    void prepare(double sampleRate, float maxDelayMs) {
        sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;
        size_ = static_cast<int>(maxDelayMs * 0.001 * sampleRate_) + 8;
        left_.assign(static_cast<std::size_t>(size_), 0.0f);
        right_.assign(static_cast<std::size_t>(size_), 0.0f);
        reset();
    }

    void reset() {
        std::fill(left_.begin(), left_.end(), 0.0f);
        std::fill(right_.begin(), right_.end(), 0.0f);
        write_ = 0;
        sinceReset_ = 0;
    }

    void setTimeMs(float baseMs, float depthMs) noexcept {
        baseSamples_ = baseMs * 0.001f * static_cast<float>(sampleRate_);
        depthSamples_ = depthMs * 0.001f * static_cast<float>(sampleRate_);
    }

    void setFeedback(float feedback) noexcept { feedback_ = std::clamp(feedback, -0.95f, 0.95f); }
    void setMix(float mix) noexcept { mix_ = std::clamp(mix, 0.0f, 1.0f); }

    // modL / modR are LFO values in [-1, 1].
    void process(float& left, float& right, float modL, float modR) noexcept {
        const float delayL = std::max(1.0f, baseSamples_ + depthSamples_ * modL);
        const float delayR = std::max(1.0f, baseSamples_ + depthSamples_ * modR);

        const float wetL = read(left_, delayL);
        const float wetR = read(right_, delayR);

        left_[static_cast<std::size_t>(write_)] = left + wetL * feedback_;
        right_[static_cast<std::size_t>(write_)] = right + wetR * feedback_;
        write_ = (write_ + 1) % size_;

        left = left * (1.0f - mix_) + wetL * mix_;
        right = right * (1.0f - mix_) + wetR * mix_;

        if (sinceReset_ < 0x40000000) ++sinceReset_;
    }

  private:
    float read(const std::vector<float>& line, float delaySamples) const noexcept {
        float position = static_cast<float>(write_) - delaySamples;
        while (position < 0.0f) position += static_cast<float>(size_);

        const int index0 = static_cast<int>(position);
        const int index1 = (index0 + 1) % size_;
        const float fraction = position - static_cast<float>(index0);
        return line[static_cast<std::size_t>(index0)] +
               (line[static_cast<std::size_t>(index1)] -
                line[static_cast<std::size_t>(index0)]) *
                   fraction;
    }

    std::vector<float> left_;
    std::vector<float> right_;
    int size_ = 1;
    int write_ = 0;
    int sinceReset_ = 0;
    double sampleRate_ = 48000.0;
    float baseSamples_ = 0.0f;
    float depthSamples_ = 0.0f;
    float feedback_ = 0.0f;
    float mix_ = 0.0f;
};

} // namespace overlay::modulator::dsp
