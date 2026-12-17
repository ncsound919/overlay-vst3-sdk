#pragma once

// SuperComp on OPK: the ten circuit-model compressor families from the
// JUCE-free SuperComp DSP core exposed through OPK's parameter, meter and
// state model. The format adapter (VST3/CLAP) owns everything host-specific.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include <opk/plugin.h>
#include <opk/rt/ScopedNoDenormals.h>
#include <opk/rt/realtime.h>

#include "dsp/SuperCompDSP.h"
#include "dsp/calibration/CalibrationLoader.h"
#include "dsp/calibration/CalibrationProfile.h"
#include "dsp/core/Decibels.h"
#include "dsp/models/ModelModeTables.h"

#include "SuperCompCalibrationData.h"
#include "opk_params.generated.h"

namespace opk::plugins {

class SuperCompPlugin final : public Plugin {
  public:
    // Order must match params.json (opk-codegen emits kSupercompParams).
    enum Param : int {
        kModel = 0,
        kInputDb,
        kThresholdDb,
        kRatio,
        kAttackMs,
        kReleaseMs,
        kKneeDb,
        kMode,
        kSecondary,
        kOutputDb,
        kMix,
        kAutoGain,
        kBypass,
        kSatPct,
        kSatMode,
        kSatBias,
        kSatOn,
        kOversampling,
        kQuality,
        kScOn,
        kScListen,
        kScSource,
        kScDetector,
        kScHpf,
        kScHpfSlope,
        kScLpf,
        kScBellHz,
        kScBellDb,
        kScBellQ,
        kScLink,
        kScMs,
        kScLookaheadMs,
        kNumParams,
    };

