#pragma once

// Percussion engine on OPK.
//
// Ported from `Percussion/source/PERCUSSION VST/Source/Dsp/PercussionEngine.h`
// (the JUCE plugin's procedural 24-pad drum engine). The voice synthesis,
// pad definitions, choke groups, MPC performance features (16 Levels, round
// robin, velocity layers), note repeat, arp, per-pad FX sends and the analog
// output boundary are kept algorithm-for-algorithm. JUCE-only pieces were
// re-expressed:
//
//   juce::Random               -> analog::Rng (deterministic xorshift32)
//   juce::SmoothedValue        -> synth_foundation::SmoothedValue
//   juce::Reverb               -> dsp::Reverb (Freeverb topology)
//   juce::AudioBuffer/MidiBuffer-> channel pointers + explicit note calls
//   csdsp::{Biquad, OnePoleHP, DelayLine, softClip}
//                              -> dsp::* (JUCE-free re-expression)
//
// The analog output boundary (PowerSupply, OutputStage) is the JUCE-free
// `AnalogCore.hpp` already pinned at `opk/third_party/analog`.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>

#include <AnalogCore.hpp>
#include <synth_foundation/SmoothedValue.h>

#include "PercussionDsp.h"

namespace opk::plugins::percussion {

inline constexpr int numPads = 24;
inline constexpr int maxVoices = 16;
inline constexpr int firstNote = 36;
inline constexpr int maxChunk = 1024;
inline constexpr int maxArpHeld = 16;

struct Settings {
    float tune{0.0f};
    float decay{1.0f};
    float tone{50.0f};
    float snap{50.0f};
    float drive{0.0f};
    float level{0.9f};
    int wave{2};
    float pitchDrop{12.0f};
    float pitchDecay{30.0f};
    float subMix{0.5f};
    float cutoff{12000.0f};
    float resonance{0.15f};
    bool glide{true};
    float glideTime{120.0f};
    float bpm{120.0f};
    bool noteRepeat{false};
    float repeatRate{4.0f}; // repeats per beat: 1 = 1/4, 2 = 1/8, 4 = 1/16, 8 = 1/32

    // --- MPC gap closure -------------------------------------------------
    int levelsMode{0};   // 0 off, 1 tune, 2 decay, 3 tone, 4 snap, 5 level
    int levelsBase{0};   // pad that 16 Levels transposes/varies
    int roundRobin{1};   // 1 = off, otherwise variants cycled per pad
    int velocityLayers{1}; // 1..3 synthesised timbre layers by velocity
    float delayTime{0.25f};
    float delayFeedback{0.35f};
    float delayReturn{0.0f};
    float reverbReturn{0.0f};
    bool arpOn{false};
    int arpMode{0};      // 0 up, 1 down, 2 random
    float arpRate{4.0f}; // steps per beat
    bool syncToHost{true};
    float hostBpm{0.0f};
    bool hostPlaying{false};
};

// Procedural drum voices: every pad is synthesised from oscillators, noise
// and a metallic cluster, so nothing depends on sample content.
class Engine {
  public:
    Engine() {
        for (int i = 0; i < numPads; ++i)
            muteGroup[static_cast<std::size_t>(i)].store(padDef(i).choke);
        reset();
    }

    void prepare(double sr, int /*maxBlock*/) {
        sampleRate = sr > 0.0 ? sr : 1.0;
        for (auto& f : master) f.reset();
        levelSm_.setSampleRate(sampleRate);
        driveSm_.setSampleRate(sampleRate);
        cutoffSm_.setSampleRate(sampleRate);
        levelSm_.setSmoothTimeMs(20.0f);
        driveSm_.setSmoothTimeMs(20.0f);
        cutoffSm_.setSmoothTimeMs(20.0f);
        levelSm_.setImmediate(0.9f);
        driveSm_.setImmediate(0.0f);
        cutoffSm_.setImmediate(12000.0f);
        lastCutoff_ = -1.0f;
        lastReso_ = -1.0f;
        delaySendLine.prepare(static_cast<int>(sampleRate * 2.0) + 8);
        reverbSend.prepare(sampleRate);
        dsp::Reverb::Parameters rp;
        rp.roomSize = 0.66f;
        rp.damping = 0.45f;
        rp.wetLevel = 1.0f;
        rp.dryLevel = 0.0f;
        rp.width = 1.0f;
        reverbSend.setParameters(rp);
        psu_.prepare(static_cast<float>(sampleRate));
        outL_.prepare(static_cast<float>(sampleRate), 5.0f, 21000.0f);
        outR_.prepare(static_cast<float>(sampleRate), 5.0f, 21000.0f);
        outL_.setNoise(-132.0f, -145.0f);
        outR_.setNoise(-132.0f, -145.0f);
        arpRandom.seed(0x51ED270Bu);
        reset();
    }

