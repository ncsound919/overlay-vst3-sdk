#pragma once

// Framework-free DSP primitives for the SuperSynth port: a TPT state-variable
// filter, a nonlinear four-pole ladder, an interpolating delay line, a
// Freeverb-style plate and a peak limiter. Written for OPK from the public
// topologies (Zavalishin TPT, Huovilainen ladder, Schroeder/Freeverb reverb).

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

#include "Support.h"

namespace ss {

struct ProcessSpec {
    double sampleRate = 44100.0;
    std::uint32_t maximumBlockSize = 512;
    std::uint32_t numChannels = 1;
};

enum class FilterType { lowPass, bandPass, highPass };

// Topology-preserving state-variable filter (Zavalishin). Resonance is Q.
class StateVariableTPTFilter {
  public:
    static constexpr int kMaxChannels = 2;

    void prepare(const ProcessSpec& spec) {
        sampleRate_ = spec.sampleRate > 0.0 ? spec.sampleRate : 44100.0;
        reset();
    }
    void reset() {
        ic1_.fill(0.0f);
        ic2_.fill(0.0f);
    }
    void setType(FilterType type) noexcept { type_ = type; }
    void setCutoffFrequency(float cutoff) noexcept { cutoff_ = cutoff; }
    void setResonance(float resonance) noexcept { resonance_ = resonance; }

    float processSample(int channel, float input) noexcept {
        const int ch = channel < 0 ? 0 : (channel >= kMaxChannels ? kMaxChannels - 1 : channel);
        const float g = static_cast<float>(
            std::tan(kPiD * static_cast<double>(std::clamp(cutoff_, 10.0f,
                                                          static_cast<float>(sampleRate_ * 0.49))) /
                     sampleRate_));
        const float q = std::max(0.05f, resonance_);
        const float k = 1.0f / q;
        const float a1 = 1.0f / (1.0f + g * (g + k));
        const float a2 = g * a1;
        const float a3 = g * a2;

        const float v3 = input - ic2_[static_cast<std::size_t>(ch)];
        const float v1 = a1 * ic1_[static_cast<std::size_t>(ch)] + a2 * v3;
        const float v2 = ic2_[static_cast<std::size_t>(ch)] + a2 * ic1_[static_cast<std::size_t>(ch)] +
                         a3 * v3;
        ic1_[static_cast<std::size_t>(ch)] = 2.0f * v1 - ic1_[static_cast<std::size_t>(ch)];
        ic2_[static_cast<std::size_t>(ch)] = 2.0f * v2 - ic2_[static_cast<std::size_t>(ch)];

        switch (type_) {
            case FilterType::bandPass: return v1;
            case FilterType::highPass: return input - k * v1 - v2;
            case FilterType::lowPass:
            default: return v2;
        }
    }

  private:
    std::array<float, kMaxChannels> ic1_{};
    std::array<float, kMaxChannels> ic2_{};
    double sampleRate_ = 44100.0;
    float cutoff_ = 1000.0f;
    float resonance_ = 0.707f;
    FilterType type_ = FilterType::lowPass;
};

// Nonlinear four-pole Moog-style ladder (Huovilainen-inspired). Resonance is
// 0..1; drive scales the input stage.
class LadderFilter {
  public:
    enum class Mode { lpf24, lpf12, hpf24, hpf12, bpf24 };
    static constexpr int kMaxChannels = 2;

    void prepare(const ProcessSpec& spec) {
        sampleRate_ = spec.sampleRate > 0.0 ? spec.sampleRate : 44100.0;
        reset();
    }
    void reset() {
        for (auto& channel : state_) channel.fill(0.0);
        delay_.fill(0.0);
        feedbackState_.fill(0.0f);
    }
    void setMode(Mode mode) noexcept { mode_ = mode; }
    void setCutoffFrequencyHz(float hz) noexcept { cutoff_ = hz; }
    void setResonance(float resonance) noexcept { resonance_ = resonance; }
    void setDrive(float drive) noexcept { drive_ = drive; }

