#pragma once

// The SmokinMelody mixer: per-track insert chains, channel state and its
// serialisation. This header is self-contained (no Perry/JUCE dependency) so
// the DSP can be tested on its own:
//
//   - five track channels (progression, bass, accents, rhythm, background
//     vocals) plus a master channel, three insert slots each;
//   - every slot holds one of the built-in effects below, with up to eight
//     plain-unit parameters;
//   - the DSP keeps all of its buffers preallocated in prepare(); process()
//     never allocates, locks or logs (OPK real-time contract);
//   - the plugin state chunk and the UI JSON are written by save()/load() and
//     appendJson(); the UI edits slots through the compact action payload
//     parsed by applySlotCommand().

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#include <opk/state.h>

namespace opk::plugins::mixer {

inline constexpr int kTrackCount = 5;
inline constexpr int kSlotsPerTrack = 3;
inline constexpr int kChannels = kTrackCount + 1; // five tracks + master
inline constexpr int kMasterChannel = kTrackCount;
inline constexpr int kMaxFxParams = 8;

// ---------------------------------------------------------------------------
// Effect catalogue
// ---------------------------------------------------------------------------

enum class FxType : int {
    empty = 0,
    eq,
    comp,
    drive,
    chorus,
    delay,
    reverb,
    filter,
    limiter,
    count,
};

inline constexpr int kFxTypeCount = static_cast<int>(FxType::count);

struct FxParamInfo {
    const char* id;
    const char* name;
    float min;
    float max;
    float def;
    const char* unit;
    // Pipe separated labels for a discrete parameter; empty is continuous.
    const char* choices;
};

struct FxInfo {
    FxType type;
    const char* id;
    const char* name;
    const char* tag;
    const FxParamInfo* params;
    int paramCount;
};

// Parameter layouts. The order is the index into the slot's parameter array
// and is shared by the DSP, the state chunk and the UI.
inline constexpr std::array<FxParamInfo, 7> kEqParams{{
    {"low_gain", "Low", -15.0f, 15.0f, 0.0f, "dB", ""},
    {"low_freq", "Low Freq", 40.0f, 400.0f, 120.0f, "Hz", ""},
    {"mid_gain", "Mid", -15.0f, 15.0f, 0.0f, "dB", ""},
    {"mid_freq", "Mid Freq", 200.0f, 6000.0f, 1000.0f, "Hz", ""},
    {"mid_q", "Mid Q", 0.2f, 6.0f, 1.0f, "", ""},
    {"high_gain", "High", -15.0f, 15.0f, 0.0f, "dB", ""},
    {"high_freq", "High Freq", 2000.0f, 16000.0f, 8000.0f, "Hz", ""},
}};

inline constexpr std::array<FxParamInfo, 7> kCompParams{{
    {"threshold", "Threshold", -48.0f, 0.0f, -18.0f, "dB", ""},
    {"ratio", "Ratio", 1.0f, 20.0f, 4.0f, ":1", ""},
    {"attack", "Attack", 0.5f, 100.0f, 10.0f, "ms", ""},
    {"release", "Release", 20.0f, 1000.0f, 120.0f, "ms", ""},
    {"knee", "Knee", 0.0f, 24.0f, 6.0f, "dB", ""},
    {"makeup", "Makeup", 0.0f, 24.0f, 0.0f, "dB", ""},
    {"mix", "Mix", 0.0f, 1.0f, 1.0f, "", ""},
}};

inline constexpr std::array<FxParamInfo, 4> kDriveParams{{
    {"drive", "Drive", 0.0f, 10.0f, 3.0f, "", ""},
    {"tone", "Tone", 0.0f, 1.0f, 0.6f, "", ""},
    {"mix", "Mix", 0.0f, 1.0f, 1.0f, "", ""},
    {"output", "Output", -12.0f, 12.0f, 0.0f, "dB", ""},
}};

inline constexpr std::array<FxParamInfo, 4> kChorusParams{{
    {"rate", "Rate", 0.05f, 5.0f, 0.6f, "Hz", ""},
    {"depth", "Depth", 0.0f, 10.0f, 3.0f, "ms", ""},
    {"mix", "Mix", 0.0f, 1.0f, 0.4f, "", ""},
    {"width", "Width", 0.0f, 1.0f, 0.8f, "", ""},
}};

inline constexpr std::array<FxParamInfo, 5> kDelayParams{{
    {"time", "Time", 20.0f, 1000.0f, 280.0f, "ms", ""},
    {"feedback", "Feedback", 0.0f, 0.9f, 0.3f, "", ""},
    {"tone", "Tone", 0.0f, 1.0f, 0.45f, "", ""},
    {"mix", "Mix", 0.0f, 1.0f, 0.25f, "", ""},
    {"pingpong", "Ping-Pong", 0.0f, 1.0f, 0.0f, "", "Off|On"},
}};

inline constexpr std::array<FxParamInfo, 5> kReverbParams{{
    {"size", "Size", 0.0f, 1.0f, 0.5f, "", ""},
    {"damping", "Damping", 0.0f, 1.0f, 0.5f, "", ""},
    {"width", "Width", 0.0f, 1.0f, 1.0f, "", ""},
    {"predelay", "Pre-delay", 0.0f, 120.0f, 12.0f, "ms", ""},
    {"mix", "Mix", 0.0f, 1.0f, 0.3f, "", ""},
}};

inline constexpr std::array<FxParamInfo, 4> kFilterParams{{
    {"cutoff", "Cutoff", 30.0f, 18000.0f, 4000.0f, "Hz", ""},
    {"resonance", "Resonance", 0.0f, 0.95f, 0.2f, "", ""},
    {"mode", "Mode", 0.0f, 3.0f, 0.0f, "", "LP|HP|BP|Notch"},
    {"mix", "Mix", 0.0f, 1.0f, 1.0f, "", ""},
}};

inline constexpr std::array<FxParamInfo, 3> kLimiterParams{{
    {"ceiling", "Ceiling", -12.0f, 0.0f, -0.6f, "dB", ""},
    {"release", "Release", 5.0f, 500.0f, 80.0f, "ms", ""},
    {"drive", "Drive", 0.0f, 12.0f, 0.0f, "dB", ""},
}};

inline constexpr std::array<FxInfo, kFxTypeCount> kFxCatalog{{
    {FxType::empty, "empty", "Empty", "--", nullptr, 0},
    {FxType::eq, "eq", "Console EQ", "EQ", kEqParams.data(), static_cast<int>(kEqParams.size())},
    {FxType::comp, "comp", "Compressor", "CMP", kCompParams.data(),
     static_cast<int>(kCompParams.size())},
    {FxType::drive, "drive", "Drive", "DRV", kDriveParams.data(),
     static_cast<int>(kDriveParams.size())},
    {FxType::chorus, "chorus", "Chorus", "CHR", kChorusParams.data(),
     static_cast<int>(kChorusParams.size())},
    {FxType::delay, "delay", "Delay", "DLY", kDelayParams.data(),
     static_cast<int>(kDelayParams.size())},
    {FxType::reverb, "reverb", "Reverb", "RVB", kReverbParams.data(),
     static_cast<int>(kReverbParams.size())},
    {FxType::filter, "filter", "Filter", "FLT", kFilterParams.data(),
     static_cast<int>(kFilterParams.size())},
    {FxType::limiter, "limiter", "Limiter", "LIM", kLimiterParams.data(),
     static_cast<int>(kLimiterParams.size())},
}};

inline const FxInfo& fxInfo(FxType type) noexcept {
    const int index = std::clamp(static_cast<int>(type), 0, kFxTypeCount - 1);
    return kFxCatalog[static_cast<std::size_t>(index)];
}

inline FxType fxTypeFromId(std::string_view id) noexcept {
    for (const FxInfo& info : kFxCatalog) {
        if (id == info.id) return info.type;
    }
    return FxType::empty;
}

inline const char* trackId(int channel) noexcept {
    static constexpr std::array<const char*, kChannels> ids{
        "progression", "bass", "accents", "rhythm", "vocals", "master"};
    return channel >= 0 && channel < kChannels ? ids[static_cast<std::size_t>(channel)] : "?";
}

inline const char* trackName(int channel) noexcept {
    static constexpr std::array<const char*, kChannels> names{
        "Progression", "Bass", "Accents", "Rhythm", "Background Vocals", "Master"};
    return channel >= 0 && channel < kChannels ? names[static_cast<std::size_t>(channel)] : "?";
}

inline int channelFromId(std::string_view id) noexcept {
    for (int c = 0; c < kChannels; ++c) {
        if (id == trackId(c)) return c;
    }
    return -1;
}

// ---------------------------------------------------------------------------
// Channel state: three slots of (type, enabled, eight parameters)
// ---------------------------------------------------------------------------

struct FxSlotState {
    std::atomic<int> type{static_cast<int>(FxType::empty)};
    std::atomic<bool> enabled{false};
    std::array<std::atomic<float>, kMaxFxParams> params{};