    void reset() {
        for (auto& v : voices) v.active = false;
        sinceLast = 10.0;
        lastFreq = 0.0f;
        lastPad = -1;
        activeVoiceCount.store(0, std::memory_order_relaxed);

        for (auto& level : padActivity) level.store(0.0f, std::memory_order_relaxed);

        psu_.reset();
        outL_ = analog::OutputStage{};
        outR_ = analog::OutputStage{};
        outL_.prepare(static_cast<float>(sampleRate), 5.0f, 21000.0f);
        outR_.prepare(static_cast<float>(sampleRate), 5.0f, 21000.0f);
        outL_.setNoise(-132.0f, -145.0f);
        outR_.setNoise(-132.0f, -145.0f);

        arpAccum = 0.0;
        arpStep = 0;
        arpDir = 1;
        repeatAccum = 0.0;
        repeatNote = -1;
        repeatVelocity = 0.9f;
        for (auto& c : rrCounter) c = 0;
        held.fill(false);
        arpRandom.seed(0x51ED270Bu);
    }

    void noteOn(int note, float velocity) {
        if (note >= 0 && note < 128) {
            held[static_cast<std::size_t>(note)] = true;
            repeatNote = note;
            repeatVelocity = velocity;
        }

        // Accept the whole keyboard: notes outside the 36..59 pad block wrap
        // into it, so the standard pad mapping is unchanged while note 60 (the
        // instrument probe's reference note) still triggers a voice.
        int pad = (note - firstNote) % numPads;
        if (pad < 0) pad += numPads;
        triggerPad(pad, velocity);
    }

    void noteOff(int note) {
        if (note >= 0 && note < 128) held[static_cast<std::size_t>(note)] = false;
    }

    void allNotesOff() {
        for (auto& v : voices) v.active = false;
        held.fill(false);
    }

    void triggerPad(int pad, float velocity) {
        pad = std::clamp(pad, 0, numPads - 1);

        // 16 Levels: the first 16 pads replay the base pad with one parameter
        // swept from minimum to maximum (MPC pad-mode 16 Levels).
        float levelsValue = -1.0f;
        if (currentLevelsMode.load(std::memory_order_relaxed) > 0 && pad < 16) {
            levelsValue = static_cast<float>(pad) / 15.0f;
            pad = std::clamp(currentLevelsBase.load(std::memory_order_relaxed), 0, numPads - 1);
        }

        const PadDef& def = padDef(pad);
        const int mode = currentLevelsMode.load(std::memory_order_relaxed);

        float tuneAdd = 0.0f, decayMul = 1.0f, gainMul = 1.0f;
        float toneAbs = -1.0f, snapAbs = -1.0f;

        if (levelsValue >= 0.0f) {
            switch (mode) {
                case 1:
                    tuneAdd = (levelsValue * 2.0f - 1.0f) * 12.0f;
                    break;
                case 2:
                    decayMul = std::pow(2.0f, (levelsValue * 2.0f - 1.0f) * 2.0f);
                    break;
                case 3:
                    toneAbs = levelsValue * 100.0f;
                    break;
                case 4:
                    snapAbs = levelsValue * 100.0f;
                    break;
                case 5:
                    gainMul = levelsValue;
                    break;
                default:
                    break;
            }
        }

        // Round robin: cycle deterministic variants so repeated hits are not
        // identical (the synth equivalent of MPC round-robin samples).
        const int rrN = std::clamp(currentRoundRobin.load(std::memory_order_relaxed), 1, 8);
        const int variant = rrN > 1 ? (rrCounter[static_cast<std::size_t>(pad)]++ % rrN) : 0;

        static constexpr float variantCents[8] = {0.0f, 0.12f, -0.09f, 0.18f,
                                                  -0.15f, 0.06f, -0.21f, 0.10f};
        tuneAdd += variantCents[static_cast<std::size_t>(std::clamp(variant, 0, 7))];

        // Velocity layers: soft/mid/hard bands shift timbre and decay.
        const int layers = std::clamp(currentVelocityLayers.load(std::memory_order_relaxed), 1, 3);
        int layer = 1;
        if (layers == 2)
            layer = velocity < 0.55f ? 0 : 2;
        else if (layers >= 3)
            layer = velocity < 0.4f ? 0 : (velocity < 0.75f ? 1 : 2);

        const int group = muteGroup[static_cast<std::size_t>(pad)].load(std::memory_order_relaxed);
        if (group > 0)
            for (auto& v : voices)
                if (v.active && v.choke == group) v.active = false;

        Voice* slot = nullptr;
        for (auto& v : voices)
            if (!v.active) {
                slot = &v;
                break;
            }
        if (slot == nullptr) {
            // Steal the oldest voice (largest t) instead of always voice[0].
            slot = &voices[0];
            for (auto& v : voices)
                if (v.t > slot->t) slot = &v;
        }

        auto& v = *slot;
        v = Voice();
        v.rng.seed(0x9E3779B9u + voiceCounter_++);
        v.active = true;
        v.pad = pad;
        v.velocity = std::clamp(velocity, 0.05f, 1.5f) * gainMul;
        v.f0 = def.f0;
        v.sweep = def.sweep;
        v.sweepTau = std::max(0.002f, def.sweepTau);
        v.noiseAmt = def.noise;
        v.metalAmt = def.metal;
        v.clickAmt = def.click;
        v.clickFreq = def.clickFreq;
        v.tau = std::max(0.004f, def.tau);
        v.choke = group;
        v.tuneAdd = tuneAdd;
        v.decayMul = decayMul;
        v.toneAbs = toneAbs;
        v.snapAbs = snapAbs;
        v.layer = layer;
        v.variant = variant;
        v.delaySend = padDelaySend[static_cast<std::size_t>(pad)].load(std::memory_order_relaxed);
        v.reverbSend = padReverbSend[static_cast<std::size_t>(pad)].load(std::memory_order_relaxed);

        lastTuneAdd.store(tuneAdd, std::memory_order_relaxed);
        lastVariant.store(variant, std::memory_order_relaxed);
        lastLayer.store(layer, std::memory_order_relaxed);

        if (def.hp > 20.0f) {
            v.hpOn = true;
            v.hp.set(sampleRate, def.hp);
        }

        if (sinceLast < 1.2 && lastPad == pad && lastFreq > 0.0f) v.glideFrom = lastFreq;

        lastFreq = def.f0;
        lastPad = pad;
        sinceLast = 0.0;
    }

