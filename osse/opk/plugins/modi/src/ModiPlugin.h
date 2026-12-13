#pragma once

// Modi on OPK: playable core plus the performance/editor surface (factory
// programs, CC automation, scope, UI state).
//
// The JUCE-free ms::Engine from the Modi project is vendored byte-identical in
// src/modi (Dsp.h + AnalogCore.hpp) and driven through opk::Plugin. Every host
// parameter mirrors ModiProcessor::createLayout() and keeps the permanent
// ParameterIDs::all[] order, so raw(i) is a plain array lookup and the Param
// enum indexes the same slots the engine consumes.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <span>
#include <string>
#include <string_view>

#include <opk/plugin.h>
#include <opk/rt/ScopedNoDenormals.h>
#include <opk/rt/realtime.h>
#include <opk/scope.h>

#include "modi/Dsp.h"
#include "opk_params.generated.h"

namespace opk::plugins {

class ModiPlugin final : public Plugin {
  public:
    // Index order is ParameterIDs::all[] (E:\VST PLUGINS\modi\Source\ParameterIDs.h).
    // The engine's parameter array is indexed by this order: never reorder,
    // insert or rename an entry.
    enum Param : int {
        kOsc1Range = 0,
        kOsc2Range,
        kOsc3Range,
        kOsc1Wave,
        kOsc2Wave,
        kOsc3Wave,
        kOsc2Freq,
        kOsc3Freq,
        kMixOsc1,
        kMixOsc2,
        kMixOsc3,
        kMixNoise,
        kFilterCutoff,
        kFilterRes,
        kFilterDrive,
        kFilterEnv,
        kFilterKeytrack,
        kFenvAttack,
        kFenvDecay,
        kFenvSustain,
        kFenvRelease,
        kAenvAttack,
        kAenvDecay,
        kAenvSustain,
        kAenvRelease,
        kAnalogDrift,
        kMasterVolume,
        kTranspose,
        kVoiceCount,
        kPitchOffset,
        kFineTune,
        kLegato,
        kGlideTime,
        kBendRange,
        kLfo1Rate,
        kLfo1Wave,
        kLfo1Depth,
        kLfo2Rate,
        kLfo2Wave,
        kLfo2Depth,
        kMod1Src,
        kMod1Dst,
        kMod1Amt,
        kMod2Src,
        kMod2Dst,
        kMod2Amt,
        kMod3Src,
        kMod3Dst,
        kMod3Amt,
        kMod4Src,
        kMod4Dst,
        kMod4Amt,
        kMod5Src,
        kMod5Dst,
        kMod5Amt,
        kMod6Src,
        kMod6Dst,
        kMod6Amt,
        kMod7Src,
        kMod7Dst,
        kMod7Amt,
        kMod8Src,
        kMod8Dst,
        kMod8Amt,
        kFxDelayOn,
        kFxDelayMix,
        kFxDelayTime,
        kFxDelayFeedback,
        kFxDelayTone,
        kFxReverbOn,
        kFxReverbMix,
        kFxReverbSize,
        kFxReverbDamp,
        kFxPhaserOn,
        kFxPhaserMix,
        kFxPhaserRate,
        kFxPhaserDepth,
        kFxPhaserFb,
        kFxFlangerOn,
        kFxFlangerMix,
        kFxFlangerDepth,
        kFxFlangerRate,
        kFxFlangerFb,
        kFxSatOn,
        kFxSatDrive,
        kFxSatTone,
        kFxSatMix,
        kFxSatMode,
        kFxFilterOn,
        kFxFilterType,
        kFxFilterCutoff,
        kFxFilterLp,
        kFxFilterHp,
        kFxFilterRes,
        kFxFilterDrive,
        kFxFilterMix,
        kSynthMode,
        kFmRatio,
        kFmIndex,
        kHarmCount,
        kHarmTilt,
        kFoldAmount,
        kUniVoices,
        kUniDetune,
        kCombOn,
        kCombMode,
        kCombBalance,
        kCombDetune,
        kCombSpread,
        kXyX,
        kXyY,
        kXyXDst,
        kXyXAmt,
        kXyYDst,
        kXyYAmt,
        kArpOn,
        kArpMode,
        kArpRate,
        kArpOctaves,
        kArpGate,
        kArpSwing,
        kArpSteps,
        kArpProb,
        kArpAccent,
        kArpLatch,
        kArpBpm,
        kAnaSpread,
        kFmFeed,
        kHarmOdd,
        kFoldBias,
        kUniSub,
        kAnaPwm,
        kFmAlgo,
        kHarmStretch,
        kFoldStages,
        kUniPhase,
        kFilterType,
        kMacro1,
        kMacro2,
        kMacro3,
        kMacro4,
        kMacro5,
        kMacro6,
        kMacro7,
        kMacro8,
        kFxChorusOn,
        kFxChorusMix,
        kFxChorusRate,
        kFxChorusDepth,
        kFxChorusTone,
        kMod1Offset,
        kMod1Lock,
        kMod2Offset,
        kMod2Lock,
        kMod3Offset,
        kMod3Lock,
        kMod4Offset,
        kMod4Lock,
        kMod5Offset,
        kMod5Lock,
        kMod6Offset,
        kMod6Lock,
        kMod7Offset,
        kMod7Lock,
        kMod8Offset,
        kMod8Lock,
        kOscSync,
        kCrossMod,
        kHpfCutoff,
        kNumParams,
    };

