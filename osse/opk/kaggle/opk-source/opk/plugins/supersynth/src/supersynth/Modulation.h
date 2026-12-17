#pragma once

// Native modulation engine for SuperSynth: two global LFOs, two envelopes,
// an eight-slot source -> destination matrix and the performance sources
// (mod wheel, aftertouch, pitch bend, velocity). Ported framework-free from
// the original Modulation.h; the DSP is unchanged.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace ssmod {

enum class Source : int {
    Off = 0,
    Lfo1, Lfo2,
    Env1, Env2,
    ModWheel,    // CC1
    Aftertouch,  // channel pressure
    PitchBend,   // -1..1 mapped to 0..1 bipolar source
    Velocity,    // last note-on velocity
    Count
};

enum class Dest : int {
    Off = 0,
    Cutoff, Resonance, EnvAmount,
    Attack, Decay, Sustain, Release,
    Lfo1Rate, Lfo1Depth, Lfo2Rate, Lfo2Depth,
    Env1Amount, Env2Amount,
    WavePosition,
    MasterGain,
    Drive, Keytrack, Glide, Spread,
    Count
};

inline constexpr int kNumSlots = 8;
inline constexpr int kNumLfos = 2;
inline constexpr int kNumEnvs = 2;

struct LfoParams {
    float rateHz = 1.0f;   // 0.01..20
    float depth = 0.0f;    // 0..1
    int shape = 0;        // 0 sine, 1 tri, 2 saw, 3 square, 4 s&h
    bool sync = false;
};

struct EnvParams {
    float attack = 0.01f;
    float decay = 0.2f;
    float sustain = 0.7f;
    float release = 0.3f;
    float amount = 0.0f; // 0..1
};

struct Slot {
    int src = 0;
    int dst = 0;
    float amt = 0.0f; // -1..1
    bool enabled = true;
};

struct ControlDescriptor {
    int id = 0; // Dest id
    const char* name = nullptr;
    const char* group = nullptr;
    float defaultNorm = 0.0f;
};

inline constexpr ControlDescriptor kDefaultDescriptors[] = {
    {(int)Dest::Cutoff, "Cutoff", "Filter", 0.8f},
    {(int)Dest::Resonance, "Resonance", "Filter", 0.09f},
    {(int)Dest::EnvAmount, "Env Amount", "Filter", 0.5f},
    {(int)Dest::Attack, "Attack", "Amp Env", 0.002f},
    {(int)Dest::Decay, "Decay", "Amp Env", 0.05f},
    {(int)Dest::Sustain, "Sustain", "Amp Env", 0.7f},
    {(int)Dest::Release, "Release", "Amp Env", 0.04f},
    {(int)Dest::Lfo1Rate, "LFO1 Rate", "Mod", 0.1f},
    {(int)Dest::Lfo1Depth, "LFO1 Depth", "Mod", 0.0f},
    {(int)Dest::Lfo2Rate, "LFO2 Rate", "Mod", 0.1f},
    {(int)Dest::Lfo2Depth, "LFO2 Depth", "Mod", 0.0f},
    {(int)Dest::Env1Amount, "Env1 Amount", "Mod", 0.0f},
    {(int)Dest::Env2Amount, "Env2 Amount", "Mod", 0.0f},
    {(int)Dest::WavePosition, "Wave/Position", "Osc", 0.5f},
    {(int)Dest::MasterGain, "Master Gain", "Output", 0.8f},
    {(int)Dest::Drive, "Drive", "Tone", 0.0f},
    {(int)Dest::Keytrack, "Keytrack", "Filter", 0.0f},
    {(int)Dest::Glide, "Glide", "Voice", 0.0f},
    {(int)Dest::Spread, "Spread", "Voice", 0.0f},
};

inline float clamp01(float v) { return std::clamp(v, 0.0f, 1.0f); }
inline float clamp11(float v) { return std::clamp(v, -1.0f, 1.0f); }

struct ModEngine {
    std::array<LfoParams, kNumLfos> lfos{};
    std::array<EnvParams, kNumEnvs> envs{};
    std::array<Slot, kNumSlots> slots{};

    std::array<float, kNumLfos> lfoPhase{};
    std::array<float, kNumLfos> lfoValue{}; // -1..1
    std::array<float, kNumEnvs> envValue{}; // 0..1
    std::array<int, kNumEnvs> envStage{};   // 0 idle,1 atk,2 dec,3 sus,4 rel
    std::array<float, kNumEnvs> envLevel{};

    float modWheel = 0.0f;
    float aftertouch = 0.0f;
    float pitchBend = 0.0f; // -1..1
    float velocity = 0.8f;  // 0..1
    int notesHeld = 0;

    double sampleRate = 44100.0;
    std::uint32_t rng = 1u;
    std::array<float, kNumLfos> shHeld{};

