#pragma once

// DrumO realtime engine: a 16-pad rompler voice pool plus a 16-step sequencer.
// Everything here is allocation-free on the audio path. Pad/tempo parameters
// arrive as atomics from the plugin shell (host automation) or as ParamValue
// events; note events and the sequencer trigger the same voice pool.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <limits>
#include <span>
#include <string_view>
#include <vector>

#include <AnalogCore.hpp>
#include <opk/events.h>
#include <opk/process.h>
#include <opk/rt/realtime.h>

#include "LoFiFx.h"
#include "Pattern.h"
#include "Resample.h"
#include "SampleBank.h"
#include "UserSamples.h"
#include "preamp/Preamp.h"

namespace drumo {

inline constexpr int kMaxVoices = 32;

// Drum pads come from the selected kit; FX pads are a fixed performance bank.
inline constexpr int kNumFxPads = drumo::bank::kNumFxPads;
inline constexpr int kNumTotalPads = kNumPads + kNumFxPads;

// Per-pad parameter slots.
enum PadParam : int {
    kPadLevel = 0,
    kPadTune,
    kPadDecay,
    kPadPan,
    kPadMute,
    kNumPadParams,
};

// Per-pad sound-design slots (drum pads only): the synthesised layer that runs
// alongside the ROM sample, in the spirit of the Percussion / DrumCore /
// 808-Designer voice labs.
enum DesignParam : int {
    kDesignSynth = 0, // 0 = sample only, 1 = synth only
    kDesignBody,      // waveform morph: sine -> tri -> saw -> square
    kDesignNoise,
    kDesignMetal,
    kDesignPitch,     // semitones
    kDesignPitchEnv,  // pitch envelope depth
    kDesignFilter,    // 1 = open
    kDesignDrive,
    kNumDesignParams,
};

// General-MIDI-ish pad map (pad 15 uses 37 so the whole map stays in 36..70).
inline constexpr int kPadNotes[kNumPads] = {
    36, 38, 40, 39, 42, 46, 45, 47, 50, 64, 56, 54, 70, 49, 51, 37,
};

// FX pads sit right above the drum block: 71..78.
inline constexpr int kFxPadNotes[kNumFxPads] = {71, 72, 73, 74, 75, 76, 77, 78};

constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 2.0f * kPi;

inline float dbToGain(float db) noexcept {
    return std::pow(10.0f, db * 0.05f);
}

inline float softClip(float x) noexcept {
    // Cubic-ish soft knee above 0.7, asymptotic ceiling at 1.0.
    const float ax = std::fabs(x);
    if (ax <= 0.7f) return x;
    const float over = ax - 0.7f;
    const float shaped = 0.7f + over / (1.0f + over * (1.0f / 0.3f));
    return x < 0.0f ? -shaped : shaped;
}

class DrumEngine {
  public:
    DrumEngine() noexcept {
        for (auto& pad : padParams_) {
            pad[kPadLevel].store(0.0f, std::memory_order_relaxed);
            pad[kPadTune].store(0.0f, std::memory_order_relaxed);
            pad[kPadDecay].store(1.0f, std::memory_order_relaxed);
            pad[kPadPan].store(0.0f, std::memory_order_relaxed);
            pad[kPadMute].store(0.0f, std::memory_order_relaxed);
        }
        for (auto& pad : designParams_) {
            pad[kDesignSynth].store(0.0f, std::memory_order_relaxed);
            pad[kDesignBody].store(0.2f, std::memory_order_relaxed);
            pad[kDesignNoise].store(0.0f, std::memory_order_relaxed);
            pad[kDesignMetal].store(0.0f, std::memory_order_relaxed);
            pad[kDesignPitch].store(0.0f, std::memory_order_relaxed);
            pad[kDesignPitchEnv].store(0.0f, std::memory_order_relaxed);
            pad[kDesignFilter].store(1.0f, std::memory_order_relaxed);
            pad[kDesignDrive].store(0.0f, std::memory_order_relaxed);
        }
    }

    // ------------------------------------------------------------ lifecycle --
    void prepare(double sampleRate, int maxBlockSize) {
        sampleRate_ = sampleRate > 0.0 ? sampleRate : 44100.0;
        // 4 ms hat choke fade to -60 dB.
        chokeDecay_ = static_cast<float>(std::exp(-6.907755 / (0.004 * sampleRate_)));
        wobble_.prepare(sampleRate_);
        vinyl_.prepare(sampleRate_);

        // Analog output stage: coupling cap, transformer core, hiss/hum rails.
        const auto fs = static_cast<float>(sampleRate_);
        sumL_.prepare(fs, 5.0f, 22000.0f);
        sumR_.prepare(fs, 5.0f, 22000.0f);
        sumL_.setNoise(-110.0f, -140.0f);
        sumR_.setNoise(-110.0f, -140.0f);

        // Mic preamp (stereo: one instance per channel). The bypass ring is
        // sized to the stage latency so the dry path stays PDC-aligned even
        // when the preamp is switched off.
        const int block = std::max(1, maxBlockSize);
        for (auto& pre : preamp_) {
            pre.prepare(sampleRate_, block);
            pre.reset();
        }
        for (auto& scratch : preampScratch_) scratch.assign(static_cast<std::size_t>(block), 0.0f);
        preampLatency_ = std::max(1, preamp_[0].latencyInSamples());
        for (auto& ring : preampBypass_) ring.assign(static_cast<std::size_t>(preampLatency_), 0.0f);
        preampBypassPos_.fill(0);

        reset();
    }

    void reset() noexcept {
        for (Voice& voice : voices_) voice = Voice{};
        clearPendingHits();
        age_ = 0;
        step_ = 0;
        countdown_ = 0.0;
        lastStep_ = -1;
        lastHostStep_ = -1;
        hostWasPlaying_ = false;
        restart_ = false;
        masterGain_ = dbToGain(clampf(masterDb_.load(std::memory_order_relaxed), -60.0f, 24.0f));
        for (int channel = 0; channel < 2; ++channel) {
            lpState_[channel] = 0.0f;
            holdState_[channel] = 0.0f;
            holdCounter_[channel] = 0;
        }
        compEnv_ = 0.0f;
        gainReductionDb_.store(0.0f, std::memory_order_relaxed);
        fxBypassActive_ = false;
        wobble_.reset();
        vinyl_.reset();
        lowCut_.reset();
        sumL_.reset();
        sumR_.reset();
        for (auto& ring : preampBypass_) std::fill(ring.begin(), ring.end(), 0.0f);
        preampBypassPos_.fill(0);
        preWasOn_ = false;
    }