    FxSlotState() {
        for (auto& value : params) value.store(0.0f, std::memory_order_relaxed);
    }
    FxSlotState(const FxSlotState&) = delete;
    FxSlotState& operator=(const FxSlotState&) = delete;

    FxType currentType() const noexcept {
        return static_cast<FxType>(type.load(std::memory_order_relaxed));
    }

    /// Message thread: select an effect and reset its parameters to defaults.
    void select(FxType next) noexcept {
        type.store(static_cast<int>(next), std::memory_order_relaxed);
        const FxInfo& info = fxInfo(next);
        for (int i = 0; i < kMaxFxParams; ++i) {
            const float value = i < info.paramCount ? info.params[i].def : 0.0f;
            params[static_cast<std::size_t>(i)].store(value, std::memory_order_relaxed);
        }
        enabled.store(next != FxType::empty, std::memory_order_relaxed);
    }

    void clear() noexcept {
        type.store(static_cast<int>(FxType::empty), std::memory_order_relaxed);
        enabled.store(false, std::memory_order_relaxed);
        for (auto& value : params) value.store(0.0f, std::memory_order_relaxed);
    }
};

struct ChannelState {
    std::array<FxSlotState, kSlotsPerTrack> slots{};
};

struct MixerState {
    std::array<ChannelState, kChannels> channels{};

    MixerState() {
        for (ChannelState& channel : channels) {
            for (FxSlotState& slot : channel.slots) slot.clear();
        }
    }
    MixerState(const MixerState&) = delete;
    MixerState& operator=(const MixerState&) = delete;

    ChannelState& channel(int index) noexcept {
        return channels[static_cast<std::size_t>(std::clamp(index, 0, kChannels - 1))];
    }
    const ChannelState& channel(int index) const noexcept {
        return channels[static_cast<std::size_t>(std::clamp(index, 0, kChannels - 1))];
    }

    void reset() noexcept {
        for (ChannelState& channel : channels) {
            for (FxSlotState& slot : channel.slots) slot.clear();
        }
    }

