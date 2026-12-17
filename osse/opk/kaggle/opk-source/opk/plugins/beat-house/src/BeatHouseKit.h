#pragma once

// Beat House - deterministic 24-pad percussion voice bank.
//
// BeatHouse's drum engine produces pad hits (pad index, velocity, timing) and
// routes them as MIDI to the Percussion VST. OPK has no VST hosting, so this
// header supplies the missing sound source: one procedural drum voice per pad
// of the 24-pad map in `Pads.cpp` (808/909/acoustic kicks, snares, clap, rim,
// cowbell, hats, shaker, clave, ride, crash, tamb, toms).
//
// Everything is fixed-capacity and allocation-free. Randomness is a seeded
// xorshift per voice derived from the trigger serial, so the same event
// sequence always renders the same bytes.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace opk::plugins::bh {

enum class Role : std::uint8_t {
    Kick,
    Snare,
    Ghost,
    Clap,
    Perc,
    HatClosed,
    HatOpen,
    HatPedal,
    HatAlt,
    Cym,
    Toms,
};

enum class FilterMode : std::uint8_t { Lowpass, Bandpass, Highpass };

// One pad's voice character. Values are the port's own design (BeatHouse has
// no audio DSP of its own); they are tuned per role so the 24 pads of the
// Percussion map sound distinct.
struct PadSpec {
    Role role = Role::Perc;
    FilterMode filter = FilterMode::Bandpass;
    float freq = 200.0f;       // fundamental, Hz
    float freqDrop = 0.0f;     // pitch envelope depth, Hz
    float pitchDecaySec = 0.03f;
    float ampDecaySec = 0.2f;  // audible length (-60 dB), seconds
    float noise = 0.0f;        // white-noise mix
    float metal = 0.0f;        // metallic square-partial mix
    float bodyMix = 0.0f;      // second sine (ratio 1.78) mix
    float cutoffHz = 2000.0f;
    float q = 1.0f;
    float gain = 0.8f;
    float pan = 0.0f;          // -1..1
    int chokeGroup = -1;      // -1 none, 0 hats, 1 cymbals
    float click = 0.2f;
    float drive = 1.0f;
};