    // Mute one pad (mask/cmute behaviour, like a mixer mute on the drum line).
    void mutePad(int pad) {
        pad = std::clamp(pad, 0, numPads - 1);
        muted[static_cast<std::size_t>(pad)].store(!muted[static_cast<std::size_t>(pad)].load());
    }
    bool isPadMuted(int pad) const noexcept {
        return muted[static_cast<std::size_t>(std::clamp(pad, 0, numPads - 1))].load();
    }
    void setAllPadsMuted(bool value) noexcept {
        for (auto& m : muted) m.store(value);
    }

    // Assignable mute groups (MPC mute groups): pads sharing a non-zero group
    // cut each other off. Pad defaults keep the factory hat/cymbal chokes.
    void setPadMuteGroup(int pad, int group) noexcept {
        muteGroup[static_cast<std::size_t>(std::clamp(pad, 0, numPads - 1))].store(std::clamp(group, 0, 8));
    }
    int getPadMuteGroup(int pad) const noexcept {
        return muteGroup[static_cast<std::size_t>(std::clamp(pad, 0, numPads - 1))].load();
    }

    // Per-pad FX sends (MPC per-pad sends to the delay/reverb returns).
    void setPadDelaySend(int pad, float amount) noexcept {
        padDelaySend[static_cast<std::size_t>(std::clamp(pad, 0, numPads - 1))].store(
            std::clamp(amount, 0.0f, 1.0f));
    }
    float getPadDelaySend(int pad) const noexcept {
        return padDelaySend[static_cast<std::size_t>(std::clamp(pad, 0, numPads - 1))].load();
    }
    void setPadReverbSend(int pad, float amount) noexcept {
        padReverbSend[static_cast<std::size_t>(std::clamp(pad, 0, numPads - 1))].store(
            std::clamp(amount, 0.0f, 1.0f));
    }
    float getPadReverbSend(int pad) const noexcept {
        return padReverbSend[static_cast<std::size_t>(std::clamp(pad, 0, numPads - 1))].load();
    }

