#pragma once

// JUCE-free re-expression of Nexus-Reverb's Source/Dsp/ReverbEngine.h.
//
// The FDN topology, parameter mapping, tuning tables and early-reflection
// structure are kept verbatim from the original engine. Only the framework
// glue changed: juce::AudioBuffer became plain channel pointers,
// juce::jlimit/jmax/jmin became std::clamp/max/min and juce::MathConstants
// became local constants. The csdsp primitives it relies on (DelayLine,
// Allpass, Biquad) are re-expressed without JUCE; the biquad coefficients are
// the standard RBJ cookbook formulas used by the workspace's shared csdsp.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace nexus {

inline constexpr float kPiF = 3.14159265358979323846f;
inline constexpr double kPiD = 3.14159265358979323846;

inline float clamp01(float value) noexcept { return std::clamp(value, 0.0f, 1.0f); }
inline float dbToGain(float db) noexcept { return std::pow(10.0f, db * 0.05f); }

struct Settings {
    int mode{1};
    float size{60.0f};
    float decay{3.2f};
    float damping{45.0f};
    float preDelay{20.0f};
    float diffusion{70.0f};
    float early{40.0f};
    float modDepth{20.0f};
    float modRate{0.55f};
    float width{1.0f};
    float eqLow{0.0f};
    float eqMid{0.0f};
    float eqHigh{0.0f};
    float lowCut{40.0f};
    float highCut{12000.0f};
    float stereo{15.0f};
    float mix{0.3f};
    float outputDb{0.0f};
    bool freeze{false};

    bool equalsForConfig(const Settings& o) const noexcept {
        auto near = [](float a, float b) noexcept {
            return std::abs(a - b) < (std::abs(a) > 1.0f ? std::abs(a) * 0.001f : 0.001f);
        };
        return mode == o.mode && near(size, o.size) && near(decay, o.decay) &&
               near(damping, o.damping) && near(preDelay, o.preDelay) &&
               near(diffusion, o.diffusion) && near(early, o.early) &&
               near(modDepth, o.modDepth) && near(modRate, o.modRate) &&
               near(width, o.width) && near(eqLow, o.eqLow) && near(eqMid, o.eqMid) &&
               near(eqHigh, o.eqHigh) && near(lowCut, o.lowCut) && near(highCut, o.highCut) &&
               near(stereo, o.stereo) && near(mix, o.mix) && near(outputDb, o.outputDb) &&
               freeze == o.freeze;
    }
};

// ---------------------------------------------------------------- primitives
// Fractional delay line with linear interpolation (csdsp::DelayLine).
class DelayLine {
  public:
    void prepare(int maxSamples) {
        buffer_.assign(static_cast<std::size_t>(std::max(4, maxSamples)), 0.0f);
        writePos_ = 0;
    }

    void clear() noexcept { std::fill(buffer_.begin(), buffer_.end(), 0.0f); }

    int size() const noexcept { return static_cast<int>(buffer_.size()); }

    void write(float value) noexcept {
        buffer_[static_cast<std::size_t>(writePos_)] = value;
        if (++writePos_ >= static_cast<int>(buffer_.size())) writePos_ = 0;
    }

    float readFrac(float delaySamples) const noexcept {
        const int size = static_cast<int>(buffer_.size());
        delaySamples = std::clamp(delaySamples, 1.0f, static_cast<float>(size) - 2.0f);
        // Double precision keeps the wrap exact: in float, a read one sample
        // before the write head rounds up to exactly `size`.
        double readPos = static_cast<double>(writePos_) - static_cast<double>(delaySamples);
        while (readPos < 0.0) readPos += static_cast<double>(size);
        int i0 = static_cast<int>(readPos);
        if (i0 >= size) i0 = size - 1;
        const float frac = static_cast<float>(readPos - static_cast<double>(i0));
        const int i1 = (i0 + 1) % size;
        return buffer_[static_cast<std::size_t>(i0)] +
               frac * (buffer_[static_cast<std::size_t>(i1)] -
                       buffer_[static_cast<std::size_t>(i0)]);
    }

