#pragma once

// Vocal Prep on OPK: mic modeling -> mic preamp -> filtering -> spectral noise
// reduction -> gain staging -> resonance suppression -> vocal riding, plus the
// 23 factory programs. Smart is a policy layer over the chain, not an audio
// stage, and leads the UI.
//
// Ported from the JUCE plugin E:\VST PLUGINS\VocalPrep-vox (behavioural
// reference, no JUCE code remains). The DSP classes under src/dsp are
// JUCE-free; the noise reducer links the pinned libspecbleach copy under
// src/specbleach.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <opk/plugin.h>
#include <opk/response.h>
#include <opk/rt/ScopedNoDenormals.h>
#include <opk/rt/realtime.h>
#include <opk/scope.h>

#include "dsp/Biquad.h"
#include "dsp/Analyzer.h"
#include "dsp/Modeling/MicModel.h"
#include "dsp/NoiseReducer.h"
#include "dsp/Preamp.h"
#include "dsp/ResonanceSuppressor.h"
#include "dsp/Rider.h"
#include "dsp/SmartEngine.h"
#include "dsp/SmartSnapshotBuffer.h"
#include "dsp/Smoother.h"
#include "dsp/SpectrumTap.h"
#include "opk_params.generated.h"

namespace opk::plugins {

using vocalprep::Analyzer;
using vocalprep::Biquad;
using vocalprep::MicModel;
using vocalprep::NoiseReducer;
using vocalprep::Preamp;
using vocalprep::PreModel;
using vocalprep::ResonanceSuppressor;
using vocalprep::RideDetector;
using vocalprep::RideMode;
using vocalprep::Rider;
using vocalprep::Smoother;
using vocalprep::SmartCurrent;
using vocalprep::SmartEngine;
using vocalprep::SmartOwner;
using vocalprep::SmartSnapshot;
using vocalprep::SmartSnapshotBuffer;
using vocalprep::SpectrumTap;

class VocalPrepPlugin final : public Plugin {
  public:
    enum Param : int {
        // Gain staging
        kGain = 0,
        kPad,
        kInAuto,
        kStageTarget,
        kOutTrim,
        // Vocal riding
        kRide,
        kTarget,
        kAttack,
        kRelease,
        kRideMode,
        kRideAmount,
        kRideRange,
        kRideDetector,
        // Filtering
        kHpfOn,
        kHpfFreq,
        kHpfSlope,
        kLpfOn,
        kLpfFreq,
        kLpfSlope,
        kLoFreq,
        kLoGain,
        kLoQ,
        kMidFreq,
        kMidGain,
        kMidQ,
        kHiFreq,
        kHiGain,
        kHiQ,
        // Noise reduction
        kNr,
        kAmount,
        kFloor,
        // Mic preamp
        kPreModel,
        kPreTrafo,
        kPreHyst,
        kPreH2,
        kPreH3,
        kPreOut,
        kPreAuto,
        kPrePad,
        kPrePhase,
        kPreGain,
        kPreChar,
        kPreLowFreq,
        kPreLowGain,
        // Ported Vox surface (appended after the original 44 so saved state
        // keys stay stable)
        kNrAuto,
        kRideAuto,
        kSmart,
        kMicOn,
        kMicProfile,
        kMicPattern,
        kMicDist,
        kResOn,
        kResMode,
        kResDepth,
        kResSens,
        kResSharp,
        kResSpeed,
        kResMix,
        kResLo,
        kResHi,
        kPreToneLoF,
        kPreToneLoG,
        kPreToneHiF,
        kPreToneHiG,
        kPreEqLoG,
        kPreEqMidF,
        kPreEqMidG,
        kPreEqHiG,
        kNumParams,
    };

    static constexpr int kNumPresets = 23;

    struct PresetEntry {
        const char* id;
        float value;
    };

    struct Preset {
        const char* name;
        const PresetEntry* entries;
        int numEntries;
    };

    VocalPrepPlugin() noexcept {
        static_assert(opk::generated::kVocalPrepParams.size() == kNumParams,
                      "params.json and the Param enum are out of sync");
        opk::generated::registerVocalPrepParams(params_);
        opk::generated::registerVocalPrepMeters(meters_);

        meterInL_ = meters_.find("in.l");
        meterInR_ = meters_.find("in.r");
        meterOutL_ = meters_.find("out.l");
        meterOutR_ = meters_.find("out.r");
        meterRideGain_ = meters_.find("ride_gain");
        meterStageLevel_ = meters_.find("stage_level");
        meterNoiseFloor_ = meters_.find("noise_floor");
        meterResReduction_ = meters_.find("res_reduction");
        meterResBands_ = meters_.find("res_bands");
        for (int i = 0; i < vocalprep::ResonanceDetector::kMaxBands; ++i) {
            const std::string suffix = std::to_string(i + 1);
            meterResFreq_[static_cast<std::size_t>(i)] = meters_.find("res_f" + suffix);
            meterResCut_[static_cast<std::size_t>(i)] = meters_.find("res_c" + suffix);
        }

        for (int i = 0; i < kNumParams; ++i) {
            targets_[static_cast<std::size_t>(i)].store(params_.info(i).defaultValue,
                                                        std::memory_order_relaxed);
        }
    }

    const PluginInfo& info() const noexcept override {
        static const PluginInfo kInfo{opk::generated::kPluginName,
                                      opk::generated::kPluginVendor,
                                      opk::generated::kPluginVersion,
                                      opk::generated::kPluginUniqueId,
                                      false};
        return kInfo;
    }

    ParamRegistry& params() noexcept override { return params_; }
    MeterRegistry& meters() noexcept override { return meters_; }
    Scope* scope() noexcept override { return &scope_; }
    ResponseCurve* response() noexcept override { return &response_; }

    void prepare(const PrepareContext& context) override {
        sampleRate_ = context.sampleRate > 0.0 ? context.sampleRate : kDefaultSampleRate;
        maxBlockSize_ = std::max(1, context.maxBlockSize);

        // Push the current parameter values into the DSP *before* the stages
        // prepare, so the smoothers snap to the loaded state instead of the
        // constructor defaults.
        updateDsp();

        spectrum_.prepare(sampleRate_);
        analyzer_.prepare(sampleRate_);
        resSuppressor_.prepare(sampleRate_);
        resonanceWasOn_ = b(kResOn);

        // Rider detector lookahead: 10 ms of detector lead over the delayed
        // audio. Part of the fixed topology (applies whether or not the rider
        // is enabled), so the reported latency never jumps when Ride toggles.
        riderLookahead_ = std::max(1, static_cast<int>(std::lround(sampleRate_ * 0.010)));
        for (auto& ch : chans_) {
            ch.riderDelay.assign(static_cast<std::size_t>(riderLookahead_), 0.0f);
            ch.riderDelayPos = 0;
        }

        for (auto& ch : chans_) ch.prepare(sampleRate_, maxBlockSize_);

        // Re-derive the coefficients now that every stage knows the rate.
        updateDsp();

        rider_.prepare(sampleRate_);
        rider_.reset();

        outTrimSmoother_.set(2.0, sampleRate_);
        outTrimSmoother_.setTarget(dbToLinear(p(kOutTrim)));
        outTrimSmoother_.snapToTarget();

        // ~1 s averaging for the auto gain stage.
        stageEnv_ = 0.0;
        lastAutoGainDb_ = 0.0;
        outputEnv_ = 0.0;
        smartTime_ = 0.0;
        smartWasOn_ = b(kSmart);
        smartTogglePending_.store(false, std::memory_order_relaxed);
        resAutoLatched_.store(false, std::memory_order_relaxed);
        for (auto& flag : releasePending_) flag.store(false, std::memory_order_relaxed);
        smartEngine_.clearLatches();

        for (auto& value : meterInLinear_) value = 0.0f;
        for (auto& value : meterOutLinear_) value = 0.0f;
        for (int i = 0; i < meters_.size(); ++i) meters_.setValue(i, meters_.info(i).min);
        scope_.clear();

        // Response grid for the UI (20 Hz .. 20 kHz, log spaced).
        std::array<float, kResponsePoints> grid{};
        for (int i = 0; i < kResponsePoints; ++i) {
            const double t = static_cast<double>(i) / static_cast<double>(kResponsePoints - 1);
            responseFreqs_[static_cast<std::size_t>(i)] = 20.0 * std::pow(1000.0, t);
            grid[static_cast<std::size_t>(i)] = static_cast<float>(responseFreqs_[static_cast<std::size_t>(i)]);
        }
        response_.setFrequencyGrid(grid.data(), kResponsePoints);
        lastResponseHash_ = 0;

        // NR STFT latency + mic-model FIR delay + preamp oversampling latency
        // + rider detector lead. All are always in the path, so the reported
        // latency never changes with a stage toggle.
        latency_ = chans_[0].nr.latency() + chans_[0].mic.latencySamples() +
                   chans_[0].pre.latencyInSamples() + riderLookahead_;

        // The denoiser parameters are message-thread state: prime them once the
        // instances exist.
        applyNoiseReducerParams();
        updateResponse();
    }

