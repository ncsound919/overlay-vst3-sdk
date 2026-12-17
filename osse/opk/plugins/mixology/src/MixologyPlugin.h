#pragma once

// Mixology on OPK: the assistant mix console's mastering strip.
//
// Signal path (ported from the JUCE `MixologyProcessor::processBlock`):
//
//   input -> peaking EQ -> compressor -> master gain + balance
//         -> lookahead limiter -> reference A/B mix -> latency pad
//         -> unified standard layer (DC blocker + dry/wet) -> analysis
//
// The DSP headers under `mixology/` are the plugin's own JUCE-free DSP, reused
// from the JUCE source; see README.md and specs/mixology.md.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <opk/plugin.h>
#include <opk/response.h>
#include <opk/rt/ScopedNoDenormals.h>
#include <opk/rt/realtime.h>
#include <opk/scope.h>

#include "mixology/Data/ChordStudioCapabilities.h"
#include "mixology/Data/InstrumentPresets.h"
#include "mixology/Data/TechniqueLibrary.h"
#include "mixology/Dsp/Biquad.h"
#include "mixology/Dsp/Compressor.h"
#include "mixology/Dsp/Limiter.h"
#include "mixology/Dsp/LinearSmoother.h"
#include "mixology/Dsp/LufsMeter.h"
#include "mixology/Dsp/OnsetDetector.h"
#include "mixology/Dsp/ReferencePlayer.h"
#include "mixology/Dsp/SpectrumAnalyzer.h"
#include "mixology/Engine/ChainResolver.h"
#include "mixology/Engine/ChainVerifier.h"
#include "mixology/Engine/ChordStudioBridge.h"
#include "mixology/Engine/MixConsole.h"
#include "mixology/Engine/OverlaySessionWriter.h"
#include "mixology/Engine/PluginChain.h"
#include "mixology/Json.h"

#include "opk_params.generated.h"

namespace opk::plugins
{

// The ported DSP and assistant engine keep the JUCE plugin's `mixology`
// namespace; this pulls it into the OPK plugin namespace.
using namespace ::mixology;

class MixologyPlugin final : public Plugin
{
  public:
    enum Param : int
    {
        kEqFreq = 0,
        kEqGain,
        kEqQ,
        kCompThreshold,
        kCompRatio,
        kCompAttack,
        kCompRelease,
        kCompMakeup,
        kLimitCeiling,
        kLimitLookahead,
        kAbSource,
        kAbMatch,
        kAbRefGain,
        kMaster,
        kPan,
        kAutonomyMode,
        kBypass,
        kUniMix,
        kUniOversample,
        kUniAutogain,
        kNumParams,
    };

    MixologyPlugin() noexcept
    {
        static_assert(opk::generated::kMixologyParams.size() == kNumParams,
                      "params.json and the Param enum are out of sync");
        opk::generated::registerMixologyParams(params_);
        opk::generated::registerMixologyMeters(meters_);
        meterOutL_ = meters_.find("out.l");
        meterOutR_ = meters_.find("out.r");
        meterMomentary_ = meters_.find("lufs.momentary");
        meterShortTerm_ = meters_.find("lufs.shortterm");
        meterIntegrated_ = meters_.find("lufs.integrated");
        meterTruePeak_ = meters_.find("true_peak");
        meterCentroid_ = meters_.find("centroid");
        meterBpm_ = meters_.find("bpm");
        meterGainReduction_ = meters_.find("gain_reduction");
        for (int b = 0; b < 16; ++b)
            meterBands_[static_cast<std::size_t>(b)] = meters_.find("band." + std::to_string(b));

        for (int i = 0; i < kNumParams; ++i)
            targets_[static_cast<std::size_t>(i)].store(params_.info(i).defaultValue, std::memory_order_relaxed);
    }