    ModiPlugin() noexcept {
        static_assert(opk::generated::kModiParams.size() == kNumParams,
                      "params.json and the Param enum are out of sync");
        opk::generated::registerModiParams(params_);
        opk::generated::registerModiMeters(meters_);
        meterL_ = meters_.find("out.l");
        meterR_ = meters_.find("out.r");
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

    // Waveform feed for the UI scope visualiser.
    Scope* scope() noexcept override { return &scope_; }

    // ---- Factory presets as host programs (ModiProcessor::getFactoryPresets) --
    int numPrograms() const override { return static_cast<int>(std::size(kFactoryPresets)); }

    const char* programName(int index) const override {
        if (index < 0 || index >= static_cast<int>(std::size(kFactoryPresets))) return nullptr;
        return kFactoryPresets[index].name;
    }

    int currentProgram() const override { return currentProgram_; }

    void setProgram(int index) override {
        if (index < 0 || index >= static_cast<int>(std::size(kFactoryPresets))) return;
        currentProgram_ = index;

        // Deterministic recall: untouched parameters return to their default.
        for (int i = 0; i < kNumParams; ++i) {
            targets_[static_cast<std::size_t>(i)].store(params_.info(i).defaultValue,
                                                        std::memory_order_relaxed);
        }
        const FactoryPreset& preset = kFactoryPresets[index];
        for (int n = 0; n < preset.count; ++n) {
            const ParamIndex param = params_.find(preset.values[n].id);
            if (param != kInvalidParam) {
                targets_[static_cast<std::size_t>(param)].store(
                    params_.info(param).clamp(preset.values[n].value),
                    std::memory_order_relaxed);
            }
        }
    }

    // ---- UI surface for the CC automation engine -----------------------------
    // The bridge forwards `action` payloads here; uiStateJson() is posted back
    // as `plugin.state`. Format of `automation.set`:
    //   id=<param>;cc=<n>;min=<0..1>;max=<0..1>;slew=<ms>
    // `automation.learn` arms the next incoming CC for the id in the payload,
    // `automation.clear` unmaps it.
    std::string uiStateJson() override {
        std::string out;
        out.reserve(4096);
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
            out += '"';
            out += params_.info(i).id;
            out += "\":{\"cc\":";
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
            out += '"';
            out += params_.info(learning).id;
            out += '"';
        } else {
            out += "null";
        }
        out += '}';
        return out;
    }

    std::string uiAction(std::string_view actionId, std::string_view payload) override {
        if (actionId == "automation.learn") {
            const ParamIndex index = params_.find(payload);
            learning_.store(index, std::memory_order_relaxed);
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
        }
        return uiStateJson();
    }

    void prepare(const PrepareContext& context) override {
        sampleRate_ = context.sampleRate > 0.0 ? context.sampleRate : kDefaultSampleRate;

        // Same order as ModiProcessor::prepareToPlay: seed the control values,
        // then (re)build the engine, then push the full parameter set.
        syncParams();
        smoothMaster_ = raw(kMasterVolume);
        smoothCutoffHz_ = raw(kFilterCutoff);
        engineParams_.master = smoothMaster_;
        engineParams_.cutoffHz = smoothCutoffHz_;

        engine_.prepare(sampleRate_);
        engine_.setParams(engineParams_);

        reset();
    }

    void reset() override {
        engine_.allNotesOff();
        bendSemis_ = 0.0f;
        engineParams_.bendSemis = 0.0f;
        engine_.setParams(engineParams_);
        for (int i = 0; i < meters_.size(); ++i) {
            meters_.setValue(i, meters_.info(i).min);
        }
        for (AutomationSlot& slot : automation_) {
            slot.target = -1.0f;
            slot.targetWasIdle = true;
        }
        scope_.clear();
    }