    void save(opk::StateWriter& writer) const noexcept {
        for (const ChannelState& channel : channels) {
            for (const FxSlotState& slot : channel.slots) {
                writer.writeU32(static_cast<std::uint32_t>(slot.type.load(std::memory_order_relaxed)));
                writer.writeU8(slot.enabled.load(std::memory_order_relaxed) ? 1u : 0u);
                for (const auto& value : slot.params) {
                    writer.writeF32(value.load(std::memory_order_relaxed));
                }
            }
        }
    }

    bool load(opk::StateReader& reader) noexcept {
        for (ChannelState& channel : channels) {
            for (FxSlotState& slot : channel.slots) {
                std::uint32_t type = 0;
                std::uint8_t enabled = 0;
                if (!reader.readU32(type) || !reader.readU8(enabled)) return false;
                if (type >= static_cast<std::uint32_t>(kFxTypeCount)) type = 0;
                const FxType fxType = static_cast<FxType>(type);
                const FxInfo& info = fxInfo(fxType);
                slot.type.store(static_cast<int>(type), std::memory_order_relaxed);
                slot.enabled.store(enabled != 0 && fxType != FxType::empty,
                                   std::memory_order_relaxed);
                for (int i = 0; i < kMaxFxParams; ++i) {
                    float param = 0.0f;
                    if (!reader.readF32(param)) return false;
                    // Corrupt or out-of-range chunks must never reach the DSP.
                    if (i < info.paramCount) {
                        if (!std::isfinite(param)) param = info.params[i].def;
                        param = std::clamp(param, info.params[i].min, info.params[i].max);
                    } else {
                        param = 0.0f;
                    }
                    slot.params[static_cast<std::size_t>(i)].store(param,
                                                                   std::memory_order_relaxed);
                }
            }
        }
        return true;
    }
};

// ---------------------------------------------------------------------------
// Small DSP building blocks
// ---------------------------------------------------------------------------

inline float fastTanh(float x) noexcept {
    x = std::clamp(x, -3.0f, 3.0f);
    const float x2 = x * x;
    return x * (27.0f + x2) / (27.0f + 9.0f * x2);
}

inline float dbToGain(float db) noexcept { return std::pow(10.0f, db * 0.05f); }

struct Biquad {
    float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f;
    float z1 = 0.0f, z2 = 0.0f;

    void reset() noexcept { z1 = z2 = 0.0f; }

    float process(float x) noexcept {
        const float y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }

    void normalise(float nb0, float nb1, float nb2, float na0, float na1, float na2) noexcept {
        const float inv = 1.0f / na0;
        b0 = nb0 * inv;
        b1 = nb1 * inv;
        b2 = nb2 * inv;
        a1 = na1 * inv;
        a2 = na2 * inv;
    }

    /// Highest usable frequency for a filter at this sample rate.
    static float safeFreq(double sr, float freq) noexcept {
        const float nyquistGuard = static_cast<float>(sr) * 0.45f;
        return std::clamp(freq, 10.0f, std::min(20000.0f, std::max(20.0f, nyquistGuard)));
    }

    void setPeaking(double sr, float freq, float q, float gainDb) noexcept {
        const float a = std::pow(10.0f, std::clamp(gainDb, -48.0f, 48.0f) / 40.0f);
        const float w0 = 2.0f * 3.14159265358979f * safeFreq(sr, freq) / static_cast<float>(sr);
        const float alpha = std::sin(w0) / (2.0f * std::clamp(q, 0.05f, 20.0f));
        const float c = std::cos(w0);
        normalise(1.0f + alpha * a, -2.0f * c, 1.0f - alpha * a, 1.0f + alpha / a, -2.0f * c,
                  1.0f - alpha / a);
    }

    void setLowShelf(double sr, float freq, float q, float gainDb) noexcept {
        const float a = std::pow(10.0f, std::clamp(gainDb, -48.0f, 48.0f) / 40.0f);
        const float w0 = 2.0f * 3.14159265358979f * safeFreq(sr, freq) / static_cast<float>(sr);
        const float c = std::cos(w0);
        const float s = std::sin(w0);
        const float alpha = s / (2.0f * std::clamp(q, 0.05f, 20.0f));
        const float beta = 2.0f * std::sqrt(a) * alpha;
        normalise(a * ((a + 1.0f) - (a - 1.0f) * c + beta),
                  2.0f * a * ((a - 1.0f) - (a + 1.0f) * c),
                  a * ((a + 1.0f) - (a - 1.0f) * c - beta),
                  (a + 1.0f) + (a - 1.0f) * c + beta,
                  -2.0f * ((a - 1.0f) + (a + 1.0f) * c),
                  (a + 1.0f) + (a - 1.0f) * c - beta);
    }

    void setHighShelf(double sr, float freq, float q, float gainDb) noexcept {
        const float a = std::pow(10.0f, std::clamp(gainDb, -48.0f, 48.0f) / 40.0f);
        const float w0 = 2.0f * 3.14159265358979f * safeFreq(sr, freq) / static_cast<float>(sr);
        const float c = std::cos(w0);
        const float s = std::sin(w0);
        const float alpha = s / (2.0f * std::clamp(q, 0.05f, 20.0f));
        const float beta = 2.0f * std::sqrt(a) * alpha;
        normalise(a * ((a + 1.0f) + (a - 1.0f) * c + beta),
                  -2.0f * a * ((a - 1.0f) + (a + 1.0f) * c),
                  a * ((a + 1.0f) + (a - 1.0f) * c - beta),
                  (a + 1.0f) - (a - 1.0f) * c + beta,
                  2.0f * ((a - 1.0f) - (a + 1.0f) * c),
                  (a + 1.0f) - (a - 1.0f) * c - beta);
    }
};

struct OnePole {
    float z = 0.0f;
    void reset() noexcept { z = 0.0f; }
    float process(float x, float coefficient) noexcept {
        z += coefficient * (x - z);
        return z;
    }
};

/// Topology-preserving state-variable filter (Zavalishin).
struct Svf {
    float g = 0.0f, k = 1.0f;
    float a1 = 0.0f, a2 = 0.0f, a3 = 0.0f;
    float ic1 = 0.0f, ic2 = 0.0f;