// Pad order is the Percussion map order (Pads.cpp): permanent.
inline constexpr std::array<PadSpec, 24> kPadSpecs = {{
    // 0-2 kicks
    {Role::Kick, FilterMode::Lowpass, 45.0f, 150.0f, 0.040f, 1.20f, 0.01f, 0.0f, 0.0f,
     180.0f, 0.9f, 1.00f, 0.0f, -1, 0.10f, 2.5f},
    {Role::Kick, FilterMode::Lowpass, 55.0f, 180.0f, 0.025f, 0.55f, 0.03f, 0.0f, 0.0f,
     260.0f, 0.8f, 0.95f, 0.0f, -1, 0.20f, 2.0f},
    {Role::Kick, FilterMode::Lowpass, 62.0f, 110.0f, 0.030f, 0.70f, 0.10f, 0.0f, 0.0f,
     420.0f, 0.7f, 0.90f, 0.0f, -1, 0.35f, 1.4f},
    // 3-5 snares
    {Role::Snare, FilterMode::Bandpass, 185.0f, 40.0f, 0.020f, 0.20f, 0.60f, 0.0f, 0.50f,
     1900.0f, 0.8f, 0.90f, 0.0f, -1, 0.25f, 1.6f},
    {Role::Snare, FilterMode::Bandpass, 210.0f, 30.0f, 0.020f, 0.28f, 0.75f, 0.0f, 0.45f,
     2600.0f, 0.7f, 0.85f, 0.0f, -1, 0.30f, 1.2f},
    {Role::Ghost, FilterMode::Bandpass, 185.0f, 25.0f, 0.020f, 0.10f, 0.65f, 0.0f, 0.40f,
     2200.0f, 0.9f, 0.75f, 0.0f, -1, 0.15f, 1.2f},
    // 6 clap, 7 rim, 8 cowbell
    {Role::Clap, FilterMode::Bandpass, 400.0f, 0.0f, 0.010f, 0.18f, 0.95f, 0.0f, 0.0f,
     1300.0f, 1.2f, 0.85f, 0.0f, -1, 0.00f, 1.5f},
    {Role::Perc, FilterMode::Bandpass, 850.0f, 600.0f, 0.008f, 0.035f, 0.35f, 0.30f, 0.0f,
     2200.0f, 2.0f, 0.80f, 0.0f, -1, 0.20f, 1.3f},
    {Role::Perc, FilterMode::Bandpass, 540.0f, 0.0f, 0.010f, 0.35f, 0.0f, 1.0f, 0.0f,
     900.0f, 1.5f, 0.70f, 0.0f, -1, 0.05f, 1.4f},
    // 9-15 hats
    {Role::HatClosed, FilterMode::Highpass, 320.0f, 0.0f, 0.010f, 0.055f, 0.35f, 0.65f, 0.0f,
     7200.0f, 0.9f, 0.65f, 0.15f, 0, 0.00f, 1.2f},
    {Role::HatOpen, FilterMode::Highpass, 320.0f, 0.0f, 0.010f, 0.42f, 0.35f, 0.65f, 0.0f,
     6200.0f, 0.8f, 0.60f, 0.15f, 0, 0.00f, 1.2f},
    {Role::HatPedal, FilterMode::Highpass, 320.0f, 0.0f, 0.010f, 0.11f, 0.30f, 0.70f, 0.0f,
     7800.0f, 0.9f, 0.55f, 0.15f, 0, 0.00f, 1.2f},
    {Role::HatAlt, FilterMode::Highpass, 340.0f, 0.0f, 0.010f, 0.090f, 0.40f, 0.60f, 0.0f,
     6800.0f, 0.9f, 0.60f, 0.15f, 0, 0.00f, 1.3f},
    {Role::HatAlt, FilterMode::Highpass, 300.0f, 0.0f, 0.010f, 0.160f, 0.30f, 0.70f, 0.0f,
     7400.0f, 0.9f, 0.60f, 0.15f, 0, 0.00f, 1.3f},
    {Role::HatAlt, FilterMode::Highpass, 360.0f, 0.0f, 0.010f, 0.240f, 0.35f, 0.65f, 0.0f,
     8000.0f, 0.9f, 0.55f, 0.15f, 0, 0.00f, 1.3f},
    {Role::HatAlt, FilterMode::Highpass, 280.0f, 0.0f, 0.010f, 0.045f, 0.45f, 0.55f, 0.0f,
     8600.0f, 0.9f, 0.60f, 0.15f, 0, 0.00f, 1.3f},
    // 16-20 percussion / cymbals
    {Role::Perc, FilterMode::Highpass, 0.0f, 0.0f, 0.010f, 0.080f, 1.00f, 0.0f, 0.0f,
     6500.0f, 1.4f, 0.50f, -0.20f, -1, 0.00f, 1.1f},
    {Role::Perc, FilterMode::Bandpass, 2400.0f, 200.0f, 0.005f, 0.050f, 0.02f, 0.0f, 0.0f,
     2500.0f, 2.2f, 0.60f, 0.0f, -1, 0.10f, 1.2f},
    {Role::Cym, FilterMode::Highpass, 420.0f, 0.0f, 0.010f, 1.30f, 0.30f, 0.70f, 0.0f,
     5200.0f, 0.7f, 0.45f, 0.10f, 1, 0.00f, 1.1f},
    {Role::Cym, FilterMode::Highpass, 380.0f, 0.0f, 0.010f, 2.20f, 0.55f, 0.45f, 0.0f,
     3600.0f, 0.6f, 0.55f, 0.10f, 1, 0.00f, 1.1f},
    {Role::Perc, FilterMode::Highpass, 0.0f, 0.0f, 0.010f, 0.120f, 0.90f, 0.10f, 0.0f,
     8200.0f, 1.0f, 0.45f, -0.10f, -1, 0.00f, 1.1f},
    // 21-23 toms
    {Role::Toms, FilterMode::Lowpass, 90.0f, 70.0f, 0.050f, 0.55f, 0.05f, 0.0f, 0.30f,
     900.0f, 0.8f, 0.90f, -0.25f, -1, 0.10f, 1.4f},
    {Role::Toms, FilterMode::Lowpass, 130.0f, 90.0f, 0.045f, 0.45f, 0.05f, 0.0f, 0.30f,
     1200.0f, 0.8f, 0.90f, 0.0f, -1, 0.10f, 1.4f},
    {Role::Toms, FilterMode::Lowpass, 175.0f, 110.0f, 0.040f, 0.35f, 0.05f, 0.0f, 0.30f,
     1600.0f, 0.8f, 0.90f, 0.25f, -1, 0.10f, 1.4f},
}};

