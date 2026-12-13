#pragma once

// 808 Designer on OPK.
//
// Ported from the JUCE plugin E:\VST PLUGINS\808-Designer\source\808-designer
// (behavioural reference: the 62-parameter APVTS layout, the voice/effects
// process loop, the factory presets, the sample layer and the state chunk).
// The DSP lives in Designer808Dsp.h; the sample layer in Designer808Sample.h.
//
// The original web UI talked to the processor through a command bridge
// (browseSample / clearSample / setCube / applyPreset / randomize / noteOn /
// noteOff). On OPK the parameters and the keybed go through the standard
// bridge, and the remaining console actions are exposed as uiAction()s
// (`loadSample`, `clearSample`, `randomize`, `init`) used by surface.json.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

#include <opk/plugin.h>
#include <opk/rt/ScopedNoDenormals.h>
#include <opk/rt/realtime.h>
#include <opk/scope.h>

#include "opk_params.generated.h"

#include "Designer808Dsp.h"
#include "Designer808Sample.h"

namespace opk::plugins {

using designer808::Drum808Engine;
using designer808::EngineParams;
using designer808::SampleSlot;
using designer808::SampleView;

class Designer808Plugin final : public Plugin {
  public:
    // params.json order (codegen emits the same order). Permanent.
    enum Param : int {
        kSubLevel = 0,
        kSuperLevel,
        kSampleLevel,
        kBlendMode,
        kBlendMorph,
        kSubWave,
        kTune,
        kPitchDrop,
        kPitchDecay,
        kAttack,
        kDecay,
        kBody,
        kPunch,
        kNoise,
        kEnvCurve,
        kGlideMode,
        kGlideTime,
        kSuperMode,
        kSuperDrive,
        kSuperWidth,
        kSampleOn,
        kSampleTune,
        kSampleStart,
        kSampleRoot,
        kSampleReverse,
        kFilterMode,
        kCutoff,
        kResonance,
        kFilterEnv,
        kFilterDrive,
        kSatOn,
        kSatType,
        kSatDrive,
        kSatMix,
        kSatMulti,
        kSatLow,
        kSatMid,
        kSatHigh,
        kCompOn,
        kCompAmount,
        kCompAttack,
        kCompRelease,
        kCompMix,
        kCompMulti,
        kCompLow,
        kCompMid,
        kCompHigh,
        kEqOn,
        kEqLow,
        kEqMid,
        kEqHigh,
        kEqMidFreq,
        kEqMulti,
        kWidth,
        kMonoBelow,
        kOutGain,
        kClipCeiling,
        kCubeX,
        kCubeY,
        kCubeZ,
        kCubeMorph,
        kCubeBend,
        kNumParams,
    };

