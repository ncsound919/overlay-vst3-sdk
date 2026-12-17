#pragma once

// Humanized formant vocal engine for the background-vocal part.
//
// The Perry engine is a subtractive synth; played on its own it makes the
// vocals sound like a synth patch. This engine sings instead: each note is a
// small choir of "singers" (slightly detuned glottal sources with independent
// vibrato, pitch drift, onset stagger, breath and stereo pan) driving a
// parallel four-resonator formant bank. The vowel morphs from an open attack
// vowel into the target vowel, the pitch scoops up into each note and the
// formants are shifted by a vocal-tract scale. Everything is deterministic
// (seeded by note + serial), allocation-free and additive into the host
// buffer.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace opk::vox {

inline constexpr float kVoxPi = 3.14159265358979323846f;

/// Control surface pushed by the plugin every block.
struct VoxControls {
    bool on = true;
    int vowel = 0;              // 0 auto, 1 Ah, 2 Oh, 3 Ooh, 4 Eh, 5 Ee
    float formantSemis = 0.0f;  // -12..12 vocal-tract shift
    int choir = 3;              // 1..4 singers per note
    float breath = 0.22f;       // 0..1 aspiration
    float vibrato = 0.30f;      // 0..1 depth
    float humanize = 0.55f;     // 0..1 detune/drift/stagger/pan
    float level = 0.75f;        // 0..1
};

namespace detail {

struct VowelFormant {
    float freq[4];
    float gain[4];
    float bw[4];
};

// Neutral adult vowel formants (Hz) and relative weights.
inline constexpr VowelFormant kVowelTable[5] = {
    {{750.0f, 1200.0f, 2850.0f, 3900.0f}, {1.00f, 0.55f, 0.28f, 0.14f}, {90.0f, 110.0f, 140.0f, 180.0f}}, // ah
    {{520.0f, 900.0f, 2500.0f, 3400.0f}, {1.00f, 0.45f, 0.20f, 0.10f}, {80.0f, 100.0f, 130.0f, 170.0f}},   // oh
    {{320.0f, 800.0f, 2300.0f, 3200.0f}, {1.00f, 0.35f, 0.15f, 0.08f}, {60.0f, 90.0f, 120.0f, 150.0f}},    // ooh
    {{560.0f, 1750.0f, 2500.0f, 3500.0f}, {1.00f, 0.55f, 0.25f, 0.12f}, {80.0f, 110.0f, 140.0f, 170.0f}},  // eh
    {{300.0f, 2150.0f, 2950.0f, 3700.0f}, {1.00f, 0.50f, 0.22f, 0.10f}, {60.0f, 110.0f, 140.0f, 170.0f}},  // ee
};

inline constexpr int kVowelCount = 5;

inline float midiToHz(float midi) noexcept {
    return 440.0f * std::exp2((midi - 69.0f) / 12.0f);
}

inline float rand01(std::uint32_t& state) noexcept {
    state ^= state << 13U;
    state ^= state >> 17U;
    state ^= state << 5U;
    return static_cast<float>(state & 0xFFFFFFu) * (1.0f / 16777216.0f);
}

inline float randSigned(std::uint32_t& state) noexcept {
    return rand01(state) * 2.0f - 1.0f;
}

/// PolyBLEP correction for a band-limited sawtooth edge.
inline float polyBlep(float t, float dt) noexcept {
    if (t < dt) {
        t /= dt;
        return t + t - t * t - 1.0f;
    }
    if (t > 1.0f - dt) {
        t = (t - 1.0f) / dt;
        return t * t + t + t + 1.0f;
    }
    return 0.0f;
}

} // namespace detail

class VoxEngine {
  public:
    static constexpr int kMaxVoices = 16;
    static constexpr int kMaxChoir = 4;
    static constexpr int kControlInterval = 8; // samples between control updates