  private:
    std::vector<float> buffer_;
    int writePos_{0};
};

// Schroeder allpass used for input diffusion (csdsp::Allpass).
class Allpass {
  public:
    void prepare(int maxSamples) {
        buffer_.assign(static_cast<std::size_t>(std::max(16, maxSamples)), 0.0f);
        index_ = 0;
    }

    void clear() noexcept { std::fill(buffer_.begin(), buffer_.end(), 0.0f); }

    float process(float input, float g) noexcept {
        const float delayed = buffer_[static_cast<std::size_t>(index_)];
        const float w = input + g * delayed;
        buffer_[static_cast<std::size_t>(index_)] = w;
        if (++index_ >= static_cast<int>(buffer_.size())) index_ = 0;
        return delayed - g * w;
    }

  private:
    std::vector<float> buffer_;
    int index_{0};
};

// RBJ biquad with the full filter set the engine uses (csdsp::Biquad).
class Biquad {
  public:
    enum class Type { lowpass, highpass, bandpass, peak, lowshelf, highshelf };

    void set(Type t, double sr, double freq, double q, double gainDb = 0.0) noexcept {
        freq = std::clamp(freq, 10.0, sr * 0.49);
        q = std::max(0.05, q);
        const double w = 2.0 * kPiD * freq / sr;
        const double cw = std::cos(w), sw = std::sin(w);
        const double alpha = sw / (2.0 * q);
        const double A = std::pow(10.0, gainDb / 40.0);
        double nb0 = 1, nb1 = 0, nb2 = 0, na0 = 1, na1 = 0, na2 = 0;

        switch (t) {
            case Type::lowpass:
                nb0 = (1 - cw) * 0.5; nb1 = 1 - cw; nb2 = nb0;
                na0 = 1 + alpha; na1 = -2 * cw; na2 = 1 - alpha;
                break;
            case Type::highpass:
                nb0 = (1 + cw) * 0.5; nb1 = -(1 + cw); nb2 = nb0;
                na0 = 1 + alpha; na1 = -2 * cw; na2 = 1 - alpha;
                break;
            case Type::bandpass:
                nb0 = alpha; nb1 = 0; nb2 = -alpha;
                na0 = 1 + alpha; na1 = -2 * cw; na2 = 1 - alpha;
                break;
            case Type::peak:
                nb0 = 1 + alpha * A; nb1 = -2 * cw; nb2 = 1 - alpha * A;
                na0 = 1 + alpha / A; na1 = -2 * cw; na2 = 1 - alpha / A;
                break;
            case Type::lowshelf: {
                const double s = 2.0 * std::sqrt(A) * alpha;
                nb0 = A * ((A + 1) - (A - 1) * cw + s);
                nb1 = 2 * A * ((A - 1) - (A + 1) * cw);
                nb2 = A * ((A + 1) - (A - 1) * cw - s);
                na0 = (A + 1) + (A - 1) * cw + s;
                na1 = -2 * ((A - 1) + (A + 1) * cw);
                na2 = (A + 1) + (A - 1) * cw - s;
                break;
            }
            case Type::highshelf: {
                const double s = 2.0 * std::sqrt(A) * alpha;
                nb0 = A * ((A + 1) + (A - 1) * cw + s);
                nb1 = -2 * A * ((A - 1) + (A + 1) * cw);
                nb2 = A * ((A + 1) + (A - 1) * cw - s);
                na0 = (A + 1) - (A - 1) * cw + s;
                na1 = 2 * ((A - 1) - (A + 1) * cw);
                na2 = (A + 1) - (A - 1) * cw - s;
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
        x2 = x1; x1 = x;
        y2 = y1; y1 = y;
        return y;
    }

    void reset() noexcept { x1 = x2 = y1 = y2 = 0.0f; }

    // |H(e^jw)| for the response display.
    double magnitude(double omega) const noexcept {
        const double cw = std::cos(omega), sw = std::sin(omega);
        const double c2 = std::cos(2.0 * omega), s2 = std::sin(2.0 * omega);
        const double nRe = b0 + b1 * cw + b2 * c2;
        const double nIm = -b1 * sw - b2 * s2;
        const double dRe = 1.0 + a1 * cw + a2 * c2;
        const double dIm = -a1 * sw - a2 * s2;
        const double num = std::sqrt(nRe * nRe + nIm * nIm);
        const double den = std::sqrt(dRe * dRe + dIm * dIm);
        return den > 1.0e-12 ? num / den : 1.0;
    }

    float b0{1}, b1{0}, b2{0}, a1{0}, a2{0};
    float x1{0}, x2{0}, y1{0}, y2{0};
};

// Eight-line feedback delay network reverb. Input diffusion -> FDN with a
// Hadamard mixing matrix -> damping + per-line gain -> early reflections,
// tone section and mid/side width.
class Engine {
  public:
    void prepare(double sr, int /*maxBlock*/) {
        sampleRate = sr;

        const int maxLine = static_cast<int>(sr * 2.0) + 8;
        for (auto& l : lines) l.prepare(maxLine);

        preL.prepare(static_cast<int>(sr * 0.45) + 8);
        preR.prepare(static_cast<int>(sr * 0.45) + 8);

        static const double diffTimes[4] = {0.0047, 0.0079, 0.0127, 0.0193};
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < 4; ++i)
                diffusers[c][i].prepare(static_cast<int>(sr * diffTimes[i]));

        reset();
        configValid = false;
    }

    // Rebuild predelay / early-tap / modulation / biquad coefficients.
    // No delay-line resize, no allocation.
    void updateConfig(const Settings& s) {
        if (configValid && s.equalsForConfig(lastConfig)) return;
        lastConfig = s;
        configValid = true;
        updateConfigUnlocked(s);
    }

    void reset() {
        for (auto& l : lines) l.clear();
        preL.clear();
        preR.clear();

        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < 4; ++i) diffusers[c][i].clear();

        for (int k = 0; k < 8; ++k) {
            dampY[k] = 0.0f;
            modPhase[k] = 0.0f;
        }
        for (auto& f : hp) f.reset();
        for (auto& f : lp) f.reset();
        for (auto& f : shelfLo) f.reset();
        for (auto& f : peakMid) f.reset();
        for (auto& f : shelfHi) f.reset();
        erLpL = 0.0f;
        erLpR = 0.0f;
    }