    // ------------------------------------------------------- message thread --
    void setKit(int index) noexcept { kit_.store(index, std::memory_order_relaxed); }
    int kit() const noexcept { return bank_.clampKit(kit_.load(std::memory_order_relaxed)); }
    const bank::KitInfo& kitInfo() const noexcept { return bank_.kit(kit()); }
    const SampleBank& bank() const noexcept { return bank_; }

    void setMasterDb(float db) noexcept { masterDb_.store(clampf(db, -60.0f, 24.0f), std::memory_order_relaxed); }
    void setBpm(float value) noexcept { bpm_.store(clampf(value, 20.0f, 400.0f), std::memory_order_relaxed); }
    void setSwing(float value) noexcept { swing_.store(clampf(value, 0.0f, 1.0f), std::memory_order_relaxed); }
    void setLength(int steps) noexcept {
        length_.store(std::clamp(steps, 1, kNumSteps), std::memory_order_relaxed);
    }
    int length() const noexcept { return length_.load(std::memory_order_relaxed); }
    void setHumanize(float value) noexcept {
        humanize_.store(clampf(value, 0.0f, 1.0f), std::memory_order_relaxed);
    }
    void setPadParam(int pad, int which, float value) noexcept {        if (pad < 0 || pad >= kNumTotalPads || which < 0 || which >= kNumPadParams) return;
        float clamped = value;
        switch (which) {
            case kPadLevel: clamped = clampf(value, -60.0f, 24.0f); break;
            case kPadTune: clamped = clampf(value, -24.0f, 24.0f); break;
            case kPadDecay: clamped = clampf(value, 0.0f, 1.0f); break;
            case kPadPan: clamped = clampf(value, -1.0f, 1.0f); break;
            default: clamped = value > 0.5f ? 1.0f : 0.0f; break;
        }
        padParams_[static_cast<std::size_t>(pad)][static_cast<std::size_t>(which)].store(
            clamped, std::memory_order_relaxed);
    }

    // Sound-design slots (drum pads 0..15).
    void setDesignParam(int pad, int which, float value) noexcept {
        if (pad < 0 || pad >= kNumPads || which < 0 || which >= kNumDesignParams) return;
        float clamped = value;
        switch (which) {
            case kDesignSynth:
            case kDesignBody:
            case kDesignNoise:
            case kDesignMetal:
            case kDesignPitchEnv:
            case kDesignFilter:
            case kDesignDrive: clamped = clampf(value, 0.0f, 1.0f); break;
            case kDesignPitch: clamped = clampf(value, -24.0f, 24.0f); break;
            default: break;
        }
        designParams_[static_cast<std::size_t>(pad)][static_cast<std::size_t>(which)].store(
            clamped, std::memory_order_relaxed);
    }

    // ------------------------------------------------------------ pad feel --
    // Per-channel swing (delays the off-beat 16ths, 0..1) and nudge in ms
    // (negative = early). Part of the pattern feel, saved in the plugin state.
    void setPadSwing(int pad, float value) noexcept {
        if (pad < 0 || pad >= kNumPads) return;
        padSwing_[static_cast<std::size_t>(pad)].store(clampf(value, 0.0f, 1.0f),
                                                      std::memory_order_relaxed);
    }

    void setPadNudgeMs(int pad, float value) noexcept {
        if (pad < 0 || pad >= kNumPads) return;
        padNudgeMs_[static_cast<std::size_t>(pad)].store(clampf(value, -30.0f, 30.0f),
                                                        std::memory_order_relaxed);
    }

    float padSwing(int pad) const noexcept {
        if (pad < 0 || pad >= kNumPads) return 0.0f;
        return padSwing_[static_cast<std::size_t>(pad)].load(std::memory_order_relaxed);
    }

    float padNudgeMs(int pad) const noexcept {
        if (pad < 0 || pad >= kNumPads) return 0.0f;
        return padNudgeMs_[static_cast<std::size_t>(pad)].load(std::memory_order_relaxed);
    }

    // Drum bus FX (all 0..1, mapped in updateFx()).
    void setFxDrive(float value) noexcept { fxDrive_.store(clampf(value, 0.0f, 1.0f), std::memory_order_relaxed); }
    void setFxCrush(float value) noexcept { fxCrush_.store(clampf(value, 0.0f, 1.0f), std::memory_order_relaxed); }
    void setFxDownsample(float value) noexcept { fxDown_.store(clampf(value, 0.0f, 1.0f), std::memory_order_relaxed); }
    void setFxTone(float value) noexcept { fxTone_.store(clampf(value, 0.0f, 1.0f), std::memory_order_relaxed); }
    void setFxComp(float value) noexcept { fxComp_.store(clampf(value, 0.0f, 1.0f), std::memory_order_relaxed); }
    void setFxWobble(float value) noexcept { fxWobble_.store(clampf(value, 0.0f, 1.0f), std::memory_order_relaxed); }
    void setFxWobbleRate(float value) noexcept { fxWobbleRate_.store(clampf(value, 0.1f, 10.0f), std::memory_order_relaxed); }
    void setFxNoise(float value) noexcept { fxNoise_.store(clampf(value, 0.0f, 1.0f), std::memory_order_relaxed); }
    void setFxLowCut(float value) noexcept { fxLowCut_.store(clampf(value, 20.0f, 500.0f), std::memory_order_relaxed); }
    void setFxDriveMode(int mode) noexcept { fxDriveMode_.store(std::clamp(mode, 0, 7), std::memory_order_relaxed); }
    void setFxBypass(bool bypass) noexcept { fxBypass_.store(bypass, std::memory_order_relaxed); }
    float gainReductionDb() const noexcept { return gainReductionDb_.load(std::memory_order_relaxed); }

    // Analog preamp (Lo-Fi / Vocal Prep models) and the analog summing stage.
    void setPreampOn(bool on) noexcept { preampOn_.store(on, std::memory_order_relaxed); }
    void setPreampModel(int model) noexcept { preampModel_.store(std::clamp(model, 0, 9), std::memory_order_relaxed); }
    void setPreampDrive(float value) noexcept { preampDrive_.store(clampf(value, 0.0f, 1.0f), std::memory_order_relaxed); }
    void setPreampOutDb(float value) noexcept { preampOutDb_.store(clampf(value, -24.0f, 12.0f), std::memory_order_relaxed); }
    void setSummingOn(bool on) noexcept { summingOn_.store(on, std::memory_order_relaxed); }
    void setSummingDrive(float value) noexcept { summingDrive_.store(clampf(value, 0.0f, 1.0f), std::memory_order_relaxed); }
    void setSummingNoiseDb(float value) noexcept { summingNoiseDb_.store(clampf(value, -120.0f, -60.0f), std::memory_order_relaxed); }
    int latencySamples() const noexcept { return preampLatency_; }
    double hostSampleRate() const noexcept { return sampleRate_; }

