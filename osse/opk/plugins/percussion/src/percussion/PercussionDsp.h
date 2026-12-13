#pragma once

// JUCE-free DSP primitives for the Percussion port.
//
// Biquad, OnePoleHP, DelayLine and softClip are the shared ChordStudio csdsp
// routines from `Percussion/source/shared/csdsp/Csdsp.h`, re-expressed without
// JUCE (`juce::jlimit/jmax` -> std, `juce::MathConstants` -> local constants).
// The same re-expression already exists in
// `plugins/chop-station/src/chop/Csdsp.h`; this copy keeps the Percussion
// plugin self-contained.
//
// Reverb replaces `juce::Reverb` with a Freeverb-family implementation
// (public-domain Freeverb topology: 8 lowpass-feedback combs + 4 allpasses per
// channel), matching the JUCE Reverb algorithm's tuning and parameter law.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace opk::plugins::percussion::dsp {

inline constexpr double kPi = 3.14159265358979323846;
inline constexpr float kTwoPiF = 6.28318530717958647692f;
inline constexpr float kHalfPiF = 1.57079632679489661923f;

inline float clamp01(float value) noexcept { return std::clamp(value, 0.0f, 1.0f); }

// ---------------------------------------------------------------- filters
struct Biquad {
    enum class Type { lowpass, highpass, bandpass, peak, lowshelf, highshelf };

    void set(Type type, double sampleRate, double frequency, double q, double gainDb = 0.0) noexcept {
        frequency = std::clamp(frequency, 10.0, sampleRate * 0.49);
        q = std::max(0.05, q);
        const double w = 2.0 * kPi * frequency / sampleRate;
        const double cw = std::cos(w);
        const double sw = std::sin(w);
        const double alpha = sw / (2.0 * q);
        const double a = std::pow(10.0, gainDb / 40.0);
        double nb0 = 1, nb1 = 0, nb2 = 0, na0 = 1, na1 = 0, na2 = 0;

        switch (type) {
            case Type::lowpass:
                nb0 = (1 - cw) * 0.5;
                nb1 = 1 - cw;
                nb2 = nb0;
                na0 = 1 + alpha;
                na1 = -2 * cw;
                na2 = 1 - alpha;
                break;
            case Type::highpass:
                nb0 = (1 + cw) * 0.5;
                nb1 = -(1 + cw);
                nb2 = nb0;
                na0 = 1 + alpha;
                na1 = -2 * cw;
                na2 = 1 - alpha;
                break;
            case Type::bandpass:
                nb0 = alpha;
                nb1 = 0;
                nb2 = -alpha;
                na0 = 1 + alpha;
                na1 = -2 * cw;
                na2 = 1 - alpha;
                break;
            case Type::peak:
                nb0 = 1 + alpha * a;
                nb1 = -2 * cw;
                nb2 = 1 - alpha * a;
                na0 = 1 + alpha / a;
                na1 = -2 * cw;
                na2 = 1 - alpha / a;
                break;
            case Type::lowshelf: {
                const double s = 2.0 * std::sqrt(a) * alpha;
                nb0 = a * ((a + 1) - (a - 1) * cw + s);
                nb1 = 2 * a * ((a - 1) - (a + 1) * cw);
                nb2 = a * ((a + 1) - (a - 1) * cw - s);
                na0 = (a + 1) + (a - 1) * cw + s;
                na1 = -2 * ((a - 1) + (a + 1) * cw);
                na2 = (a + 1) + (a - 1) * cw - s;
                break;
            }
            case Type::highshelf: {
                const double s = 2.0 * std::sqrt(a) * alpha;
                nb0 = a * ((a + 1) + (a - 1) * cw + s);
                nb1 = -2 * a * ((a - 1) + (a + 1) * cw);
                nb2 = a * ((a + 1) + (a - 1) * cw - s);
                na0 = (a + 1) - (a - 1) * cw + s;
                na1 = 2 * ((a - 1) - (a + 1) * cw);
                na2 = (a + 1) - (a - 1) * cw - s;
                break;
            }
        }

        b0 = static_cast<float>(nb0 / na0);
        b1 = static_cast<float>(nb1 / na0);
        b2 = static_cast<float>(nb2 / na0);
        a1 = static_cast<float>(na1 / na0);
        a2 = static_cast<float>(na2 / na0);
    }

    float process(float x) noexcept {
        const float y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
        x2 = x1;
        x1 = x;
        y2 = y1;
        y1 = y;
        return y;
    }

    void reset() noexcept { x1 = x2 = y1 = y2 = 0.0f; }