    // Live settings read by triggerPad from the message/audio thread.
    void setPerformanceSettings(int levelsMode, int levelsBase, int roundRobin,
                                int velocityLayers) noexcept {
        currentLevelsMode.store(std::clamp(levelsMode, 0, 5));
        currentLevelsBase.store(std::clamp(levelsBase, 0, numPads - 1));
        currentRoundRobin.store(std::clamp(roundRobin, 1, 8));
        currentVelocityLayers.store(std::clamp(velocityLayers, 1, 3));
    }

    int getRepeatCount() const noexcept { return repeatCount.load(std::memory_order_relaxed); }
    int getArpCount() const noexcept { return arpCount.load(std::memory_order_relaxed); }
    int getLastVariant() const noexcept { return lastVariant.load(std::memory_order_relaxed); }
    int getLastLayer() const noexcept { return lastLayer.load(std::memory_order_relaxed); }
    float getLastTuneAdd() const noexcept { return lastTuneAdd.load(std::memory_order_relaxed); }

    // Clock actually driving repeat/arp.
    static float effectiveBpm(const Settings& s) noexcept {
        return (s.syncToHost && s.hostBpm > 1.0f) ? s.hostBpm : std::max(30.0f, s.bpm);
    }

    // 16 Levels transfer curve: pad 0..15 -> 0..1 (exposed for tests/UI).
    static float sixteenLevelValue(int pad) noexcept {
        return static_cast<float>(std::clamp(pad, 0, 15)) / 15.0f;
    }

    int getActiveVoiceCount() const noexcept {
        return activeVoiceCount.load(std::memory_order_relaxed);
    }

    // The UI triggers pads from the message thread. Queue them so the audio
    // thread is the only writer of the voice array.
    static constexpr unsigned int uiQueueSize = 16;

    void triggerPadFromUI(int pad) {
        const auto w = uiWrite.load(std::memory_order_relaxed);
        const auto r = uiRead.load(std::memory_order_acquire);

        if (w - r >= uiQueueSize) return;

        uiPads[w % uiQueueSize].store(pad, std::memory_order_relaxed);
        uiWrite.store(w + 1, std::memory_order_release);
    }

    std::array<float, numPads> getPadActivity() const noexcept {
        std::array<float, numPads> activity{};
        for (int i = 0; i < numPads; ++i)
            activity[static_cast<std::size_t>(i)] =
                padActivity[static_cast<std::size_t>(i)].load(std::memory_order_relaxed);
        return activity;
    }

    // Renders one block. outR may be null or equal to outL (mono).
    void processBlock(float* outL, float* outR, int n, const Settings& s) {
        if (outL == nullptr || n <= 0) return;

        setPerformanceSettings(s.levelsMode, s.levelsBase, s.roundRobin, s.velocityLayers);
        drainUiPads();

        advanceNoteRepeat(n, s);
        advanceArp(n, s);

        driveSm_.setTarget(std::clamp(s.drive * 0.01f, 0.0f, 1.0f));
        cutoffSm_.setTarget(s.cutoff);
        levelSm_.setTarget(s.level);

        if (s.cutoff != lastCutoff_ || s.resonance != lastReso_) {
            const float q = 0.7f + s.resonance * 0.3f;
            master[0].set(dsp::Biquad::Type::lowpass, sampleRate, cutoffSm_.getCurrent(), q);
            master[1] = master[0];
            lastCutoff_ = s.cutoff;
            lastReso_ = s.resonance;
        }

        for (int offset = 0; offset < n; offset += maxChunk)
            renderChunk(outL + offset, outR != nullptr ? outR + offset : nullptr,
                        std::min(maxChunk, n - offset), s);

        sinceLast += static_cast<double>(n) / sampleRate;
        updateTelemetry();
    }

  private:
    struct PadDef {
        const char* name;
        float f0, sweep, sweepTau, noise, metal, click, clickFreq, tau, hp;
        int choke{};
    };