    void prepare(double sampleRate) noexcept {
        sampleRate_ = sampleRate > 8000.0 ? sampleRate : 48000.0;
        reset();
    }

    void reset() noexcept {
        voices_.fill(Voice{});
        serial_ = 0;
    }

    void setControls(const VoxControls& controls) noexcept { controls_ = controls; }

    /// Starts a vocal note (mono pitch, velocity 0..1).
    void noteOn(int note, float velocity) noexcept {
        Voice* voice = &voices_[0];
        bool foundIdle = false;
        int oldest = 0;
        for (int i = 0; i < kMaxVoices; ++i) {
            if (!voices_[static_cast<std::size_t>(i)].active) {
                voice = &voices_[static_cast<std::size_t>(i)];
                foundIdle = true;
                break;
            }
            if (voices_[static_cast<std::size_t>(i)].age >
                voices_[static_cast<std::size_t>(oldest)].age) {
                oldest = i;
            }
        }
        if (!foundIdle) voice = &voices_[static_cast<std::size_t>(oldest)];

        *voice = Voice{};
        Voice& v = *voice;
        v.active = true;
        v.note = note;
        v.startedSerial = ++serial_;
        v.velocity = std::clamp(velocity, 0.0f, 1.0f);
        v.gate = true;
        v.targetMidi = static_cast<float>(note);
        v.glideMidi = static_cast<float>(note);
        v.humanize = std::clamp(controls_.humanize, 0.0f, 1.0f);
        v.breath = std::clamp(controls_.breath, 0.0f, 1.0f);
        v.level = std::clamp(controls_.level, 0.0f, 1.0f);
        v.choir = std::clamp(controls_.choir, 1, kMaxChoir);
        v.vibratoCents = std::clamp(controls_.vibrato, 0.0f, 1.0f) * 46.0f;
        v.driftCents = (0.8f + v.humanize * 7.0f);
        v.scoopCents = -(0.04f + v.humanize * 0.30f);

        v.rng = static_cast<std::uint32_t>(note) * 2654435761u ^
                static_cast<std::uint32_t>(serial_) * 0x9E3779B9u ^ 0x51A3C7E9u;
        if (v.rng == 0) v.rng = 0x1234567u;

        // Target vowel: explicit pick or a seeded warm choice. The attack
        // vowel is always more open than the target, so every note has a
        // vowel glide (the "syllable" of a sung vowel).
        int target = 0;
        if (controls_.vowel >= 1 && controls_.vowel <= detail::kVowelCount) {
            target = controls_.vowel - 1;
        } else {
            const float roll = detail::rand01(v.rng);
            const bool high = note >= 67;
            if (high) {
                target = roll < 0.40f ? 0 : (roll < 0.70f ? 3 : 1);
            } else {
                target = roll < 0.35f ? 0 : (roll < 0.65f ? 1 : (roll < 0.88f ? 2 : 3));
            }
        }
        v.vowelTo = static_cast<float>(target);
        int open = 0;
        switch (target) {
        case 0: open = 1; break; // ah -> attack from oh
        case 1: open = 0; break; // oh -> attack from ah
        case 2: open = 1; break; // ooh -> attack from oh
        case 3: open = 0; break; // eh -> attack from ah
        default: open = 3; break; // ee -> attack from eh
        }
        v.vowelFrom = static_cast<float>(open);
        v.vowelPos = v.vowelFrom;

        const float tract = std::clamp(controls_.formantSemis, -12.0f, 12.0f);
        v.formantScale = std::exp2(tract / 12.0f) *
                         (1.0f + detail::randSigned(v.rng) * 0.05f * v.humanize);

        v.ampAttack = 0.018f + (1.0f - v.velocity) * 0.025f + v.humanize * 0.016f;
        v.ampRelease = 0.11f + v.humanize * 0.10f + detail::rand01(v.rng) * 0.04f;
        const float sr = static_cast<float>(sampleRate_);
        v.attackInc = 1.0f / (std::max(0.004f, v.ampAttack) * sr);
        v.releaseMul = std::exp(-1.0f / (std::max(0.02f, v.ampRelease) * sr));

        // Voice-level stereo position spread by humanize.
        const float pan = detail::randSigned(v.rng) * v.humanize * 0.45f;
        v.pan = pan;
        const float angle = (pan + 1.0f) * 0.25f * kVoxPi;
        v.panL = std::cos(angle);
        v.panR = std::sin(angle);

        const float norm = 1.0f / std::sqrt(static_cast<float>(v.choir));
        for (int i = 0; i < v.choir; ++i) {
            Singer& s = v.singers[static_cast<std::size_t>(i)];
            s.phase = detail::rand01(v.rng);
            s.tilt = 0.0f;
            s.detuneCents = (static_cast<float>(i) - static_cast<float>(v.choir - 1) * 0.5f) *
                                (3.5f + v.humanize * 8.0f) +
                            detail::randSigned(v.rng) * 1.5f * v.humanize;
            s.vibRate = 4.7f + detail::rand01(v.rng) * 1.4f;
            s.vibDepth = 0.75f + detail::rand01(v.rng) * 0.5f;
            s.vibPhase = detail::rand01(v.rng);
            s.driftRate1 = 0.11f + detail::rand01(v.rng) * 0.20f;
            s.driftRate2 = 0.27f + detail::rand01(v.rng) * 0.35f;
            s.driftPhase1 = detail::rand01(v.rng);
            s.driftPhase2 = detail::rand01(v.rng);
            s.delaySamples = i == 0
                                 ? 0.0f
                                 : static_cast<float>(i) *
                                       (0.003f + 0.011f * v.humanize) * sr *
                                       (0.7f + detail::rand01(v.rng) * 0.6f);
            s.gain = (0.75f + detail::rand01(v.rng) * 0.35f) * norm;
            s.dt = detail::midiToHz(v.targetMidi) / sr;
            s.env = 0.0f;
            s.dead = false;
        }
        v.ctrl = 0;
        updateControlRate(v, sr);
    }