    const PluginInfo& info() const noexcept override
    {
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

    // ------------------------------------------------------------------ life --
    void prepare(const PrepareContext& context) override
    {
        sampleRate_ = context.sampleRate > 0.0 ? context.sampleRate : kDefaultSampleRate;
        maxBlockSize_ = std::max(1, context.maxBlockSize);

        limiter_.prepare(sampleRate_, kMaxLookaheadMs, 50.0);
        limiter_.setLookaheadMs(p(kLimitLookahead));
        // Fixed host latency: the maximum lookahead. The output is padded up to
        // it so PDC never changes when the lookahead parameter moves.
        fixedLatencySamples_ = limiter_.maxLookaheadSamples();
        padL_.assign(static_cast<std::size_t>(fixedLatencySamples_ + 1), 0.0f);
        padR_.assign(static_cast<std::size_t>(fixedLatencySamples_ + 1), 0.0f);

        referencePlayer_.prepare(sampleRate_);

        const int scratch = std::max(16384, maxBlockSize_);
        monoScratch_.assign(static_cast<std::size_t>(scratch), 0.0f);
        monoRight_.assign(static_cast<std::size_t>(scratch), 0.0f);

        lufs_.prepare(sampleRate_);
        spectrum_.prepare(sampleRate_, 4096);
        onset_.prepare(sampleRate_);

        masterGain_.reset(sampleRate_, 0.02);
        panSmoothed_.reset(sampleRate_, 0.02);
        abMix_.reset(sampleRate_, 0.01);

        for (int i = 0; i < kResponsePoints; ++i)
        {
            const double t = static_cast<double>(i) / static_cast<double>(kResponsePoints - 1);
            responseFreqs_[static_cast<std::size_t>(i)] = 20.0 * std::pow(1000.0, t);
        }
        std::array<float, kResponsePoints> grid{};
        for (int i = 0; i < kResponsePoints; ++i)
            grid[static_cast<std::size_t>(i)] = static_cast<float>(responseFreqs_[static_cast<std::size_t>(i)]);
        response_.setFrequencyGrid(grid.data(), kResponsePoints);

        reset();
        configureChain();
    }

    void reset() override
    {
        eqL_.reset();
        eqR_.reset();
        compL_.reset();
        compR_.reset();
        limiter_.reset();
        lufs_.reset();
        spectrum_.reset();
        onset_.reset();
        referencePlayer_.reset();
        std::fill(padL_.begin(), padL_.end(), 0.0f);
        std::fill(padR_.begin(), padR_.end(), 0.0f);
        padWrite_ = 0;
        dcX1_[0] = dcX1_[1] = 0.0f;
        dcY1_[0] = dcY1_[1] = 0.0f;
        analysisBlock_ = 0;

        masterGain_.setCurrentAndTargetValue(static_cast<float>(dbToLinear(p(kMaster))));
        panSmoothed_.setCurrentAndTargetValue(p(kPan));
        abMix_.setCurrentAndTargetValue(0.0f);

        lastEqFreq_ = -1.0;
        lastEqGain_ = 999.0;
        lastEqQ_ = -1.0;
        lastCompThreshold_ = 9999.0;
        lastCompRatio_ = -1.0f;
        lastCompAttack_ = -1.0f;
        lastCompRelease_ = -1.0f;
        lastCompMakeup_ = 9999.0f;

        for (int i = 0; i < meters_.size(); ++i) meters_.setValue(i, meters_.info(i).min);
        scope_.clear();
    }

    int latencySamples() const override { return fixedLatencySamples_; }

    // --------------------------------------------------------------- process --
    OPK_NONBLOCKING void process(const ProcessContext& context, const AudioBlock& audio,
                                 std::span<const Event> events) noexcept override
    {
        const rt::ScopedNoDenormals noDenormals;
        if (!audio.valid() || audio.numFrames <= 0) return;

        for (const Event& event : events)
        {
            if (event.type == EventType::ParamValue && event.param >= 0 && event.param < kNumParams)
            {
                targets_[static_cast<std::size_t>(event.param)].store(
                    params_.denormalise(event.param, event.value), std::memory_order_relaxed);
            }
        }

        // Bypass is bit-transparent: leave the buffer exactly as it arrived.
        if (p(kBypass) > 0.5f) return;

        // Hosted Overlay chain runs as the front end of the strip; Mixology's own
        // limiter stays the final safety net. The topology is fixed for the life
        // of this block (configured in prepare()).
        if (chainActive_)
        {
            opk::AudioBlock chainBlock{audio.channels, audio.numChannels, audio.numFrames};
            chain_.process(context, chainBlock, events);
        }

        const int frames = audio.numFrames;
        const int channels = std::min(audio.numChannels, 2);
        float* left = audio.channels[0];
        float* right = channels > 1 ? audio.channels[1]
                                    : (monoRight_.empty() ? left : monoRight_.data());
        if (channels == 1 && right != left && static_cast<std::size_t>(frames) <= monoRight_.size())
            std::copy(left, left + frames, monoRight_.begin());

        const float eqFreq = p(kEqFreq);
        const float eqGain = p(kEqGain);
        const float eqQ = p(kEqQ);
        const float compThreshold = p(kCompThreshold);
        const float compRatio = p(kCompRatio);
        const float compAttack = p(kCompAttack);
        const float compRelease = p(kCompRelease);
        const float compMakeup = p(kCompMakeup);
        const float ceilingDb = p(kLimitCeiling);
        const float masterDb = p(kMaster);
        const float pan = p(kPan);

        const double rate = sampleRate_ > 0.0 ? sampleRate_ : kFallbackSampleRate;

        if (eqFreq != lastEqFreq_ || eqGain != lastEqGain_ || eqQ != lastEqQ_)
        {
            const auto coeffs = computeRbjCoefficients(BiquadType::peaking, eqFreq, rate, eqQ, eqGain);
            eqL_.setCoefficients(coeffs);
            eqR_.setCoefficients(coeffs);
            lastEqFreq_ = eqFreq;
            lastEqGain_ = eqGain;
            lastEqQ_ = eqQ;
            updateResponse();
        }

        // Cache the block-rate program: configure() recomputes attack/release
        // exp coefficients, so skip it when nothing moved.
        if (compThreshold != lastCompThreshold_ || compRatio != lastCompRatio_ ||
            compAttack != lastCompAttack_ || compRelease != lastCompRelease_ ||
            compMakeup != lastCompMakeup_)
        {
            compL_.configure(compThreshold, compRatio, compAttack, compRelease, compMakeup, rate);
            compR_.configure(compThreshold, compRatio, compAttack, compRelease, compMakeup, rate);
            lastCompThreshold_ = compThreshold;
            lastCompRatio_ = compRatio;
            lastCompAttack_ = compAttack;
            lastCompRelease_ = compRelease;
            lastCompMakeup_ = compMakeup;
        }

        limiter_.setCeilingDb(ceilingDb);
        limiter_.setLookaheadMs(p(kLimitLookahead));

        masterGain_.setTargetValue(static_cast<float>(dbToLinear(masterDb)));
        panSmoothed_.setTargetValue(pan);

        // Pan is a control-rate value: its sin/cos pair is computed once per
        // block, not per sample (the master pan is a stereo balance).
        double gainL = 1.0, gainR = 1.0;
        stereoBalance(static_cast<double>(panSmoothed_.getNextValue()), gainL, gainR);

        for (int i = 0; i < frames; ++i)
        {
            const float g = masterGain_.getNextValue();

            double sL = eqL_.processSample(static_cast<double>(left[i]));
            double sR = eqR_.processSample(static_cast<double>(right[i]));
            sL = compL_.processSample(sL);
            sR = compR_.processSample(sR);
            sL *= static_cast<double>(g) * gainL;
            sR *= static_cast<double>(g) * gainR;

            left[i] = static_cast<float>(sL);
            right[i] = static_cast<float>(sR);
        }

        limiter_.processStereoBlock(left, right, frames);
        mixReference(left, right, frames);
        applyLatencyPad(left, right, frames);
        processUnified(left, right, frames, channels);
        runAnalysis(left, right, frames);
        publishMeters(left, right, frames);
    }

    // ----------------------------------------------------------------- params --
    void paramChanged(ParamIndex index, float plainValue) noexcept override
    {
        if (index >= 0 && index < kNumParams)
            targets_[static_cast<std::size_t>(index)].store(plainValue, std::memory_order_relaxed);
    }

    float paramValue(ParamIndex index) const noexcept override
    {
        if (index < 0 || index >= kNumParams) return 0.0f;
        return targets_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed);
    }

