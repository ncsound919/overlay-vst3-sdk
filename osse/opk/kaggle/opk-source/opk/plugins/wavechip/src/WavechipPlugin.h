#pragma once

// ============================================================================
//  Wavechip on OPK
//
//  Port of the JUCE VectorChip synthesiser (E:\VST PLUGINS\wavechip) onto
//  opk::Plugin. The JUCE-free DSP (WavetableVoice, ChipCore, FuseEngine,
//  VectorMixer, FxRack, Arpeggiator, analog character layer) is vendored
//  byte-identical in src/wavechip/; this file is the framework-free rewrite of
//  VectorChipProcessor: parameter layout, voice allocator, modulation matrix,
//  CC automation, MIDI routing, factory programs and versioned state.
//
//  Hard rules preserved from the original:
//    - process() never allocates, locks, logs or touches the UI
//    - deterministic drift from an explicit seed
//    - block-rate parameter sync from atomics into the DSP modules
// ============================================================================

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <opk/plugin.h>
#include <opk/rt/ScopedNoDenormals.h>
#include <opk/rt/realtime.h>
#include <opk/scope.h>

#include "opk_params.generated.h"

#include "wavechip/Arpeggiator.h"
#include "wavechip/ChipCore.h"
#include "wavechip/FuseEngine.h"
#include "wavechip/FxRack.h"
#include "wavechip/MidiEventQueue.h"
#include "wavechip/Parameters.h"
#include "wavechip/VectorMixer.h"
#include "wavechip/WavetableVoice.h"

namespace opk::plugins {

class WavechipPlugin final : public Plugin {
  public:
    // Index order is exactly params.json order (the APVTS layout order of
    // VectorChipProcessor::createParameterLayout). The DSP sync code and the
    // state format address these slots by name: never reorder or rename.
    enum Param : int {
        kMasterGain,
        kTuneCents,
        kAttackSeconds,
        kDecaySeconds,
        kSustainLevel,
        kReleaseSeconds,
        kFilterCutoffHz,
        kDriftAmount,
        kDriftRate,
        kDriftSpread,
        kDriftWarmup,
        kDriftAge,
        kVectorX,
        kVectorY,
        kVectorEnvLoop,
        kWaveFrame,
        kWaveMips,
        kChipifyEnabled,
        kChipifyBits,
        kChipifyAliasing,
        kChipToWaveMode,
        kChipToWaveAmount,
        kWaveToChipMode,
        kWaveToChipRate,
        kChipFamily,
        kChipVariant,
        kChipRackInstances,
        kChipAuthenticTuning,
        kChipWaveTri,
        kChipWaveSaw,
        kChipWavePulse,
        kChipWaveNoise,
        kChipPulseWidth,
        kChipAttack,
        kChipDecay,
        kChipSustain,
        kChipRelease,
        kChipFilterMode,
        kChipCutoff,
        kChipResonance,
        kChipFilterCurve,
        kChipFilterBias,
        kChipClock,
        kChipDacBits,
        kChipFmAlgo,
        kChipFmFeedback,
        kChipNoiseLfsr,
        kChipWaveRamLen,
        kChipPwmRate,
        kChipPwmDepth,
        kDriftTempCorr,
        kDriftSeed,
        kAnalogSat,
        kAnalogLpf,
        kChorusMix,
        kChorusRate,
        kDelayMix,
        kDelayTime,
        kReverbMix,
        kLfo1RateHz,
        kLfo1Shape,
        kLfo1Sync,
        kLfo1SyncDiv,
        kLfo2RateHz,
        kLfo2Shape,
        kLfo2Sync,
        kLfo2SyncDiv,
        kFilterEnvAttack,
        kFilterEnvDecay,
        kFilterEnvSustain,
        kFilterEnvRelease,
        kModEnvAttack,
        kModEnvDecay,
        kModEnvSustain,
        kModEnvRelease,
        kWaveWarp,
        kWaveBend,
        kChipNoiseFilterRoute,
        kVoiceFilterReso,
        kFilterEnvAmount,
        kGlideTime,
        kLegato,
        kBendRange,
        kMonoMode,
        kUnisonVoices,
        kUnisonDetune,
        kUnisonSpread,
        kSubLevel,
        kSubOctave,
        kSubShape,
        kVoiceFilterMode,
        kVoiceFilterDrive,
        kVoiceFilterKeytrack,
        kArpEnabled,
        kArpMode,
        kArpRateHz,
        kArpGate,
        kArpOctaves,
        kFxCompAmount,
        kFxStereoWidth,
        kFxDelayFeedback,
        kFxReverbSize,
        kMacro1,
        kMacro2,
        kMacro3,
        kMacro4,
        kMacro5,
        kMacro6,
        kMacro7,
        kMacro8,
        kNumParams,
    };

    static constexpr int kMaxPolyVoices = 8;
    static constexpr int kNumModSlots = 8;
    static constexpr int kNumMacros = 8;
    static constexpr int kModIdSize = 32;

    WavechipPlugin() noexcept {
        static_assert(opk::generated::kWavechipParams.size() == kNumParams,
                      "params.json and the Param enum are out of sync");
        opk::generated::registerWavechipParams(params_);
        opk::generated::registerWavechipMeters(meters_);
        meterL_ = meters_.find("out.l");
        meterR_ = meters_.find("out.r");
        meterVoices_ = meters_.find("voices");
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
                                      true};
        return kInfo;
    }

    ParamRegistry& params() noexcept override { return params_; }
    MeterRegistry& meters() noexcept override { return meters_; }
    Scope* scope() noexcept override { return &scope_; }

    // ---- Factory programs (VectorChipProcessor::getFactoryPresets) ----------
    int numPrograms() const override { return static_cast<int>(kFactoryPresets.size()); }

    const char* programName(int index) const override {
        if (index < 0 || index >= static_cast<int>(kFactoryPresets.size())) return nullptr;
        return kFactoryPresets[static_cast<std::size_t>(index)].name;
    }

    int currentProgram() const override { return currentProgram_; }

    void setProgram(int index) override {
        if (index < 0 || index >= static_cast<int>(kFactoryPresets.size())) return;
        currentProgram_ = index;

        // Deterministic recall: untouched parameters return to their defaults.
        for (int i = 0; i < kNumParams; ++i) {
            targets_[static_cast<std::size_t>(i)].store(params_.info(i).defaultValue,
                                                        std::memory_order_relaxed);
        }
        const FactoryPreset& preset = kFactoryPresets[static_cast<std::size_t>(index)];
        for (int n = 0; n < preset.count; ++n) {
            const ParamIndex param = params_.find(preset.values[n].id);
            if (param != kInvalidParam) {
                targets_[static_cast<std::size_t>(param)].store(
                    params_.info(param).clamp(preset.values[n].value),
                    std::memory_order_relaxed);
            }
        }
    }

    // ---- Lifecycle -----------------------------------------------------------
    void prepare(const PrepareContext& context) override {
        sampleRate_ = context.sampleRate > 0.0 ? context.sampleRate : kDefaultSampleRate;
        maxBlockSize_ = context.maxBlockSize > 0 ? context.maxBlockSize : kDefaultBlockSize;

        for (auto& slot : voices_) {
            slot.voice.prepare(sampleRate_);
            slot.chipCore.prepare(sampleRate_);
            slot.fuse.prepare(sampleRate_);
            slot.mixer.prepare(sampleRate_);
            slot.midiNote = -1;
            slot.age = 0;
            slot.held = false;
        }
        arp_.prepare(sampleRate_);
        fx_.prepare(static_cast<float>(sampleRate_));

        const std::size_t scratch = static_cast<std::size_t>(maxBlockSize_);
        for (auto* buffer : {&voiceL_, &voiceR_, &chipL_, &chipR_, &mixL_, &mixR_, &outL_, &outR_}) {
            buffer->assign(scratch, 0.0f);
        }

        // The upstream UI streams wavetable frames in from React; the OPK
        // surface has no wavetable editor, so start from a built-in sine cycle
        // (and allow wavetable.load / wavetable.sine / wavetable.saw actions).
        makeSineTable(defaultTable_.data(), 2048);
        for (auto& slot : voices_) slot.voice.loadTable(defaultTable_.data(), 0);

        syncParams();
        smoothMasterGain_ = std::clamp(raw(kMasterGain), 0.0f, 1.0f);
        {
            const float cutoff = std::clamp(raw(kFilterCutoffHz), 20.0f, 20000.0f);
            smoothLpfNorm_ = std::clamp(
                std::log(std::max(20.0f, cutoff) / 20.0f) / std::log(20000.0f / 20.0f), 0.0f,
                1.0f);
        }
        reset();
    }

    void reset() override {
        for (auto& slot : voices_) {
            slot.voice.reset();
            slot.chipCore.reset();
            slot.fuse.reset();
            slot.mixer.reset();
            slot.midiNote = -1;
            slot.age = 0;
            slot.held = false;
        }
        voiceAgeCounter_ = 0;
        arp_.reset();
        fx_.reset();
        heldCount_ = 0;

        modLfo1Phase_ = 0.0f;
        modLfo2Phase_ = 0.0f;
        modLfo1Value_ = 0.0f;
        modLfo2Value_ = 0.0f;
        modLfo1SH_ = 0.0f;
        modLfo2SH_ = 0.0f;
        modLfo1Rng_ = 1u;
        modLfo2Rng_ = 2u;
        modFilterEnv_ = 0.0f;
        modModEnv_ = 0.0f;
        modAmpEnv_ = 0.0f;
        modFilterEnvStage_ = 0;
        modModEnvStage_ = 0;
        modVelocity_.store(0.0f, std::memory_order_relaxed);
        modWheel_.store(0.0f, std::memory_order_relaxed);
        modAftertouch_.store(0.0f, std::memory_order_relaxed);

        for (auto& slot : automation_) {
            slot.pos = 0.0f;
            slot.target = -1.0f;
            slot.targetWasIdle = true;
        }

        for (int i = 0; i < meters_.size(); ++i) meters_.setValue(i, meters_.info(i).min);
        scope_.clear();
    }

