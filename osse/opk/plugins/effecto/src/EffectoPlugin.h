#pragma once

// Effecto on OPK.
//
// Ported from the JUCE plugin at `E:\VST PLUGINS\Effecto` (Source/
// PluginProcessor + Source/Engine.h). Effect: stereo in, stereo out, MIDI notes
// C1..B2 trigger the 24 gesture pads. `effecto/Engine.h` is the original perform
// engine re-expressed without JUCE; this class is the `opk::Plugin` contract
// around it - parameter atomics, transport, events, meters, scope, response,
// state and the UI bridge.
//
// Threading: `paramChanged` only stores an atomic target; `process` reads the
// atomics at block start (the original read APVTS once per processBlock).
// `prepare`/`reset` run with audio stopped. State save/load and UI actions run on
// the message thread; bank/routing edits reach the engine through seqlocks that
// the audio thread snapshots at block start, so nothing on the audio path locks,
// allocates or frees.

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdlib>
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

#include "effecto/Engine.h"
#include "effecto/FactoryBank.h"
#include "opk_params.generated.h"

namespace opk::plugins {

class EffectoPlugin final : public Plugin {
  public:
    // params.json order. The first 54 entries are the original APVTS layout in
    // its original order; `dictator` is the original UI-only performance fader,
    // promoted to a parameter so the declarative surface can drive it.
    enum Param : int {
        kSDiv = 0,
        kSFeel,
        kSGate,
        kSRev,
        kGChop,
        kGSkip,
        kGRev,
        kGSeed,
        kVRate,
        kVCurve,
        kVMix,
        kRFreq,
        kRFM,
        kRRes,
        kCutoff,
        kResonance,
        kDrive,
        kBits,
        kRate,
        kNoise,
        kDropLen,
        kDropDepth,
        kDropCurve,
        kTRate,
        kTCurve,
        kTMix,
        kGtDiv,
        kGtLen,
        kGtMix,
        kPhRate,
        kPhDepth,
        kPhFb,
        kSlDiv,
        kSlDepth,
        kSlMix,
        kFRate,
        kFDepth,
        kFMix,
        kCFreq,
        kCFb,
        kCMix,
        kShDrive,
        kShTone,
        kShMix,
        kSpSize,
        kSpDamp,
        kSpMix,
        kTriggerQuantize,
        kMix,
        kIntensity,
        kMacroRate,
        kSync,
        kMidiThru,
        kOutput,
        kDictator,
        kNumParams,
    };

    EffectoPlugin() noexcept {
        static_assert(opk::generated::kEffectoParams.size() == kNumParams,
                      "params.json and the Param enum are out of sync");
        // The engine's own parameter enum is the same list minus dictator.
        static_assert(static_cast<int>(effecto::numParams) == static_cast<int>(kDictator),
                      "the engine parameter order must match params.json");

        opk::generated::registerEffectoParams(params_);
        opk::generated::registerEffectoMeters(meters_);
        meterInL_ = meters_.find("in.l");
        meterInR_ = meters_.find("in.r");
        meterOutL_ = meters_.find("out.l");
        meterOutR_ = meters_.find("out.r");

        for (int i = 0; i < kNumParams; ++i) {
            targets_[static_cast<std::size_t>(i)].store(params_.info(i).defaultValue,
                                                        std::memory_order_relaxed);
        }

        bank_ = effecto::makeFactoryBank();
        chain_ = effecto::defaultChain();
        engine_.setBank(bank_);
        engine_.setRouting(chain_, bypass_);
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

    // ------------------------------------------------------------ lifecycle
    void prepare(const PrepareContext& context) override {
        sampleRate_ = context.sampleRate > 0.0 ? context.sampleRate : kDefaultSampleRate;
        maxBlockSize_ = std::max(1, context.maxBlockSize);

        engine_.prepare(sampleRate_, maxBlockSize_);
        engine_.setParamAccess(
            [this](int index) {
                if (index < 0 || index >= effecto::numParams) return 0.0f;
                return params_.normalise(
                    index, targets_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed));
            },
            [this](int index, float normalised) {
                if (index < 0 || index >= effecto::numParams) return normalised;
                return params_.denormalise(index, normalised);
            });
        engine_.setDictator(paramValue(kDictator));
        engine_.setBank(bank_);
        engine_.setRouting(chain_, bypass_);

        std::array<float, 96> grid{};
        for (std::size_t i = 0; i < grid.size(); ++i) {
            grid[i] = 20.0f * std::pow(1000.0f, static_cast<float>(i) /
                                                  static_cast<float>(grid.size() - 1));
        }
        response_.setFrequencyGrid(grid.data(), static_cast<int>(grid.size()));

        reset();
    }