    float processSample(int channel, float input) noexcept {
        const int ch = channel < 0 ? 0 : (channel >= kMaxChannels ? kMaxChannels - 1 : channel);
        auto& stage = state_[static_cast<std::size_t>(ch)];
        const double sr = sampleRate_;
        const double fc = std::clamp(static_cast<double>(cutoff_), 20.0, sr * 0.45);
        const double g = 1.0 - std::exp(-2.0 * kPiD * fc / sr);
        const double res = std::clamp(static_cast<double>(resonance_), 0.0, 1.0) * 4.0;
        const double drive = std::max(0.1, static_cast<double>(drive_));

        const double x = std::tanh(static_cast<double>(input) * drive * 0.5);
        double u = x - 0.5 * res * static_cast<double>(feedbackState_[static_cast<std::size_t>(ch)]);
        for (int i = 0; i < 4; ++i) {
            u = stage[static_cast<std::size_t>(i)] + g * (std::tanh(u) - std::tanh(stage[static_cast<std::size_t>(i)]));
            stage[static_cast<std::size_t>(i)] = u;
        }
        feedbackState_[static_cast<std::size_t>(ch)] = static_cast<float>(u);
        const float out = static_cast<float>(u);
        switch (mode_) {
            case Mode::lpf12:
            case Mode::hpf12: {
                const float half = static_cast<float>(stage[1]);
                return mode_ == Mode::hpf12 ? static_cast<float>(input) - half : half;
            }
            case Mode::hpf24: return static_cast<float>(input) - out;
            case Mode::bpf24: return static_cast<float>(stage[1] - stage[3]);
            case Mode::lpf24:
            default: return out;
        }
    }

  private:
    std::array<std::array<double, 4>, kMaxChannels> state_{};
    std::array<double, 4> delay_{};
    std::array<float, kMaxChannels> feedbackState_{};
    double sampleRate_ = 44100.0;
    float cutoff_ = 1000.0f;
    float resonance_ = 0.0f;
    float drive_ = 1.0f;
    Mode mode_ = Mode::lpf24;
};

// Circular delay line with linear interpolation, fixed maximum capacity.
template <typename SampleType = float>
class DelayLine {
  public:
    DelayLine() = default;
    explicit DelayLine(int maximumDelayInSamples) { setMaximumDelayInSamples(maximumDelayInSamples); }

    void setMaximumDelayInSamples(int samples) {
        capacity_ = std::max(4, samples + 4);
        buffer_.assign(static_cast<std::size_t>(capacity_), SampleType{});
        writePos_ = 0;
    }
    void prepare(const ProcessSpec& spec) {
        (void)spec;
        if (capacity_ <= 0) setMaximumDelayInSamples(4096);
    }
    void reset() {
        std::fill(buffer_.begin(), buffer_.end(), SampleType{});
        writePos_ = 0;
    }
    void setDelay(float delay) noexcept { delay_ = delay; }

    void pushSample(int /*channel*/, SampleType sample) noexcept {
        if (buffer_.empty()) return;
        buffer_[static_cast<std::size_t>(writePos_)] = sample;
        writePos_ = (writePos_ + 1) % capacity_;
    }

    SampleType popSample(int /*channel*/, SampleType delayInSamples = SampleType{-1},
                         bool /*updateReadPointer*/ = false) const noexcept {
        if (buffer_.empty()) return SampleType{};
        if (delayInSamples < SampleType{0}) delayInSamples = static_cast<SampleType>(delay_);
        const double delay = std::clamp(static_cast<double>(delayInSamples), 1.0,
                                        static_cast<double>(capacity_ - 2));
        double readPos = static_cast<double>(writePos_) - delay;
        while (readPos < 0.0) readPos += static_cast<double>(capacity_);
        const int i0 = static_cast<int>(readPos) % capacity_;
        const int i1 = (i0 + 1) % capacity_;
        const double frac = readPos - std::floor(readPos);
        return static_cast<SampleType>(buffer_[static_cast<std::size_t>(i0)] * (1.0 - frac) +
                                       buffer_[static_cast<std::size_t>(i1)] * frac);
    }