    void noteOff(int note) noexcept {
        for (Voice& v : voices_) {
            if (v.active && v.note == note) v.gate = false;
        }
    }

    /// Adds the vocal mix into the host buffer (does not clear it).
    void renderAdditive(float* const* channels, int numChannels, int numSamples) noexcept {
        if (numChannels <= 0 || numSamples <= 0 || channels == nullptr ||
            channels[0] == nullptr) {
            return;
        }
        const float sr = static_cast<float>(sampleRate_);
        const int outChannels = std::min(numChannels, 2);
        const float invSr = 1.0f / sr;

        for (int n = 0; n < numSamples; ++n) {
            float mixL = 0.0f;
            float mixR = 0.0f;
            for (Voice& v : voices_) {
                if (!v.active) continue;
                if (v.ctrl <= 0) {
                    updateControlRate(v, sr);
                    v.ctrl = kControlInterval - 1;
                } else {
                    --v.ctrl;
                }
                v.age += invSr;

                float source = 0.0f;
                float peakEnv = 0.0f;
                bool singing = false;
                for (int i = 0; i < v.choir; ++i) {
                    Singer& s = v.singers[static_cast<std::size_t>(i)];
                    if (s.dead) continue;
                    if (s.delaySamples > 0.0f) {
                        s.delaySamples -= 1.0f;
                        continue;
                    }
                    if (v.gate) {
                        s.env += v.attackInc;
                        if (s.env > 1.0f) s.env = 1.0f;
                    } else {
                        s.env *= v.releaseMul;
                        if (s.env < 0.0005f) {
                            s.env = 0.0f;
                            s.dead = true;
                            continue;
                        }
                    }
                    singing = true;
                    if (s.env > peakEnv) peakEnv = s.env;

                    float ph = s.phase + s.dt;
                    if (ph >= 1.0f) ph -= 1.0f;
                    s.phase = ph;
                    const float saw = 2.0f * ph - 1.0f - detail::polyBlep(ph, s.dt);
                    // Gentle one-pole tilt rounds the buzz into a warmer glottal wave.
                    s.tilt += 0.42f * (saw - s.tilt);
                    const float glottal = 0.55f * saw + 0.45f * s.tilt;
                    source += glottal * s.env * s.gain;
                }
                if (!singing) {
                    if (!v.gate) v.active = false;
                    continue;
                }

                // Aspiration: white noise through the same formant bank.
                if (v.breath > 0.0f) {
                    const float noise = detail::randSigned(v.rng);
                    source += noise * v.breath * peakEnv * 0.26f;
                }

                // Parallel formant bank (Klatt-style two-pole resonators).
                float out = source * 0.06f;
                for (int k = 0; k < 4; ++k) {
                    const std::size_t index = static_cast<std::size_t>(k);
                    const float y = source * v.fgain[index] + v.fa1[index] * v.fy1[index] +
                                    v.fa2[index] * v.fy2[index];
                    v.fy2[index] = v.fy1[index];
                    v.fy1[index] = y;
                    out += y;
                }
                out *= v.outputGain;

                mixL += out * v.panL;
                mixR += out * v.panR;
            }

            if (outChannels == 1) {
                const float mono = std::tanh((mixL + mixR) * 0.7071f);
                if (channels[0] != nullptr) channels[0][n] += mono;
            } else {
                if (channels[0] != nullptr) channels[0][n] += std::tanh(mixL);
                if (channels[1] != nullptr) channels[1][n] += std::tanh(mixR);
            }
        }
    }