    Designer808Plugin() noexcept {
        static_assert(opk::generated::kDesigner808Params.size() ==
                          static_cast<std::size_t>(kNumParams),
                      "params.json and the Param enum are out of sync");
        opk::generated::registerDesigner808Params(params_);
        opk::generated::registerDesigner808Meters(meters_);
        meterL_ = meters_.find("out.l");
        meterR_ = meters_.find("out.r");
        meterVoices_ = meters_.find("voices");

        for (int i = 0; i < kNumParams; ++i) {
            targets_[static_cast<std::size_t>(i)].store(params_.info(i).defaultValue,
                                                        std::memory_order_relaxed);
        }
        random_.seed(0x08080808u);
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

    // ------------------------------------------------------------- lifecycle
    void prepare(const PrepareContext& context) override {
        sampleRate_ = context.sampleRate > 0.0 ? context.sampleRate : kDefaultSampleRate;
        maxBlockSize_ = context.maxBlockSize > 0 ? context.maxBlockSize : kDefaultBlockSize;
        engine_.prepare(sampleRate_);
        reset();
    }

    void reset() override {
        engine_.reset();
        controlCounter_ = 0;
        peakHoldL_ = 0.0f;
        peakHoldR_ = 0.0f;
        refreshParams();
        engine_.beginBlock(engineParams_);
        for (int i = 0; i < meters_.size(); ++i) meters_.setValue(i, meters_.info(i).min);
        scope_.clear();
    }

    OPK_NONBLOCKING void process(const ProcessContext& context, const AudioBlock& audio,
                                 std::span<const Event> events) noexcept override {
        const rt::ScopedNoDenormals noDenormals;
        (void)context;
        if (!audio.valid() || audio.numFrames <= 0) return;
        float* left = audio.channels[0];
        if (left == nullptr) return;
        float* right = audio.numChannels > 1 ? audio.channels[1] : nullptr;

        const SampleView* sample = sampleSlot_.beginBlock();

        std::size_t eventIndex = 0;
        float blockPeakL = 0.0f;
        float blockPeakR = 0.0f;

        for (int i = 0; i < audio.numFrames; ++i) {
            // Note events read the parameter snapshot (tune, glide, ...), so
            // refresh it before the offset-0 event batch.
            if (i == 0) refreshParams();
            while (eventIndex < events.size() &&
                   static_cast<int>(events[eventIndex].sampleOffset) <= i) {
                handleEvent(events[eventIndex]);
                ++eventIndex;
            }

            if (i == 0) {
                engine_.beginBlock(engineParams_);
            } else if ((controlCounter_ & 15) == 0) {
                refreshParams();
            }
            ++controlCounter_;

            float l = 0.0f;
            float r = 0.0f;
            engine_.renderSample(engineParams_, sample, l, r);

            left[i] = l;
            if (right != nullptr) right[i] = r;
            for (int channel = 2; channel < audio.numChannels; ++channel) {
                if (audio.channels[channel] != nullptr)
                    audio.channels[channel][i] = 0.5f * (l + r);
            }

            blockPeakL = std::max(blockPeakL, std::fabs(l));
            blockPeakR = std::max(blockPeakR, std::fabs(r));
            scope_.write(l, r);
        }

        sampleSlot_.endBlock();

        // Same peak-hold decay as the original's uiOutPeak.
        peakHoldL_ = std::max(blockPeakL, peakHoldL_ * 0.996f);
        peakHoldR_ = std::max(blockPeakR, peakHoldR_ * 0.996f);
        meters_.setValue(meterL_, 20.0f * std::log10(std::max(peakHoldL_, 1.0e-6f)));
        meters_.setValue(meterR_, 20.0f * std::log10(std::max(peakHoldR_, 1.0e-6f)));
        meters_.setValue(meterVoices_, static_cast<float>(engine_.activeVoices()));
    }

    // ---------------------------------------------------------------- params
    void paramChanged(ParamIndex index, float plainValue) noexcept override {
        setParamPlain(index, plainValue);
    }

    float paramValue(ParamIndex index) const noexcept override {
        if (index < 0 || index >= kNumParams) return 0.0f;
        return targets_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed);
    }

    // ---------------------------------------------------------------- state
    // Payload v1: u32 magic "D801" | u32 count |
    //             count x (u64 stableId, f32 plain) | string samplePath
    void saveState(StateWriter& writer) const override {
        writer.writeU32(kStateMagic);
        writer.writeU32(static_cast<std::uint32_t>(kNumParams));
        for (int i = 0; i < kNumParams; ++i) {
            writer.writeU64(params_.stableId(i));
            writer.writeF32(targets_[static_cast<std::size_t>(i)].load(std::memory_order_relaxed));
        }
        writer.writeString(sampleSlot_.path());
    }

    bool loadState(StateReader& reader) override {
        std::uint32_t magic = 0;
        std::uint32_t count = 0;
        if (!reader.readU32(magic) || magic != kStateMagic) return false;
        if (!reader.readU32(count) || count > static_cast<std::uint32_t>(kMaxParams)) return false;

        for (std::uint32_t n = 0; n < count; ++n) {
            std::uint64_t id = 0;
            float value = 0.0f;
            if (!reader.readU64(id) || !reader.readF32(value)) return false;
            const ParamIndex index = params_.find(id);
            if (index != kInvalidParam && std::isfinite(value))
                setParamPlain(index, value);
        }

        std::string_view samplePath;
        if (!reader.readString(samplePath)) return false;
        if (!samplePath.empty()) {
            std::string error;
            (void)sampleSlot_.loadFile(std::string(samplePath), error);
        }
        refreshParams();
        return true;
    }

    // -------------------------------------------------------------- programs
    // The original factory preset bank, as host programs. The preset widget in
    // surface.json recalls them through the adapter's program.set action.
    int numPrograms() const override { return kNumPresets; }

    const char* programName(int index) const override {
        if (index < 0 || index >= kNumPresets) return nullptr;
        return presetBank()[static_cast<std::size_t>(index)].name;
    }