    void reset() override {
        for (auto& ch : chans_) ch.reset();
        rider_.reset();
        analyzer_.reset();
        resSuppressor_.reset();
        outTrimSmoother_.snapToTarget();
        stageEnv_ = 0.0;
        lastAutoGainDb_ = 0.0;
        outputEnv_ = 0.0;
        smartTime_ = 0.0;
        smartEngine_.clearLatches();
        for (auto& value : meterInLinear_) value = 0.0f;
        for (auto& value : meterOutLinear_) value = 0.0f;
        for (int i = 0; i < meters_.size(); ++i) meters_.setValue(i, meters_.info(i).min);
        scope_.clear();
    }

    int latencySamples() const override { return latency_; }

    // ------------------------------------------------------------ programs --
    int numPrograms() const override { return kNumPresets; }

    const char* programName(int index) const override {
        return index >= 0 && index < kNumPresets ? presetsTable()[index].name : nullptr;
    }

    int currentProgram() const override { return currentProgram_; }

    void setProgram(int index) override {
        if (index < 0 || index >= kNumPresets) return;
        currentProgram_ = index;

        // Reset to the parameter defaults (the Init Unity state) first, then
        // apply the preset's deviations, so switching never leaves stale values.
        for (int i = 0; i < kNumParams; ++i) setPlain(i, params_.info(i).defaultValue);

        const Preset& preset = presetsTable()[index];
        for (int e = 0; e < preset.numEntries; ++e) {
            const ParamIndex param = params_.find(std::string_view(preset.entries[e].id));
            if (param != kInvalidParam) setPlain(param, preset.entries[e].value);
        }

        nrParamsDirty_.store(true, std::memory_order_relaxed);
        updateResponse();
    }

