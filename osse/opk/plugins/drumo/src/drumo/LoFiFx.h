#pragma once

// Lo-fi drum bus colour for DrumO, adapted from Overlay Lo-Fi's DSP:
//
//   E:\VST PLUGINS\Overlay-Lo-Fi\source\overlay_lo-fi\Source\LoFiDsp.h
//   (same code vendored JUCE-free at
//    opk/plugins/overlay-lo-fi/src/dsp/LoFiDsp.h and ModDelay.h)
//
// Rng, Walker, OnePole, Pink, Crackle, ModDelay and shape() are copied from
// that source. Wobble (wow/flutter over the modulated delay), VinylNoise
// (hiss + crackle) and LowCut are DrumO wrappers.
//
// Real-time contract: nothing here allocates after prepare(), and there are no
// locks, exceptions or I/O on the audio path.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace drumo::lofi {

inline constexpr float kTwoPi = 6.28318530717958647692f;

// ---------------------------------------------------------------- random --

struct Rng {
    std::uint32_t s{0x9e3779b9u};

    void seed(std::uint32_t v) noexcept { s = v != 0 ? v : 0x9e3779b9u; }

    std::uint32_t next() noexcept {
        s ^= s << 13;
        s ^= s >> 17;
        s ^= s << 5;
        return s;
    }

    float uni() noexcept { return static_cast<float>(next() >> 8) * (1.0f / 16777216.0f); }
    float bipolar() noexcept { return uni() * 2.0f - 1.0f; }
};

// Smoothed random walk: a new target every 1/rate seconds joined by smoothstep.
struct Walker {
    float a{0.0f};
    float b{0.0f};
    double phase{0.0};

    void reset(Rng& rng) noexcept {
        a = rng.bipolar();
        b = rng.bipolar();
        phase = 0.0;
    }

    float next(Rng& rng, double rateHz, double sampleRate) noexcept {
        phase += rateHz / sampleRate;
        while (phase >= 1.0) {
            phase -= 1.0;
            a = b;
            b = rng.bipolar();
        }
        const auto t = static_cast<float>(phase);
        const float smooth = t * t * (3.0f - 2.0f * t);
        return a + (b - a) * smooth;
    }
};

// ---------------------------------------------------------------- filters --

struct OnePole {
    float z{0.0f};
    float c{0.0f};

    void setLowpass(double hz, double sampleRate) noexcept {
        c = static_cast<float>(std::exp(-2.0 * 3.14159265358979 * hz / sampleRate));
    }
    float lp(float x) noexcept {
        z = x * (1.0f - c) + z * c;
        return z;
    }
    float hp(float x) noexcept { return x - lp(x); }
    void reset() noexcept { z = 0.0f; }
};

// Paul Kellet's economy pink-noise filter.
struct Pink {
    static constexpr float kPole0 = 0.99765f;
    static constexpr float kTap0 = 0.0990460f;
    static constexpr float kPole1 = 0.96300f;
    static constexpr float kTap1 = 0.2965164f;
    static constexpr float kPole2 = 0.57000f;
    static constexpr float kTap2 = 1.0526913f;
    static constexpr float kWhite = 0.1848f;

    float b0{0.0f};
    float b1{0.0f};
    float b2{0.0f};

    float process(float w) noexcept {
        b0 = kPole0 * b0 + w * kTap0;
        b1 = kPole1 * b1 + w * kTap1;
        b2 = kPole2 * b2 + w * kTap2;
        return (b0 + b1 + b2 + w * kWhite) * 0.25f;
    }

    void reset() noexcept { b0 = b1 = b2 = 0.0f; }
};

// Record-surface impulses: Poisson events, each a short filtered burst with a
// heavy-tailed amplitude.
struct Crackle {
    float env{0.0f};
    float decay{0.0f};
    float amp{0.0f};
    float sign{1.0f};
    OnePole shapeFilter;

    float next(Rng& rng, double eventsPerSec, double sampleRate, double decayMs, double lpHz) noexcept {
        if (rng.uni() < static_cast<float>(eventsPerSec / sampleRate)) {
            const float u = rng.uni();
            amp = 0.08f + 0.92f * u * u * u;
            sign = rng.uni() < 0.5f ? -1.0f : 1.0f;
            env = 1.0f;
            const auto ms = decayMs * (0.5 + rng.uni());
            decay = static_cast<float>(std::exp(-1.0 / (ms * 0.001 * sampleRate)));
            shapeFilter.setLowpass(lpHz, sampleRate);
        }
        if (env < 1.0e-4f) return shapeFilter.lp(0.0f);
        const float burst = sign * amp * env * (0.6f + 0.4f * rng.bipolar());
        env *= decay;
        return shapeFilter.lp(burst);
    }