    int currentProgram() const override { return currentProgram_; }

    void setProgram(int index) override {
        if (index < 0 || index >= kNumPresets) return;
        currentProgram_ = index;

        // Deterministic recall: untouched parameters return to their defaults.
        for (int i = 0; i < kNumParams; ++i) {
            targets_[static_cast<std::size_t>(i)].store(params_.info(i).defaultValue,
                                                        std::memory_order_relaxed);
        }
        const FactoryPreset& preset = presetBank()[static_cast<std::size_t>(index)];
        for (int n = 0; n < preset.count; ++n) {
            const ParamIndex param = params_.find(preset.values[n].id);
            if (param != kInvalidParam) {
                targets_[static_cast<std::size_t>(param)].store(
                    params_.info(param).clamp(preset.values[n].value),
                    std::memory_order_relaxed);
            }
        }
        refreshParams();
    }

    // ------------------------------------------------------------- UI bridge
    std::string uiStateJson() override {
        std::string out = "{\"sample\":{\"name\":\"";
        appendEscaped(out, sampleSlot_.name());
        out += "\",\"path\":\"";
        appendEscaped(out, sampleSlot_.path());
        out += "\",\"loaded\":";
        out += sampleSlot_.hasSample() ? "true" : "false";
        out += "},\"voices\":";
        out += std::to_string(engine_.activeVoices());
        out += ",\"program\":";
        out += std::to_string(currentProgram_);
        if (!lastError_.empty()) {
            out += ",\"error\":\"";
            appendEscaped(out, lastError_);
            out += "\"";
        }
        out += "}";
        return out;
    }

    std::string uiAction(std::string_view actionId, std::string_view payload) override {
        if (actionId == "loadSample") {
            if (!payload.empty()) {
                std::string error;
                if (sampleSlot_.loadFile(std::string(payload), error)) {
                    lastError_.clear();
                    setParamPlain(kSampleOn, 1.0f);
                    if (paramValue(kSampleLevel) < 0.01f)
                        setParamPlain(kSampleLevel, 0.8f);
                } else {
                    lastError_ = error.empty() ? "could not decode sample" : error;
                }
            }
        } else if (actionId == "clearSample") {
            sampleSlot_.clear();
            lastError_.clear();
            setParamPlain(kSampleOn, 0.0f);
        } else if (actionId == "randomize") {
            applySmartRandomize();
        } else if (actionId == "init") {
            for (int i = 0; i < kNumParams; ++i) {
                targets_[static_cast<std::size_t>(i)].store(params_.info(i).defaultValue,
                                                            std::memory_order_relaxed);
            }
            currentProgram_ = 0;
            refreshParams();
        }
        return uiStateJson();
    }

    // ------------------------------------------------------------ test hooks
    static constexpr std::uint32_t kStateMagic = 0x31303844u; // "D801"

    bool loadSampleFromMemory(const std::uint8_t* data, std::size_t size, std::string name,
                              std::string& error) {
        return sampleSlot_.loadMemory(data, size, std::move(name), error);
    }
    const SampleSlot& sampleSlot() const noexcept { return sampleSlot_; }
    Drum808Engine& engine() noexcept { return engine_; }
    void triggerNoteOn(int note, float velocity) noexcept {
        engine_.noteOn(std::clamp(note, 0, 127),
                       static_cast<double>(std::clamp(velocity, 0.0f, 1.0f)), engineParams_);
    }
    void triggerNoteOff(int note) noexcept { engine_.noteOff(std::clamp(note, 0, 127)); }

  private:
    struct PresetValue {
        const char* id;
        float value;
    };
    struct FactoryPreset {
        const char* name;
        const PresetValue* values;
        int count;
    };

    static constexpr int kNumPresets = 18;