    // -------------------------------------------------------------- process --
    OPK_NONBLOCKING void process(const ProcessContext&, const AudioBlock& audio,
                                 std::span<const Event> events) noexcept override {
        const rt::ScopedNoDenormals noDenormals;
        if (!audio.valid()) return;

        for (const Event& event : events) {
            if (event.type == EventType::ParamValue && event.param >= 0 &&
                event.param < kNumParams) {
                targets_[static_cast<std::size_t>(event.param)].store(
                    params_.denormalise(event.param, event.value), std::memory_order_relaxed);
                if (isNoiseReducerParam(event.param))
                    nrParamsDirty_.store(true, std::memory_order_relaxed);
                noteParamWrite(event.param);
            }
        }

        // Apply pending denoiser settings here, on the single thread that owns
        // the engine, so message-thread automation never races the audio path.
        if (nrParamsDirty_.exchange(false, std::memory_order_relaxed))
            applyNoiseReducerParams();

        updateDsp();

        const int numChannels = std::min(audio.numChannels, 2);
        const int numSamples = audio.numFrames;
        if (numChannels <= 0 || numSamples <= 0) return;

        // Input analyser (channel 0, before the chain).
        spectrum_.process(audio.channels[0], numSamples);

        // Input metering + the auto-stage detector (raw input, before trim).
        const double meterTau = sampleRate_ * 0.06;
        const float blockDecay = static_cast<float>(std::exp(-static_cast<double>(numSamples) / meterTau));
        double sumSq = 0.0;

        for (int ch = 0; ch < numChannels; ++ch) {
            const float* x = audio.channels[ch];
            float inMax = 0.0f;
            int inIndex = 0;
            for (int i = 0; i < numSamples; ++i) {
                const float a = std::fabs(x[i]);
                sumSq += static_cast<double>(a) * static_cast<double>(a);
                if (a > inMax) {
                    inMax = a;
                    inIndex = i;
                }
            }

            float inLevel = meterInLinear_[static_cast<std::size_t>(ch)] * blockDecay;
            if (inMax > inLevel) {
                inLevel = inMax * static_cast<float>(
                                     std::exp(-static_cast<double>(numSamples - 1 - inIndex) / meterTau));
            }
            meterInLinear_[static_cast<std::size_t>(ch)] = inLevel;
            meters_.setValue(ch == 0 ? meterInL_ : meterInR_, linearToDb(inLevel));
        }

        const double meanSq = sumSq / (static_cast<double>(numSamples) * static_cast<double>(numChannels));
        const double stageK = 1.0 - std::exp(-static_cast<double>(numSamples) / sampleRate_);
        stageEnv_ += (meanSq - stageEnv_) * stageK;

        // One level calculation, shared by the UI meter and the auto stage.
        const double stageLevel = 10.0 * std::log10(std::max(stageEnv_, 1.0e-12));
        meters_.setValue(meterStageLevel_, static_cast<float>(stageLevel));

        // The trim is applied at the gain stage, after the front end and the
        // cleanup. The detector still reads the raw input, so the stage keeps
        // its input-referenced meaning.
        updateGainStaging(stageLevel);

        // Chain: channel 0 first, then share the preamp's auto-gain state with
        // channel 1 so the makeup gain is identical (no stereo image drift).
        chans_[0].process(audio.channels[0], numSamples);
        if (numChannels > 1) {
            chans_[1].pre.copyDynamicsFrom(chans_[0].pre);
            chans_[1].process(audio.channels[1], numSamples);
        }

        float* left = audio.channels[0];
        float* right = numChannels > 1 ? audio.channels[1] : nullptr;

        // Resonance stage: the analyzer tracks narrow peaks on the signal
        // leaving the preamp and the suppressor applies up to 12 shared
        // peaking cuts. Zero latency (same block, no lookahead), so PDC is
        // unchanged. Capture also runs with ResOn off so the UI can analyze
        // the take without engaging the cuts.
        {
            const bool resOn = b(kResOn);
            const bool staticMode = p(kResMode) >= 0.5f;
            const bool capturing = analyzer_.isStaticCapturing();
            const bool smartOn = b(kSmart);

            if (resOn != resonanceWasOn_) {
                resonanceWasOn_ = resOn;
                // While Smart listens the analyzer keeps its noise floor
                // across a ResOn toggle; only the suppressor is reset.
                if (!smartOn) analyzer_.reset();
                resSuppressor_.reset();
            }

            if (resOn || capturing || smartOn) {
                analyzer_.setResonanceSettings(p(kResSens), p(kResLo), p(kResHi));
                analyzer_.analyze(left, right, numSamples);
            }

            if (resOn) {
                if (staticMode) {
                    vocalprep::StaticBand held[vocalprep::StaticResonance::kMaxBands];
                    const int numHeld =
                        analyzer_.fetchHeldBands(held, vocalprep::StaticResonance::kMaxBands);

                    vocalprep::ResonanceBand bands[vocalprep::StaticResonance::kMaxBands];
                    for (int i = 0; i < numHeld; ++i)
                        bands[i] = {held[i].freqHz, held[i].strength * 12.0f, true};

                    // Held bands are already analyzed peaks: ResSens must not
                    // gate them again.
                    resSuppressor_.setBands(bands, numHeld, p(kResDepth), 0.0f, p(kResSharp),
                                            p(kResSpeed), p(kResMix));
                } else {
                    const auto resSnapshot = analyzer_.snapshot();
                    resSuppressor_.setBands(resSnapshot.resonances, resSnapshot.numResonances,
                                            p(kResDepth), p(kResSens), p(kResSharp),
                                            p(kResSpeed), p(kResMix));
                }
                resSuppressor_.process(left, right, numSamples);
            }

            int count = 0;
            float maxCut = 0.0f;
            for (int i = 0; i < vocalprep::ResonanceDetector::kMaxBands; ++i) {
                const float cut = resOn ? resSuppressor_.bandReductionDb(i) : 0.0f;
                if (cut > 0.01f) {
                    ++count;
                    maxCut = std::max(maxCut, cut);
                }
            }
            for (int i = 0; i < vocalprep::ResonanceDetector::kMaxBands; ++i) {
                const float cut = resOn ? resSuppressor_.bandReductionDb(i) : 0.0f;
                meters_.setValue(meterResFreq_[static_cast<std::size_t>(i)],
                                 resSuppressor_.bandFreqHz(i));
                meters_.setValue(meterResCut_[static_cast<std::size_t>(i)], -cut);
            }
            meters_.setValue(meterResBands_, static_cast<float>(count));
            meters_.setValue(meterResReduction_, -maxCut);
        }

        // Vocal riding - one linked gain for every channel, driven by the
        // loudest channel. The detector runs `riderLookahead_` samples AHEAD of
        // the audio (the audio is delayed through a ring buffer, latency
        // compensated), so the gain is settled when an onset arrives.

        if (!chans_[0].riderDelay.empty()) {
            const int lookahead = std::min(std::max(1, riderLookahead_),
                                          static_cast<int>(chans_[0].riderDelay.size()));
            int& pos = chans_[0].riderDelayPos;
            const bool linked = right != nullptr;
            const bool riding = rider_.enabled();

            for (int i = 0; i < numSamples; ++i) {
                float level = std::fabs(left[i]);
                if (linked) level = std::max(level, std::fabs(right[i]));

                const float g = riding ? rider_.gainForLevel(level) : 1.0f;

                float& slot0 = chans_[0].riderDelay[static_cast<std::size_t>(pos)];
                const float d0 = slot0;
                slot0 = left[i];
                left[i] = d0 * g;

                if (linked) {
                    float& slot1 = chans_[1].riderDelay[static_cast<std::size_t>(pos)];
                    const float d1 = slot1;
                    slot1 = right[i];
                    right[i] = d1 * g;
                }

                pos = pos + 1 == lookahead ? 0 : pos + 1;
            }
            chans_[0].riderDelayPos = pos;
        }

        // Final output trim (shared, so the stereo balance is untouched).
        for (int i = 0; i < numSamples; ++i) {
            const float g = outTrimSmoother_.tick();
            left[i] *= g;
            if (right != nullptr) right[i] *= g;
        }

        // Output metering + scope.
        double outSumSq = 0.0;
        for (int ch = 0; ch < numChannels; ++ch) {
            const float* x = audio.channels[ch];
            float outMax = 0.0f;
            int outIndex = 0;
            for (int i = 0; i < numSamples; ++i) {
                const float a = std::fabs(x[i]);
                outSumSq += static_cast<double>(x[i]) * static_cast<double>(x[i]);
                if (a > outMax) {
                    outMax = a;
                    outIndex = i;
                }
            }

            float outLevel = meterOutLinear_[static_cast<std::size_t>(ch)] * blockDecay;
            if (outMax > outLevel) {
                outLevel = outMax * static_cast<float>(
                                       std::exp(-static_cast<double>(numSamples - 1 - outIndex) / meterTau));
            }
            meterOutLinear_[static_cast<std::size_t>(ch)] = outLevel;
            meters_.setValue(ch == 0 ? meterOutL_ : meterOutR_, linearToDb(outLevel));
        }

        for (int i = 0; i < numSamples; ++i) {
            scope_.write(left[i], right != nullptr ? right[i] : left[i]);
        }

        // Any channels beyond the supported stereo layout stay silent.
        for (int ch = numChannels; ch < audio.numChannels; ++ch) {
            std::fill(audio.channels[ch], audio.channels[ch] + numSamples, 0.0f);
        }

        const float riderGain = rider_.currentGain();
        meters_.setValue(meterRideGain_,
                         20.0f * std::log10(std::max(1.0e-4f, riderGain)));

        // Noise floor near the loudest band (minimum tracker from SpectrumTap).
        int loudest = 0;
        float best = -1.0e9f;
        for (int band = 0; band < SpectrumTap::kNumBands; ++band) {
            const float db = spectrum_.bandDb(band);
            if (db > best) {
                best = db;
                loudest = band;
            }
        }
        meters_.setValue(meterNoiseFloor_, spectrum_.floorDb(loudest));

        // ~1 s averaged output level for the Smart rider decision, then the
        // decision engine (cadence, deadband and silence hold live inside
        // SmartEngine::update).
        const double outMeanSq =
            outSumSq / (static_cast<double>(numSamples) * static_cast<double>(numChannels));
        outputEnv_ += (outMeanSq - outputEnv_) * stageK;
        lastOutputLevelDb_ =
            static_cast<float>(10.0 * std::log10(std::max(outputEnv_, 1.0e-12)));
        lastStageLevelDb_ = static_cast<float>(stageLevel);

        smartTime_ += static_cast<double>(numSamples) / sampleRate_;
        smartTick(smartTime_);
    }

    void paramChanged(ParamIndex index, float plainValue) noexcept override {
        if (index < 0 || index >= kNumParams) return;
        targets_[static_cast<std::size_t>(index)].store(plainValue, std::memory_order_relaxed);
        // The denoiser engine is only touched from the audio thread (or from
        // prepare): just flag the change here.
        if (isNoiseReducerParam(index)) nrParamsDirty_.store(true, std::memory_order_relaxed);
        noteParamWrite(index);
    }

    // Shared by paramChanged (UI/host writes) and process (ParamValue events):
    // Smart's master edge and ownership releases see every external write.
    void noteParamWrite(int index) noexcept {
        // Smart master switch: the edge is handled at the next process tick.
        if (index == kSmart) {
            smartTogglePending_.store(true, std::memory_order_relaxed);
            return;
        }

        // A user/host write to an auto or an owned parameter releases that
        // auto (the written value sticks).
        int ownerIndex = -1;
        switch (index) {
            case kGain:
            case kInAuto: ownerIndex = static_cast<int>(SmartOwner::gain); break;
            case kAmount:
            case kNrAuto: ownerIndex = static_cast<int>(SmartOwner::nr); break;
            case kResDepth: ownerIndex = static_cast<int>(SmartOwner::resonance); break;
            case kTarget:
            case kRideAuto: ownerIndex = static_cast<int>(SmartOwner::rider); break;
            default: break;
        }
        if (ownerIndex >= 0) {
            releasePending_[static_cast<std::size_t>(ownerIndex)].store(true,
                                                                      std::memory_order_relaxed);
            if (ownerIndex == static_cast<int>(SmartOwner::resonance))
                resAutoLatched_.store(false, std::memory_order_relaxed);
        }
    }

    float paramValue(ParamIndex index) const noexcept override {
        if (index < 0 || index >= kNumParams) return 0.0f;
        return targets_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed);
    }