    void reset(double sampleRate = 0.0, double lpHz = 8000.0) noexcept {
        env = 0.0f;
        if (sampleRate > 0.0) {
            shapeFilter.setLowpass(lpHz, sampleRate);
            shapeFilter.reset();
        }
    }
};

// ---------------------------------------------------------- modulated delay --

// Stereo fractional delay with a smoothed read position; the wow/flutter
// modulation rides on its delay time. (Port of Overlay Lo-Fi's fx::ModDelay.)
class ModDelay {
  public:
    void prepare(double sampleRate, float maxDelayMs) {
        sr = sampleRate > 0.0 ? sampleRate : 48000.0;
        const int maxSamples = static_cast<int>(maxDelayMs * 0.001 * sr) + 8;
        lineL_.assign(static_cast<std::size_t>(std::max(maxSamples, 8)), 0.0f);
        lineR_.assign(static_cast<std::size_t>(std::max(maxSamples, 8)), 0.0f);
        write_ = 0;
        reset();
    }

    void reset() {
        std::fill(lineL_.begin(), lineL_.end(), 0.0f);
        std::fill(lineR_.begin(), lineR_.end(), 0.0f);
        write_ = 0;
        sinceReset_ = 0;
    }

    void setStartupFadeMs(float ms) noexcept {
        fadeSamples_ = std::max(0, static_cast<int>(ms * 0.001f * static_cast<float>(sr)));
    }

    void setTimeMs(float baseMs, float depthMs) noexcept {
        baseSamples_ = baseMs * 0.001f * static_cast<float>(sr);
        depthSamples_ = depthMs * 0.001f * static_cast<float>(sr);
    }

    void setMix(float m) noexcept { mix_ = std::clamp(m, 0.0f, 1.0f); }

    // modL / modR are LFO values in [-1, 1].
    void process(float& l, float& r, float modL, float modR) noexcept {
        const int size = static_cast<int>(lineL_.size());
        if (size < 4) return;

        const float dL = std::max(1.0f, baseSamples_ + depthSamples_ * modL);
        const float dR = std::max(1.0f, baseSamples_ + depthSamples_ * modR);

        float wetGain = 1.0f;
        if (fadeSamples_ > 0) {
            const int filled = static_cast<int>(std::ceil(baseSamples_ + depthSamples_)) + 2;
            if (sinceReset_ < filled) {
                wetGain = 0.0f;
            } else if (sinceReset_ < filled + fadeSamples_) {
                wetGain = static_cast<float>(sinceReset_ - filled) / static_cast<float>(fadeSamples_);
            }
        }

        const auto read = [size](const std::vector<float>& line, int write, float delay) noexcept {
            float rp = static_cast<float>(write) - delay;
            while (rp < 0.0f) rp += static_cast<float>(size);
            const int i0 = static_cast<int>(rp);
            const int i1 = (i0 + 1) % size;
            const float f = rp - static_cast<float>(i0);
            return line[static_cast<std::size_t>(i0)] +
                   (line[static_cast<std::size_t>(i1)] - line[static_cast<std::size_t>(i0)]) * f;
        };

        const float wetL = read(lineL_, write_, dL);
        const float wetR = read(lineR_, write_, dR);

        lineL_[static_cast<std::size_t>(write_)] = l;
        lineR_[static_cast<std::size_t>(write_)] = r;
        if (++write_ >= size) write_ = 0;

        const float wetMix = mix_ * wetGain;
        l = l * (1.0f - wetMix) + wetL * wetMix;
        r = r * (1.0f - wetMix) + wetR * wetMix;

        if (sinceReset_ < 0x40000000) ++sinceReset_;
    }

  private:
    std::vector<float> lineL_;
    std::vector<float> lineR_;
    int write_{0};
    double sr{48000.0};
    float baseSamples_{0.0f};
    float depthSamples_{0.0f};
    float mix_{0.0f};
    int fadeSamples_{0};
    int sinceReset_{0};
};

// -------------------------------------------------------------- shapers --

