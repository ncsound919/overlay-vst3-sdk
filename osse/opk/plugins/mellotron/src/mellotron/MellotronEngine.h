#pragma once

// Mellotron engine: JUCE-free re-expression of
// `E:\VST PLUGINS\Mellotron\plugin\src\MellotronEngine.{h,cpp}`.
//
// The DSP algorithms are kept verbatim (zones, 16-voice allocation, tape wow /
// flutter, drive, per-voice low-pass, stereo spread, Schroeder reverb, meter
// ballistics); only the framework glue changed:
//
//   juce::AudioBuffer        -> raw channel pointers
//   juce::MidiBuffer         -> a fixed POD event array handled at block start
//   juce::Random             -> seeded xorshift32 (deterministic renders)
//   std::atomic parameters   -> a per-block Params snapshot
//   juce::String/File        -> std::string/std::filesystem in RackLibrary.h
//
// The original pushed every sample into tracks A/B/C identically; one shared
// zone list per rack reproduces that (see RackLibrary.h).

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <vector>

#include "RackLibrary.h"

namespace mellotron {

struct EngineEvent {
    enum class Type : std::uint8_t { NoteOn = 0, NoteOff, AllNotesOff };

    Type type = Type::NoteOn;
    int note = 60;
    float velocity = 0.8f;

    static EngineEvent noteOn(int note, float velocity) {
        return {Type::NoteOn, note, velocity};
    }
    static EngineEvent noteOff(int note) { return {Type::NoteOff, note, 0.0f}; }
    static EngineEvent allNotesOff() { return {Type::AllNotesOff, 0, 0.0f}; }
};

class MellotronEngine {
  public:
    static constexpr int kRacks = kRackCount;
    static constexpr int kVoices = 16;

    // Snapshot of the host parameters, plain units (MellotronEngine atomics).
    struct Params {
        int rackIndex = 0;
        float mixA = 1.0f;
        float mixB = 0.0f;
        float mixC = 0.0f;
        float tone = 0.62f;
        float volume = 0.82f;
        float pitch = 0.0f;
        float wow = 0.12f;
        float flutter = 0.08f;
        float attackMs = 18.0f;
        float releaseMs = 260.0f;
        float tapeWear = 0.18f;
        float mechanics = 0.12f;
        float spread = 0.35f;
        float detune = 0.08f;
        float drive = 0.15f;
        float reverbMix = 0.18f;
        float reverbSize = 0.55f;
        float velocityAmt = 0.75f;
        int halfSpeed = 0;
    };

    void prepare(double sampleRate) {
        sampleRate_ = std::max(1.0, sampleRate);
        prepareReverb();
        reset();
    }

    void reset() {
        for (Voice& voice : voices_) voice = Voice{};
        lfoPhase_ = 0.0;
        rng_.seed(0x9E3779B9u);
    }

    // Real-time: no allocation, no locks. `racks` is an immutable snapshot
    // owned by the caller for the whole call.
    void process(float* left, float* right, int numFrames, const RackSet& racks,
                 const Params& params, const EngineEvent* events, int eventCount) noexcept {
        for (int i = 0; i < eventCount; ++i) handleEvent(events[i], racks, params);
        render(left, right, numFrames, racks, params);
    }

    // One input event (MellotronEngine::handleMidi). Call before render().
    void handleEvent(const EngineEvent& event, const RackSet& racks,
                     const Params& params) noexcept {
        switch (event.type) {
        case EngineEvent::Type::NoteOn:
            // JUCE's isNoteOn() is false at velocity 0; the original then
            // treats it as a note-off.
            if (event.velocity > 0.0f) {
                trigger(event.note, event.velocity, racks, params);
            } else {
                releaseNote(event.note);
            }
            break;
        case EngineEvent::Type::NoteOff:
            releaseNote(event.note);
            break;
        case EngineEvent::Type::AllNotesOff:
            for (Voice& voice : voices_) voice = Voice{};
            lfoPhase_ = 0.0;
            break;
        }
    }

    // Kills every voice but keeps the reverb tail and meter ballistics. Used
    // when a new rack set is published while notes are held.
    void dropVoices() noexcept {
        for (Voice& voice : voices_) voice = Voice{};
    }

