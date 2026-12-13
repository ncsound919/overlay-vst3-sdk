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

#include <opk/plugin.h>
#include <opk/response.h>
#include <opk/rt/ScopedNoDenormals.h>
#include <opk/rt/realtime.h>
#include <opk/scope.h>

#include "dyneq/DynamicBand.h"
#include "dyneq/OversampledSaturator.h"
#include "opk_params.generated.h"
#include "supercomp/SuperCompDSP.h"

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
        const supercomp::dsp::ProcessSpec spec{sampleRate_, maxBlockSize_, 2};
        for (auto& model : models_) {
            if (!model) continue;
            model->prepare(spec);
            model->setCalibration(supercomp::dsp::CalibrationProfile{});
            model->reset();
        }
        compModel_ = nullptr;
        activeModelId_ = supercomp::dsp::ModelId::Count;
        compOn_ = false;

        // Fixed reported latency: worst-case oversampling plus the maximum
        // lookahead plus the saturator's halfband delay. The output is padded
        // up to it so host PDC never changes.
        reportedLatency_ = supercomp::dsp::OversamplingManager::kMaxLatencySamples +
                           static_cast<int>(std::ceil(0.020 * sampleRate_)) + kMaxSaturationLatency;
        for (auto& buffer : pdcBuffer_) {
            buffer.assign(static_cast<std::size_t>(reportedLatency_ + 2), 0.0f);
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
        compModel_ = nullptr;
        activeModelId_ = supercomp::dsp::ModelId::Count;
        for (auto& buffer : pdcBuffer_) std::fill(buffer.begin(), buffer.end(), 0.0f);
        pdcWrite_ = 0;
        saturator_.reset();
        lastParamHash_ = 0;
        responseDirty_ = true;
        for (int i = 0; i < meters_.size(); ++i) meters_.setValue(i, meters_.info(i).min);
        scope_.clear();
    }

    int latencySamples() const override { return reportedLatency_; }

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
            }
        }

        updateDsp();
        updateCompressor();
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
        applyLatencyPadding(left, right, frames, realLatency);

        // Stage 3: utility + meters.
        const float outGain = std::pow(10.0f, p(kOutput) * 0.05f);
        const bool monoOn = p(kMono) > 0.5f;
        const float widthValue = p(kWidth);

        float blockOutL = 0.0f;
        float blockOutR = 0.0f;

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
            scope_.write(xl, xr);
        }

        meters_.setValue(meterIn_, 20.0f * std::log10(std::max(blockIn, 1e-6f)));
        meters_.setValue(meterL_, 20.0f * std::log10(std::max(blockOutL, 1e-6f)));
        meters_.setValue(meterR_, 20.0f * std::log10(std::max(blockOutR, 1e-6f)));

        updateResponse();
    }

    void paramChanged(ParamIndex index, float plainValue) noexcept override {
        if (index < 0 || index >= kNumParams) return;
        targets_[static_cast<std::size_t>(index)].store(plainValue, std::memory_order_relaxed);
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
        const int pad = std::clamp(reportedLatency_ - realLatency, 0, reportedLatency_);
        if (pad <= 0) return;
        const int size = static_cast<int>(pdcBuffer_[0].size());
        for (int i = 0; i < n; ++i) {
            int read = pdcWrite_ - pad;
            if (read < 0) read += size;
            const float delayedL = pdcBuffer_[0][static_cast<std::size_t>(read)];
            const float delayedR = pdcBuffer_[1][static_cast<std::size_t>(read)];
            pdcBuffer_[0][static_cast<std::size_t>(pdcWrite_)] = left[i];
            pdcBuffer_[1][static_cast<std::size_t>(pdcWrite_)] = right[i];
            left[i] = delayedL;
            right[i] = delayedR;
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
    Scope scope_;
    ResponseCurve response_;
    std::array<std::atomic<float>, kNumParams> targets_{};

    double sampleRate_ = kDefaultSampleRate;
    int maxBlockSize_ = kDefaultBlockSize;
    std::array<dyneq::DynamicBand, kNumBands> bands_{};
    std::array<double, kResponsePoints> responseFreqs_{};

    // SuperComp dynamics engine.
    supercomp::dsp::ModelRegistry registry_;
    std::array<std::unique_ptr<supercomp::dsp::ICompressorModel>, 10> models_{};
    supercomp::dsp::ICompressorModel* compModel_ = nullptr;
    supercomp::dsp::ModelId activeModelId_ = supercomp::dsp::ModelId::Count;
    bool compOn_ = false;
    int reportedLatency_ = 0;
    std::array<std::vector<float>, 2> pdcBuffer_{};
    int pdcWrite_ = 0;
    float gainReductionDb_ = 0.0f;
    std::vector<float> scratch_;

    // dyneq-band saturation stage (max halfband latency at 4x is 38 samples).
    static constexpr int kMaxSaturationLatency = 38;
    dyneq::OversampledSaturator saturator_;
    bool satOn_ = false;

    std::uint64_t lastParamHash_ = 0;
    bool responseDirty_ = true;
    std::array<bool, kNumBands> bandEnabled_{};
    int currentProgram_ = 0;
};

} // namespace opk::plugins
