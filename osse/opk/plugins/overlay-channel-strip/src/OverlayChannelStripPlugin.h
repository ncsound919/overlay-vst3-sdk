#pragma once

// Overlay Channel Strip on OPK, slice 1: input trim -> 10-band console EQ
// (HPF, eight bands with shapes/slopes/console voicing/per-band dynamics, LPF)
// -> utility (mono/width/output). Compressor, saturator, chain order and
// presets are slice 2.
//
// The EQ engine is the workspace's own JUCE-free fx::DynamicEqBand adopted
// into dsp/DynamicEq.h; the sample loop mirrors the JUCE plugin.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <string>
#include <string_view>

#include <opk/plugin.h>
#include <opk/response.h>
#include <opk/rt/ScopedNoDenormals.h>
#include <opk/rt/realtime.h>
#include <opk/scope.h>

#include "dyneq/DynamicBand.h"
#include "dyneq/OversampledSaturator.h"
#include "opk_params.generated.h"
#include "supercomp/SuperCompDSP.h"
#include "supalevel/SupaLevelEngine.h"
#include "vocal/Analyzer.h"
#include "vocal/EqBandSettings.h"
#include "vocal/EqHardware.h"
#include "vocal/ResonanceSuppressor.h"
#include "vocal/Rider.h"
#include "vocal/SmartEngine.h"

namespace opk::plugins {

class OverlayChannelStripPlugin final : public Plugin {
  public:
    enum Param : int {
        kInput = 0,
        kHpfOn,
        kHpfFreq,
        kEqOn,
        kEqMode,
        kLowGain,
        kLowFreq,
        kLowQ,
        kLmfGain,
        kLmfFreq,
        kLmfQ,
        kHmfGain,
        kHmfFreq,
        kHmfQ,
        kHighGain,
        kHighFreq,
        kHighQ,
        kLpfOn,
        kLpfFreq,
        kHpfSlope,
        kLpfSlope,
        kLowShape,
        kLowSlope,
        kLowDynOn,
        kLowDynThresh,
        kLowDynRange,
        kLmfShape,
        kLmfSlope,
        kLmfDynOn,
        kLmfDynThresh,
        kLmfDynRange,
        kHmfShape,
        kHmfSlope,
        kHmfDynOn,
        kHmfDynThresh,
        kHmfDynRange,
        kHighShape,
        kHighSlope,
        kHighDynOn,
        kHighDynThresh,
        kHighDynRange,
        kB5Shape,
        kB5Slope,
        kB5Freq,
        kB5Gain,
        kB5Q,
        kB5DynOn,
        kB5DynThresh,
        kB5DynRange,
        kB6Shape,
        kB6Slope,
        kB6Freq,
        kB6Gain,
        kB6Q,
        kB6DynOn,
        kB6DynThresh,
        kB6DynRange,
        kB7Shape,
        kB7Slope,
        kB7Freq,
        kB7Gain,
        kB7Q,
        kB7DynOn,
        kB7DynThresh,
        kB7DynRange,
        kB8Shape,
        kB8Slope,
        kB8Freq,
        kB8Gain,
        kB8Q,
        kB8DynOn,
        kB8DynThresh,
        kB8DynRange,
        kDynAtk,
        kDynRel,
        kOutput,
        kWidth,
        kMono,

        // ---- Dynamics (slice 2): SuperComp engine ----
        kCompOn,
        kCompType,
        kCompThresh,
        kCompRatio,
        kCompAttack,
        kCompRelease,
        kCompKnee,
        kCompMakeup,
        kCompMix,
        kScHpf,
        kCompLook,
        kCompAutoGain,
        kScEqFreq,
        kScEqGain,
        kScEqQ,

        // ---- Saturation + routing ----
        kSatOn,
        kSatDrive,
        kSatMix,
        kSatMode,
        kSatOversample,
        kChainOrder,

        // ---- Supa Level (absorbed from the standalone plugin) ----
        kSlRecover,
        kSlTame,
        kSlBias,
        kSlBrighten,
        kSlBoost,
        kSlListen,
        kSlLimit,
        kSlOutGain,
        kSlLink,
        kSlMinPhase,
        kSlPunch,
        kSlEarWt,
        kSlLoudMatch,
        kSlToneLearn,
        kSlOn,

        // ---- Vocal-grade extras (ported from Vocal Prep) ----
        kEqHwMode,
        kResOn,
        kResMode,
        kResDepth,
        kResSens,
        kResSharp,
        kResSpeed,
        kResMix,
        kResLo,
        kResHi,
        kRideOn,
        kRideTarget,
        kRideAttack,
        kRideRelease,
        kRideMode,
        kRideAmount,
        kRideRange,
        kRideDetector,
        kRideAuto,
        kSmart,
        kComp2On,
        kComp2Type,
        kComp2Thresh,
        kComp2Ratio,
        kComp2Attack,
        kComp2Release,
        kComp2Knee,
        kComp2Makeup,
        kComp2Mix,

        kNumParams,
    };

    enum BandIndex : int {
        kHpfBand = 0,
        kLowBand,
        kLmfBand,
        kHmfBand,
        kHighBand,
        kB5Band,
        kB6Band,
        kB7Band,
        kB8Band,
        kLpfBand,
        kNumBands,
    };