    static const PadDef& padDef(int index) {
        static const PadDef defs[numPads] = {
            {"808 KICK", 48.0f, 180.0f, 0.022f, 0.05f, 0.0f, 0.40f, 1800.0f, 0.18f, 20.0f, 0},
            {"909 KICK", 52.0f, 280.0f, 0.018f, 0.10f, 0.0f, 0.45f, 2200.0f, 0.14f, 20.0f, 0},
            {"ACOU KICK", 56.0f, 210.0f, 0.015f, 0.35f, 0.0f, 0.50f, 2400.0f, 0.12f, 20.0f, 0},
            {"TRAP SNR", 185.0f, -120.0f, 0.030f, 0.80f, 0.0f, 0.30f, 3200.0f, 0.07f, 120.0f, 0},
            {"ACOU SNR", 210.0f, -150.0f, 0.030f, 0.75f, 0.0f, 0.40f, 3200.0f, 0.11f, 100.0f, 0},
            {"GHOST SNR", 220.0f, -80.0f, 0.020f, 0.60f, 0.0f, 0.20f, 2400.0f, 0.04f, 150.0f, 0},
            {"CLAP", 1000.0f, 0.0f, 0.010f, 1.00f, 0.0f, 0.00f, 0.0f, 0.09f, 1200.0f, 0},
            {"RIM", 1700.0f, 0.0f, 0.010f, 0.10f, 0.2f, 0.40f, 3200.0f, 0.02f, 300.0f, 0},
            {"COWBELL", 540.0f, 0.0f, 0.010f, 0.00f, 0.6f, 0.00f, 0.0f, 0.05f, 200.0f, 0},
            {"HAT CLOSED", 6000.0f, 0.0f, 0.010f, 0.45f, 0.9f, 0.30f, 9000.0f, 0.014f, 7000.0f, 1},
            {"HAT OPEN", 6000.0f, 0.0f, 0.010f, 0.55f, 0.8f, 0.25f, 7200.0f, 0.120f, 6000.0f, 1},
            {"HAT PEDAL", 180.0f, 0.0f, 0.010f, 0.65f, 0.0f, 0.20f, 3000.0f, 0.016f, 250.0f, 1},
            {"HAT RAGE", 11000.0f, 0.0f, 0.010f, 1.00f, 0.0f, 0.50f, 11000.0f, 0.009f, 8500.0f, 1},
            {"HAT DETROIT", 7800.0f, 0.0f, 0.010f, 0.85f, 0.0f, 0.40f, 7800.0f, 0.008f, 7200.0f, 1},
            {"HAT DRILL", 10500.0f, 0.0f, 0.010f, 0.90f, 0.0f, 0.50f, 10500.0f, 0.008f, 8200.0f, 1},
            {"HAT VINYL", 3400.0f, 0.0f, 0.010f, 0.60f, 0.0f, 0.30f, 3400.0f, 0.018f, 3800.0f, 1},
            {"SHAKER", 4800.0f, 0.0f, 0.010f, 0.80f, 0.0f, 0.20f, 4800.0f, 0.035f, 4500.0f, 0},
            {"CLAVE", 2420.0f, 0.0f, 0.010f, 0.05f, 0.0f, 0.50f, 0.0f, 0.015f, 200.0f, 0},
            {"RIDE", 587.0f, 0.0f, 0.010f, 0.15f, 0.45f, 0.60f, 4500.0f, 0.220f, 2500.0f, 0},
            {"CRASH", 6500.0f, 0.0f, 0.010f, 0.70f, 0.25f, 0.40f, 6500.0f, 0.280f, 4000.0f, 0},
            {"TAMB", 6800.0f, 0.0f, 0.010f, 0.70f, 0.30f, 0.30f, 4500.0f, 0.060f, 3200.0f, 0},
            {"TOM LOW", 110.0f, 40.0f, 0.050f, 0.12f, 0.0f, 0.30f, 1500.0f, 0.250f, 40.0f, 0},
            {"TOM MID", 160.0f, 40.0f, 0.050f, 0.12f, 0.0f, 0.30f, 1900.0f, 0.200f, 40.0f, 0},
            {"TOM HIGH", 220.0f, 40.0f, 0.050f, 0.12f, 0.0f, 0.30f, 2400.0f, 0.160f, 40.0f, 0}};

        return defs[static_cast<std::size_t>(std::clamp(index, 0, numPads - 1))];
    }

    struct Voice {
        bool active{false};
        int pad{0};
        int choke{0};
        float velocity{1.0f};

        double t{0.0};
        double ph{0.0}, phSub{0.0};
        double phMetal[6]{};

        float f0{100.0f}, sweep{0.0f}, sweepTau{0.02f}, tau{0.2f};
        float noiseAmt{0.0f}, metalAmt{0.0f}, clickAmt{0.0f}, clickFreq{4000.0f};
        float glideFrom{-1.0f};

        // MPC gap closure per-voice state.
        float tuneAdd{0.0f}, decayMul{1.0f};
        float toneAbs{-1.0f}, snapAbs{-1.0f};
        int layer{1}, variant{0};
        float delaySend{0.0f}, reverbSend{0.0f};

        dsp::OnePoleHP hp;
        bool hpOn{false};
        analog::Rng rng;
    };