    void saveState(StateWriter& writer) const override {
        writer.writeU32(static_cast<std::uint32_t>(kNumParams));
        for (int i = 0; i < kNumParams; ++i) {
            writer.writeU64(params_.stableId(i));
            writer.writeF32(params_.normalise(
                i, targets_[static_cast<std::size_t>(i)].load(std::memory_order_relaxed)));
        }
        // The active program is restored with the parameters.
        writer.writeU32(static_cast<std::uint32_t>(currentProgram_));

        // Non-parameter state: held resonance bands and the implicit
        // resonance auto ownership.
        const int numHeld = analyzer_.numHeldBands();
        writer.writeU32(static_cast<std::uint32_t>(numHeld));
        for (int i = 0; i < numHeld; ++i) {
            const vocalprep::StaticBand band = analyzer_.heldBand(i);
            writer.writeF32(band.freqHz);
            writer.writeF32(band.strength);
        }
        writer.writeU32(resAutoLatched_.load(std::memory_order_relaxed) ? 1u : 0u);
    }

    bool loadState(StateReader& reader) override {
        std::uint32_t count = 0;
        if (!reader.readU32(count)) return false;
        if (count > static_cast<std::uint32_t>(kMaxParams)) return false;
        for (std::uint32_t n = 0; n < count; ++n) {
            std::uint64_t id = 0;
            float normalised = 0.0f;
            if (!reader.readU64(id) || !reader.readF32(normalised)) return false;
            const ParamIndex index = params_.find(id);
            if (index != kInvalidParam) {
                targets_[static_cast<std::size_t>(index)].store(
                    params_.denormalise(index, normalised), std::memory_order_relaxed);
            }
        }
        std::uint32_t program = 0;
        if (reader.remaining() >= sizeof(std::uint32_t) && reader.readU32(program)) {
            currentProgram_ = std::clamp(static_cast<int>(program), 0, kNumPresets - 1);
        }

        // Optional tail (older states end here): held resonance bands + the
        // implicit resonance auto flag.
        std::uint32_t numHeld = 0;
        if (reader.remaining() >= sizeof(std::uint32_t) && reader.readU32(numHeld)) {
            numHeld = std::min<std::uint32_t>(numHeld,
                                             static_cast<std::uint32_t>(vocalprep::StaticResonance::kMaxBands));
            vocalprep::StaticBand bands[vocalprep::StaticResonance::kMaxBands];
            int heldCount = 0;
            for (std::uint32_t i = 0; i < numHeld; ++i) {
                float freq = 0.0f;
                float strength = 0.0f;
                if (!reader.readF32(freq) || !reader.readF32(strength)) break;
                if (freq <= 0.0f) continue;
                bands[heldCount++] = {freq, std::clamp(strength, 0.0f, 1.0f)};
            }
            analyzer_.setHeldBands(bands, count);
        }
        std::uint32_t resAuto = 0;
        resAutoLatched_.store(reader.remaining() >= sizeof(std::uint32_t) && reader.readU32(resAuto) &&
                                  resAuto != 0,
                              std::memory_order_relaxed);

        // A load is not a user action: no auto is released, no one-shot runs.
        smartWasOn_ = b(kSmart);
        smartTogglePending_.store(false, std::memory_order_relaxed);
        for (auto& flag : releasePending_) flag.store(false, std::memory_order_relaxed);
        smartEngine_.clearLatches();

        nrParamsDirty_.store(true, std::memory_order_relaxed);
        updateResponse();
        return true;
    }

    // Message-thread commands from the surface buttons. The Smart commands
    // are queued: the decision engine runs on the audio thread.
    std::string uiAction(std::string_view actionId, std::string_view) override {
        if (actionId == "resonance.analyze") {
            if (analyzer_.isStaticCapturing()) analyzer_.stopStaticCapture();
            else analyzer_.startStaticCapture();
            return "{}";
        }
        if (actionId == "resonance.apply") {
            analyzer_.stopStaticCapture();
            analyzer_.applyStaticBands();
            setPlain(kResMode, 1.0f); // Static: the held bands do the cutting
            return "{}";
        }
        if (actionId == "resonance.clear") {
            analyzer_.stopStaticCapture();
            analyzer_.clearStaticBands();
            setPlain(kResMode, 0.0f); // back to adaptive tracking
            return "{}";
        }
        if (actionId == "smart.analyze") {
            smartCommandPending_.store(1, std::memory_order_relaxed);
            return "{}";
        }
        if (actionId == "smart.resmart") {
            smartCommandPending_.store(2, std::memory_order_relaxed);
            return "{}";
        }
        return {};
    }