    PatternStore& pattern() noexcept { return pattern_; }
    const PatternStore& pattern() const noexcept { return pattern_; }

    // ------------------------------------------------- user sample folder --
    // The message thread builds an immutable UserSampleBank from a folder and
    // schedules it here; the audio thread installs it at an idle moment (no
    // active voices), so no voice can ever reference PCM that is later freed.
    // Retired banks are destroyed by drainUserBanks() on the message thread.
    bool scheduleUserBank(std::unique_ptr<UserSampleBank> bank) noexcept {
        if (!bank) return false;
        bank->generation = nextUserBankGeneration_ + 1;
        UserSampleBank* expected = nullptr;
        if (!pendingUserBank_.compare_exchange_strong(expected, bank.get(),
                                                      std::memory_order_acq_rel,
                                                      std::memory_order_acquire)) {
            return false; // an install is already queued: try again later
        }
        nextUserBankGeneration_ = bank->generation;
        ownedUserBanks_.push_back(std::move(bank));
        return true;
    }

    void drainUserBanks() noexcept {
        const std::uint64_t installed =
            installedUserGeneration_.load(std::memory_order_acquire);
        UserSampleBank* pending = pendingUserBank_.load(std::memory_order_acquire);
        auto& banks = ownedUserBanks_;
        banks.erase(std::remove_if(banks.begin(), banks.end(),
                                   [&](const std::unique_ptr<UserSampleBank>& bank) {
                                       return bank->generation < installed &&
                                              bank.get() != pending;
                                   }),
                    banks.end());
    }

    const UserSampleBank* userBank() const noexcept {
        return currentUserBank_.load(std::memory_order_acquire);
    }

    bool userBankPending() const noexcept {
        return pendingUserBank_.load(std::memory_order_acquire) != nullptr;
    }

    void setTransport(bool playing) noexcept {
        internalPlaying_.store(playing, std::memory_order_relaxed);
        if (playing) restart_.store(true, std::memory_order_relaxed);
    }
    bool transport() const noexcept { return internalPlaying_.load(std::memory_order_relaxed); }

    // -------------------------------------------------------------- readout --
    int lastStep() const noexcept { return lastStep_; }
    bool clockRunning() const noexcept { return clockRunning_; }
    int activeVoices() const noexcept {
        int count = 0;
        for (const Voice& voice : voices_) {
            if (voice.active) count += 1;
        }
        return count;
    }

    // ---------------------------------------------------------- audio thread --
    // Fires one pad (0..15 drums, 16..23 FX). Called from process() (MIDI /
    // pads) and the sequencer.
    void noteOn(int pad, float velocity) noexcept {
        if (pad < 0 || pad >= kNumTotalPads) return;
        if (padParams_[static_cast<std::size_t>(pad)][kPadMute].load(std::memory_order_relaxed) >
            0.5f) {
            return;
        }

        const char* role = nullptr;
        int sampleIndex = -1;
        if (pad < kNumPads) {
            const bank::KitInfo& kit = kitInfo();
            role = kit.pads[pad].role;
            sampleIndex = kit.pads[pad].sample;
        } else {
            const bank::PadInfo& info = bank::kFxPads[pad - kNumPads];
            role = info.role;
            sampleIndex = info.sample;
        }
        // User-loaded slots override the factory sample; slots without a
        // loaded file keep the selected kit's / FX bank's sound.
        const UserSampleBank* user = currentUserBank_.load(std::memory_order_acquire);
        const SampleView userSample =
            user != nullptr ? user->views[static_cast<std::size_t>(pad)] : SampleView{};
        const SampleView sample = userSample.valid() ? userSample : bank_.sample(sampleIndex);

        // Sound-design layer: drum pads only.
        float synthMix = 0.0f;
        float bodyMorph = 0.2f;
        float noiseAmount = 0.0f;
        float metalAmount = 0.0f;
        float pitchSemis = 0.0f;
        float pitchEnvAmount = 0.0f;
        float filterAmount = 1.0f;
        float driveAmount = 0.0f;
        if (pad < kNumPads) {
            const auto& design = designParams_[static_cast<std::size_t>(pad)];
            synthMix = design[kDesignSynth].load(std::memory_order_relaxed);
            bodyMorph = design[kDesignBody].load(std::memory_order_relaxed);
            noiseAmount = design[kDesignNoise].load(std::memory_order_relaxed);
            metalAmount = design[kDesignMetal].load(std::memory_order_relaxed);
            pitchSemis = design[kDesignPitch].load(std::memory_order_relaxed);
            pitchEnvAmount = design[kDesignPitchEnv].load(std::memory_order_relaxed);
            filterAmount = design[kDesignFilter].load(std::memory_order_relaxed);
            driveAmount = design[kDesignDrive].load(std::memory_order_relaxed);
        }
        synthMix = clampf(synthMix, 0.0f, 1.0f);
        if (!sample.valid() && synthMix <= 0.001f) return;
        if (synthMix < 0.001f) synthMix = 0.0f;

        const bool isHat = std::string_view(role) == "hat";
        int chokeGroup = 1;
        if (isHat) {
            chokeGroup = 1;
        } else if (pad >= kNumPads) {
            chokeGroup = 10 + (pad - kNumPads);
        } else {
            chokeGroup = 0;
        }
        if (chokeGroup > 0) chokeGroupVoices(chokeGroup);

        Voice& voice = allocateVoice();
        voice.active = true;
        voice.data = sample.valid() ? sample.data : nullptr;
        voice.frames = sample.valid() ? sample.frames : 0;
        voice.pos = 0.0;
        voice.age = ++age_;
        voice.chokeGroup = chokeGroup;

        const auto& params = padParams_[static_cast<std::size_t>(pad)];
        const float levelDb = params[kPadLevel].load(std::memory_order_relaxed);
        const float tune = params[kPadTune].load(std::memory_order_relaxed);
        const float decay = params[kPadDecay].load(std::memory_order_relaxed);
        const float pan = params[kPadPan].load(std::memory_order_relaxed);

        const float velocityGain = std::pow(clampf(velocity, 0.0f, 1.0f), 1.3f);
        const float gain = dbToGain(levelDb) * velocityGain;
        const float angle = (pan + 1.0f) * 0.25f * kPi; // -1 -> 0, 0 -> pi/4, 1 -> pi/2
        voice.gainL = gain * std::cos(angle);
        voice.gainR = gain * std::sin(angle);

        const float pitch = std::pow(2.0f, tune / 12.0f);
        if (sample.valid()) {
            voice.rate = static_cast<double>((sample.sampleRate / sampleRate_) * pitch);
            if (!(voice.rate > 0.0) || !std::isfinite(voice.rate)) voice.rate = 1.0;
        }
        voice.env = 1.0f;
        const double envelopeFrames =
            sample.valid() ? static_cast<double>(sample.frames) : sampleRate_ * 1.5;
        // A frozen envelope is only safe for sample-only voices: the sample end
        // releases them. A synth layer has no natural end, so it always gets an
        // exponential envelope (at decay = 1 spanning the sample length).
        voice.decay = decay >= 0.999f && sample.valid() && synthMix <= 0.0f
                          ? 1.0f
                          : static_cast<float>(std::exp(
                                -6.907755 / std::max(64.0, static_cast<double>(decay) * envelopeFrames)));

        if (synthMix > 0.0f) {
            const float base = roleFrequency(role) * std::pow(2.0f, pitchSemis / 12.0f);
            voice.synthMix = synthMix;
            voice.bodyMorph = bodyMorph;
            voice.noiseAmount = noiseAmount;
            voice.metalAmount = metalAmount;
            voice.oscInc = base / static_cast<float>(sampleRate_);
            voice.metalIncA = base * 6.2f / static_cast<float>(sampleRate_);
            voice.metalIncB = base * 9.7f / static_cast<float>(sampleRate_);
            voice.pitchEnv = 1.0f;
            voice.pitchEnvDepth = pitchEnvAmount * 2.0f;
            voice.pitchEnvDecay = static_cast<float>(std::exp(-1.0 / (0.035 * sampleRate_)));
            voice.filterCoeff =
                filterAmount >= 0.999f
                    ? 1.0f
                    : 1.0f -
                          static_cast<float>(std::exp(
                              -kTwoPi * 200.0 * std::pow(100.0f, filterAmount) /
                              static_cast<float>(sampleRate_)));
            voice.driveAmount = driveAmount;
            voice.rng = 0x1234567u + age_ * 2654435761u;
        }
    }