    // ------------------------------------------------------------------ state --
    void saveState(StateWriter& writer) const override
    {
        writer.writeU32(static_cast<std::uint32_t>(kNumParams));
        for (int i = 0; i < kNumParams; ++i)
        {
            writer.writeU64(params_.stableId(i));
            writer.writeF32(params_.normalise(
                i, targets_[static_cast<std::size_t>(i)].load(std::memory_order_relaxed)));
        }
        writer.writeString(referencePath_);
        writer.writeString(chainConfig_);
    }

    bool loadState(StateReader& reader) override
    {
        std::uint32_t count = 0;
        if (!reader.readU32(count)) return false;
        if (count > static_cast<std::uint32_t>(kMaxParams)) return false;
        for (std::uint32_t n = 0; n < count; ++n)
        {
            std::uint64_t id = 0;
            float normalised = 0.0f;
            if (!reader.readU64(id) || !reader.readF32(normalised)) return false;
            const ParamIndex index = params_.find(id);
            if (index != kInvalidParam)
            {
                targets_[static_cast<std::size_t>(index)].store(
                    params_.denormalise(index, normalised), std::memory_order_relaxed);
            }
        }

        std::string_view path;
        if (reader.readString(path))
        {
            referencePath_.assign(path);
            if (!referencePath_.empty())
            {
                std::string error;
                referenceStore_.loadWav(referencePath_, error);
            }
        }

        // Optional: older state chunks end after the reference path.
        std::string_view chainConfig;
        if (reader.readString(chainConfig))
            chainConfig_.assign(chainConfig);
        return true;
    }