    void reset() override {
        engine_.reset();
        responseCutoff_ = -1.0f;
        responseQ_ = -1.0f;
        updateResponse();
        for (int i = 0; i < meters_.size(); ++i) meters_.setValue(i, meters_.info(i).min);
        scope_.clear();
    }

    // -------------------------------------------------------------- process
    OPK_NONBLOCKING void process(const ProcessContext& context, const AudioBlock& audio,
                                 std::span<const Event> events) noexcept override {
        const rt::ScopedNoDenormals noDenormals;
        if (!audio.valid() || audio.channels[0] == nullptr) return;

        for (const Event& event : events) {
            if (event.type == EventType::ParamValue && event.param >= 0 &&
                event.param < kNumParams && std::isfinite(event.value)) {
                targets_[static_cast<std::size_t>(event.param)].store(
                    params_.info(event.param).clamp(params_.denormalise(event.param, event.value)),
                    std::memory_order_relaxed);
            } else if (event.type == EventType::NoteOn && event.note >= 0) {
                engine_.noteOn(event.note);
            } else if (event.type == EventType::NoteOff && event.note >= 0) {
                engine_.noteOff(event.note);
            }
        }

        engine_.setDictator(paramValue(kDictator));

        float* left = audio.channels[0];
        float* right = audio.numChannels > 1 ? audio.channels[1] : nullptr;

        engine_.process(left, right, audio.numFrames, context.transport.bpm,
                        context.transport.playing ? context.transport.ppqPosition : -1.0,
                        context.transport.playing);

        meters_.setValue(meterInL_, engine_.getInDb(0));
        meters_.setValue(meterInR_, engine_.getInDb(1));
        meters_.setValue(meterOutL_, engine_.getOutDb(0));
        meters_.setValue(meterOutR_, engine_.getOutDb(1));

        for (int i = 0; i < audio.numFrames; ++i) {
            const float r = right != nullptr ? right[i] : left[i];
            scope_.write(left[i], r);
        }

        updateResponse();
    }

    // --------------------------------------------------------------- params
    void paramChanged(ParamIndex index, float plainValue) noexcept override {
        if (index < 0 || index >= kNumParams || !std::isfinite(plainValue)) return;
        targets_[static_cast<std::size_t>(index)].store(params_.info(index).clamp(plainValue),
                                                        std::memory_order_relaxed);
    }

    float paramValue(ParamIndex index) const noexcept override {
        if (index < 0 || index >= kNumParams) return 0.0f;
        return targets_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed);
    }