    SuperCompPlugin() noexcept {
        static_assert(opk::generated::kSupercompParams.size() == kNumParams,
                      "params.json and the Param enum are out of sync");
        opk::generated::registerSupercompParams(params_);
        opk::generated::registerSupercompMeters(meters_);
        meterGr_ = meters_.find("gr");
        meterIn_ = meters_.find("in");
        meterOutL_ = meters_.find("out.l");
        meterOutR_ = meters_.find("out.r");
        meterSc_ = meters_.find("sc");

        for (int i = 0; i < kNumParams; ++i)
            targets_[static_cast<std::size_t>(i)].store(params_.info(i).defaultValue,
                                                        std::memory_order_relaxed);

        appliedModel_ = std::clamp(static_cast<int>(params_.info(kModel).defaultValue), 0, 9);
        appliedOs_ = std::clamp(static_cast<int>(params_.info(kOversampling).defaultValue), 0, 2);
        appliedLookaheadMs_ = params_.info(kScLookaheadMs).defaultValue;
        activeModel_.store(appliedModel_, std::memory_order_relaxed);

        supercomp::dsp::ModelRegistry registry;
        for (int i = 0; i < static_cast<int>(models_.size()); ++i)
            models_[static_cast<std::size_t>(i)] =
                registry.create(static_cast<supercomp::dsp::ModelId>(i));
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

    void prepare(const PrepareContext& context) override {
        sampleRate_ = context.sampleRate > 0.0 ? context.sampleRate : kDefaultSampleRate;
        maxBlock_ = std::max(1, context.maxBlockSize);
        const supercomp::dsp::ProcessSpec spec{sampleRate_, maxBlock_, 2};
        // Constant reported latency: the host PDC never has to change, so the
        // adapter never needs a VST3 kLatencyChanged restart. Differences
        // between models are compensated with pdcDelay_ below.
        reportedLatency_ = static_cast<int>(std::ceil(0.010 * sampleRate_)) +
                           supercomp::dsp::OversamplingManager::kMaxLatencySamples;
        for (auto& delay : pdcDelay_) delay.assign(static_cast<std::size_t>(reportedLatency_ + 1), 0.0f);
        pdcPos_ = 0;
        for (auto& model : models_) {
            if (!model) continue;
            model->prepare(spec);
            model->setCalibration(shippedCalibration(model->id()));
            model->updateParameters(buildParams(model->id()));
        }
        fade_ = Fade::None;
        fadeGain_ = 1.0f;
        reset();
    }

    void reset() override {
        for (auto& model : models_)
            if (model) model->reset();
        for (auto& delay : pdcDelay_) std::fill(delay.begin(), delay.end(), 0.0f);
        pdcPos_ = 0;
        for (int i = 0; i < meters_.size(); ++i)
            meters_.setValue(i, meters_.info(i).min);
    }

    // Latency is constant for every model/oversampling/lookahead setting: the
    // models' own latency is topped up with pdcDelay_ to reportedLatency_.
    int latencySamples() const override { return reportedLatency_; }

    int numBuses() const noexcept override { return 3; }

    BusInfo busInfo(int index) const noexcept override {
        switch (index) {
        case 0:
            return BusInfo{"main_in", "Main In", BusDirection::Input, BusKind::Main, 1, 2, false};
        case 1:
            return BusInfo{"sidechain", "Sidechain", BusDirection::Input, BusKind::Sidechain, 1, 2, true};
        case 2:
            return BusInfo{"main_out", "Main Out", BusDirection::Output, BusKind::Main, 1, 2, false};
        default:
            return {};
        }
    }

    OPK_NONBLOCKING void process(const ProcessContext& context, const AudioBlock& audio,
                                 std::span<const Event> events) noexcept override {
        run(context, audio, nullptr, events);
    }

    OPK_NONBLOCKING void processBuses(const ProcessContext& context, const AudioBuses& buses,
                                      std::span<const Event> events) noexcept override {
        const AudioBlock* sidechain =
            (buses.inputs.size() > 1 && buses.inputs[1].valid()) ? &buses.inputs[1] : nullptr;
        run(context, buses.outputs.empty() ? AudioBlock{} : buses.outputs[0], sidechain, events);
    }

  private:
    OPK_NONBLOCKING void run(const ProcessContext& context, const AudioBlock& audio,
                             const AudioBlock* sidechain,
                             std::span<const Event> events) noexcept {
        const rt::ScopedNoDenormals noDenormals;
        if (!audio.valid()) return;

        for (const Event& event : events) {
            if (event.type == EventType::ParamValue && event.param >= 0 && event.param < kNumParams) {
                targets_[static_cast<std::size_t>(event.param)].store(
                    params_.denormalise(event.param, event.value), std::memory_order_relaxed);
            }
        }

        const int desiredModel = std::clamp(static_cast<int>(target(kModel)), 0, 9);
        const int desiredOs = std::clamp(static_cast<int>(target(kOversampling)), 0, 2);
        const float desiredLookahead = target(kScLookaheadMs);
        const bool structural = desiredModel != appliedModel_ || desiredOs != appliedOs_ ||
                                std::abs(desiredLookahead - appliedLookaheadMs_) > 1.0e-4f;
        if (structural && fade_ != Fade::Out) fade_ = Fade::Out;

        auto& model = *models_[static_cast<std::size_t>(appliedModel_)];
        const auto activeId = static_cast<supercomp::dsp::ModelId>(appliedModel_);
        // Freeze the old configuration during fade-out; the switch happens at silence.
        if (fade_ != Fade::Out) model.updateParameters(buildParams(activeId));

        std::array<float*, 2> channels{audio.channels[0],
                                      audio.numChannels > 1 ? audio.channels[1] : nullptr};
        std::array<const float*, 2> sidechainChannels{};
        const float* const* sidechainPtr = nullptr;
        // The DSP copies one sidechain channel per audio channel; a mono
        // sidechain bus must feed both, and a short bus is ignored.
        if (sidechain && sidechain->numFrames >= audio.numFrames && sidechain->numChannels > 0) {
            const int needed = std::min(audio.numChannels, 2);
            for (int c = 0; c < needed; ++c)
                sidechainChannels[static_cast<std::size_t>(c)] =
                    sidechain->channels[std::min(c, sidechain->numChannels - 1)];
            sidechainPtr = sidechainChannels.data();
        }
        supercomp::dsp::ProcessContext dspContext{
            channels.data(), sidechainPtr, std::min(audio.numChannels, 2), audio.numFrames,
            context.sampleRate > 0.0 ? context.sampleRate : sampleRate_, false};
        supercomp::dsp::MeteringFrame frame{};
        model.process(dspContext, frame);

        // Top up to the constant reported latency (models differ in OS +
        // lookahead latency). Runs at silence-safe state because structural
        // switches clear this line before fading back in.
        const int extraDelay = reportedLatency_ - model.latencySamples();
        if (extraDelay > 0) {
            const int size = static_cast<int>(pdcDelay_[0].size());
            const int channelCount = std::min(audio.numChannels, 2);
            int writePos = pdcPos_;
            int readPos = (writePos - extraDelay + size) % size;
            for (int i = 0; i < audio.numFrames; ++i) {
                for (int c = 0; c < channelCount; ++c) {
                    auto& buffer = pdcDelay_[static_cast<std::size_t>(c)];
                    const float delayed = buffer[static_cast<std::size_t>(readPos)];
                    buffer[static_cast<std::size_t>(writePos)] = audio.channels[c][i];
                    audio.channels[c][i] = delayed;
                }
                writePos = (writePos + 1) % size;
                readPos = (readPos + 1) % size;
            }
            pdcPos_ = writePos;
        }

        if (fade_ != Fade::None) {
            const float step = 1.0f / std::max(1.0f, static_cast<float>(0.008 * sampleRate_));
            const float direction = fade_ == Fade::Out ? -1.0f : 1.0f;
            float gain = fadeGain_;
            const int channelCount = std::min(audio.numChannels, 2);
            for (int i = 0; i < audio.numFrames; ++i) {
                gain = std::clamp(gain + direction * step, 0.0f, 1.0f);
                for (int c = 0; c < channelCount; ++c)
                    audio.channels[c][i] *= gain;
            }
            fadeGain_ = gain;
            if (fade_ == Fade::Out && gain <= 0.0f) {
                commitStructural(desiredModel, desiredOs, desiredLookahead);
                fade_ = Fade::In;
            } else if (fade_ == Fade::In && gain >= 1.0f) {
                fade_ = Fade::None;
            }
        }

        meters_.setValue(meterGr_, std::max(0.0f, frame.gainReductionDb));
        meters_.setValue(meterIn_, 0.5f * (frame.inputDbL + frame.inputDbR));
        meters_.setValue(meterOutL_, frame.outputDbL);
        meters_.setValue(meterOutR_, frame.outputDbR);
        meters_.setValue(meterSc_, frame.sidechainLevelDb);
    }

  public:
    void paramChanged(ParamIndex index, float plainValue) noexcept override {
        if (index < 0 || index >= kNumParams) return;
        targets_[static_cast<std::size_t>(index)].store(plainValue, std::memory_order_relaxed);
    }

    float paramValue(ParamIndex index) const noexcept override { return target(index); }

    void saveState(StateWriter& writer) const override {
        writer.writeU32(static_cast<std::uint32_t>(kNumParams));
        for (int i = 0; i < kNumParams; ++i) {
            writer.writeU64(params_.stableId(i));
            writer.writeF32(params_.normalise(
                i, targets_[static_cast<std::size_t>(i)].load(std::memory_order_relaxed)));
        }
    }

    bool loadState(StateReader& reader) override {
        std::uint32_t count = 0;
        if (!reader.readU32(count)) return false;
        for (std::uint32_t n = 0; n < count; ++n) {
            std::uint64_t id = 0;
            float normalised = 0.0f;
            if (!reader.readU64(id) || !reader.readF32(normalised)) return false;
            const ParamIndex index = params_.find(id);
            if (index != kInvalidParam)
                targets_[static_cast<std::size_t>(index)].store(
                    params_.denormalise(index, normalised), std::memory_order_relaxed);
        }
        return true;
    }

  private:
    float target(ParamIndex index) const noexcept {
        if (index < 0 || index >= kNumParams) return 0.0f;
        return targets_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed);
    }