    float render(Voice& v, const Settings& s) {
        const float dt = 1.0f / static_cast<float>(sampleRate);
        const float tuneRatio =
            std::pow(2.0f, std::clamp(s.tune + v.tuneAdd, -24.0f, 24.0f) / 12.0f);
        const float decayMul = std::clamp(s.decay * v.decayMul, 0.1f, 4.0f);
        const float tone = std::clamp((v.toneAbs >= 0.0f ? v.toneAbs : s.tone) * 0.01f, 0.0f, 1.0f);
        const float snap = std::clamp((v.snapAbs >= 0.0f ? v.snapAbs : s.snap) * 0.01f, 0.0f, 1.0f);
        const float t = static_cast<float>(v.t);

        float layerTone = 1.0f, layerSnap = 1.0f, layerDecay = 1.0f;

        if (v.layer == 0) {
            layerTone = 0.82f;
            layerSnap = 0.82f;
            layerDecay = 0.92f;
        } else if (v.layer >= 2) {
            layerTone = 1.15f;
            layerSnap = 1.18f;
            layerDecay = 1.08f;
        }

        float freq = v.f0 * tuneRatio;

        if (v.pad == 0 || v.pad == 1 || v.pad == 2)
            freq += s.pitchDrop * 15.0f *
                    std::exp(-t / std::max(0.002f, s.pitchDecay * 0.001f));
        else
            freq += v.sweep * std::exp(-t / (v.sweepTau * decayMul));

        freq = std::max(5.0f, freq);

        if (s.glide && v.glideFrom > 0.0f) {
            const float k = std::clamp(t / std::max(0.01f, s.glideTime * 0.001f), 0.0f, 1.0f);
            freq = v.glideFrom * tuneRatio + (freq - v.glideFrom * tuneRatio) * k;
            if (k >= 1.0f) v.glideFrom = -1.0f;
        }

        v.ph += static_cast<double>(freq) * dt;
        v.ph -= std::floor(v.ph);
        const float p = static_cast<float>(v.ph);

        float osc = 0.0f;
        switch (s.wave) {
            case 0:
                osc = std::sin(dsp::kTwoPiF * p);
                break;
            case 1:
                osc = 4.0f * std::abs(p - 0.5f) - 1.0f;
                break;
            case 3:
                osc = std::sin(dsp::kTwoPiF * p) + std::sin(dsp::kTwoPiF * 3.0f * p) * 0.13f;
                break;
            default:
                osc = std::sin(dsp::kTwoPiF * p) * 0.75f +
                      std::sin(dsp::kTwoPiF * 2.0f * p) * 0.22f +
                      std::sin(dsp::kTwoPiF * 3.0f * p) * 0.08f;
                break;
        }

        float sub = 0.0f;
        const float subMix = std::clamp(s.subMix, 0.0f, 1.0f);
        if (subMix > 0.01f) {
            v.phSub += static_cast<double>(freq * 0.5f) * dt;
            v.phSub -= std::floor(v.phSub);
            sub = std::sin(dsp::kTwoPiF * static_cast<float>(v.phSub));
            osc = osc * (1.0f - subMix * 0.35f) + sub * (subMix * 0.65f);
        }

        float metal = 0.0f;
        if (v.metalAmt > 0.001f) {
            static const float metalFreqs[6] = {205.3f, 304.4f, 369.6f, 522.7f, 540.0f, 800.0f};
            for (int i = 0; i < 6; ++i) {
                v.phMetal[i] += static_cast<double>(metalFreqs[i] * tuneRatio) * dt;
                v.phMetal[i] -= std::floor(v.phMetal[i]);
                const float sgn = std::sin(dsp::kTwoPiF * static_cast<float>(v.phMetal[i])) > 0.0f
                                      ? 0.3f
                                      : -0.3f;
                metal += sgn;
            }
            metal *= v.metalAmt * (0.6f + tone * 0.8f) * layerTone;
        }

        const float noise = v.rng.nextBi() * v.noiseAmt * (0.55f + snap * 0.7f) * layerSnap;

        float click = 0.0f;
        if (v.clickAmt > 0.001f)
            click = std::sin(dsp::kTwoPiF * v.clickFreq * t) * std::exp(-t / 0.003f) *
                    v.clickAmt * (0.5f + snap * 0.9f) * layerSnap;

        float env = std::exp(-t / std::max(0.002f, v.tau * decayMul * layerDecay));

        // Claps and shakers want a soft rise; kicks and hats want none.
        if (v.pad == 6 || v.pad == 20) env *= std::clamp(t / 0.012f, 0.0f, 1.0f);

        float out = (osc * std::max(0.0f, 1.0f - v.noiseAmt * 0.5f - v.metalAmt * 0.5f) + noise +
                     metal + click) *
                    env;

        if (v.hpOn) out = v.hp.process(out);

        out *= v.velocity;

        v.t += dt;

        if (t > 0.02f && env < 0.0008f) v.active = false;

        return out;
    }