    // --------------------------------------------------------------- ui bridge --
    std::string uiStateJson() override
    {
        using json::Value;

        Value root = Value::object();

        if (referenceStore_.hasBuffer())
        {
            Value reference = Value::object();
            reference.set("name", Value::text(referenceStore_.name()));
            reference.set("lufs", Value::number(referenceStore_.integratedLufs()));
            reference.set("duration", Value::number(referenceStore_.durationSeconds()));
            root.set("reference", std::move(reference));
        }

        const auto dips = proposeDips(kDipSource, kDipSibling, 1.0);
        Value proposals = Value::array();
        double confidenceSum = 0.0;
        for (const auto& dip : dips)
        {
            const std::string id = dipId(dip.freqHz);
            Value d = Value::object();
            d.set("id", Value::text(id));
            d.set("kind", Value::text("dip"));
            char title[160];
            std::snprintf(title, sizeof(title), "Dip %d Hz %.1f dB under the lead",
                          static_cast<int>(dip.freqHz), dip.suggestedCutDb);
            d.set("title", Value::text(title));
            char detail[256];
            std::snprintf(detail, sizeof(detail), "%s Bounded cut at Q %.1f.",
                          dip.reason.c_str(), dip.q);
            d.set("detail", Value::text(detail));
            d.set("freq", Value::number(dip.freqHz));
            d.set("gain", Value::number(dip.suggestedCutDb));
            d.set("q", Value::number(dip.q));
            const double confidence = dip.maxCutDb != 0.0
                                          ? std::clamp(std::abs(dip.suggestedCutDb / dip.maxCutDb), 0.0, 0.99)
                                          : 1.0;
            d.set("confidence", Value::number(confidence));
            d.set("status", Value::text(proposalStatus(id)));
            confidenceSum += confidence;
            proposals.add(std::move(d));
        }
        root.set("proposals", std::move(proposals));

        const double n = static_cast<double>(dips.size());
        Value plan = Value::object();
        plan.set("strategy", Value::text(n > 0.0
                                             ? "Punch-forward, sub-anchored: clear the 808/lead collision first"
                                             : "No masking collisions detected"));
        plan.set("confidence", Value::number(n > 0.0 ? confidenceSum / n : 1.0));
        plan.set("depth", Value::number(n));
        plan.set("target", Value::number(-14.0));
        plan.set("moves", Value::number(n));
        plan.set("status", Value::text(planStatus_));
        root.set("plan", std::move(plan));

        const int autonomy = static_cast<int>(p(kAutonomyMode));
        Value autonomyValue = Value::object();
        autonomyValue.set("mode", Value::text(autonomy == 1 ? "auto" : "assistant"));
        autonomyValue.set("label", Value::text(autonomy == 1 ? "Full Auto" : "Assistant"));
        autonomyValue.set("autoApply", Value::boolean(autonomy == 1));
        autonomyValue.set("defaultProfile", Value::text("beat_auto_mix"));
        root.set("autonomy", std::move(autonomyValue));

        Value targets = Value::array();
        for (const auto& def : overlayPlugins())
        {
            Value t = Value::object();
            t.set("id", Value::text(def.id));
            t.set("displayName", Value::text(def.displayName));
            t.set("role", Value::text(def.role));
            t.set("controllable", Value::boolean(true));
            targets.add(std::move(t));
        }
        root.set("controlTargets", std::move(targets));

        Value session = Value::object();
        const std::string sessionJson = overlaySessionJson(defaultModules());
        // Summary of the real session document behind applyPlan.
        const json::Value document = buildOverlaySession(resolveSignalChain(defaultModuleInstances()),
                                                        defaultBindings(), sampleRate_, 1.0);
        int inserts = 0;
        int buses = 0;
        if (const json::Value* channels = document.find("channels"))
        {
            for (const auto& ch : channels->items())
            {
                ++buses;
                if (const json::Value* list = ch.find("inserts"))
                    inserts += static_cast<int>(list->items().size());
            }
        }
        if (const json::Value* master = document.find("master"))
            if (const json::Value* list = master->find("inserts"))
                inserts += static_cast<int>(list->items().size());
        session.set("buses", Value::number(buses + 1));
        session.set("inserts", Value::number(inserts));
        session.set("bytes", Value::number(static_cast<double>(sessionJson.size())));
        root.set("session", std::move(session));

        Value bridge = Value::object();
        bridge.set("pending", Value::number(bridge_.pendingCount()));
        bridge.set("enabled", Value::boolean(bridge_.isEnabled()));
        root.set("bridge", std::move(bridge));

        Value chain = Value::object();
        chain.set("active", Value::boolean(chainActive_));
        chain.set("slots", Value::number(static_cast<double>(chain_.slots().size())));
        chain.set("latencySamples", Value::number(static_cast<double>(chain_.totalLatencySamples())));
        chain.set("configBytes", Value::number(static_cast<double>(chainConfig_.size())));
        if (! lastUiError_.empty()) chain.set("error", Value::text(lastUiError_));
        Value available = Value::array();
        for (const auto& plugin : chain_.availablePlugins())
        {
            Value item = Value::object();
            item.set("name", Value::text(plugin.name));
            item.set("modulePath", Value::text(plugin.modulePath));
            item.set("instrument", Value::boolean(plugin.isInstrument));
            available.add(std::move(item));
        }
        chain.set("available", std::move(available));

        Value verification = Value::object();
        verification.set("ran", Value::boolean(chainVerification_.ran));
        verification.set("ok", Value::boolean(chainVerification_.ok));
        verification.set("rolledBack", Value::boolean(chainVerification_.rolledBack));
        verification.set("lufsBefore", Value::number(chainVerification_.lufsBefore));
        verification.set("lufsAfter", Value::number(chainVerification_.lufsAfter));
        verification.set("truePeak", Value::number(chainVerification_.truePeak));
        verification.set("correlation", Value::number(chainVerification_.correlation));
        Value issueList = Value::array();
        for (const auto& issue : chainVerification_.issues) issueList.add(Value::text(issue));
        verification.set("issues", std::move(issueList));
        chain.set("verification", std::move(verification));

        root.set("chain", std::move(chain));

        return root.dump();
    }

