#pragma once

// Overlay Modulator on OPK, slice 1: the classic modulation engine
// (ring mod, LFO filter mod, chorus, flanger, phaser, tremolo, auto-pan,
// rotary, output). The six curve-driven shapers, tempo sync and presets are
// the next slice.
//
// The per-sample chain deliberately mirrors the JUCE plugin's processBlock so
// the two can be compared line by line.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <mutex>
#include <span>
#include <string>

#include <opk/plugin.h>
#include <opk/rt/ScopedNoDenormals.h>
#include <opk/rt/realtime.h>
#include <opk/scope.h>

#include "dsp/Curve.h"
#include "dsp/Lfo.h"
#include "dsp/ModDelay.h"
#include "dsp/Svf.h"
#include "opk_params.generated.h"

namespace opk::plugins {

namespace dsp = ::overlay::modulator::dsp;

class OverlayModulatorPlugin final : public Plugin {
  public:
    enum Param : int {
        kWave = 0,

        kRingOn,
        kRingFreq,
        kRingMix,

        kFmodOn,
        kFmodRate,
        kFmodDepth,
        kFmodCutoff,
        kFmodReso,
        kFmodMix,

        kChorusOn,
        kChorusRate,
        kChorusDepth,
        kChorusMix,
        kChorusFb,
        kChorusWidth,

        kFlangerOn,
        kFlangerRate,
        kFlangerDepth,
        kFlangerMix,
        kFlangerFb,

        kPhaserOn,
        kPhaserRate,
        kPhaserDepth,
        kPhaserMix,
        kPhaserFb,
        kPhaserStages,

        kTremOn,
        kTremRate,
        kTremDepth,
        kTremShape,
        kTremStereo,

        kPanOn,
        kPanRate,
        kPanDepth,

        kRotaryOn,
        kRotaryRate,
        kRotaryDepth,
        kRotaryMix,

        kOutput,

        // ---- Shapers (slice 2) ----
        kShVolOn, kShVolRate, kShVolDepth, kShVolEnv,
        kShFltOn, kShFltRate, kShFltDepth, kShFltEnv,
        kShPanOn, kShPanRate, kShPanDepth, kShPanEnv,
        kShWidOn, kShWidRate, kShWidDepth, kShWidEnv,
        kShCrsOn, kShCrsRate, kShCrsDepth, kShCrsEnv,
        kShDrvOn, kShDrvRate, kShDrvDepth, kShDrvEnv,
        kFltType, kFltLo, kFltHi, kFltReso,
        kCrsBits, kCrsDown,
        kDrvMax, kDrvType,
        kTrigMode, kTrigThreshold,
        kEnvAttack, kEnvRelease, kEnvGain,
        kSmooth, kShaperMix,

        kNumParams,
    };