    OPK_NONBLOCKING void process(const opk::ProcessContext& context, const opk::AudioBlock& audio,
                                 std::span<const opk::Event> events) noexcept {
        if (!audio.valid() || audio.numFrames <= 0 || audio.channels[0] == nullptr) return;

        applyPendingUserBank();

        const int frames = audio.numFrames;
        const int length = std::clamp(length_.load(std::memory_order_relaxed), 1, kNumSteps);
        const bool hostPlaying = context.transport.playing;
        const bool internal = internalPlaying_.load(std::memory_order_relaxed);
        const bool running = hostPlaying || internal;
        clockRunning_ = running;

        const double bpm = hostPlaying ? std::max(20.0, context.transport.bpm)
                                       : static_cast<double>(bpm_.load(std::memory_order_relaxed));
        const double stepLen = 15.0 * sampleRate_ / bpm; // one 16th note in samples
        const float swing = swing_.load(std::memory_order_relaxed);

        // --- transport sync ---------------------------------------------------
        if (hostPlaying) {
            const double positions = context.transport.ppqPosition * 4.0;
            double whole = std::floor(positions);
            if (!std::isfinite(whole)) whole = 0.0;
            const int hostStep = static_cast<int>(whole);
            const double frac = positions - whole;
            // A seek moves further than the block could naturally advance.
            const int maxAdvance =
                static_cast<int>(std::ceil(static_cast<double>(frames) / std::max(1.0, stepLen))) + 1;
            const bool jump = !hostWasPlaying_ || hostStep < lastHostStep_ ||
                              hostStep > lastHostStep_ + maxAdvance;
            if (jump) {
                clearPendingHits();
                if (frac > 1.0e-9) {
                    step_ = (hostStep + 1) % length;
                    countdown_ = (1.0 - frac) * stepLen;
                } else {
                    step_ = hostStep % length;
                    countdown_ = 0.0;
                }
            }
            lastHostStep_ = hostStep;
            hostWasPlaying_ = true;
            internalWasPlaying_ = false;
        } else {
            if (hostWasPlaying_) {
                hostWasPlaying_ = false;
                lastHostStep_ = -1;
                step_ = 0;
                countdown_ = 0.0;
                clearPendingHits();
            }
            if (internal) {
                if (restart_.exchange(false, std::memory_order_relaxed) || !internalWasPlaying_) {
                    step_ = 0;
                    countdown_ = 0.0;
                    clearPendingHits();
                }
                internalWasPlaying_ = true;
            } else {
                internalWasPlaying_ = false;
                restart_.store(false, std::memory_order_relaxed);
            }
        }

        if (!running) {
            lastStep_ = -1;
            clearPendingHits();
        }
        if (countdown_ < 0.0 || !std::isfinite(countdown_)) countdown_ = 0.0;

        updateFx();

        // --- render, splitting at sequencer, pending hits and MIDI events ------
        int cursor = 0;
        std::size_t eventIndex = 0;
        while (cursor < frames) {
            int seqAt = std::numeric_limits<int>::max();
            if (running && countdown_ <= static_cast<double>(frames - cursor)) {
                const double remaining = countdown_ < 0.0 ? 0.0 : countdown_;
                seqAt = cursor + static_cast<int>(std::ceil(remaining));
                if (seqAt > frames) seqAt = frames;
            }
            int hitAt = nextPendingHit();
            if (hitAt > frames) hitAt = std::numeric_limits<int>::max(); // due next block

            while (eventIndex < events.size() && events[eventIndex].type != opk::EventType::NoteOn &&
                   events[eventIndex].type != opk::EventType::NoteOff) {
                ++eventIndex;
            }
            int noteAt = std::numeric_limits<int>::max();
            if (eventIndex < events.size()) {
                noteAt = std::clamp(static_cast<int>(events[eventIndex].sampleOffset), cursor, frames);
            }

            const int at = std::min(std::min(seqAt, hitAt), noteAt);
            if (at == std::numeric_limits<int>::max()) {
                render(audio, cursor, frames - cursor);
                countdown_ -= static_cast<double>(frames - cursor);
                cursor = frames;
                break;
            }
            if (at > cursor) {
                render(audio, cursor, at - cursor);
                countdown_ -= static_cast<double>(at - cursor);
                cursor = at;
            }

            if (hitAt == at) firePendingHits(at);
            if (seqAt == at) {
                // The next step's hits were already queued (with their per-pad
                // swing/nudge) when the previous interval was computed.
                if (!stepScheduled_) scheduleStep(step_, cursor, stepLen);
                stepScheduled_ = false;
                lastStep_ = step_;
                step_ = (step_ + 1) % length;
                double interval = stepLen * swingFactor(step_, swing);
                const float humanize = humanize_.load(std::memory_order_relaxed);
                if (humanize > 0.0f) {
                    // Timing humanise: up to +/-6 % of one 16th, per interval,
                    // so it never accumulates into a drift.
                    interval *= 1.0 + (static_cast<double>(rand01()) * 2.0 - 1.0) *
                                          static_cast<double>(humanize) * 0.06;
                }
                countdown_ = interval;
                scheduleStep(step_, cursor + static_cast<int>(std::lround(interval)), stepLen);
                stepScheduled_ = true;
            }
            if (noteAt == at) {
                handleNoteEvent(events[eventIndex]);
                ++eventIndex;
            }
        }

        // Carry the hits that were queued ahead of the block end.
        for (int i = 0; i < numPendingHits_; ++i) {
            pendingHits_[i].frame = std::max(0, pendingHits_[i].frame - frames);
        }

        if (running && countdown_ < 0.0) countdown_ = 0.0;
    }