    OverlayChannelStripPlugin() noexcept {
        static_assert(opk::generated::kOverlayChannelStripParams.size() == kNumParams,
                      "params.json and the Param enum are out of sync");
        opk::generated::registerOverlayChannelStripParams(params_);
        opk::generated::registerOverlayChannelStripMeters(meters_);
        meterIn_ = meters_.find("in");
        meterL_ = meters_.find("out.l");
        meterR_ = meters_.find("out.r");
        meterSlTruePeak_ = meters_.find("sl_true_peak");
        meterSlMatch_ = meters_.find("sl_match");
        meterSlLimit_ = meters_.find("sl_limit_active");
        meterResReduction_ = meters_.find("res_reduction");
        meterResBands_ = meters_.find("res_bands");
        meterRideGain_ = meters_.find("ride_gain");
        meterComp2Gr_ = meters_.find("comp2_gr");
        meterSmartActive_ = meters_.find("smart_active");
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

        for (auto& band : bands_) band.prepare(sampleRate_, 2);

        scratch_.assign(static_cast<std::size_t>(maxBlockSize_), 0.0f);
        saturator_.prepare(sampleRate_, 2);

        // SuperComp dynamics engine.
        if (models_[0] == nullptr) {
            for (std::size_t i = 0; i < supercomp::dsp::kAllModelIds.size(); ++i) {
                models_[i] = registry_.create(supercomp::dsp::kAllModelIds[i]);
            }
        }
        if (models2_[0] == nullptr) {
            for (std::size_t i = 0; i < supercomp::dsp::kAllModelIds.size(); ++i) {
                models2_[i] = registry_.create(supercomp::dsp::kAllModelIds[i]);
            }
        }
        const supercomp::dsp::ProcessSpec spec{sampleRate_, maxBlockSize_, 2};
        for (auto& model : models_) {
            if (!model) continue;
            model->prepare(spec);
            model->setCalibration(supercomp::dsp::CalibrationProfile{});
            model->reset();
        }
        for (auto& model : models2_) {
            if (!model) continue;
            model->prepare(spec);
            model->setCalibration(supercomp::dsp::CalibrationProfile{});
            model->reset();
        }
        compModel_ = nullptr;
        comp2Model_ = nullptr;
        activeModelId_ = supercomp::dsp::ModelId::Count;
        activeModel2Id_ = supercomp::dsp::ModelId::Count;
        compOn_ = false;
        comp2On_ = false;

        // Supa Level spectral balancer (absorbed from the standalone plugin).
        supaLevel_.prepare(sampleRate_, maxBlockSize_);

        // Vocal-grade extras: analyzer, resonance suppressor, rider, Smart.
        analyzer_.prepare(sampleRate_);
        resSuppressor_.prepare(sampleRate_);
        rider_.prepare(sampleRate_);
        riderLookahead_ = std::max(1, static_cast<int>(std::lround(sampleRate_ * 0.010)));
        for (auto& ring : riderDelay_)
            ring.assign(static_cast<std::size_t>(riderLookahead_), 0.0f);
        riderDelayPos_ = 0;
        smartEngine_.reset();
        smartTime_ = 0.0;

        // Fixed reported latency for the always-on stages: worst-case
        // oversampling (two SuperComp stages) plus the maximum lookahead plus
        // the saturator's halfband delay plus the rider's detector lookahead.
        // The Supa Level STFT latency is added only while it is enabled, and
        // the output is padded to the current total so PDC stays exact.
        reportedLatency_ = 2 * supercomp::dsp::OversamplingManager::kMaxLatencySamples +
                           static_cast<int>(std::ceil(0.020 * sampleRate_)) + kMaxSaturationLatency +
                           riderLookahead_;
        supaLatency_ = supaLevel_.latencySamples();
        for (auto& buffer : pdcBuffer_) {
            buffer.assign(static_cast<std::size_t>(reportedLatency_ + supaLatency_ + 2), 0.0f);
        }
        pdcWrite_ = 0;

        // Log-frequency grid for the UI response curve.
        std::array<float, kResponsePoints> grid{};
        for (int i = 0; i < kResponsePoints; ++i) {
            const double t = static_cast<double>(i) / static_cast<double>(kResponsePoints - 1);
            responseFreqs_[static_cast<std::size_t>(i)] = 20.0 * std::pow(1000.0, t);
            grid[static_cast<std::size_t>(i)] =
                static_cast<float>(responseFreqs_[static_cast<std::size_t>(i)]);
        }
        response_.setFrequencyGrid(grid.data(), kResponsePoints);
        responseDirty_ = true;

        reset();
    }

    void reset() override {
        for (auto& band : bands_) band.reset();
        for (auto& model : models_) {
            if (model) model->reset();
        }
        for (auto& model : models2_) {
            if (model) model->reset();
        }
        compModel_ = nullptr;
        comp2Model_ = nullptr;
        activeModelId_ = supercomp::dsp::ModelId::Count;
        activeModel2Id_ = supercomp::dsp::ModelId::Count;
        for (auto& buffer : pdcBuffer_) std::fill(buffer.begin(), buffer.end(), 0.0f);
        pdcWrite_ = 0;
        saturator_.reset();
        supaLevel_.reset();
        supaWasOn_ = false;
        analyzer_.reset();
        resSuppressor_.reset();
        rider_.reset();
        for (auto& ring : riderDelay_) std::fill(ring.begin(), ring.end(), 0.0f);
        riderDelayPos_ = 0;
        smartEngine_.clearLatches();
        smartTime_ = 0.0;
        smartWasOn_ = false;
        smartResArmed_.store(false, std::memory_order_relaxed);
        smartRideArmed_.store(false, std::memory_order_relaxed);
        lastParamHash_ = 0;
        responseDirty_ = true;
        for (int i = 0; i < meters_.size(); ++i) meters_.setValue(i, meters_.info(i).min);
        scope_.clear();
    }

    int latencySamples() const override {
        return reportedLatency_ + (b(kSlOn) ? supaLatency_ : 0);
    }

    // ------------------------------------------------------------ programs --
    int numPrograms() const override {
        int count = 0;
        presets(count);
        return count;
    }

    const char* programName(int index) const override {
        int count = 0;
        const Preset* table = presets(count);
        return index >= 0 && index < count ? table[index].name : nullptr;
    }

    int currentProgram() const override { return currentProgram_; }

    void setProgram(int index) override {
        int count = 0;
        const Preset* table = presets(count);
        if (index < 0 || index >= count) return;
        currentProgram_ = index;

        // Deterministic recall: untouched parameters return to their default.
        for (int i = 0; i < kNumParams; ++i) setPlain(i, params_.info(i).defaultValue);

        for (int i = 0; i < table[index].numValues; ++i) {
            const ParamIndex param = params_.find(table[index].values[i].id);
            if (param != kInvalidParam) setPlain(param, table[index].values[i].value);
        }
    }