  private:
    std::vector<SampleType> buffer_;
    int capacity_ = 0;
    int writePos_ = 0;
    float delay_ = 1.0f;
};

// Freeverb-style stereo reverb (Schroeder combs + allpasses).
class Reverb {
  public:
    struct Parameters {
        float roomSize = 0.5f;
        float damping = 0.5f;
        float wetLevel = 0.33f;
        float dryLevel = 0.4f;
        float width = 1.0f;
        float freezeMode = 0.0f;
    };

    void setSampleRate(double sampleRate) {
        if (sampleRate <= 0.0 || sampleRate == sampleRate_) return;
        sampleRate_ = sampleRate;
        const double scale = sampleRate_ / 44100.0;
        for (int i = 0; i < kNumCombs; ++i) {
            combL_[static_cast<std::size_t>(i)].resize(
                std::max(4, static_cast<int>(static_cast<double>(kCombTuning[i]) * scale)));
            combR_[static_cast<std::size_t>(i)].resize(
                std::max(4, static_cast<int>(static_cast<double>(kCombTuning[i] + kStereoSpread) * scale)));
        }
        for (int i = 0; i < kNumAllpasses; ++i) {
            allpassL_[static_cast<std::size_t>(i)].resize(
                std::max(4, static_cast<int>(static_cast<double>(kAllpassTuning[i]) * scale)));
            allpassR_[static_cast<std::size_t>(i)].resize(
                std::max(4, static_cast<int>(static_cast<double>(kAllpassTuning[i] + kStereoSpread) * scale)));
        }
        reset();
    }
    void setParameters(const Parameters& parameters) noexcept { parameters_ = parameters; }
    void reset() {
        for (auto& comb : combL_) comb.reset();
        for (auto& comb : combR_) comb.reset();
        for (auto& allpass : allpassL_) allpass.reset();
        for (auto& allpass : allpassR_) allpass.reset();
    }

    void processStereo(float* left, float* right, int numSamples) noexcept {
        const float wet1 = parameters_.wetLevel * (parameters_.width * 0.5f + 0.5f);
        const float wet2 = parameters_.wetLevel * ((1.0f - parameters_.width) * 0.5f);
        const float dry = parameters_.dryLevel;
        const float feedback = 0.7f + parameters_.roomSize * 0.28f;
        const float damp = parameters_.damping * 0.4f;

        for (int i = 0; i < numSamples; ++i) {
            const float input = (left[i] + right[i]) * 0.015f;
            float outL = 0.0f;
            float outR = 0.0f;
            for (int c = 0; c < kNumCombs; ++c) {
                outL += combL_[static_cast<std::size_t>(c)].process(input, feedback, damp);
                outR += combR_[static_cast<std::size_t>(c)].process(input, feedback, damp);
            }
            for (int a = 0; a < kNumAllpasses; ++a) {
                outL = allpassL_[static_cast<std::size_t>(a)].process(outL, 0.5f);
                outR = allpassR_[static_cast<std::size_t>(a)].process(outR, 0.5f);
            }
            const float sourceL = left[i];
            const float sourceR = right[i];
            left[i] = sourceL * dry + outL * wet1 + outR * wet2;
            right[i] = sourceR * dry + outR * wet1 + outL * wet2;
        }
    }

  private:
    class Comb {
      public:
        void resize(int size) {
            buffer_.assign(static_cast<std::size_t>(size), 0.0f);
            pos_ = 0;
            store_ = 0.0f;
        }
        void reset() {
            std::fill(buffer_.begin(), buffer_.end(), 0.0f);
            pos_ = 0;
            store_ = 0.0f;
        }
        float process(float input, float feedback, float damp) noexcept {
            const std::size_t size = buffer_.size();
            if (size == 0) return 0.0f;
            const float output = buffer_[static_cast<std::size_t>(pos_)];
            store_ = output * (1.0f - damp) + store_ * damp;
            buffer_[static_cast<std::size_t>(pos_)] = input + store_ * feedback;
            pos_ = (pos_ + 1) % static_cast<int>(size);
            return output;
        }

