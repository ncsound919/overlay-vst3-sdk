#pragma once

// 808 Designer voice engine, ported from NC-Sound-Hub's
// source/plugins/eightoheight/Source/PluginProcessor.cpp.
//
// The engine is the original DSP re-expressed without JUCE: the APVTS and host
// plumbing are owned by the opk::Plugin shell, juce::AudioBuffer by channel
// pointers and juce::MidiBuffer by POD note events. Voice allocation, the
// pitch/amp envelopes, the five oscillators, the 2x..6x sub-harmonic stack,
// mono-lock, the subsonic stage, the analog character section and the clipper
// keep the original algorithms, tuning and per-sample order.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>

#include "AnalogCharacter.hpp"

namespace nc::eightoheight {

inline constexpr int numSubPartials = 5; // 2x..6x of the fundamental
inline constexpr int maxVoiceCount = 8;

enum class Wave : int { sine = 0, triangle = 1, saw = 2, square = 3, supersaw = 4 };

/** Envelope settings latched once per block so the audio loop is branch-free
    on atomics. Same fields as the original BlockParams, plus the voice limit
    the original read straight from the APVTS inside startNote(). */
struct BlockParams {
    Wave wave = Wave::sine;
    float pitchAttackSt = 12.0f;
    float pitchDecaySt = -24.0f;
    float pitchCurve = 0.7f;
    float pitchTimeMs = 350.0f;
    float ampDecayMs = 1200.0f;
    float sustain = 0.0f;
    float levelDb = 0.0f;

    float subLevel = 0.0f;
    float subDamping = 0.4f;
    float subTilt = 0.0f;

    float glideMs = 0.0f;
    bool glideConstantRate = false;
    int voiceLimit = maxVoiceCount;

    bool monoLock = true;
    float monoCrossoverHz = 120.0f;

    float subsonicHz = 30.0f;
    float clipCeilingDb = -1.0f;
    float outputDb = 0.0f;
};

/** One note/CC event: the JUCE MidiMessage subset the engine reads. */
struct NoteEvent {
    enum class Type : std::uint8_t { noteOn, noteOff, allNotesOff, allSoundOff };

    Type type = Type::noteOn;
    int note = -1;
    float velocity = 1.0f;
};

class Engine {
  public:
    /** Prepares at a host rate and latches the current parameter snapshot,
        mirroring the original prepareToPlay (coefficients, voice pool,
        character section). */
    void prepare(double newSampleRate, const BlockParams& initial) noexcept {
        sampleRate = newSampleRate > 0.0 ? newSampleRate : 48000.0;
        latched = initial;

        voices.fill({});
        nextVoice = 0;
        monoLowState.fill(0.0f);

        // The original comment on this stage: one-pole DC blocker; the pole
        // coefficient is exp(-2*pi*fc/fs), and 1 - exp(...) is the
        // complementary lowpass coefficient.
        subsonicCoefficient =
            static_cast<float>(std::exp(-kTwoPi * latched.subsonicHz / sampleRate));
        monoLowCoefficient = 1.0f - static_cast<float>(
                                        std::exp(-kTwoPi * latched.monoCrossoverHz / sampleRate));

        character.prepare(sampleRate);
    }

    /** Mirrors releaseResources(): drop every voice and filter state, no
        allocation and no locking. */
    void reset() noexcept {
        voices.fill({});
        nextVoice = 0;
        monoLowState.fill(0.0f);
    }