    OPK_NONBLOCKING void process(const ProcessContext&, const AudioBlock& audio,
                                 std::span<const Event> events) noexcept override {
        const rt::ScopedNoDenormals noDenormals;
        if (!audio.valid()) return;

        for (const Event& event : events) {
            if (event.type == EventType::ParamValue && event.param >= 0 &&
                event.param < kNumParams) {
                targets_[static_cast<std::size_t>(event.param)].store(
                    params_.denormalise(event.param, event.value), std::memory_order_relaxed);
                releaseSmartOwner(event.param);
            }
        }

        updateDsp();
        updateCompressor();
        updateCompressor2();
        updateSaturator();

        const float inGain = std::pow(10.0f, p(kInput) * 0.05f);

        const int channels = std::min(audio.numChannels, 2);
        float* left = audio.channels[0];
        float* right = channels > 1 ? audio.channels[1] : left;
        const int frames = audio.numFrames;

        // Stage 1: input trim.
        float blockIn = 0.0f;
        for (int i = 0; i < frames; ++i) {
            left[i] *= inGain;
            if (channels > 1) right[i] *= inGain;
            blockIn = std::max(blockIn, std::max(std::fabs(left[i]), std::fabs(right[i])));
        }

        // Stage 2: EQ / dynamics / saturation in the user's chain order.
        static constexpr int kChainOrders[6][3] = {
            {0, 1, 2}, {0, 2, 1}, {1, 0, 2}, {1, 2, 0}, {2, 0, 1}, {2, 1, 0}};
        const int order = std::clamp(static_cast<int>(p(kChainOrder)), 0, 5);

        int realLatency = 0;
        for (int slot = 0; slot < 3; ++slot) {
            switch (kChainOrders[order][slot]) {
                case 0: processEq(left, right, channels, frames); break;
                case 1: realLatency += processDynamics(left, right, channels, frames); break;
                default: realLatency += processSaturation(left, right, channels, frames); break;
            }
        }
        realLatency += processResonance(left, right, channels, frames);
        realLatency += processRider(left, right, channels, frames);
        realLatency += processDynamics2(left, right, channels, frames);
        realLatency += processSupaLevel(left, right, channels, frames);
        applyLatencyPadding(left, right, frames, realLatency);

        // Stage 3: utility + meters.
        const float outGain = std::pow(10.0f, p(kOutput) * 0.05f);
        const bool monoOn = p(kMono) > 0.5f;
        const float widthValue = p(kWidth);

        float blockOutL = 0.0f;
        float blockOutR = 0.0f;
        double blockOutSq = 0.0;

        for (int i = 0; i < frames; ++i) {
            float xl = left[i];
            float xr = channels > 1 ? right[i] : left[i];

            if (monoOn) {
                const float mid = (xl + xr) * 0.5f;
                xl = xr = mid;
            } else if (std::abs(widthValue - 1.0f) > 1.0e-4f) {
                const float mid = (xl + xr) * 0.5f;
                const float side = (xl - xr) * 0.5f * widthValue;
                xl = mid + side;
                xr = mid - side;
            }

            xl *= outGain;
            xr *= outGain;

            left[i] = xl;
            if (channels > 1) right[i] = xr;

            blockOutL = std::max(blockOutL, std::fabs(xl));
            blockOutR = std::max(blockOutR, std::fabs(xr));
            blockOutSq += static_cast<double>(xl) * xl + static_cast<double>(xr) * xr;
            scope_.write(xl, xr);
        }

        meters_.setValue(meterIn_, 20.0f * std::log10(std::max(blockIn, 1e-6f)));
        meters_.setValue(meterL_, 20.0f * std::log10(std::max(blockOutL, 1e-6f)));
        meters_.setValue(meterR_, 20.0f * std::log10(std::max(blockOutR, 1e-6f)));

        smartTime_ += static_cast<double>(frames) / sampleRate_;
        const float outRms = static_cast<float>(
            std::sqrt(std::max(blockOutSq / (2.0 * std::max(1, frames)), 1.0e-12)));
        processSmart(20.0f * std::log10(std::max(outRms, 1e-6f)));

        updateResponse();
    }

    void paramChanged(ParamIndex index, float plainValue) noexcept override {
        if (index < 0 || index >= kNumParams) return;
        targets_[static_cast<std::size_t>(index)].store(plainValue, std::memory_order_relaxed);
        releaseSmartOwner(index);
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
        responseDirty_ = true;
        return true;
    }

  private:
    static constexpr int kResponsePoints = 48;

    float p(int index) const noexcept {
        return targets_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed);
    }
    bool b(int index) const noexcept { return p(index) > 0.5f; }

    std::uint64_t paramHash() const noexcept {
        std::uint64_t hash = 1469598103934665603ull;
        for (int i = 0; i < kNumParams; ++i) {
            std::uint32_t bits = 0;
            const float value = p(i);
            std::memcpy(&bits, &value, sizeof(bits));
            hash ^= bits;
            hash *= 1099511628211ull;
        }
        return hash;
    }

    void updateDsp() noexcept {
        const auto qFor = [](float q) { return static_cast<double>(std::max(0.05f, q)); };
        const auto shapeFrom = [](int index) {
            switch (index) {
                case 1:  return dyneq::FilterType::LowShelf;
                case 2:  return dyneq::FilterType::HighShelf;
                case 3:  return dyneq::FilterType::Notch;
                case 4:  return dyneq::FilterType::BandPass;
                case 5:  return dyneq::FilterType::AllPass;
                default: return dyneq::FilterType::Bell;
            }
        };
        const auto slopeOf = [](float slopeIndex) {
            return 12.0 * (1.0 + std::clamp(static_cast<int>(slopeIndex), 0, 3));
        };

        // Console voicing (Clean / SSL / Neve / API): Q law, shelf behaviour
        // and gain staging encoded as a voicing over the band parameters.
        const int eqModeIndex = std::clamp(static_cast<int>(p(kEqMode)), 0, 3);
        const auto voicedQ = [eqModeIndex](double q, double gainDb) {
            switch (eqModeIndex) {
                case 1:  return q * 1.25; // SSL: tighter
                case 2:  return q * 0.80; // Neve: wider
                case 3:  return q * (0.85 + 0.55 * std::min(1.0, std::abs(gainDb) / 12.0)); // API
                default: return q;
            }
        };
        const auto voicedGain = [eqModeIndex](double gainDb) {
            switch (eqModeIndex) {
                case 2:  return gainDb * 1.06;
                case 3:  return gainDb * 1.03;
                default: return gainDb;
            }
        };

        {
            dyneq::BandParams params;
            params.type = dyneq::FilterType::HighPass;
            params.freqHz = p(kHpfFreq);
            params.q = 0.707;
            params.slopeDbPerOct = slopeOf(p(kHpfSlope));
            bands_[kHpfBand].setParams(params);
        }
        {
            dyneq::BandParams params;
            params.type = dyneq::FilterType::LowPass;
            params.freqHz = p(kLpfFreq);
            params.q = 0.707;
            params.slopeDbPerOct = slopeOf(p(kLpfSlope));
            bands_[kLpfBand].setParams(params);
        }

        const auto configureBand = [&](int band, int shapeId, int freqId, int gainId, int qId,
                                       int slopeId, int dynOnId, int dynThreshId,
                                       int dynRangeId) {
            const double gain = p(gainId);
            const bool dynOn = b(dynOnId);
            const float range = p(dynRangeId);

            dyneq::BandParams params;
            params.type = shapeFrom(static_cast<int>(p(shapeId)));
            params.freqHz = p(freqId);
            params.gainDb = voicedGain(gain);
            params.q = qFor(static_cast<float>(voicedQ(p(qId), gain)));
            params.slopeDbPerOct = slopeOf(p(slopeId));
            params.engine = dyneq::EqEngine::Svf;
            params.mode = dynOn ? (range >= 0.0f ? dyneq::DynMode::Down : dyneq::DynMode::Up)
                                : dyneq::DynMode::Static;
            params.thresholdDb = p(dynThreshId);
            params.rangeDb = std::abs(range);
            params.attackMs = p(kDynAtk);
            params.releaseMs = p(kDynRel);
            params.ratio = 4.0;
            params.detector = dyneq::DetectorMode::Rms;

            // Hardware EQ laws (Pultec / 1073 / SSL / API), ported from Vocal
            // Prep: snap frequencies, clamp gains and re-shape Q per mode.
            const int hwIndex = std::clamp(static_cast<int>(p(kEqHwMode)), 0, 4);
            if (hwIndex != 0 && params.type != dyneq::FilterType::BandPass &&
                params.type != dyneq::FilterType::AllPass) {
                vocalprep::EqBandSettings hs;
                hs.on = true;
                switch (params.type) {
                    case dyneq::FilterType::LowShelf:
                        hs.type = vocalprep::EqBandType::LowShelf;
                        break;
                    case dyneq::FilterType::HighShelf:
                        hs.type = vocalprep::EqBandType::HighShelf;
                        break;
                    case dyneq::FilterType::Notch:
                        hs.type = vocalprep::EqBandType::Notch;
                        break;
                    default:
                        hs.type = vocalprep::EqBandType::Bell;
                        break;
                }
                hs.freq = static_cast<float>(params.freqHz);
                hs.gainDb = static_cast<float>(params.gainDb);
                hs.q = static_cast<float>(params.q);
                hs = vocalprep::applyHardware(
                    hs, static_cast<vocalprep::EqHwMode>(hwIndex));
                params.freqHz = hs.freq;
                params.gainDb = hs.gainDb;
                params.q = hs.q;
            }

            bands_[static_cast<std::size_t>(band)].setParams(params);
        };

        configureBand(kLowBand, kLowShape, kLowFreq, kLowGain, kLowQ, kLowSlope, kLowDynOn,
                      kLowDynThresh, kLowDynRange);
        configureBand(kLmfBand, kLmfShape, kLmfFreq, kLmfGain, kLmfQ, kLmfSlope, kLmfDynOn,
                      kLmfDynThresh, kLmfDynRange);
        configureBand(kHmfBand, kHmfShape, kHmfFreq, kHmfGain, kHmfQ, kHmfSlope, kHmfDynOn,
                      kHmfDynThresh, kHmfDynRange);
        configureBand(kHighBand, kHighShape, kHighFreq, kHighGain, kHighQ, kHighSlope,
                      kHighDynOn, kHighDynThresh, kHighDynRange);
        configureBand(kB5Band, kB5Shape, kB5Freq, kB5Gain, kB5Q, kB5Slope, kB5DynOn,
                      kB5DynThresh, kB5DynRange);
        configureBand(kB6Band, kB6Shape, kB6Freq, kB6Gain, kB6Q, kB6Slope, kB6DynOn,
                      kB6DynThresh, kB6DynRange);
        configureBand(kB7Band, kB7Shape, kB7Freq, kB7Gain, kB7Q, kB7Slope, kB7DynOn,
                      kB7DynThresh, kB7DynRange);
        configureBand(kB8Band, kB8Shape, kB8Freq, kB8Gain, kB8Q, kB8Slope, kB8DynOn,
                      kB8DynThresh, kB8DynRange);

        bandEnabled_[kHpfBand] = b(kHpfOn);
        bandEnabled_[kLpfBand] = b(kLpfOn);
        const bool eqEnabled = b(kEqOn);
        for (int band = kLowBand; band <= kB8Band; ++band) {
            bandEnabled_[static_cast<std::size_t>(band)] = eqEnabled;
        }
    }