// Inharmonic ratios of the classic metallic oscillator (TR-808/909 style).
inline constexpr std::array<float, 6> kMetalRatios = {1.0f, 1.4471f, 1.6170f,
                                                     1.9265f, 2.5028f, 2.6637f};

// Cheap tanh approximation (Pade), clamped to its valid range. Used per voice
// and on the master instead of std::tanh, which is far too slow per sample.
inline float softClip(float x) noexcept {
    x = std::clamp(x, -3.0f, 3.0f);
    const float x2 = x * x;
    return x * (27.0f + x2) / (27.0f + 9.0f * x2);
}

// Fixed-capacity percussion voice bank. One instance lives in the plugin and is
// driven from the audio thread only.
class VoiceBank {
  public:
    static constexpr int kMaxVoices = 24;

    void prepare(double sampleRate) noexcept {
        sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;
        invSampleRate_ = static_cast<float>(1.0 / sampleRate_);
        for (int i = 0; i <= kSineSize; ++i) {
            sine_[static_cast<std::size_t>(i)] =
                std::sin(6.283185307179586f * static_cast<float>(i) /
                         static_cast<float>(kSineSize));
        }
        fastReleaseCoeff_ = std::exp(-6.9f / static_cast<float>(0.004 * sampleRate_));
        reset();
    }

    void reset() noexcept {
        for (Voice& voice : voices_) voice = Voice{};
        serial_ = 0;
        activeCount_ = 0;
    }

    // Audio thread. `velocity` is 0..1, `detuneCents` bends the voice (round
    // robin / chop variation), `decayScale` multiplies its decay, `group` is
    // the choke group from the pad bank (-1 = none).
    void trigger(int pad, float velocity, float detuneCents, float decayScale,
                 int group, float tuneSemis, float kitDecay, float tone,
                 float punch) noexcept {
        if (pad < 0 || pad >= static_cast<int>(kPadSpecs.size())) return;
        const PadSpec& spec = kPadSpecs[static_cast<std::size_t>(pad)];

        // Choke: every ringing voice of the same group is released fast.
        if (group >= 0) {
            for (Voice& voice : voices_) {
                if (voice.active && voice.chokeGroup == group && voice.pad != pad) {
                    voice.ampCoeff = fastReleaseCoeff_;
                }
            }
        }

        Voice* target = nullptr;
        for (Voice& voice : voices_) {
            if (!voice.active) {
                target = &voice;
                break;
            }
        }
        if (target == nullptr) {
            // Steal the quietest voice (deterministic: first on ties).
            target = &voices_[0];
            for (Voice& voice : voices_) {
                if (voice.amp < target->amp) target = &voice;
            }
        }

        Voice fresh;
        fresh.active = true;
        fresh.pad = pad;
        fresh.chokeGroup = group;
        fresh.serial = ++serial_;
        fresh.spec = &spec;

        const float vel = std::clamp(velocity, 0.0f, 1.0f);
        fresh.velGain = vel * vel * 0.75f + vel * 0.25f;

        const float tune = std::exp2(tuneSemis / 12.0f);
        const float detune = std::exp2(detuneCents / 1200.0f);
        fresh.freqScale = tune * detune;

        fresh.pitchEnv = spec.freqDrop * (0.5f + punch);
        fresh.pitchCoeff = std::exp(
            -6.9f / static_cast<float>(std::max(0.002f, spec.pitchDecaySec) * sampleRate_));

        const float decaySec =
            std::max(0.008f, spec.ampDecaySec * decayScale * kitDecay);
        fresh.ampCoeff = std::exp(-6.9f / (decaySec * static_cast<float>(sampleRate_)));
        fresh.amp = 1.0f;

        fresh.click = spec.click * (0.25f + punch * 1.5f);
        fresh.clickCoeff = std::exp(-6.9f / (static_cast<float>(0.003) * static_cast<float>(sampleRate_)));

        // Filter coefficients: tone tilts the cutoff +-1 octave around the spec.
        const float cutoff = std::clamp(
            spec.cutoffHz * std::exp2((tone - 0.5f) * 2.0f), 20.0f,
            static_cast<float>(sampleRate_ * 0.45));
        const float g = std::tan(3.14159265358979323846f * cutoff /
                                 static_cast<float>(sampleRate_));
        fresh.g = g;
        fresh.k = 1.0f / std::max(0.05f, spec.q);

        // Deterministic noise seed from the trigger serial.
        std::uint32_t seed = static_cast<std::uint32_t>(fresh.serial) * 0x9E3779B9u
                             + static_cast<std::uint32_t>(pad) * 0x85EBCA6Bu + 0x1234u;
        if (seed == 0) seed = 1;
        fresh.rng = seed;

        const float pan = std::clamp(spec.pan, -1.0f, 1.0f);
        fresh.panL = std::sqrt(0.5f * (1.0f - pan));
        fresh.panR = std::sqrt(0.5f * (1.0f + pan));

        if (spec.role == Role::Clap) {
            fresh.burstsLeft = 3;
            fresh.burstCountdown = static_cast<int>(0.010 * sampleRate_);
        }

        fresh.amp *= fresh.velGain;
        *target = fresh;
    }