    // Magnitude of the transfer function at `hz` (for the UI response curve).
    float magnitudeAt(double hz, double sampleRate) const noexcept {
        const double w = 2.0 * kPi * hz / sampleRate;
        const double cw = std::cos(w);
        const double sw = std::sin(w);
        const double c2 = std::cos(2.0 * w);
        const double s2 = std::sin(2.0 * w);
        const double nr = static_cast<double>(b0) + static_cast<double>(b1) * cw +
                          static_cast<double>(b2) * c2;
        const double ni = -(static_cast<double>(b1) * sw + static_cast<double>(b2) * s2);
        const double dr = 1.0 + static_cast<double>(a1) * cw + static_cast<double>(a2) * c2;
        const double di = -(static_cast<double>(a1) * sw + static_cast<double>(a2) * s2);
        const double den = std::max(dr * dr + di * di, 1.0e-18);
        return static_cast<float>(std::sqrt((nr * nr + ni * ni) / den));
    }

    float b0{1}, b1{0}, b2{0}, a1{0}, a2{0};
    float x1{0}, x2{0}, y1{0}, y2{0};
};

// Single pole high pass, the workhorse for "remove the mud" duties.
struct OnePoleHP {
    void set(double sampleRate, double frequency) noexcept {
        const double rc = 1.0 / (2.0 * kPi * std::max(1.0, frequency));
        alpha = static_cast<float>(rc / (rc + 1.0 / sampleRate));
    }

    float process(float x) noexcept {
        const float y = alpha * (yPrev + x - xPrev);
        xPrev = x;
        yPrev = y;
        return y;
    }

    void reset() noexcept { xPrev = yPrev = 0.0f; }

    float alpha{0.99f}, xPrev{0.0f}, yPrev{0.0f};
};

// ----------------------------------------------------------------- delay
struct DelayLine {
    void prepare(int maxSamples) {
        buffer.assign(static_cast<std::size_t>(std::max(4, maxSamples)), 0.0f);
        writePos = 0;
    }

    void clear() noexcept { std::fill(buffer.begin(), buffer.end(), 0.0f); }

    void write(float x) noexcept {
        buffer[static_cast<std::size_t>(writePos)] = x;
        if (++writePos >= static_cast<int>(buffer.size())) writePos = 0;
    }

    float readFrac(float delaySamples) const noexcept {
        const int size = static_cast<int>(buffer.size());
        delaySamples = std::clamp(delaySamples, 1.0f, static_cast<float>(size) - 2.0f);
        float readPos = static_cast<float>(writePos) - delaySamples;
        while (readPos < 0.0f) readPos += static_cast<float>(size);
        const int i0 = static_cast<int>(readPos);
        const float frac = readPos - static_cast<float>(i0);
        const int i1 = (i0 + 1) % size;
        return buffer[static_cast<std::size_t>(i0)] +
               frac * (buffer[static_cast<std::size_t>(i1)] -
                       buffer[static_cast<std::size_t>(i0)]);
    }

    int size() const noexcept { return static_cast<int>(buffer.size()); }

    std::vector<float> buffer;
    int writePos{0};
};

// ------------------------------------------------------------ waveshapes
enum class Drive { tube, tanh, hardClip, fold };

inline float softClip(float x, float drive, Drive type) noexcept {
    if (drive <= 0.001f) return x;
    const float g = 1.0f + drive * 4.0f;
    float y = x * g;

    // Divide the saturating shapes by g so small signals keep unity gain.
    switch (type) {
        case Drive::tube:
            y = ((y >= 0.0f) ? 1.0f - std::exp(-y) : -(1.0f - std::exp(y))) / g;
            break;
        case Drive::tanh:
            y = std::tanh(y) / g;
            break;
        case Drive::hardClip: {
            const float t = std::max(0.05f, 1.0f - drive * 0.7f);
            y = std::clamp(y, -t, t) / t;
            break;
        }
        case Drive::fold:
            if (y > 1.0f) y = 2.0f - y;
            if (y < -1.0f) y = -2.0f - y;
            y = std::sin(y * kHalfPiF);
            break;
    }

    return x * (1.0f - drive * 0.6f) + y * (drive * 0.6f);
}

// ----------------------------------------------------------------- reverb
// Freeverb-family stereo reverb (Schroeder combs + allpasses), replacing
// juce::Reverb. prepare() sizes the delay lines; process() never allocates.
class Reverb {
  public:
    struct Parameters {
        float roomSize = 0.5f;
        float damping = 0.5f;
        float wetLevel = 0.33f;
        float dryLevel = 0.4f;
        float width = 1.0f;
    };