    // ------------------------------------------------------------ dynamics --
    static supercomp::dsp::ModelId modelForType(int type) noexcept {
        switch (type) {
            case 1: return supercomp::dsp::ModelId::Ua1176;
            case 2: return supercomp::dsp::ModelId::La2a;
            case 3: return supercomp::dsp::ModelId::Cl1b;
            case 4: return supercomp::dsp::ModelId::ManleyVariMu;
            default: return supercomp::dsp::ModelId::SslGBus;
        }
    }

    static int modelIndex(supercomp::dsp::ModelId id) noexcept {
        for (std::size_t i = 0; i < supercomp::dsp::kAllModelIds.size(); ++i) {
            if (supercomp::dsp::kAllModelIds[i] == id) return static_cast<int>(i);
        }
        return 0;
    }

    void updateCompressor() noexcept {
        const int type = std::clamp(static_cast<int>(p(kCompType)), 0, 4);
        const supercomp::dsp::ModelId id = modelForType(type);

        if (compModel_ == nullptr || id != activeModelId_) {
            compModel_ = models_[static_cast<std::size_t>(modelIndex(id))].get();
            activeModelId_ = id;
            if (compModel_) compModel_->reset();
        }
        if (!compModel_) return;

        supercomp::dsp::ModelParams params;
        params.model = id;
        params.inputGainDb = 0.0f;
        params.thresholdDb = p(kCompThresh);
        params.ratio = std::max(1.0f, p(kCompRatio));
        if (id == supercomp::dsp::ModelId::La2a) params.ratio = std::min(params.ratio, 4.0f);
        if (id == supercomp::dsp::ModelId::Cl1b) params.ratio = std::min(params.ratio, 10.0f);
        params.attackMs = p(kCompAttack);
        params.releaseMs = p(kCompRelease);
        params.kneeDb = p(kCompKnee);
        params.outputGainDb = p(kCompMakeup);
        params.mixPct = std::clamp(p(kCompMix), 0.0f, 1.0f) * 100.0f;
        params.autoGain = p(kCompAutoGain) > 0.5f;
        params.saturationEnabled = false;
        params.oversampling = supercomp::dsp::OversamplingMode::X2;
        params.sidechain.enabled = true;
        params.sidechain.hpfHz = p(kScHpf);
        params.sidechain.bellHz = p(kScEqFreq);
        params.sidechain.bellDb = p(kScEqGain);
        params.sidechain.bellQ = p(kScEqQ);
        params.sidechain.lookaheadMs = p(kCompLook);
        compModel_->updateParameters(params);

        compOn_ = p(kCompOn) > 0.5f;
    }

    void updateCompressor2() noexcept {
        const int type = std::clamp(static_cast<int>(p(kComp2Type)), 0, 4);
        const supercomp::dsp::ModelId id = modelForType(type);

        if (comp2Model_ == nullptr || id != activeModel2Id_) {
            comp2Model_ = models2_[static_cast<std::size_t>(modelIndex(id))].get();
            activeModel2Id_ = id;
            if (comp2Model_) comp2Model_->reset();
        }
        if (!comp2Model_) return;

        supercomp::dsp::ModelParams params;
        params.model = id;
        params.inputGainDb = 0.0f;
        params.thresholdDb = p(kComp2Thresh);
        params.ratio = std::max(1.0f, p(kComp2Ratio));
        if (id == supercomp::dsp::ModelId::La2a) params.ratio = std::min(params.ratio, 4.0f);
        if (id == supercomp::dsp::ModelId::Cl1b) params.ratio = std::min(params.ratio, 10.0f);
        params.attackMs = p(kComp2Attack);
        params.releaseMs = p(kComp2Release);
        params.kneeDb = p(kComp2Knee);
        params.outputGainDb = p(kComp2Makeup);
        params.mixPct = std::clamp(p(kComp2Mix), 0.0f, 1.0f) * 100.0f;
        params.autoGain = false;
        params.saturationEnabled = false;
        params.oversampling = supercomp::dsp::OversamplingMode::X2;
        params.sidechain.enabled = true;
        params.sidechain.hpfHz = 60.0f;
        params.sidechain.lookaheadMs = 0.0f;
        comp2Model_->updateParameters(params);

        comp2On_ = p(kComp2On) > 0.5f;
    }