    std::string uiAction(std::string_view actionId, std::string_view payload) override
    {
        referenceStore_.collectGarbage();

        if (actionId == "load_reference")
        {
            std::string error;
            if (referenceStore_.loadWav(std::string(payload), error))
            {
                referencePath_ = std::string(payload);
                lastUiError_.clear();
            }
            else
            {
                lastUiError_ = error;
            }
            return uiStateJson();
        }

        if (actionId == "clear_reference")
        {
            referenceStore_.clear();
            referencePath_.clear();
            abMix_.setCurrentAndTargetValue(0.0f);
            return uiStateJson();
        }

        if (actionId == "measure")
        {
            bridge_.setEnabled(true);
            bridge_.measureSession();
            return uiStateJson();
        }

        if (actionId == "apply_plan")
        {
            bridge_.setEnabled(true);
            bridge_.applyOverlaySession(overlaySessionJson(defaultModules()));
            planStatus_ = "applied";
            return uiStateJson();
        }

        if (actionId == "revert_plan")
        {
            bridge_.setEnabled(true);
            bridge_.revertSession();
            planStatus_ = "open";
            return uiStateJson();
        }

        if (actionId == "chain_scan")
        {
            // payload: a directory of VST3 bundles (e.g. the OPK build output).
            const std::string dir(payload);
            std::string error;
            if (dir.empty() || ! chain_.scan({dir}, &error))
                lastUiError_ = error.empty() ? "chain_scan needs a plugin directory" : error;
            else
                lastUiError_.clear();
            return uiStateJson();
        }

        if (actionId == "chain_config")
        {
            // Stores the config; the chain itself is (re)built in prepare() so
            // the audio thread never sees a topology change.
            chainConfig_ = std::string(payload);
            lastUiError_ = "chain configuration stored; it applies on the next prepare";
            return uiStateJson();
        }

        if (actionId == "chain_clear")
        {
            chainConfig_.clear();
            lastUiError_ = "chain configuration cleared; it applies on the next prepare";
            return uiStateJson();
        }

        if (actionId == "chain_param")
        {
            // payload: slotId|paramId|normalized
            const auto parts = split(std::string(payload), '|');
            if (parts.size() >= 3)
            {
                try
                {
                    const auto paramId = static_cast<std::uint32_t>(std::stoul(parts[1]));
                    const double value = std::stod(parts[2]);
                    if (!chain_.setParameter(parts[0], paramId, value))
                        lastUiError_ = "chain parameter rejected: " + parts[0];
                    else
                        lastUiError_.clear();
                }
                catch (...)
                {
                    lastUiError_ = "invalid chain_param payload";
                }
            }
            return uiStateJson();
        }

        if (actionId.rfind("apply_proposal:", 0) == 0)
        {
            const std::string id(actionId.substr(15));
            for (const auto& dip : proposeDips(kDipSource, kDipSibling, 1.0))
            {
                if (dipId(dip.freqHz) != id) continue;
                setPlain(kEqFreq, static_cast<float>(dip.freqHz));
                setPlain(kEqGain, static_cast<float>(dip.suggestedCutDb));
                setPlain(kEqQ, static_cast<float>(dip.q));
                setProposalStatus(id, "applied");
                break;
            }
            return uiStateJson();
        }

        if (actionId.rfind("skip_proposal:", 0) == 0)
        {
            const std::string id(actionId.substr(14));
            setProposalStatus(id, proposalStatus(id) == "applied" ? "open" : "skipped");
            return uiStateJson();
        }

        return {};
    }

    // ----------------------------------------------------------- assistant API --
    /// Run the signal-chain resolver for the assistant view.
    ResolutionResult resolveChain(const std::vector<SelectedModuleInstance>& instances) const
    {
        return resolveSignalChain(instances);
    }

    /// Masking-based bounded dip proposals for a source instrument vs a sibling.
    std::vector<MaskingDip> proposeDips(const std::string& sourcePresetId,
                                       const std::string& siblingPresetId,
                                       double sensitivity) const
    {
        const auto* source = findInstrumentPreset(sourcePresetId);
        const auto* sibling = findInstrumentPreset(siblingPresetId);
        if (source == nullptr || sibling == nullptr)
            return {};
        return proposeMaskingDips(source->bodyResonanceHz,
                                  sibling->maskingDangerZoneHzLo,
                                  sibling->maskingDangerZoneHzHi,
                                  source->targetBus,
                                  sensitivity);
    }

    /// Resolve a set of ChordStudio-signature modules into a real
    /// `chordstudio.overlay-session/v1` document.
    std::string overlaySessionJson(const std::vector<std::string>& moduleIds) const
    {
        return buildOverlaySessionJson(resolveSignalChain(moduleInstances(moduleIds)),
                                       defaultBindings(), sampleRate_, 1.0);
    }

    /// Default bus -> host-track binding (16-track engine).
    static std::vector<OverlayChannelBinding> defaultBindings()
    {
        return {
            {BusTarget::lead_vocal, "lead_vocal", 0},
            {BusTarget::bgv, "bgv", 1},
            {BusTarget::adlib, "adlib", 2},
            {BusTarget::bass808, "808_bass", 3},
            {BusTarget::drum_bus, "drum_bus", 4},
            {BusTarget::master, "master", -1},
        };
    }

    /// Publishes an in-memory reference (message thread; tests and hosts that
    /// already decoded a file).
    bool setReferenceBuffer(const float* left, const float* right, int frames,
                            double fileRate, const std::string& label, std::string& error)
    {
        return referenceStore_.setBuffer(left, right, frames, fileRate, label, error);
    }

    /// Drops the loaded reference.
    void clearReference()
    {
        referenceStore_.clear();
        referencePath_.clear();
        abMix_.setCurrentAndTargetValue(0.0f);
    }