    void renderChunk(float* outL, float* outR, int len, const Settings& s) {
        float delayBus[maxChunk]{};
        float reverbBus[maxChunk]{};

        for (int i = 0; i < len; ++i) {
            float mono = 0.0f, ds = 0.0f, rs = 0.0f;

            for (auto& v : voices) {
                if (!v.active || muted[static_cast<std::size_t>(v.pad)].load(std::memory_order_relaxed))
                    continue;

                const float voice = render(v, s);
                mono += voice;
                ds += voice * v.delaySend;
                rs += voice * v.reverbSend;
            }

            (void)cutoffSm_.next();
            const float lvl = levelSm_.next();
            const float drv = driveSm_.next();
            mono = master[0].process(mono);
            mono = dsp::softClip(mono, drv, dsp::Drive::tanh) * lvl;

            // Safety limiter: stacked hits plus the level control can exceed
            // full scale. Only peaks above 0.9 are bent.
            if (const float peak = std::abs(mono); peak > 0.9f)
                mono = std::copysign(0.9f + 0.099f * std::tanh((peak - 0.9f) / 0.099f), mono);

            outL[i] = mono;
            if (outR != nullptr) outR[i] = mono;

            delayBus[i] = ds;
            reverbBus[i] = rs;
        }

        if (s.delayReturn > 0.001f) {
            const float delaySamples =
                std::clamp(s.delayTime * static_cast<float>(sampleRate), 1.0f,
                           static_cast<float>(delaySendLine.size()) - 4.0f);
            const float fb = std::clamp(s.delayFeedback, 0.0f, 0.9f);
            const float ret = std::clamp(s.delayReturn, 0.0f, 1.0f);

            for (int i = 0; i < len; ++i) {
                const float tap = delaySendLine.readFrac(delaySamples);
                delaySendLine.write(delayBus[i] + tap * fb);
                outL[i] += tap * ret;
                if (outR != nullptr) outR[i] += tap * ret;
            }
        }

        if (s.reverbReturn > 0.001f) {
            const float ret = std::clamp(s.reverbReturn, 0.0f, 1.0f);
            reverbSend.processMono(reverbBus, len);

            for (int i = 0; i < len; ++i) {
                outL[i] += reverbBus[i] * ret;
                if (outR != nullptr) outR[i] += reverbBus[i] * ret;
            }
        }

        // Shared analog output boundary: rail sag, coupling cap, transformer
        // core/HF loss, and the output rail clip. The voice/program gain is
        // already applied, so this stays unity in the linear region.
        const float load = std::clamp(
            static_cast<float>(activeVoiceCount.load(std::memory_order_relaxed)) / 8.0f, 0.0f, 1.0f);
        psu_.tick(load);
        const float railGain = psu_.gainScale();
        const float fs = static_cast<float>(sampleRate);
        for (int i = 0; i < len; ++i) {
            outL[i] = outL_.process(outL[i] * railGain, 0.32f, fs);
            if (outR != nullptr) outR[i] = outR_.process(outR[i] * railGain, 0.32f, fs);
        }
    }

    // Internal-clock note repeat while a pad is held (MPC note repeat).
    void advanceNoteRepeat(int numSamples, const Settings& s) noexcept {
        if (!s.noteRepeat || repeatNote < 0 || !held[static_cast<std::size_t>(std::clamp(repeatNote, 0, 127))]) {
            repeatAccum = 0.0;
            return;
        }

        const double perBeat = 60.0 / static_cast<double>(effectiveBpm(s));
        const double interval =
            std::max(1.0, perBeat / std::max(1.0f, s.repeatRate) * sampleRate);
        repeatAccum += static_cast<double>(numSamples);

        while (repeatAccum >= interval) {
            repeatAccum -= interval;
            int pad = (repeatNote - firstNote) % numPads;
            if (pad < 0) pad += numPads;
            triggerPad(pad, repeatVelocity);
            repeatCount.fetch_add(1, std::memory_order_relaxed);
        }
    }