    // Returns the latency added by the second dynamics stage.
    int processDynamics2(float* left, float* right, int channels, int n) noexcept {
        if (!comp2On_ || comp2Model_ == nullptr) {
            meters_.setValue(meterComp2Gr_, 0.0f);
            return 0;
        }

        const int chunkSize = std::max(1, maxBlockSize_);
        for (int offset = 0; offset < n; offset += chunkSize) {
            const int chunk = std::min(n - offset, chunkSize);
            float* chunkLeft = left + offset;
            float* chunkRight = right + offset;

            float* rightPtr = chunkRight;
            if (channels == 1) {
                std::copy(chunkLeft, chunkLeft + chunk, scratch_.begin());
                rightPtr = scratch_.data();
            }

            float* modelChannels[2] = {chunkLeft, rightPtr};
            supercomp::dsp::ProcessContext context;
            context.channels = modelChannels;
            context.numChannels = 2;
            context.numSamples = chunk;
            context.sampleRate = sampleRate_;
            context.bypassed = false;

            supercomp::dsp::MeteringFrame meters{};
            comp2Model_->process(context, meters);
            meters_.setValue(meterComp2Gr_, meters.gainReductionDb);
        }
        return comp2Model_->latencySamples();
    }

    void processEq(float* left, float* right, int channels, int n) noexcept {
        float* eqRight = right;
        if (channels == 1) {
            std::copy(left, left + n, scratch_.begin());
            eqRight = scratch_.data();
        }
        float* eqChannels[2] = {left, eqRight};
        for (int band = 0; band < kNumBands; ++band) {
            if (bandEnabled_[static_cast<std::size_t>(band)]) {
                bands_[static_cast<std::size_t>(band)].process(eqChannels, nullptr, n);
            }
        }
    }

    // Returns the latency added by the dynamics stage.
    int processDynamics(float* left, float* right, int channels, int n) noexcept {
        if (!compOn_ || compModel_ == nullptr) return 0;

        const int chunkSize = std::max(1, maxBlockSize_);
        for (int offset = 0; offset < n; offset += chunkSize) {
            const int chunk = std::min(n - offset, chunkSize);
            float* chunkLeft = left + offset;
            float* chunkRight = right + offset;

            float* rightPtr = chunkRight;
            if (channels == 1) {
                std::copy(chunkLeft, chunkLeft + chunk, scratch_.begin());
                rightPtr = scratch_.data();
            }

            float* modelChannels[2] = {chunkLeft, rightPtr};
            supercomp::dsp::ProcessContext context;
            context.channels = modelChannels;
            context.numChannels = 2;
            context.numSamples = chunk;
            context.sampleRate = sampleRate_;
            context.bypassed = false;

            supercomp::dsp::MeteringFrame meters{};
            compModel_->process(context, meters);
            gainReductionDb_ = meters.gainReductionDb;
        }
        return compModel_->latencySamples();
    }

    // Returns the latency added by the saturation stage.
    int processSaturation(float* left, float* right, int channels, int n) noexcept {
        if (!satOn_) return 0;

        float* rightPtr = right;
        if (channels == 1) {
            std::copy(left, left + n, scratch_.begin());
            rightPtr = scratch_.data();
        }
        float* satChannels[2] = {left, rightPtr};
        saturator_.process(satChannels, n);
        return saturator_.latencySamples();
    }

    // Returns the latency added by the Supa Level stage (0 when bypassed; the
    // padding ring keeps the reported PDC constant either way).
    int processSupaLevel(float* left, float* right, int channels, int n) noexcept {
        const bool supaOn = b(kSlOn);
        if (supaOn && !supaWasOn_) supaLevel_.reset();
        supaWasOn_ = supaOn;
        if (!supaOn) {
            meters_.setValue(meterSlTruePeak_, -140.0f);
            meters_.setValue(meterSlMatch_, 0.0f);
            meters_.setValue(meterSlLimit_, 0.0f);
            return 0;
        }

        supalevel::dsp::SupaLevelEngine::Params ep;
        ep.recover = p(kSlRecover);
        ep.tame = p(kSlTame);
        ep.bias = p(kSlBias);
        ep.brighten = p(kSlBrighten);
        ep.boost = p(kSlBoost);
        ep.listen = static_cast<int>(p(kSlListen) + 0.5f);
        ep.limit = b(kSlLimit);
        ep.outGainDb = p(kSlOutGain);
        ep.link = b(kSlLink);
        ep.minPhase = b(kSlMinPhase);
        ep.punch = b(kSlPunch);
        ep.earWeighting = b(kSlEarWt);
        ep.loudMatch = b(kSlLoudMatch);
        ep.toneLearn = b(kSlToneLearn);
        supaLevel_.setParams(ep);

        supaLevel_.process(left, channels > 1 ? right : nullptr, n);

        meters_.setValue(meterSlTruePeak_, static_cast<float>(supaLevel_.truePeakDb()));
        meters_.setValue(meterSlMatch_, static_cast<float>(supaLevel_.matchDb()));
        meters_.setValue(meterSlLimit_, supaLevel_.limitActive() ? 1.0f : 0.0f);
        return supaLevel_.latencySamples();
    }

    void updateSaturator() noexcept {
        dyneq::SatParams params;
        switch (std::clamp(static_cast<int>(p(kSatMode)), 0, 3)) {
            case 1: params.mode = dyneq::SatMode::Console; break;
            case 2: params.mode = dyneq::SatMode::Tube; break;
            case 3: params.mode = dyneq::SatMode::Transformer; break;
            default: params.mode = dyneq::SatMode::Clean; break;
        }
        const int oversample = std::clamp(static_cast<int>(p(kSatOversample)), 0, 2);
        params.oversample = oversample == 0 ? 1 : (oversample == 1 ? 2 : 4);
        params.driveDb = p(kSatDrive);
        params.mix = p(kSatMix);
        saturator_.setParams(params);
        satOn_ = b(kSatOn);
    }

    // Delays the block by (fixed reported latency - real latency) so the host
    // sees one constant PDC no matter which model or lookahead is active.
    void applyLatencyPadding(float* left, float* right, int n, int realLatency) noexcept {
        const int target = reportedLatency_ + (b(kSlOn) ? supaLatency_ : 0);
        const int pad = std::clamp(target - realLatency, 0, target);
        const int size = static_cast<int>(pdcBuffer_[0].size());
        // The ring advances even when pad == 0: otherwise the first `pad`
        // samples after the pad appears would replay stale zeros.
        for (int i = 0; i < n; ++i) {
            const auto write = static_cast<std::size_t>(pdcWrite_);
            int read = pdcWrite_ - pad;
            if (read < 0) read += size;
            const float inputL = left[i];
            const float inputR = right[i];
            pdcBuffer_[0][write] = inputL;
            pdcBuffer_[1][write] = inputR;
            left[i] = pdcBuffer_[0][static_cast<std::size_t>(read)];
            right[i] = pdcBuffer_[1][static_cast<std::size_t>(read)];
            pdcWrite_ = (pdcWrite_ + 1) % size;
        }
    }

