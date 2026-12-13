#pragma once

// RBJ-cookbook biquads used by the tone section. Framework-free direct form I
// with separate state per channel.

#include <algorithm>
#include <cmath>
#include <vector>

namespace overlay::reverb::dsp {

enum class FilterType { lowPass, highPass, lowShelf, highShelf, peak };

struct BiquadCoefficients {
    float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f;

    static BiquadCoefficients from(FilterType type, double sampleRate, double frequency, double q,
                                   double gainDb) noexcept {
        BiquadCoefficients result;

        const double rate = sampleRate > 0.0 ? sampleRate : 48000.0;
        const double nyquist = rate * 0.5;
        const double f = std::clamp(frequency, 10.0, nyquist * 0.98);
        const double w0 = 2.0 * 3.14159265358979323846 * f / rate;
        const double cw = std::cos(w0);
        const double sw = std::sin(w0);
        const double Q = std::max(0.05, q);
        const double alpha = sw / (2.0 * Q);
        const double A = std::pow(10.0, gainDb / 40.0);
        const double sqrtA = std::sqrt(A);

        double b0 = 1.0, b1 = 0.0, b2 = 0.0, a0 = 1.0, a1 = 0.0, a2 = 0.0;

        switch (type) {
            case FilterType::peak:
                b0 = 1.0 + alpha * A;
                b1 = -2.0 * cw;
                b2 = 1.0 - alpha * A;
                a0 = 1.0 + alpha / A;
                a1 = -2.0 * cw;
                a2 = 1.0 - alpha / A;
                break;
            case FilterType::lowShelf:
                b0 = A * ((A + 1.0) - (A - 1.0) * cw + 2.0 * sqrtA * alpha);
                b1 = 2.0 * A * ((A - 1.0) - (A + 1.0) * cw);
                b2 = A * ((A + 1.0) - (A - 1.0) * cw - 2.0 * sqrtA * alpha);
                a0 = (A + 1.0) + (A - 1.0) * cw + 2.0 * sqrtA * alpha;
                a1 = -2.0 * ((A - 1.0) + (A + 1.0) * cw);
                a2 = (A + 1.0) + (A - 1.0) * cw - 2.0 * sqrtA * alpha;
                break;
            case FilterType::highShelf:
                b0 = A * ((A + 1.0) + (A - 1.0) * cw + 2.0 * sqrtA * alpha);
                b1 = -2.0 * A * ((A - 1.0) + (A + 1.0) * cw);
                b2 = A * ((A + 1.0) + (A - 1.0) * cw - 2.0 * sqrtA * alpha);
                a0 = (A + 1.0) - (A - 1.0) * cw + 2.0 * sqrtA * alpha;
                a1 = 2.0 * ((A - 1.0) - (A + 1.0) * cw);
                a2 = (A + 1.0) - (A - 1.0) * cw - 2.0 * sqrtA * alpha;
                break;
            case FilterType::lowPass:
                b0 = (1.0 - cw) * 0.5;
                b1 = 1.0 - cw;
                b2 = b0;
                a0 = 1.0 + alpha;
                a1 = -2.0 * cw;
                a2 = 1.0 - alpha;
                break;
            case FilterType::highPass:
                b0 = (1.0 + cw) * 0.5;
                b1 = -(1.0 + cw);
                b2 = b0;
                a0 = 1.0 + alpha;
                a1 = -2.0 * cw;
                a2 = 1.0 - alpha;
                break;
        }

        result.b0 = static_cast<float>(b0 / a0);
        result.b1 = static_cast<float>(b1 / a0);
        result.b2 = static_cast<float>(b2 / a0);
        result.a1 = static_cast<float>(a1 / a0);
        result.a2 = static_cast<float>(a2 / a0);
        return result;
    }
};

// Direct-form I biquad with two state variables.
class Biquad {
  public:
    void setCoefficients(const BiquadCoefficients& coefficients) noexcept {
        coefficients_ = coefficients;
    }

    void reset() noexcept { x1_ = x2_ = y1_ = y2_ = 0.0f; }

    float process(float x) noexcept {
        const float y = coefficients_.b0 * x + coefficients_.b1 * x1_ + coefficients_.b2 * x2_ -
                        coefficients_.a1 * y1_ - coefficients_.a2 * y2_;
        x2_ = x1_;
        x1_ = x;
        y2_ = y1_;
        y1_ = y;
        return y;
    }

  private:
    BiquadCoefficients coefficients_{};
    float x1_ = 0.0f, x2_ = 0.0f, y1_ = 0.0f, y2_ = 0.0f;
};

// One band shared by both channels with independent state.
class StereoBiquad {
  public:
    void set(FilterType type, double sampleRate, double frequency, double q,
             double gainDb) noexcept {
        const BiquadCoefficients coefficients =
            BiquadCoefficients::from(type, sampleRate, frequency, q, gainDb);
        left_.setCoefficients(coefficients);
        right_.setCoefficients(coefficients);
    }

    void reset() noexcept {
        left_.reset();
        right_.reset();
    }

    void process(float& left, float& right) noexcept {
        left = left_.process(left);
        right = right_.process(right);
    }

  private:
    Biquad left_;
    Biquad right_;
};

// Fractional delay line with linear interpolation.
class DelayLine {
  public:
    void prepare(int maxSamples) {
        size_ = std::max(1, maxSamples) + 2;
        buffer_.assign(static_cast<std::size_t>(size_), 0.0f);
        write_ = 0;
    }

    void reset() noexcept {
        std::fill(buffer_.begin(), buffer_.end(), 0.0f);
        write_ = 0;
    }

    float read(float delaySamples) const noexcept {
        float position = static_cast<float>(write_) - delaySamples;
        while (position < 0.0f) position += static_cast<float>(size_);
        while (position >= static_cast<float>(size_)) position -= static_cast<float>(size_);

        const int index0 = static_cast<int>(position);
        const int index1 = (index0 + 1) % size_;
        const float fraction = position - static_cast<float>(index0);
        return buffer_[static_cast<std::size_t>(index0)] +
               (buffer_[static_cast<std::size_t>(index1)] -
                buffer_[static_cast<std::size_t>(index0)]) *
                   fraction;
    }

    void write(float value) noexcept {
        buffer_[static_cast<std::size_t>(write_)] = value;
        write_ = (write_ + 1) % size_;
    }

  private:
    std::vector<float> buffer_;
    int size_ = 1;
    int write_ = 0;
};

// Sine LFO, bipolar [-1, 1].
class SineLfo {
  public:
    void prepare(double sampleRate, double phase = 0.0) noexcept {
        sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;
        phase_ = phase - std::floor(phase);
    }

    void reset() noexcept { phase_ = 0.0; }

    void setRate(float hz) noexcept { rate_ = hz < 0.0f ? 0.0f : hz; }

    float process() noexcept {
        const float value = static_cast<float>(std::sin(2.0 * 3.14159265358979323846 * phase_));
        phase_ += static_cast<double>(rate_) / sampleRate_;
        if (phase_ >= 1.0) phase_ -= std::floor(phase_);
        return value;
    }

  private:
    double sampleRate_ = 48000.0;
    double phase_ = 0.0;
    float rate_ = 1.0f;
};

} // namespace overlay::reverb::dsp