    // ---------------------------------------------------------------- state
    // Payload v1:
    //   u32 magic "EF01" | u32 version | u32 paramCount |
    //   paramCount x (u64 stableId, f32 plain) |
    //   u32 chainCount | chainCount x string |
    //   u32 bypassCount | bypassCount x string |
    //   u32 gestureCount | gestureCount x gesture
    // gesture: u32 slot | string name | u32 modules | f32 lengthBeats |
    //          u32 release | u32 laneCount | laneCount x lane
    // lane: string paramId | u32 shape | u32 pointCount |
    //       pointCount x (f32 t, f32 v, f32 curve)
    void saveState(StateWriter& writer) const override {
        writer.writeU32(kStateMagic);
        writer.writeU32(kStateVersion);
        writer.writeU32(static_cast<std::uint32_t>(kNumParams));
        for (int i = 0; i < kNumParams; ++i) {
            writer.writeU64(params_.stableId(i));
            writer.writeF32(paramValue(i));
        }

        writer.writeU32(static_cast<std::uint32_t>(chain_.size()));
        for (const auto& id : chain_) writer.writeString(id);

        writer.writeU32(static_cast<std::uint32_t>(bypass_.size()));
        for (const auto& id : bypass_) writer.writeString(id);

        std::uint32_t present = 0;
        for (int slot = 0; slot < effecto::kSlots; ++slot) {
            if (bank_.present[static_cast<std::size_t>(slot)]) ++present;
        }
        writer.writeU32(present);

        for (int slot = 0; slot < effecto::kSlots; ++slot) {
            if (!bank_.present[static_cast<std::size_t>(slot)]) continue;
            const effecto::GestureData& gesture = bank_.gestures[static_cast<std::size_t>(slot)];

            writer.writeU32(static_cast<std::uint32_t>(slot));
            writer.writeString(gesture.name);
            writer.writeU32(gesture.modules);
            writer.writeF32(gesture.lengthBeats);
            writer.writeU32(static_cast<std::uint32_t>(gesture.release));
            writer.writeU32(static_cast<std::uint32_t>(gesture.laneCount));

            for (int l = 0; l < gesture.laneCount; ++l) {
                const effecto::Lane& lane = gesture.lanes[static_cast<std::size_t>(l)];
                writer.writeString(lane.paramId);
                writer.writeU32(static_cast<std::uint32_t>(lane.shape));
                writer.writeU32(static_cast<std::uint32_t>(lane.pointCount));
                for (int p = 0; p < lane.pointCount; ++p) {
                    const effecto::LanePoint& point = lane.points[static_cast<std::size_t>(p)];
                    writer.writeF32(point.t);
                    writer.writeF32(point.v);
                    writer.writeF32(point.curve);
                }
            }
        }
    }