    void updateResponse() noexcept {
        const std::uint64_t hash = paramHash();
        if (!responseDirty_ && hash == lastParamHash_) return;
        lastParamHash_ = hash;
        responseDirty_ = false;

        std::array<float, kResponsePoints> ioDb{};
        ioDb.fill(0.0f);
        for (int band = 0; band < kNumBands; ++band) {
            if (bandEnabled_[static_cast<std::size_t>(band)]) {
                bands_[static_cast<std::size_t>(band)].addResponse(
                    responseFreqs_.data(), ioDb.data(), kResponsePoints);
            }
        }
        for (int i = 0; i < response_.pointCount(); ++i) response_.setGainDb(i, ioDb[static_cast<std::size_t>(i)]);
    }

    // ------------------------------------------------- vocal-grade extras --
    // Resonance analyzer + 12-band suppressor (ported from Vocal Prep). Zero
    // latency: the detector and the audio share the block.
    int processResonance(float* left, float* right, int channels, int n) noexcept {
        const bool resOn = b(kResOn);
        if (resOn || b(kSmart)) {
            analyzer_.setResonanceSettings(p(kResSens), p(kResLo), p(kResHi));
            analyzer_.analyze(left, channels > 1 ? right : nullptr, n);
        }
        if (!resOn) {
            meters_.setValue(meterResReduction_, 0.0f);
            meters_.setValue(meterResBands_, 0.0f);
            return 0;
        }

        const auto snapshot = analyzer_.snapshot();
        const int mode = std::clamp(static_cast<int>(p(kResMode)), 0, 1);
        if (mode == 0) {
            resSuppressor_.setBands(snapshot.resonances, snapshot.numResonances,
                                    p(kResDepth), p(kResSens), p(kResSharp),
                                    p(kResSpeed), p(kResMix));
        } else {
            vocalprep::StaticBand held[vocalprep::StaticResonance::kMaxBands];
            const int count =
                analyzer_.fetchHeldBands(held, vocalprep::StaticResonance::kMaxBands);
            vocalprep::ResonanceBand bands[vocalprep::ResonanceDetector::kMaxBands];
            const int num = std::min(count, vocalprep::ResonanceDetector::kMaxBands);
            for (int i = 0; i < num; ++i) {
                bands[i].freqHz = held[i].freqHz;
                bands[i].excessDb = held[i].strength * 12.0f;
                bands[i].active = true;
                bands[i].q = 0.0f;
            }
            resSuppressor_.setBands(bands, num, p(kResDepth), p(kResSens), p(kResSharp),
                                    p(kResSpeed), p(kResMix));
        }

        float* rightPtr = right;
        if (channels == 1) {
            std::copy(left, left + n, scratch_.begin());
            rightPtr = scratch_.data();
        }
        resSuppressor_.process(left, rightPtr, n);

        float worst = 0.0f;
        for (int i = 0; i < resSuppressor_.numBands(); ++i)
            worst = std::max(worst, resSuppressor_.bandReductionDb(i));
        meters_.setValue(meterResReduction_, worst);
        meters_.setValue(meterResBands_, static_cast<float>(resSuppressor_.numBands()));
        return 0;
    }

    // Linked vocal rider with a 10 ms detector lookahead. The ring always runs
    // so the reported latency is constant; it returns that lookahead.
    int processRider(float* left, float* right, int channels, int n) noexcept {
        rider_.setEnabled(b(kRideOn));
        rider_.setTarget(p(kRideTarget));
        rider_.setAttack(p(kRideAttack));
        rider_.setRelease(p(kRideRelease));
        rider_.setAmount(p(kRideAmount));
        rider_.setRange(p(kRideRange));
        const int mode = std::clamp(static_cast<int>(p(kRideMode)), 0, 2);
        rider_.setMode(mode == 0 ? vocalprep::RideMode::down
                                : (mode == 1 ? vocalprep::RideMode::both
                                             : vocalprep::RideMode::up));
        rider_.setDetector(static_cast<int>(p(kRideDetector)) == 1
                               ? vocalprep::RideDetector::rms
                               : vocalprep::RideDetector::peak);

        const int look = std::min(riderLookahead_, static_cast<int>(riderDelay_[0].size()));
        if (look <= 0) return 0;

        for (int i = 0; i < n; ++i) {
            const float l = left[i];
            const float r = channels > 1 ? right[i] : l;
            const float level = std::max(std::fabs(l), std::fabs(r));
            const float g = rider_.enabled() ? rider_.gainForLevel(level) : 1.0f;
            const auto pos = static_cast<std::size_t>(riderDelayPos_);
            const float delayedL = riderDelay_[0][pos];
            const float delayedR = riderDelay_[1][pos];
            riderDelay_[0][pos] = l;
            riderDelay_[1][pos] = r;
            riderDelayPos_ = (riderDelayPos_ + 1) % look;
            left[i] = delayedL * g;
            if (channels > 1) right[i] = delayedR * g;
        }

        meters_.setValue(meterRideGain_,
                         20.0f * std::log10(std::max(1.0e-4f, rider_.currentGain())));
        return look;
    }

    // Smart policy layer (ported from Vocal Prep): it may rewrite the
    // resonance depth and the rider target on a 2 s cadence.
    // A user or host write to a Smart-owned control releases that ownership,
    // mirroring the Vocal Prep policy layer. The armed flags cross threads.
    void releaseSmartOwner(ParamIndex index) noexcept {
        if (index == kResDepth) smartResArmed_.store(false, std::memory_order_relaxed);
        if (index == kRideTarget) {
            smartRideArmed_.store(false, std::memory_order_relaxed);
            setPlain(kRideAuto, 0.0f);
        }
    }

    void processSmart(float outputRmsDb) noexcept {
        const bool smartOn = b(kSmart);
        if (smartOn && !smartWasOn_) {
            // Smart arms the stages it owns, like the Vocal Prep policy layer.
            const bool resArmed = b(kResOn);
            const bool rideArmed = b(kRideOn);
            smartResArmed_.store(resArmed, std::memory_order_relaxed);
            smartRideArmed_.store(rideArmed, std::memory_order_relaxed);
            if (resArmed) setPlain(kResMode, 0.0f); // Adaptive
            if (rideArmed) setPlain(kRideAuto, 1.0f);
        }
        smartWasOn_ = smartOn;

        if (!smartOn) {
            smartEngine_.clearLatches();
            meters_.setValue(meterSmartActive_, 0.0f);
            return;
        }

        vocalprep::SmartSnapshot snapshot;
        snapshot.analysis = analyzer_.snapshot();
        snapshot.stageLevelDb = snapshot.analysis.rmsDb;
        snapshot.outputLevelDb = outputRmsDb;
        snapshot.riderGainDb =
            20.0f * std::log10(std::max(1.0e-4f, rider_.currentGain()));

        vocalprep::SmartCurrent current;
        current.smartOn = true;
        current.rideAuto = smartRideArmed_.load(std::memory_order_relaxed);
        current.resOn = b(kResOn);
        current.resAdaptive = std::clamp(static_cast<int>(p(kResMode)), 0, 1) == 0;
        current.resAutoLatched = smartResArmed_.load(std::memory_order_relaxed) &&
                                 current.resOn && current.resAdaptive;
        current.resDepthDb = p(kResDepth);
        current.resSensDb = p(kResSens);
        current.resMixPct = p(kResMix);
        current.rideTargetDb = p(kRideTarget);
        current.rideRangeDb = p(kRideRange);
        current.rideAmountPct = p(kRideAmount);

        vocalprep::SmartDecision decisions[vocalprep::SmartEngine::kMaxDecisions];
        bool moved[vocalprep::SmartEngine::kMaxDecisions] = {};
        const int count = smartEngine_.update(snapshot, current, smartTime_, decisions,
                                              moved, vocalprep::SmartEngine::kMaxDecisions);

        bool acted = false;
        for (int i = 0; i < count; ++i) {
            if (!decisions[i].apply || !moved[i]) continue;
            switch (decisions[i].stage) {
                case vocalprep::SmartStage::resonance:
                    setPlain(kResDepth, decisions[i].value);
                    acted = true;
                    break;
                case vocalprep::SmartStage::rider:
                    setPlain(kRideTarget, decisions[i].value);
                    acted = true;
                    break;
                default:
                    break;
            }
        }
        meters_.setValue(meterSmartActive_, acted ? 1.0f : 0.0f);
    }