  private:
    struct PendingHit {
        int frame = 0;  // block-relative
        int pad = 0;
        float velocity = 0.0f;
    };
    static constexpr int kMaxPendingHits = 128;

    struct Voice {
        const std::int16_t* data = nullptr;
        std::uint32_t frames = 0;
        double pos = 0.0;
        double rate = 1.0;
        float gainL = 0.0f;
        float gainR = 0.0f;
        float env = 0.0f;
        float decay = 1.0f;
        std::uint32_t age = 0;
        int chokeGroup = 0;
        bool active = false;

        // Synthesised layer (the DrumO design engine).
        float synthMix = 0.0f;
        float bodyMorph = 0.2f;
        float noiseAmount = 0.0f;
        float metalAmount = 0.0f;
        float oscPhase = 0.0f;
        float oscInc = 0.0f;
        float pitchEnv = 0.0f;
        float pitchEnvDepth = 0.0f;
        float pitchEnvDecay = 0.0f;
        float metalPhaseA = 0.0f;
        float metalPhaseB = 0.0f;
        float metalIncA = 0.0f;
        float metalIncB = 0.0f;
        float filterState = 0.0f;
        float filterCoeff = 1.0f;
        float driveAmount = 0.0f;
        std::uint32_t rng = 0x1234567u;
    };

    static float clampf(float value, float lo, float hi) noexcept {
        if (!(value == value)) return lo; // NaN
        return value < lo ? lo : (value > hi ? hi : value);
    }

    static double swingFactor(int nextStep, float swing) noexcept {
        const double amount = static_cast<double>(swing) * 0.33;
        // Delay the off-beat 16ths (odd steps), shorten the on-beat ones.
        return (nextStep % 2 == 1) ? 1.0 + amount : 1.0 - amount;
    }

    // Starting pitch of the synthesised layer, chosen so each drum family sits
    // in a musical range (kick low, hats high).
    static float roleFrequency(const char* role) noexcept {
        const std::string_view name(role != nullptr ? role : "");
        if (name == "kick") return 48.0f;
        if (name == "snare" || name == "clap" || name == "rim") return 170.0f;
        if (name == "hat") return 320.0f;
        if (name == "tom" || name == "conga") return 110.0f;
        if (name == "crash" || name == "ride") return 380.0f;
        if (name == "fx") return 220.0f;
        return 260.0f;
    }

    int padForNote(int note) const noexcept {
        for (int pad = 0; pad < kNumPads; ++pad) {
            if (kPadNotes[pad] == note) return pad;
        }
        for (int pad = 0; pad < kNumFxPads; ++pad) {
            if (kFxPadNotes[pad] == note) return kNumPads + pad;
        }
        if (note >= 36) return (note - 36) % kNumPads;
        return -1;
    }

    void handleNoteEvent(const opk::Event& event) noexcept {
        if (event.type == opk::EventType::NoteOn && event.value > 0.0f) {
            noteOn(padForNote(event.note), event.value);
        }
    }

    // Queues one step's hits at their per-pad times (baseFrame is block
    // relative). Swing delays the off-beat 16ths, nudge shifts in ms.
    void scheduleStep(int step, int baseFrame, double stepLen) noexcept {
        const std::uint64_t data = pattern_.stepBits(step);
        if (data == 0) return;
        const float accentGain = pattern_.accent(step) ? 1.0f : 0.85f;
        const float humanize = humanize_.load(std::memory_order_relaxed);
        const double swingFrames = step % 2 == 1 ? 0.33 * stepLen : 0.0;
        const double nudgeScale = sampleRate_ / 1000.0;
        for (int pad = 0; pad < kNumPads; ++pad) {
            const int velocity = static_cast<int>((data >> (pad * 4)) & 0xFull);
            if (velocity == 0) continue;
            float gain = (static_cast<float>(velocity) / static_cast<float>(kMaxVelocity)) * accentGain;
            if (humanize > 0.0f) {
                // Level humanise: up to -25 % on the uneven hits.
                gain *= 1.0f - humanize * 0.25f * rand01();
            }
            const auto index = static_cast<std::size_t>(pad);
            const double offset =
                swingFrames * static_cast<double>(padSwing_[index].load(std::memory_order_relaxed)) +
                nudgeScale * static_cast<double>(padNudgeMs_[index].load(std::memory_order_relaxed));
            int frame = baseFrame + static_cast<int>(std::lround(offset));
            if (frame < 0) frame = 0;
            if (numPendingHits_ >= kMaxPendingHits) continue;
            pendingHits_[numPendingHits_++] = PendingHit{frame, pad, gain};
        }
    }

    int nextPendingHit() const noexcept {
        int at = std::numeric_limits<int>::max();
        for (int i = 0; i < numPendingHits_; ++i) at = std::min(at, pendingHits_[i].frame);
        return at;
    }