  private:
    struct Singer {
        float phase = 0.0f;
        float tilt = 0.0f;
        float env = 0.0f;
        float gain = 0.0f;
        float detuneCents = 0.0f;
        float vibPhase = 0.0f;
        float vibRate = 5.5f;
        float vibDepth = 1.0f;
        float driftPhase1 = 0.0f;
        float driftPhase2 = 0.0f;
        float driftRate1 = 0.2f;
        float driftRate2 = 0.4f;
        float delaySamples = 0.0f;
        float pitchModCents = 0.0f;
        float dt = 0.005f;
        bool dead = false;
    };

    struct Voice {
        bool active = false;
        bool gate = false;
        int note = -1;
        int startedSerial = 0;
        float velocity = 0.0f;
        float age = 0.0f;
        float targetMidi = 60.0f;
        float glideMidi = 60.0f;
        float vowelFrom = 0.0f;
        float vowelTo = 0.0f;
        float vowelPos = 0.0f;
        float formantScale = 1.0f;
        float formantWobblePhase = 0.0f;
        float scoopCents = 0.0f;
        float scoopNow = 0.0f;
        float humanize = 0.0f;
        float breath = 0.0f;
        float level = 0.0f;
        float vibratoCents = 0.0f;
        float driftCents = 0.0f;
        float ampAttack = 0.03f;
        float ampRelease = 0.15f;
        float attackInc = 0.001f;
        float releaseMul = 0.999f;
        float pan = 0.0f;
        float panL = 0.7071f;
        float panR = 0.7071f;
        float outputGain = 0.0f;
        int choir = 1;
        int ctrl = 0;
        std::uint32_t rng = 1;
        std::array<Singer, kMaxChoir> singers{};
        std::array<float, 4> fy1{};
        std::array<float, 4> fy2{};
        std::array<float, 4> fa1{};
        std::array<float, 4> fa2{};
        std::array<float, 4> fgain{};
    };

