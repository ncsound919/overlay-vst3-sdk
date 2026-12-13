#pragma once

// Stereo Freeverb-style algorithmic reverb. JUCE-free replacement for
// juce::Reverb used by the Space module: 8 damped combs + 4 allpasses per
// channel with the classic stereo spread, tunings scaled to the host rate.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <vector>

namespace fx {

class Reverb {
  public:
    struct Parameters {
        float roomSize { 0.5f };
        float damping { 0.5f };
        float wetLevel { 0.33f };
        float dryLevel { 0.4f };
        float width { 1.0f };
        float freezeMode { 0.0f };
    };

    void setSampleRate(double sampleRate) {
        if (sampleRate <= 0.0) sampleRate = 44100.0;
        sampleRate_ = sampleRate;
        const double scale = sampleRate_ / 44100.0;
        for (int ch = 0; ch < 2; ++ch) {
            for (int i = 0; i < kCombs; ++i) {
                const int len = static_cast<int>(
                    (kCombTuning[i] + ch * kStereoSpread) * scale);
                combs_[ch][i].resize(std::max(len, 1));
            }
            for (int i = 0; i < kAllpasses; ++i) {
                const int len = static_cast<int>(
                    (kAllpassTuning[i] + ch * kStereoSpread) * scale);
                allpasses_[ch][i].resize(std::max(len, 1));
            }
        }
        reset();
    }

    void setParameters(const Parameters& p) {
        params_ = p;
        const float feedback =
            params_.freezeMode > 0.5f ? 1.0f : params_.roomSize * 0.28f + 0.7f;
        const float damp = params_.damping * 0.4f;
        for (auto& channel : combs_)
            for (auto& comb : channel) {
                comb.feedback = feedback;
                comb.damp1 = damp;
                comb.damp2 = 1.0f - damp;
            }
    }

    void reset() {
        for (auto& channel : combs_)
            for (auto& comb : channel) comb.clear();
        for (auto& channel : allpasses_)
            for (auto& allpass : channel) allpass.clear();
    }

    void processStereo(float* left, float* right, int numSamples) noexcept {
        if (left == nullptr || right == nullptr || numSamples <= 0) return;

        const float wet = params_.wetLevel;
        const float wet1 = wet * (params_.width * 0.5f + 0.5f);
        const float wet2 = wet * ((1.0f - params_.width) * 0.5f);
        const float dry = params_.dryLevel;
        const bool frozen = params_.freezeMode > 0.5f;

        for (int n = 0; n < numSamples; ++n) {
            const float inL = left[n];
            const float inR = right[n];
            const float input = (inL + inR) * 0.5f * 0.015f;

            float outL = 0.0f, outR = 0.0f;
            for (int ch = 0; ch < 2; ++ch) {
                float& sum = ch == 0 ? outL : outR;
                for (auto& comb : combs_[ch]) sum += comb.process(input);
                for (auto& allpass : allpasses_[ch]) sum = allpass.process(sum);
            }

            left[n] = outL * wet1 + outR * wet2 + inL * dry;
            right[n] = outR * wet1 + outL * wet2 + inR * dry;
            (void)frozen;
        }
    }

  private:
    static constexpr int kCombs = 8;
    static constexpr int kAllpasses = 4;
    static constexpr int kStereoSpread = 23;

    static constexpr int kCombTuning[kCombs] = { 1116, 1188, 1277, 1356,
                                                 1422, 1491, 1557, 1617 };
    static constexpr int kAllpassTuning[kAllpasses] = { 556, 441, 341, 225 };

    struct Comb {
        std::vector<float> buffer;
        int index { 0 };
        float filterStore { 0.0f };
        float feedback { 0.7f };
        float damp1 { 0.2f };
        float damp2 { 0.8f };

        void resize(int n) {
            buffer.assign(static_cast<std::size_t>(n), 0.0f);
            clear();
        }
        void clear() {
            std::fill(buffer.begin(), buffer.end(), 0.0f);
            index = 0;
            filterStore = 0.0f;
        }
        float process(float input) noexcept {
            const float output = buffer[static_cast<std::size_t>(index)];
            filterStore = output * damp2 + filterStore * damp1;
            buffer[static_cast<std::size_t>(index)] = input + filterStore * feedback;
            if (++index >= static_cast<int>(buffer.size())) index = 0;
            return output;
        }
    };

    struct Allpass {
        std::vector<float> buffer;
        int index { 0 };
        static constexpr float kFeedback = 0.5f;

        void resize(int n) {
            buffer.assign(static_cast<std::size_t>(n), 0.0f);
            clear();
        }
        void clear() {
            std::fill(buffer.begin(), buffer.end(), 0.0f);
            index = 0;
        }
        float process(float input) noexcept {
            const float bufOut = buffer[static_cast<std::size_t>(index)];
            const float output = -input + bufOut;
            buffer[static_cast<std::size_t>(index)] = input + bufOut * kFeedback;
            if (++index >= static_cast<int>(buffer.size())) index = 0;
            return output;
        }
    };

    std::array<std::array<Comb, kCombs>, 2> combs_ {};
    std::array<std::array<Allpass, kAllpasses>, 2> allpasses_ {};
    Parameters params_ {};
    double sampleRate_ { 44100.0 };
};

} // namespace fx