    void firePendingHits(int frame) noexcept {
        int kept = 0;
        for (int i = 0; i < numPendingHits_; ++i) {
            if (pendingHits_[i].frame <= frame) {
                noteOn(pendingHits_[i].pad, pendingHits_[i].velocity);
            } else {
                pendingHits_[kept++] = pendingHits_[i];
            }
        }
        numPendingHits_ = kept;
    }

    void clearPendingHits() noexcept {
        numPendingHits_ = 0;
        stepScheduled_ = false;
    }

    // Deterministic xorshift, seeded per instance: humanised renders repeat.
    float rand01() noexcept {
        rng_ ^= rng_ << 13;
        rng_ ^= rng_ >> 17;
        rng_ ^= rng_ << 5;
        return static_cast<float>(rng_ >> 8) * (1.0f / 16777216.0f);
    }

    void chokeGroupVoices(int group) noexcept {
        for (Voice& voice : voices_) {
            if (voice.active && voice.chokeGroup == group) voice.decay = chokeDecay_;
        }
    }

    void applyPendingUserBank() noexcept {
        if (pendingUserBank_.load(std::memory_order_acquire) == nullptr) return;
        if (activeVoices() != 0) return;
        UserSampleBank* pending = pendingUserBank_.exchange(nullptr, std::memory_order_acq_rel);
        if (pending == nullptr) return;
        currentUserBank_.store(pending, std::memory_order_release);
        installedUserGeneration_.store(pending->generation, std::memory_order_release);
    }

    Voice& allocateVoice() noexcept {
        Voice* free = nullptr;
        Voice* oldest = nullptr;
        for (Voice& voice : voices_) {
            if (!voice.active) {
                free = &voice;
                break;
            }
            if (oldest == nullptr || voice.age < oldest->age) oldest = &voice;
        }
        Voice& voice = free != nullptr ? *free : *oldest;
        voice = Voice{};
        return voice;
    }

    void render(const opk::AudioBlock& audio, int start, int count) noexcept {
        if (count <= 0) return;
        float* left = audio.channels[0];
        float* right = audio.numChannels > 1 ? audio.channels[1] : nullptr;
        const float targetGain = dbToGain(clampf(masterDb_.load(std::memory_order_relaxed), -60.0f, 24.0f));

        for (int i = start; i < start + count; ++i) {
            float l = 0.0f;
            float r = 0.0f;
            for (Voice& voice : voices_) {
                if (!voice.active) continue;

                float sampleValue = 0.0f;
                if (voice.data != nullptr && voice.pos < static_cast<double>(voice.frames)) {
                    const std::uint32_t index = static_cast<std::uint32_t>(voice.pos);
                    const float frac = static_cast<float>(voice.pos - static_cast<double>(index));
                    const float s0 = static_cast<float>(voice.data[index]) * (1.0f / 32768.0f);
                    const float s1 = (index + 1 < voice.frames)
                                         ? static_cast<float>(voice.data[index + 1]) * (1.0f / 32768.0f)
                                         : 0.0f;
                    sampleValue = s0 + (s1 - s0) * frac;
                    voice.pos += voice.rate;
                }

                float synthValue = 0.0f;
                if (voice.synthMix > 0.0f) {
                    const float inc = voice.oscInc * (1.0f + voice.pitchEnv * voice.pitchEnvDepth);
                    const float t = voice.oscPhase;
                    const float sine = std::sin(t * kTwoPi);
                    const float triangle = 1.0f - 4.0f * std::fabs(t - 0.5f);
                    const float saw = (2.0f * t - 1.0f) - analog::polyBlep(t, inc);
                    const float square = (t < 0.5f ? 1.0f : -1.0f) + analog::polyBlep(t, inc) -
                                         analog::polyBlep(analog::wrap01(t + 0.5f), inc);
                    const float morph = voice.bodyMorph;
                    float body = sine;
                    if (morph < 0.3333f) {
                        body = sine + (triangle - sine) * (morph * 3.0f);
                    } else if (morph < 0.6667f) {
                        body = triangle + (saw - triangle) * ((morph - 0.3333f) * 3.0f);
                    } else {
                        body = saw + (square - saw) * ((morph - 0.6667f) * 3.0f);
                    }
                    const float metal =
                        ((voice.metalPhaseA < 0.5f ? 1.0f : -1.0f) +
                         (voice.metalPhaseB < 0.5f ? 1.0f : -1.0f)) * 0.5f;
                    voice.rng ^= voice.rng << 13;
                    voice.rng ^= voice.rng >> 17;
                    voice.rng ^= voice.rng << 5;
                    const float noise = static_cast<float>(voice.rng >> 8) * (1.0f / 8388608.0f) - 1.0f;
                    float mixed = body + metal * voice.metalAmount * 2.0f + noise * voice.noiseAmount;
                    voice.filterState += (mixed - voice.filterState) * voice.filterCoeff;
                    mixed = voice.filterState;
                    if (voice.driveAmount > 0.001f) {
                        mixed = std::tanh(mixed * (1.0f + voice.driveAmount * 6.0f));
                    }
                    synthValue = mixed * 0.8f;

                    voice.oscPhase += inc;
                    if (voice.oscPhase >= 1.0f) voice.oscPhase -= 1.0f;
                    voice.metalPhaseA += voice.metalIncA;
                    if (voice.metalPhaseA >= 1.0f) voice.metalPhaseA -= 1.0f;
                    voice.metalPhaseB += voice.metalIncB;
                    if (voice.metalPhaseB >= 1.0f) voice.metalPhaseB -= 1.0f;
                    voice.pitchEnv *= voice.pitchEnvDecay;
                }

                const float blended =
                    voice.synthMix <= 0.0f
                        ? sampleValue
                        : sampleValue * (1.0f - voice.synthMix) + synthValue * voice.synthMix;
                const float s = blended * voice.env;
                l += s * voice.gainL;
                r += s * voice.gainR;
                voice.env *= voice.decay;
                if (voice.env < 1.0e-5f ||
                    (voice.synthMix <= 0.0f && voice.pos >= static_cast<double>(voice.frames))) {
                    voice.active = false;
                }
            }

            // Analog summing: the voice mix runs through the output transformer.
            if (summingOnNow_) {
                const auto fs = static_cast<float>(sampleRate_);
                l = sumL_.process(l, summingDriveNow_, fs);
                r = sumR_.process(r, summingDriveNow_, fs);
            }

            masterGain_ += (targetGain - masterGain_) * 0.002f;
            l *= masterGain_;
            r *= masterGain_;
            processMasterFx(l, r);
            l = softClip(l);
            r = softClip(r);
            left[i] = l;
            if (right != nullptr) {
                right[i] = r;
            } else if (audio.numChannels == 1) {
                left[i] = (l + r) * 0.5f;
            }
        }

        applyPreamp(left + start, right != nullptr ? right + start : nullptr, count);
    }