    // --------------------------------------------------------------- presets --
    // Deterministic factory programs applied on top of the parameter defaults.
    static const Preset* presets(int& count) noexcept {
        static const PresetEntry cleanVocalEntries[] = {
            {"out_trim", -0.3f}, {"hpf_freq", 90.0f}, {"lo_freq", 100.0f}, {"lo_gain", -3.0f},
            {"amount", 40.0f}, {"pre_gain", 2.0f}, {"pre_char", 15.0f},
        };
        static const PresetEntry popLeadEntries[] = {
            {"out_trim", -0.5f}, {"hpf_freq", 100.0f}, {"hpf_slope", 1.0f}, {"lo_freq", 110.0f},
            {"lo_gain", -5.0f}, {"lo_q", 0.8f}, {"mid_freq", 900.0f}, {"mid_gain", 2.0f},
            {"mid_q", 1.2f}, {"hi_freq", 11000.0f}, {"hi_gain", 3.0f}, {"amount", 55.0f},
            {"pre_gain", 6.0f}, {"pre_char", 45.0f}, {"pre_trafo", 20.0f}, {"pre_h2", 10.0f},
        };
        static const PresetEntry popDoubleEntries[] = {
            {"out_trim", -1.0f}, {"hpf_freq", 110.0f}, {"hpf_slope", 1.0f}, {"lo_freq", 120.0f},
            {"lo_gain", -6.0f}, {"mid_freq", 2000.0f}, {"mid_gain", 3.0f}, {"hi_freq", 12000.0f},
            {"hi_gain", 4.0f}, {"amount", 50.0f}, {"pre_gain", 4.0f}, {"pre_char", 35.0f},
        };
        static const PresetEntry rapLeadEntries[] = {
            {"out_trim", -1.8f}, {"target", -16.0f}, {"hpf_freq", 80.0f}, {"lo_freq", 70.0f},
            {"lo_gain", 1.0f}, {"mid_freq", 500.0f}, {"mid_gain", 1.0f}, {"hi_freq", 9000.0f},
            {"hi_gain", 2.0f}, {"amount", 45.0f}, {"pre_model", 2.0f}, {"pre_char", 50.0f},
            {"pre_trafo", 35.0f}, {"pre_h3", 10.0f},
        };
        static const PresetEntry trapEntries[] = {
            {"out_trim", -0.4f}, {"hpf_freq", 120.0f}, {"hpf_slope", 1.0f}, {"lo_freq", 120.0f},
            {"lo_gain", -4.0f}, {"mid_freq", 700.0f}, {"mid_gain", -2.0f}, {"mid_q", 1.2f},
            {"hi_freq", 13000.0f}, {"hi_gain", 5.0f}, {"amount", 55.0f}, {"pre_model", 3.0f},
            {"pre_char", 40.0f},
        };
        static const PresetEntry rnbEntries[] = {
            {"out_trim", 2.5f}, {"target", -20.0f}, {"release", 350.0f}, {"hpf_freq", 70.0f},
            {"lo_freq", 90.0f}, {"lo_gain", -2.0f}, {"mid_freq", 600.0f}, {"mid_gain", -1.0f},
            {"hi_freq", 9000.0f}, {"hi_gain", 3.0f}, {"amount", 40.0f}, {"pre_char", 25.0f},
            {"pre_trafo", 15.0f}, {"pre_h2", 8.0f},
        };
        static const PresetEntry indieFolkEntries[] = {
            {"out_trim", 1.8f}, {"target", -20.0f}, {"release", 300.0f}, {"hpf_freq", 90.0f},
            {"lo_freq", 100.0f}, {"lo_gain", -4.0f}, {"mid_freq", 1600.0f}, {"mid_gain", 1.5f},
            {"hi_freq", 11000.0f}, {"hi_gain", 1.5f}, {"amount", 35.0f}, {"pre_model", 0.0f},
            {"pre_char", 15.0f},
        };
        static const PresetEntry acousticEntries[] = {
            {"out_trim", 1.6f}, {"target", -20.0f}, {"attack", 8.0f}, {"release", 350.0f},
            {"hpf_freq", 80.0f}, {"lo_freq", 90.0f}, {"lo_gain", -3.0f}, {"mid_freq", 2500.0f},
            {"mid_gain", 1.0f}, {"hi_freq", 12000.0f}, {"hi_gain", 2.0f}, {"amount", 35.0f},
            {"pre_model", 0.0f}, {"pre_char", 10.0f},
        };
        static const PresetEntry rockLeadEntries[] = {
            {"out_trim", -1.6f}, {"target", -16.0f}, {"hpf_freq", 100.0f}, {"lo_freq", 110.0f},
            {"lo_gain", -5.0f}, {"mid_freq", 1200.0f}, {"mid_gain", 3.0f}, {"mid_q", 1.1f},
            {"hi_freq", 10000.0f}, {"hi_gain", 2.0f}, {"amount", 45.0f}, {"pre_model", 2.0f},
            {"pre_char", 55.0f}, {"pre_trafo", 40.0f}, {"pre_h3", 15.0f},
        };
        static const PresetEntry screamEntries[] = {
            {"out_trim", -2.1f}, {"target", -16.0f}, {"ride_range", 18.0f}, {"hpf_freq", 140.0f},
            {"hpf_slope", 1.0f}, {"lo_freq", 140.0f}, {"lo_gain", -8.0f}, {"mid_freq", 1500.0f},
            {"mid_gain", 4.0f}, {"mid_q", 0.9f}, {"hi_freq", 10000.0f}, {"hi_gain", 3.0f},
            {"amount", 40.0f}, {"pre_model", 2.0f}, {"pre_gain", 2.0f}, {"pre_char", 70.0f},
            {"pre_trafo", 55.0f}, {"pre_h3", 25.0f},
        };
        static const PresetEntry metalCleanEntries[] = {
            {"out_trim", -0.7f}, {"hpf_freq", 120.0f}, {"hpf_slope", 1.0f}, {"lo_freq", 110.0f},
            {"lo_gain", -7.0f}, {"mid_freq", 2000.0f}, {"mid_gain", 2.0f}, {"hi_freq", 11000.0f},
            {"hi_gain", 4.0f}, {"amount", 45.0f}, {"pre_model", 0.0f}, {"pre_gain", 2.0f},
            {"pre_char", 20.0f},
        };
        static const PresetEntry podcastEntries[] = {
            {"out_trim", 2.5f}, {"target", -20.0f}, {"release", 500.0f}, {"ride_range", 15.0f},
            {"hpf_freq", 90.0f}, {"hpf_slope", 1.0f}, {"lo_freq", 110.0f}, {"lo_gain", -6.0f},
            {"mid_freq", 500.0f}, {"mid_gain", 2.0f}, {"mid_q", 0.8f}, {"hi_freq", 8000.0f},
            {"hi_gain", 1.0f}, {"amount", 50.0f}, {"pre_char", 20.0f},
        };
        static const PresetEntry broadcastEntries[] = {
            {"target", -19.0f}, {"release", 450.0f}, {"out_trim", 1.0f}, {"hpf_freq", 100.0f},
            {"hpf_slope", 1.0f}, {"lo_freq", 120.0f}, {"lo_gain", -5.0f}, {"mid_freq", 700.0f},
            {"mid_gain", 2.0f}, {"hi_freq", 9000.0f}, {"hi_gain", 1.5f}, {"amount", 50.0f},
            {"pre_model", 2.0f}, {"pre_char", 35.0f}, {"pre_trafo", 25.0f},
        };
        static const PresetEntry audiobookEntries[] = {
            {"out_trim", 1.8f}, {"in_auto", 1.0f}, {"stage_target", -18.0f}, {"target", -20.0f},
            {"release", 600.0f}, {"hpf_freq", 85.0f}, {"lo_freq", 100.0f}, {"lo_gain", -5.0f},
            {"mid_freq", 600.0f}, {"mid_gain", 1.5f}, {"hi_freq", 9000.0f}, {"hi_gain", 1.0f},
            {"amount", 60.0f}, {"floor", 5.0f}, {"pre_model", 0.0f}, {"pre_char", 10.0f},
        };
        static const PresetEntry voiceMemoEntries[] = {
            {"out_trim", 0.9f}, {"target", -18.0f}, {"ride_range", 20.0f}, {"hpf_freq", 150.0f},
            {"hpf_slope", 1.0f}, {"lo_freq", 150.0f}, {"lo_gain", -10.0f}, {"mid_freq", 400.0f},
            {"mid_gain", -1.0f}, {"hi_freq", 9000.0f}, {"hi_gain", 2.0f}, {"amount", 85.0f},
            {"floor", 12.0f}, {"pre_model", 0.0f}, {"pre_char", 0.0f},
        };
        static const PresetEntry asmrEntries[] = {
            {"out_trim", 3.7f}, {"target", -22.0f}, {"attack", 15.0f}, {"release", 700.0f},
            {"hpf_freq", 120.0f}, {"lo_freq", 130.0f}, {"lo_gain", -8.0f}, {"mid_freq", 1800.0f},
            {"mid_gain", 2.0f}, {"hi_freq", 12000.0f}, {"hi_gain", 5.0f}, {"amount", 75.0f},
            {"floor", 8.0f}, {"pre_model", 0.0f}, {"pre_char", 5.0f},
        };
        static const PresetEntry choirEntries[] = {
            {"out_trim", -1.6f}, {"target", -20.0f}, {"ride_amount", 60.0f}, {"ride_range", 10.0f},
            {"hpf_freq", 60.0f}, {"lo_freq", 90.0f}, {"lo_gain", -3.0f}, {"mid_freq", 1000.0f},
            {"mid_gain", 1.0f}, {"hi_freq", 10000.0f}, {"hi_gain", 2.0f}, {"amount", 30.0f},
            {"pre_model", 0.0f}, {"pre_char", 10.0f},
        };
        static const PresetEntry ribbonEntries[] = {
            {"out_trim", 2.8f}, {"target", -20.0f}, {"hpf_freq", 60.0f}, {"lo_freq", 120.0f},
            {"lo_gain", 2.0f}, {"lo_q", 0.6f}, {"mid_freq", 600.0f}, {"mid_gain", -2.0f},
            {"hi_freq", 8000.0f}, {"hi_gain", -3.0f}, {"amount", 35.0f}, {"pre_char", 60.0f},
            {"pre_trafo", 60.0f}, {"pre_h2", 25.0f}, {"pre_hyst", 60.0f},
            {"pre_low_freq", 160.0f}, {"pre_low_gain", 2.0f},
        };
        static const PresetEntry telephoneEntries[] = {
            {"out_trim", 0.4f}, {"hpf_freq", 300.0f}, {"hpf_slope", 2.0f}, {"lpf_on", 1.0f},
            {"lpf_freq", 4000.0f}, {"lpf_slope", 1.0f}, {"lo_freq", 150.0f}, {"lo_gain", -8.0f},
            {"mid_freq", 1500.0f}, {"mid_gain", 5.0f}, {"mid_q", 1.4f}, {"hi_freq", 8000.0f},
            {"hi_gain", -6.0f}, {"amount", 30.0f}, {"pre_model", 2.0f}, {"pre_char", 80.0f},
            {"pre_trafo", 70.0f}, {"pre_h3", 20.0f},
        };

        static const PresetEntry smartVocalEntries[] = {
            {"smart", 1.0f}, {"in_auto", 1.0f}, {"nr_auto", 1.0f}, {"ride_auto", 1.0f},
            {"res_on", 1.0f}, {"res_mode", 0.0f}, {"res_depth", 9.0f}, {"res_sens", 6.0f},
            {"res_mix", 100.0f},
        };
        static const PresetEntry smoothVoxEntries[] = {
            {"res_on", 1.0f}, {"res_depth", 6.0f}, {"res_sens", 8.0f}, {"res_sharp", 4.0f},
            {"res_speed", 40.0f}, {"pre_model", 1.0f},
        };
        static const PresetEntry tameHarshEntries[] = {
            {"res_on", 1.0f}, {"res_depth", 10.0f}, {"res_sens", 4.0f}, {"res_sharp", 8.0f},
            {"res_speed", 70.0f}, {"mid_freq", 3000.0f}, {"mid_gain", -3.0f}, {"hi_gain", -2.0f},
        };

#define OPK_VP_PRESET(presetName, entries)                                                     \
    { presetName, entries, static_cast<int>(sizeof(entries) / sizeof(entries[0])) }

        static const Preset table[kNumPresets] = {
            {"Init Unity", nullptr, 0},
            OPK_VP_PRESET("Clean Vocal", cleanVocalEntries),
            OPK_VP_PRESET("Modern Pop Lead", popLeadEntries),
            OPK_VP_PRESET("Pop Double", popDoubleEntries),
            OPK_VP_PRESET("Rap Lead", rapLeadEntries),
            OPK_VP_PRESET("Trap Vocal", trapEntries),
            OPK_VP_PRESET("R&B Silky", rnbEntries),
            OPK_VP_PRESET("Indie Folk", indieFolkEntries),
            OPK_VP_PRESET("Acoustic Ballad", acousticEntries),
            OPK_VP_PRESET("Rock Lead", rockLeadEntries),
            OPK_VP_PRESET("Rock Scream", screamEntries),
            OPK_VP_PRESET("Metal Clean", metalCleanEntries),
            OPK_VP_PRESET("Podcast Voice", podcastEntries),
            OPK_VP_PRESET("Broadcast VO", broadcastEntries),
            OPK_VP_PRESET("Audiobook", audiobookEntries),
            OPK_VP_PRESET("Voice Memo Cleanup", voiceMemoEntries),
            OPK_VP_PRESET("ASMR Whisper", asmrEntries),
            OPK_VP_PRESET("Choir Ensemble", choirEntries),
            OPK_VP_PRESET("Vintage Ribbon", ribbonEntries),
            OPK_VP_PRESET("Lo-Fi Telephone", telephoneEntries),
            OPK_VP_PRESET("Smart Vocal", smartVocalEntries),
            OPK_VP_PRESET("Smooth Vox", smoothVoxEntries),
            OPK_VP_PRESET("Tame Harsh", tameHarshEntries),
        };
#undef OPK_VP_PRESET

        count = kNumPresets;
        return table;
    }