    void reset() noexcept { ic1 = ic2 = 0.0f; }

    void set(double sr, float cutoff, float resonance) noexcept {
        // Keep the cutoff below Nyquist (45% of the rate) so tan() stays
        // positive even at low sample rates.
        const float top = std::min(20000.0f, std::max(20.0f, static_cast<float>(sr) * 0.45f));
        g = std::tan(3.14159265358979f * std::clamp(cutoff, 20.0f, top) / static_cast<float>(sr));
        k = 2.0f - 1.9f * std::clamp(resonance, 0.0f, 0.95f);
        a1 = 1.0f / (1.0f + g * (g + k));
        a2 = g * a1;
        a3 = g * a2;
    }

    void process(float v0, float& low, float& band, float& high) noexcept {
        const float v3 = v0 - ic2;
        const float v1 = a1 * ic1 + a2 * v3;
        const float v2 = ic2 + a2 * ic1 + a3 * v3;
        ic1 = 2.0f * v1 - ic1;
        ic2 = 2.0f * v2 - ic2;
        low = v2;
        band = v1;
        high = v0 - k * v1 - v2;
    }
};

struct DelayLine {
    std::vector<float> buffer;
    int write = 0;

    void prepare(double sr, float maxMs) {
        const int size = std::max(8, static_cast<int>(sr * maxMs * 0.001f) + 8);
        buffer.assign(static_cast<std::size_t>(size), 0.0f);
        write = 0;
    }
    void reset() noexcept {
        std::fill(buffer.begin(), buffer.end(), 0.0f);
        write = 0;
    }
    bool ready() const noexcept { return buffer.size() > 8; }

    float read(float delaySamples) const noexcept {
        const int size = static_cast<int>(buffer.size());
        const float d = std::clamp(delaySamples, 1.0f, static_cast<float>(size - 3));
        const int whole = static_cast<int>(d);
        const float frac = d - static_cast<float>(whole);
        int i0 = write - whole;
        while (i0 < 0) i0 += size;
        int i1 = i0 - 1;
        if (i1 < 0) i1 += size;
        return buffer[static_cast<std::size_t>(i0)] * (1.0f - frac) +
               buffer[static_cast<std::size_t>(i1)] * frac;
    }

    void push(float value) noexcept {
        if (buffer.empty()) return;
        buffer[static_cast<std::size_t>(write)] = value;
        if (++write >= static_cast<int>(buffer.size())) write = 0;
    }
};

// ---------------------------------------------------------------------------
// Per-slot DSP: every effect owns its state; the active type is dispatched.
// ---------------------------------------------------------------------------

class FxSlotDsp {
  public:
    void prepare(double sampleRate) {
        sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;
        chorusL_.prepare(sampleRate_, 30.0f);
        chorusR_.prepare(sampleRate_, 30.0f);
        delayL_.prepare(sampleRate_, 1100.0f);
        delayR_.prepare(sampleRate_, 1100.0f);
        // Schroeder/Freeverb-style tank: mutually prime comb and allpass
        // lengths per channel so the tail is diffuse instead of one pitched
        // resonance.
        static constexpr std::array<float, 4> combLms{29.7f, 37.1f, 41.1f, 43.7f};
        static constexpr std::array<float, 4> combRms{31.3f, 36.0f, 40.3f, 47.3f};
        static constexpr std::array<float, 2> allpassLms{5.0f, 1.7f};
        static constexpr std::array<float, 2> allpassRms{5.3f, 1.9f};
        for (std::size_t i = 0; i < combL_.size(); ++i) {
            combL_[i].prepare(sampleRate_, 70.0f, combLms[i]);
            combR_[i].prepare(sampleRate_, 70.0f, combRms[i]);
        }
        for (std::size_t i = 0; i < allpassL_.size(); ++i) {
            allpassL_[i].prepare(sampleRate_, 20.0f, allpassLms[i]);
            allpassR_[i].prepare(sampleRate_, 20.0f, allpassRms[i]);
        }
        preL_.prepare(sampleRate_, 140.0f);
        preR_.prepare(sampleRate_, 140.0f);
        reset();
    }

    void reset() noexcept {
        eqLow_.reset();
        eqMid_.reset();
        eqHigh_.reset();
        eqLowR_.reset();
        eqMidR_.reset();
        eqHighR_.reset();
        compEnv_ = 0.0f;
        driveToneL_.reset();
        driveToneR_.reset();
        chorusL_.reset();
        chorusR_.reset();
        chorusPhase_ = 0.0f;
        delayL_.reset();
        delayR_.reset();
        delayToneL_.reset();
        delayToneR_.reset();
        delaySmooth_ = -1.0f;
        for (auto& comb : combL_) comb.reset();
        for (auto& comb : combR_) comb.reset();
        for (auto& allpass : allpassL_) allpass.reset();
        for (auto& allpass : allpassR_) allpass.reset();
        preL_.reset();
        preR_.reset();
        filterL_.reset();
        filterR_.reset();
        limiterEnv_ = 0.0f;
        lastType_ = FxType::empty;
    }