    // Audio thread: fast-releases every ringing voice of a pad. `force` cuts
    // any voice (choke-group release); otherwise only chokeable pads (open
    // hats, cymbals) respond, so a one-shot kick keeps its body on note-off.
    void releasePad(int pad, bool force) noexcept {
        for (Voice& voice : voices_) {
            if (!voice.active || voice.pad != pad) continue;
            if (force || voice.chokeGroup >= 0) voice.ampCoeff = fastReleaseCoeff_;
        }
    }

    // Audio thread: renders active voices into the stereo buffers.
    void render(float* left, float* right, int frames, float width) noexcept {
        if (frames <= 0) return;
        const float w = std::clamp(width, 0.0f, 2.0f);
        int active = 0;

        for (int i = 0; i < frames; ++i) {
            float l = 0.0f;
            float r = 0.0f;
            for (Voice& voice : voices_) {
                if (!voice.active) continue;
                const float sample = renderVoice(voice);
                l += sample * voice.panL;
                r += sample * voice.panR;
            }
            left[i] += l;
            if (right != nullptr) right[i] += r;
        }

        for (const Voice& voice : voices_) {
            if (voice.active) ++active;
        }
        activeCount_ = active;

        // Width: mid/side scaling of the summed pad image.
        if (right != nullptr && w != 1.0f) {
            for (int i = 0; i < frames; ++i) {
                const float mid = (left[i] + right[i]) * 0.5f;
                const float side = (left[i] - right[i]) * 0.5f * w;
                left[i] = mid + side;
                right[i] = mid - side;
            }
        }
    }

    int activeVoices() const noexcept { return activeCount_; }

  private:
    static constexpr int kSineSize = 1024;

    struct Voice {
        bool active = false;
        int pad = -1;
        int chokeGroup = -1;
        std::uint32_t serial = 0;
        const PadSpec* spec = nullptr;
        float velGain = 0.0f;
        float freqScale = 1.0f;
        float amp = 0.0f;
        float ampCoeff = 0.0f;
        float pitchEnv = 0.0f;
        float pitchCoeff = 0.0f;
        float click = 0.0f;
        float clickCoeff = 0.0f;
        float phase1 = 0.0f;
        float phase2 = 0.0f;
        std::array<float, 6> metalPhase{};
        float ic1 = 0.0f;
        float ic2 = 0.0f;
        float g = 0.1f;
        float k = 1.0f;
        std::uint32_t rng = 1;
        float panL = 0.7071f;
        float panR = 0.7071f;
        int burstsLeft = 0;
        int burstCountdown = 0;
    };