    bool hasReference() const noexcept { return referenceStore_.hasBuffer(); }
    double getReferenceLufs() const noexcept { return referenceStore_.integratedLufs(); }
    double getReferenceDuration() const noexcept { return referenceStore_.durationSeconds(); }
    std::string getReferenceName() const { return referenceStore_.name(); }
    std::string lastUiError() const { return lastUiError_; }

    static constexpr double kMaxLookaheadMs = 20.0;

  private:
    static constexpr int kResponsePoints = 48;

    // The masking proposal pair. The JUCE editor passed these the other way
    // round, so its proposal list was always empty; the library only proposes
    // when the source's body resonance sits inside the sibling's danger band.
    static constexpr const char* kDipSource = "inst_preset_lead_vocal";
    static constexpr const char* kDipSibling = "inst_preset_808_sub";

    static std::vector<std::string> split(const std::string& text, char separator)
    {
        std::vector<std::string> parts;
        std::string current;
        for (const char c : text)
        {
            if (c == separator)
            {
                parts.push_back(current);
                current.clear();
            }
            else
            {
                current.push_back(c);
            }
        }
        parts.push_back(current);
        return parts;
    }

    /// (Re)builds the hosted chain from chainConfig_. Only called from
    /// prepare(), when the host guarantees no processing is running.
    void configureChain()
    {
        chainActive_ = false;
        chain_.release();
        if (chainConfig_.empty()) return;

        std::vector<ChainSlotConfig> configs;
        std::vector<std::string> modulePaths;
        std::string line;
        const auto consume = [&]() {
            if (line.empty()) return;
            const auto parts = split(line, '|');
            line.clear();
            if (parts.size() < 3) return;
            configs.push_back({parts[0], parts[1], parts[2]});
            modulePaths.push_back(parts[2]);
        };
        for (const char c : chainConfig_)
        {
            if (c == '\n')
                consume();
            else if (c != '\r')
                line.push_back(c);
        }
        consume();
        if (configs.empty()) return;

        std::string error;
        if (!chain_.scan(modulePaths, &error))
        {
            lastUiError_ = error;
            return;
        }
        for (const auto& config : configs)
        {
            if (!chain_.load(config, &error))
            {
                lastUiError_ = error;
                chain_.release();
                return;
            }
        }
        if (!chain_.prepare(sampleRate_, maxBlockSize_, 2, &error))
        {
            lastUiError_ = error;
            chain_.release();
            return;
        }
        chainActive_ = true;
        runChainProbe();
    }

    /// Renders a deterministic 1 s probe through the freshly configured chain
    /// and records the measurement. Runs in prepare(), never on the audio thread.
    void runChainProbe()
    {
        chainVerification_ = {};
        if (! chainActive_) return;

        constexpr int kFrames = 48000;
        std::vector<float> left (kFrames);
        std::vector<float> right (kFrames);
        std::uint32_t seed = 0x12345678u;
        float smoothL = 0.0f;
        float smoothR = 0.0f;
        for (int i = 0; i < kFrames; ++i)
        {
            seed = seed * 1664525u + 1013904223u;
            const float noiseL = static_cast<float> ((seed >> 8) & 0xFFFFu) / 32768.0f - 1.0f;
            seed = seed * 1664525u + 1013904223u;
            const float noiseR = static_cast<float> ((seed >> 8) & 0xFFFFu) / 32768.0f - 1.0f;
            smoothL = 0.98f * smoothL + 0.02f * noiseL;
            smoothR = 0.98f * smoothR + 0.02f * noiseR;
            left[static_cast<std::size_t> (i)] = smoothL * 4.0f;
            right[static_cast<std::size_t> (i)] = smoothR * 4.0f;
        }

        const auto result = verifyChainRender (chain_, left.data(), right.data(), kFrames,
                                               sampleRate_, {}, maxBlockSize_, false);
        chainVerification_.ran = true;
        chainVerification_.ok = result.ok;
        chainVerification_.rolledBack = result.rolledBack;
        chainVerification_.lufsBefore = result.lufsBefore;
        chainVerification_.lufsAfter = result.lufsAfter;
        chainVerification_.truePeak = result.truePeakDbtpAfter;
        chainVerification_.correlation = result.correlationAfter;
        chainVerification_.issues = result.issues;
    }

    float p(int index) const noexcept
    {
        return targets_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed);
    }
    bool b(int index) const noexcept { return p(index) > 0.5f; }

    void setPlain(int index, float value) noexcept
    {
        if (index < 0 || index >= kNumParams) return;
        targets_[static_cast<std::size_t>(index)].store(
            params_.info(index).clamp(value), std::memory_order_relaxed);
    }

    static std::vector<std::string> defaultModules()
    {
        return {
            "subtractive_foundation",
            "vocal_emotion_chain",
            "vocal_clarity_chain",
            "lowend_harmonic_stack",
            "mono_drum_anchor",
            "master_contour",
        };
    }

    static std::vector<SelectedModuleInstance> moduleInstances(const std::vector<std::string>& moduleIds)
    {
        std::vector<SelectedModuleInstance> instances;
        instances.reserve(moduleIds.size());
        for (const auto& id : moduleIds)
            instances.push_back({id, 0.8, true, false, BusTarget::master});
        return instances;
    }

    static std::vector<SelectedModuleInstance> defaultModuleInstances()
    {
        return moduleInstances(defaultModules());
    }