    bool loadState(StateReader& reader) override {
        std::uint32_t magic = 0;
        std::uint32_t version = 0;
        std::uint32_t count = 0;
        if (!reader.readU32(magic) || magic != kStateMagic) return false;
        if (!reader.readU32(version) || version == 0 || version > kStateVersion) return false;
        if (!reader.readU32(count) || count > static_cast<std::uint32_t>(opk::kMaxParams)) {
            return false;
        }

        for (std::uint32_t n = 0; n < count; ++n) {
            std::uint64_t id = 0;
            float value = 0.0f;
            if (!reader.readU64(id) || !reader.readF32(value)) return false;
            const ParamIndex index = params_.find(id);
            if (index != kInvalidParam && std::isfinite(value)) {
                targets_[static_cast<std::size_t>(index)].store(
                    params_.info(index).clamp(value), std::memory_order_relaxed);
            }
        }

        std::vector<std::string> chain;
        std::uint32_t chainCount = 0;
        if (!reader.readU32(chainCount) || chainCount > static_cast<std::uint32_t>(effecto::kMaxModules)) {
            return false;
        }
        for (std::uint32_t i = 0; i < chainCount; ++i) {
            std::string_view id;
            if (!reader.readString(id)) return false;
            if (effecto::moduleBit(id) == 0u) return false;
            chain.emplace_back(id);
        }

        std::vector<std::string> bypass;
        std::uint32_t bypassCount = 0;
        if (!reader.readU32(bypassCount) ||
            bypassCount > static_cast<std::uint32_t>(effecto::kMaxModules)) {
            return false;
        }
        for (std::uint32_t i = 0; i < bypassCount; ++i) {
            std::string_view id;
            if (!reader.readString(id)) return false;
            if (effecto::moduleBit(id) == 0u) return false;
            bypass.emplace_back(id);
        }

        std::memset(&bankScratch_, 0, sizeof(bankScratch_));
        std::uint32_t gestureCount = 0;
        if (!reader.readU32(gestureCount) ||
            gestureCount > static_cast<std::uint32_t>(effecto::kSlots)) {
            return false;
        }

        for (std::uint32_t gi = 0; gi < gestureCount; ++gi) {
            std::uint32_t slot = 0;
            std::string_view name;
            std::uint32_t modules = 0;
            float lengthBeats = 1.0f;
            std::uint32_t release = 1;
            std::uint32_t laneCount = 0;

            if (!reader.readU32(slot) || slot >= static_cast<std::uint32_t>(effecto::kSlots)) {
                return false;
            }
            if (!reader.readString(name) || !reader.readU32(modules) ||
                !reader.readF32(lengthBeats) || !reader.readU32(release) ||
                !reader.readU32(laneCount) || laneCount > static_cast<std::uint32_t>(effecto::kMaxLanes)) {
                return false;
            }

            effecto::GestureData gesture{};
            gesture.slot = static_cast<int>(slot);
            effecto::copyText(gesture.name, effecto::kNameLen, name);
            gesture.modules = modules;
            gesture.lengthBeats = std::clamp(lengthBeats, 0.125f, 64.0f);
            gesture.release = static_cast<int>(std::min<std::uint32_t>(release, 3));

            for (std::uint32_t li = 0; li < laneCount; ++li) {
                std::string_view paramId;
                std::uint32_t shape = 0;
                std::uint32_t pointCount = 0;
                if (!reader.readString(paramId) || !reader.readU32(shape) ||
                    !reader.readU32(pointCount) ||
                    pointCount > static_cast<std::uint32_t>(effecto::kMaxPoints)) {
                    return false;
                }

                effecto::Lane lane{};
                effecto::copyText(lane.paramId, effecto::kIdLen, paramId);
                lane.shape = static_cast<int>(std::min<std::uint32_t>(shape, 4));
                for (std::uint32_t pi = 0; pi < pointCount; ++pi) {
                    float t = 0.0f, v = 0.0f, curve = 1.0f;
                    if (!reader.readF32(t) || !reader.readF32(v) || !reader.readF32(curve)) {
                        return false;
                    }
                    lane.points[lane.pointCount++] = effecto::LanePoint{
                        std::clamp(t, 0.0f, 1.0f), std::clamp(v, 0.0f, 1.0f),
                        curve > 0.0f ? curve : 1.0f};
                }
                gesture.lanes[gesture.laneCount++] = lane;
            }

            bankScratch_.gestures[static_cast<std::size_t>(slot)] = gesture;
            bankScratch_.present[static_cast<std::size_t>(slot)] = true;
        }

        bank_ = bankScratch_;
        chain_ = std::move(chain);
        bypass_ = std::move(bypass);

        engine_.setBank(bank_);
        engine_.setRouting(chain_, bypass_);
        engine_.setDictator(paramValue(kDictator));
        return true;
    }

    // -------------------------------------------------------------- UI bridge
    std::string uiStateJson() override {
        std::string out;
        out.reserve(256);
        out += "{\"chain\":[";
        for (std::size_t i = 0; i < chain_.size(); ++i) {
            if (i != 0) out += ',';
            out += '"';
            out += chain_[i];
            out += '"';
        }
        out += "],\"bypass\":[";
        for (std::size_t i = 0; i < bypass_.size(); ++i) {
            if (i != 0) out += ',';
            out += '"';
            out += bypass_[i];
            out += '"';
        }
        out += "],\"activeSlot\":";
        out += std::to_string(engine_.getActiveSlot());
        out += ",\"tempo\":";
        out += std::to_string(engine_.getTempo());
        out += '}';
        return out;
    }