  private:
    static constexpr int kResponsePoints = 48;

    // Butterworth section Qs for 1..4 cascaded biquads (12/24/36/48 dB/oct).
    static constexpr double kButterQ[4][4] = {
        {0.70710678, 0.0, 0.0, 0.0},
        {0.54119610, 1.30656296, 0.0, 0.0},
        {0.51763809, 0.70710678, 1.93185165, 0.0},
        {0.50979558, 0.60134489, 0.89997622, 2.56291545},
    };

    // Preamp tone/EQ choice points (index -> Hz).
    static constexpr double k610LowHz[3] = {70.0, 100.0, 200.0};
    static constexpr double k610HighHz[3] = {4500.0, 7000.0, 10000.0};
    static constexpr double k1073MidHz[6] = {360.0, 700.0, 1600.0, 3200.0, 4800.0, 7200.0};

    struct Channel {
        Smoother gainSmoother;
        Biquad hpStage[4], lpStage[4]; // cascaded Butterworth sections
        Biquad lo, mid, hi;
        NoiseReducer nr;
        MicModel mic;
        Preamp pre;

        // Rider detector lookahead: the audio is delayed through this ring
        // while the shared detector runs ahead of it.
        std::vector<float> riderDelay;
        int riderDelayPos = 0;

        void prepare(double sr, int maxBlockSize) {
            gainSmoother.set(2.0, sr);
            gainSmoother.reset(1.0f);
            gainSmoother.snapToTarget();

            for (auto& h : hpStage) {
                h.setSampleRate(sr);
                h.reset();
            }
            for (auto& l : lpStage) {
                l.setSampleRate(sr);
                l.reset();
            }

            lo.setSampleRate(sr);
            mid.setSampleRate(sr);
            hi.setSampleRate(sr);
            lo.reset();
            mid.reset();
            hi.reset();

            nr.prepare(sr);
            mic.prepare(sr);
            pre.prepare(sr, maxBlockSize);
        }

        void reset() {
            gainSmoother.snapToTarget();
            for (auto& h : hpStage) h.reset();
            for (auto& l : lpStage) l.reset();
            lo.reset();
            mid.reset();
            hi.reset();
            nr.reset();
            mic.reset();
            pre.reset();
            std::fill(riderDelay.begin(), riderDelay.end(), 0.0f);
            riderDelayPos = 0;
        }

        // Natural vocal order: front end (mic, preamp), cleanup (filter,
        // noise), staging (gain). The rider runs after this, linked across
        // channels, so it lives in the plugin.
        void process(float* x, int n) {
            // 1. Mic modeling (the stage always pays its FIR delay).
            mic.process(x, n);

            // 2. Mic preamp (4x oversampled).
            pre.process(x, n);

            // 3. Filtering - high-pass -> 3 bells -> low-pass.
            for (auto& h : hpStage) h.process(x, n);
            lo.process(x, n);
            mid.process(x, n);
            hi.process(x, n);
            for (auto& l : lpStage) l.process(x, n);

            // 4. Noise reduction.
            nr.process(x, n);

            // 5. Gain staging (per-sample smoothing; block-size independent).
            for (int i = 0; i < n; ++i) x[i] *= gainSmoother.tick();
        }
    };

    static float dbToLinear(double db) { return static_cast<float>(std::pow(10.0, db / 20.0)); }
    static float linearToDb(float value) {
        return 20.0f * std::log10(std::max(value, 1.0e-6f));
    }

    static const Preset* presetsTable() noexcept {
        int count = 0;
        return presets(count);
    }