      private:
        std::vector<float> buffer_;
        int pos_ = 0;
        float store_ = 0.0f;
    };

    class Allpass {
      public:
        void resize(int size) {
            buffer_.assign(static_cast<std::size_t>(size), 0.0f);
            pos_ = 0;
        }
        void reset() {
            std::fill(buffer_.begin(), buffer_.end(), 0.0f);
            pos_ = 0;
        }
        float process(float input, float feedback) noexcept {
            const std::size_t size = buffer_.size();
            if (size == 0) return input;
            const float buffered = buffer_[static_cast<std::size_t>(pos_)];
            const float output = -input + buffered;
            buffer_[static_cast<std::size_t>(pos_)] = input + buffered * feedback;
            pos_ = (pos_ + 1) % static_cast<int>(size);
            return output;
        }

      private:
        std::vector<float> buffer_;
        int pos_ = 0;
    };

    static constexpr int kNumCombs = 8;
    static constexpr int kNumAllpasses = 4;
    static constexpr int kStereoSpread = 23;
    static constexpr int kCombTuning[kNumCombs] = {1116, 1188, 1277, 1356, 1422, 1491, 1557, 1617};
    static constexpr int kAllpassTuning[kNumAllpasses] = {556, 441, 341, 225};

    std::array<Comb, kNumCombs> combL_{};
    std::array<Comb, kNumCombs> combR_{};
    std::array<Allpass, kNumAllpasses> allpassL_{};
    std::array<Allpass, kNumAllpasses> allpassR_{};
    Parameters parameters_{};
    double sampleRate_ = 0.0;
};

// Feed-forward peak limiter with a smooth gain envelope.
class Limiter {
  public:
    void prepare(double sampleRate, int /*blockSize*/, int /*channels*/) {
        sampleRate_ = sampleRate > 0.0 ? sampleRate : 44100.0;
        attackCoef_ = static_cast<float>(1.0 - std::exp(-1.0 / (0.001 * sampleRate_)));
        releaseCoef_ = static_cast<float>(1.0 - std::exp(-1.0 / (0.05 * sampleRate_)));
        thresholdLinear_ = std::pow(10.0f, thresholdDb_ / 20.0f);
        reset();
    }
    void setThreshold(float dB) noexcept {
        thresholdDb_ = dB;
        thresholdLinear_ = std::pow(10.0f, dB / 20.0f);
    }
    void setRelease(float /*ms*/) noexcept {}
    void reset() noexcept {
        envelope_ = 0.0f;
        gain_ = 1.0f;
    }
    void process(AudioBuffer& buffer) noexcept {
        const int channels = buffer.getNumChannels();
        const int samples = buffer.getNumSamples();
        for (int i = 0; i < samples; ++i) {
            float peak = 0.0f;
            for (int ch = 0; ch < channels; ++ch)
                peak = std::max(peak, std::fabs(buffer.getReadPointer(ch)[i]));
            envelope_ = peak > envelope_ ? peak
                                         : envelope_ + (peak - envelope_) * releaseCoef_;
            const float target = envelope_ > thresholdLinear_ ? thresholdLinear_ / envelope_ : 1.0f;
            gain_ += (target - gain_) * (target < gain_ ? attackCoef_ : releaseCoef_);
            for (int ch = 0; ch < channels; ++ch) buffer.getWritePointer(ch)[i] *= gain_;
        }
    }

  private:
    double sampleRate_ = 44100.0;
    float thresholdDb_ = -1.0f;
    float thresholdLinear_ = 0.891f;
    float attackCoef_ = 0.02f;
    float releaseCoef_ = 0.0005f;
    float envelope_ = 0.0f;
    float gain_ = 1.0f;
};

} // namespace ss