    std::string uiAction(std::string_view actionId, std::string_view payload) override {
        (void) payload;
        if (actionId == "panic") {
            for (int slot = 0; slot < effecto::kSlots; ++slot) engine_.enqueueStop(slot);
        } else if (actionId == "bank.factory") {
            bank_ = effecto::makeFactoryBank();
            chain_ = effecto::defaultChain();
            bypass_.clear();
            engine_.setBank(bank_);
            engine_.setRouting(chain_, bypass_);
        } else if (actionId.rfind("trigger.", 0) == 0) {
            engine_.enqueueTrigger(std::clamp(std::atoi(std::string(actionId.substr(8)).c_str()),
                                              0, effecto::kSlots - 1));
        } else if (actionId.rfind("release.", 0) == 0) {
            engine_.enqueueRelease(std::clamp(std::atoi(std::string(actionId.substr(8)).c_str()),
                                              0, effecto::kSlots - 1));
        } else if (actionId.rfind("stop.", 0) == 0) {
            engine_.enqueueStop(std::clamp(std::atoi(std::string(actionId.substr(5)).c_str()), 0,
                                           effecto::kSlots - 1));
        }
        return uiStateJson();
    }

    // Message thread: replace the module chain / bypass list (the original
    // editor's setChain / setBypass bridge calls). Rejects empty chains and
    // unknown module ids, exactly like the original's JSON parser did.
    bool setChain(const std::vector<std::string>& chain,
                  const std::vector<std::string>& bypass = {}) {
        if (chain.empty() || chain.size() > static_cast<std::size_t>(effecto::kMaxModules)) {
            return false;
        }
        for (const auto& id : chain) {
            if (effecto::moduleBit(id) == 0u) return false;
        }
        for (const auto& id : bypass) {
            if (effecto::moduleBit(id) == 0u) return false;
        }
        chain_ = chain;
        bypass_ = bypass;
        engine_.setRouting(chain_, bypass_);
        return true;
    }

    // Test/insight access to the ported engine (message thread while stopped).
    effecto::Engine& engine() noexcept { return engine_; }
    const effecto::Engine& engine() const noexcept { return engine_; }
    effecto::Bank& bank() noexcept { return bank_; }
    const std::vector<std::string>& chain() const noexcept { return chain_; }
    const std::vector<std::string>& bypass() const noexcept { return bypass_; }

  private:
    static constexpr std::uint32_t kStateMagic = 0x31304645u; // "EF01"
    static constexpr std::uint32_t kStateVersion = 1;

    // 24 dB/oct filter response from the current cutoff / Q parameters, for
    // the UI response visualiser. Two cascaded 2-pole low-passes.
    void updateResponse() noexcept {
        const float cutoff =
            params_.info(kCutoff).clamp(targets_[static_cast<std::size_t>(kCutoff)]
                                            .load(std::memory_order_relaxed));
        const float q = params_.info(kResonance).clamp(
            targets_[static_cast<std::size_t>(kResonance)].load(std::memory_order_relaxed));

        if (cutoff == responseCutoff_ && q == responseQ_) return;
        responseCutoff_ = cutoff;
        responseQ_ = q;

        const float safeQ = std::max(0.1f, q);
        for (int i = 0; i < response_.pointCount(); ++i) {
            const float f = response_.frequency(i);
            const float w = f / std::max(20.0f, cutoff);
            const float w2 = w * w;
            const float magnitude = 1.0f / std::sqrt((1.0f - w2) * (1.0f - w2) +
                                                    (w / safeQ) * (w / safeQ));
            const float db = std::clamp(40.0f * std::log10(std::max(magnitude, 1.0e-6f)),
                                       -60.0f, 36.0f);
            response_.setGainDb(i, db);
        }
    }

    ParamRegistry params_;
    MeterRegistry meters_;
    MeterIndex meterInL_ = kInvalidMeter;
    MeterIndex meterInR_ = kInvalidMeter;
    MeterIndex meterOutL_ = kInvalidMeter;
    MeterIndex meterOutR_ = kInvalidMeter;
    Scope scope_;
    ResponseCurve response_;
    float responseCutoff_ = -1.0f;
    float responseQ_ = -1.0f;

    std::array<std::atomic<float>, kNumParams> targets_{};
    effecto::Engine engine_;
    effecto::Bank bank_;
    effecto::Bank bankScratch_;
    std::vector<std::string> chain_;
    std::vector<std::string> bypass_;

    double sampleRate_ = kDefaultSampleRate;
    int maxBlockSize_ = kDefaultBlockSize;
};

} // namespace opk::plugins