    std::string uiAction(std::string_view actionId, std::string_view) override {
        if (actionId == "resonance.analyze") {
            analyzer_.startStaticCapture();
            return "{}";
        }
        if (actionId == "resonance.apply") {
            analyzer_.applyStaticBands();
            return "{}";
        }
        if (actionId == "resonance.clear") {
            analyzer_.clearStaticBands();
            return "{}";
        }
        return {};
    }

    void setPlain(ParamIndex index, float value) noexcept {
        if (index < 0 || index >= kNumParams) return;
        targets_[static_cast<std::size_t>(index)].store(value, std::memory_order_relaxed);
    }

    struct PresetValue {
        const char* id;
        float value;
    };

    struct Preset {
        const char* name;
        const PresetValue* values;
        int numValues;
    };

    // Deterministic mix templates derived from documented engineering
    // practice. Ported from the JUCE Presets.cpp; parameters the OPK port does
    // not have are simply absent, and every unnamed parameter returns to its
    // default on recall.
    static const Preset* presets(int& count) noexcept {
        static const PresetValue initVals[] = {
            {"hpf_on", 0}, {"hpf_freq", 80}, {"eq_on", 0},
            {"low_gain", 0}, {"low_freq", 120},
            {"lmf_gain", 0}, {"lmf_freq", 700}, {"lmf_q", 1.0f},
            {"hmf_gain", 0}, {"hmf_freq", 3000}, {"hmf_q", 1.0f},
            {"high_gain", 0}, {"high_freq", 10000},
            {"comp_on", 0},
            {"comp_thresh", -18}, {"comp_ratio", 4}, {"comp_attack", 10}, {"comp_release", 120},
            {"comp_knee", 6}, {"comp_makeup", 0}, {"comp_mix", 1}, {"sc_hpf", 20},
            {"sat_on", 0}, {"sat_drive", 6}, {"sat_mix", 0.3f}, {"sat_mode", 0},
            {"lpf_on", 0}, {"lpf_freq", 20000},
            {"comp_type", 0}, {"sat_oversample", 0},
            {"output", 0}, {"width", 1}, {"mono", 0},
        };

        static const PresetValue rapVocalVals[] = {
            {"hpf_on", 1}, {"hpf_freq", 100}, {"eq_on", 1},
            {"low_gain", -3}, {"low_freq", 350},
            {"lmf_gain", 0}, {"lmf_freq", 700}, {"lmf_q", 1.0f},
            {"hmf_gain", 2.5f}, {"hmf_freq", 4000}, {"hmf_q", 0.9f},
            {"high_gain", 2.0f}, {"high_freq", 12000},
            {"comp_on", 1},
            {"comp_thresh", -22}, {"comp_ratio", 8}, {"comp_attack", 5}, {"comp_release", 60},
            {"comp_knee", 6}, {"comp_makeup", 5}, {"comp_mix", 1}, {"sc_hpf", 120},
            {"sat_on", 1}, {"sat_drive", 4}, {"sat_mix", 0.18f}, {"sat_mode", 1},
            {"lpf_on", 0}, {"lpf_freq", 20000},
            {"comp_type", 0}, {"sat_oversample", 0},
            {"output", 0}, {"width", 1}, {"mono", 0},
        };

        static const PresetValue popVocalVals[] = {
            {"hpf_on", 1}, {"hpf_freq", 80}, {"eq_on", 1},
            {"low_gain", -2}, {"low_freq", 400},
            {"lmf_gain", 0}, {"lmf_freq", 700}, {"lmf_q", 1.0f},
            {"hmf_gain", 2.0f}, {"hmf_freq", 3500}, {"hmf_q", 1.0f},
            {"high_gain", 2.5f}, {"high_freq", 10000},
            {"comp_on", 1},
            {"comp_thresh", -20}, {"comp_ratio", 4}, {"comp_attack", 12}, {"comp_release", 100},
            {"comp_knee", 8}, {"comp_makeup", 4}, {"comp_mix", 1}, {"sc_hpf", 90},
            {"sat_on", 1}, {"sat_drive", 3}, {"sat_mix", 0.15f}, {"sat_mode", 0},
            {"lpf_on", 0}, {"lpf_freq", 20000},
            {"comp_type", 0}, {"sat_oversample", 0},
            {"output", 0}, {"width", 1}, {"mono", 0},
        };

        static const PresetValue weight808Vals[] = {
            {"hpf_on", 1}, {"hpf_freq", 30}, {"eq_on", 1},
            {"low_gain", 2}, {"low_freq", 60},
            {"lmf_gain", -2}, {"lmf_freq", 300}, {"lmf_q", 1.2f},
            {"hmf_gain", 0}, {"hmf_freq", 3000}, {"hmf_q", 1.0f},
            {"high_gain", 0}, {"high_freq", 10000},
            {"comp_on", 1},
            {"comp_thresh", -20}, {"comp_ratio", 4}, {"comp_attack", 10}, {"comp_release", 120},
            {"comp_knee", 6}, {"comp_makeup", 3}, {"comp_mix", 1}, {"sc_hpf", 20},
            {"sat_on", 1}, {"sat_drive", 10}, {"sat_mix", 0.35f}, {"sat_mode", 2},
            {"output", 0}, {"width", 1}, {"mono", 1},
        };

        static const PresetValue kickVals[] = {
            {"hpf_on", 1}, {"hpf_freq", 35}, {"eq_on", 1},
            {"low_gain", 3}, {"low_freq", 80},
            {"lmf_gain", -2}, {"lmf_freq", 400}, {"lmf_q", 1.2f},
            {"hmf_gain", 3}, {"hmf_freq", 4000}, {"hmf_q", 1.0f},
            {"high_gain", 0}, {"high_freq", 10000},
            {"comp_on", 1},
            {"comp_thresh", -18}, {"comp_ratio", 4}, {"comp_attack", 3}, {"comp_release", 80},
            {"comp_knee", 4}, {"comp_makeup", 3}, {"comp_mix", 1}, {"sc_hpf", 20},
            {"sat_on", 1}, {"sat_drive", 6}, {"sat_mix", 0.25f}, {"sat_mode", 0},
            {"output", 0}, {"width", 1}, {"mono", 1},
        };

        static const PresetValue drumBusVals[] = {
            {"hpf_on", 0}, {"hpf_freq", 30}, {"eq_on", 0},
            {"low_gain", 0}, {"low_freq", 120},
            {"lmf_gain", 0}, {"lmf_freq", 700}, {"lmf_q", 1.0f},
            {"hmf_gain", 0}, {"hmf_freq", 3000}, {"hmf_q", 1.0f},
            {"high_gain", 0}, {"high_freq", 10000},
            {"comp_on", 1},
            {"comp_thresh", -10}, {"comp_ratio", 4}, {"comp_attack", 30}, {"comp_release", 300},
            {"comp_knee", 6}, {"comp_makeup", 2}, {"comp_mix", 0.5f}, {"sc_hpf", 40},
            {"sat_on", 0}, {"sat_drive", 4}, {"sat_mix", 0.2f}, {"sat_mode", 0},
            {"lpf_on", 0}, {"lpf_freq", 20000},
            {"comp_type", 0}, {"sat_oversample", 0},
            {"output", 0}, {"width", 1}, {"mono", 0},
        };

        static const PresetValue mixBusVals[] = {
            {"hpf_on", 0}, {"hpf_freq", 20}, {"eq_on", 0},
            {"low_gain", 0}, {"low_freq", 120},
            {"lmf_gain", 0}, {"lmf_freq", 700}, {"lmf_q", 1.0f},
            {"hmf_gain", 0}, {"hmf_freq", 3000}, {"hmf_q", 1.0f},
            {"high_gain", 0.5f}, {"high_freq", 12000},
            {"comp_on", 1},
            {"comp_thresh", -8}, {"comp_ratio", 2}, {"comp_attack", 30}, {"comp_release", 300},
            {"comp_knee", 8}, {"comp_makeup", 1.5f}, {"comp_mix", 1}, {"sc_hpf", 40},
            {"sat_on", 0}, {"sat_drive", 3}, {"sat_mix", 0.1f}, {"sat_mode", 0},
            {"lpf_on", 0}, {"lpf_freq", 20000},
            {"comp_type", 0}, {"sat_oversample", 0},
            {"output", 0}, {"width", 1}, {"mono", 0},
        };

        static const Preset table[] = {
            {"Init", initVals, static_cast<int>(sizeof(initVals) / sizeof(initVals[0]))},
            {"Modern Rap Lead Vocal", rapVocalVals,
             static_cast<int>(sizeof(rapVocalVals) / sizeof(rapVocalVals[0]))},
            {"Pop Lead Vocal", popVocalVals,
             static_cast<int>(sizeof(popVocalVals) / sizeof(popVocalVals[0]))},
            {"808 Weight", weight808Vals,
             static_cast<int>(sizeof(weight808Vals) / sizeof(weight808Vals[0]))},
            {"Kick Punch", kickVals,
             static_cast<int>(sizeof(kickVals) / sizeof(kickVals[0]))},
            {"Drum Bus Glue", drumBusVals,
             static_cast<int>(sizeof(drumBusVals) / sizeof(drumBusVals[0]))},
            {"Mix Bus Glue", mixBusVals,
             static_cast<int>(sizeof(mixBusVals) / sizeof(mixBusVals[0]))},
        };

        count = static_cast<int>(sizeof(table) / sizeof(table[0]));
        return table;
    }