    // Runs the mic preamp over one rendered segment. The dry ring is always
    // advanced so switching the preamp on never changes host PDC.
    void applyPreamp(float* left, float* right, int count) noexcept {
        if (count <= 0 || preampLatency_ <= 0 || preampScratch_[0].empty()) return;
        const int ringLen = static_cast<int>(preampBypass_[0].size());
        if (ringLen < 1) return;
        int posL = preampBypassPos_[0];
        int posR = preampBypassPos_[1];
        float* scratchL = preampScratch_[0].data();
        float* scratchR = preampScratch_[1].data();

        for (int i = 0; i < count; ++i) {
            const float inL = left[i];
            const float inR = right != nullptr ? right[i] : inL;
            const float dryL = preampBypass_[0][static_cast<std::size_t>(posL)];
            const float dryR = preampBypass_[1][static_cast<std::size_t>(posR)];
            preampBypass_[0][static_cast<std::size_t>(posL)] = inL;
            preampBypass_[1][static_cast<std::size_t>(posR)] = inR;
            posL = posL + 1 == ringLen ? 0 : posL + 1;
            posR = posR + 1 == ringLen ? 0 : posR + 1;
            scratchL[i] = preampOnNow_ ? inL : dryL;
            scratchR[i] = preampOnNow_ ? inR : dryR;
        }
        preampBypassPos_[0] = posL;
        preampBypassPos_[1] = posR;

        if (preampOnNow_) {
            preamp_[0].process(scratchL, count);
            preamp_[1].copyDynamicsFrom(preamp_[0]);
            preamp_[1].process(scratchR, count);
        }

        for (int i = 0; i < count; ++i) {
            left[i] = softClip(scratchL[i]);
            if (right != nullptr) right[i] = softClip(scratchR[i]);
        }
    }

    void updateFx() noexcept {
        const float drive = fxDrive_.load(std::memory_order_relaxed);
        const float crush = fxCrush_.load(std::memory_order_relaxed);
        const float down = fxDown_.load(std::memory_order_relaxed);
        const float tone = fxTone_.load(std::memory_order_relaxed);
        const float comp = fxComp_.load(std::memory_order_relaxed);
        fxBypassActive_ = fxBypass_.load(std::memory_order_relaxed);
        wobbleDepth_ = fxWobble_.load(std::memory_order_relaxed);
        wobbleRate_ = fxWobbleRate_.load(std::memory_order_relaxed);
        noiseAmount_ = fxNoise_.load(std::memory_order_relaxed);
        driveMode_ = fxDriveMode_.load(std::memory_order_relaxed);
        lowCut_.setCutoff(fxLowCut_.load(std::memory_order_relaxed), static_cast<float>(sampleRate_));

        // Analog preamp settings (same mapping as Lo-Fi / Vocal Prep).
        preampOnNow_ = preampOn_.load(std::memory_order_relaxed);
        const int preModel = preampModel_.load(std::memory_order_relaxed);
        const float preDrive = preampDrive_.load(std::memory_order_relaxed);
        const float preOut = preampOutDb_.load(std::memory_order_relaxed);
        for (auto& pre : preamp_) {
            pre.setModel(static_cast<vocalprep::PreModel>(std::clamp(preModel, 0, 9)));
            // Same mapping as Lo-Fi / Vocal Prep: a unity pre-gain, no extra
            // harmonics or core drive, 50% hysteresis, the drive control and
            // the output trim.
            pre.setPreGainDb(0.0);
            pre.setHarmonics(0.0, 0.0);
            pre.setTransformer(0.0);
            pre.setHysteresis(50.0);
            pre.setChar(static_cast<double>(preDrive));
            pre.setOutputDb(static_cast<double>(preOut));
            pre.setAutoGain(true);
        }
        if (preampOnNow_ && !preWasOn_) {
            for (auto& pre : preamp_) pre.reset();
        }
        preWasOn_ = preampOnNow_;

        // Analog summing stage.
        summingOnNow_ = summingOn_.load(std::memory_order_relaxed);
        summingDriveNow_ = summingDrive_.load(std::memory_order_relaxed);
        const float sumNoise = summingNoiseDb_.load(std::memory_order_relaxed);
        sumL_.setNoise(sumNoise, -140.0f);
        sumR_.setNoise(sumNoise, -140.0f);

        fxDriveGain_ = 1.0f + drive * 5.0f;
        fxDrivePost_ = 1.0f / (0.6f + 0.4f * fxDriveGain_);
        fxCrushLevels_ = crush < 0.01f ? 0.0f : std::pow(2.0f, 15.0f - crush * 12.0f);
        fxHold_ = 1 + static_cast<int>(std::lround(down * 31.0f));

        const float cutoff = 200.0f * std::pow(100.0f, clampf(tone, 0.0f, 1.0f));
        fxToneCoeff_ = 1.0f - std::exp(-2.0f * kPi * cutoff / static_cast<float>(sampleRate_));

        fxCompRatio_ = 1.0f + comp * 5.0f;
        fxCompMakeup_ = std::pow(10.0f, comp * 4.0f / 20.0f);
        fxCompAttack_ = 1.0f - std::exp(-1.0f / (0.005f * static_cast<float>(sampleRate_)));
        fxCompRelease_ = 1.0f - std::exp(-1.0f / (0.15f * static_cast<float>(sampleRate_)));

        if (fxBypassActive_ || fxCompRatio_ <= 1.001f) {
            gainReductionDb_.store(0.0f, std::memory_order_relaxed);
        }
    }