    void process(float* left, float* right, int n, const Settings& s) noexcept {
        if (left == nullptr || n <= 0) return;

        updateConfig(s);

        const float mix = clamp01(s.mix);
        const float width = std::clamp(s.width, 0.0f, 2.0f);
        const float outGain = dbToGain(s.outputDb);
        const float diffG = 0.62f * clamp01(s.diffusion);
        const bool freeze = s.freeze;

        for (int i = 0; i < n; ++i) {
            const float inL = left[i];
            const float inR = right != nullptr ? right[i] : inL;

            preL.write(inL);
            preR.write(inR);

            float pl = preL.readFrac(preSamples);
            float pr = preR.readFrac(preSamplesR);

            float erL = 0.0f, erR = 0.0f;
            if (earlyGain > 0.0f) {
                for (int t = 0; t < 6; ++t) {
                    erL += preL.readFrac(erTaps[t]) * erWeights[t];
                    erR += preR.readFrac(erTaps[t] * 1.13f) * erWeights[t];
                }
                // Overlay Space: the raw taps are too bright when `early` is
                // raised, so the early path gets its own absorption filter.
                erLpL += erLpCoef * (erL - erLpL);
                erLpR += erLpCoef * (erR - erLpR);
                erL = erLpL;
                erR = erLpR;
            }

            for (int d = 0; d < 4; ++d) {
                pl = diffusers[0][d].process(pl, diffG);
                pr = diffusers[1][d].process(pr, diffG);
            }

            float v[8];
            for (int k = 0; k < 8; ++k) {
                modPhase[k] += modInc[k];
                if (modPhase[k] > 2.0f * kPiF) modPhase[k] -= 2.0f * kPiF;

                const float m = 1.0f + modDepth * std::sin(modPhase[k]);
                v[k] = lines[k].readFrac(lenSamples[k] * m);
            }

            hadamard(v);

            for (int k = 0; k < 8; ++k) {
                dampY[k] += dampCoef * (v[k] - dampY[k]);
                v[k] = dampY[k] * gain[k];
            }

            const float feedA = freeze ? 0.0f : pl;
            const float feedB = freeze ? 0.0f : pr;

            for (int k = 0; k < 4; ++k) lines[k].write(feedA + v[k]);
            for (int k = 4; k < 8; ++k) lines[k].write(feedB + v[k]);

            float wetL = (v[0] + v[2] + v[4] + v[6]) * 0.5f;
            float wetR = (v[1] + v[3] + v[5] + v[7]) * 0.5f;
            wetL += erL * earlyGain;
            wetR += erR * earlyGain;

            for (int c = 0; c < 2; ++c) {
                float& w = (c == 0) ? wetL : wetR;
                w = hp[c].process(w);
                w = lp[c].process(w);
                w = shelfLo[c].process(w);
                w = peakMid[c].process(w);
                w = shelfHi[c].process(w);
            }

            const float mid = (wetL + wetR) * 0.5f;
            const float side = (wetL - wetR) * 0.5f * width;
            wetL = mid + side;
            wetR = mid - side;

            left[i] = (inL * (1.0f - mix) + wetL * mix) * outGain;
            if (right != nullptr)
                right[i] = (inR * (1.0f - mix) + wetR * mix) * outGain;
        }
    }