    OverlayModulatorPlugin() noexcept {
        static_assert(opk::generated::kOverlayModulatorParams.size() == kNumParams,
                      "params.json and the Param enum are out of sync");
        opk::generated::registerOverlayModulatorParams(params_);
        opk::generated::registerOverlayModulatorMeters(meters_);
        meterL_ = meters_.find("out.l");
        meterR_ = meters_.find("out.r");
        for (int i = 0; i < kNumParams; ++i) {
            targets_[static_cast<std::size_t>(i)].store(params_.info(i).defaultValue,
                                                        std::memory_order_relaxed);
        }

        for (int s = 0; s < kNumShapers; ++s) {
            curveTexts_[static_cast<std::size_t>(s)] = defaultCurveText(s);
            curves_[static_cast<std::size_t>(s)].publish(
                dsp::Curve::deserialize(curveTexts_[static_cast<std::size_t>(s)]));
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

    void prepare(const PrepareContext& context) override {
        sampleRate_ = context.sampleRate > 0.0 ? context.sampleRate : kDefaultSampleRate;

        lfoFmod_.prepare(sampleRate_);
        lfoChorus_.prepare(sampleRate_);
        lfoFlanger_.prepare(sampleRate_);
        lfoPhaser_.prepare(sampleRate_);
        lfoTrem_.prepare(sampleRate_);
        lfoPan_.prepare(sampleRate_);
        lfoRotary_.prepare(sampleRate_);

        chorus_.prepare(sampleRate_, 40.0f);
        flanger_.prepare(sampleRate_, 20.0f);

        fmodL_.prepare(sampleRate_);
        fmodR_.prepare(sampleRate_);
        fmodL_.setType(dsp::StateVariableFilter::Type::lowPass);
        fmodR_.setType(dsp::StateVariableFilter::Type::lowPass);

        shpFilterL_.prepare(sampleRate_);
        shpFilterR_.prepare(sampleRate_);
        transient_.prepare(sampleRate_);

        reset();
    }

    void reset() override {
        ringPhase_ = 0.0f;
        phaserFbL_ = phaserFbR_ = 0.0f;
        for (auto& stage : phaserL_) stage.reset();
        for (auto& stage : phaserR_) stage.reset();

        fmodL_.reset();
        fmodR_.reset();

        lfoFmod_.reset();
        lfoChorus_.reset();
        lfoFlanger_.reset();
        lfoPhaser_.reset();
        lfoTrem_.reset();
        lfoPan_.reset();
        lfoRotary_.reset();

        chorus_.reset();
        flanger_.reset();

        ySmooth_.fill(0.0f);
        for (int s = 0; s < kNumShapers; ++s) {
            ySmooth_[static_cast<std::size_t>(s)] =
                curves_[static_cast<std::size_t>(s)].acquire().evaluate(0.0f);
        }
        beatPos_ = 0.0;
        freeBeat_ = 0.0;
        envLevel_ = 0.0f;
        crushHoldL_ = crushHoldR_ = 0.0f;
        crushPhase_ = 1.0;
        driveDcL_.reset();
        driveDcR_.reset();
        transient_.reset();
        shpFilterL_.reset();
        shpFilterR_.reset();

        for (int i = 0; i < meters_.size(); ++i) meters_.setValue(i, meters_.info(i).min);
        scope_.clear();
    }

    OPK_NONBLOCKING void process(const ProcessContext& context, const AudioBlock& audio,
                                 std::span<const Event> events) noexcept override {
        const rt::ScopedNoDenormals noDenormals;
        if (!audio.valid()) return;

        midiTrigCount_ = midiTrigNext_ = 0;
        for (const Event& event : events) {
            if (event.type == EventType::ParamValue && event.param >= 0 &&
                event.param < kNumParams) {
                targets_[static_cast<std::size_t>(event.param)].store(
                    params_.denormalise(event.param, event.value), std::memory_order_relaxed);
            } else if (event.type == EventType::NoteOn &&
                       midiTrigCount_ < static_cast<int>(midiTrig_.size())) {
                midiTrig_[static_cast<std::size_t>(midiTrigCount_++)] = event.sampleOffset;
            }
        }

        const auto p = [this](int index) noexcept {
            return targets_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed);
        };
        const auto on = [&p](int index) noexcept { return p(index) > 0.5f; };

        // ---------------- Shapers: per-block setup ----------------
        bool anyShaper = false;
        for (int s = 0; s < kNumShapers; ++s) {
            auto& block = sb_[static_cast<std::size_t>(s)];
            const int base = shaperBase(s);
            block.on = p(base + kShaperOnOffset) > 0.5f;
            block.cycleBeats = rateBeats(static_cast<int>(p(base + kShaperRateOffset)));
            block.depth = p(base + kShaperDepthOffset);
            block.envAmt = p(base + kShaperEnvOffset);
            block.curve = &curves_[static_cast<std::size_t>(s)].acquire();
            anyShaper = anyShaper || block.on;
        }

        trigModeIdx_ = static_cast<int>(p(kTrigMode));
        trigThresholdLin_ = std::pow(10.0f, p(kTrigThreshold) * 0.05f);
        envAtk_ = std::exp(-1.0f /
                          (p(kEnvAttack) * 0.001f * static_cast<float>(sampleRate_)));
        envRel_ = std::exp(-1.0f /
                          (p(kEnvRelease) * 0.001f * static_cast<float>(sampleRate_)));
        envGainLin_ = std::pow(10.0f, p(kEnvGain) * 0.05f);
        const float smoothMs = p(kSmooth);
        smoothK_ = smoothMs <= 0.01f
                       ? 1.0f
                       : 1.0f - std::exp(-1.0f /
                                        (smoothMs * 0.001f * static_cast<float>(sampleRate_)));
        shaperMixAmt_ = p(kShaperMix);
        {
            static constexpr dsp::StateVariableFilter::Type kFilterTypes[3] = {
                dsp::StateVariableFilter::Type::lowPass,
                dsp::StateVariableFilter::Type::highPass,
                dsp::StateVariableFilter::Type::bandPass};
            const auto type = kFilterTypes[std::clamp(static_cast<int>(p(kFltType)), 0, 2)];
            shpFilterL_.setType(type);
            shpFilterR_.setType(type);
            shpFilterL_.setResonance(p(kFltReso));
            shpFilterR_.setResonance(p(kFltReso));
        }
        fltLoHz_ = p(kFltLo);
        fltHiHz_ = p(kFltHi);
        crushBits_ = p(kCrsBits);
        crushDown_ = p(kCrsDown);
        driveMaxDb_ = p(kDrvMax);
        driveType_ = static_cast<int>(p(kDrvType));

        // Shaper clock: host PPQ while the transport plays, free counter otherwise.
        beatInc_ = context.transport.bpm / 60.0 / sampleRate_;
        beatPos_ = (trigModeIdx_ == 0 && context.transport.playing) ? context.transport.ppqPosition
                                                                  : freeBeat_;

        const dsp::Lfo::Wave wave = currentWave(p(kWave));
        const dsp::Lfo::Wave tremWave = shapeWave(static_cast<int>(p(kTremShape)));

        lfoFmod_.configure(p(kFmodRate), wave, 0.0f);
        lfoChorus_.configure(p(kChorusRate), wave, 0.5f * p(kChorusWidth));
        lfoFlanger_.configure(p(kFlangerRate), wave, 0.25f);
        lfoPhaser_.configure(p(kPhaserRate), wave, 0.25f);
        lfoTrem_.configure(p(kTremRate), tremWave, p(kTremStereo) / 360.0f);
        lfoPan_.configure(p(kPanRate), wave, 0.0f);
        lfoRotary_.configure(p(kRotaryRate), wave, 0.25f);

        chorus_.setTimeMs(7.0f, 1.0f + 7.0f * p(kChorusDepth));
        chorus_.setFeedback(p(kChorusFb));
        chorus_.setMix(p(kChorusMix) * (on(kChorusOn) ? 1.0f : 0.0f));

        flanger_.setTimeMs(1.0f, 0.5f + 2.5f * p(kFlangerDepth));
        flanger_.setFeedback(p(kFlangerFb));
        flanger_.setMix(p(kFlangerMix) * (on(kFlangerOn) ? 1.0f : 0.0f));

        static constexpr int kStageCounts[4] = {4, 6, 8, 12};
        const int stages = kStageCounts[std::clamp(static_cast<int>(p(kPhaserStages)), 0, 3)];

        const bool ringEnabled = on(kRingOn);
        const bool fmodEnabled = on(kFmodOn);
        const bool chorusEnabled = on(kChorusOn);
        const bool flangerEnabled = on(kFlangerOn);
        const bool phaserEnabled = on(kPhaserOn);
        const bool tremEnabled = on(kTremOn);
        const bool panEnabled = on(kPanOn);
        const bool rotaryEnabled = on(kRotaryOn);

        const float phaserFbAmt = p(kPhaserFb);
        const float phaserDepthAmt = p(kPhaserDepth);
        const float phaserMixAmt = p(kPhaserMix) * (phaserEnabled ? 1.0f : 0.0f);

        const float ringMixAmt = p(kRingMix);
        const float ringInc = 6.283185307179586f * p(kRingFreq) / static_cast<float>(sampleRate_);
        const float fmodDepthAmt = p(kFmodDepth);
        const float fmodCutoffHz = std::max(40.0f, p(kFmodCutoff));
        const float fmodMixAmt = p(kFmodMix) * (fmodEnabled ? 1.0f : 0.0f);
        fmodL_.setResonance(p(kFmodReso));
        fmodR_.setResonance(p(kFmodReso));

        const float tremDepthAmt = p(kTremDepth);
        const float panDepthAmt = p(kPanDepth);
        const float rotaryDepthAmt = p(kRotaryDepth);
        const float rotaryMixAmt = p(kRotaryMix) * (rotaryEnabled ? 1.0f : 0.0f);

        const float outGain = std::pow(10.0f, p(kOutput) * 0.05f);

        const int channels = std::min(audio.numChannels, 2);
        float* left = audio.channels[0];
        float* right = channels > 1 ? audio.channels[1] : left;

        float peakL = 0.0f;
        float peakR = 0.0f;

        for (int i = 0; i < audio.numFrames; ++i) {
            float xl = left[i];
            float xr = right[i];

            // Shapers first (no-ops with every shaper off; the beat clock still
            // advances so the phase stays continuous).
            if (anyShaper) {
                processShapers(xl, xr, i);
            } else {
                beatPos_ += beatInc_;
            }

            // Ring mod
            const float ringMod = std::sin(ringPhase_);
            ringPhase_ += ringInc;
            if (ringPhase_ > 6.283185307179586f) ringPhase_ -= 6.283185307179586f;
            if (ringEnabled) {
                xl = xl * (1.0f - ringMixAmt) + (xl * ringMod) * ringMixAmt;
                xr = xr * (1.0f - ringMixAmt) + (xr * ringMod) * ringMixAmt;
            }

            // Filter mod
            if (fmodEnabled) {
                const float ml = lfoFmod_.left.process();
                const float mr = lfoFmod_.right.process();
                const float cl = std::clamp(fmodCutoffHz * std::pow(2.0f, fmodDepthAmt * 3.0f * ml),
                                            40.0f, 18000.0f);
                const float cr = std::clamp(fmodCutoffHz * std::pow(2.0f, fmodDepthAmt * 3.0f * mr),
                                            40.0f, 18000.0f);
                fmodL_.setCutoffFrequency(cl);
                fmodR_.setCutoffFrequency(cr);
                const float wetL = fmodL_.processSample(xl);
                const float wetR = fmodR_.processSample(xr);
                xl = xl * (1.0f - fmodMixAmt) + wetL * fmodMixAmt;
                xr = xr * (1.0f - fmodMixAmt) + wetR * fmodMixAmt;
            }

            // Chorus (LFO always advances, matching the original)
            {
                const float ml = lfoChorus_.left.process();
                const float mr = lfoChorus_.right.process();
                if (chorusEnabled) chorus_.process(xl, xr, ml, mr);
            }

            // Flanger
            if (flangerEnabled) {
                const float ml = lfoFlanger_.left.process();
                const float mr = lfoFlanger_.right.process();
                flanger_.process(xl, xr, ml, mr);
            }

            // Phaser
            if (phaserEnabled) {
                const float ml = lfoPhaser_.left.process();
                const float mr = lfoPhaser_.right.process();
                const float fl = 300.0f * std::pow(2.0f, phaserDepthAmt * 2.5f * ml);
                const float fr = 300.0f * std::pow(2.0f, phaserDepthAmt * 2.5f * mr);

                float yl = xl + phaserFbL_ * phaserFbAmt;
                float yr = xr + phaserFbR_ * phaserFbAmt;
                for (int s = 0; s < stages; ++s) {
                    phaserL_[static_cast<std::size_t>(s)].setFrequency(sampleRate_, fl);
                    phaserR_[static_cast<std::size_t>(s)].setFrequency(sampleRate_, fr);
                    yl = phaserL_[static_cast<std::size_t>(s)].process(yl);
                    yr = phaserR_[static_cast<std::size_t>(s)].process(yr);
                }
                phaserFbL_ = yl;
                phaserFbR_ = yr;

                xl = xl * (1.0f - phaserMixAmt) + yl * phaserMixAmt;
                xr = xr * (1.0f - phaserMixAmt) + yr * phaserMixAmt;
            }

            // Tremolo
            if (tremEnabled) {
                const float ml = lfoTrem_.left.process();
                const float mr = lfoTrem_.right.process();
                xl *= 1.0f - tremDepthAmt * 0.5f * (1.0f - ml);
                xr *= 1.0f - tremDepthAmt * 0.5f * (1.0f - mr);
            }

            // Auto-pan
            if (panEnabled) {
                const float m = lfoPan_.left.process();
                const float pos = std::clamp(0.5f + 0.5f * panDepthAmt * m, 0.0f, 1.0f);
                xl *= std::cos(pos * 1.5707963267948966f);
                xr *= std::sin(pos * 1.5707963267948966f);
            }

            // Rotary (AM + pan)
            if (rotaryEnabled) {
                const float ml = lfoRotary_.left.process();
                const float mr = lfoRotary_.right.process();
                const float am = 1.0f - rotaryDepthAmt * 0.35f * (1.0f - ml);
                const float pos = std::clamp(0.5f + 0.5f * rotaryDepthAmt * mr, 0.0f, 1.0f);
                const float dl = xl;
                const float dr = xr;
                const float rl = xl * am * std::cos(pos * 1.5707963267948966f);
                const float rr = xr * am * std::sin(pos * 1.5707963267948966f);
                xl = dl * (1.0f - rotaryMixAmt) + rl * rotaryMixAmt;
                xr = dr * (1.0f - rotaryMixAmt) + rr * rotaryMixAmt;
            }

            left[i] = xl * outGain;
            right[i] = xr * outGain;

            peakL = std::max(peakL, std::fabs(left[i]));
            peakR = std::max(peakR, std::fabs(right[i]));
            scope_.write(left[i], right[i]);
        }

        freeBeat_ = beatPos_;
        for (int s = 0; s < kNumShapers; ++s) {
            const double cycle = sb_[static_cast<std::size_t>(s)].cycleBeats;
            const double c = cycle > 0.0 ? beatPos_ / cycle : 0.0;
            livePhase_[static_cast<std::size_t>(s)].store(static_cast<float>(c - std::floor(c)),
                                                          std::memory_order_relaxed);
            liveValue_[static_cast<std::size_t>(s)].store(ySmooth_[static_cast<std::size_t>(s)],
                                                          std::memory_order_relaxed);
        }

        meters_.setValue(meterL_, 20.0f * std::log10(std::max(peakL, 1e-6f)));
        meters_.setValue(meterR_, 20.0f * std::log10(std::max(peakR, 1e-6f)));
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
        const std::lock_guard lock(curveMutex_);
        for (const auto& text : curveTexts_) writer.writeString(text);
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

        const std::lock_guard lock(curveMutex_);
        for (int s = 0; s < kNumShapers && reader.remaining() > 0; ++s) {
            std::string_view text;
            if (!reader.readString(text)) break;
            curveTexts_[static_cast<std::size_t>(s)] =
                dsp::Curve::deserialize(std::string(text)).serialize();
        }
        for (int s = 0; s < kNumShapers; ++s) {
            curves_[static_cast<std::size_t>(s)].publish(
                dsp::Curve::deserialize(curveTexts_[static_cast<std::size_t>(s)]));
        }
        return true;
    }

    // --------------------------------------------------------------- curves --
    // Message thread. Canonicalises and hands the curve to the audio thread.
    void setCurveText(int shaper, const std::string& text) {
        if (shaper < 0 || shaper >= kNumShapers) return;
        const std::lock_guard lock(curveMutex_);
        const std::string canonical = dsp::Curve::deserialize(text).serialize();
        curveTexts_[static_cast<std::size_t>(shaper)] = canonical;
        curves_[static_cast<std::size_t>(shaper)].publish(dsp::Curve::deserialize(canonical));
    }

    std::string curveText(int shaper) const {
        if (shaper < 0 || shaper >= kNumShapers) return {};
        const std::lock_guard lock(curveMutex_);
        return curveTexts_[static_cast<std::size_t>(shaper)];
    }

    float shaperPhase(int shaper) const noexcept {
        if (shaper < 0 || shaper >= kNumShapers) return 0.0f;
        return livePhase_[static_cast<std::size_t>(shaper)].load(std::memory_order_relaxed);
    }

    float shaperValue(int shaper) const noexcept {
        if (shaper < 0 || shaper >= kNumShapers) return 0.0f;
        return liveValue_[static_cast<std::size_t>(shaper)].load(std::memory_order_relaxed);
    }

    // ------------------------------------------------------------ UI extras --
    std::string uiStateJson() override {
        const std::lock_guard lock(curveMutex_);
        std::string json = "{\"curves\":[";
        for (int s = 0; s < kNumShapers; ++s) {
            if (s != 0) json += ',';
            json += '"';
            json += jsonEscaped(curveTexts_[static_cast<std::size_t>(s)]);
            json += '"';
        }
        json += "]}";
        return json;
    }

    std::string uiAction(std::string_view actionId, std::string_view payload) override {
        if (actionId == "setCurve") {
            const std::size_t separator = payload.find('|');
            if (separator == std::string_view::npos) return {};
            const int shaper = std::atoi(std::string(payload.substr(0, separator)).c_str());
            setCurveText(shaper, std::string(payload.substr(separator + 1)));
            return uiStateJson();
        }
        return {};
    }

  private:
    // ---------------------------------------------------------------- shapers --
    static constexpr int kNumShapers = 6;
    enum ShaperKind { kShaperVolume = 0, kShaperFilter, kShaperPan, kShaperWidth, kShaperCrush, kShaperDrive };
    enum ShaperOffset { kShaperOnOffset = 0, kShaperRateOffset, kShaperDepthOffset, kShaperEnvOffset };

    static constexpr int shaperBase(int shaper) noexcept { return kShVolOn + shaper * 4; }

    static double rateBeats(int index) noexcept {
        static constexpr double kBeats[20] = {
            32.0, 16.0, 8.0, 4.0,
            3.0, 2.0, 4.0 / 3.0, 1.5, 1.0, 2.0 / 3.0, 0.75, 0.5, 1.0 / 3.0,
            0.375, 0.25, 1.0 / 6.0, 0.1875, 0.125, 1.0 / 12.0, 0.0625};
        return kBeats[std::clamp(index, 0, 19)];
    }

    static std::string defaultCurveText(int shaper) {
        switch (shaper) {
            case kShaperVolume:
                return "CV1|3|0,0,2|0.45,1,0|0.97,1,0"; // sidechain-style pump
            case kShaperFilter:
                return "CV1|2|0,0,2|0.5,1,2"; // smooth up/down sweep
            case kShaperPan:
            case kShaperWidth:
                return "CV1|4|0,0.5,2|0.25,1,2|0.5,0.5,2|0.75,0,2"; // sine
            case kShaperCrush:
                return "CV1|4|0,0,0|0.4999,0,0|0.5,1,0|0.9999,1,0"; // square on/off
            case kShaperDrive:
            default:
                return "CV1|2|0,0,0|0.99,1,0"; // ramp up
        }
    }

    static std::string jsonEscaped(const std::string& text) {
        std::string out;
        out.reserve(text.size() + 8);
        for (const char c : text) {
            if (c == '"' || c == '\\') {
                out += '\\';
                out += c;
            } else if (static_cast<unsigned char>(c) < 0x20) {
                out += ' ';
            } else {
                out += c;
            }
        }
        return out;
    }

    static float driveShape(float x, int type) noexcept {
        switch (type) {
            case 1:
                return std::tanh(x * 0.9f + 0.12f * x * x); // tube (asymmetric)
            case 2:
                return x >= 0.0f ? 1.0f - std::exp(-x)
                                : -0.6f * (1.0f - std::exp(x / 0.6f)); // diode
            default:
                return std::tanh(x); // tape
        }
    }

    struct DriveDcBlocker {
        float x1{0.0f}, y1{0.0f};
        float process(float x) noexcept {
            const float y = x - x1 + 0.995f * y1;
            x1 = x;
            y1 = y;
            return y;
        }
        void reset() noexcept { x1 = y1 = 0.0f; }
    };

    // Onset detector: fast envelope 6 dB above a slow one, above threshold,
    // at most once per 60 ms.
    struct TransientDetector {
        void prepare(double sampleRate) noexcept {
            attackCoeff = static_cast<float>(std::exp(-1.0 / (0.001 * sampleRate)));
            releaseCoeff = static_cast<float>(std::exp(-1.0 / (0.010 * sampleRate)));
            slowCoeff = static_cast<float>(std::exp(-1.0 / (0.100 * sampleRate)));
            holdoffSamples = static_cast<int>(0.060 * sampleRate);
        }
        void reset() noexcept {
            fast = slow = 0.0f;
            holdoff = 0;
        }
        bool process(float level, float thresholdLin) noexcept {
            fast = level > fast ? level + (fast - level) * attackCoeff
                                : level + (fast - level) * releaseCoeff;
            slow = level + (slow - level) * slowCoeff;
            if (holdoff > 0) {
                --holdoff;
                return false;
            }
            if (fast > thresholdLin && fast > 2.0f * slow + 1.0e-6f) {
                holdoff = holdoffSamples;
                return true;
            }
            return false;
        }

        float fast{0.0f}, slow{0.0f};
        int holdoff{0};
        float attackCoeff{0.0f}, releaseCoeff{0.0f}, slowCoeff{0.0f};
        int holdoffSamples{0};
    };

    struct ShaperBlock {
        bool on{false};
        double cycleBeats{1.0};
        float depth{0.0f};
        float envAmt{0.0f};
        const dsp::Curve* curve{nullptr};
    };

    void processShapers(float& xl, float& xr, int sample) noexcept {
        while (midiTrigNext_ < midiTrigCount_ &&
               midiTrig_[static_cast<std::size_t>(midiTrigNext_)] <= sample) {
            if (trigModeIdx_ == 1 &&
                midiTrig_[static_cast<std::size_t>(midiTrigNext_)] == sample) {
                beatPos_ = 0.0;
            }
            ++midiTrigNext_;
        }

        const float level = std::max(std::abs(xl), std::abs(xr));
        if (trigModeIdx_ == 2 && transient_.process(level, trigThresholdLin_)) beatPos_ = 0.0;

        envLevel_ = level > envLevel_ ? level + (envLevel_ - level) * envAtk_
                                      : level + (envLevel_ - level) * envRel_;
        const float env01 = std::min(1.0f, envLevel_ * envGainLin_);

        for (int s = 0; s < kNumShapers; ++s) {
            const auto& block = sb_[static_cast<std::size_t>(s)];
            if (!block.on) continue;
            const double c = beatPos_ / block.cycleBeats;
            const float phase = static_cast<float>(c - std::floor(c));
            const float yc = block.curve->evaluate(phase);
            const float yv = yc + (env01 - yc) * block.envAmt;
            ySmooth_[static_cast<std::size_t>(s)] +=
                (yv - ySmooth_[static_cast<std::size_t>(s)]) * smoothK_;
        }
        beatPos_ += beatInc_;

        const auto y = [this](int s) noexcept { return ySmooth_[static_cast<std::size_t>(s)]; };
        const float dryL = xl;
        const float dryR = xr;

        if (sb_[static_cast<std::size_t>(kShaperDrive)].on) {
            const float a = sb_[static_cast<std::size_t>(kShaperDrive)].depth * y(kShaperDrive);
            const float g = std::pow(10.0f, a * driveMaxDb_ * 0.05f);
            const float norm = 1.0f / std::sqrt(g);
            xl += a * (driveDcL_.process(driveShape(xl * g, driveType_)) * norm - xl);
            xr += a * (driveDcR_.process(driveShape(xr * g, driveType_)) * norm - xr);
        } else {
            driveDcL_.reset();
            driveDcR_.reset();
        }

        if (sb_[static_cast<std::size_t>(kShaperCrush)].on) {
            const float a = sb_[static_cast<std::size_t>(kShaperCrush)].depth * y(kShaperCrush);
            if (a > 1.0e-4f) {
                const double holdLen = 1.0 + static_cast<double>(a) * static_cast<double>(crushDown_ - 1.0f);
                if (crushPhase_ >= 1.0) {
                    crushPhase_ -= std::floor(crushPhase_);
                    crushHoldL_ = xl;
                    crushHoldR_ = xr;
                }
                crushPhase_ += 1.0 / holdLen;
                const float bits = 16.0f - a * (16.0f - crushBits_);
                const float q = std::pow(2.0f, bits - 1.0f);
                xl = std::round(crushHoldL_ * q) / q;
                xr = std::round(crushHoldR_ * q) / q;
            } else {
                crushPhase_ = 1.0;
            }
        }

        if (sb_[static_cast<std::size_t>(kShaperFilter)].on) {
            const float m =
                1.0f - sb_[static_cast<std::size_t>(kShaperFilter)].depth * (1.0f - y(kShaperFilter));
            const float fc = std::clamp(fltLoHz_ * std::pow(fltHiHz_ / fltLoHz_, m), 20.0f,
                                        static_cast<float>(sampleRate_ * 0.45));
            shpFilterL_.setCutoffFrequency(fc);
            shpFilterR_.setCutoffFrequency(fc);
            xl = shpFilterL_.processSample(xl);
            xr = shpFilterR_.processSample(xr);
        }

        if (sb_[static_cast<std::size_t>(kShaperVolume)].on) {
            const float gain =
                1.0f - sb_[static_cast<std::size_t>(kShaperVolume)].depth * (1.0f - y(kShaperVolume));
            xl *= gain;
            xr *= gain;
        }

        if (sb_[static_cast<std::size_t>(kShaperPan)].on) {
            // Balance law: centre is unity, hard left silences the right side.
            const float pos = sb_[static_cast<std::size_t>(kShaperPan)].depth *
                              (2.0f * y(kShaperPan) - 1.0f);
            constexpr float kHalfPi = 1.5707963267948966f;
            xl *= pos > 0.0f ? std::cos(pos * kHalfPi) : 1.0f;
            xr *= pos < 0.0f ? std::cos(-pos * kHalfPi) : 1.0f;
        }

        if (sb_[static_cast<std::size_t>(kShaperWidth)].on) {
            const float w = 1.0f + sb_[static_cast<std::size_t>(kShaperWidth)].depth *
                                      (2.0f * y(kShaperWidth) - 1.0f);
            const float mid = 0.5f * (xl + xr);
            const float side = 0.5f * (xl - xr) * w;
            xl = mid + side;
            xr = mid - side;
        }

        xl = dryL + (xl - dryL) * shaperMixAmt_;
        xr = dryR + (xr - dryR) * shaperMixAmt_;
    }

    struct LfoPair {
        dsp::Lfo left;
        dsp::Lfo right;

        void prepare(double sampleRate) {
            left.prepare(sampleRate);
            right.prepare(sampleRate);
        }
        void reset() {
            left.reset();
            right.reset();
        }
        void configure(float rate, dsp::Lfo::Wave wave, float phaseOffset) {
            left.setRate(rate);
            right.setRate(rate);
            left.setWave(wave);
            right.setWave(wave);
            left.setPhaseOffset(0.0);
            right.setPhaseOffset(phaseOffset);
        }
    };

    static dsp::Lfo::Wave currentWave(float value) noexcept {
        switch (static_cast<int>(value)) {
            case 1:
                return dsp::Lfo::Wave::triangle;
            case 2:
                return dsp::Lfo::Wave::sawUp;
            case 3:
                return dsp::Lfo::Wave::sawDown;
            case 4:
                return dsp::Lfo::Wave::square;
            case 5:
                return dsp::Lfo::Wave::sampleHold;
            default:
                return dsp::Lfo::Wave::sine;
        }
    }

    static dsp::Lfo::Wave shapeWave(int index) noexcept {
        switch (index) {
            case 1:
                return dsp::Lfo::Wave::triangle;
            case 2:
                return dsp::Lfo::Wave::square;
            default:
                return dsp::Lfo::Wave::sine;
        }
    }

    ParamRegistry params_;
    MeterRegistry meters_;
    MeterIndex meterL_ = kInvalidMeter;
    MeterIndex meterR_ = kInvalidMeter;
    Scope scope_;
    std::array<std::atomic<float>, kNumParams> targets_{};

    double sampleRate_ = kDefaultSampleRate;

    LfoPair lfoFmod_, lfoChorus_, lfoFlanger_, lfoPhaser_, lfoTrem_, lfoPan_,
        lfoRotary_;
    dsp::ModDelay chorus_, flanger_;
    std::array<dsp::AllPass1, 12> phaserL_, phaserR_;
    dsp::StateVariableFilter fmodL_, fmodR_;

    float phaserFbL_ = 0.0f;
    float phaserFbR_ = 0.0f;
    float ringPhase_ = 0.0f;

    // ---- Shaper state ----
    std::array<dsp::CurveHandoff, kNumShapers> curves_;
    mutable std::mutex curveMutex_;
    std::array<std::string, kNumShapers> curveTexts_{};
    std::array<ShaperBlock, kNumShapers> sb_{};
    std::array<float, kNumShapers> ySmooth_{};
    std::array<std::atomic<float>, kNumShapers> livePhase_{};
    std::array<std::atomic<float>, kNumShapers> liveValue_{};

    double beatPos_ = 0.0;
    double beatInc_ = 0.0;
    double freeBeat_ = 0.0;

    float smoothK_ = 1.0f;
    float envAtk_ = 0.0f;
    float envRel_ = 0.0f;
    float envGainLin_ = 1.0f;
    float envLevel_ = 0.0f;
    float shaperMixAmt_ = 1.0f;

    dsp::StateVariableFilter shpFilterL_;
    dsp::StateVariableFilter shpFilterR_;
    float fltLoHz_ = 200.0f;
    float fltHiHz_ = 8000.0f;
    float crushBits_ = 6.0f;
    float crushDown_ = 8.0f;
    float crushHoldL_ = 0.0f;
    float crushHoldR_ = 0.0f;
    double crushPhase_ = 1.0;
    float driveMaxDb_ = 18.0f;
    int driveType_ = 0;
    DriveDcBlocker driveDcL_;
    DriveDcBlocker driveDcR_;
    TransientDetector transient_;
    float trigThresholdLin_ = 0.06f;
    int trigModeIdx_ = 0;
    std::array<int, 128> midiTrig_{};
    int midiTrigCount_ = 0;
    int midiTrigNext_ = 0;
};

} // namespace opk::plugins