    static std::string dipId(double freqHz)
    {
        return "dip_" + std::to_string(static_cast<int>(std::lround(freqHz))) + "hz";
    }

    std::string proposalStatus(const std::string& id) const
    {
        for (const auto& entry : proposalStatus_)
            if (entry.first == id) return entry.second;
        return "open";
    }

    void setProposalStatus(const std::string& id, const std::string& status)
    {
        for (auto& entry : proposalStatus_)
            if (entry.first == id)
            {
                entry.second = status;
                return;
            }
        if (proposalStatus_.size() < 32) proposalStatus_.emplace_back(id, status);
    }

    // -------------------------------------------------------------- DSP steps --
    void mixReference(float* left, float* right, int frames) noexcept
    {
        const ReferenceData* reference = referenceStore_.acquire();
        if (reference == nullptr)
        {
            abMix_.setCurrentAndTargetValue(0.0f);
            return;
        }

        const bool wantB = b(kAbSource);
        abMix_.setTargetValue(wantB ? 1.0f : 0.0f);
        if (! abMix_.isSmoothing() && abMix_.getCurrentValue() <= 0.0f)
        {
            referenceStore_.release();
            return;
        }

        float gain = static_cast<float>(dbToLinear(p(kAbRefGain)));
        if (b(kAbMatch))
        {
            // Match B to A: the mix's integrated loudness is the anchor.
            const double mixLufs = lufs_.integratedLufs();
            const double refLufs = reference->lufs;
            if (mixLufs > -60.0 && refLufs > -60.0)
                gain *= static_cast<float>(dbToLinear(std::clamp(mixLufs - refLufs, -24.0, 24.0)));
        }

        constexpr int kChunk = 64;
        float refL[kChunk];
        float refR[kChunk];
        const int delay = limiter_.lookaheadSamples();
        for (int offset = 0; offset < frames; offset += kChunk)
        {
            const int chunk = std::min(kChunk, frames - offset);
            referencePlayer_.render(*reference, refL, refR, chunk, delay, gain, wantB);
            for (int i = 0; i < chunk; ++i)
            {
                const float t = abMix_.getNextValue();
                const float aGain = std::cos(t * 1.57079632679489661923f);
                const float bGain = std::sin(t * 1.57079632679489661923f);
                left[offset + i] = left[offset + i] * aGain + refL[i] * bGain;
                right[offset + i] = right[offset + i] * aGain + refR[i] * bGain;
            }
        }

        referenceStore_.release();
    }

    void applyLatencyPad(float* left, float* right, int frames) noexcept
    {
        const int pad = fixedLatencySamples_ - limiter_.lookaheadSamples();
        if (pad <= 0 || padL_.empty()) return;
        const int cap = static_cast<int>(padL_.size());
        if (pad >= cap) return;
        for (int i = 0; i < frames; ++i)
        {
            int read = padWrite_ - pad;
            if (read < 0) read += cap;
            const float delayedL = padL_[static_cast<std::size_t>(read)];
            const float delayedR = padR_[static_cast<std::size_t>(read)];
            padL_[static_cast<std::size_t>(padWrite_)] = left[i];
            padR_[static_cast<std::size_t>(padWrite_)] = right[i];
            left[i] = delayedL;
            right[i] = delayedR;
            padWrite_ = (padWrite_ + 1) % cap;
        }
    }

    void processUnified(float* left, float* right, int frames, int channels) noexcept
    {
        // Unified standard layer, as far as the source workspace's vst-unified
        // library implements it: an empty FX chain, a passthrough auto-gain and
        // oversampler, a DC blocker and the dry/wet mix. The oversample and
        // auto-gain parameters are still stored so the host surface matches.
        const float mix = std::clamp(p(kUniMix), 0.0f, 100.0f) * 0.01f;
        (void) b(kUniAutogain);
        (void) static_cast<int>(p(kUniOversample));

        float* channelData[2] = {left, right};
        for (int ch = 0; ch < channels; ++ch)
        {
            float* data = channelData[ch];
            float& x1 = dcX1_[static_cast<std::size_t>(ch)];
            float& y1 = dcY1_[static_cast<std::size_t>(ch)];
            for (int i = 0; i < frames; ++i)
            {
                const float dry = data[i];
                const float y = dry - x1 + 0.995f * y1;
                x1 = dry;
                y1 = y;
                data[i] = dry * (1.0f - mix) + y * mix;
            }
        }
    }

    void runAnalysis(const float* left, const float* right, int frames) noexcept
    {
        lufs_.processBlock(left, right, frames);

        const bool doSpectrum = (analysisBlock_++ % 4) == 0;
        const int scratchCap = static_cast<int>(monoScratch_.size());
        if (scratchCap <= 0) return;
        for (int offset = 0; offset < frames; offset += scratchCap)
        {
            const int chunk = std::min(scratchCap, frames - offset);
            for (int i = 0; i < chunk; ++i)
                monoScratch_[static_cast<std::size_t>(i)] = 0.5f * (left[offset + i] + right[offset + i]);
            if (doSpectrum)
                spectrum_.processBlock(monoScratch_.data(), chunk);
            onset_.processBlock(monoScratch_.data(), chunk);
        }
    }