    // Applies a model/oversampling/lookahead change at a silent point.
    void commitStructural(int modelIndex, int osIndex, float lookaheadMs) noexcept {
        appliedModel_ = modelIndex;
        appliedOs_ = osIndex;
        appliedLookaheadMs_ = lookaheadMs;
        auto& model = *models_[static_cast<std::size_t>(modelIndex)];
        model.updateParameters(buildParams(static_cast<supercomp::dsp::ModelId>(modelIndex)));
        model.reset();
        // The compensation line is stale across a latency change; the switch
        // happens while faded out, so clearing it is silent.
        for (auto& delay : pdcDelay_) std::fill(delay.begin(), delay.end(), 0.0f);
        pdcPos_ = 0;
        activeModel_.store(modelIndex, std::memory_order_relaxed);
    }

    // Shipped calibration profile embedded at build time from calibration/*.json.
    static supercomp::dsp::CalibrationProfile shippedCalibration(
        supercomp::dsp::ModelId id) noexcept {
        supercomp::dsp::CalibrationProfile cal{};
        cal.modelId = id;
        for (const auto& entry : calibration::kProfiles) {
            const auto parsed = supercomp::dsp::modelIdFromString(entry.model);
            if (!parsed || *parsed != id) continue;
            const auto result = supercomp::dsp::CalibrationLoader::loadFromJson(entry.json);
            if (result.ok && result.profile.modelId == id) return result.profile;
            break;
        }
        return cal;
    }