    /** Renders numSamples into left/right (right may be null for a mono
        layout). `params` is the per-block snapshot; `characterSettings` is
        published whole to the character section, as the original did at the
        top of processBlock. */
    void process(float* left, float* right, int numSamples, std::span<const NoteEvent> events,
                 const BlockParams& params,
                 const engine::CharacterSettings& characterSettings) noexcept {
        if (left == nullptr || numSamples <= 0) return;

        std::fill(left, left + numSamples, 0.0f);
        if (right != nullptr) std::fill(right, right + numSamples, 0.0f);

        latched = params;

        const auto glideOn = latched.glideMs > 0.0f;

        for (const NoteEvent& event : events) {
            switch (event.type) {
                case NoteEvent::Type::noteOn:
                    startNote(event.note, event.velocity, glideOn && activeVoiceCount() > 0);
                    break;
                case NoteEvent::Type::noteOff:
                    stopNote(event.note);
                    break;
                case NoteEvent::Type::allNotesOff:
                    allNotesOff(true);
                    break;
                case NoteEvent::Type::allSoundOff:
                    allNotesOff(false);
                    break;
            }
        }

        renderVoices(left, right, numSamples);

        // Mono-lock: everything under the crossover collapses to a single
        // mono low band, which is what keeps an 808 solid on club systems.
        if (latched.monoLock && right != nullptr) {
            monoLowCoefficient = 1.0f - static_cast<float>(
                                            std::exp(-kTwoPi * latched.monoCrossoverHz / sampleRate));

            for (int i = 0; i < numSamples; ++i) {
                const auto lowL = monoLowState[0] += monoLowCoefficient * (left[i] - monoLowState[0]);
                const auto lowR = monoLowState[1] += monoLowCoefficient * (right[i] - monoLowState[1]);
                const auto monoLow = 0.5f * (lowL + lowR);

                left[i] = (left[i] - lowL) + monoLow;
                right[i] = (right[i] - lowR) + monoLow;
            }
        }

        // Subsonic filter so nothing below the speaker's job reaches the
        // clipper. The original restarts this stage's state every block; that
        // behaviour is kept.
        subsonicCoefficient =
            static_cast<float>(std::exp(-kTwoPi * latched.subsonicHz / sampleRate));

        for (int channel = 0; channel < (right != nullptr ? 2 : 1); ++channel) {
            auto* data = channel == 0 ? left : right;
            float previousInput = 0.0f;
            float state = 0.0f;

            for (int i = 0; i < numSamples; ++i) {
                const auto input = data[i];
                state = subsonicCoefficient * (state + input - previousInput);
                previousInput = input;
                data[i] = state;
            }
        }

        // Character section before the clipper, like a printed preamp into a
        // converter: the iron is part of what the ceiling sees.
        character.setSettings(characterSettings);

        if (right != nullptr) {
            character.processBlock(left, right, numSamples);
        } else {
            // Mono layout: run the stereo section on a mirrored sample so the
            // two channels cannot alias each other's gain staging.
            character.beginBlock();

            for (int i = 0; i < numSamples; ++i) {
                float monoLeft = left[i];
                float monoRight = left[i];
                character.processSample(monoLeft, monoRight);
                left[i] = 0.5f * (monoLeft + monoRight);
            }
        }

        const auto ceiling = dbToGain(latched.clipCeilingDb);
        const auto outputGain = dbToGain(latched.outputDb);

        for (int channel = 0; channel < (right != nullptr ? 2 : 1); ++channel) {
            auto* data = channel == 0 ? left : right;

            for (int i = 0; i < numSamples; ++i) {
                auto value = data[i] * outputGain;

                if (!std::isfinite(value)) value = 0.0f;

                // tanh into the ceiling: soft, and it cannot pass it.
                data[i] = ceiling * std::tanh(value / ceiling);
            }
        }
    }

    int activeVoiceCount() const noexcept {
        int count = 0;

        for (const auto& voice : voices)
            if (voice.active) ++count;

        return count;
    }

    BlockParams blockParamsForTest() const noexcept { return latched; }

  private:
    struct Voice {
        bool active = false;
        bool held = false;
        int note = -1;
        float velocity = 1.0f;

        double frequency = 55.0; // current, after glide
        double targetFrequency = 55.0;
        double phase = 0.0;
        double supersawPhase = 0.0;
        std::array<double, numSubPartials> subPhase{};

        float pitchOffset = 0.0f; // semitones from the pitch envelope
        float pitchElapsedMs = 0.0f;

        float amp = 0.0f;
        bool releasing = false;
        float releaseGain = 0.0f;
    };

    static constexpr double kTwoPi = 6.283185307179586;

    static float dbToGain(float db) noexcept { return std::pow(10.0f, db / 20.0f); }

    static double midiNoteInHertz(int midiNote) noexcept {
        return 440.0 * std::pow(2.0, (static_cast<double>(midiNote) - 69.0) / 12.0);
    }

    /** PolyBLEP correction for the discontinuous waveforms, so a saw or
        square 808 does not fold aliases into the sub band where the mono-lock
        works. */
    static float polyBlep(double t, double dt) noexcept {
        if (t < dt) {
            const auto x = t / dt;
            return static_cast<float>(x + x - x * x - 1.0);
        }

        if (t > 1.0 - dt) {
            const auto x = (t - 1.0) / dt;
            return static_cast<float>(x * x + x + x + 1.0);
        }

        return 0.0f;
    }