    void render(float* left, float* right, int numFrames, const RackSet& racks,
                const Params& params) noexcept {
        if (left == nullptr || numFrames <= 0) return;

        const float sampleRate = static_cast<float>(sampleRate_);
        const float atk = 1.0f / std::max(1.0f, params.attackMs * 0.001f * sampleRate);
        const float rel = 1.0f / std::max(1.0f, params.releaseMs * 0.001f * sampleRate);
        const float toneAmt = std::clamp(params.tone, 0.0f, 1.0f);
        const float vol = std::clamp(params.volume, 0.0f, 1.5f);
        const float wowAmt = std::clamp(params.wow, 0.0f, 1.0f);
        const float flutAmt = std::clamp(params.flutter, 0.0f, 1.0f);
        const float wear = std::clamp(params.tapeWear, 0.0f, 1.0f);
        const float mech = std::clamp(params.mechanics, 0.0f, 1.0f);
        const float spreadAmt = std::clamp(params.spread, 0.0f, 1.0f);
        const float driveAmt = std::clamp(params.drive, 0.0f, 1.0f);
        const float revMix = std::clamp(params.reverbMix, 0.0f, 1.0f);
        const float revSize = std::clamp(params.reverbSize, 0.1f, 0.98f);
        const float revDamp = 0.25f + (1.0f - toneAmt) * 0.45f;
        const float aLvl = std::clamp(params.mixA, 0.0f, 1.0f);
        const float bLvl = std::clamp(params.mixB, 0.0f, 1.0f);
        const float cLvl = std::clamp(params.mixC, 0.0f, 1.0f);
        const float mixSum = std::max(0.001f, aLvl + bLvl + cLvl);
        const float normA = aLvl / mixSum;
        const float normB = bLvl / mixSum;
        const float normC = cLvl / mixSum;
        const float halfSpeedDarken = params.halfSpeed != 0 ? 0.55f : 1.0f;
        const float cutoff = (800.0f + toneAmt * 12000.0f) * halfSpeedDarken;
        const float lpCoeff = 1.0f - std::exp(-2.0f * kPi * cutoff / sampleRate);

        const float pan = 0.5f * spreadAmt;
        const float lGainA = 0.5f;
        const float rGainA = 0.5f;
        const float lGainB = 0.5f + pan * 0.5f;
        const float rGainB = 0.5f - pan * 0.5f;
        const float lGainC = 0.5f - pan * 0.5f;
        const float rGainC = 0.5f + pan * 0.5f;

        for (int i = 0; i < numFrames; ++i) {
            lfoPhase_ += 1.0 / sampleRate_;
            if (lfoPhase_ > 10000.0) lfoPhase_ -= 10000.0;
            const float wowLfo =
                std::sin(static_cast<float>(2.0 * kPiD * 0.55 * lfoPhase_));
            const float flutLfo =
                std::sin(static_cast<float>(2.0 * kPiD * 6.2 * lfoPhase_));
            const float pitchMod = 1.0f + wowAmt * 0.004f * wowLfo + flutAmt * 0.002f * flutLfo;

            float outL = 0.0f;
            float outR = 0.0f;
            for (Voice& voice : voices_) {
                if (!voice.active) continue;
                const Rack* rack = racks.rack(voice.rack);
                if (rack == nullptr || !rack->loaded) {
                    voice.active = false;
                    continue;
                }

                if (voice.releasing) {
                    voice.releaseEnv -= rel;
                    if (voice.releaseEnv <= 0.0001f) {
                        voice.active = false;
                        continue;
                    }
                } else {
                    voice.env = std::min(1.0f, voice.env + atk);
                }

                auto sampleTrack = [&](const std::vector<SampleZone>& zones, int zoneIndex,
                                       double& position, double increment) -> float {
                    if (zoneIndex < 0 || zoneIndex >= static_cast<int>(zones.size())) return 0.0f;
                    const SampleZone& zone = zones[static_cast<std::size_t>(zoneIndex)];
                    const int index = static_cast<int>(position);
                    if (index >= static_cast<int>(zone.data.size()) - 1) return 0.0f;
                    const float fraction = static_cast<float>(position - static_cast<double>(index));
                    const float sample =
                        zone.data[static_cast<std::size_t>(index)] +
                        (zone.data[static_cast<std::size_t>(index) + 1] -
                         zone.data[static_cast<std::size_t>(index)]) *
                            fraction;
                    position += increment * static_cast<double>(pitchMod);
                    return sample;
                };

                const float sA = sampleTrack(rack->zones, voice.zoneIndex, voice.posA, voice.incA);
                const float sB = sampleTrack(rack->zones, voice.zoneIndex, voice.posB, voice.incB);
                const float sC = sampleTrack(rack->zones, voice.zoneIndex, voice.posC, voice.incC);

                const SampleZone* zoneA =
                    voice.zoneIndex >= 0 &&
                            voice.zoneIndex < static_cast<int>(rack->zones.size())
                        ? &rack->zones[static_cast<std::size_t>(voice.zoneIndex)]
                        : nullptr;
                if (zoneA != nullptr &&
                    static_cast<int>(voice.posA) >= static_cast<int>(zoneA->data.size()) - 1) {
                    voice.active = false;
                    continue;
                }

                float mono = sA * normA + sB * normB + sC * normC;
                if (wear > 0.001f) mono += (rng_.nextFloat() * 2.0f - 1.0f) * wear * 0.008f;
                if (mech > 0.001f && voice.env < 0.1f && !voice.releasing) {
                    mono += (rng_.nextFloat() * 2.0f - 1.0f) * mech * 0.01f *
                            (1.0f - voice.env * 10.0f);
                }

                const float driveGain = 1.0f + driveAmt * 2.2f + wear * 0.6f;
                mono = std::tanh(mono * driveGain);

                voice.lpf += lpCoeff * (mono - voice.lpf);
                const float voiced = voice.lpf * voice.env * voice.releaseEnv * voice.vel;

                // A center, B left, C right (scaled by spread).
                outL += voiced * (normA * lGainA + normB * lGainB + normC * lGainC) / 0.5f;
                outR += voiced * (normA * rGainA + normB * rGainB + normC * rGainC) / 0.5f;
            }

            outL *= vol * 0.45f;
            outR *= vol * 0.45f;

            // Simple stereo reverb (Schroeder).
            if (revMix > 0.0001f) {
                const float inRev = (outL + outR) * 0.5f;
                float combSumL = 0.0f;
                float combSumR = 0.0f;
                for (int c = 0; c < 4; ++c) {
                    combSumL += combL_[static_cast<std::size_t>(c)].process(inRev, revSize, revDamp);
                    combSumR += combR_[static_cast<std::size_t>(c)].process(inRev, revSize, revDamp);
                }
                float wetL = combSumL;
                float wetR = combSumR;
                for (int a = 0; a < 2; ++a) {
                    wetL = allpassL_[static_cast<std::size_t>(a)].process(wetL);
                    wetR = allpassR_[static_cast<std::size_t>(a)].process(wetR);
                }
                wetL *= 0.25f;
                wetR *= 0.25f;
                outL = outL * (1.0f - revMix) + wetL * revMix;
                outR = outR * (1.0f - revMix) + wetR * revMix;
            }

            if (right != nullptr) {
                left[i] += outL;
                right[i] += outR;
            } else {
                left[i] += 0.5f * (outL + outR);
            }

            const float absL = std::fabs(right != nullptr ? left[i] : (0.5f * (outL + outR)));
            const float absR = std::fabs(right != nullptr ? right[i] : absL);
            constexpr float kDecay = 0.9995f;
            meterL_ = absL > meterL_ ? absL : meterL_ * kDecay;
            meterR_ = absR > meterR_ ? absR : meterR_ * kDecay;
        }
    }