    void prepare(double sampleRate) {
        const double scale = (sampleRate > 0.0 ? sampleRate : 44100.0) / 44100.0;
        static constexpr int kCombTuning[kCombs] = {1116, 1188, 1277, 1356, 1422, 1491, 1557, 1617};
        static constexpr int kAllpassTuning[kAllpasses] = {556, 441, 341, 225};
        for (int i = 0; i < kCombs; ++i) {
            combL_[i].setSize(std::max(8, static_cast<int>(kCombTuning[i] * scale)));
            combR_[i].setSize(std::max(8, static_cast<int>((kCombTuning[i] + kStereoSpread) * scale)));
        }
        for (int i = 0; i < kAllpasses; ++i) {
            apL_[i].setSize(std::max(8, static_cast<int>(kAllpassTuning[i] * scale)));
            apR_[i].setSize(std::max(8, static_cast<int>((kAllpassTuning[i] + kStereoSpread) * scale)));
        }
        reset();
    }

    void reset() noexcept {
        for (int i = 0; i < kCombs; ++i) {
            combL_[i].reset();
            combR_[i].reset();
        }
        for (int i = 0; i < kAllpasses; ++i) {
            apL_[i].reset();
            apR_[i].reset();
        }
    }

    void setParameters(const Parameters& parameters) noexcept {
        params = parameters;
        const float feedback = parameters.roomSize * 0.28f + 0.7f;
        const float damp1 = parameters.damping * 0.4f;
        const float damp2 = 1.0f - damp1;
        for (int i = 0; i < kCombs; ++i) {
            combL_[i].feedback = feedback;
            combR_[i].feedback = feedback;
            combL_[i].damp1 = damp1;
            combR_[i].damp1 = damp1;
            combL_[i].damp2 = damp2;
            combR_[i].damp2 = damp2;
        }
        for (int i = 0; i < kAllpasses; ++i) {
            apL_[i].feedback = 0.5f;
            apR_[i].feedback = 0.5f;
        }
    }

    void processStereo(float* left, float* right, int numSamples) noexcept {
        const float wet1 = params.wetLevel * (params.width * 0.5f + 0.5f);
        const float wet2 = params.wetLevel * ((1.0f - params.width) * 0.5f);
        const float dry = params.dryLevel;

        for (int n = 0; n < numSamples; ++n) {
            const float inL = left[n];
            const float inR = right[n];
            const float input = (inL + inR) * kFixedGain;

            float outL = 0.0f;
            float outR = 0.0f;
            for (int i = 0; i < kCombs; ++i) {
                outL += combL_[i].process(input);
                outR += combR_[i].process(input);
            }
            for (int i = 0; i < kAllpasses; ++i) {
                outL = apL_[i].process(outL);
                outR = apR_[i].process(outR);
            }

            left[n] = outL * wet1 + outR * wet2 + inL * dry;
            right[n] = outR * wet1 + outL * wet2 + inR * dry;
        }
    }

    void processMono(float* data, int numSamples) noexcept {
        for (int n = 0; n < numSamples; ++n) {
            const float in = data[n];
            float outL = 0.0f;
            float outR = 0.0f;
            const float input = in * 2.0f * kFixedGain;
            for (int i = 0; i < kCombs; ++i) {
                outL += combL_[i].process(input);
                outR += combR_[i].process(input);
            }
            for (int i = 0; i < kAllpasses; ++i) {
                outL = apL_[i].process(outL);
                outR = apR_[i].process(outR);
            }
            const float wet1 = params.wetLevel * (params.width * 0.5f + 0.5f);
            const float wet2 = params.wetLevel * ((1.0f - params.width) * 0.5f);
            data[n] = (outL * wet1 + outR * wet2) + in * params.dryLevel;
        }
    }

  private:
    struct Comb {
        void setSize(int size) {
            buffer.assign(static_cast<std::size_t>(std::max(8, size)), 0.0f);
            index = 0;
            filterStore = 0.0f;
        }
        void reset() noexcept {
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
        std::vector<float> buffer;
        int index = 0;
        float filterStore = 0.0f;
        float feedback = 0.5f;
        float damp1 = 0.5f;
        float damp2 = 0.5f;
    };

    struct Allpass {
        void setSize(int size) {
            buffer.assign(static_cast<std::size_t>(std::max(8, size)), 0.0f);
            index = 0;
        }
        void reset() noexcept {
            std::fill(buffer.begin(), buffer.end(), 0.0f);
            index = 0;
        }
        float process(float input) noexcept {
            const float buffered = buffer[static_cast<std::size_t>(index)];
            const float output = -input + buffered;
            buffer[static_cast<std::size_t>(index)] = input + buffered * feedback;
            if (++index >= static_cast<int>(buffer.size())) index = 0;
            return output;
        }
        std::vector<float> buffer;
        int index = 0;
        float feedback = 0.5f;
    };

    static constexpr int kCombs = 8;
    static constexpr int kAllpasses = 4;
    static constexpr int kStereoSpread = 23;
    static constexpr float kFixedGain = 0.015f;

    Comb combL_[kCombs];
    Comb combR_[kCombs];
    Allpass apL_[kAllpasses];
    Allpass apR_[kAllpasses];
    Parameters params;
};

} // namespace opk::plugins::percussion::dsp