    static const FactoryPreset* presetBank() {
        static const PresetValue classic808[] = {
            {"sub.wave", 2},    {"tune", 0},        {"pitch.drop", 18}, {"pitch.decay", 45},
            {"attack", 1},      {"decay", 1.8f},    {"body", 55},       {"punch", 30},
            {"sat.drive", 12},  {"cutoff", 8000},   {"sub.level", 0.95f}, {"super.level", 0.35f}};
        static const PresetValue deepSub[] = {
            {"sub.wave", 0},    {"tune", -5},       {"pitch.drop", 8},  {"pitch.decay", 70},
            {"decay", 3.2f},    {"body", 75},      {"punch", 15},      {"cutoff", 3500},
            {"resonance", 8},   {"sub.level", 1.1f}, {"super.level", 0.5f}};
        static const PresetValue trapBoom[] = {
            {"sub.wave", 2},    {"tune", -2},       {"pitch.drop", 28}, {"pitch.decay", 35},
            {"decay", 2.4f},    {"punch", 55},     {"sat.on", 1},      {"sat.type", 2},
            {"sat.drive", 28},  {"cutoff", 9500},  {"sub.level", 1.0f}, {"super.level", 0.55f}};
        static const PresetValue punchyShort[] = {
            {"sub.wave", 3},    {"tune", 2},        {"pitch.drop", 24}, {"pitch.decay", 20},
            {"decay", 0.45f},   {"body", 20},      {"punch", 70},      {"sat.drive", 18},
            {"cutoff", 12000},  {"sub.level", 0.9f}, {"super.level", 0.2f}};
        static const PresetValue longTail[] = {
            {"sub.wave", 0},    {"tune", 0},        {"pitch.drop", 10}, {"pitch.decay", 90},
            {"decay", 5.5f},    {"body", 85},      {"punch", 12},      {"cutoff", 6000},
            {"sub.level", 1.0f}, {"super.level", 0.4f}};
        static const PresetValue dirty808[] = {
            {"sub.wave", 2},    {"pitch.drop", 22}, {"pitch.decay", 30}, {"decay", 1.6f},
            {"punch", 45},      {"sat.on", 1},      {"sat.type", 1},    {"sat.drive", 55},
            {"sat.mix", 85},    {"cutoff", 10000},  {"resonance", 18}};
        static const PresetValue tapeWarm[] = {
            {"sub.wave", 2},    {"pitch.drop", 14}, {"pitch.decay", 55}, {"decay", 2.2f},
            {"body", 65},       {"sat.on", 1},      {"sat.type", 2},    {"sat.drive", 22},
            {"sat.mix", 70},    {"eq.on", 1},       {"eq.low", 2},      {"eq.high", -1.5f}};
        static const PresetValue drillSlide[] = {
            {"sub.wave", 2},    {"tune", -1},       {"pitch.drop", 30}, {"pitch.decay", 60},
            {"decay", 2.0f},    {"glide.mode", 2},  {"glide.time", 180}, {"punch", 40},
            {"sat.type", 4},    {"sat.drive", 20},  {"sub.level", 1.0f}, {"super.level", 0.6f}};
        static const PresetValue rnbSmooth[] = {
            {"sub.wave", 0},    {"tune", 0},        {"pitch.drop", 6},  {"pitch.decay", 80},
            {"decay", 2.8f},    {"body", 70},      {"punch", 18},      {"cutoff", 5000},
            {"resonance", 6},   {"sat.on", 1},      {"sat.type", 0},    {"sat.drive", 8}};
        static const PresetValue spinz808[] = {
            {"sub.wave", 2},    {"tune", -3},       {"pitch.drop", 20}, {"pitch.decay", 40},
            {"decay", 2.6f},    {"body", 60},      {"punch", 35},      {"sat.drive", 16},
            {"cutoff", 8500},   {"super.level", 0.5f}, {"super.mode", 0}};
        static const PresetValue zay808[] = {
            {"sub.wave", 2},    {"tune", 0},        {"pitch.drop", 16}, {"pitch.decay", 35},
            {"decay", 1.4f},    {"body", 45},      {"punch", 50},      {"sat.drive", 20},
            {"cutoff", 11000},  {"super.level", 0.3f}};
        static const PresetValue distortedBass[] = {
            {"sub.wave", 3},    {"pitch.drop", 12}, {"pitch.decay", 25}, {"decay", 1.2f},
            {"punch", 60},      {"sat.on", 1},      {"sat.type", 3},    {"sat.drive", 65},
            {"sat.mix", 90},    {"resonance", 22},  {"cutoff", 7000}};
        static const PresetValue subKnock[] = {
            {"sub.wave", 0},    {"tune", -2},       {"pitch.drop", 10}, {"pitch.decay", 30},
            {"attack", 0.5f},   {"decay", 1.0f},    {"body", 40},       {"punch", 75},
            {"cutoff", 4500},   {"sub.level", 1.2f}, {"super.level", 0.25f}};
        static const PresetValue fluteBass[] = {
            {"sub.wave", 1},    {"tune", 0},        {"pitch.drop", 5},  {"pitch.decay", 120},
            {"decay", 2.0f},    {"body", 60},      {"punch", 20},      {"cutoff", 7000},
            {"resonance", 10},  {"glide.mode", 1},  {"glide.time", 90}};
        static const PresetValue industrialHit[] = {
            {"sub.wave", 3},    {"pitch.drop", 32}, {"pitch.decay", 18}, {"decay", 0.9f},
            {"punch", 80},      {"sat.on", 1},      {"sat.type", 1},    {"sat.drive", 70},
            {"comp.on", 1},     {"comp.amount", 45}, {"cutoff", 13000}};
        static const PresetValue mutedThump[] = {
            {"sub.wave", 0},    {"pitch.drop", 8},  {"pitch.decay", 25}, {"decay", 0.35f},
            {"body", 15},       {"punch", 40},     {"cutoff", 3000},   {"sub.level", 1.0f},
            {"super.level", 0.1f}};
        static const PresetValue superHarmonic[] = {
            {"sub.wave", 2},    {"pitch.drop", 15}, {"pitch.decay", 50}, {"decay", 2.0f},
            {"super.mode", 2},  {"super.level", 0.9f}, {"super.drive", 25}, {"sat.on", 1},
            {"sat.type", 4},    {"sat.drive", 18},  {"cutoff", 10000}};
        static const PresetValue cubeMorph[] = {
            {"sub.wave", 2},    {"pitch.drop", 20}, {"pitch.decay", 45}, {"decay", 2.5f},
            {"blend.mode", 1},  {"blend.morph", 65}, {"sat.on", 1},     {"sat.type", 2},
            {"sat.drive", 24},  {"filter.env", 55},  {"resonance", 20}};

        static const FactoryPreset bank[kNumPresets] = {
            {"Classic 808", classic808, static_cast<int>(std::size(classic808))},
            {"Deep Sub", deepSub, static_cast<int>(std::size(deepSub))},
            {"Trap Boom", trapBoom, static_cast<int>(std::size(trapBoom))},
            {"Punchy Short", punchyShort, static_cast<int>(std::size(punchyShort))},
            {"Long Tail", longTail, static_cast<int>(std::size(longTail))},
            {"Dirty 808", dirty808, static_cast<int>(std::size(dirty808))},
            {"Tape Warm", tapeWarm, static_cast<int>(std::size(tapeWarm))},
            {"Drill Slide", drillSlide, static_cast<int>(std::size(drillSlide))},
            {"R&B Smooth", rnbSmooth, static_cast<int>(std::size(rnbSmooth))},
            {"Spinz 808", spinz808, static_cast<int>(std::size(spinz808))},
            {"Zay 808", zay808, static_cast<int>(std::size(zay808))},
            {"Distorted Bass", distortedBass, static_cast<int>(std::size(distortedBass))},
            {"Sub Knock", subKnock, static_cast<int>(std::size(subKnock))},
            {"808 Flute Bass", fluteBass, static_cast<int>(std::size(fluteBass))},
            {"Industrial Hit", industrialHit, static_cast<int>(std::size(industrialHit))},
            {"Muted Thump", mutedThump, static_cast<int>(std::size(mutedThump))},
            {"Super Harmonic", superHarmonic, static_cast<int>(std::size(superHarmonic))},
            {"Cube Morph", cubeMorph, static_cast<int>(std::size(cubeMorph))},
        };
        return bank;
    }