    void process(FxType type, const float* p, float* left, float* right,
                 int numSamples) noexcept {
        if (type == FxType::empty || numSamples <= 0) return;
        if (type != lastType_) {
            reset();
            lastType_ = type;
        }
        switch (type) {
        case FxType::eq: processEq(p, left, right, numSamples); break;
        case FxType::comp: processComp(p, left, right, numSamples); break;
        case FxType::drive: processDrive(p, left, right, numSamples); break;
        case FxType::chorus: processChorus(p, left, right, numSamples); break;
        case FxType::delay: processDelay(p, left, right, numSamples); break;
        case FxType::reverb: processReverb(p, left, right, numSamples); break;
        case FxType::filter: processFilter(p, left, right, numSamples); break;
        case FxType::limiter: processLimiter(p, left, right, numSamples); break;
        default: break;
        }
    }

  private:
    struct Comb {
        DelayLine line;
        float damp = 0.0f;
        int lengthSamples = 1;
        void prepare(double sr, float maxMs, float delayMs) {
            line.prepare(sr, maxMs);
            lengthSamples = std::max(2, static_cast<int>(sr * delayMs * 0.001f));
        }
        void reset() noexcept {
            line.reset();
            damp = 0.0f;
        }
        float process(float input, float feedback, float damping) noexcept {
            const float out = line.read(static_cast<float>(lengthSamples));
            damp += damping * (out - damp);
            line.push(input + damp * feedback);
            return out;
        }
    };

    struct Allpass {
        DelayLine line;
        int lengthSamples = 1;
        void prepare(double sr, float maxMs, float delayMs) {
            line.prepare(sr, maxMs);
            lengthSamples = std::max(2, static_cast<int>(sr * delayMs * 0.001f));
        }
        void reset() noexcept { line.reset(); }
        float process(float input, float gain) noexcept {
            const float delayed = line.read(static_cast<float>(lengthSamples));
            const float out = -input + delayed;
            line.push(input + delayed * gain);
            return out;
        }
    };

    void processEq(const float* p, float* left, float* right, int n) noexcept {
        if (p[0] != eqLowGain_ || p[1] != eqLowFreq_) {
            eqLow_.setLowShelf(sampleRate_, p[1], 0.7f, p[0]);
            eqLowR_.setLowShelf(sampleRate_, p[1], 0.7f, p[0]);
            eqLowGain_ = p[0];
            eqLowFreq_ = p[1];
        }
        if (p[2] != eqMidGain_ || p[3] != eqMidFreq_ || p[4] != eqMidQ_) {
            eqMid_.setPeaking(sampleRate_, p[3], p[4], p[2]);
            eqMidR_.setPeaking(sampleRate_, p[3], p[4], p[2]);
            eqMidGain_ = p[2];
            eqMidFreq_ = p[3];
            eqMidQ_ = p[4];
        }
        if (p[5] != eqHighGain_ || p[6] != eqHighFreq_) {
            eqHigh_.setHighShelf(sampleRate_, p[6], 0.7f, p[5]);
            eqHighR_.setHighShelf(sampleRate_, p[6], 0.7f, p[5]);
            eqHighGain_ = p[5];
            eqHighFreq_ = p[6];
        }
        // Independent state per channel: the EQ bands are true stereo.
        for (int i = 0; i < n; ++i) {
            left[i] = eqHigh_.process(eqMid_.process(eqLow_.process(left[i])));
            right[i] = eqHighR_.process(eqMidR_.process(eqLowR_.process(right[i])));
        }
    }

    void processComp(const float* p, float* left, float* right, int n) noexcept {
        const float threshold = p[0];
        const float ratio = std::max(1.0f, p[1]);
        const float attack = std::exp(-1.0f / (0.001f * std::max(0.1f, p[2]) *
                                              static_cast<float>(sampleRate_)));
        const float release = std::exp(-1.0f / (0.001f * std::max(1.0f, p[3]) *
                                               static_cast<float>(sampleRate_)));
        const float knee = std::max(0.1f, p[4]);
        const float makeup = dbToGain(p[5]);
        const float mix = std::clamp(p[6], 0.0f, 1.0f);
        for (int i = 0; i < n; ++i) {
            const float peak = std::max(std::fabs(left[i]), std::fabs(right[i]));
            const float coefficient = peak > compEnv_ ? attack : release;
            compEnv_ += coefficient * (peak - compEnv_);
            const float db = 20.0f * std::log10(std::max(compEnv_, 1.0e-6f));
            const float over = db - threshold;
            float gainDb = 0.0f;
            if (over > knee * 0.5f) {
                gainDb = -over * (1.0f - 1.0f / ratio);
            } else if (over > -knee * 0.5f) {
                const float x = over + knee * 0.5f;
                gainDb = -(x * x) / (2.0f * knee) * (1.0f - 1.0f / ratio);
            }
            const float gain = std::pow(10.0f, gainDb * 0.05f) * makeup;
            left[i] = left[i] * (1.0f - mix) + left[i] * gain * mix;
            right[i] = right[i] * (1.0f - mix) + right[i] * gain * mix;
        }
    }

    void processDrive(const float* p, float* left, float* right, int n) noexcept {
        const float drive = 1.0f + std::max(0.0f, p[0]) * 0.8f;
        const float tone = std::clamp(p[1], 0.0f, 1.0f);
        const float coefficient = 0.02f + tone * 0.6f;
        const float mix = std::clamp(p[2], 0.0f, 1.0f);
        const float output = dbToGain(p[3]);
        for (int i = 0; i < n; ++i) {
            const float wetL = fastTanh(left[i] * drive);
            const float wetR = fastTanh(right[i] * drive);
            const float shapedL = driveToneL_.process(wetL, coefficient);
            const float shapedR = driveToneR_.process(wetR, coefficient);
            left[i] = (left[i] * (1.0f - mix) + shapedL * mix) * output;
            right[i] = (right[i] * (1.0f - mix) + shapedR * mix) * output;
        }
    }