    void startNote(int midiNote, float velocity, bool legato) noexcept {
        const auto limit = std::clamp(latched.voiceLimit, 1, maxVoiceCount);

        // Legato with glide: retarget the voice that is already sounding so
        // the 808 slides instead of restarting, which is the whole point of
        // the glide.
        if (legato && latched.glideMs > 0.0f) {
            for (auto& voice : voices) {
                if (!voice.active) continue;

                voice.note = midiNote;
                voice.held = true;
                voice.targetFrequency = midiNoteInHertz(midiNote);
                return;
            }
        }

        auto* voice = &voices[static_cast<std::size_t>(nextVoice)];

        // Prefer a free voice; steal round-robin otherwise.
        for (int i = 0; i < limit; ++i) {
            const auto index = (nextVoice + i) % limit;
            auto& candidate = voices[static_cast<std::size_t>(index)];

            if (!candidate.active) {
                voice = &candidate;
                nextVoice = (index + 1) % limit;
                break;
            }

            voice = &candidate;
        }

        const auto frequency = midiNoteInHertz(midiNote);

        // A stolen voice glides from wherever it was; a fresh one starts on
        // pitch.
        if (!voice->active) voice->frequency = latched.glideMs > 0.0f ? voice->frequency : frequency;

        if (voice->frequency <= 0.0) voice->frequency = frequency;

        voice->targetFrequency = frequency;
        voice->active = true;
        voice->held = true;
        voice->releasing = false;
        voice->releaseGain = 1.0f;
        voice->amp = 1.0f;
        voice->note = midiNote;
        voice->velocity = velocity > 0.0f ? velocity : 1.0f;
        voice->pitchOffset = latched.pitchAttackSt;
        voice->pitchElapsedMs = 0.0f;
    }

    void stopNote(int midiNote) noexcept {
        for (auto& voice : voices) {
            if (voice.active && voice.note == midiNote && !voice.releasing) {
                voice.held = false;
                voice.releasing = true;
            }
        }
    }

    void allNotesOff(bool allowTail) noexcept {
        for (auto& voice : voices) {
            if (!voice.active) continue;

            voice.held = false;

            if (allowTail) voice.releasing = true;
            else voice = Voice{};
        }
    }