    ParamRegistry params_;
    MeterRegistry meters_;
    MeterIndex meterIn_ = kInvalidMeter;
    MeterIndex meterL_ = kInvalidMeter;
    MeterIndex meterR_ = kInvalidMeter;
    MeterIndex meterSlTruePeak_ = kInvalidMeter;
    MeterIndex meterSlMatch_ = kInvalidMeter;
    MeterIndex meterSlLimit_ = kInvalidMeter;
    MeterIndex meterResReduction_ = kInvalidMeter;
    MeterIndex meterResBands_ = kInvalidMeter;
    MeterIndex meterRideGain_ = kInvalidMeter;
    MeterIndex meterComp2Gr_ = kInvalidMeter;
    MeterIndex meterSmartActive_ = kInvalidMeter;
    Scope scope_;
    ResponseCurve response_;
    std::array<std::atomic<float>, kNumParams> targets_{};

    double sampleRate_ = kDefaultSampleRate;
    int maxBlockSize_ = kDefaultBlockSize;
    std::array<dyneq::DynamicBand, kNumBands> bands_{};
    std::array<double, kResponsePoints> responseFreqs_{};

    // SuperComp dynamics engine (two serial stages).
    supercomp::dsp::ModelRegistry registry_;
    std::array<std::unique_ptr<supercomp::dsp::ICompressorModel>, 10> models_{};
    std::array<std::unique_ptr<supercomp::dsp::ICompressorModel>, 10> models2_{};
    supercomp::dsp::ICompressorModel* compModel_ = nullptr;
    supercomp::dsp::ICompressorModel* comp2Model_ = nullptr;
    supercomp::dsp::ModelId activeModelId_ = supercomp::dsp::ModelId::Count;
    supercomp::dsp::ModelId activeModel2Id_ = supercomp::dsp::ModelId::Count;
    bool compOn_ = false;
    bool comp2On_ = false;
    int reportedLatency_ = 0;
    int supaLatency_ = 0;
    std::array<std::vector<float>, 2> pdcBuffer_{};
    int pdcWrite_ = 0;
    float gainReductionDb_ = 0.0f;
    std::vector<float> scratch_;

    // dyneq-band saturation stage (max halfband latency at 4x is 38 samples).
    static constexpr int kMaxSaturationLatency = 38;
    dyneq::OversampledSaturator saturator_;
    bool satOn_ = false;

    // Supa Level spectral balancer (absorbed from the standalone plugin).
    supalevel::dsp::SupaLevelEngine supaLevel_;
    bool supaWasOn_ = false;

    // Vocal-grade extras (ported from Vocal Prep).
    vocalprep::Analyzer analyzer_;
    vocalprep::ResonanceSuppressor resSuppressor_;
    vocalprep::Rider rider_;
    vocalprep::SmartEngine smartEngine_;
    std::array<std::vector<float>, 2> riderDelay_{};
    int riderDelayPos_ = 0;
    int riderLookahead_ = 0;
    double smartTime_ = 0.0;
    bool smartWasOn_ = false;
    std::atomic<bool> smartResArmed_{false};
    std::atomic<bool> smartRideArmed_{false};

    std::uint64_t lastParamHash_ = 0;
    bool responseDirty_ = true;
    std::array<bool, kNumBands> bandEnabled_{};
    int currentProgram_ = 0;
};

} // namespace opk::plugins