    // Wobble -> drive (Lo-Fi shaper) -> bit crush -> downsample -> tone ->
    // low cut -> vinyl noise -> compressor, per stereo pair.
    void processMasterFx(float& l, float& r) noexcept {
        if (!fxBypassActive_) wobble_.process(l, r, wobbleDepth_, wobbleRate_, sampleRate_);

        float channels[2] = {l, r};
        for (int channel = 0; channel < 2; ++channel) {
            float x = channels[channel];
            if (!fxBypassActive_) {
                if (fxDriveGain_ > 1.001f) {
                    x = lofi::shape(x * fxDriveGain_, driveMode_) * fxDrivePost_;
                }
                if (fxCrushLevels_ > 0.0f) x = std::round(x * fxCrushLevels_) / fxCrushLevels_;
                if (fxHold_ > 1) {
                    if (--holdCounter_[channel] <= 0) {
                        holdCounter_[channel] = fxHold_;
                        holdState_[channel] = x;
                    }
                    x = holdState_[channel];
                }
                lpState_[channel] += (x - lpState_[channel]) * fxToneCoeff_;
                x = lpState_[channel];
            }
            channels[channel] = x;
        }
        l = channels[0];
        r = channels[1];

        if (!fxBypassActive_) {
            lowCut_.process(l, r);
            vinyl_.process(l, r, noiseAmount_, sampleRate_);
        }

        if (fxBypassActive_ || fxCompRatio_ <= 1.001f) return;
        const float level = std::max(std::fabs(l), std::fabs(r));
        compEnv_ += (level - compEnv_) * (level > compEnv_ ? fxCompAttack_ : fxCompRelease_);
        float gain = 1.0f;
        if (compEnv_ > kCompThreshold) {
            const float over = compEnv_ / kCompThreshold;
            gain = std::pow(over, 1.0f / fxCompRatio_ - 1.0f);
        }
        l *= gain * fxCompMakeup_;
        r *= gain * fxCompMakeup_;
        gainReductionDb_.store(-20.0f * std::log10(std::max(gain, 1.0e-4f)),
                               std::memory_order_relaxed);
    }

    SampleBank bank_;
    PatternStore pattern_;

    // User sample folder: the message thread owns every bank; the audio thread
    // only holds raw pointers to generations that cannot be freed while in use
    // (a new generation is installed only when no voice is active).
    std::atomic<UserSampleBank*> pendingUserBank_{nullptr};
    std::atomic<UserSampleBank*> currentUserBank_{nullptr};
    std::atomic<std::uint64_t> installedUserGeneration_{0};
    std::uint64_t nextUserBankGeneration_ = 0;
    std::vector<std::unique_ptr<UserSampleBank>> ownedUserBanks_;

    std::array<std::array<std::atomic<float>, kNumPadParams>, kNumTotalPads> padParams_{};
    std::array<std::array<std::atomic<float>, kNumDesignParams>, kNumPads> designParams_{};
    std::atomic<int> kit_{0};
    std::atomic<float> masterDb_{0.0f};
    std::atomic<float> bpm_{120.0f};
    std::atomic<float> swing_{0.0f};
    std::atomic<int> length_{kNumSteps};
    std::atomic<float> humanize_{0.0f};
    std::atomic<bool> internalPlaying_{false};
    std::atomic<bool> restart_{false};
    std::uint32_t rng_{0x1234567u};

    // Drum bus FX.
    static constexpr float kCompThreshold = 0.25f; // -12 dBFS
    std::atomic<float> fxDrive_{0.12f};
    std::atomic<float> fxCrush_{0.0f};
    std::atomic<float> fxDown_{0.0f};
    std::atomic<float> fxTone_{0.75f};
    std::atomic<float> fxComp_{0.25f};
    std::atomic<float> fxWobble_{0.0f};
    std::atomic<float> fxWobbleRate_{0.8f};
    std::atomic<float> fxNoise_{0.0f};
    std::atomic<float> fxLowCut_{20.0f};
    std::atomic<int> fxDriveMode_{0};
    std::atomic<bool> fxBypass_{false};
    std::atomic<float> gainReductionDb_{0.0f};
    float fxDriveGain_ = 1.0f;
    float fxDrivePost_ = 1.0f;
    float fxCrushLevels_ = 0.0f;
    int fxHold_ = 1;
    float fxToneCoeff_ = 1.0f;
    float fxCompRatio_ = 1.0f;
    float fxCompMakeup_ = 1.0f;
    float fxCompAttack_ = 0.0f;
    float fxCompRelease_ = 0.0f;
    float wobbleDepth_ = 0.0f;
    float wobbleRate_ = 0.8f;
    float noiseAmount_ = 0.0f;
    int driveMode_ = 0;
    bool fxBypassActive_ = false;
    float lpState_[2]{};
    float holdState_[2]{};
    int holdCounter_[2]{};
    float compEnv_ = 0.0f;
    lofi::Wobble wobble_;
    lofi::VinylNoise vinyl_;
    lofi::LowCut lowCut_;

    // Analog summing stage (one per channel).
    analog::OutputStage sumL_;
    analog::OutputStage sumR_;
    std::atomic<bool> summingOn_{true};
    std::atomic<float> summingDrive_{0.1f};
    std::atomic<float> summingNoiseDb_{-110.0f};
    bool summingOnNow_ = true;
    float summingDriveNow_ = 0.1f;

    // Analog mic preamp (Lo-Fi / Vocal Prep models), one per channel.
    std::array<vocalprep::Preamp, 2> preamp_;
    std::array<std::vector<float>, 2> preampScratch_;
    std::array<std::vector<float>, 2> preampBypass_;
    std::array<int, 2> preampBypassPos_{0, 0};
    std::atomic<bool> preampOn_{false};
    std::atomic<int> preampModel_{1};
    std::atomic<float> preampDrive_{0.35f};
    std::atomic<float> preampOutDb_{0.0f};
    bool preampOnNow_ = false;
    bool preWasOn_ = false;
    int preampLatency_ = 0;

    std::array<Voice, kMaxVoices> voices_{};
    std::uint32_t age_ = 0;
    double sampleRate_ = 48000.0;
    float chokeDecay_ = 0.99f;
    float masterGain_ = 1.0f;

    // Sequencer state (audio thread only).
    int step_ = 0;
    double countdown_ = 0.0;
    int lastHostStep_ = -1;
    bool hostWasPlaying_ = false;
    bool internalWasPlaying_ = false;
    int lastStep_ = -1;
    bool clockRunning_ = false;

    // Per-channel feel and the look-ahead hit queue (audio thread only).
    std::array<std::atomic<float>, kNumPads> padSwing_{};
    std::array<std::atomic<float>, kNumPads> padNudgeMs_{};
    std::array<PendingHit, kMaxPendingHits> pendingHits_{};
    int numPendingHits_ = 0;
    bool stepScheduled_ = false;
};

} // namespace drumo