// Overlay Lo-Fi's distortion curves: shape(0) == 0 and |shape| <= 1.
inline float shape(float x, int mode) noexcept {
    switch (mode) {
        case 1: return std::tanh(x * 0.9f + 0.12f * x * x); // tube (asymmetric)
        case 2: {                                            // fold
            float y = x;
            while (y > 1.0f) y = 2.0f - y;
            while (y < -1.0f) y = -2.0f - y;
            return y;
        }
        case 3: return std::clamp(x * 1.4f, -1.0f, 1.0f); // hard clip
        case 4: {                                        // fuzz
            const float y = std::clamp(x * 3.0f, -1.0f, 1.0f);
            return (y + 0.25f * y * y) * 0.8f;
        }
        case 5: // diode
            return x >= 0.0f ? 1.0f - std::exp(-x) : -0.6f * (1.0f - std::exp(x / 0.6f));
        case 6: { // preamp
            const float a = x + 0.08f * x * x;
            return std::tanh(a * 1.1f) * 0.95f + 0.05f * std::tanh(a * 3.0f);
        }
        case 7: { // cassette
            const float y = std::tanh(x * 0.85f);
            return y - 0.18f * y * y * y;
        }
        case 0:
        default: return std::tanh(x); // tape
    }
}

// -------------------------------------------------------------- wrappers --

// Wow and flutter: a slow random walk plus a faster flutter walk modulating a
// short delay line. Depth 0 is a true bypass (no latency).
struct Wobble {
    Rng rng;
    Walker wowL;
    Walker wowR;
    Walker flutterL;
    Walker flutterR;
    ModDelay line;

    void prepare(double sampleRate) {
        rng.seed(0x51ee7u);
        wowL.reset(rng);
        wowR.reset(rng);
        flutterL.reset(rng);
        flutterR.reset(rng);
        line.prepare(sampleRate, 24.0f);
        line.setMix(1.0f);
        line.setStartupFadeMs(15.0f);
    }

    void reset() {
        line.reset();
        wowL = Walker{};
        wowR = Walker{};
        flutterL = Walker{};
        flutterR = Walker{};
        wowL.reset(rng);
        wowR.reset(rng);
        flutterL.reset(rng);
        flutterR.reset(rng);
    }

    void process(float& l, float& r, float depth, float rateHz, double sampleRate) noexcept {
        if (depth <= 0.001f) return;
        const double rate = std::clamp(static_cast<double>(rateHz), 0.1, 10.0);
        const float wowLv = wowL.next(rng, rate, sampleRate);
        const float wowRv = wowR.next(rng, rate * 1.13, sampleRate);
        const float flutterLv = flutterL.next(rng, rate * 5.3, sampleRate);
        const float flutterRv = flutterR.next(rng, rate * 6.1, sampleRate);
        const float balance = 0.35f;
        const float modL = wowLv * (1.0f - balance) + flutterLv * balance;
        const float modR = wowRv * (1.0f - balance) + flutterRv * balance;
        line.setTimeMs(4.0f, 0.25f + depth * 4.5f);
        line.process(l, r, modL, modR);
    }
};

// Vinyl hiss plus record crackle, gated by one amount control.
struct VinylNoise {
    Rng rng;
    Crackle crackle;
    Pink pinkL;
    Pink pinkR;
    OnePole toneL;
    OnePole toneR;

    void prepare(double sampleRate) noexcept {
        rng.seed(0x7a11c0deu);
        crackle.reset(sampleRate, 7000.0);
        toneL.setLowpass(9000.0, sampleRate);
        toneR.setLowpass(9000.0, sampleRate);
    }

    void reset() noexcept {
        crackle.reset();
        pinkL.reset();
        pinkR.reset();
        toneL.reset();
        toneR.reset();
    }

    void process(float& l, float& r, float amount, double sampleRate) noexcept {
        if (amount <= 0.001f) return;
        const float hissL = toneL.lp(pinkL.process(rng.bipolar())) * 0.06f;
        const float hissR = toneR.lp(pinkR.process(rng.bipolar())) * 0.06f;
        const float click = crackle.next(rng, 8.0 * static_cast<double>(amount), sampleRate, 10.0, 7000.0);
        const float gain = amount * amount;
        l += (hissL + click) * gain;
        r += (hissR + click * 0.9f) * gain;
    }
};

// One-pole high cut for the drum bus.
struct LowCut {
    float z[2]{0.0f, 0.0f};
    float coeff{0.0f};

    void setCutoff(float hz, double sampleRate) noexcept {
        const float clamped = std::clamp(hz, 10.0f, 2000.0f);
        coeff = 1.0f - std::exp(-kTwoPi * clamped / static_cast<float>(sampleRate));
    }

    void reset() noexcept { z[0] = z[1] = 0.0f; }

    void process(float& l, float& r) noexcept {
        z[0] += (l - z[0]) * coeff;
        z[1] += (r - z[1]) * coeff;
        l -= z[0];
        r -= z[1];
    }
};

} // namespace drumo::lofi