    // Combined magnitude response of the tone section, for the UI curve.
    float responseDb(float hz) const noexcept {
        if (sampleRate <= 0.0 || hz <= 0.0f) return 0.0f;
        const double omega = 2.0 * kPiD * static_cast<double>(hz) / sampleRate;
        const double magnitude = hp[0].magnitude(omega) * lp[0].magnitude(omega) *
                                 shelfLo[0].magnitude(omega) * peakMid[0].magnitude(omega) *
                                 shelfHi[0].magnitude(omega);
        return static_cast<float>(20.0 * std::log10(std::max(1.0e-9, magnitude)));
    }

    double sampleRateValue() const noexcept { return sampleRate; }

  private:
    static void hadamard(float* v) {
        for (int step = 1; step < 8; step <<= 1)
            for (int i = 0; i < 8; i += step * 2)
                for (int j = 0; j < step; ++j) {
                    const float a = v[i + j], b = v[i + j + step];
                    v[i + j] = a + b;
                    v[i + j + step] = a - b;
                }

        constexpr float norm = 0.35355339f;
        for (int i = 0; i < 8; ++i) v[i] *= norm;
    }

    void updateConfigUnlocked(const Settings& s) {
        static const float base[4][8] = {
            {0.029f, 0.037f, 0.041f, 0.043f, 0.047f, 0.053f, 0.059f, 0.061f},
            {0.063f, 0.073f, 0.079f, 0.083f, 0.089f, 0.097f, 0.101f, 0.103f},
            {0.023f, 0.029f, 0.031f, 0.037f, 0.041f, 0.043f, 0.047f, 0.053f},
            {0.113f, 0.127f, 0.131f, 0.137f, 0.149f, 0.157f, 0.163f, 0.167f}};

        const int mode = std::clamp(s.mode, 0, 3);
        const float scale = 0.55f + clamp01(s.size * 0.01f) * 1.45f;
        const float decay = std::max(0.15f, s.decay);

        for (int k = 0; k < 8; ++k) {
            const float lenSec = base[mode][k] * scale;
            lenSamples[k] = std::clamp(lenSec * static_cast<float>(sampleRate), 8.0f,
                                       static_cast<float>(lines[k].size()) - 4.0f);
            gain[k] = s.freeze
                          ? 0.9999f
                          : std::clamp(std::pow(10.0f, -3.0f * lenSec / decay), 0.0f, 0.9995f);
        }

        // Damping: one-pole low pass per line, brighter with a low value.
        const float dampHz =
            18000.0f * std::pow(800.0f / 18000.0f, clamp01(s.damping * 0.01f));
        dampCoef =
            1.0f - std::exp(-2.0f * kPiF * dampHz / static_cast<float>(sampleRate));

        preSamples = std::clamp(std::max(0.0f, s.preDelay) * static_cast<float>(sampleRate) * 0.001f + 1.0f,
                                1.0f, static_cast<float>(preL.size()) - 4.0f);
        const float stOff = std::clamp(s.stereo, 0.0f, 25.0f) * 0.001f * static_cast<float>(sampleRate);
        preSamplesR = std::min(static_cast<float>(preR.size()) - 4.0f, preSamples + stOff);

        earlyGain = clamp01(s.early * 0.01f) * 0.55f;
        // Early-reflection absorption: fixed 6 kHz one-pole, independent of
        // the late-tail damping. Only the early path is filtered.
        erLpCoef = 1.0f - std::exp(-2.0f * kPiF * 6000.0f /
                                   static_cast<float>(sampleRate));
        static const float erBase[6] = {0.007f, 0.011f, 0.019f, 0.029f, 0.041f, 0.053f};
        for (int t = 0; t < 6; ++t) {
            erTaps[t] = std::clamp(erBase[t] * scale * static_cast<float>(sampleRate) + 1.0f,
                                  1.0f, static_cast<float>(preL.size()) - 4.0f);
            erWeights[t] = 1.0f / static_cast<float>(t + 2);
        }

        modDepth = clamp01(s.modDepth * 0.01f) * 0.0022f;
        for (int k = 0; k < 8; ++k)
            modInc[k] = static_cast<float>(2.0 * kPiD * std::clamp(s.modRate, 0.02f, 10.0f) *
                                           (0.7 + 0.09 * k) / sampleRate);

        for (int c = 0; c < 2; ++c) {
            hp[c].set(Biquad::Type::highpass, sampleRate, s.lowCut, 0.707);
            lp[c].set(Biquad::Type::lowpass, sampleRate, s.highCut, 0.707);
            shelfLo[c].set(Biquad::Type::lowshelf, sampleRate, 150.0, 0.707, s.eqLow);
            peakMid[c].set(Biquad::Type::peak, sampleRate, 1000.0, 0.9, s.eqMid);
            shelfHi[c].set(Biquad::Type::highshelf, sampleRate, 6000.0, 0.707, s.eqHigh);
        }
    }

    double sampleRate{0.0}; // set by prepare()

    DelayLine lines[8];
    DelayLine preL, preR;
    Allpass diffusers[2][4];
    Biquad hp[2], lp[2], shelfLo[2], peakMid[2], shelfHi[2];

    float lenSamples[8]{100, 200, 300, 400, 500, 600, 700, 800};
    float gain[8]{};
    float dampY[8]{};
    float dampCoef{0.5f};
    float modPhase[8]{};
    float modInc[8]{};
    float modDepth{0.0f};

    float preSamples{100.0f}, preSamplesR{100.0f};
    float erTaps[6]{100, 200, 300, 400, 500, 600};
    float erWeights[6]{0.5f, 0.33f, 0.25f, 0.2f, 0.16f, 0.14f};
    float earlyGain{0.0f};
    float erLpL{0.0f}, erLpR{0.0f}, erLpCoef{0.5f};

    Settings lastConfig{};
    bool configValid{false};
};

} // namespace nexus