    void processChorus(const float* p, float* left, float* right, int n) noexcept {
        const float rate = std::clamp(p[0], 0.01f, 10.0f);
        const float depth = std::clamp(p[1], 0.0f, 20.0f) * 0.001f *
                            static_cast<float>(sampleRate_);
        const float mix = std::clamp(p[2], 0.0f, 1.0f);
        const float width = std::clamp(p[3], 0.0f, 1.0f);
        const float base = 0.008f * static_cast<float>(sampleRate_);
        const float phaseDelta = rate / static_cast<float>(sampleRate_);
        for (int i = 0; i < n; ++i) {
            const float lfo = std::sin(6.2831853f * chorusPhase_);
            const float lfoR = std::sin(6.2831853f * (chorusPhase_ + 0.25f * width));
            const float wetL = chorusL_.read(base + depth * (1.0f + lfo));
            const float wetR = chorusR_.read(base + depth * (1.0f + lfoR));
            chorusL_.push(left[i]);
            chorusR_.push(right[i]);
            left[i] = left[i] * (1.0f - mix) + wetL * mix;
            right[i] = right[i] * (1.0f - mix) + wetR * mix;
            chorusPhase_ += phaseDelta;
            if (chorusPhase_ >= 1.0f) chorusPhase_ -= 1.0f;
        }
    }

    void processDelay(const float* p, float* left, float* right, int n) noexcept {
        const float target = std::clamp(p[0], 5.0f, 1050.0f) * 0.001f *
                             static_cast<float>(sampleRate_);
        if (delaySmooth_ < 0.0f) delaySmooth_ = target;
        const float feedback = std::clamp(p[1], 0.0f, 0.95f);
        const float tone = std::clamp(p[2], 0.0f, 1.0f);
        const float coefficient = 0.02f + tone * 0.5f;
        const float mix = std::clamp(p[3], 0.0f, 1.0f);
        const bool pingpong = p[4] >= 0.5f;
        for (int i = 0; i < n; ++i) {
            delaySmooth_ += (target - delaySmooth_) * 0.0005f;
            const float wetL = delayL_.read(delaySmooth_);
            const float wetR = delayR_.read(delaySmooth_);
            const float fbL = delayToneL_.process(wetL, coefficient);
            const float fbR = delayToneR_.process(wetR, coefficient);
            delayL_.push(left[i] + (pingpong ? fbR : fbL) * feedback);
            delayR_.push(right[i] + (pingpong ? fbL : fbR) * feedback);
            left[i] = left[i] * (1.0f - mix) + wetL * mix;
            right[i] = right[i] * (1.0f - mix) + wetR * mix;
        }
    }

    void processReverb(const float* p, float* left, float* right, int n) noexcept {
        const float size = std::clamp(p[0], 0.0f, 1.0f);
        const float damping = 0.15f + std::clamp(p[1], 0.0f, 1.0f) * 0.75f;
        const float width = std::clamp(p[2], 0.0f, 1.0f);
        const float predelay = std::clamp(p[3], 0.0f, 130.0f) * 0.001f *
                               static_cast<float>(sampleRate_);
        const float mix = std::clamp(p[4], 0.0f, 1.0f);
        const float feedback = 0.72f + size * 0.24f;
        for (int i = 0; i < n; ++i) {
            const float input = (left[i] + right[i]) * 0.5f;
            preL_.push(input);
            preR_.push(input);
            const float pre = (preL_.read(std::max(1.0f, predelay)) +
                               preR_.read(std::max(1.0f, predelay))) * 0.5f;
            float wetL = 0.0f;
            float wetR = 0.0f;
            for (int c = 0; c < 4; ++c) {
                wetL += combL_[static_cast<std::size_t>(c)].process(pre, feedback, damping);
                wetR += combR_[static_cast<std::size_t>(c)].process(pre, feedback, damping);
            }
            for (int a = 0; a < 2; ++a) {
                wetL = allpassL_[static_cast<std::size_t>(a)].process(wetL, 0.5f);
                wetR = allpassR_[static_cast<std::size_t>(a)].process(wetR, 0.5f);
            }
            wetL *= 0.22f;
            wetR *= 0.22f;
            const float mid = (wetL + wetR) * 0.5f;
            wetL = mid + (wetL - mid) * width;
            wetR = mid + (wetR - mid) * width;
            left[i] = left[i] * (1.0f - mix) + wetL * mix;
            right[i] = right[i] * (1.0f - mix) + wetR * mix;
        }
    }

    void processFilter(const float* p, float* left, float* right, int n) noexcept {
        if (p[0] != filterCutoff_ || p[1] != filterRes_) {
            filterL_.set(sampleRate_, p[0], p[1]);
            filterR_.set(sampleRate_, p[0], p[1]);
            filterCutoff_ = p[0];
            filterRes_ = p[1];
        }
        const int mode = std::clamp(static_cast<int>(std::lround(p[2])), 0, 3);
        const float mix = std::clamp(p[3], 0.0f, 1.0f);
        for (int i = 0; i < n; ++i) {
            float lowL = 0.0f, bandL = 0.0f, highL = 0.0f;
            float lowR = 0.0f, bandR = 0.0f, highR = 0.0f;
            filterL_.process(left[i], lowL, bandL, highL);
            filterR_.process(right[i], lowR, bandR, highR);
            const auto pick = [mode](float low, float band, float high) {
                switch (mode) {
                case 1: return high;
                case 2: return band;
                case 3: return low + high;
                default: return low;
                }
            };
            left[i] = left[i] * (1.0f - mix) + pick(lowL, bandL, highL) * mix;
            right[i] = right[i] * (1.0f - mix) + pick(lowR, bandR, highR) * mix;
        }
    }