    void renderVoices(float* left, float* right, int numSamples) noexcept {
        const auto levelGain = dbToGain(latched.levelDb);
        const auto pitchTimeMs = std::max(1.0f, latched.pitchTimeMs);
        const auto pitchExponent = 0.4f + (latched.pitchCurve - 0.05f) / 0.95f * 2.6f;
        const auto msPerSample = 1000.0f / static_cast<float>(sampleRate);
        const auto decaySamples = latched.ampDecayMs * 0.001f * static_cast<float>(sampleRate);
        const auto sustainGain = latched.sustain;
        const auto releaseCoefficient = static_cast<float>(std::exp(-1.0 / (0.008 * sampleRate)));
        const auto glideSamples = latched.glideMs * 0.001f * static_cast<float>(sampleRate);

        // Sub-harmonic partial weights: a decaying spectral envelope over
        // 2x..6x.
        std::array<float, numSubPartials> subWeights{};

        if (latched.subLevel > 0.0f) {
            for (int i = 0; i < numSubPartials; ++i) {
                const auto harmonic = static_cast<float>(i + 2);
                const auto damping = std::pow(1.0f / harmonic, 1.0f + latched.subDamping * 2.0f);
                const auto tilt = 1.0f + latched.subTilt * ((harmonic - 2.0f) / 4.0f) * 0.8f;
                subWeights[static_cast<std::size_t>(i)] = latched.subLevel * damping * tilt;
            }
        }

        for (auto& voice : voices) {
            if (!voice.active) continue;

            for (int i = 0; i < numSamples; ++i) {
                // Glide toward the target in constant time (linear in log
                // frequency keeps the slide musical) or constant rate.
                if (voice.frequency != voice.targetFrequency) {
                    if (glideSamples <= 1.0f || latched.glideConstantRate) {
                        const auto step = latched.glideConstantRate
                                              ? std::pow(2.0, 1.0 / 12.0 / sampleRate * 12.0)
                                              : 1.0;
                        voice.frequency = voice.frequency < voice.targetFrequency
                                              ? std::min(voice.targetFrequency, voice.frequency * step)
                                              : std::max(voice.targetFrequency, voice.frequency / step);
                    } else {
                        const auto ratio =
                            std::pow(voice.targetFrequency / voice.frequency, 1.0 / glideSamples);
                        voice.frequency *= ratio;

                        if (std::abs(voice.frequency - voice.targetFrequency) < 0.01)
                            voice.frequency = voice.targetFrequency;
                    }
                }

                // Pitch envelope: attack pitch decaying toward the decay
                // pitch.
                voice.pitchElapsedMs += msPerSample;
                const auto progress =
                    std::clamp(voice.pitchElapsedMs / pitchTimeMs, 0.0f, 1.0f);
                const auto shaped = std::pow(progress, pitchExponent);
                voice.pitchOffset =
                    latched.pitchAttackSt + (latched.pitchDecaySt - latched.pitchAttackSt) * shaped;

                const auto frequency =
                    voice.frequency * std::pow(2.0, static_cast<double>(voice.pitchOffset) / 12.0);
                const auto increment = frequency / sampleRate;

                voice.phase += increment;

                if (voice.phase >= 1.0) voice.phase -= std::floor(voice.phase);

                float sample = 0.0f;

                switch (latched.wave) {
                    case Wave::sine:
                        sample = static_cast<float>(std::sin(kTwoPi * voice.phase));
                        break;

                    case Wave::triangle:
                        sample = 1.0f - 4.0f * std::abs(static_cast<float>(voice.phase) - 0.5f);
                        break;

                    case Wave::saw:
                        sample = static_cast<float>(2.0 * voice.phase - 1.0) -
                                 polyBlep(voice.phase, increment);
                        break;

                    case Wave::square:
                        sample = voice.phase < 0.5 ? 1.0f : -1.0f;
                        sample += polyBlep(voice.phase, increment) -
                                  polyBlep(std::fmod(voice.phase + 0.5, 1.0), increment);
                        break;

                    case Wave::supersaw: {
                        voice.supersawPhase += increment * 1.004;

                        if (voice.supersawPhase >= 1.0)
                            voice.supersawPhase -= std::floor(voice.supersawPhase);

                        const auto centre = static_cast<float>(2.0 * voice.phase - 1.0) -
                                            polyBlep(voice.phase, increment);
                        const auto detuned = static_cast<float>(2.0 * voice.supersawPhase - 1.0) -
                                             polyBlep(voice.supersawPhase, increment * 1.004);
                        sample = (centre * 0.6f + detuned * 0.4f);
                        break;
                    }
                }

                if (latched.subLevel > 0.0f) {
                    float sub = 0.0f;

                    for (int p = 0; p < numSubPartials; ++p) {
                        const auto harmonic = static_cast<double>(p + 2);
                        auto& phase = voice.subPhase[static_cast<std::size_t>(p)];
                        phase += increment * harmonic;

                        if (phase >= 1.0) phase -= std::floor(phase);

                        sub += subWeights[static_cast<std::size_t>(p)] *
                               static_cast<float>(std::sin(kTwoPi * phase));
                    }

                    sample += sub;
                }

                // Amp envelope: decay toward sustain while held, fast release
                // after.
                if (voice.releasing) {
                    voice.releaseGain *= releaseCoefficient;

                    if (voice.releaseGain < 1.0e-4f) {
                        voice = Voice{};
                        break;
                    }
                } else {
                    const auto decayPerSample =
                        decaySamples > 1.0f ? (1.0f - sustainGain) / decaySamples : 1.0f;
                    voice.amp = std::max(sustainGain, voice.amp - decayPerSample);
                }

                // A fully decayed 808 with no sustain has nothing left to
                // play.
                if (voice.amp <= 1.0e-4f && sustainGain <= 1.0e-4f && !voice.held) {
                    voice = Voice{};
                    break;
                }

                const auto value =
                    sample * voice.amp * voice.releaseGain * voice.velocity * levelGain;

                left[i] += value;

                if (right != nullptr) right[i] += value;
            }
        }
    }

    std::array<Voice, maxVoiceCount> voices{};
    engine::AnalogCharacter character;
    BlockParams latched;

    double sampleRate = 48000.0;
    int nextVoice = 0;

    // Mono-lock low band per channel.
    std::array<float, 2> monoLowState{};
    float subsonicCoefficient = 0.99f;
    float monoLowCoefficient = 0.02f;
};

} // namespace nc::eightoheight