    int latencySamples() const override { return 0; }

    // ---- Audio ---------------------------------------------------------------
    OPK_NONBLOCKING void process(const ProcessContext& context, const AudioBlock& audio,
                                 std::span<const Event> events) noexcept override {
        const rt::ScopedNoDenormals noDenormals;
        if (!audio.valid()) return;
        const int frames = audio.numFrames;
        if (frames <= 0) return;

        const double sr = context.sampleRate > 0.0 ? context.sampleRate : sampleRate_;

        // 1. Host parameter automation -> plain targets.
        for (const Event& event : events) {
            if (event.type == EventType::ParamValue && event.param >= 0 &&
                event.param < kNumParams) {
                targets_[static_cast<std::size_t>(event.param)].store(
                    params_.denormalise(event.param, event.value), std::memory_order_relaxed);
            }
        }

        // 2. MIDI CC automation moves targets before the block's control sync.
        applyCcAutomation(events, frames, sr);

        // 3. Arp configuration, then note/MIDI routing (block aligned, as in
        //    VectorChipProcessor::processBlock).
        const bool arpOn = raw(kArpEnabled) >= 0.5f;
        arp_.setParams(arpOn, static_cast<int>(raw(kArpMode)), raw(kArpRateHz), raw(kArpGate),
                       static_cast<int>(raw(kArpOctaves)));

        for (const Event& event : events) handleEvent(event, arpOn);

        arp_.process(frames,
                     [this](int n, float v) noexcept { triggerVoiceNoteOn(n, v); },
                     [this](int n) noexcept { triggerVoiceNoteOff(n); });

        // 4. Block-rate modulation matrix (writes offsets only).
        applyModMatrix(frames, sr, context.transport);

        // 5. APVTS-equivalent sync into every DSP slot.
        syncParams();

        // 6. Master-chain controls + block-rate smoothing.
        const float targetMasterGain =
            std::clamp(raw(kMasterGain) + modOffMasterGain_, 0.0f, 1.0f);
        const float cutoff =
            std::clamp(raw(kFilterCutoffHz) + modOffFilterCutoff_, 20.0f, 20000.0f);
        const float targetLpfNorm =
            std::clamp(std::log(std::max(20.0f, cutoff) / 20.0f) / std::log(20000.0f / 20.0f),
                       0.0f, 1.0f);
        const float satAmt = std::clamp(raw(kAnalogSat) + modOffAnalogSat_, 0.0f, 1.0f);
        {
            const float dt = sr > 0.0 ? static_cast<float>(frames) / static_cast<float>(sr)
                                     : 0.01f;
            const float gainCoeff = 1.0f - std::exp(-dt / 0.02f);
            const float lpfCoeff = 1.0f - std::exp(-dt / 0.03f);
            smoothMasterGain_ += (targetMasterGain - smoothMasterGain_) * gainCoeff;
            smoothLpfNorm_ += (targetLpfNorm - smoothLpfNorm_) * lpfCoeff;
        }

        fx_.setChorus(std::clamp(raw(kChorusMix) + modOffChorusMix_, 0.0f, 1.0f),
                      raw(kChorusRate));
        fx_.setDelay(std::clamp(raw(kDelayMix) + modOffDelayMix_, 0.0f, 1.0f), raw(kDelayTime));
        fx_.setReverb(std::clamp(raw(kReverbMix) + modOffReverbMix_, 0.0f, 1.0f));

        const float vecX = std::clamp(raw(kVectorX) + modOffVectorX_, 0.0f, 1.0f);
        const float vecY = std::clamp(raw(kVectorY) + modOffVectorY_, 0.0f, 1.0f);

        // 7. Render in chunks so a host block larger than maxBlockSize cannot
        //    overrun the prepared scratch buffers.
        int done = 0;
        while (done < frames) {
            const int count = std::min(maxBlockSize_, frames - done);
            renderChunk(count, satAmt, vecX, vecY);
            writeOutput(audio, done, count);

            for (int i = 0; i < count; ++i) {
                scope_.write(outL_[static_cast<std::size_t>(i)],
                             outR_[static_cast<std::size_t>(i)]);
            }
            done += count;
        }

        // 8. Meters (peak hold per block, dBFS) + active voice count.
        float peakL = 0.0f;
        float peakR = 0.0f;
        int activeVoices = 0;
        for (int i = 0; i < frames; ++i) {
            peakL = std::max(peakL, std::fabs(audio.channels[0][i]));
            peakR = std::max(peakR,
                             std::fabs(audio.numChannels > 1 ? audio.channels[1][i]
                                                            : audio.channels[0][i]));
        }
        for (const auto& slot : voices_) {
            if (slot.voice.isActive()) ++activeVoices;
        }
        meters_.setValue(meterL_, 20.0f * std::log10(std::max(peakL, 1e-6f)));
        meters_.setValue(meterR_, 20.0f * std::log10(std::max(peakR, 1e-6f)));
        meters_.setValue(meterVoices_, static_cast<float>(activeVoices));
    }

    void paramChanged(ParamIndex index, float plainValue) noexcept override {
        if (index >= 0 && index < kNumParams) {
            targets_[static_cast<std::size_t>(index)].store(plainValue,
                                                            std::memory_order_relaxed);
        }
    }