    // Arp over held notes: drum pads are pitched, so an arp plays the held
    // pads in sequence at the selected rate (MPC arp on a drum program).
    void advanceArp(int numSamples, const Settings& s) noexcept {
        if (!s.arpOn) {
            arpAccum = 0.0;
            return;
        }

        int notes[maxArpHeld]{};
        int count = 0;

        for (int n = 0; n < 128 && count < maxArpHeld; ++n)
            if (held[static_cast<std::size_t>(n)]) notes[count++] = n;

        if (count == 0) {
            arpAccum = 0.0;
            arpStep = 0;
            arpDir = 1;
            return;
        }

        const double perBeat = 60.0 / static_cast<double>(effectiveBpm(s));
        const double interval =
            std::max(1.0, perBeat / std::max(1.0f, s.arpRate) * sampleRate);
        arpAccum += static_cast<double>(numSamples);

        while (arpAccum >= interval) {
            arpAccum -= interval;

            switch (s.arpMode) {
                case 1:
                    arpStep = (arpStep - 1 + count) % count;
                    break;
                case 2:
                    arpStep = static_cast<int>(arpRandom.next01() * static_cast<float>(count));
                    arpStep = std::clamp(arpStep, 0, count - 1);
                    break;
                default:
                    arpStep = (arpStep + 1) % count;
                    break;
            }

            const int note = notes[std::clamp(arpStep, 0, count - 1)];
            int pad = (note - firstNote) % numPads;
            if (pad < 0) pad += numPads;
            triggerPad(pad, 0.9f);
            arpCount.fetch_add(1, std::memory_order_relaxed);
        }
    }

    void drainUiPads() {
        auto r = uiRead.load(std::memory_order_relaxed);
        const auto w = uiWrite.load(std::memory_order_acquire);

        while (r != w) {
            triggerPad(uiPads[r % uiQueueSize].load(std::memory_order_relaxed), 0.95f);
            ++r;
        }

        uiRead.store(r, std::memory_order_release);
    }

    void updateTelemetry() noexcept {        std::array<float, numPads> levels{};
        int active = 0;

        for (const auto& voice : voices) {
            if (!voice.active) continue;

            ++active;
            const auto index = static_cast<std::size_t>(voice.pad);
            levels[index] = std::max(levels[index], voice.velocity);
        }

        for (int i = 0; i < numPads; ++i)
            padActivity[static_cast<std::size_t>(i)].store(levels[static_cast<std::size_t>(i)],
                                                           std::memory_order_relaxed);

        activeVoiceCount.store(active, std::memory_order_relaxed);
    }

    analog::PowerSupply psu_;
    analog::OutputStage outL_;
    analog::OutputStage outR_;
    double sampleRate{0.0}; // set by prepare()
    double sinceLast{10.0};
    float lastFreq{0.0f};
    int lastPad{-1};

    std::array<std::atomic<float>, numPads> padActivity{};
    std::array<std::atomic<bool>, numPads> muted{};
    std::array<std::atomic<int>, numPads> muteGroup{};
    std::array<std::atomic<float>, numPads> padDelaySend{};
    std::array<std::atomic<float>, numPads> padReverbSend{};

    std::array<std::atomic<int>, uiQueueSize> uiPads{};
    std::atomic<unsigned int> uiWrite{0}, uiRead{0};

    std::atomic<int> currentLevelsMode{0};
    std::atomic<int> currentLevelsBase{0};
    std::atomic<int> currentRoundRobin{1};
    std::atomic<int> currentVelocityLayers{1};
    std::atomic<int> lastVariant{0};
    std::atomic<int> lastLayer{1};
    std::atomic<float> lastTuneAdd{0.0f};

    std::array<bool, 128> held{};
    int repeatNote{-1};
    float repeatVelocity{0.9f};
    double repeatAccum{0.0};
    std::atomic<int> repeatCount{0};
    std::atomic<int> arpCount{0};
    int rrCounter[numPads]{};
    double arpAccum{0.0};
    int arpStep{0};
    int arpDir{1};
    analog::Rng arpRandom;

    std::atomic<int> activeVoiceCount{0};
    std::uint32_t voiceCounter_{0};
    synth_foundation::SmoothedValue levelSm_, driveSm_, cutoffSm_;
    float lastCutoff_{-1.0f}, lastReso_{-1.0f};

    dsp::DelayLine delaySendLine;
    dsp::Reverb reverbSend;

    Voice voices[maxVoices];
    dsp::Biquad master[2];
};

} // namespace opk::plugins::percussion