    float meterL() const noexcept { return meterL_; }
    float meterR() const noexcept { return meterR_; }
    double lfoPhase() const noexcept { return lfoPhase_; }

    int activeVoiceCount() const noexcept {
        int count = 0;
        for (const Voice& voice : voices_) {
            if (voice.active) ++count;
        }
        return count;
    }

  private:
    struct Voice {
        bool active = false;
        bool releasing = false;
        int note = 60;
        int rack = 0;
        int zoneIndex = -1;
        double posA = 0.0;
        double posB = 0.0;
        double posC = 0.0;
        double incA = 1.0;
        double incB = 1.0;
        double incC = 1.0;
        float vel = 0.8f;
        float env = 0.0f;
        float releaseEnv = 1.0f;
        float lpf = 0.0f;
    };

    struct Comb {
        std::vector<float> buffer;
        int position = 0;
        float filterStore = 0.0f;

        void resize(int length) {
            buffer.assign(static_cast<std::size_t>(std::max(1, length)), 0.0f);
            position = 0;
            filterStore = 0.0f;
        }

        float process(float in, float feedback, float damp) noexcept {
            if (buffer.empty()) return in;
            const std::size_t index = static_cast<std::size_t>(position);
            const float out = buffer[index];
            filterStore = out * (1.0f - damp) + filterStore * damp;
            buffer[index] = in + filterStore * feedback;
            if (++position >= static_cast<int>(buffer.size())) position = 0;
            return out;
        }
    };

    struct Allpass {
        std::vector<float> buffer;
        int position = 0;

        void resize(int length) {
            buffer.assign(static_cast<std::size_t>(std::max(1, length)), 0.0f);
            position = 0;
        }

        float process(float in) noexcept {
            if (buffer.empty()) return in;
            const std::size_t index = static_cast<std::size_t>(position);
            const float bufferOut = buffer[index];
            const float out = -in + bufferOut;
            buffer[index] = in + bufferOut * 0.5f;
            if (++position >= static_cast<int>(buffer.size())) position = 0;
            return out;
        }
    };