    void updateControlRate(Voice& v, float sr) noexcept {
        const float ctrlSeconds = static_cast<float>(kControlInterval) / sr;

        // Vowel morph from the open attack vowel into the target vowel.
        const float morphTime = 0.075f + 0.06f * v.humanize;
        float t = v.age / morphTime;
        if (t > 1.0f) t = 1.0f;
        t = t * t * (3.0f - 2.0f * t);
        v.vowelPos = v.vowelFrom + (v.vowelTo - v.vowelFrom) * t;
        const float pos = std::clamp(v.vowelPos, 0.0f,
                                     static_cast<float>(detail::kVowelCount - 1));
        const int lower = static_cast<int>(pos);
        const int upper = std::min(lower + 1, detail::kVowelCount - 1);
        const float frac = pos - static_cast<float>(lower);
        const auto& a = detail::kVowelTable[static_cast<std::size_t>(lower)];
        const auto& b = detail::kVowelTable[static_cast<std::size_t>(upper)];

        // Slow vocal-tract wobble keeps the formants alive on held notes.
        v.formantWobblePhase += 0.21f * ctrlSeconds;
        if (v.formantWobblePhase >= 1.0f) v.formantWobblePhase -= 1.0f;
        const float wobble =
            1.0f + 0.012f * v.humanize * std::sin(2.0f * kVoxPi * v.formantWobblePhase);

        for (int k = 0; k < 4; ++k) {
            const std::size_t index = static_cast<std::size_t>(k);
            const float freq =
                (a.freq[index] + (b.freq[index] - a.freq[index]) * frac) * v.formantScale * wobble;
            const float bw = a.bw[index] + (b.bw[index] - a.bw[index]) * frac;
            const float gain = a.gain[index] + (b.gain[index] - a.gain[index]) * frac;
            const float clampedFreq = std::clamp(freq, 80.0f, sr * 0.45f);
            const float clampedBw = std::clamp(bw, 40.0f, sr * 0.12f);
            const float r = std::exp(-kVoxPi * clampedBw / sr);
            const float theta = 2.0f * kVoxPi * clampedFreq / sr;
            v.fa1[index] = 2.0f * r * std::cos(theta);
            v.fa2[index] = -r * r;
            v.fgain[index] = (1.0f - r) * gain;
        }

        // Glide (portamento between overlapping notes) and the pitch scoop.
        v.glideMidi += (v.targetMidi - v.glideMidi) * 0.42f;
        v.scoopNow = v.scoopCents * std::exp(-v.age * 26.0f);

        const float vibRampRaw = std::clamp(v.age / 0.22f, 0.0f, 1.0f);
        const float vibRamp = vibRampRaw * vibRampRaw;
        for (int i = 0; i < v.choir; ++i) {
            Singer& s = v.singers[static_cast<std::size_t>(i)];
            if (s.dead) continue;
            s.vibPhase += s.vibRate * ctrlSeconds;
            s.vibPhase -= std::floor(s.vibPhase);
            s.driftPhase1 += s.driftRate1 * ctrlSeconds;
            s.driftPhase1 -= std::floor(s.driftPhase1);
            s.driftPhase2 += s.driftRate2 * ctrlSeconds;
            s.driftPhase2 -= std::floor(s.driftPhase2);

            const float vib =
                std::sin(2.0f * kVoxPi * s.vibPhase) * v.vibratoCents * s.vibDepth * vibRamp;
            const float drift =
                (std::sin(2.0f * kVoxPi * s.driftPhase1) * 0.65f +
                 std::sin(2.0f * kVoxPi * s.driftPhase2) * 0.35f) *
                v.driftCents;
            s.pitchModCents = vib + drift;

            const float midiNow = v.glideMidi + v.scoopNow +
                                  (s.detuneCents + s.pitchModCents) * 0.01f;
            s.dt = std::clamp(detail::midiToHz(midiNow) / sr, 0.0f, 0.49f);
        }

        v.outputGain = 0.22f * v.velocity * v.level;
    }

    double sampleRate_ = 48000.0;
    VoxControls controls_{};
    std::array<Voice, kMaxVoices> voices_{};
    std::uint32_t serial_ = 0;
};

} // namespace opk::vox