    float sine(float phase) const noexcept {
        const float x = phase * static_cast<float>(kSineSize);
        int index = static_cast<int>(x);
        const float frac = x - static_cast<float>(index);
        index &= kSineSize - 1;
        const float a = sine_[static_cast<std::size_t>(index)];
        const float b = sine_[static_cast<std::size_t>(index + 1)];
        return a + (b - a) * frac;
    }

    static float nextNoise(std::uint32_t& state) noexcept {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return static_cast<float>(static_cast<std::int32_t>(state)) *
               (1.0f / 2147483648.0f);
    }

    float renderVoice(Voice& voice) noexcept {
        const PadSpec& spec = *voice.spec;

        const float freq = spec.freq * voice.freqScale + voice.pitchEnv;
        voice.pitchEnv *= voice.pitchCoeff;

        voice.phase1 += freq * invSampleRate_;
        voice.phase1 -= std::floor(voice.phase1);
        float osc = sine(voice.phase1);

        if (spec.bodyMix > 0.0f) {
            voice.phase2 += freq * 1.78f * invSampleRate_;
            voice.phase2 -= std::floor(voice.phase2);
            osc = osc * (1.0f - spec.bodyMix) + sine(voice.phase2) * spec.bodyMix;
        }

        float metal = 0.0f;
        if (spec.metal > 0.0f) {
            const float baseInc = freq * invSampleRate_;
            for (int m = 0; m < 6; ++m) {
                float& phase = voice.metalPhase[static_cast<std::size_t>(m)];
                phase += baseInc * kMetalRatios[static_cast<std::size_t>(m)];
                phase -= std::floor(phase);
                metal += phase < 0.5f ? 1.0f : -1.0f;
            }
            metal *= 1.0f / 6.0f;
        }

        const float noise = nextNoise(voice.rng);
        const float dry = osc * (1.0f - spec.noise - spec.metal) + noise * spec.noise +
                          metal * spec.metal;

        // TPT state-variable filter.
        const float a1 = 1.0f / (1.0f + voice.g * (voice.g + voice.k));
        const float a2 = voice.g * a1;
        const float a3 = voice.g * a2;
        const float v3 = dry - voice.ic2;
        const float v1 = a1 * voice.ic1 + a2 * v3;
        const float v2 = voice.ic2 + a2 * voice.ic1 + a3 * v3;
        voice.ic1 = 2.0f * v1 - voice.ic1;
        voice.ic2 = 2.0f * v2 - voice.ic2;
        const float filtered = spec.filter == FilterMode::Lowpass
                                   ? v2
                                   : (spec.filter == FilterMode::Bandpass
                                          ? v1
                                          : dry - voice.k * v1 - v2);

        voice.amp *= voice.ampCoeff;

        if (voice.burstsLeft > 0 && --voice.burstCountdown <= 0) {
            voice.amp += 0.55f;
            --voice.burstsLeft;
            voice.burstCountdown = static_cast<int>(0.010 * sampleRate_);
        }

        voice.click *= voice.clickCoeff;
        const float click = voice.click * noise;

        float out = (filtered * voice.amp + click) * spec.gain;
        out = softClip(out * spec.drive);

        if (voice.amp < 1.0e-5f && voice.click < 1.0e-5f) voice.active = false;
        return out;
    }

    std::array<Voice, kMaxVoices> voices_{};
    std::array<float, kSineSize + 1> sine_{};
    double sampleRate_ = 48000.0;
    float invSampleRate_ = 1.0f / 48000.0f;
    float fastReleaseCoeff_ = 0.5f;
    std::uint32_t serial_ = 0;
    int activeCount_ = 0;
};

} // namespace opk::plugins::bh