    float raw(int index) const noexcept {
        return targets_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed);
    }

    void setParamPlain(ParamIndex index, float plainValue) noexcept {
        if (index < 0 || index >= kNumParams || !std::isfinite(plainValue)) return;
        const ParamInfo& meta = params_.info(index);
        float value = meta.clamp(plainValue);
        if (meta.kind != synth_foundation::ParamKind::Continuous) value = std::round(value);
        targets_[static_cast<std::size_t>(index)].store(value, std::memory_order_relaxed);
    }

    void handleEvent(const Event& event) noexcept {
        if (event.type == EventType::ParamValue) {
            if (event.param >= 0 && event.param < kNumParams)
                setParamPlain(event.param, params_.denormalise(event.param, event.value));
        } else if (event.type == EventType::NoteOn) {
            if (event.note >= 0)
                engine_.noteOn(event.note, static_cast<double>(event.value), engineParams_);
        } else if (event.type == EventType::NoteOff) {
            if (event.note >= 0) engine_.noteOff(event.note);
        }
    }

    // Snapshot the atomic targets into the plain EngineParams the DSP reads.
    void refreshParams() noexcept {
        EngineParams& p = engineParams_;
        p.subLevel = raw(kSubLevel);
        p.superLevel = raw(kSuperLevel);
        p.sampleLevel = raw(kSampleLevel);
        p.blendMode = static_cast<int>(std::lround(raw(kBlendMode)));
        p.blendMorph = raw(kBlendMorph);

        p.subWave = static_cast<int>(std::lround(raw(kSubWave)));
        p.tune = raw(kTune);
        p.pitchDrop = raw(kPitchDrop);
        p.pitchDecay = raw(kPitchDecay);
        p.attack = raw(kAttack);
        p.decay = raw(kDecay);
        p.body = raw(kBody);
        p.punch = raw(kPunch);
        p.noise = raw(kNoise);
        p.envCurve = static_cast<int>(std::lround(raw(kEnvCurve)));
        p.glideMode = static_cast<int>(std::lround(raw(kGlideMode)));
        p.glideTime = raw(kGlideTime);

        p.superMode = static_cast<int>(std::lround(raw(kSuperMode)));
        p.superDrive = raw(kSuperDrive);
        p.superWidth = raw(kSuperWidth);

        p.sampleOn = raw(kSampleOn) > 0.5f;
        p.sampleTune = raw(kSampleTune);
        p.sampleStart = raw(kSampleStart);
        p.sampleRoot = static_cast<int>(std::lround(raw(kSampleRoot)));
        p.sampleReverse = raw(kSampleReverse) > 0.5f;

        p.filterMode = static_cast<int>(std::lround(raw(kFilterMode)));
        p.cutoff = raw(kCutoff);
        p.resonance = raw(kResonance);
        p.filterEnv = raw(kFilterEnv);
        p.filterDrive = raw(kFilterDrive);

        p.satOn = raw(kSatOn) > 0.5f;
        p.satType = static_cast<int>(std::lround(raw(kSatType)));
        p.satDrive = raw(kSatDrive);
        p.satMix = raw(kSatMix);
        p.satMulti = raw(kSatMulti) > 0.5f;
        p.satLow = raw(kSatLow);
        p.satMid = raw(kSatMid);
        p.satHigh = raw(kSatHigh);

        p.compOn = raw(kCompOn) > 0.5f;
        p.compAmount = raw(kCompAmount);
        p.compAttack = raw(kCompAttack);
        p.compRelease = raw(kCompRelease);
        p.compMix = raw(kCompMix);
        p.compMulti = raw(kCompMulti) > 0.5f;
        p.compLow = raw(kCompLow);
        p.compMid = raw(kCompMid);
        p.compHigh = raw(kCompHigh);

        p.eqOn = raw(kEqOn) > 0.5f;
        p.eqLow = raw(kEqLow);
        p.eqMid = raw(kEqMid);
        p.eqHigh = raw(kEqHigh);
        p.eqMidFreq = raw(kEqMidFreq);
        p.eqMulti = raw(kEqMulti) > 0.5f;

        p.width = raw(kWidth);
        p.monoBelow = raw(kMonoBelow);
        p.outGain = raw(kOutGain);
        p.clipCeiling = raw(kClipCeiling);

        p.cubeX = raw(kCubeX);
        p.cubeY = raw(kCubeY);
        p.cubeZ = raw(kCubeZ);
        p.cubeMorph = raw(kCubeMorph);
        p.cubeBend = raw(kCubeBend);
    }

