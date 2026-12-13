#pragma once

// Minimal, JUCE-free compatibility layer for Temporal-Delay's DelayEngine.h.
// Supplies the small `juce` surface the engine header uses plus the csdsp
// primitives it relies on. Not a general JUCE replacement.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace juce {

template <typename T> constexpr T jlimit(T lower, T upper, T value) noexcept {
    return value < lower ? lower : (value > upper ? upper : value);
}
template <typename T> constexpr T jmin(T a, T b) noexcept {
    return b < a ? b : a;
}
template <typename T> constexpr T jmax(T a, T b) noexcept {
    return a < b ? b : a;
}

template <typename T> struct MathConstants;
template <> struct MathConstants<float> {
    static constexpr float pi = 3.14159265358979323846f;
    static constexpr float twoPi = 2.0f * pi;
};
template <> struct MathConstants<double> {
    static constexpr double pi = 3.14159265358979323846;
    static constexpr double twoPi = 2.0 * pi;
};

// Non-owning view over host channel pointers.
template <typename T> class AudioBuffer {
  public:
    AudioBuffer(T* const* channels, int numChannels, int numSamples) noexcept
        : channels_(channels), numChannels_(numChannels), numSamples_(numSamples) {}

    int getNumChannels() const noexcept { return numChannels_; }
    int getNumSamples() const noexcept { return numSamples_; }
    T* getWritePointer(int channel) noexcept { return channels_[channel]; }
    const T* getReadPointer(int channel) const noexcept { return channels_[channel]; }

  private:
    T* const* channels_;
    int numChannels_;
    int numSamples_;
};

} // namespace juce

namespace csdsp {

inline float clamp01(float value) noexcept {
    return juce::jlimit(0.0f, 1.0f, value);
}

inline float dbToGain(float db) noexcept {
    return std::pow(10.0f, db * 0.05f);
}

class DelayLine {
  public:
    void prepare(int maxSamples) {
        buffer_.assign(static_cast<std::size_t>(std::max(4, maxSamples)), 0.0f);
        writeIndex_ = 0;
    }
    void clear() { std::fill(buffer_.begin(), buffer_.end(), 0.0f); }
    int size() const noexcept { return static_cast<int>(buffer_.size()); }

    void write(float value) noexcept {
        buffer_[static_cast<std::size_t>(writeIndex_)] = value;
        writeIndex_ = (writeIndex_ + 1) % static_cast<int>(buffer_.size());
    }

    float readFrac(float delaySamples) const noexcept {
        const float n = static_cast<float>(buffer_.size());
        float position = static_cast<float>(writeIndex_) - delaySamples;
        while (position < 0.0f)
            position += n;
        position = std::fmod(position, n);
        const int i0 = static_cast<int>(position);
        const int i1 = (i0 + 1) % static_cast<int>(buffer_.size());
        const float fraction = position - static_cast<float>(i0);
        const float a = buffer_[static_cast<std::size_t>(i0)];
        const float b = buffer_[static_cast<std::size_t>(i1)];
        return a + (b - a) * fraction;
    }

  private:
    std::vector<float> buffer_;
    int writeIndex_ = 0;
};

class Biquad {
  public:
    enum class Type { lowpass, highpass };

    void set(Type type, double sampleRate, float frequency, float q) noexcept {
        const double w0 = 2.0 * juce::MathConstants<double>::pi *
                          std::clamp(static_cast<double>(frequency), 10.0, sampleRate * 0.49) /
                          sampleRate;
        const double cosw = std::cos(w0);
        const double alpha = std::sin(w0) / (2.0 * std::max(0.05, static_cast<double>(q)));
        double b0 = 0.0;
        double b1 = 0.0;
        double b2 = 0.0;
        if (type == Type::lowpass) {
            b0 = (1.0 - cosw) * 0.5;
            b1 = 1.0 - cosw;
            b2 = b0;
        } else {
            b0 = (1.0 + cosw) * 0.5;
            b1 = -(1.0 + cosw);
            b2 = b0;
        }
        const double a0 = 1.0 + alpha;
        b0_ = b0 / a0;
        b1_ = b1 / a0;
        b2_ = b2 / a0;
        a1_ = -2.0 * cosw / a0;
        a2_ = (1.0 - alpha) / a0;
    }

    void reset() noexcept { z1_ = z2_ = 0.0; }

    float process(float input) noexcept {
        const double x = static_cast<double>(input);
        const double y = b0_ * x + z1_;
        z1_ = b1_ * x - a1_ * y + z2_;
        z2_ = b2_ * x - a2_ * y;
        return static_cast<float>(y);
    }

  private:
    double b0_ = 1.0, b1_ = 0.0, b2_ = 0.0, a1_ = 0.0, a2_ = 0.0, z1_ = 0.0, z2_ = 0.0;
};

class Allpass {
  public:
    void prepare(int maxSamples) {
        buffer_.assign(static_cast<std::size_t>(std::max(2, maxSamples)), 0.0f);
        index_ = 0;
    }
    void clear() { std::fill(buffer_.begin(), buffer_.end(), 0.0f); }

    float process(float input, float g) noexcept {
        const float delayed = buffer_[static_cast<std::size_t>(index_)];
        const float out = delayed - g * input;
        buffer_[static_cast<std::size_t>(index_)] = input + g * out;
        index_ = (index_ + 1) % static_cast<int>(buffer_.size());
        return out;
    }

  private:
    std::vector<float> buffer_;
    int index_ = 0;
};

class EnvFollower {
  public:
    void set(double sampleRate, double attackMs, double releaseMs) noexcept {
        attack_ =
            static_cast<float>(std::exp(-1.0 / (sampleRate * std::max(0.01, attackMs) * 0.001)));
        release_ =
            static_cast<float>(std::exp(-1.0 / (sampleRate * std::max(0.01, releaseMs) * 0.001)));
    }
    void reset() noexcept { envelope_ = 0.0f; }

    float process(float input) noexcept {
        const float rectified = std::fabs(input);
        const float coeff = rectified > envelope_ ? attack_ : release_;
        envelope_ = rectified + coeff * (envelope_ - rectified);
        return envelope_;
    }

  private:
    float attack_ = 0.9f;
    float release_ = 0.999f;
    float envelope_ = 0.0f;
};

enum class Drive { tanh };

inline float softClip(float input, float drive, Drive) noexcept {
    const float amount = clamp01(drive);
    const float gain = 1.0f + amount * 8.0f;
    const float shaped = std::tanh(input * gain) / std::max(0.001f, std::tanh(gain));
    return input * (1.0f - amount) + shaped * amount;
}

} // namespace csdsp