    // Deterministic replacement for juce::Random (unseeded in the original).
    class XorShift32 {
      public:
        void seed(std::uint32_t value) noexcept { state_ = value != 0 ? value : 0x9E3779B9u; }
        float nextFloat() noexcept {
            state_ ^= state_ << 13;
            state_ ^= state_ >> 17;
            state_ ^= state_ << 5;
            return static_cast<float>(state_ >> 8) * (1.0f / 16777216.0f);
        }

      private:
        std::uint32_t state_ = 0x9E3779B9u;
    };

    static constexpr float kPi = 3.14159265358979323846f;
    static constexpr double kPiD = 3.14159265358979323846;

    void prepareReverb() {
        const double scale = sampleRate_ / 44100.0;
        auto size = [scale](int base) {
            return static_cast<int>(std::lround(static_cast<double>(base) * scale));
        };
        combL_[0].resize(size(1557));
        combL_[1].resize(size(1617));
        combL_[2].resize(size(1491));
        combL_[3].resize(size(1422));
        combR_[0].resize(size(1277));
        combR_[1].resize(size(1356));
        combR_[2].resize(size(1188));
        combR_[3].resize(size(1116));
        allpassL_[0].resize(size(225));
        allpassL_[1].resize(size(556));
        allpassR_[0].resize(size(341));
        allpassR_[1].resize(size(441));
    }

    static int findZone(const Rack& rack, int note) noexcept {
        if (rack.zones.empty()) return -1;
        int best = 0;
        int bestDistance = 999;
        for (int i = 0; i < static_cast<int>(rack.zones.size()); ++i) {
            const int distance = std::abs(rack.zones[static_cast<std::size_t>(i)].rootNote - note);
            if (distance < bestDistance) {
                bestDistance = distance;
                best = i;
            }
        }
        return best;
    }

    void trigger(int note, float velocity, const RackSet& racks, const Params& params) noexcept {
        int rackIndex = std::clamp(params.rackIndex, 0, kRacks - 1);
        if (!racks.loaded(rackIndex)) {
            for (int i = 0; i < kRacks; ++i) {
                if (racks.loaded(i)) {
                    rackIndex = i;
                    break;
                }
            }
        }
        if (!racks.loaded(rackIndex)) return;
        const Rack& rack = *racks.rack(rackIndex);

        Voice* target = nullptr;
        for (Voice& voice : voices_) {
            if (!voice.active) {
                target = &voice;
                break;
            }
        }
        if (target == nullptr) target = &voices_[0];

        Voice voice;
        voice.active = true;
        voice.note = note;
        voice.rack = rackIndex;
        const float velocityAmt = std::clamp(params.velocityAmt, 0.0f, 1.0f);
        const float shapedVelocity =
            (1.0f - velocityAmt) + velocityAmt * std::clamp(velocity, 0.05f, 1.0f);
        voice.vel = std::clamp(shapedVelocity, 0.05f, 1.0f);
        voice.env = 0.0f;
        voice.releaseEnv = 1.0f;

        const double speedMul = params.halfSpeed != 0 ? 0.5 : 1.0;
        const double pitchMul =
            std::pow(2.0, static_cast<double>(params.pitch) * 2.0 / 12.0) * speedMul;
        const double detune =
            static_cast<double>(std::clamp(params.detune, 0.0f, 1.0f)) * 0.18; // up to ~18 cents

        const int zoneIndex = findZone(rack, note);
        double increments[3] = {1.0, 1.0, 1.0};
        for (int track = 0; track < 3; ++track) {
            if (zoneIndex < 0) continue;
            const SampleZone& zone = rack.zones[static_cast<std::size_t>(zoneIndex)];
            const double ratio = std::pow(2.0, static_cast<double>(note - zone.rootNote) / 12.0) *
                                 (zone.sourceRate / sampleRate_);
            double detuneMul = 1.0;
            if (track == 1) detuneMul = std::pow(2.0, detune / 1200.0);
            if (track == 2) detuneMul = std::pow(2.0, -detune * 0.7 / 1200.0);
            increments[track] = std::clamp(ratio * pitchMul * detuneMul, 0.25, 4.0);
        }
        voice.zoneIndex = zoneIndex;
        voice.incA = increments[0];
        voice.incB = increments[1];
        voice.incC = increments[2];
        *target = voice;
    }

    void releaseNote(int note) noexcept {
        for (Voice& voice : voices_) {
            if (voice.active && voice.note == note) voice.releasing = true;
        }
    }

    std::array<Voice, kVoices> voices_{};
    double sampleRate_ = 44100.0;
    XorShift32 rng_{};
    double lfoPhase_ = 0.0;

    std::array<Comb, 4> combL_{};
    std::array<Comb, 4> combR_{};
    std::array<Allpass, 2> allpassL_{};
    std::array<Allpass, 2> allpassR_{};

    float meterL_ = 0.0f;
    float meterR_ = 0.0f;
};

} // namespace mellotron