    void processLimiter(const float* p, float* left, float* right, int n) noexcept {
        const float ceiling = dbToGain(std::min(0.0f, p[0]));
        const float release = std::exp(-1.0f / (0.001f * std::max(1.0f, p[1]) *
                                               static_cast<float>(sampleRate_)));
        const float drive = dbToGain(p[2]);
        for (int i = 0; i < n; ++i) {
            const float peak = std::max(std::fabs(left[i]), std::fabs(right[i])) * drive;
            if (peak > limiterEnv_) {
                limiterEnv_ = peak;
            } else {
                limiterEnv_ += release * (peak - limiterEnv_);
            }
            const float gain = limiterEnv_ > ceiling ? ceiling / limiterEnv_ : 1.0f;
            left[i] = fastTanh(left[i] * drive) * gain;
            right[i] = fastTanh(right[i] * drive) * gain;
        }
    }

    double sampleRate_ = 48000.0;
    FxType lastType_ = FxType::empty;

    Biquad eqLow_;
    Biquad eqMid_;
    Biquad eqHigh_;
    Biquad eqLowR_;
    Biquad eqMidR_;
    Biquad eqHighR_;
    float eqLowGain_ = 1.0e9f, eqLowFreq_ = 1.0e9f;
    float eqMidGain_ = 1.0e9f, eqMidFreq_ = 1.0e9f, eqMidQ_ = 1.0e9f;
    float eqHighGain_ = 1.0e9f, eqHighFreq_ = 1.0e9f;

    float compEnv_ = 0.0f;

    OnePole driveToneL_;
    OnePole driveToneR_;

    DelayLine chorusL_;
    DelayLine chorusR_;
    float chorusPhase_ = 0.0f;

    DelayLine delayL_;
    DelayLine delayR_;
    OnePole delayToneL_;
    OnePole delayToneR_;
    float delaySmooth_ = -1.0f;

    std::array<Comb, 4> combL_{};
    std::array<Comb, 4> combR_{};
    std::array<Allpass, 2> allpassL_{};
    std::array<Allpass, 2> allpassR_{};
    DelayLine preL_;
    DelayLine preR_;

    Svf filterL_;
    Svf filterR_;
    float filterCutoff_ = -1.0f, filterRes_ = -1.0f;

    float limiterEnv_ = 0.0f;
};

// ---------------------------------------------------------------------------
// A three-slot insert chain for one channel.
// ---------------------------------------------------------------------------

class FxChain {
  public:
    void prepare(double sampleRate) {
        for (FxSlotDsp& slot : slots_) slot.prepare(sampleRate);
    }

    void reset() noexcept {
        for (FxSlotDsp& slot : slots_) slot.reset();
    }

    void process(std::array<FxSlotState, kSlotsPerTrack>& states, float* left, float* right,
                 int numSamples) noexcept {
        for (int s = 0; s < kSlotsPerTrack; ++s) {
            FxSlotState& state = states[static_cast<std::size_t>(s)];
            const FxType type = state.currentType();
            if (type == FxType::empty || !state.enabled.load(std::memory_order_relaxed)) continue;
            // Sanitise every block: the message thread can be rewriting the
            // slot concurrently, so a torn read must still be finite and in
            // the active effect's range.
            const FxInfo& info = fxInfo(type);
            std::array<float, kMaxFxParams> params{};
            for (int i = 0; i < kMaxFxParams; ++i) {
                float value = 0.0f;
                if (i < info.paramCount) {
                    value = state.params[static_cast<std::size_t>(i)].load(
                        std::memory_order_relaxed);
                    if (!std::isfinite(value)) value = info.params[i].def;
                    value = std::clamp(value, info.params[i].min, info.params[i].max);
                }
                params[static_cast<std::size_t>(i)] = value;
            }
            slots_[static_cast<std::size_t>(s)].process(type, params.data(), left, right,
                                                        numSamples);
        }
    }