    OPK_NONBLOCKING void process(const ProcessContext&, const AudioBlock& audio,
                                 std::span<const Event> events) noexcept override {
        const rt::ScopedNoDenormals noDenormals;
        if (!audio.valid()) return;
        const int frames = audio.numFrames;
        if (frames <= 0) return;

        // 1. Parameter automation (normalised events -> plain targets).
        for (const Event& event : events) {
            if (event.type == EventType::ParamValue && event.param >= 0 &&
                event.param < kNumParams) {
                targets_[static_cast<std::size_t>(event.param)].store(
                    params_.denormalise(event.param, event.value), std::memory_order_relaxed);
            }
        }

        // 1b. MIDI CC automation (ModiProcessor::applyCcAutomation: controllers
        //     move targets before the block's control sync).
        applyCcAutomation(events, frames);

        // 2. One control sync per block, then hand the snapshot to the engine.
        syncParams();
        engine_.setParams(engineParams_);

        // 3. Clear the output (the engine adds into it).
        for (int channel = 0; channel < audio.numChannels; ++channel) {
            if (audio.channels[channel] != nullptr) {
                std::fill_n(audio.channels[channel], static_cast<std::size_t>(frames), 0.0f);
            }
        }

        float* const left = audio.channels[0];
        if (left == nullptr) return;
        float* const right = audio.numChannels > 1 ? audio.channels[1] : nullptr;

        // 4. Render sample-accurately around note/MIDI events, exactly like
        //    ModiProcessor::processBlock splits its render.
        int pos = 0;
        for (const Event& event : events) {
            if (event.type == EventType::ParamValue) continue;
            const int at = std::clamp(static_cast<int>(event.sampleOffset), pos, frames);
            if (at > pos) {
                renderAt(left, right, pos, at - pos);
                pos = at;
            }
            handleEvent(event);
        }
        if (pos < frames) renderAt(left, right, pos, frames - pos);

        // Waveform ring for the UI scope (wait-free; a torn frame is fine).
        for (int i = 0; i < frames; ++i) {
            scope_.write(left[i], right != nullptr ? right[i] : left[i]);
        }

        // Output meters (peak hold per block, dBFS).
        float peakL = 0.0f;
        float peakR = 0.0f;
        for (int i = 0; i < frames; ++i) {
            peakL = std::max(peakL, std::fabs(left[i]));
            peakR = std::max(peakR, std::fabs(right != nullptr ? right[i] : left[i]));
        }
        meters_.setValue(meterL_, 20.0f * std::log10(std::max(peakL, 1e-6f)));
        meters_.setValue(meterR_, 20.0f * std::log10(std::max(peakR, 1e-6f)));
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

    // State payload v2:
    //   u32 magic "MOD2" | u32 paramCount | paramCount x (u64 stableId, f32 plain)
    //   u32 sectionCount | sectionCount x (u32 id, u32 byteSize, bytes)
    // Sections: MOD_MATRIX (schema v2 snapshot; the flat MODn_* parameters stay
    // canonical) and AUTOMATION_<param> (schema v1: version byte + cc/min/max/
    // slew per parameter; the pre-version payload still loads).
    // A legacy payload (u32 count + entries, no magic) migrates on load:
    // parameters are kept, parameters added since stay at their defaults and
    // the automation map starts empty - the same result as APVTS replaceState.
    void saveState(StateWriter& writer) const override {
        writer.writeU32(kStateMagicV2);
        writer.writeU32(static_cast<std::uint32_t>(kNumParams));
        for (int i = 0; i < kNumParams; ++i) {
            writer.writeU64(params_.stableId(i));
            writer.writeF32(targets_[static_cast<std::size_t>(i)].load(std::memory_order_relaxed));
        }

        writer.writeU32(2); // section count

        // ---- MOD_MATRIX (schema v2) ----
        writer.writeU32(kSectionModMatrix);
        writer.writeU32(kModMatrixSectionBytes);
        writer.writeU32(kModMatrixSchemaVersion);
        writer.writeU32(8);
        for (int i = 0; i < 8; ++i) {
            writer.writeU8(static_cast<std::uint8_t>(std::clamp(
                static_cast<int>(std::lround(raw(kModSrcDstAmt[i * 3]))), 0,
                ms::Params::kModSrcCount - 1)));
            writer.writeU8(static_cast<std::uint8_t>(std::clamp(
                static_cast<int>(std::lround(raw(kModSrcDstAmt[i * 3 + 1]))), 0,
                ms::Params::kModDstCount - 1)));
            writer.writeF32(std::clamp(raw(kModSrcDstAmt[i * 3 + 2]), -1.0f, 1.0f));
            writer.writeF32(std::clamp(raw(kModOffsetLock[i * 2]), -1.0f, 1.0f));
            writer.writeU8(raw(kModOffsetLock[i * 2 + 1]) >= 0.5f ? 1 : 0);
        }

        // ---- AUTOMATION_<param> mappings ----
        writer.writeU32(kSectionAutomation);
        writer.writeU32(kAutomationSectionBytes);
        writer.writeU8(kAutomationSchemaVersion);
        writer.writeU32(static_cast<std::uint32_t>(kNumParams));
        for (int i = 0; i < kNumParams; ++i) {
            const AutomationSlot& slot = automation_[static_cast<std::size_t>(i)];
            writer.writeU8(static_cast<std::uint8_t>(
                std::clamp(slot.cc.load(std::memory_order_relaxed) + 1, 0, 128)));
            writer.writeF32(slot.minV.load(std::memory_order_relaxed));
            writer.writeF32(slot.maxV.load(std::memory_order_relaxed));
            writer.writeF32(slot.slewMs.load(std::memory_order_relaxed));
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

        clearAutomation();

        // Forward-compatible sections: unknown ids are skipped by their size.
        std::uint32_t sections = 0;
        if (!reader.readU32(sections)) return false;
        if (sections > 16) return false;
        for (std::uint32_t s = 0; s < sections; ++s) {
            std::uint32_t id = 0;
            std::uint32_t bytes = 0;
            if (!reader.readU32(id) || !reader.readU32(bytes)) return false;
            if (id == kSectionAutomation) {
                if (!loadAutomationSection(reader, bytes)) return false;
            } else if (id == kSectionModMatrix) {
                // Flat MODn_* parameters are canonical (APVTS ignores the
                // original's MOD_MATRIX child too); validate the header only.
                std::uint32_t schema = 0;
                std::uint32_t slots = 0;
                if (bytes < 8) return false;
                if (!reader.readU32(schema) || !reader.readU32(slots)) return false;
                if (schema < 1 || slots > 64) return false;
                if (!reader.skip(bytes - 8)) return false;
            } else {
                if (!reader.skip(bytes)) return false;
            }
        }
        return true;
    }

  private:
    // Mono hosts: the engine is stereo, so fold in fixed chunks that are a
    // multiple of the engine's control rate (16).
    static constexpr int kMonoChunk = 64;

    float raw(int index) const noexcept {
        return targets_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed);
    }

    // ---- CC automation engine (port of ModiProcessor::applyCcAutomation) ----
    // Audio thread. Config fields are atomics (the UI edits them on the message
    // thread); pos/target are audio-thread only. No locks, no allocation.
    void applyCcAutomation(std::span<const Event> events, int frames) noexcept {
        const float blockSecs =
            static_cast<float>(frames) / std::max(8000.0f, static_cast<float>(sampleRate_));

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
            // Unmapping a CC mid-slew stops the ramp (the original closes the
            // host gesture when a mapping disappears).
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

    // v1 payload: u32 count + count x (u64 stableId, f32 plain value).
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
        clearAutomation();
        return true;
    }

    bool loadAutomationSection(StateReader& reader, std::uint32_t bytes) {
        // v1: u8 schemaVersion | u32 count | count x entry.
        // The unversioned payload is 4 bytes shorter, so its count (169 -> 0xA9
        // first byte) can never be mistaken for a version byte.
        if (bytes != kAutomationSectionBytesLegacy) {
            std::uint8_t version = 0;
            if (!reader.readU8(version)) return false;
            if (version != kAutomationSchemaVersion) return false;
        }
        std::uint32_t count = 0;
        if (!reader.readU32(count)) return false;
        if (count != static_cast<std::uint32_t>(kNumParams)) return false;
        if (bytes != kAutomationSectionBytes && bytes != kAutomationSectionBytesLegacy) {
            return false;
        }
        for (std::uint32_t n = 0; n < count; ++n) {
            std::uint8_t cc = 0;
            float lo = 0.0f;
            float hi = 1.0f;
            float slew = 0.0f;
            if (!reader.readU8(cc) || !reader.readF32(lo) || !reader.readF32(hi) ||
                !reader.readF32(slew)) {
                return false;
            }
            AutomationSlot& slot = automation_[n];
            slot.cc.store(static_cast<int>(cc) - 1, std::memory_order_relaxed);
            slot.minV.store(std::min(std::clamp(lo, 0.0f, 1.0f), std::clamp(hi, 0.0f, 1.0f)),
                            std::memory_order_relaxed);
            slot.maxV.store(std::max(std::clamp(lo, 0.0f, 1.0f), std::clamp(hi, 0.0f, 1.0f)),
                            std::memory_order_relaxed);
            slot.slewMs.store(std::clamp(slew, 0.0f, 2000.0f), std::memory_order_relaxed);
        }
        return true;
    }

    void clearAutomation() {
        learning_.store(-1, std::memory_order_relaxed);
        for (AutomationSlot& slot : automation_) {
            slot.cc.store(-1, std::memory_order_relaxed);
            slot.minV.store(0.0f, std::memory_order_relaxed);
            slot.maxV.store(1.0f, std::memory_order_relaxed);
            slot.slewMs.store(0.0f, std::memory_order_relaxed);
            slot.pos = 0.0f;
            slot.target = -1.0f;
            slot.targetWasIdle = true;
        }
    }

    // Message thread: parses `id=<param>;cc=<n>;min=<0..1>;max=<0..1>;slew=<ms>`.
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
        if (slew >= 0.0f) slot.slewMs.store(std::clamp(slew, 0.0f, 2000.0f),
                                           std::memory_order_relaxed);
        if (slot.minV.load(std::memory_order_relaxed) > slot.maxV.load(std::memory_order_relaxed)) {
            const float a = slot.minV.load(std::memory_order_relaxed);
            slot.minV.store(slot.maxV.load(std::memory_order_relaxed), std::memory_order_relaxed);
            slot.maxV.store(a, std::memory_order_relaxed);
        }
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

    void renderAt(float* left, float* right, int offset, int count) noexcept {
        if (right != nullptr) {
            engine_.render(left + offset, right + offset, count);
            return;
        }
        int done = 0;
        while (done < count) {
            const int n = std::min(kMonoChunk, count - done);
            engine_.render(left + offset + done, monoScratch_.data(), n);
            for (int i = 0; i < n; ++i) {
                left[offset + done + i] =
                    0.5f * (left[offset + done + i] + monoScratch_[static_cast<std::size_t>(i)]);
            }
            done += n;
        }
    }

    void setPitchBend14(int value) noexcept {
        bendSemis_ = static_cast<float>(value - 8192) / 8192.0f * 2.0f;
        engineParams_.bendSemis = bendSemis_ * engineParams_.bendRange / 2.0f;
        engine_.setParams(engineParams_);
    }

    void handleEvent(const Event& event) noexcept {
        switch (event.type) {
        case EventType::NoteOn:
            if (event.note >= 0 && event.note <= 127) {
                // JUCE (and Modi through it) treats a velocity-0 note-on as a
                // note-off; keep that host-visible behaviour.
                if (event.value > 0.0f) {
                    engine_.noteOn(event.note, std::clamp(event.value, 0.0f, 1.0f));
                } else {
                    engine_.noteOff(event.note);
                }
            }
            break;
        case EventType::NoteOff:
            if (event.note >= 0 && event.note <= 127) engine_.noteOff(event.note);
            break;
        case EventType::Midi: {
            const int status = event.midi[0] & 0xF0;
            const int data1 = event.midi[1];
            const int data2 = event.midi[2];
            if (status == 0xE0) {
                // Pitch wheel: LSB then MSB, 14-bit centred at 8192.
                setPitchBend14(data1 | (data2 << 7));
            } else if (status == 0xB0) {
                switch (data1) {
                case 64: // sustain
                    engine_.setSustain(data2 >= 64);
                    break;
                case 120: // all sound off
                case 123: // all notes off
                    engine_.allNotesOff();
                    break;
                case 129: // VST3 legacy pitch bend (MSB only, LSB dropped by the adapter)
                    setPitchBend14(data2 << 7);
                    break;
                default:
                    break;
                }
            }
            break;
        }
        default:
            break;
        }
    }

    // Port of ModiProcessor::syncParams(). Reads the plain parameter values;
    // clamps and rounding match the original so the engine sees identical data.
    void syncParams() noexcept {
        auto& p = engineParams_;

        static constexpr int kRangeIds[3] = {kOsc1Range, kOsc2Range, kOsc3Range};
        static constexpr int kWaveIds[3] = {kOsc1Wave, kOsc2Wave, kOsc3Wave};
        static constexpr int kLevelIds[3] = {kMixOsc1, kMixOsc2, kMixOsc3};
        for (int i = 0; i < 3; ++i) {
            p.octave[i] = static_cast<int>(std::lround(raw(kRangeIds[i]))) - 2; // 2 = 8'
            p.wave[i] = std::clamp(static_cast<int>(std::lround(raw(kWaveIds[i]))), 0, 3);
            p.level[i] = raw(kLevelIds[i]);
        }
        p.fineCents[0] = 0.0f;
        p.fineCents[1] = raw(kOsc2Freq);
        p.fineCents[2] = raw(kOsc3Freq);
        p.oscSync = raw(kOscSync) >= 0.5f;
        p.crossMod = raw(kCrossMod);
        p.noise = raw(kMixNoise);

        const float targetCutoff = raw(kFilterCutoff);
        const float targetMaster = raw(kMasterVolume);
        // Block-rate smoothing to reduce zipper/clicks on preset or host jumps.
        smoothCutoffHz_ += (targetCutoff - smoothCutoffHz_) * 0.18f;
        smoothMaster_ += (targetMaster - smoothMaster_) * 0.18f;

        p.cutoffHz = smoothCutoffHz_;
        p.resonance = raw(kFilterRes);
        p.drive = raw(kFilterDrive);
        p.envAmount = raw(kFilterEnv);
        p.keyTrack = raw(kFilterKeytrack);
        p.filterType = std::clamp(static_cast<int>(std::lround(raw(kFilterType))), 0, 3);
        p.hpfCutoffHz = raw(kHpfCutoff);
        p.fA = raw(kFenvAttack);
        p.fD = raw(kFenvDecay);
        p.fS = raw(kFenvSustain);
        p.fR = raw(kFenvRelease);
        p.aA = raw(kAenvAttack);
        p.aD = raw(kAenvDecay);
        p.aS = raw(kAenvSustain);
        p.aR = raw(kAenvRelease);
        p.drift = raw(kAnalogDrift);
        p.master = smoothMaster_; // the engine applies its own 1.15x summing trim
        p.bendRange = raw(kBendRange);
        p.bendSemis = bendSemis_ * p.bendRange / 2.0f;

        // ---- Voice / Articulation ----
        p.transpose = raw(kTranspose);
        p.voiceCount = std::clamp(static_cast<int>(std::lround(raw(kVoiceCount))), 1, 8);
        p.pitchOffset = raw(kPitchOffset);
        p.fineTune = raw(kFineTune);
        p.legato = raw(kLegato);
        p.glideTime = raw(kGlideTime);

        // ---- LFOs ----
        p.lfo1Rate = raw(kLfo1Rate);
        p.lfo1Wave = static_cast<int>(std::lround(raw(kLfo1Wave)));
        p.lfo1Depth = raw(kLfo1Depth);
        p.lfo2Rate = raw(kLfo2Rate);
        p.lfo2Wave = static_cast<int>(std::lround(raw(kLfo2Wave)));
        p.lfo2Depth = raw(kLfo2Depth);

        // ---- Mod Matrix ----
        for (int i = 0; i < 8; ++i) {
            p.mod[i].src = std::clamp(static_cast<int>(std::lround(raw(kModSrcDstAmt[i * 3]))), 0,
                                     ms::Params::kModSrcCount - 1);
            p.mod[i].dst = std::clamp(
                static_cast<int>(std::lround(raw(kModSrcDstAmt[i * 3 + 1]))), 0,
                ms::Params::kModDstCount - 1);
            p.mod[i].amt = std::clamp(raw(kModSrcDstAmt[i * 3 + 2]), -1.0f, 1.0f);
            p.mod[i].offset = std::clamp(raw(kModOffsetLock[i * 2]), -1.0f, 1.0f);
            p.mod[i].locked = raw(kModOffsetLock[i * 2 + 1]) >= 0.5f;
        }

        // ---- Macros ----
        for (int i = 0; i < 8; ++i) {
            p.macro[i] = std::clamp(raw(kMacroIds[i]), 0.0f, 1.0f);
        }

        // ---- FX ----
        p.fxDelayOn = raw(kFxDelayOn) >= 0.5f;
        p.fxDelayMix = raw(kFxDelayMix);
        p.fxDelayTime = raw(kFxDelayTime);
        p.fxDelayFb = raw(kFxDelayFeedback);
        p.fxDelayTone = raw(kFxDelayTone);
        p.fxReverbOn = raw(kFxReverbOn) >= 0.5f;
        p.fxReverbMix = raw(kFxReverbMix);
        p.fxReverbSize = raw(kFxReverbSize);
        p.fxReverbDamp = raw(kFxReverbDamp);
        p.fxPhaserOn = raw(kFxPhaserOn) >= 0.5f;
        p.fxPhaserMix = raw(kFxPhaserMix);
        p.fxPhaserRate = raw(kFxPhaserRate);
        p.fxPhaserDepth = raw(kFxPhaserDepth);
        p.fxPhaserFb = raw(kFxPhaserFb);
        p.fxFlangerOn = raw(kFxFlangerOn) >= 0.5f;
        p.fxFlangerMix = raw(kFxFlangerMix);
        p.fxFlangerDepth = raw(kFxFlangerDepth);
        p.fxFlangerRate = raw(kFxFlangerRate);
        p.fxFlangerFb = raw(kFxFlangerFb);
        p.fxChorusOn = raw(kFxChorusOn) >= 0.5f;
        p.fxChorusMix = raw(kFxChorusMix);
        p.fxChorusRate = raw(kFxChorusRate);
        p.fxChorusDepth = raw(kFxChorusDepth);
        p.fxChorusTone = raw(kFxChorusTone);
        p.fxSatOn = raw(kFxSatOn) >= 0.5f;
        p.fxSatDrive = raw(kFxSatDrive);
        p.fxSatTone = raw(kFxSatTone);
        p.fxSatMix = raw(kFxSatMix);
        p.fxSatMode = static_cast<int>(std::lround(raw(kFxSatMode)));
        p.fxFilterOn = raw(kFxFilterOn) >= 0.5f;
        p.fxFilterType = static_cast<int>(std::lround(raw(kFxFilterType)));
        p.fxFilterCutoff = raw(kFxFilterCutoff);
        p.fxFilterLp = raw(kFxFilterLp);
        p.fxFilterHp = raw(kFxFilterHp);
        p.fxFilterRes = raw(kFxFilterRes);
        p.fxFilterDrive = raw(kFxFilterDrive);
        p.fxFilterMix = raw(kFxFilterMix);

        // ---- Synthesis engine ----
        p.synthMode = std::clamp(static_cast<int>(std::lround(raw(kSynthMode))), 0, 4);
        p.fmRatio = raw(kFmRatio);
        p.fmIndex = raw(kFmIndex);
        p.harmCount = std::clamp(static_cast<int>(std::lround(raw(kHarmCount))), 1, 16);
        p.harmTilt = raw(kHarmTilt);
        p.foldAmount = raw(kFoldAmount);
        p.uniVoices = std::clamp(static_cast<int>(std::lround(raw(kUniVoices))), 1, 7);
        p.uniDetune = raw(kUniDetune);
        p.anaSpread = raw(kAnaSpread);
        p.fmFeed = raw(kFmFeed);
        p.harmOdd = raw(kHarmOdd);
        p.foldBias = raw(kFoldBias);
        p.uniSub = raw(kUniSub);
        p.anaPwm = raw(kAnaPwm);
        p.fmAlgo = std::clamp(static_cast<int>(std::lround(raw(kFmAlgo))), 0, 2);
        p.harmStretch = raw(kHarmStretch);
        p.foldStages = std::clamp(static_cast<int>(std::lround(raw(kFoldStages))), 1, 4);
        p.uniPhase = raw(kUniPhase);

        // ---- Combinator ----
        p.combOn = raw(kCombOn) >= 0.5f;
        p.combMode = std::clamp(static_cast<int>(std::lround(raw(kCombMode))), 0, 3);
        p.combBalance = raw(kCombBalance);
        p.combDetune = raw(kCombDetune);
        p.combSpread = raw(kCombSpread);

        // ---- XY macro pad ----
        p.xyX = raw(kXyX);
        p.xyY = raw(kXyY);
        p.xyXDst = std::clamp(static_cast<int>(std::lround(raw(kXyXDst))), 0, 5);
        p.xyYDst = std::clamp(static_cast<int>(std::lround(raw(kXyYDst))), 0, 5);
        p.xyXAmt = raw(kXyXAmt);
        p.xyYAmt = raw(kXyYAmt);

        // ---- Arpeggiator ----
        p.arpOn = raw(kArpOn) >= 0.5f;
        p.arpMode = std::clamp(static_cast<int>(std::lround(raw(kArpMode))), 0, 5);
        p.arpRate = std::clamp(static_cast<int>(std::lround(raw(kArpRate))), 0, 7);
        p.arpOctaves = std::clamp(static_cast<int>(std::lround(raw(kArpOctaves))), 1, 4);
        p.arpSteps = std::clamp(static_cast<int>(std::lround(raw(kArpSteps))), 1, 16);
        p.arpGate = raw(kArpGate);
        p.arpSwing = raw(kArpSwing);
        p.arpProb = raw(kArpProb);
        p.arpAccent = raw(kArpAccent);
        p.arpLatch = raw(kArpLatch) >= 0.5f;
        p.arpBpm = raw(kArpBpm);
    }

    // ---- State payload (v2 sections) ----
    static constexpr std::uint32_t kStateMagicV2 = 0x32444F4Du;      // "MOD2"
    static constexpr std::uint32_t kSectionModMatrix = 0x4D444F4Du;  // "MODM"
    static constexpr std::uint32_t kSectionAutomation = 0x4F545541u; // "AUTO"
    static constexpr std::uint32_t kModMatrixSchemaVersion = 2;
    static constexpr std::uint32_t kModMatrixSectionBytes = 8 + 8 * 11;
    static constexpr std::uint8_t kAutomationSchemaVersion = 1;
    static constexpr std::uint32_t kAutomationSectionBytes =
        1u + 4u + static_cast<std::uint32_t>(kNumParams) * 13u;
    // Pre-version payload (u32 count + entries), still accepted on load.
    static constexpr std::uint32_t kAutomationSectionBytesLegacy =
        4u + static_cast<std::uint32_t>(kNumParams) * 13u;

    // ---- CC automation state ----
    // Config fields are atomics: the UI (message thread) edits them while the
    // audio thread reads them. pos/target/targetWasIdle are audio-thread only.
    struct AutomationSlot {
        std::atomic<int> cc{-1}; // -1 = not mapped
        std::atomic<float> minV{0.0f};
        std::atomic<float> maxV{1.0f};
        std::atomic<float> slewMs{0.0f};
        float pos = 0.0f;
        float target = -1.0f;
        bool targetWasIdle = true;
    };

    // ---- Factory presets (ModiProcessor::getFactoryPresets, ids lowercased) --
    struct PresetValue {
        const char* id;
        float value;
    };
    struct FactoryPreset {
        const char* name;
        const PresetValue* values;
        int count;
    };

    static constexpr PresetValue kWarmPad[] = {
        {"filter_cutoff", 1200.0f}, {"filter_res", 0.18f},   {"filter_env", 0.25f},
        {"filter_drive", 0.15f},    {"aenv_attack", 0.35f},  {"aenv_decay", 0.6f},
        {"aenv_sustain", 0.85f},    {"aenv_release", 1.2f},  {"fenv_attack", 0.25f},
        {"fenv_decay", 0.8f},       {"fenv_sustain", 0.35f}, {"fenv_release", 1.0f},
        {"mix_osc1", 0.85f},        {"mix_osc2", 0.7f},      {"mix_osc3", 0.4f},
        {"analog_drift", 0.45f},    {"lfo1_rate", 0.35f},    {"lfo1_depth", 0.18f},
        {"lfo2_rate", 0.12f},       {"lfo2_depth", 0.12f},   {"fx_reverb_on", 1.0f},
        {"fx_reverb_mix", 0.28f},   {"fx_reverb_size", 0.72f},
        {"fx_reverb_damp", 0.45f},  {"fx_chorus_on", 1.0f},  {"fx_chorus_mix", 0.22f},
        {"fx_chorus_rate", 0.25f},  {"fx_chorus_depth", 0.35f},
    };

    static constexpr PresetValue kPluckBass[] = {
        {"filter_cutoff", 420.0f}, {"filter_res", 0.38f},   {"filter_env", 0.72f},
        {"filter_drive", 0.35f},   {"aenv_attack", 0.001f}, {"aenv_decay", 0.22f},
        {"aenv_sustain", 0.15f},   {"aenv_release", 0.12f}, {"fenv_attack", 0.001f},
        {"fenv_decay", 0.18f},     {"fenv_sustain", 0.05f}, {"fenv_release", 0.1f},
        {"mix_osc1", 0.9f},        {"mix_osc2", 0.55f},     {"mix_osc3", 0.2f},
        {"osc2_freq", -12.0f},     {"master_volume", 0.78f},
        {"fx_sat_on", 1.0f},       {"fx_sat_drive", 0.28f}, {"fx_sat_mix", 0.35f},
    };

    static constexpr PresetValue kBrightLead[] = {
        {"filter_cutoff", 5200.0f}, {"filter_res", 0.2f},    {"filter_env", 0.35f},
        {"filter_drive", 0.22f},    {"aenv_attack", 0.01f},  {"aenv_decay", 0.25f},
        {"aenv_sustain", 0.82f},    {"aenv_release", 0.22f}, {"fenv_attack", 0.01f},
        {"fenv_decay", 0.2f},       {"fenv_sustain", 0.45f}, {"fenv_release", 0.2f},
        {"mix_osc1", 0.85f},        {"mix_osc2", 0.75f},     {"mix_osc3", 0.15f},
        {"osc2_freq", 7.0f},        {"legato", 0.8f},        {"glide_time", 0.06f},
        {"fx_delay_on", 1.0f},      {"fx_delay_mix", 0.18f},
        {"fx_delay_time", 0.28f},   {"fx_delay_feedback", 0.28f},
    };

    static constexpr PresetValue kAmbientDrift[] = {
        {"filter_cutoff", 900.0f},  {"filter_res", 0.12f},   {"filter_env", 0.18f},
        {"aenv_attack", 0.8f},      {"aenv_decay", 1.2f},    {"aenv_sustain", 0.9f},
        {"aenv_release", 2.5f},     {"fenv_attack", 0.6f},   {"fenv_decay", 1.5f},
        {"fenv_sustain", 0.4f},     {"fenv_release", 2.0f},  {"analog_drift", 0.65f},
        {"lfo1_rate", 0.12f},       {"lfo1_depth", 0.25f},   {"fx_reverb_on", 1.0f},
        {"fx_reverb_mix", 0.42f},   {"fx_reverb_size", 0.9f},
        {"fx_reverb_damp", 0.35f},  {"fx_delay_on", 1.0f},   {"fx_delay_mix", 0.2f},
        {"fx_delay_time", 0.45f},   {"fx_delay_feedback", 0.45f},
    };

    static constexpr FactoryPreset kFactoryPresets[] = {
        {"Init (Default)", nullptr, 0},
        {"Warm Pad", kWarmPad, static_cast<int>(sizeof(kWarmPad) / sizeof(kWarmPad[0]))},
        {"Pluck Bass", kPluckBass, static_cast<int>(sizeof(kPluckBass) / sizeof(kPluckBass[0]))},
        {"Bright Lead", kBrightLead,
         static_cast<int>(sizeof(kBrightLead) / sizeof(kBrightLead[0]))},
        {"Ambient Drift", kAmbientDrift,
         static_cast<int>(sizeof(kAmbientDrift) / sizeof(kAmbientDrift[0]))},
    };

    ParamRegistry params_;
    MeterRegistry meters_;
    MeterIndex meterL_ = kInvalidMeter;
    MeterIndex meterR_ = kInvalidMeter;
    std::array<std::atomic<float>, kNumParams> targets_{};

    std::array<AutomationSlot, kNumParams> automation_{};
    std::atomic<int> learning_{-1};
    Scope scope_;
    int currentProgram_ = 0;

    ms::Engine engine_;
    ms::Params engineParams_;
    double sampleRate_ = kDefaultSampleRate;

    float bendSemis_ = 0.0f;
    float smoothMaster_ = 0.7f;
    float smoothCutoffHz_ = 1000.0f;

    std::array<float, kMonoChunk> monoScratch_{};

    // Mod-matrix and macro slots in all[] order (they are not contiguous in
    // the middle of the list, so name them here instead of doing arithmetic).
    static constexpr int kModSrcDstAmt[24] = {
        kMod1Src, kMod1Dst, kMod1Amt, kMod2Src, kMod2Dst, kMod2Amt,
        kMod3Src, kMod3Dst, kMod3Amt, kMod4Src, kMod4Dst, kMod4Amt,
        kMod5Src, kMod5Dst, kMod5Amt, kMod6Src, kMod6Dst, kMod6Amt,
        kMod7Src, kMod7Dst, kMod7Amt, kMod8Src, kMod8Dst, kMod8Amt,
    };
    static constexpr int kModOffsetLock[16] = {
        kMod1Offset, kMod1Lock, kMod2Offset, kMod2Lock, kMod3Offset, kMod3Lock,
        kMod4Offset, kMod4Lock, kMod5Offset, kMod5Lock, kMod6Offset, kMod6Lock,
        kMod7Offset, kMod7Lock, kMod8Offset, kMod8Lock,
    };
    static constexpr int kMacroIds[8] = {kMacro1, kMacro2, kMacro3, kMacro4,
                                        kMacro5, kMacro6, kMacro7, kMacro8};
};

} // namespace opk::plugins