    void prepare(double sr) {
        sampleRate = sr > 0 ? sr : 44100.0;
        reset();
    }

    void reset() {
        lfoPhase.fill(0.0f);
        lfoValue.fill(0.0f);
        shHeld.fill(0.0f);
        envValue.fill(0.0f);
        envStage.fill(0);
        envLevel.fill(0.0f);
        notesHeld = 0;
    }

    void noteOn(float vel) {
        velocity = clamp01(vel);
        if (notesHeld <= 0)
            for (int i = 0; i < kNumEnvs; ++i) envStage[(std::size_t)i] = 1;
        ++notesHeld;
    }
    void noteOff() {
        notesHeld = std::max(0, notesHeld - 1);
        if (notesHeld == 0)
            for (int i = 0; i < kNumEnvs; ++i)
                if (envStage[(std::size_t)i] != 0) envStage[(std::size_t)i] = 4;
    }
    void allNotesOff() {
        notesHeld = 0;
        for (int i = 0; i < kNumEnvs; ++i)
            if (envStage[(std::size_t)i] != 0) envStage[(std::size_t)i] = 4;
    }

    float nextRand11() {
        rng = rng * 1664525u + 1013904223u;
        return (static_cast<float>(rng >> 8) / static_cast<float>(0xFFFFFF)) * 2.0f - 1.0f;
    }

    static float lfoWave(int shape, float phase, float& sh, ModEngine& self) {
        (void)self;
        const float p = phase - std::floor(phase);
        switch (shape) {
            case 1: return 1.0f - 4.0f * std::abs(p - 0.5f); // tri -1..1
            case 2: return 2.0f * p - 1.0f;                   // saw
            case 3: return p < 0.5f ? 1.0f : -1.0f;           // square
            case 4: return sh;                               // s&h
            default: return std::sin(p * 6.283185307179586f);
        }
    }

    void advance(int numSamples) {
        const float dt = static_cast<float>(numSamples) / static_cast<float>(sampleRate);
        for (int i = 0; i < kNumLfos; ++i) {
            const auto& p = lfos[(std::size_t)i];
            const float rate = std::clamp(p.rateHz, 0.01f, 20.0f);
            const float old = lfoPhase[(std::size_t)i];
            float ph = old + rate * dt;
            if (p.shape == 4) {
                if (std::floor(old) != std::floor(ph)) shHeld[(std::size_t)i] = nextRand11();
            }
            lfoPhase[(std::size_t)i] = ph - std::floor(ph);
            lfoValue[(std::size_t)i] =
                lfoWave(p.shape, lfoPhase[(std::size_t)i], shHeld[(std::size_t)i], *this) *
                clamp01(p.depth);
        }
        for (int i = 0; i < kNumEnvs; ++i) {
            auto& e = envs[(std::size_t)i];
            float lvl = envLevel[(std::size_t)i];
            int st = envStage[(std::size_t)i];
            const float a = std::max(0.001f, e.attack);
            const float d = std::max(0.001f, e.decay);
            const float s = clamp01(e.sustain);
            const float r = std::max(0.001f, e.release);
            const float step = dt;
            if (st == 1) {
                lvl += step / a;
                if (lvl >= 1.0f) {
                    lvl = 1.0f;
                    st = 2;
                }
            } else if (st == 2) {
                lvl += (s - lvl) * std::min(1.0f, step / d);
                if (std::abs(lvl - s) < 0.0001f) {
                    lvl = s;
                    st = 3;
                }
            } else if (st == 3) {
                lvl = s;
            } else if (st == 4) {
                lvl += (0.0f - lvl) * std::min(1.0f, step / r);
                if (lvl < 0.0001f) {
                    lvl = 0.0f;
                    st = 0;
                }
            } else {
                lvl = 0.0f;
            }
            envLevel[(std::size_t)i] = clamp01(lvl);
            envStage[(std::size_t)i] = st;
            envValue[(std::size_t)i] = envLevel[(std::size_t)i] * clamp01(e.amount);
        }
    }

    float sourceValue(int src) const {
        switch ((Source)src) {
            case Source::Lfo1: return lfoValue[0];
            case Source::Lfo2: return lfoValue[1];
            case Source::Env1: return envValue[0]; // 0..1
            case Source::Env2: return envValue[1];
            case Source::ModWheel: return modWheel;   // 0..1
            case Source::Aftertouch: return aftertouch; // 0..1
            case Source::PitchBend: return pitchBend; // -1..1
            case Source::Velocity: return velocity;   // 0..1
            default: return 0.0f;
        }
    }

    float modSumForDest(int dst) const {
        float sum = 0.0f;
        for (const auto& s : slots) {
            if (!s.enabled || s.src == 0 || s.dst != dst) continue;
            sum += sourceValue(s.src) * clamp11(s.amt);
        }
        return sum;
    }
};

} // namespace ssmod