    supercomp::dsp::ModelParams buildParams(supercomp::dsp::ModelId modelId) const noexcept {
        using namespace supercomp::dsp;
        ModelParams p;
        p.model = modelId;
        p.inputGainDb = target(kInputDb);
        p.thresholdDb = target(kThresholdDb);
        p.ratio = target(kRatio);
        p.attackMs = target(kAttackMs);
        p.releaseMs = target(kReleaseMs);
        p.kneeDb = target(kKneeDb);
        p.outputGainDb = target(kOutputDb);
        p.saturationPct = target(kSatPct);
        p.saturationMode =
            static_cast<SaturationMode>(std::clamp(static_cast<int>(target(kSatMode)), 0, 3));
        p.saturationBiasPct = target(kSatBias);
        p.saturationEnabled = target(kSatOn) > 0.5f;
        p.oversampling =
            static_cast<OversamplingMode>(std::clamp(static_cast<int>(target(kOversampling)), 0, 2));
        p.quality = static_cast<QualityMode>(std::clamp(static_cast<int>(target(kQuality)), 0, 2));
        p.mixPct = target(kMix);
        p.autoGain = target(kAutoGain) > 0.5f;
        p.bypass = target(kBypass) > 0.5f;

        const auto& controls = modelControls(modelId);
        const int modeCount = modeOptionCount(modelId);
        const int secondaryCount = secondaryOptionCount(modelId);
        const int mode = std::clamp(static_cast<int>(target(kMode)), 0, std::max(0, modeCount - 1));
        const int secondary =
            std::clamp(static_cast<int>(target(kSecondary)), 0, std::max(0, secondaryCount - 1));
        p.modeSwitch = controls.mode[static_cast<std::size_t>(mode)].token;
        p.secondarySwitch = controls.secondary[static_cast<std::size_t>(secondary)].token;

        auto& sc = p.sidechain;
        sc.enabled = target(kScOn) > 0.5f;
        sc.listen = target(kScListen) > 0.5f;
        sc.source = target(kScSource) > 0.5f ? ScSource::ExternalBus : ScSource::Internal;
        sc.detectorMode =
            static_cast<ScDetectorMode>(std::clamp(static_cast<int>(target(kScDetector)), 0, 2));
        sc.hpfHz = target(kScHpf);
        const int slope = std::clamp(static_cast<int>(target(kScHpfSlope)), 0, 2);
        sc.hpfSlope = slope == 0 ? ScHpfSlope::Slope6
                                : (slope == 2 ? ScHpfSlope::Slope24 : ScHpfSlope::Slope12);
        sc.lpfHz = target(kScLpf);
        sc.bellHz = target(kScBellHz);
        sc.bellDb = target(kScBellDb);
        sc.bellQ = target(kScBellQ);
        sc.stereoLinkPct = target(kScLink);
        sc.msBalancePct = target(kScMs);
        sc.lookaheadMs = target(kScLookaheadMs);
        return p;
    }

    ParamRegistry params_;
    MeterRegistry meters_;
    MeterIndex meterGr_ = kInvalidMeter;
    MeterIndex meterIn_ = kInvalidMeter;
    MeterIndex meterOutL_ = kInvalidMeter;
    MeterIndex meterOutR_ = kInvalidMeter;
    MeterIndex meterSc_ = kInvalidMeter;

    std::array<std::atomic<float>, kNumParams> targets_{};
    std::array<std::unique_ptr<supercomp::dsp::ICompressorModel>, 10> models_{};
    std::atomic<int> activeModel_{0};

    // Audio-thread only: click-safe structural switching.
    enum class Fade : std::uint8_t { None, Out, In };
    Fade fade_ = Fade::None;
    float fadeGain_ = 1.0f;
    int appliedModel_ = 0;
    int appliedOs_ = 2;
    float appliedLookaheadMs_ = 0.5f;

    int reportedLatency_ = 0;
    std::array<std::vector<float>, 2> pdcDelay_{};
    int pdcPos_ = 0;

    double sampleRate_ = kDefaultSampleRate;
    int maxBlock_ = kDefaultBlockSize;
};

} // namespace opk::plugins