    void publishMeters(const float* left, const float* right, int frames) noexcept
    {
        float peakL = 0.0f;
        float peakR = 0.0f;
        for (int i = 0; i < frames; ++i)
        {
            peakL = std::max(peakL, std::fabs(left[i]));
            peakR = std::max(peakR, std::fabs(right[i]));
            scope_.write(left[i], right[i]);
        }

        meters_.setValue(meterOutL_, static_cast<float>(linearToDb(peakL)));
        meters_.setValue(meterOutR_, static_cast<float>(linearToDb(peakR)));
        meters_.setValue(meterMomentary_, static_cast<float>(lufs_.momentaryLufs()));
        meters_.setValue(meterShortTerm_, static_cast<float>(lufs_.shortTermLufs()));
        meters_.setValue(meterIntegrated_, static_cast<float>(lufs_.integratedLufs()));
        meters_.setValue(meterTruePeak_, static_cast<float>(lufs_.truePeakDb()));
        meters_.setValue(meterCentroid_, static_cast<float>(spectrum_.centroidHz()));
        meters_.setValue(meterBpm_, static_cast<float>(onset_.bpm()));
        meters_.setValue(meterGainReduction_,
                         static_cast<float>(std::max(compL_.currentGainReductionDb(),
                                                     compR_.currentGainReductionDb())));
        const auto& bands = spectrum_.bandsDb();
        for (std::size_t i = 0; i < meterBands_.size() && i < bands.size(); ++i)
            meters_.setValue(meterBands_[i], bands[i]);
    }

    void updateResponse() noexcept
    {
        const auto coeffs = computeRbjCoefficients(BiquadType::peaking,
                                                  static_cast<double>(p(kEqFreq)),
                                                  sampleRate_ > 0.0 ? sampleRate_ : kFallbackSampleRate,
                                                  static_cast<double>(p(kEqQ)),
                                                  static_cast<double>(p(kEqGain)));
        for (int i = 0; i < kResponsePoints; ++i)
            response_.setGainDb(i, static_cast<float>(evaluateBiquadAnalyticMagnitudeDb(
                                        coeffs, responseFreqs_[static_cast<std::size_t>(i)],
                                        sampleRate_ > 0.0 ? sampleRate_ : kFallbackSampleRate)));
    }

    // ------------------------------------------------------------- members --
    ParamRegistry params_;
    MeterRegistry meters_;
    Scope scope_;
    ResponseCurve response_;
    std::array<std::atomic<float>, kNumParams> targets_{};

    MeterIndex meterOutL_ = kInvalidMeter;
    MeterIndex meterOutR_ = kInvalidMeter;
    MeterIndex meterMomentary_ = kInvalidMeter;
    MeterIndex meterShortTerm_ = kInvalidMeter;
    MeterIndex meterIntegrated_ = kInvalidMeter;
    MeterIndex meterTruePeak_ = kInvalidMeter;
    MeterIndex meterCentroid_ = kInvalidMeter;
    MeterIndex meterBpm_ = kInvalidMeter;
    MeterIndex meterGainReduction_ = kInvalidMeter;
    std::array<MeterIndex, 16> meterBands_{};

    DspBiquadFilter eqL_;
    DspBiquadFilter eqR_;
    DspCompressor compL_;
    DspCompressor compR_;
    DspLookaheadLimiter limiter_;
    LufsMeter lufs_;
    SpectrumAnalyzer spectrum_;
    OnsetDetector onset_;

    ReferenceStore referenceStore_;
    ReferencePlayer referencePlayer_;
    std::string referencePath_;
    std::vector<float> padL_;
    std::vector<float> padR_;
    int padWrite_ = 0;

    LinearSmoothedValue masterGain_;
    LinearSmoothedValue panSmoothed_;
    LinearSmoothedValue abMix_;

    std::vector<float> monoScratch_;
    std::vector<float> monoRight_;
    std::array<double, kResponsePoints> responseFreqs_{};

    double sampleRate_ = kDefaultSampleRate;
    int maxBlockSize_ = kDefaultBlockSize;
    int fixedLatencySamples_ = 0;
    int analysisBlock_ = 0;

    double lastEqFreq_ = -1.0;
    double lastEqGain_ = 999.0;
    double lastEqQ_ = -1.0;
    float lastCompThreshold_ = 9999.0f;
    float lastCompRatio_ = -1.0f;
    float lastCompAttack_ = -1.0f;
    float lastCompRelease_ = -1.0f;
    float lastCompMakeup_ = 9999.0f;

    float dcX1_[2] = {0.0f, 0.0f};
    float dcY1_[2] = {0.0f, 0.0f};

    // Assistant / UI state (message thread only).
    struct ChainVerification
    {
        bool ran { false };
        bool ok { false };
        bool rolledBack { false };
        double lufsBefore { -70.0 };
        double lufsAfter { -70.0 };
        double truePeak { -140.0 };
        double correlation { 0.0 };
        std::vector<std::string> issues;
    };

    PluginChain chain_;
    ChainVerification chainVerification_;
    std::string chainConfig_;
    bool chainActive_ = false;
    ChordStudioBridge bridge_;
    std::string planStatus_ = "open";
    std::vector<std::pair<std::string, std::string>> proposalStatus_;
    std::string lastUiError_;
};

} // namespace opk::plugins