  private:
    std::array<FxSlotDsp, kSlotsPerTrack> slots_{};
};

// ---------------------------------------------------------------------------
// UI action payload: "channel|slot|type|enabled|p0,p1,...,p7"
// A clear is "channel|slot|empty". Returns false when the payload is malformed.
// ---------------------------------------------------------------------------

struct SlotCommand {
    int channel = 0;
    int slot = 0;
    FxType type = FxType::empty;
    bool enabled = false;
    std::array<float, kMaxFxParams> params{};
};

inline std::vector<std::string_view> splitView(std::string_view text, char separator) {
    std::vector<std::string_view> parts;
    std::size_t start = 0;
    for (;;) {
        const std::size_t at = text.find(separator, start);
        if (at == std::string_view::npos) {
            parts.push_back(text.substr(start));
            return parts;
        }
        parts.push_back(text.substr(start, at - start));
        start = at + 1;
    }
}

inline bool parseFloat(std::string_view text, float& out) noexcept {
    char buffer[32];
    if (text.empty() || text.size() >= sizeof(buffer)) return false;
    std::memcpy(buffer, text.data(), text.size());
    buffer[text.size()] = '\0';
    char* end = nullptr;
    const float value = std::strtof(buffer, &end);
    if (end == buffer || *end != '\0' || !std::isfinite(value)) return false;
    out = value;
    return true;
}

inline bool parseSlotCommand(std::string_view payload, SlotCommand& out) {
    const auto parts = splitView(payload, '|');
    if (parts.size() < 3) return false;
    out.channel = channelFromId(parts[0]);
    if (out.channel < 0) return false;
    const float slotValue = std::strtof(std::string(parts[1]).c_str(), nullptr);
    out.slot = static_cast<int>(std::lround(slotValue));
    if (out.slot < 0 || out.slot >= kSlotsPerTrack) return false;
    out.type = fxTypeFromId(parts[2]);
    out.enabled = out.type != FxType::empty;
    out.params.fill(0.0f);
    if (parts.size() >= 4) out.enabled = parts[3] == "1";
    if (parts.size() >= 5 && out.type != FxType::empty) {
        const auto values = splitView(parts[4], ',');
        const FxInfo& info = fxInfo(out.type);
        for (int i = 0; i < info.paramCount && i < static_cast<int>(values.size()); ++i) {
            float value = info.params[i].def;
            if (parseFloat(values[static_cast<std::size_t>(i)], value)) {
                value = std::clamp(value, info.params[i].min, info.params[i].max);
            }
            out.params[static_cast<std::size_t>(i)] = value;
        }
        // Missing trailing values keep the descriptor default.
        for (int i = static_cast<int>(values.size()); i < info.paramCount; ++i) {
            out.params[static_cast<std::size_t>(i)] = info.params[i].def;
        }
    } else if (out.type != FxType::empty) {
        const FxInfo& info = fxInfo(out.type);
        for (int i = 0; i < info.paramCount; ++i) {
            out.params[static_cast<std::size_t>(i)] = info.params[i].def;
        }
    }
    return true;
}

inline bool applySlotCommand(MixerState& state, std::string_view payload) {
    SlotCommand command;
    if (!parseSlotCommand(payload, command)) return false;
    FxSlotState& slot =
        state.channel(command.channel).slots[static_cast<std::size_t>(command.slot)];
    if (command.type == FxType::empty) {
        slot.clear();
        return true;
    }
    slot.type.store(static_cast<int>(command.type), std::memory_order_relaxed);
    slot.enabled.store(command.enabled, std::memory_order_relaxed);
    for (int i = 0; i < kMaxFxParams; ++i) {
        slot.params[static_cast<std::size_t>(i)].store(command.params[static_cast<std::size_t>(i)],
                                                       std::memory_order_relaxed);
    }
    return true;
}

// ---------------------------------------------------------------------------
// JSON (the UI state payload)
// ---------------------------------------------------------------------------

inline void appendJsonString(std::string& out, std::string_view text) {
    out += '"';
    for (const char c : text) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (static_cast<unsigned char>(c) < 0x20) {
                char buffer[8];
                std::snprintf(buffer, sizeof(buffer), "\\u%04x",
                              static_cast<unsigned>(static_cast<unsigned char>(c)));
                out += buffer;
            } else {
                out += c;
            }
        }
    }
    out += '"';
}

inline void appendJsonNumber(std::string& out, float value) {
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%.6g", static_cast<double>(value));
    out += buffer;
}

inline void appendCatalog(std::string& out) {
    out += ",\"catalog\":[";
    bool firstFx = true;
    for (const FxInfo& info : kFxCatalog) {
        if (info.type == FxType::empty) continue;
        if (!firstFx) out += ',';
        firstFx = false;
        out += "{\"id\":";
        appendJsonString(out, info.id);
        out += ",\"name\":";
        appendJsonString(out, info.name);
        out += ",\"tag\":";
        appendJsonString(out, info.tag);
        out += ",\"params\":[";
        for (int i = 0; i < info.paramCount; ++i) {
            if (i > 0) out += ',';
            const FxParamInfo& param = info.params[i];
            out += "{\"id\":";
            appendJsonString(out, param.id);
            out += ",\"name\":";
            appendJsonString(out, param.name);
            out += ",\"min\":";
            appendJsonNumber(out, param.min);
            out += ",\"max\":";
            appendJsonNumber(out, param.max);
            out += ",\"default\":";
            appendJsonNumber(out, param.def);
            out += ",\"unit\":";
            appendJsonString(out, param.unit);
            out += ",\"choices\":";
            appendJsonString(out, param.choices);
            out += '}';
        }
        out += "]}";
    }
    out += ']';
}

/// Writes the "mixer" object: channel strips, their slots and the catalogue.
inline void appendMixerJson(std::string& out, const MixerState& state) {
    out += "\"mixer\":{\"slotsPerTrack\":";
    out += std::to_string(kSlotsPerTrack);
    out += ",\"channels\":[";
    for (int c = 0; c < kChannels; ++c) {
        if (c > 0) out += ',';
        out += "{\"id\":";
        appendJsonString(out, trackId(c));
        out += ",\"name\":";
        appendJsonString(out, trackName(c));
        out += ",\"master\":";
        out += c == kMasterChannel ? "true" : "false";
        out += ",\"slots\":[";
        const ChannelState& channel = state.channel(c);
        for (int s = 0; s < kSlotsPerTrack; ++s) {
            if (s > 0) out += ',';
            const FxSlotState& slot = channel.slots[static_cast<std::size_t>(s)];
            const FxType type = slot.currentType();
            const FxInfo& info = fxInfo(type);
            out += "{\"type\":";
            appendJsonString(out, info.id);
            out += ",\"enabled\":";
            out += slot.enabled.load(std::memory_order_relaxed) ? "true" : "false";
            out += ",\"params\":{";
            for (int i = 0; i < info.paramCount; ++i) {
                if (i > 0) out += ',';
                appendJsonString(out, info.params[i].id);
                out += ':';
                appendJsonNumber(
                    out, slot.params[static_cast<std::size_t>(i)].load(std::memory_order_relaxed));
            }
            out += "}}";
        }
        out += "]}";
    }
    out += ']';
    appendCatalog(out);
    out += '}';
}

} // namespace opk::plugins::mixer