    float paramValue(ParamIndex index) const noexcept override {
        if (index < 0 || index >= kNumParams) return 0.0f;
        return targets_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed);
    }

    // ---- State ---------------------------------------------------------------
    // Payload v2:
    //   u32 magic "WVC2" | u32 paramCount | paramCount x (u64 stableId, f32 plain)
    //   u8 automationSchemaVersion
    //   kNumParams x (u8 cc+1, f32 min, f32 max, f32 slewMs)
    //   u8 modMatrixSchemaVersion
    //   8 x (32-byte source, 32-byte destination, f32 depth, u8 flags, u8 curve)
    // A legacy payload (u32 count + entries, no magic) migrates on load.
    void saveState(StateWriter& writer) const override {
        writer.writeU32(kStateMagicV2);
        writer.writeU32(static_cast<std::uint32_t>(kNumParams));
        for (int i = 0; i < kNumParams; ++i) {
            writer.writeU64(params_.stableId(i));
            writer.writeF32(targets_[static_cast<std::size_t>(i)].load(std::memory_order_relaxed));
        }

        writer.writeU8(kAutomationSchemaVersion);
        for (const AutomationSlot& slot : automation_) {
            writer.writeU8(static_cast<std::uint8_t>(
                std::clamp(slot.cc.load(std::memory_order_relaxed) + 1, 0, 128)));
            writer.writeF32(slot.minV.load(std::memory_order_relaxed));
            writer.writeF32(slot.maxV.load(std::memory_order_relaxed));
            writer.writeF32(slot.slewMs.load(std::memory_order_relaxed));
        }

        writer.writeU8(kModMatrixSchemaVersion);
        const ModMatrix& matrix = modMatrix_[modActive_.load(std::memory_order_acquire)];
        for (const ModSlotState& slot : matrix.slots) {
            writer.writeBytes(slot.source, kModIdSize);
            writer.writeBytes(slot.destination, kModIdSize);
            writer.writeF32(slot.depth);
            std::uint8_t flags = 0;
            if (slot.enabled) flags |= 1u;
            if (slot.bipolar) flags |= 2u;
            writer.writeU8(flags);
            writer.writeU8(slot.curve);
        }
    }

    bool loadState(StateReader& reader) override {
        std::uint32_t first = 0;
        if (!reader.readU32(first)) return false;
        if (first != kStateMagicV2) return loadLegacyState(reader, first);

        std::uint32_t count = 0;
        if (!reader.readU32(count)) return false;
        if (count > static_cast<std::uint32_t>(kMaxParams)) return false;
        for (std::uint32_t n = 0; n < count; ++n) {
            std::uint64_t id = 0;
            float value = 0.0f;
            if (!reader.readU64(id) || !reader.readF32(value)) return false;
            const ParamIndex index = params_.find(id);
            if (index != kInvalidParam) {
                targets_[static_cast<std::size_t>(index)].store(
                    params_.info(index).clamp(value), std::memory_order_relaxed);
            }
        }

        std::uint8_t automationVersion = 0;
        if (!reader.readU8(automationVersion)) return false;
        if (automationVersion != kAutomationSchemaVersion) return false;
        for (int i = 0; i < kNumParams; ++i) {
            std::uint8_t cc = 0;
            float lo = 0.0f, hi = 1.0f, slew = 0.0f;
            if (!reader.readU8(cc) || !reader.readF32(lo) || !reader.readF32(hi) ||
                !reader.readF32(slew)) {
                return false;
            }
            AutomationSlot& slot = automation_[static_cast<std::size_t>(i)];
            slot.cc.store(static_cast<int>(cc) - 1, std::memory_order_relaxed);
            slot.minV.store(std::clamp(lo, 0.0f, 1.0f), std::memory_order_relaxed);
            slot.maxV.store(std::clamp(hi, 0.0f, 1.0f), std::memory_order_relaxed);
            slot.slewMs.store(std::clamp(slew, 0.0f, 2000.0f), std::memory_order_relaxed);
            slot.target = -1.0f;
            slot.targetWasIdle = true;
        }

        std::uint8_t matrixVersion = 0;
        if (!reader.readU8(matrixVersion)) return false;
        if (matrixVersion != kModMatrixSchemaVersion) return false;

        ModMatrix loaded{};
        for (ModSlotState& slot : loaded.slots) {
            if (!reader.readBytes(slot.source, kModIdSize) ||
                !reader.readBytes(slot.destination, kModIdSize) ||
                !reader.readF32(slot.depth)) {
                return false;
            }
            slot.source[kModIdSize - 1] = '\0';
            slot.destination[kModIdSize - 1] = '\0';
            std::uint8_t flags = 0;
            if (!reader.readU8(flags) || !reader.readU8(slot.curve)) return false;
            slot.enabled = (flags & 1u) != 0;
            slot.bipolar = (flags & 2u) != 0;
            slot.curve = static_cast<std::uint8_t>(std::min<int>(slot.curve, 3));
            slot.depth = std::clamp(slot.depth, -1.0f, 1.0f);
        }
        publishModMatrix(loaded);
        return true;
    }

    // ---- UI bridge -----------------------------------------------------------
    std::string uiStateJson() override {
        std::string out;
        out.reserve(8192);
        out += "{\"automation\":{";
        bool first = true;
        for (int i = 0; i < kNumParams; ++i) {
            const AutomationSlot& slot = automation_[static_cast<std::size_t>(i)];
            const int cc = slot.cc.load(std::memory_order_relaxed);
            const float lo = slot.minV.load(std::memory_order_relaxed);
            const float hi = slot.maxV.load(std::memory_order_relaxed);
            const float slew = slot.slewMs.load(std::memory_order_relaxed);
            if (cc < 0 && lo <= 0.0f && hi >= 1.0f && slew <= 0.0f) continue;
            if (!first) out += ',';
            first = false;
            appendJsonString(out, params_.info(i).id);
            out += ":{\"cc\":";
            appendInt(out, cc);
            out += ",\"min\":";
            appendFloat(out, lo);
            out += ",\"max\":";
            appendFloat(out, hi);
            out += ",\"slew\":";
            appendFloat(out, slew);
            out += '}';
        }
        out += "},\"learning\":";
        const int learning = learning_.load(std::memory_order_relaxed);
        if (learning >= 0 && learning < kNumParams) {
            appendJsonString(out, params_.info(learning).id);
        } else {
            out += "null";
        }

        out += ",\"modMatrix\":{\"slots\":[";
        const ModMatrix& matrix = modMatrix_[modActive_.load(std::memory_order_acquire)];
        for (int i = 0; i < kNumModSlots; ++i) {
            const ModSlotState& slot = matrix.slots[static_cast<std::size_t>(i)];
            if (i > 0) out += ',';
            out += "{\"index\":";
            appendInt(out, i);
            out += ",\"source\":";
            appendJsonString(out, std::string_view(slot.source));
            out += ",\"destination\":";
            appendJsonString(out, std::string_view(slot.destination));
            out += ",\"depth\":";
            appendFloat(out, slot.depth);
            out += ",\"enabled\":";
            out += slot.enabled ? "true" : "false";
            out += ",\"bipolar\":";
            out += slot.bipolar ? "true" : "false";
            out += ",\"curve\":";
            appendJsonString(out, curveName(slot.curve));
            out += '}';
        }
        out += "]}";
        out += "}";
        return out;
    }

    std::string uiAction(std::string_view actionId, std::string_view payload) override {
        if (actionId == "automation.learn") {
            learning_.store(params_.find(payload), std::memory_order_relaxed);
        } else if (actionId == "automation.clear") {
            const ParamIndex index = params_.find(payload);
            if (index != kInvalidParam) {
                AutomationSlot& slot = automation_[static_cast<std::size_t>(index)];
                slot.cc.store(-1, std::memory_order_relaxed);
                slot.minV.store(0.0f, std::memory_order_relaxed);
                slot.maxV.store(1.0f, std::memory_order_relaxed);
                slot.slewMs.store(0.0f, std::memory_order_relaxed);
            }
        } else if (actionId == "automation.set") {
            applyAutomationPayload(payload);
        } else if (actionId == "modmatrix.set") {
            applyModMatrixPayload(payload);
        } else if (actionId == "modmatrix.clear") {
            publishModMatrix(ModMatrix{});
        } else if (actionId == "wavetable.load") {
            loadTablePayload(payload, 0);
        } else if (actionId == "wavetable.sine") {
            makeSineTable(defaultTable_.data(), 2048);
            loadTableFromMessageThread(defaultTable_.data());
        } else if (actionId == "wavetable.saw") {
            for (int i = 0; i < 2048; ++i) {
                defaultTable_[static_cast<std::size_t>(i)] =
                    -1.0f + 2.0f * static_cast<float>(i) / 2048.0f;
            }
            loadTableFromMessageThread(defaultTable_.data());
        } else if (actionId == "waveram.set") {
            applyWaveRamPayload(payload);
        }
        return uiStateJson();
    }

  private:
    // ------------------------------------------------------------------------
    //  Voice slot
    // ------------------------------------------------------------------------
    struct SynthVoiceSlot {
        VectorWaves::WavetableVoice voice;
        VectorWaves::ChipCore chipCore;
        VectorWaves::FuseEngine fuse;
        VectorWaves::VectorMixer mixer;
        int midiNote = -1;
        std::uint64_t age = 0;
        bool held = false;
    };

    // ---- CC automation state ------------------------------------------------
    // Config fields are atomics (the UI edits them on the message thread while
    // the audio thread reads them). pos/target are audio-thread only.
    struct AutomationSlot {
        std::atomic<int> cc{-1};
        std::atomic<float> minV{0.0f};
        std::atomic<float> maxV{1.0f};
        std::atomic<float> slewMs{0.0f};
        float pos = 0.0f;
        float target = -1.0f;
        bool targetWasIdle = true;
    };

    // ---- Mod matrix ----------------------------------------------------------
    struct ModSlotState {
        char source[kModIdSize] = "off";
        char destination[kModIdSize] = "off";
        float depth = 0.0f;
        bool enabled = false;
        bool bipolar = false;
        std::uint8_t curve = 0; // 0 linear, 1 exp+, 2 exp-, 3 bipolarExp
    };
    struct ModMatrix {
        std::array<ModSlotState, kNumModSlots> slots{};
    };

    // ---- Factory presets -----------------------------------------------------
    struct PresetValue {
        const char* id;
        float value;
    };
    struct FactoryPreset {
        const char* name;
        const PresetValue* values;
        int count;
    };

    static constexpr PresetValue kClassicChipLead[] = {
        {"master_gain", 0.82f}, {"attack_seconds", 0.005f}, {"decay_seconds", 0.18f},
        {"sustain_level", 0.72f}, {"release_seconds", 0.18f},
        {"filter_cutoff_hz", 9000.0f}, {"voice_filter_reso", 0.18f},
        {"chipify_enabled", 1.0f}, {"chipify_bits", 8.0f}, {"chipify_aliasing", 0.35f},
        {"chip_family", 0.0f}, {"chip_wave_saw", 1.0f}, {"chip_wave_pulse", 1.0f},
        {"chip_pulse_width", 0.42f}, {"chip_cutoff", 0.72f}, {"chip_resonance", 0.28f},
        {"drift_amount", 0.12f}, {"chorus_mix", 0.18f}, {"reverb_mix", 0.12f},
    };
    static constexpr PresetValue kWideVectorPad[] = {
        {"master_gain", 0.78f}, {"attack_seconds", 0.45f}, {"decay_seconds", 0.8f},
        {"sustain_level", 0.85f}, {"release_seconds", 1.6f},
        {"filter_cutoff_hz", 5200.0f}, {"voice_filter_reso", 0.12f},
        {"vector_x", 0.35f}, {"vector_y", 0.62f}, {"wave_frame", 12.0f},
        {"unison_voices", 3.0f}, {"unison_detune", 22.0f}, {"unison_spread", 0.85f},
        {"chorus_mix", 0.42f}, {"delay_mix", 0.12f}, {"reverb_mix", 0.36f},
        {"fx_stereo_width", 1.35f},
    };
    static constexpr PresetValue kDirtyBass[] = {
        {"master_gain", 0.86f}, {"attack_seconds", 0.003f}, {"decay_seconds", 0.22f},
        {"sustain_level", 0.55f}, {"release_seconds", 0.12f},
        {"filter_cutoff_hz", 1200.0f}, {"voice_filter_reso", 0.32f},
        {"voice_filter_drive", 0.35f},
        {"chipify_enabled", 1.0f}, {"chipify_bits", 6.0f}, {"chipify_aliasing", 0.55f},
        {"chip_family", 0.0f}, {"chip_wave_saw", 1.0f}, {"chip_wave_pulse", 0.0f},
        {"sub_level", 0.45f}, {"sub_octave", -1.0f}, {"sub_shape", 2.0f},
        {"analog_sat", 0.45f}, {"drift_amount", 0.08f},
    };
    static constexpr PresetValue kAmbientDrift[] = {
        {"master_gain", 0.74f}, {"attack_seconds", 0.9f}, {"decay_seconds", 1.4f},
        {"sustain_level", 0.9f}, {"release_seconds", 3.5f},
        {"filter_cutoff_hz", 3800.0f}, {"voice_filter_reso", 0.08f},
        {"vector_x", 0.6f}, {"vector_y", 0.4f}, {"wave_frame", 28.0f},
        {"drift_amount", 0.45f}, {"drift_rate", 0.18f}, {"drift_spread", 0.7f},
        {"lfo1_rate_hz", 0.18f}, {"lfo1_shape", 0.0f},
        {"chorus_mix", 0.35f}, {"delay_mix", 0.22f}, {"delay_time", 0.48f},
        {"reverb_mix", 0.45f}, {"fx_reverb_size", 0.78f},
    };
    static constexpr PresetValue kArpPluck[] = {
        {"master_gain", 0.8f}, {"attack_seconds", 0.002f}, {"decay_seconds", 0.16f},
        {"sustain_level", 0.25f}, {"release_seconds", 0.12f},
        {"filter_cutoff_hz", 7500.0f}, {"voice_filter_reso", 0.22f},
        {"chipify_enabled", 1.0f}, {"chipify_bits", 10.0f}, {"chipify_aliasing", 0.2f},
        {"chip_wave_pulse", 1.0f}, {"chip_pulse_width", 0.35f},
        {"arp_enabled", 1.0f}, {"arp_mode", 0.0f}, {"arp_rate_hz", 8.0f},
        {"arp_gate", 0.55f}, {"arp_octaves", 2.0f},
        {"delay_mix", 0.18f}, {"reverb_mix", 0.16f},
    };

    static constexpr auto kFactoryPresets = std::array<FactoryPreset, 6>{{
        {"Init", nullptr, 0},
        {"Classic Chip Lead", kClassicChipLead, static_cast<int>(std::size(kClassicChipLead))},
        {"Wide Vector Pad", kWideVectorPad, static_cast<int>(std::size(kWideVectorPad))},
        {"Dirty Bass", kDirtyBass, static_cast<int>(std::size(kDirtyBass))},
        {"Ambient Drift", kAmbientDrift, static_cast<int>(std::size(kAmbientDrift))},
        {"Arp Pluck", kArpPluck, static_cast<int>(std::size(kArpPluck))},
    }};

    // ------------------------------------------------------------------------
    //  Small helpers
    // ------------------------------------------------------------------------
    float raw(int index) const noexcept {
        return targets_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed);
    }

    static void copyId(char* destination, std::string_view text) noexcept {
        const std::size_t n = std::min(text.size(), static_cast<std::size_t>(kModIdSize - 1));
        if (n > 0) std::memcpy(destination, text.data(), n);
        destination[n] = '\0';
    }

    static const char* curveName(std::uint8_t curve) noexcept {
        switch (curve) {
        case 1: return "exp+";
        case 2: return "exp-";
        case 3: return "bipolarExp";
        default: return "linear";
        }
    }

    static std::uint8_t curveFromName(std::string_view name) noexcept {
        if (name == "exp+") return 1;
        if (name == "exp-") return 2;
        if (name == "bipolarExp") return 3;
        return 0;
    }

    static void appendInt(std::string& out, int value) {
        char buffer[16];
        const int n = std::snprintf(buffer, sizeof(buffer), "%d", value);
        if (n > 0) out.append(buffer, static_cast<std::size_t>(n));
    }

    static void appendFloat(std::string& out, float value) {
        char buffer[32];
        const int n = std::snprintf(buffer, sizeof(buffer), "%.6g", static_cast<double>(value));
        if (n > 0) out.append(buffer, static_cast<std::size_t>(n));
    }

    static void appendJsonString(std::string& out, std::string_view text) {
        out += '"';
        for (const char c : text) {
            if (c == '"' || c == '\\') {
                out += '\\';
                out += c;
            } else if (static_cast<unsigned char>(c) < 0x20) {
                char buffer[8];
                const int n = std::snprintf(buffer, sizeof(buffer), "\\u%04x",
                                           static_cast<unsigned>(c));
                if (n > 0) out.append(buffer, static_cast<std::size_t>(n));
            } else {
                out += c;
            }
        }
        out += '"';
    }

    static void makeSineTable(float* table, int size) noexcept {
        for (int i = 0; i < size; ++i) {
            table[i] = static_cast<float>(
                std::sin(2.0 * 3.14159265358979323846 * static_cast<double>(i) /
                         static_cast<double>(size)));
        }
    }

    void loadTableFromMessageThread(const float* table) {
        for (auto& slot : voices_) slot.voice.loadTable(table, 0);
    }

    // ------------------------------------------------------------------------
    //  Voice allocator (port of VectorChipProcessor::triggerVoiceNoteOn/Off)
    // ------------------------------------------------------------------------
    void triggerVoiceNoteOn(int note, float velocity) noexcept {
        const bool mono = raw(kMonoMode) >= 0.5f;
        if (mono) {
            for (int i = 1; i < kMaxPolyVoices; ++i) {
                if (voices_[static_cast<std::size_t>(i)].held ||
                    voices_[static_cast<std::size_t>(i)].voice.isActive()) {
                    voices_[static_cast<std::size_t>(i)].held = false;
                    voices_[static_cast<std::size_t>(i)].voice.noteOff();
                    voices_[static_cast<std::size_t>(i)].chipCore.noteOff();
                }
            }
            auto& slot = voices_[0];
            slot.midiNote = note;
            slot.held = true;
            slot.age = ++voiceAgeCounter_;
            slot.voice.noteOn(note, velocity);
            slot.chipCore.noteOn(note, velocity);
            slot.mixer.noteOn();
            return;
        }

        int targetIdx = -1;
        // 1. Reuse the voice already assigned to this note.
        for (int i = 0; i < kMaxPolyVoices; ++i) {
            if (voices_[static_cast<std::size_t>(i)].midiNote == note &&
                voices_[static_cast<std::size_t>(i)].voice.isActive()) {
                targetIdx = i;
                break;
            }
        }
        // 2. Find an idle voice.
        if (targetIdx < 0) {
            for (int i = 0; i < kMaxPolyVoices; ++i) {
                if (!voices_[static_cast<std::size_t>(i)].voice.isActive()) {
                    targetIdx = i;
                    break;
                }
            }
        }
        // 3. Steal the oldest voice, preferring released ones.
        if (targetIdx < 0) {
            std::uint64_t oldestAge = UINT64_MAX;
            bool foundReleased = false;
            for (int i = 0; i < kMaxPolyVoices; ++i) {
                const bool isHeld = voices_[static_cast<std::size_t>(i)].held;
                if (!foundReleased && !isHeld) {
                    foundReleased = true;
                    oldestAge = voices_[static_cast<std::size_t>(i)].age;
                    targetIdx = i;
                } else if ((!foundReleased || !isHeld) &&
                           voices_[static_cast<std::size_t>(i)].age < oldestAge) {
                    oldestAge = voices_[static_cast<std::size_t>(i)].age;
                    targetIdx = i;
                }
            }
            if (targetIdx < 0) targetIdx = 0;
        }

        auto& slot = voices_[static_cast<std::size_t>(targetIdx)];
        slot.midiNote = note;
        slot.held = true;
        slot.age = ++voiceAgeCounter_;
        slot.voice.noteOn(note, velocity);
        slot.chipCore.noteOn(note, velocity);
        slot.mixer.noteOn();
    }

    void triggerVoiceNoteOff(int note) noexcept {
        for (auto& slot : voices_) {
            if (slot.midiNote == note && slot.held) {
                slot.held = false;
                slot.voice.noteOff();
                slot.chipCore.noteOff();
            }
        }
    }

    void allNotesOff() noexcept {
        for (auto& slot : voices_) {
            slot.held = false;
            slot.voice.noteOff();
            slot.chipCore.noteOff();
        }
        heldCount_ = 0;
        arp_.reset();
    }

    // ------------------------------------------------------------------------
    //  MIDI events
    // ------------------------------------------------------------------------
    void handleEvent(const Event& event, bool arpOn) noexcept {
        switch (event.type) {
        case EventType::NoteOn: {
            if (event.note < 0 || event.note > 127) break;
            // JUCE (and the original) treats a velocity-0 note-on as note-off.
            if (event.value <= 0.0f) {
                handleNoteOff(event.note, arpOn);
                break;
            }
            const float velocity = std::clamp(event.value, 0.0f, 1.0f);
            modVelocity_.store(velocity, std::memory_order_relaxed);
            if (arpOn) {
                arp_.noteOn(event.note, velocity);
            } else {
                if (raw(kMonoMode) >= 0.5f && heldCount_ < 128) heldNotes_[heldCount_++] = event.note;
                triggerVoiceNoteOn(event.note, velocity);
            }
            break;
        }
        case EventType::NoteOff:
            if (event.note >= 0 && event.note <= 127) handleNoteOff(event.note, arpOn);
            break;
        case EventType::Midi: {
            const int status = event.midi[0] & 0xF0;
            const int data1 = event.midi[1];
            const int data2 = event.midi[2];
            if (status == 0xE0) {
                const int value = data1 | (data2 << 7);
                setPitchBend(static_cast<float>(value - 8192) / 8192.0f);
            } else if (status == 0xB0) {
                if (data1 == 1) {
                    setModWheel(static_cast<float>(data2) / 127.0f);
                } else if (data1 == 129) {
                    // VST3 legacy pitch bend: MSB only.
                    setPitchBend(static_cast<float>(data2 << 7) / 8192.0f - 1.0f);
                } else if (data1 == 120 || data1 == 123) {
                    allNotesOff();
                }
            }
            break;
        }
        default:
            break;
        }
    }

    void handleNoteOff(int note, bool arpOn) noexcept {
        if (arpOn) {
            arp_.noteOff(note, [this](int n) noexcept { triggerVoiceNoteOff(n); });
        } else if (raw(kMonoMode) >= 0.5f) {
            int write = 0;
            for (int i = 0; i < heldCount_; ++i) {
                if (heldNotes_[i] != note) heldNotes_[write++] = heldNotes_[i];
            }
            heldCount_ = write;
            if (heldCount_ > 0) {
                triggerVoiceNoteOn(heldNotes_[heldCount_ - 1],
                                   modVelocity_.load(std::memory_order_relaxed));
            } else {
                triggerVoiceNoteOff(note);
            }
        } else {
            triggerVoiceNoteOff(note);
        }
    }

    void setPitchBend(float value) noexcept {
        for (auto& slot : voices_) {
            slot.voice.setPitchBend(value);
            slot.chipCore.setPitchBend(value);
        }
    }

    void setModWheel(float value) noexcept {
        for (auto& slot : voices_) {
            slot.voice.setModWheel(value);
            slot.chipCore.setModWheel(value);
        }
        modWheel_.store(value, std::memory_order_relaxed);
    }

    // ------------------------------------------------------------------------
    //  CC automation (port of VectorChipProcessor::applyCcAutomation)
    // ------------------------------------------------------------------------
    void applyCcAutomation(std::span<const Event> events, int frames, double sr) noexcept {
        const float blockSecs =
            static_cast<float>(frames) / std::max(8000.0f, static_cast<float>(sr));

        // 1. Controllers set targets (and teach the armed mapping its CC).
        for (const Event& event : events) {
            if (event.type != EventType::Midi) continue;
            if ((event.midi[0] & 0xF0) != 0xB0) continue;
            const int number = event.midi[1];
            const int value = event.midi[2];

            const int learn = learning_.load(std::memory_order_relaxed);
            if (learn >= 0 && learn < kNumParams) {
                automation_[static_cast<std::size_t>(learn)].cc.store(
                    number, std::memory_order_relaxed);
                learning_.store(-1, std::memory_order_relaxed);
            }

            const float t = static_cast<float>(value) / 127.0f;
            for (int i = 0; i < kNumParams; ++i) {
                AutomationSlot& slot = automation_[static_cast<std::size_t>(i)];
                if (slot.cc.load(std::memory_order_relaxed) != number) continue;

                const float lo = slot.minV.load(std::memory_order_relaxed);
                const float hi = slot.maxV.load(std::memory_order_relaxed);
                slot.target = lo + (hi - lo) * t;

                // A slew starts from where the knob actually is.
                if (slot.targetWasIdle) {
                    slot.pos = params_.normalise(i, raw(i));
                    slot.targetWasIdle = false;
                }

                if (slot.slewMs.load(std::memory_order_relaxed) <= 0.0f) {
                    slot.pos = slot.target;
                    slot.target = -1.0f;
                    slot.targetWasIdle = true;
                    targets_[static_cast<std::size_t>(i)].store(
                        params_.denormalise(i, slot.pos), std::memory_order_relaxed);
                }
            }
        }

        // 2. Finish any slew still in flight (block rate, as in the original).
        for (int i = 0; i < kNumParams; ++i) {
            AutomationSlot& slot = automation_[static_cast<std::size_t>(i)];
            if (slot.cc.load(std::memory_order_relaxed) < 0) {
                if (slot.target >= 0.0f) {
                    slot.target = -1.0f;
                    slot.targetWasIdle = true;
                }
                continue;
            }
            if (slot.target < 0.0f) continue;

            const float slewMs = slot.slewMs.load(std::memory_order_relaxed);
            if (slewMs <= 0.0f) {
                slot.pos = slot.target;
            } else {
                const float step = blockSecs / (slewMs * 0.001f);
                slot.pos = slot.target > slot.pos ? std::min(slot.target, slot.pos + step)
                                                  : std::max(slot.target, slot.pos - step);
            }

            targets_[static_cast<std::size_t>(i)].store(params_.denormalise(i, slot.pos),
                                                        std::memory_order_relaxed);

            if (std::fabs(slot.pos - slot.target) < 1.0e-4f) {
                slot.target = -1.0f;
                slot.targetWasIdle = true;
            }
        }
    }

    // ------------------------------------------------------------------------
    //  Modulation matrix (port of VectorChipProcessor::applyModMatrix)
    // ------------------------------------------------------------------------
    static float shapeModValue(float x, std::uint8_t curve, bool bipolar) noexcept {
        if (!bipolar) {
            x = std::clamp(x, 0.0f, 1.0f);
        } else {
            x = std::clamp(x, -1.0f, 1.0f);
        }

        const float ax = std::fabs(x);
        const float sign = x < 0.0f ? -1.0f : 1.0f;
        switch (curve) {
        case 1: // exp+
            return bipolar ? sign * ax * ax : x * x;
        case 2: // exp-
            if (bipolar) return sign * (1.0f - (1.0f - ax) * (1.0f - ax));
            return 1.0f - (1.0f - x) * (1.0f - x);
        case 3: // bipolarExp
            return sign * ax * ax;
        default:
            return x;
        }
    }

    float getModSourceValue(std::string_view source) const noexcept {
        if (source.starts_with("macro")) {
            const int index = std::atoi(std::string(source.substr(5)).c_str());
            if (index >= 1 && index <= kNumMacros) {
                return raw(kMacro1 + (index - 1));
            }
            return 0.0f;
        }
        if (source == "velocity" || source == "Velocity") {
            return modVelocity_.load(std::memory_order_relaxed);
        }
        if (source == "modwheel" || source == "Mod Wheel") {
            return modWheel_.load(std::memory_order_relaxed);
        }
        if (source == "aftertouch" || source == "Aftertouch") {
            return modAftertouch_.load(std::memory_order_relaxed);
        }
        if (source == "lfo1" || source == "LFO 1") return modLfo1Value_;
        if (source == "lfo2" || source == "LFO 2") return modLfo2Value_;
        if (source == "env1" || source == "filterEnv" || source == "Filter Env") {
            return modFilterEnv_;
        }
        if (source == "env2" || source == "modEnv" || source == "Mod Env") return modModEnv_;
        if (source == "ampEnv" || source == "Amp Env") return modAmpEnv_;
        if (source == "Vec Env") return modAmpEnv_;
        return 0.0f;
    }

    static float lfoShape(float phase01, int shape, float& shValue,
                          std::uint32_t& rng) noexcept {
        const float p = phase01 - std::floor(phase01);
        switch (shape) {
        case 1: return 1.0f - std::fabs(2.0f * p - 1.0f); // triangle
        case 2: return p;                                // saw up
        case 3: return 1.0f - p;                         // saw down
        case 4: return p < 0.5f ? 1.0f : 0.0f;           // square
        case 5: {                                       // S&H
            if (p < 0.001f || shValue < -1.5f) {
                rng = rng * 1664525u + 1013904223u;
                shValue = static_cast<float>(rng & 0x00FFFFFFu) /
                          static_cast<float>(0x00FFFFFFu);
            }
            return std::clamp(shValue, 0.0f, 1.0f);
        }
        case 6: { // smooth random
            if (p < 0.001f) {
                rng = rng * 1664525u + 1013904223u;
                const float t = static_cast<float>(rng & 0x00FFFFFFu) /
                                static_cast<float>(0x00FFFFFFu);
                shValue = shValue < -1.5f ? t : shValue * 0.7f + t * 0.3f;
            }
            if (shValue < -1.5f) shValue = 0.5f;
            return std::clamp(shValue, 0.0f, 1.0f);
        }
        default:
            return std::sin(2.0f * 3.14159265358979323846f * p) * 0.5f + 0.5f;
        }
    }

    static float syncDivBeats(int index) noexcept {
        static constexpr float beats[] = {4.0f, 2.0f, 1.0f, 0.5f, 0.25f, 0.125f,
                                          2.0f / 3.0f, 1.0f / 3.0f, 1.0f / 6.0f, 1.5f,
                                          0.75f, 0.375f, 8.0f, 16.0f, 3.0f, 4.0f / 3.0f};
        return beats[std::clamp(index, 0, 15)];
    }

    static bool modDestMatches(std::string_view destination, const char* id) noexcept {
        if (destination == id) return true;
        if (destination == "Cutoff" && std::string_view(id) == "filter_cutoff_hz") return true;
        if (destination == "Vec X" && std::string_view(id) == "vector_x") return true;
        if (destination == "Vec Y" && std::string_view(id) == "vector_y") return true;
        if (destination == "Chip Cutoff" && std::string_view(id) == "chip_cutoff") return true;
        if (destination == "Chip Reso" && std::string_view(id) == "chip_resonance") return true;
        if (destination == "Chip Bias" && std::string_view(id) == "chip_filter_bias") return true;
        if (destination == "Chip->Wave" && std::string_view(id) == "chip_to_wave_amount") {
            return true;
        }
        return false;
    }

    void applyModMatrix(int numFrames, double sr, const Transport& transport) noexcept {
        const float dt = static_cast<float>(static_cast<double>(numFrames) / std::max(1.0, sr));

        const double bpm = transport.bpm;
        const double ppq = transport.ppqPosition;
        const bool playing = transport.playing;

        auto advanceLfo = [&](float& phase, float& value, float& sh, std::uint32_t& rng,
                              int rateParam, int shapeParam, int syncParam, int divParam) {
            const float rateHz = std::clamp(raw(rateParam), 0.01f, 20.0f);
            const int shape = std::clamp(static_cast<int>(std::lround(raw(shapeParam))), 0, 6);
            const bool sync = raw(syncParam) >= 0.5f;
            const int div = std::clamp(static_cast<int>(std::lround(raw(divParam))), 0, 15);

            if (sync) {
                const float beats = syncDivBeats(div);
                const float hz = static_cast<float>(bpm / 60.0 /
                                                   std::max(0.001, static_cast<double>(beats)));
                if (playing) {
                    phase = static_cast<float>(std::fmod(
                        ppq / std::max(0.001, static_cast<double>(beats)), 1.0));
                    if (phase < 0.0f) phase += 1.0f;
                } else {
                    phase += std::clamp(hz, 0.001f, 40.0f) * dt;
                    phase -= std::floor(phase);
                }
            } else {
                phase += rateHz * dt;
                phase -= std::floor(phase);
            }
            value = lfoShape(phase, shape, sh, rng);
        };

        advanceLfo(modLfo1Phase_, modLfo1Value_, modLfo1SH_, modLfo1Rng_, kLfo1RateHz,
                   kLfo1Shape, kLfo1Sync, kLfo1SyncDiv);
        advanceLfo(modLfo2Phase_, modLfo2Value_, modLfo2SH_, modLfo2Rng_, kLfo2RateHz,
                   kLfo2Shape, kLfo2Sync, kLfo2SyncDiv);

        // Dedicated envelopes (block-rate ADSR followers).
        float maxEnv = 0.0f;
        bool anyGate = false;
        for (const auto& slot : voices_) {
            maxEnv = std::max(maxEnv, slot.voice.envelopeLevel());
            if (slot.held || slot.voice.isActive()) anyGate = true;
        }
        modAmpEnv_ = maxEnv;
        const bool gate = anyGate;

        auto advanceEnvAdsr = [&](float& level, int& stage, int aId, int dId, int sId, int rId) {
            const float a = std::clamp(raw(aId), 0.001f, 10.0f);
            const float d = std::clamp(raw(dId), 0.001f, 10.0f);
            const float s = std::clamp(raw(sId), 0.0f, 1.0f);
            const float rel = std::clamp(raw(rId), 0.001f, 10.0f);
            if (gate) {
                if (stage == 0 || stage == 4) stage = 1;
                if (stage == 1) {
                    level += dt / a;
                    if (level >= 1.0f) {
                        level = 1.0f;
                        stage = 2;
                    }
                } else if (stage == 2) {
                    level -= (1.0f - s) * dt / std::max(0.001f, d);
                    if (level <= s) {
                        level = s;
                        stage = 3;
                    }
                } else {
                    level = s;
                    stage = 3;
                }
            } else if (stage != 0) {
                stage = 4;
                level -= dt / rel;
                if (level <= 0.0f) {
                    level = 0.0f;
                    stage = 0;
                }
            }
            level = std::clamp(level, 0.0f, 1.0f);
        };

        advanceEnvAdsr(modFilterEnv_, modFilterEnvStage_, kFilterEnvAttack, kFilterEnvDecay,
                       kFilterEnvSustain, kFilterEnvRelease);
        advanceEnvAdsr(modModEnv_, modModEnvStage_, kModEnvAttack, kModEnvDecay,
                       kModEnvSustain, kModEnvRelease);

        struct Dest {
            const char* id;
            float base;
            float min;
            float max;
        };
        Dest dests[] = {
            {"filter_cutoff_hz", raw(kFilterCutoffHz), 20.0f, 20000.0f},
            {"vector_x", raw(kVectorX), 0.0f, 1.0f},
            {"vector_y", raw(kVectorY), 0.0f, 1.0f},
            {"chip_cutoff", raw(kChipCutoff), 0.0f, 1.0f},
            {"chip_resonance", raw(kChipResonance), 0.0f, 1.0f},
            {"analog_sat", raw(kAnalogSat), 0.0f, 1.0f},
            {"chorus_mix", raw(kChorusMix), 0.0f, 1.0f},
            {"delay_mix", raw(kDelayMix), 0.0f, 1.0f},
            {"reverb_mix", raw(kReverbMix), 0.0f, 1.0f},
            {"drift_amount", raw(kDriftAmount), 0.0f, 1.0f},
            {"master_gain", raw(kMasterGain), 0.0f, 1.0f},
            {"wave_frame", raw(kWaveFrame), 0.0f, 63.0f},
            {"wave_warp", raw(kWaveWarp), -1.0f, 1.0f},
            {"wave_bend", raw(kWaveBend), -1.0f, 1.0f},
            {"chip_pulse_width", raw(kChipPulseWidth), 0.05f, 0.95f},
            {"chip_pwm_depth", raw(kChipPwmDepth), 0.0f, 1.0f},
            {"chip_pwm_rate", raw(kChipPwmRate), 0.0f, 1.0f},
            {"chip_filter_curve", raw(kChipFilterCurve), 0.0f, 1.0f},
            {"chip_filter_bias", raw(kChipFilterBias), -1.0f, 1.0f},
            {"chip_to_wave_amount", raw(kChipToWaveAmount), 0.0f, 1.0f},
            {"chipify_aliasing", raw(kChipifyAliasing), 0.0f, 1.0f},
            {"voice_filter_reso", raw(kVoiceFilterReso), 0.0f, 1.0f},
        };
        constexpr int kNumDests = static_cast<int>(std::size(dests));

        float offsets[kNumDests] = {};
        const ModMatrix& matrix = modMatrix_[modActive_.load(std::memory_order_acquire)];
        for (const ModSlotState& slot : matrix.slots) {
            if (!slot.enabled || slot.depth == 0.0f) continue;
            if (std::strcmp(slot.source, "off") == 0) continue;
            if (std::strcmp(slot.destination, "off") == 0) continue;
            const float src = shapeModValue(getModSourceValue(slot.source), slot.curve,
                                            slot.bipolar);
            const float contribution = src * slot.depth;
            for (int i = 0; i < kNumDests; ++i) {
                if (modDestMatches(slot.destination, dests[i].id)) offsets[i] += contribution;
            }
        }

        auto scaled = [&](int i) { return offsets[i] * (dests[i].max - dests[i].min); };
        modOffFilterCutoff_ = scaled(0);
        modOffVectorX_ = scaled(1);
        modOffVectorY_ = scaled(2);
        modOffChipCutoff_ = scaled(3);
        modOffChipReso_ = scaled(4);
        modOffAnalogSat_ = scaled(5);
        modOffChorusMix_ = scaled(6);
        modOffDelayMix_ = scaled(7);
        modOffReverbMix_ = scaled(8);
        modOffDriftAmount_ = scaled(9);
        modOffMasterGain_ = scaled(10);
        modOffWaveFrame_ = scaled(11);
        modOffWaveWarp_ = scaled(12);
        modOffWaveBend_ = scaled(13);
        modOffChipPulseWidth_ = scaled(14);
        modOffChipPwmDepth_ = scaled(15);
        modOffChipPwmRate_ = scaled(16);
        modOffChipFilterCurve_ = scaled(17);
        modOffChipFilterBias_ = scaled(18);
        modOffFuseChipToWave_ = scaled(19);
        modOffFuseChipifyAlias_ = scaled(20);
        modOffVoiceFilterReso_ = scaled(21);
    }

    // ------------------------------------------------------------------------
    //  Parameter sync (port of VectorChipProcessor::syncParamsToVoice)
    // ------------------------------------------------------------------------
    void syncParams() noexcept {
        const float masterGain = raw(kMasterGain);
        const float tuneCents = raw(kTuneCents);
        const float attackSeconds = raw(kAttackSeconds);
        const float decaySeconds = raw(kDecaySeconds);
        const float sustainLevel = raw(kSustainLevel);
        const float releaseSeconds = raw(kReleaseSeconds);
        const float filterCutoffHz =
            std::clamp(raw(kFilterCutoffHz) + modOffFilterCutoff_, 20.0f, 20000.0f);
        const float driftAmount = std::clamp(raw(kDriftAmount) + modOffDriftAmount_, 0.0f, 1.0f);
        const float driftRate = raw(kDriftRate);
        const float driftSpread = raw(kDriftSpread);
        const float driftWarmup = raw(kDriftWarmup);
        const float driftAge = raw(kDriftAge);
        const float driftTempCorr = raw(kDriftTempCorr);
        const float driftSeed = raw(kDriftSeed);

        const float waveWarp = std::clamp(raw(kWaveWarp) + modOffWaveWarp_, -1.0f, 1.0f);
        const float waveBend = std::clamp(raw(kWaveBend) + modOffWaveBend_, -1.0f, 1.0f);
        const float voiceFilterReso =
            std::clamp(raw(kVoiceFilterReso) + modOffVoiceFilterReso_, 0.0f, 1.0f);
        const float filterEnvAmt = std::clamp(raw(kFilterEnvAmount), -1.0f, 1.0f);
        const float glideTime = raw(kGlideTime);
        const bool legato = raw(kLegato) >= 0.5f;
        const float bendRange = raw(kBendRange);

        const int unisonVoices = static_cast<int>(raw(kUnisonVoices));
        const float unisonDetune = raw(kUnisonDetune);
        const float unisonSpread = raw(kUnisonSpread);
        const float subLevel = raw(kSubLevel);
        const int subOctave = static_cast<int>(raw(kSubOctave));
        const int subShape = static_cast<int>(raw(kSubShape));
        const int voiceFilterMode = static_cast<int>(raw(kVoiceFilterMode));
        const float voiceFilterDrive = raw(kVoiceFilterDrive);
        const float voiceFilterKt = raw(kVoiceFilterKeytrack);

        const bool chipifyOn = raw(kChipifyEnabled) >= 0.5f;
        const int chipifyBits = static_cast<int>(raw(kChipifyBits));
        const float chipifyAlias =
            std::clamp(raw(kChipifyAliasing) + modOffFuseChipifyAlias_, 0.0f, 1.0f);
        const int c2wMode = static_cast<int>(raw(kChipToWaveMode));
        const float c2wAmt = std::clamp(raw(kChipToWaveAmount) + modOffFuseChipToWave_, 0.0f, 1.0f);
        const int w2cMode = static_cast<int>(raw(kWaveToChipMode));
        const float w2cRate = raw(kWaveToChipRate);
        const bool vecEnvLoop = raw(kVectorEnvLoop) >= 0.5f;

        for (std::size_t idx = 0; idx < voices_.size(); ++idx) {
            auto& slot = voices_[idx];
            auto& v = slot.voice;
            auto& c = slot.chipCore;

            v.setParam(VectorWaves::kMasterGain, masterGain);
            v.setParam(VectorWaves::kTuneCents, tuneCents);
            v.setParam(VectorWaves::kAttackSeconds, attackSeconds);
            v.setParam(VectorWaves::kDecaySeconds, decaySeconds);
            v.setParam(VectorWaves::kSustainLevel, sustainLevel);
            v.setParam(VectorWaves::kReleaseSeconds, releaseSeconds);
            v.setParam(VectorWaves::kFilterCutoffHz, filterCutoffHz);
            v.setParam(VectorWaves::kDriftAmount, driftAmount);
            v.setParam(VectorWaves::kDriftRate, driftRate);
            v.setParam(VectorWaves::kDriftSpread, driftSpread);
            v.setParam(VectorWaves::kDriftWarmup, driftWarmup);
            v.setParam(VectorWaves::kDriftAge, driftAge);
            v.setParam(VectorWaves::kDriftTempCorr, driftTempCorr);
            v.setParam(VectorWaves::kDriftSeed, driftSeed + static_cast<float>(idx * 17));

            v.setWaveWarp(waveWarp);
            v.setWaveBend(waveBend);
            v.setVoiceFilterReso(voiceFilterReso);
            v.setFilterEnvMod(filterEnvAmt * modFilterEnv_ * 4.0f);
            v.setGlideTime(glideTime);
            v.setLegato(legato);
            v.setBendRange(bendRange);
            v.setUnison(unisonVoices, unisonDetune, unisonSpread);
            v.setSubOsc(subLevel, subOctave, subShape);
            v.setVoiceFilterExt(voiceFilterMode, voiceFilterDrive, voiceFilterKt);

            c.setGlideTime(glideTime);
            c.setLegato(legato);
            c.setBendRange(bendRange);

            c.setParam(VectorWaves::kChipFamily, raw(kChipFamily));
            c.setParam(VectorWaves::kChipVariant, raw(kChipVariant));
            c.setParam(VectorWaves::kChipRackInstances, raw(kChipRackInstances));
            c.setParam(VectorWaves::kChipAuthenticTuning, raw(kChipAuthenticTuning));
            c.setParam(VectorWaves::kChipWaveTri, raw(kChipWaveTri));
            c.setParam(VectorWaves::kChipWaveSaw, raw(kChipWaveSaw));
            c.setParam(VectorWaves::kChipWavePulse, raw(kChipWavePulse));
            c.setParam(VectorWaves::kChipWaveNoise, raw(kChipWaveNoise));
            c.setParam(VectorWaves::kChipPulseWidth,
                       std::clamp(raw(kChipPulseWidth) + modOffChipPulseWidth_, 0.0f, 1.0f));
            c.setParam(VectorWaves::kChipAttack, raw(kChipAttack));
            c.setParam(VectorWaves::kChipDecay, raw(kChipDecay));
            c.setParam(VectorWaves::kChipSustain, raw(kChipSustain));
            c.setParam(VectorWaves::kChipRelease, raw(kChipRelease));
            c.setParam(VectorWaves::kChipFilterMode, raw(kChipFilterMode));
            c.setParam(VectorWaves::kChipCutoff,
                       std::clamp(raw(kChipCutoff) + modOffChipCutoff_, 0.0f, 1.0f));
            c.setParam(VectorWaves::kChipReso,
                       std::clamp(raw(kChipResonance) + modOffChipReso_, 0.0f, 1.0f));
            c.setParam(VectorWaves::kChipFilterCurve,
                       std::clamp(raw(kChipFilterCurve) + modOffChipFilterCurve_, 0.0f, 1.0f));
            c.setParam(VectorWaves::kChipFilterBias,
                       std::clamp(raw(kChipFilterBias) + modOffChipFilterBias_, -1.0f, 1.0f));
            c.setParam(VectorWaves::kChipClock, raw(kChipClock));
            c.setParam(VectorWaves::kChipDacBits, raw(kChipDacBits));
            c.setParam(VectorWaves::kChipFmAlgo, raw(kChipFmAlgo));
            c.setParam(VectorWaves::kChipFmFeedback, raw(kChipFmFeedback));
            c.setParam(VectorWaves::kChipNoiseLfsr, raw(kChipNoiseLfsr));
            c.setParam(VectorWaves::kChipWaveRamLen, raw(kChipWaveRamLen));
            c.setParam(VectorWaves::kChipPwmRate,
                       std::clamp(raw(kChipPwmRate) + modOffChipPwmRate_, 0.0f, 1.0f));
            c.setParam(VectorWaves::kChipPwmDepth,
                       std::clamp(raw(kChipPwmDepth) + modOffChipPwmDepth_, 0.0f, 1.0f));
            c.setParam(VectorWaves::kChipNoiseFilterRoute, raw(kChipNoiseFilterRoute));

            c.setParam(VectorWaves::kDriftAmount, driftAmount);
            c.setParam(VectorWaves::kDriftSpread, driftSpread);
            c.setParam(VectorWaves::kDriftRate, driftRate);

            slot.fuse.setChipify(chipifyOn, chipifyBits, chipifyAlias);
            slot.fuse.setChipToWave(c2wMode, c2wAmt);
            slot.fuse.setWaveToChip(w2cMode, w2cRate);
            slot.mixer.setEnvLoop(vecEnvLoop);
        }

        // Studio FX.
        fx_.setChorus(raw(kChorusMix), raw(kChorusRate));
        fx_.setDelay(raw(kDelayMix), raw(kDelayTime));
        fx_.setDelayFeedback(raw(kFxDelayFeedback));
        fx_.setReverb(raw(kReverbMix));
        fx_.setReverbSize(raw(kFxReverbSize));
        fx_.setCompressor(raw(kFxCompAmount));
        fx_.setStereoWidth(raw(kFxStereoWidth));
    }

    // ------------------------------------------------------------------------
    //  Render one chunk into outL_/outR_
    // ------------------------------------------------------------------------
    void renderChunk(int count, float satAmt, float vecX, float vecY) noexcept {
        std::fill_n(outL_.data(), static_cast<std::size_t>(count), 0.0f);
        std::fill_n(outR_.data(), static_cast<std::size_t>(count), 0.0f);

        for (auto& slot : voices_) {
            if (!slot.voice.isActive() && slot.voice.envelopeLevel() < 1e-6f) continue;

            std::fill_n(voiceL_.data(), static_cast<std::size_t>(count), 0.0f);
            std::fill_n(voiceR_.data(), static_cast<std::size_t>(count), 0.0f);
            slot.voice.process(voiceL_.data(), voiceR_.data(), count);

            std::fill_n(chipL_.data(), static_cast<std::size_t>(count), 0.0f);
            std::fill_n(chipR_.data(), static_cast<std::size_t>(count), 0.0f);
            slot.chipCore.process(chipL_.data(), chipR_.data(), count);

            for (int i = 0; i < count; ++i) {
                const std::size_t s = static_cast<std::size_t>(i);
                slot.fuse.processChipify(voiceL_[s], voiceR_[s]);

                if (slot.fuse.checkWaveSync(voiceL_[s])) slot.chipCore.triggerSync();

                int ramIdx = 0;
                std::uint8_t ramNibble = 0;
                if (slot.fuse.checkRamDrive(voiceL_[s], ramIdx, ramNibble)) {
                    slot.chipCore.setWaveRamNibble(ramIdx, ramNibble);
                }

                slot.fuse.applyChipToWave(voiceL_[s], voiceR_[s], chipL_[s], chipR_[s]);
            }

            std::fill_n(mixL_.data(), static_cast<std::size_t>(count), 0.0f);
            std::fill_n(mixR_.data(), static_cast<std::size_t>(count), 0.0f);
            slot.mixer.mix(mixL_.data(), mixR_.data(), voiceL_.data(), voiceR_.data(),
                           chipL_.data(), chipR_.data(), count, vecX, vecY);

            for (int i = 0; i < count; ++i) {
                const std::size_t s = static_cast<std::size_t>(i);
                outL_[s] += mixL_[s];
                outR_[s] += mixR_[s];
            }
        }

        fx_.process(outL_.data(), outR_.data(), count, satAmt, smoothLpfNorm_, smoothMasterGain_);
    }

    void writeOutput(const AudioBlock& audio, int offset, int count) noexcept {
        float* left = audio.channels[0] + offset;
        if (audio.numChannels == 1) {
            for (int i = 0; i < count; ++i) {
                left[i] = 0.5f * (outL_[static_cast<std::size_t>(i)] +
                                 outR_[static_cast<std::size_t>(i)]);
            }
            return;
        }
        float* right = audio.channels[1] + offset;
        for (int i = 0; i < count; ++i) {
            left[i] = outL_[static_cast<std::size_t>(i)];
            right[i] = outR_[static_cast<std::size_t>(i)];
        }
        for (int channel = 2; channel < audio.numChannels; ++channel) {
            if (audio.channels[channel] != nullptr) {
                std::fill_n(audio.channels[channel] + offset, count, 0.0f);
            }
        }
    }

    // ------------------------------------------------------------------------
    //  Mod matrix publication (message thread writes, audio thread reads)
    // ------------------------------------------------------------------------
    void publishModMatrix(const ModMatrix& matrix) {
        const int active = modActive_.load(std::memory_order_relaxed);
        const int next = active ^ 1;
        modMatrix_[static_cast<std::size_t>(next)] = matrix;
        modActive_.store(next, std::memory_order_release);
    }

    // ------------------------------------------------------------------------
    //  UI payload helpers (message thread)
    // ------------------------------------------------------------------------
    void applyAutomationPayload(std::string_view payload) {
        ParamIndex index = kInvalidParam;
        int cc = -1000;
        float lo = -1.0f;
        float hi = -1.0f;
        float slew = -1.0f;

        while (!payload.empty()) {
            const std::size_t end = payload.find(';');
            const std::string_view pair = payload.substr(0, end);
            payload = end == std::string_view::npos ? std::string_view{}
                                                   : payload.substr(end + 1);

            const std::size_t eq = pair.find('=');
            if (eq == std::string_view::npos) continue;
            const std::string_view key = pair.substr(0, eq);
            const std::string_view value = pair.substr(eq + 1);
            if (key == "id") {
                index = params_.find(value);
            } else if (key == "cc") {
                cc = std::atoi(std::string(value).c_str());
            } else if (key == "min") {
                lo = std::strtof(std::string(value).c_str(), nullptr);
            } else if (key == "max") {
                hi = std::strtof(std::string(value).c_str(), nullptr);
            } else if (key == "slew") {
                slew = std::strtof(std::string(value).c_str(), nullptr);
            }
        }
        if (index == kInvalidParam) return;

        AutomationSlot& slot = automation_[static_cast<std::size_t>(index)];
        if (cc != -1000) slot.cc.store(std::clamp(cc, -1, 127), std::memory_order_relaxed);
        if (lo >= 0.0f) slot.minV.store(std::clamp(lo, 0.0f, 1.0f), std::memory_order_relaxed);
        if (hi >= 0.0f) slot.maxV.store(std::clamp(hi, 0.0f, 1.0f), std::memory_order_relaxed);
        if (slew >= 0.0f) {
            slot.slewMs.store(std::clamp(slew, 0.0f, 2000.0f), std::memory_order_relaxed);
        }
        if (slot.minV.load(std::memory_order_relaxed) >
            slot.maxV.load(std::memory_order_relaxed)) {
            const float a = slot.minV.load(std::memory_order_relaxed);
            slot.minV.store(slot.maxV.load(std::memory_order_relaxed), std::memory_order_relaxed);
            slot.maxV.store(a, std::memory_order_relaxed);
        }
    }

    void applyModMatrixPayload(std::string_view payload) {
        ModMatrix matrix = modMatrix_[modActive_.load(std::memory_order_relaxed)];
        int slotIndex = -1;
        std::string_view source;
        std::string_view destination;
        float depth = 0.0f;
        int enabled = -1;
        int bipolar = -1;
        std::uint8_t curve = 0;
        bool hasCurve = false;

        while (!payload.empty()) {
            const std::size_t end = payload.find(';');
            const std::string_view pair = payload.substr(0, end);
            payload = end == std::string_view::npos ? std::string_view{}
                                                   : payload.substr(end + 1);
            const std::size_t eq = pair.find('=');
            if (eq == std::string_view::npos) continue;
            const std::string_view key = pair.substr(0, eq);
            const std::string_view value = pair.substr(eq + 1);
            if (key == "slot") {
                slotIndex = std::atoi(std::string(value).c_str());
            } else if (key == "source") {
                source = value;
            } else if (key == "destination") {
                destination = value;
            } else if (key == "depth") {
                depth = std::strtof(std::string(value).c_str(), nullptr);
            } else if (key == "enabled") {
                enabled = std::atoi(std::string(value).c_str());
            } else if (key == "bipolar") {
                bipolar = std::atoi(std::string(value).c_str());
            } else if (key == "curve") {
                curve = curveFromName(value);
                hasCurve = true;
            }
        }
        if (slotIndex < 0 || slotIndex >= kNumModSlots) return;

        ModSlotState& slot = matrix.slots[static_cast<std::size_t>(slotIndex)];
        if (!source.empty()) copyId(slot.source, source);
        if (!destination.empty()) copyId(slot.destination, destination);
        slot.depth = std::clamp(depth, -1.0f, 1.0f);
        if (enabled >= 0) slot.enabled = enabled != 0;
        if (bipolar >= 0) slot.bipolar = bipolar != 0;
        if (hasCurve) slot.curve = curve;
        publishModMatrix(matrix);
    }

    void loadTablePayload(std::string_view payload, int) {
        std::array<float, 2048> table{};
        int count = 0;
        const char* cursor = payload.data();
        const char* end = payload.data() + payload.size();
        while (cursor < end && count < 2048) {
            char* next = nullptr;
            const float value = std::strtof(cursor, &next);
            if (next == cursor) {
                ++cursor;
                continue;
            }
            table[static_cast<std::size_t>(count++)] = value;
            cursor = next;
        }
        if (count != 2048) return;
        std::copy(table.begin(), table.end(), defaultTable_.begin());
        loadTableFromMessageThread(defaultTable_.data());
    }

    void applyWaveRamPayload(std::string_view payload) {
        int index = 0;
        const char* cursor = payload.data();
        const char* end = payload.data() + payload.size();
        while (cursor < end && index < 32) {
            char* next = nullptr;
            const long value = std::strtol(cursor, &next, 10);
            if (next == cursor) {
                ++cursor;
                continue;
            }
            for (auto& slot : voices_) {
                slot.chipCore.setWaveRamNibble(index, static_cast<int>(std::clamp(value, 0L, 15L)));
            }
            ++index;
            cursor = next;
        }
    }

    bool loadLegacyState(StateReader& reader, std::uint32_t count) {
        if (count > static_cast<std::uint32_t>(kMaxParams)) return false;
        for (std::uint32_t n = 0; n < count; ++n) {
            std::uint64_t id = 0;
            float value = 0.0f;
            if (!reader.readU64(id) || !reader.readF32(value)) return false;
            const ParamIndex index = params_.find(id);
            if (index != kInvalidParam) {
                targets_[static_cast<std::size_t>(index)].store(
                    params_.info(index).clamp(value), std::memory_order_relaxed);
            }
        }
        return true;
    }

    // ---- State constants ----------------------------------------------------
    static constexpr std::uint32_t kStateMagicV2 = 0x32435657u; // "WVC2"
    static constexpr std::uint8_t kAutomationSchemaVersion = 1;
    static constexpr std::uint8_t kModMatrixSchemaVersion = 1;

    // ---- Members -------------------------------------------------------------
    ParamRegistry params_;
    MeterRegistry meters_;
    MeterIndex meterL_ = kInvalidMeter;
    MeterIndex meterR_ = kInvalidMeter;
    MeterIndex meterVoices_ = kInvalidMeter;
    Scope scope_;

    std::array<std::atomic<float>, kNumParams> targets_{};

    std::array<SynthVoiceSlot, kMaxPolyVoices> voices_{};
    std::uint64_t voiceAgeCounter_ = 0;
    std::array<int, 128> heldNotes_{};
    int heldCount_ = 0;

    VectorWaves::Arpeggiator arp_;
    VectorWaves::FxRack fx_;

    double sampleRate_ = kDefaultSampleRate;
    int maxBlockSize_ = kDefaultBlockSize;

    std::vector<float> voiceL_, voiceR_, chipL_, chipR_, mixL_, mixR_, outL_, outR_;
    std::array<float, 2048> defaultTable_{};

    float smoothMasterGain_ = 0.8f;
    float smoothLpfNorm_ = 1.0f;

    // ---- CC automation ----
    std::array<AutomationSlot, kNumParams> automation_{};
    std::atomic<int> learning_{-1};

    // ---- Mod matrix (double-buffered: message writes, audio reads) ----
    std::array<ModMatrix, 2> modMatrix_{};
    std::atomic<int> modActive_{0};

    // ---- Mod sources (audio thread) ----
    float modLfo1Phase_ = 0.0f;
    float modLfo2Phase_ = 0.0f;
    float modLfo1Value_ = 0.0f;
    float modLfo2Value_ = 0.0f;
    float modLfo1SH_ = 0.0f;
    float modLfo2SH_ = 0.0f;
    std::uint32_t modLfo1Rng_ = 1u;
    std::uint32_t modLfo2Rng_ = 2u;
    float modFilterEnv_ = 0.0f;
    float modModEnv_ = 0.0f;
    float modAmpEnv_ = 0.0f;
    int modFilterEnvStage_ = 0;
    int modModEnvStage_ = 0;
    std::atomic<float> modVelocity_{0.0f};
    std::atomic<float> modWheel_{0.0f};
    std::atomic<float> modAftertouch_{0.0f};

    // ---- Block-rate modulation offsets (audio thread) ----
    float modOffFilterCutoff_ = 0.0f;
    float modOffVectorX_ = 0.0f;
    float modOffVectorY_ = 0.0f;
    float modOffChipCutoff_ = 0.0f;
    float modOffChipReso_ = 0.0f;
    float modOffAnalogSat_ = 0.0f;
    float modOffChorusMix_ = 0.0f;
    float modOffDelayMix_ = 0.0f;
    float modOffReverbMix_ = 0.0f;
    float modOffDriftAmount_ = 0.0f;
    float modOffMasterGain_ = 0.0f;
    float modOffWaveFrame_ = 0.0f;
    float modOffWaveWarp_ = 0.0f;
    float modOffWaveBend_ = 0.0f;
    float modOffChipPulseWidth_ = 0.0f;
    float modOffChipPwmDepth_ = 0.0f;
    float modOffChipPwmRate_ = 0.0f;
    float modOffChipFilterCurve_ = 0.0f;
    float modOffChipFilterBias_ = 0.0f;
    float modOffFuseChipToWave_ = 0.0f;
    float modOffFuseChipifyAlias_ = 0.0f;
    float modOffVoiceFilterReso_ = 0.0f;

    int currentProgram_ = 0;
};

} // namespace opk::plugins