    // Port of Processor::applySmartRandomize: a random factory preset jittered
    // inside each parameter's range, plus the fixed "always musical" settings.
    void applySmartRandomize() {
        auto rf = [this](float a, float b) {
            return a + random_.next01() * (b - a);
        };
        auto ri = [this](int a, int b) {
            return a + static_cast<int>(random_.nextU32() %
                                        static_cast<std::uint32_t>(std::max(1, b - a + 1)));
        };
        auto set = [this](int index, float value) { setParamPlain(index, value); };

        const int presetIndex = ri(0, kNumPresets - 1);
        const FactoryPreset& base = presetBank()[static_cast<std::size_t>(presetIndex)];
        for (int n = 0; n < base.count; ++n) {
            const ParamIndex index = params_.find(base.values[n].id);
            if (index == kInvalidParam) continue;
            const ParamInfo& meta = params_.info(index);
            float value = base.values[n].value;
            if (meta.kind == synth_foundation::ParamKind::Choice) {
                if (random_.next01() < 0.28f)
                    value = static_cast<float>(
                        ri(0, static_cast<int>(std::lround(meta.max - meta.min))));
            } else if (meta.kind == synth_foundation::ParamKind::Continuous) {
                const float span = (meta.max - meta.min) * 0.17f;
                value = std::clamp(value + (random_.next01() * 2.0f - 1.0f) * span, meta.min,
                                   meta.max);
            }
            set(index, value);
        }
        set(kDecay, std::clamp(raw(kDecay), 0.2f, 6.0f));

        set(kSubWave, static_cast<float>(ri(0, 3)));
        set(kTune, rf(-6.0f, 6.0f));
        set(kPitchDrop, rf(10.0f, 36.0f));
        set(kPitchDecay, rf(15.0f, 120.0f));
        set(kAttack, rf(0.1f, 8.0f));
        set(kDecay, rf(0.4f, 3.5f));
        set(kBody, rf(20.0f, 85.0f));
        set(kPunch, rf(15.0f, 60.0f));
        set(kGlideMode, static_cast<float>(ri(0, 2)));
        set(kGlideTime, rf(20.0f, 220.0f));
        set(kSuperMode, static_cast<float>(ri(0, 3)));
        set(kSuperLevel, rf(0.1f, 0.8f));
        set(kSuperDrive, rf(0.0f, 25.0f));
        set(kCutoff, rf(5000.0f, 14000.0f));
        set(kResonance, rf(5.0f, 25.0f));
        set(kFilterEnv, rf(-20.0f, 70.0f));
        set(kSatOn, 1.0f);
        set(kSatType, static_cast<float>(ri(0, 4)));
        set(kSatDrive, rf(5.0f, 35.0f));
        set(kSatMix, rf(50.0f, 100.0f));
        set(kSatMulti, random_.next01() > 0.6f ? 1.0f : 0.0f);
        set(kCompOn, random_.next01() > 0.5f ? 1.0f : 0.0f);
        set(kCompAmount, rf(10.0f, 55.0f));
        set(kCompMulti, random_.next01() > 0.7f ? 1.0f : 0.0f);
        set(kEqOn, 1.0f);
        set(kEqLow, rf(-3.0f, 5.0f));
        set(kEqMid, rf(-4.0f, 3.0f));
        set(kEqHigh, rf(-5.0f, 2.0f));
        set(kSubLevel, rf(0.7f, 1.2f));
        set(kSampleLevel, sampleSlot_.hasSample() ? rf(0.2f, 0.9f) : 0.0f);
        set(kBlendMode, static_cast<float>(ri(0, 3)));
        set(kBlendMorph, rf(20.0f, 80.0f));
        set(kWidth, rf(80.0f, 140.0f));
        set(kOutGain, rf(-2.0f, 2.0f));

        set(kCubeX, rf(-0.7f, 0.7f));
        set(kCubeY, rf(-0.7f, 0.7f));
        set(kCubeZ, rf(-0.7f, 0.7f));
        set(kCubeMorph, rf(0.1f, 0.9f));
        set(kCubeBend, rf(-0.5f, 0.5f));

        currentProgram_ = 0;
        refreshParams();
    }

    static void appendEscaped(std::string& out, std::string_view text) {
        for (const char c : text) {
            switch (c) {
            case '\"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (static_cast<unsigned char>(c) >= 0x20) out += c;
                break;
            }
        }
    }

    ParamRegistry params_;
    MeterRegistry meters_;
    MeterIndex meterL_ = kInvalidMeter;
    MeterIndex meterR_ = kInvalidMeter;
    MeterIndex meterVoices_ = kInvalidMeter;
    Scope scope_;

    std::array<std::atomic<float>, kNumParams> targets_ {};
    EngineParams engineParams_ {};
    Drum808Engine engine_;
    SampleSlot sampleSlot_;
    analog::Rng random_;
    std::string lastError_;

    int currentProgram_ = 0;
    int controlCounter_ = 0;
    float peakHoldL_ = 0.0f;
    float peakHoldR_ = 0.0f;
    double sampleRate_ = kDefaultSampleRate;
    int maxBlockSize_ = kDefaultBlockSize;
};

} // namespace opk::plugins