    float p(int index) const noexcept {
        return targets_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed);
    }
    bool b(int index) const noexcept { return p(index) >= 0.5f; }

    void setPlain(int index, float value) noexcept {
        if (index < 0 || index >= kNumParams) return;
        targets_[static_cast<std::size_t>(index)].store(value, std::memory_order_relaxed);
    }

    void updateDsp() noexcept {
        const bool hpOn = b(kHpfOn);
        const bool lpOn = b(kLpfOn);
        const int hpSlope = std::clamp(static_cast<int>(std::lround(p(kHpfSlope))), 0, 3);
        const int lpSlope = std::clamp(static_cast<int>(std::lround(p(kLpfSlope))), 0, 3);

        // Keep every cutoff below Nyquist (matters at 32/44.1 kHz and below).
        const double maxFreq = sampleRate_ * 0.45;
        const double hpFreq = std::min(static_cast<double>(p(kHpfFreq)), maxFreq);
        const double lpFreq = std::min(static_cast<double>(p(kLpfFreq)), maxFreq);
        const double hiFreq = std::min(static_cast<double>(p(kHiFreq)), maxFreq);

        for (auto& ch : chans_) {
            // Butterworth HPF/LPF cascades, slope = 1..4 biquads.
            for (int s = 0; s < 4; ++s) {
                if (hpOn && s <= hpSlope)
                    ch.hpStage[s].setHighPass(hpFreq, kButterQ[hpSlope][s]);
                else
                    ch.hpStage[s].setIdentity();

                if (lpOn && s <= lpSlope)
                    ch.lpStage[s].setLowPass(lpFreq, kButterQ[lpSlope][s]);
                else
                    ch.lpStage[s].setIdentity();
            }

            ch.lo.setPeaking(p(kLoFreq), p(kLoQ), p(kLoGain));
            ch.mid.setPeaking(p(kMidFreq), p(kMidQ), p(kMidGain));
            ch.hi.setPeaking(hiFreq, p(kHiQ), p(kHiGain));

            ch.pre.setModel(static_cast<PreModel>(std::clamp(
                static_cast<int>(std::lround(p(kPreModel))), 0, 9)));
            ch.pre.setHarmonics(p(kPreH2), p(kPreH3));
            ch.pre.setTransformer(p(kPreTrafo));
            ch.pre.setHysteresis(p(kPreHyst));
            ch.pre.setOutputDb(p(kPreOut));
            ch.pre.setAutoGain(b(kPreAuto));
            ch.pre.setPad(b(kPrePad));
            ch.pre.setPhase(b(kPrePhase));
            ch.pre.setPreGainDb(p(kPreGain));
            // The JUCE processor passes the 0..100 percent straight into
            // setChar(), which clamps to 0..1: preserved for fidelity.
            ch.pre.setChar(p(kPreChar));
            ch.pre.setLowShelf(p(kPreLowFreq), p(kPreLowGain));

            const int toneLoF = std::clamp(static_cast<int>(std::lround(p(kPreToneLoF))), 0, 2);
            const int toneHiF = std::clamp(static_cast<int>(std::lround(p(kPreToneHiF))), 0, 2);
            const int eqMidF = std::clamp(static_cast<int>(std::lround(p(kPreEqMidF))), 0, 5);
            ch.pre.setTone610(k610LowHz[toneLoF], p(kPreToneLoG), k610HighHz[toneHiF],
                              p(kPreToneHiG));
            ch.pre.setEq1073(k1073MidHz[eqMidF], p(kPreEqLoG), p(kPreEqMidG), p(kPreEqHiG));

            ch.mic.setEnabled(b(kMicOn));
            ch.mic.setProfile(std::clamp(static_cast<int>(std::lround(p(kMicProfile))), 0,
                                        MicModel::numProfiles() - 1));
            ch.mic.setPattern(p(kMicPattern));
            ch.mic.setDistanceCm(p(kMicDist));
        }

        // Vocal rider (one linked instance for both channels).
        rider_.setEnabled(b(kRide));
        rider_.setTarget(p(kTarget));
        rider_.setAttack(p(kAttack));
        rider_.setRelease(p(kRelease));
        rider_.setAmount(p(kRideAmount));
        rider_.setRange(p(kRideRange));

        const int rideMode = std::clamp(static_cast<int>(std::lround(p(kRideMode))), 0, 2);
        rider_.setMode(rideMode == 1 ? RideMode::both : rideMode == 2 ? RideMode::up
                                                                     : RideMode::down);

        const int rideDetector = std::clamp(static_cast<int>(std::lround(p(kRideDetector))), 0, 1);
        rider_.setDetector(rideDetector == 1 ? RideDetector::rms : RideDetector::peak);

        updateResponse();
    }

    void updateGainStaging(double levelDb) noexcept {
        double gainDb;

        if (b(kInAuto)) {
            // Auto stage: trim the averaged input to the target, capped at
            // +/-24 dB. Below -60 dBFS the stage is held, not boosted, so gaps
            // between phrases do not pump the room up by 24 dB.
            if (levelDb < -60.0) {
                gainDb = lastAutoGainDb_;
            } else {
                gainDb = std::clamp(static_cast<double>(p(kStageTarget)) - levelDb, -24.0, 24.0);
                lastAutoGainDb_ = gainDb;
            }
        } else {
            // Gain already spans +/-24 dB and the boost adds at most 20 dB.
            gainDb = static_cast<double>(p(kGain)) + (b(kPad) ? 20.0 : 0.0);
        }

        const float linear = dbToLinear(gainDb);
        for (auto& ch : chans_) ch.gainSmoother.setTarget(linear);

        outTrimSmoother_.setTarget(dbToLinear(p(kOutTrim)));
    }

    // ------------------------------------------------------------- smart --
    // Ported from PluginProcessor::smartTick. OPK has no timer, so the audio
    // thread runs the policy on every block: SmartEngine keeps the 2 s cadence,
    // the deadband and the silence hold. Decisions write the local parameter
    // targets (the OPK UI reads paramValue); a host-side automation display is
    // not notified, which is the documented OPK deviation.
    static int smartOwnerIndex(vocalprep::SmartStage stage) noexcept {
        switch (stage) {
            case vocalprep::SmartStage::gain: return static_cast<int>(SmartOwner::gain);
            case vocalprep::SmartStage::nr: return static_cast<int>(SmartOwner::nr);
            case vocalprep::SmartStage::resonance: return static_cast<int>(SmartOwner::resonance);
            case vocalprep::SmartStage::rider: return static_cast<int>(SmartOwner::rider);
            case vocalprep::SmartStage::preamp:
            case vocalprep::SmartStage::count: break;
        }
        return -1;
    }

    SmartCurrent buildSmartCurrent() const noexcept {
        SmartCurrent current;
        current.smartOn = b(kSmart);
        current.inAuto = b(kInAuto);
        current.nrAuto = b(kNrAuto);
        current.rideAuto = b(kRideAuto);
        current.resOn = b(kResOn);
        current.resAdaptive = p(kResMode) < 0.5f;
        current.resAutoLatched = resAutoLatched_.load(std::memory_order_relaxed);
        current.gainDb = p(kGain);
        current.stageTargetDb = p(kStageTarget);
        current.outTrimDb = p(kOutTrim);
        current.amountPct = p(kAmount);
        current.floorPct = p(kFloor);
        current.resDepthDb = p(kResDepth);
        current.resSensDb = p(kResSens);
        current.resMixPct = p(kResMix);
        current.rideTargetDb = p(kTarget);
        current.rideRangeDb = p(kRideRange);
        current.rideAmountPct = p(kRideAmount);
        current.preModel = static_cast<int>(std::lround(p(kPreModel)));
        current.preChar = p(kPreChar);
        return current;
    }

    void applySmartRelease(SmartOwner owner) noexcept {
        switch (owner) {
            case SmartOwner::gain: setPlain(kInAuto, 0.0f); break;
            case SmartOwner::nr: setPlain(kNrAuto, 0.0f); break;
            case SmartOwner::resonance: resAutoLatched_.store(false, std::memory_order_relaxed); break;
            case SmartOwner::rider: setPlain(kRideAuto, 0.0f); break;
            case SmartOwner::count: break;
        }
    }

    void handleSmartToggle(bool on) noexcept {
        if (on) {
            // One-shot setup: arm the autos and the audible stages; user
            // targets (StageTarget, ResLo/ResHi, ResMix) are never touched.
            setPlain(kResMode, 0.0f);
            setPlain(kInAuto, 1.0f);
            setPlain(kNrAuto, 1.0f);
            setPlain(kResOn, 1.0f);
            setPlain(kRideAuto, 1.0f);
            setPlain(kRideMode, 0.0f);
            setPlain(kRideRange, 12.0f);
            setPlain(kRideAmount, 100.0f);
            resAutoLatched_.store(true, std::memory_order_relaxed);
        } else {
            // Off stops every auto but leaves the decided values in place.
            setPlain(kInAuto, 0.0f);
            setPlain(kNrAuto, 0.0f);
            setPlain(kRideAuto, 0.0f);
            resAutoLatched_.store(false, std::memory_order_relaxed);
        }
        for (auto& flag : releasePending_) flag.store(false, std::memory_order_relaxed);
        smartEngine_.clearLatches();
    }

    void smartTick(double nowSeconds) noexcept {
        // Smart on/off edge queued by paramChanged.
        if (smartTogglePending_.exchange(false, std::memory_order_relaxed)) {
            const bool on = b(kSmart);
            if (on != smartWasOn_) {
                smartWasOn_ = on;
                handleSmartToggle(on);
            }
        }

        // UI commands: 1 = analyze, 2 = re-smart (clear the latches first).
        const int command = smartCommandPending_.exchange(0, std::memory_order_relaxed);
        if (command == 2) smartEngine_.clearLatches();

        // External writes release their auto before any decision is made.
        for (int i = 0; i < static_cast<int>(SmartOwner::count); ++i) {
            if (releasePending_[static_cast<std::size_t>(i)].exchange(false,
                                                                      std::memory_order_relaxed))
                applySmartRelease(static_cast<SmartOwner>(i));
        }

        SmartSnapshot snapshot;
        snapshot.analysis = analyzer_.snapshot();
        snapshot.stageLevelDb = lastStageLevelDb_;
        snapshot.outputLevelDb = lastOutputLevelDb_;
        snapshot.riderGainDb = 20.0f * std::log10(std::max(1.0e-4f, rider_.currentGain()));

        const SmartCurrent current = buildSmartCurrent();
        vocalprep::SmartDecision decisions[SmartEngine::kMaxDecisions];
        bool moved[SmartEngine::kMaxDecisions] = {};
        const int numDecisions = smartEngine_.update(snapshot, current, nowSeconds, decisions, moved,
                                                     SmartEngine::kMaxDecisions);

        for (int i = 0; i < numDecisions; ++i) {
            const auto& decision = decisions[i];
            if (!moved[i] || !decision.apply) continue;

            const int ownerIndex = smartOwnerIndex(decision.stage);
            if (ownerIndex < 0) continue;
            if (releasePending_[static_cast<std::size_t>(ownerIndex)].exchange(
                    false, std::memory_order_relaxed)) {
                applySmartRelease(static_cast<SmartOwner>(ownerIndex));
                continue;
            }

            if (const char* id = SmartEngine::paramId(decision.param)) {
                const ParamIndex index = params_.find(std::string_view(id));
                if (index != kInvalidParam) {
                    setPlain(index, decision.value);
                    if (isNoiseReducerParam(index))
                        nrParamsDirty_.store(true, std::memory_order_relaxed);
                }
            }
        }
    }

    // Applies the denoiser settings to every channel instance. Runs on the
    // audio thread (from process), or during prepare when audio is suspended;
    // never concurrently with itself. libspecbleach is configured with no
    // reduction curve, so this is a parameter copy, not an allocation.
    static bool isNoiseReducerParam(int index) noexcept {
        return index == kNr || index == kAmount || index == kFloor;
    }

    void applyNoiseReducerParams() noexcept {
        for (auto& ch : chans_) {
            ch.nr.setEnabled(b(kNr));
            ch.nr.setAmount(p(kAmount));
            ch.nr.setFloor(p(kFloor));
        }
    }

    std::uint64_t responseHash() const noexcept {
        std::uint64_t hash = 1469598103934665603ull;
        const auto mix = [&hash](float value) {
            std::uint32_t bits = 0;
            std::memcpy(&bits, &value, sizeof(bits));
            hash ^= bits;
            hash *= 1099511628211ull;
        };
        for (int index : {kHpfOn, kHpfFreq, kHpfSlope, kLpfOn, kLpfFreq, kLpfSlope,
                          kLoFreq, kLoGain, kLoQ, kMidFreq, kMidGain, kMidQ, kHiFreq,
                          kHiGain, kHiQ}) {
            mix(p(index));
        }
        return hash;
    }

    // Published for the UI response widget. Runs on the same thread as the
    // coefficient updates (audio thread, or prepare), so it reads the live
    // Biquad coefficients safely.
    void updateResponse() noexcept {
        if (response_.pointCount() <= 0) return;
        const std::uint64_t hash = responseHash();
        if (hash == lastResponseHash_) return;
        lastResponseHash_ = hash;

        const Channel& ch = chans_[0];
        for (int i = 0; i < response_.pointCount(); ++i) {
            const double freq = responseFreqs_[static_cast<std::size_t>(i)];
            double db = 0.0;
            for (const auto& h : ch.hpStage) db += h.magnitudeDb(freq);
            db += ch.lo.magnitudeDb(freq);
            db += ch.mid.magnitudeDb(freq);
            db += ch.hi.magnitudeDb(freq);
            for (const auto& l : ch.lpStage) db += l.magnitudeDb(freq);
            response_.setGainDb(i, static_cast<float>(db));
        }
    }

    ParamRegistry params_;
    MeterRegistry meters_;
    MeterIndex meterInL_ = kInvalidMeter;
    MeterIndex meterInR_ = kInvalidMeter;
    MeterIndex meterOutL_ = kInvalidMeter;
    MeterIndex meterOutR_ = kInvalidMeter;
    MeterIndex meterRideGain_ = kInvalidMeter;
    MeterIndex meterStageLevel_ = kInvalidMeter;
    MeterIndex meterNoiseFloor_ = kInvalidMeter;
    Scope scope_;
    ResponseCurve response_;
    std::array<std::atomic<float>, kNumParams> targets_{};

    Channel chans_[2];
    Rider rider_; // single instance: left/right share the gain
    Smoother outTrimSmoother_;
    SpectrumTap spectrum_;
    std::array<double, kResponsePoints> responseFreqs_{};

    int currentProgram_ = 0;
    double sampleRate_ = kDefaultSampleRate;
    int maxBlockSize_ = kDefaultBlockSize;
    int riderLookahead_ = 0;
    int latency_ = 0;

    // Auto gain staging: ~1 s averaged input level, linear mean square.
    double stageEnv_ = 0.0;
    double lastAutoGainDb_ = 0.0; // held when the input is effectively silent

    // Meter decay runs in the linear domain (60 ms), like the original.
    std::array<float, 2> meterInLinear_{};
    std::array<float, 2> meterOutLinear_{};

    std::atomic<bool> nrParamsDirty_{false};
    std::uint64_t lastResponseHash_ = 0;

    // Ported Vox analysis/suppression/Smart surface.
    Analyzer analyzer_;
    ResonanceSuppressor resSuppressor_;
    SmartEngine smartEngine_;
    bool resonanceWasOn_ = false;
    bool smartWasOn_ = false;
    std::atomic<bool> smartTogglePending_{false};
    std::atomic<int> smartCommandPending_{0};
    std::atomic<bool> resAutoLatched_{false};
    std::array<std::atomic<bool>, static_cast<std::size_t>(SmartOwner::count)> releasePending_{};
    MeterIndex meterResReduction_ = kInvalidMeter;
    MeterIndex meterResBands_ = kInvalidMeter;
    std::array<MeterIndex, vocalprep::ResonanceDetector::kMaxBands> meterResFreq_{};
    std::array<MeterIndex, vocalprep::ResonanceDetector::kMaxBands> meterResCut_{};
    double outputEnv_ = 0.0;
    double smartTime_ = 0.0;
    float lastStageLevelDb_ = -100.0f;
    float lastOutputLevelDb_ = -100.0f;
};

} // namespace opk::plugins
