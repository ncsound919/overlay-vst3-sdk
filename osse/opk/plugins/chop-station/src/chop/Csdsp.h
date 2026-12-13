#pragma once

// JUCE-free DSP primitives used by the Chop Station engine.
//
// Biquad, DelayLine, BitCrusher, softClip and detectSlices are the shared
// ChordStudio csdsp routines from `Percussion/source/shared/csdsp/Csdsp.h`,
// re-expressed without JUCE (`juce::jlimit/jmax` -> std). The reverb replaces
// `juce::Reverb` with a Freeverb-family implementation (public-domain
// Freeverb topology: 8 lowpass-feedback combs + 4 allpasses per channel).

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace chopstation::csdsp {

inline float clamp01(float value) noexcept {
    return std::clamp(value, 0.0f, 1.0f);
}

inline float dbToGain(float db) noexcept {
    return std::pow(10.0f, db * 0.05f);
}

inline float gainToDb(float gain) noexcept {
    return 20.0f * std::log10(std::max(1.0e-6f, gain));
}

// ---------------------------------------------------------------- filters
struct Biquad {
    enum class Type { lowpass, highpass, bandpass, peak, lowshelf, highshelf };

    void set(Type type, double sampleRate, double frequency, double q, double gainDb = 0.0) noexcept {
        frequency = std::clamp(frequency, 10.0, sampleRate * 0.49);
        q = std::max(0.05, q);
        const double w = 2.0 * 3.14159265358979323846 * frequency / sampleRate;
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

    float b0{1}, b1{0}, b2{0}, a1{0}, a2{0};
    float x1{0}, x2{0}, y1{0}, y2{0};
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
            y = std::sin(y * 1.57079632679489661923f);
            break;
    }

    return x * (1.0f - drive * 0.6f) + y * (drive * 0.6f);
}

// Quantiser with sample-and-hold rate reduction (the lo-fi block).
struct BitCrusher {
    void set(float bits, float reduction) noexcept {
        step = std::pow(2.0f, std::clamp(bits, 1.0f, 16.0f)) * 0.5f;
        hold = std::max(1, static_cast<int>(std::round(std::clamp(reduction, 1.0f, 16.0f))));
    }

    float process(float x) noexcept {
        if (--counter <= 0) {
            counter = hold;
            held = std::round(x * step) / step;
        }
        return held;
    }

    void reset() noexcept {
        counter = 0;
        held = 0.0f;
    }

    float step{1024.0f}, held{0.0f};
    int hold{1}, counter{0};
};

// ------------------------------------------------------------- utilities
// Offline onset detection, from the Chop Station slice finder.
// Returns slice start positions in samples, always beginning with 0.
inline std::vector<int> detectSlices(const float* data, int numSamples, double sampleRate,
                                    float sensitivity, float minDistanceSec) {
    std::vector<int> slices{0};
    if (data == nullptr || numSamples <= 0) return slices;

    const float frameSec = 0.01f;
    const int frameSize = std::max(1, static_cast<int>(sampleRate * frameSec));
    const int numFrames = numSamples / frameSize;
    if (numFrames < 4) return slices;

    std::vector<float> energy(static_cast<std::size_t>(numFrames), 0.0f);
    for (int f = 0; f < numFrames; ++f) {
        float sum = 0.0f;
        const int offset = f * frameSize;
        for (int i = 0; i < frameSize; ++i) {
            const float v = data[offset + i];
            sum += v * v;
        }
        energy[static_cast<std::size_t>(f)] = std::sqrt(sum / static_cast<float>(frameSize));
    }

    std::vector<float> flux(static_cast<std::size_t>(numFrames), 0.0f);
    float maxFlux = 0.0f;
    for (int f = 1; f < numFrames; ++f) {
        const float d = energy[static_cast<std::size_t>(f)] - energy[static_cast<std::size_t>(f - 1)];
        flux[static_cast<std::size_t>(f)] = d > 0.0f ? d : 0.0f;
        maxFlux = std::max(maxFlux, flux[static_cast<std::size_t>(f)]);
    }

    if (maxFlux <= 0.0f) return slices;

    const float threshold = maxFlux * (1.0f - clamp01(sensitivity) * 0.8f);
    const int minFrames = std::max(1, static_cast<int>(minDistanceSec / frameSec));
    int last = 0;

    for (int f = 2; f < numFrames - 1; ++f) {
        if (flux[static_cast<std::size_t>(f)] > threshold &&
            flux[static_cast<std::size_t>(f)] >= flux[static_cast<std::size_t>(f - 1)] &&
            flux[static_cast<std::size_t>(f)] >= flux[static_cast<std::size_t>(f + 1)] &&
            (f - last) >= minFrames) {
            int pos = f * frameSize;
            // Snap to the nearest zero crossing within 10 ms so slices do not click.
            const int win = static_cast<int>(sampleRate * 0.01);
            const int lo = std::max(0, pos - win);
            const int hi = std::min(numSamples - 2, pos + win);
            for (int i = lo; i < hi; ++i) {
                if ((data[i] >= 0.0f) != (data[i + 1] >= 0.0f)) {
                    pos = i;
                    break;
                }
            }

            if (!slices.empty() && pos - slices.back() < static_cast<int>(sampleRate * 0.02)) {
                continue;
            }
            slices.push_back(pos);
            last = f;
        }
    }

    return slices;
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

} // namespace chopstation::csdsp
