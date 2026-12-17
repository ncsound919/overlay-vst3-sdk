#pragma once

// Overlay Lo-Fi on OPK. The JUCE processor (Overlay-Lo-Fi) is re-expressed
// against opk::Plugin: same module chain, same parameter ranges and defaults,
// same DSP blocks (LoFiDsp, the shine/minimp3 codec, the Opus-style PLC and the
// STFT spectral freeze). No JUCE code remains.
//
//   input -> width in -> [drift -> noise -> wobble -> distort -> sat ->
//   digital -> space -> magnetic/codec -> echo] -> master EQ -> noise post ->
//   compressor -> clip -> width -> output gain -> output
//
// The reorderable module chain of the original is fixed to its default order;
// the shared vst-unified layer (uniMix/uniOversample/uniAutogain) is dropped
// because OPK owns the standard layer.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

#include <opk/plugin.h>
#include <opk/rt/ScopedNoDenormals.h>
#include <opk/rt/realtime.h>
#include <opk/scope.h>
#include <synth_foundation/SmoothedValue.h>

#include "OverlayLoFiParams.h"
#include "codec/Mp3Codec.h"
#include "codec/OpusPlcModel.h"
#include "codec/SpectralFreeze.h"
#include "dsp/Biquad.h"
#include "dsp/Lfo.h"
#include "dsp/LoFiDsp.h"
#include "dsp/ModDelay.h"
#include "dsp/Reverb.h"
#include "opk_params.generated.h"
#include "preamp/Preamp.h"

namespace odsp = ::overlay::retrocolor::dsp;

namespace opk::plugins {

class OverlayLoFiPlugin final : public Plugin {
  public:
    OverlayLoFiPlugin() noexcept {
        static_assert(opk::generated::kOverlayLoFiParams.size() == kNumParams,
                      "params.json and the Param enum are out of sync");
        opk::generated::registerOverlayLoFiParams(params_);
        opk::generated::registerOverlayLoFiMeters(meters_);
        meterL_ = meters_.find("out.l");
        meterR_ = meters_.find("out.r");
        for (int i = 0; i < kNumParams; ++i)
            targets_[static_cast<std::size_t>(i)].store(params_.info(i).defaultValue,
                                                        std::memory_order_relaxed);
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

    // The preamp's 4x oversampler is always in the signal path (either as the
    // active stage or as the latency-compensated bypass), so the reported
    // latency is constant for the life of the instance.
    int latencySamples() const override { return preamp_[0].latencyInSamples(); }

    void prepare(const PrepareContext& context) override {
        sr = context.sampleRate > 0.0 ? context.sampleRate : kDefaultSampleRate;
        maxBlock_ = std::max(1, context.maxBlockSize);
        snapshotParams();

        wowL.prepare(sr);
        wowR.prepare(sr);
        flutterL.prepare(sr);
        flutterR.prepare(sr);
        flutterL.setWave(fx::Lfo::Wave::sine);
        flutterR.setWave(fx::Lfo::Wave::sine);

        wobbleDelay.prepare(sr, 20.0f);
        wobbleDelay.setStartupFadeMs(10.0f);
        vinylWowDelay.prepare(sr, 12.0);
        vinylWowDelay.setStartupFadeMs(10.0f);
        predelay.prepare(sr, 210.0);

        reverb.setParameters(reverbParams());
        reverb.setSampleRate(sr);
        reverb.reset();

        rng.seed(0x51f15eedu);
        for (auto* w : {&tapeGrain, &vinylWow, &wearL, &wearR, &fluxNoise,
                        &fluxWobble, &fluxDistort, &fluxMagnetic})
            w->reset(rng);
        for (auto* c : {&crackleL, &crackleR, &popL, &popR}) c->reset(sr, 8000.0);
        pinkL.reset();
        pinkR.reset();
        dropL.prepare(sr);
        dropR.prepare(sr);
        dropL.reset();
        dropR.reset();

        surfHpL.setLowpass(400.0, sr);
        surfHpR.setLowpass(400.0, sr);
        surfLpL.setLowpass(5000.0, sr);
        surfLpR.setLowpass(5000.0, sr);
        rumbleLp.setLowpass(25.0, sr);
        tapeHpL.setLowpass(900.0, sr);
        tapeHpR.setLowpass(900.0, sr);
        noiseToneL.setLowpass(700.0, sr);
        noiseToneR.setLowpass(700.0, sr);
        distDcL.setLowpass(8.0, sr);
        distDcR.setLowpass(8.0, sr);
        satDcL.setLowpass(8.0, sr);
        satDcR.setLowpass(8.0, sr);
        for (auto* o : {&surfHpL, &surfHpR, &surfLpL, &surfLpR, &rumbleLp, &tapeHpL,
                        &tapeHpR, &noiseToneL, &noiseToneR, &distDcL, &distDcR,
                        &satDcL, &satDcR})
            o->reset();

        humPhase = 0.0;
        magFlutterPhase = 0.0;
        holdPhase = 1.0;
        holdInc = 1.0;
        holdL = holdR = 0.0f;
        noiseEnvSq = 0.0f;
        spaceDuckEnv = 0.0f;
        compEnv = 0.0f;
        sputterEnv = 0.0f;
        noiseReadPos = 0.0;

        {
            const int echoMax = static_cast<int>(std::ceil(2.1 * sr)) + 4;
            echoBufL.assign(static_cast<std::size_t>(echoMax), 0.0f);
            echoBufR.assign(static_cast<std::size_t>(echoMax), 0.0f);
            echoWrite = 0;
            echoLpL = echoLpR = 0.0f;
            echoDuckEnv = 0.0f;
            echoModPhase = 0.0;
            echoHpL.setLowpass(80.0, sr);
            echoHpR.setLowpass(80.0, sr);
            echoCutLpL.setLowpass(12000.0, sr);
            echoCutLpR.setLowpass(12000.0, sr);
            echoSmoothLpL.setLowpass(8000.0, sr);
            echoSmoothLpR.setLowpass(8000.0, sr);
            echoHpL.reset();
            echoHpR.reset();
            echoCutLpL.reset();
            echoCutLpR.reset();
            echoSmoothLpL.reset();
            echoSmoothLpR.reset();
        }

        codecHoldL = codecHoldR = 0.0f;
        codecPhase = 1.0;
        codecLpL.setLowpass(12000.0, sr);
        codecLpR.setLowpass(12000.0, sr);
        codecBlurL.setLowpass(12000.0, sr);
        codecBlurR.setLowpass(12000.0, sr);
        codecHpL.setLowpass(120.0, sr);
        codecHpR.setLowpass(120.0, sr);
        codecLpL.reset();
        codecLpR.reset();
        codecBlurL.reset();
        codecBlurR.reset();
        codecHpL.reset();
        codecHpR.reset();
        codecDropoutLeft = 0;
        codecDropoutL = codecDropoutR = 0.0f;
        codecGateEnv = 0.0f;
        codecAgc = 1.0f;
        codecSmearL = codecSmearR = 0.0f;
        codecHistL.fill(0.0f);
        codecHistR.fill(0.0f);
        codecHistW = 0;
        codecPreEmpL = codecPreEmpR = 0.0f;

        mp3Codec.prepare(sr, maxBlock_);
        plcL.prepare(sr);
        plcR.prepare(sr);
        spectralFreezeL.prepare(sr, maxBlock_);
        spectralFreezeR.prepare(sr, maxBlock_);
        spectralFreezeWasActive = false;

        noiseEnvAttackC = static_cast<float>(std::exp(-1.0 / (0.08 * sr)));
        noiseEnvReleaseC = static_cast<float>(std::exp(-1.0 / (0.20 * sr)));

        keyDrift.reset(rng);
        keyDrift.prepare(sr);

        // Mic preamp stage (stereo: one instance per channel). The bypass ring
        // is sized to the stage latency so the dry path stays PDC-aligned even
        // when the preamp is switched off.
        for (auto& pre : preamp_) {
            pre.prepare(sr, maxBlock_);
            pre.reset();
        }
        for (auto& scratch : preampScratch_)
            scratch.assign(static_cast<std::size_t>(maxBlock_), 0.0f);
        const int preLatency = std::max(1, preamp_[0].latencyInSamples());
        for (auto& ring : preampBypass_)
            ring.assign(static_cast<std::size_t>(preLatency), 0.0f);
        preampBypassPos_.fill(0);

        inGainSm.setSampleRate(sr);
        inGainSm.setSmoothTimeMs(20.0f);
        inGainSm.setImmediate(gainFromDb(p(kInputGain)));
        outGainSm.setSampleRate(sr);
        outGainSm.setSmoothTimeMs(20.0f);
        outGainSm.setImmediate(gainFromDb(p(kOutput)));

        for (auto* b : {&digitSmoothL, &digitSmoothR, &digitLoL, &digitLoR, &digitHiL,
                        &digitHiR, &toneLowL, &toneLowR, &toneHighL, &toneHighR,
                        &toneMidL, &toneMidR, &focusLoL, &focusLoR, &focusHiL,
                        &focusHiR, &wobFocusLoL, &wobFocusLoR, &wobFocusHiL,
                        &wobFocusHiR, &spaceFocusLoL, &spaceFocusLoR, &spaceFocusHiL,
                        &spaceFocusHiR, &noiseCutLoL, &noiseCutLoR, &noiseCutHiL,
                        &noiseCutHiR, &magToneLpL, &magToneLpR, &hpL[0], &hpL[1],
                        &hpR[0], &hpR[1], &lpL[0], &lpL[1], &lpR[0], &lpR[1]})
            b->reset();

        filterCache = FilterCache{};
        prepared_ = true;
    }

    void reset() override {
        if (prepared_) prepare(PrepareContext{sr, maxBlock_});
    }

    // -------------------------------------------------------------- process --
    OPK_NONBLOCKING void process(const ProcessContext& context, const AudioBlock& audio,
                                 std::span<const Event> events) noexcept override {
        const rt::ScopedNoDenormals noDenormals;
        if (!audio.valid() || !prepared_) return;

        for (const Event& event : events) {
            if (event.type == EventType::ParamValue && event.param >= 0 &&
                event.param < kNumParams)
                targets_[static_cast<std::size_t>(event.param)].store(
                    params_.denormalise(event.param, event.value),
                    std::memory_order_relaxed);
        }
        snapshotParams();

        const int n = audio.numFrames;
        if (n == 0) return;

        const auto magnitudeAmt = std::clamp(p(kMagnitude), 0.0f, 2.0f);
        const auto fluxAmt = p(kFlux);
        const auto toneAmt = p(kTone);
        const auto widthAmt = p(kWidth);
        inGainSm.setTarget(gainFromDb(p(kInputGain)));
        outGainSm.setTarget(gainFromDb(p(kOutput)));

        const bool noiseEnabled = b(kNoiseOn);
        const int noiseTypeIdx = static_cast<int>(p(kNoiseType));
        const auto noiseLevelAmt = p(kNoiseLevel) * magnitudeAmt;
        const auto noiseToneAmt = p(kNoiseTone);
        const auto noiseFollowAmt = p(kNoiseFollow);
        const auto noiseDuckAmt = p(kNoiseDuck);

        const float noisePostMix =
            std::clamp(std::max(b(kNoisePrePost) ? 1.0f : 0.0f, p(kNoisePrePost)), 0.0f, 1.0f);
        const auto noiseCutLoHz = p(kNoiseCutLo);
        const auto noiseCutHiHz = std::max(p(kNoiseCutHi), p(kNoiseCutLo) * 1.2f);
        const bool noiseCutActive = noiseCutLoHz > 20.5f || noiseCutHiHz < 19900.0f;

        const bool wobbleEnabled = b(kWobbleOn);
        const auto wobbleBalanceAmt = p(kWobbleBalance);
        const auto wobbleRateAmt = p(kWobbleRate);
        const auto wobbleDepthAmt = p(kWobbleDepth) * magnitudeAmt;
        const auto wobbleStereoAmt = p(kWobbleStereo);
        const auto wobbleMixAmt = p(kWobbleMix);
        const auto wobbleFlutterRateAmt = p(kWobbleFlutterRate);
        const auto wobbleShapeAmt = p(kWobbleShape);
        const auto wobbleWarpAmt = p(kWobbleWarp);
        const auto wobbleFocusLoHz = p(kWobbleFocusLo);
        const auto wobbleFocusHiHz = std::max(p(kWobbleFocusHi), p(kWobbleFocusLo) * 1.2f);
        const bool wobbleFocusActive = wobbleFocusLoHz > 20.5f || wobbleFocusHiHz < 19900.0f;

        const bool distortEnabled = b(kDistortOn);
        const int distortModeIdx = static_cast<int>(p(kDistortMode));
        const auto distortDriveDb = p(kDistortDrive);
        const auto distortLoHz = p(kDistortLo);
        const auto distortHiHz = std::max(p(kDistortHi), p(kDistortLo) * 1.2f);
        const auto distortMixAmt = std::clamp(p(kDistortMix) * magnitudeAmt, 0.0f, 1.0f);
        const auto distortOverloadAmt = p(kDistortOverload);
        const bool distortCutOn = b(kDistortCut);

        const bool digitalEnabled = b(kDigitalOn);
        const auto digitalRateAmt = p(kDigitalRate);
        const auto digitalBitsAmt = p(kDigitalBits);
        const auto digitalBalanceAmt = p(kDigitalBalance);
        const auto digitalSmoothAmt = p(kDigitalSmooth);
        const auto digitalMixAmt = std::clamp(p(kDigitalMix) * magnitudeAmt, 0.0f, 1.0f);
        const auto digitalLoHz = p(kDigitalLo);
        const auto digitalHiHz = std::max(p(kDigitalHi), p(kDigitalLo) * 1.2f);
        const bool digitalCutOn = b(kDigitalCut);
        const auto digitalDriveAmt = p(kDigitalDrive);
        const auto digitalSputterAmt = p(kDigitalSputter);

        const bool spaceEnabled = b(kSpaceOn);
        const auto spacePredelayMs = p(kSpacePredelay);
        const auto spaceMixAmt = std::clamp(p(kSpaceMix) * magnitudeAmt, 0.0f, 1.0f);
        const auto spaceDuckAmt = p(kSpaceDuck);
        const auto spaceFocusLoHz = p(kSpaceFocusLo);
        const auto spaceFocusHiHz = std::max(p(kSpaceFocusHi), p(kSpaceFocusLo) * 1.2f);
        const bool spaceFocusActive = spaceFocusLoHz > 20.5f || spaceFocusHiHz < 19900.0f;
        const auto spacePanAmt = p(kSpacePan);

        const bool magneticEnabled = b(kMagneticOn);
        const auto magneticWearAmt = p(kMagneticWear);
        const auto magneticFlutterAmt = p(kMagneticFlutter);
        const auto magneticMixAmt = std::clamp(p(kMagneticMix) * magnitudeAmt, 0.0f, 1.0f);
        const auto magneticDropAmt = p(kMagneticDropouts);
        const bool magneticStereoOn = b(kMagneticStereo);
        const auto magneticRateHz = p(kMagneticRate);
        const auto magneticToneAmt = p(kMagneticTone);
        const int magneticModeIdx = static_cast<int>(p(kMagneticMode));
        const auto codecQualityAmt = p(kCodecQuality);
        const auto codecNoiseAmt = p(kCodecNoise);
        const auto codecWidthAmt = p(kCodecWidth);
        const auto codecLossyFormantAmt = p(kCodecLossyFormant);
        const auto codecDropoutsAmt = p(kCodecDropouts);
        const int codecDropoutModeIdx = static_cast<int>(p(kCodecDropoutMode));
        const auto codecStretchAmt = p(kCodecStretch);
        const auto codecBlurAmt = p(kCodecBlur);
        const auto codecMixAmt = p(kCodecMix);
        const auto codecSpeedAmt = p(kCodecSpeed);
        const auto codecGateAmt = p(kCodecGate);
        const auto codecJitterAmt = p(kCodecJitter);
        const bool codecAutoGainOn = b(kCodecAutoGain);
        const int codecStereoModeIdx = static_cast<int>(p(kCodecStereoMode));
        const bool codecInverseOn = b(kCodecInverse);
        const auto codecCutAmt = p(kCodecCut);
        const int codecWeightingIdx = static_cast<int>(p(kCodecWeighting));
        const auto codecSmearAmt = p(kCodecSmear);
        const auto codecFocusLoHz = p(kCodecFocusLo);
        const int codecAlgorithmIdx = static_cast<int>(p(kCodecAlgorithm));
        const auto codecBitrateKbps = p(kCodecBitrate);

        const bool echoEnabled = b(kEchoOn);
        auto echoTimeMs = p(kEchoTime);
        const bool echoSyncOn = b(kEchoSync);
        const int echoDivIdx = static_cast<int>(p(kEchoDiv));
        const auto echoFeedbackAmt = std::clamp(p(kEchoFeedback), 0.0f, 1.2f);
        const auto echoToneAmt = p(kEchoTone);
        const auto echoWidthAmt = p(kEchoWidth);
        const auto echoMixAmt = std::clamp(p(kEchoMix) * magnitudeAmt, 0.0f, 1.0f);
        const auto echoDuckAmt = p(kEchoDuck);
        const auto echoModAmt = p(kEchoMod);
        const auto echoPingPongAmt = p(kEchoPingPong);
        const auto echoCutLoHz = p(kEchoCutLo);
        const auto echoCutHiHz = std::max(p(kEchoCutHi), p(kEchoCutLo) * 1.5f);
        const auto echoSmoothAmt = p(kEchoSmooth);
        echoHpL.setLowpass(std::clamp(static_cast<double>(echoCutLoHz), 20.0, 2000.0), sr);
        echoHpR.setLowpass(std::clamp(static_cast<double>(echoCutLoHz), 20.0, 2000.0), sr);
        echoCutLpL.setLowpass(std::clamp(static_cast<double>(echoCutHiHz), 1000.0, 20000.0), sr);
        echoCutLpR.setLowpass(std::clamp(static_cast<double>(echoCutHiHz), 1000.0, 20000.0), sr);
        const float echoSmoothHz =
            std::clamp(16000.0f * std::pow(0.06f, echoSmoothAmt), 600.0f, 16000.0f);
        echoSmoothLpL.setLowpass(echoSmoothHz, sr);
        echoSmoothLpR.setLowpass(echoSmoothHz, sr);
        if (echoSyncOn) {
            const double bpm = std::clamp(context.transport.bpm, 20.0, 300.0);
            static constexpr float divBeats[] = {0.25f, 0.5f,  0.75f, 1.0f / 3.0f, 1.0f,
                                                 1.5f,  2.0f / 3.0f, 1.5f, 2.0f, 3.0f, 4.0f};
            const float beats = divBeats[std::clamp(echoDivIdx, 0, 10)];
            echoTimeMs = std::clamp(static_cast<float>(60000.0 / bpm * beats), 10.0f, 1200.0f);
        }

        const bool eqEnabled = b(kEqOn);
        const int toneModeIdx = static_cast<int>(p(kToneMode));
        const bool midMode = toneModeIdx == 1;
        const bool lofiMode = toneModeIdx == 2;
        const auto lowCutHz = p(kLowCut);
        const auto highCutHz = p(kHighCut);
        const int cutStages = static_cast<int>(p(kCutSlope)) == 1 ? 2 : 1;
        const bool lowCutOn = eqEnabled && lowCutHz > 20.5f;
        const bool highCutOn = eqEnabled && highCutHz < 19900.0f;
        const auto widthInAmt = p(kWidthIn);
        const auto compressAmt = p(kCompress);
        const auto clipAmt = p(kClip);

        const bool driftEnabled = b(kDriftOn);
        const auto driftAmt = p(kDriftAmount);
        const auto driftRateHz = p(kDriftRate);
        const auto driftStereoAmt = p(kDriftStereo);
        const auto driftMixAmt = p(kDriftMix);

        const bool satEnabled = b(kSatOn);
        const int satModelIdx = static_cast<int>(p(kSatModel));
        const auto satSecondAmt = p(kSatSecond);
        const auto satThirdAmt = p(kSatThird);
        const auto satGainAmt = p(kSatGain);
        const auto satMixAmt = std::clamp(p(kSatMix) * magnitudeAmt, 0.0f, 1.0f);

        // Preamp stage, mapped exactly as VocalPrepPlugin does.
        const bool preOn = b(kPreOn);
        if (preOn && !preWasOn_) {
            // Clear stale state from the last time the stage was off.
            for (auto& pre : preamp_) pre.reset();
        }
        preWasOn_ = preOn;
        const int preModelIdx = std::clamp(static_cast<int>(std::lround(p(kPreModel))), 0, 9);
        const int preToneLoF =
            std::clamp(static_cast<int>(std::lround(p(kPreToneLoF))), 0, 2);
        const int preToneHiF =
            std::clamp(static_cast<int>(std::lround(p(kPreToneHiF))), 0, 2);
        const int preEqMidF =
            std::clamp(static_cast<int>(std::lround(p(kPreEqMidF))), 0, 5);
        for (auto& pre : preamp_) {
            pre.setModel(static_cast<vocalprep::PreModel>(preModelIdx));
            pre.setHarmonics(p(kPreH2), p(kPreH3));
            pre.setTransformer(p(kPreTrafo));
            pre.setHysteresis(p(kPreHyst));
            pre.setOutputDb(p(kPreOut));
            pre.setAutoGain(b(kPreAuto));
            pre.setPad(b(kPrePad));
            pre.setPhase(b(kPrePhase));
            pre.setPreGainDb(p(kPreGain));
            // VocalPrep passes the 0..100 percent straight into setChar(),
            // which clamps to 0..1: preserved for fidelity.
            pre.setChar(p(kPreChar));
            pre.setLowShelf(p(kPreLowFreq), p(kPreLowGain));
            pre.setTone610(k610LowHz[preToneLoF], p(kPreToneLoG), k610HighHz[preToneHiF],
                           p(kPreToneHiG));
            pre.setEq1073(k1073MidHz[preEqMidF], p(kPreEqLoG), p(kPreEqMidG), p(kPreEqHiG));
        }

        wowL.setRate(wobbleRateAmt);
        wowR.setRate(wobbleRateAmt);
        flutterL.setRate(wobbleFlutterRateAmt);
        flutterR.setRate(wobbleFlutterRateAmt);
        wowR.setPhaseOffset(0.5 * wobbleStereoAmt);
        flutterR.setPhaseOffset(0.5 * wobbleStereoAmt);

        wobbleDelay.setTimeMs(4.0f, 0.5f + 2.5f * wobbleDepthAmt);
        wobbleDelay.setFeedback(0.0f);
        wobbleDelay.setMix(1.0f);

        // ---- Filter designs (cached; only rebuilt when a control moves) ----
        if (distortLoHz != filterCache.focusLo || distortHiHz != filterCache.focusHi) {
            filterCache.focusLo = distortLoHz;
            filterCache.focusHi = distortHiHz;
            const auto hi = fx::BiquadCoeffs::from(fx::FilterType::lowPass, sr, distortHiHz,
                                                  0.707, 0.0);
            const auto lo = fx::BiquadCoeffs::from(fx::FilterType::lowPass, sr, distortLoHz,
                                                  0.707, 0.0);
            focusHiL.setCoeffs(hi);
            focusHiR.setCoeffs(hi);
            focusLoL.setCoeffs(lo);
            focusLoR.setCoeffs(lo);
        }

        if (wobbleFocusLoHz != filterCache.wobLo || wobbleFocusHiHz != filterCache.wobHi) {
            filterCache.wobLo = wobbleFocusLoHz;
            filterCache.wobHi = wobbleFocusHiHz;
            const auto hi = fx::BiquadCoeffs::from(fx::FilterType::lowPass, sr,
                                                  wobbleFocusHiHz, 0.707, 0.0);
            const auto lo = fx::BiquadCoeffs::from(fx::FilterType::lowPass, sr,
                                                  wobbleFocusLoHz, 0.707, 0.0);
            wobFocusHiL.setCoeffs(hi);
            wobFocusHiR.setCoeffs(hi);
            wobFocusLoL.setCoeffs(lo);
            wobFocusLoR.setCoeffs(lo);
        }

        if (noiseCutLoHz != filterCache.noiseLo || noiseCutHiHz != filterCache.noiseHi) {
            filterCache.noiseLo = noiseCutLoHz;
            filterCache.noiseHi = noiseCutHiHz;
            const auto hi = fx::BiquadCoeffs::from(fx::FilterType::lowPass, sr, noiseCutHiHz,
                                                  0.707, 0.0);
            const auto lo = fx::BiquadCoeffs::from(fx::FilterType::highPass, sr, noiseCutLoHz,
                                                  0.707, 0.0);
            noiseCutHiL.setCoeffs(hi);
            noiseCutHiR.setCoeffs(hi);
            noiseCutLoL.setCoeffs(lo);
            noiseCutLoR.setCoeffs(lo);
        }

        if (spaceFocusLoHz != filterCache.spaceLo || spaceFocusHiHz != filterCache.spaceHi) {
            filterCache.spaceLo = spaceFocusLoHz;
            filterCache.spaceHi = spaceFocusHiHz;
            const auto hi = fx::BiquadCoeffs::from(fx::FilterType::lowPass, sr, spaceFocusHiHz,
                                                  0.707, 0.0);
            const auto lo = fx::BiquadCoeffs::from(fx::FilterType::lowPass, sr, spaceFocusLoHz,
                                                  0.707, 0.0);
            spaceFocusHiL.setCoeffs(hi);
            spaceFocusHiR.setCoeffs(hi);
            spaceFocusLoL.setCoeffs(lo);
            spaceFocusLoR.setCoeffs(lo);
        }

        if (magneticToneAmt != filterCache.magTone) {
            filterCache.magTone = magneticToneAmt;
            const auto hz = 20000.0f * std::pow(0.08f, magneticToneAmt);
            const auto c = fx::BiquadCoeffs::from(fx::FilterType::lowPass, sr,
                                                 std::clamp(hz, 200.0f, 20000.0f), 0.707, 0.0);
            magToneLpL.setCoeffs(c);
            magToneLpR.setCoeffs(c);
        }

        if (digitalLoHz != filterCache.digitLo || digitalHiHz != filterCache.digitHi) {
            filterCache.digitLo = digitalLoHz;
            filterCache.digitHi = digitalHiHz;
            const auto hi = fx::BiquadCoeffs::from(fx::FilterType::lowPass, sr, digitalHiHz,
                                                  0.707, 0.0);
            const auto lo = fx::BiquadCoeffs::from(fx::FilterType::highPass, sr, digitalLoHz,
                                                  0.707, 0.0);
            digitHiL.setCoeffs(hi);
            digitHiR.setCoeffs(hi);
            digitLoL.setCoeffs(lo);
            digitLoR.setCoeffs(lo);
        }

        const auto smoothHz = 18000.0f * std::pow(0.12f, digitalSmoothAmt);
        if (smoothHz != filterCache.digitSmooth) {
            filterCache.digitSmooth = smoothHz;
            const auto c = fx::BiquadCoeffs::from(fx::FilterType::lowPass, sr, smoothHz,
                                                 0.707, 0.0);
            digitSmoothL.setCoeffs(c);
            digitSmoothR.setCoeffs(c);
        }

        const auto tiltDb = (midMode || lofiMode) ? 0.0f : toneAmt * 6.0f;
        const auto toneCacheKey = tiltDb + static_cast<float>(toneModeIdx) * 100.0f;
        if (toneCacheKey != filterCache.tilt) {
            filterCache.tilt = toneCacheKey;
            if (lofiMode) {
                const auto lo = fx::BiquadCoeffs::from(fx::FilterType::highPass, sr, 180.0f,
                                                      0.707, 0.0);
                const auto hi = fx::BiquadCoeffs::from(fx::FilterType::lowPass, sr, 5500.0f,
                                                      0.707, 0.0);
                toneLowL.setCoeffs(lo);
                toneLowR.setCoeffs(lo);
                toneHighL.setCoeffs(hi);
                toneHighR.setCoeffs(hi);
            } else {
                const auto lo = fx::BiquadCoeffs::from(fx::FilterType::lowShelf, sr, 250.0f,
                                                      0.707, -tiltDb);
                const auto hi = fx::BiquadCoeffs::from(fx::FilterType::highShelf, sr, 4000.0f,
                                                      0.707, tiltDb);
                toneLowL.setCoeffs(lo);
                toneLowR.setCoeffs(lo);
                toneHighL.setCoeffs(hi);
                toneHighR.setCoeffs(hi);
            }
        }

        const auto midDb = midMode ? -toneAmt * 6.0f
                                   : (lofiMode ? std::max(0.0f, toneAmt) * 4.0f : 0.0f);
        if (midDb != filterCache.mid) {
            filterCache.mid = midDb;
            const auto c = fx::BiquadCoeffs::from(fx::FilterType::peak, sr, 1200.0f, 0.7,
                                                 midDb);
            toneMidL.setCoeffs(c);
            toneMidR.setCoeffs(c);
        }

        if (lowCutHz != filterCache.lowCut || highCutHz != filterCache.highCut) {
            filterCache.lowCut = lowCutHz;
            filterCache.highCut = highCutHz;
            for (int s = 0; s < 2; ++s) {
                const auto hp = fx::BiquadCoeffs::from(fx::FilterType::highPass, sr, lowCutHz,
                                                      0.707, 0.0);
                const auto lp = fx::BiquadCoeffs::from(fx::FilterType::lowPass, sr, highCutHz,
                                                      0.707, 0.0);
                hpL[static_cast<std::size_t>(s)].setCoeffs(hp);
                hpR[static_cast<std::size_t>(s)].setCoeffs(hp);
                lpL[static_cast<std::size_t>(s)].setCoeffs(lp);
                lpR[static_cast<std::size_t>(s)].setCoeffs(lp);
            }
        }

        reverb.setParameters(reverbParams());
        const auto predelaySamples = static_cast<float>(spacePredelayMs * 0.001 * sr);

        const auto rateAmt = digitalRateAmt * (1.0f - digitalBalanceAmt);
        const auto bitAmt = digitalBitsAmt * digitalBalanceAmt;
        const auto holdLen = 1.0 + static_cast<double>(rateAmt) * (sr / 1200.0);
        const auto levels = std::pow(2.0f, std::max(1.0f, 16.0f - bitAmt * 14.0f));
        const auto fixedDrive = gainFromDb(distortDriveDb);

        float* l = audio.channels[0];
        float* r = audio.numChannels > 1 ? audio.channels[1] : l;

        float blockPeak = 0.0f;
        float blockPeakL = 0.0f;
        float blockPeakR = 0.0f;
        float blockInPeak = 0.0f;

        // Input gain feeds the preamp stage first. The bypass ring runs every
        // block so switching pre_on never changes host PDC or replays stale
        // audio; when the preamp is on its output replaces the dry tap.
        float* preStageL = preampScratch_[0].data();
        float* preStageR = preampScratch_[1].data();
        const int preLatency = preamp_[0].latencyInSamples();
        const int ringLen = static_cast<int>(preampBypass_[0].size());
        int posL = preampBypassPos_[0];
        int posR = preampBypassPos_[1];
        for (int i = 0; i < n; ++i) {
            const auto gIn = inGainSm.next();
            const float inL = l[i] * gIn;
            const float inR = r[i] * gIn;
            float dryL = inL;
            float dryR = inR;
            if (preLatency > 0) {
                dryL = preampBypass_[0][static_cast<std::size_t>(posL)];
                dryR = preampBypass_[1][static_cast<std::size_t>(posR)];
                preampBypass_[0][static_cast<std::size_t>(posL)] = inL;
                preampBypass_[1][static_cast<std::size_t>(posR)] = inR;
                posL = posL + 1 == ringLen ? 0 : posL + 1;
                posR = posR + 1 == ringLen ? 0 : posR + 1;
            }
            preStageL[i] = preOn ? inL : dryL;
            preStageR[i] = preOn ? inR : dryR;
        }
        preampBypassPos_[0] = posL;
        preampBypassPos_[1] = posR;
        if (preOn) {
            preamp_[0].process(preStageL, n);
            preamp_[1].copyDynamicsFrom(preamp_[0]);
            preamp_[1].process(preStageR, n);
        }

        for (int i = 0; i < n; ++i) {
            float xl = preStageL[i];
            float xr = preStageR[i];
            if (std::abs(widthInAmt - 1.0f) > 1.0e-4f) {
                const auto m = (xl + xr) * 0.5f;
                const auto s = (xl - xr) * 0.5f * widthInAmt;
                xl = m + s;
                xr = m - s;
            }

            const auto inPeak = std::max(std::abs(xl), std::abs(xr));
            blockInPeak = std::max(blockInPeak, inPeak);

            const auto inSq = 0.5f * (xl * xl + xr * xr);
            noiseEnvSq = inSq + (noiseEnvSq - inSq) * (inSq > noiseEnvSq ? noiseEnvAttackC
                                                                        : noiseEnvReleaseC);

            float nl = 0.0f;
            float nr = 0.0f;

            // ------------------------------------------------ Keyboard Drift --
            if (driftEnabled) {
                float gL = 1.0f, gR = 1.0f, creakL = 0.0f, creakR = 0.0f;
                keyDrift.next(rng, driftAmt, driftRateHz, driftStereoAmt, sr, gL, gR, creakL,
                              creakR);
                const float wetL = xl * gL + creakL;
                const float wetR = xr * gR + creakR;
                xl = xl * (1.0f - driftMixAmt) + wetL * driftMixAmt;
                xr = xr * (1.0f - driftMixAmt) + wetR * driftMixAmt;
            }

            // ---------------------------------------------------------- Noise --
            if (noiseEnabled) {
                switch (noiseTypeIdx) {
                    case 1: // hiss: pink, independent per side
                        nl = pinkL.process(rng.bipolar()) * 0.6f;
                        nr = pinkR.process(rng.bipolar()) * 0.6f;
                        break;

                    case 2: // hum 60 Hz
                    case 5: // hum 50 Hz
                    {
                        const auto ph = static_cast<float>(humPhase) * odsp::kTwoPi;
                        const auto h = std::sin(ph) + 0.5f * std::sin(2.0f * ph) +
                                       0.3f * std::sin(3.0f * ph) +
                                       0.12f * std::sin(5.0f * ph);
                        nl = nr = h * 0.2f;
                        humPhase += (noiseTypeIdx == 5 ? 50.0 : 60.0) / sr;
                        humPhase -= std::floor(humPhase);
                        break;
                    }

                    case 3: // crackle only
                        nl = crackleL.next(rng, 22.0, sr, 0.35, 7000.0) * 0.9f;
                        nr = crackleR.next(rng, 22.0, sr, 0.35, 7000.0) * 0.9f;
                        break;

                    case 4: // user sample: not ported (no sample upload yet)
                        break;

                    case 6: // tape: bright hiss with slow grain modulation
                    {
                        const auto grain = 1.0f + 0.2f * tapeGrain.next(rng, 1.3, sr);
                        nl = tapeHpL.hp(pinkL.process(rng.bipolar())) * 1.05f * grain;
                        nr = tapeHpR.hp(pinkR.process(rng.bipolar())) * 1.05f * grain;
                        break;
                    }

                    case 7: // radio: band-limited static with subtle hum
                    {
                        const auto sL = surfLpL.lp(surfHpL.hp(rng.bipolar()));
                        const auto sR = surfLpR.lp(surfHpR.hp(rng.bipolar()));
                        const auto hum = std::sin(static_cast<float>(humPhase) * odsp::kTwoPi) * 0.03f;
                        nl = sL * 0.35f + hum;
                        nr = sR * 0.35f + hum;
                        humPhase += 60.0 / sr;
                        humPhase -= std::floor(humPhase);
                        break;
                    }

                    case 8: // VHS: hiss + slow fluttered tone noise
                    {
                        const auto grain = 1.0f + 0.15f * tapeGrain.next(rng, 0.8, sr);
                        nl = pinkL.process(rng.bipolar()) * 0.35f * grain +
                             crackleL.next(rng, 2.0, sr, 1.2, 3500.0) * 0.15f;
                        nr = pinkR.process(rng.bipolar()) * 0.35f * grain +
                             crackleR.next(rng, 2.0, sr, 1.2, 3500.0) * 0.15f;
                        break;
                    }

                    case 9: // dust: sparse ticks/pops
                        nl = crackleL.next(rng, 4.0, sr, 0.7, 6000.0) * 0.8f +
                             popL.next(rng, 0.8, sr, 3.0, 2000.0) * 0.5f;
                        nr = crackleR.next(rng, 4.0, sr, 0.7, 6000.0) * 0.8f +
                             popR.next(rng, 0.8, sr, 3.0, 2000.0) * 0.5f;
                        break;

                    case 10: // static: bright white-ish noise
                        nl = rng.bipolar() * 0.22f;
                        nr = rng.bipolar() * 0.22f;
                        break;

                    case 11: // 8-bit noise: stepped random
                    {
                        auto step = [](float v) { return std::round(v * 12.0f) / 12.0f; };
                        nl = step(rng.bipolar()) * 0.25f;
                        nr = step(rng.bipolar()) * 0.25f;
                        break;
                    }

                    case 0:
                    default: // vinyl
                    {
                        const auto rumble = rumbleLp.lp(rng.bipolar()) * 1.2f;
                        nl = surfLpL.lp(surfHpL.hp(rng.bipolar())) * 0.12f +
                             crackleL.next(rng, 9.0, sr, 0.3, 8000.0) * 0.6f +
                             popL.next(rng, 0.35, sr, 2.5, 1800.0) + rumble;
                        nr = surfLpR.lp(surfHpR.hp(rng.bipolar())) * 0.12f +
                             crackleR.next(rng, 9.0, sr, 0.3, 8000.0) * 0.6f +
                             popR.next(rng, 0.35, sr, 2.5, 1800.0) + rumble;
                        nl *= 2.5f;
                        nr *= 2.5f;
                        break;
                    }
                }

                if (noiseTypeIdx == 0 || noiseTypeIdx == 4) {
                    const auto wow = vinylWow.next(rng, 0.55, sr);
                    vinylWowDelay.process(nl, nr,
                                          (3.5f + 3.0f * wow) * 0.001f * static_cast<float>(sr));
                }

                const auto lpl = noiseToneL.lp(nl);
                const auto lpr = noiseToneR.lp(nr);
                nl = lpl * (1.0f - noiseToneAmt) + (nl - lpl) * (1.0f + noiseToneAmt);
                nr = lpr * (1.0f - noiseToneAmt) + (nr - lpr) * (1.0f + noiseToneAmt);

                {
                    const auto cnl = noiseCutHiL.process(noiseCutLoL.process(nl));
                    const auto cnr = noiseCutHiR.process(noiseCutLoR.process(nr));
                    if (noiseCutActive) {
                        nl = cnl;
                        nr = cnr;
                    }
                }

                auto gain = noiseLevelAmt;
                if (fluxAmt > 0.0f)
                    gain *= std::max(0.0f, 1.0f + fluxAmt * 0.6f * fluxNoise.next(rng, 0.7, sr));
                const auto env = std::clamp(std::sqrt(noiseEnvSq) * 1.41421356f, 0.0f, 1.0f);
                gain *= (1.0f - noiseFollowAmt) + noiseFollowAmt * env;
                gain *= 1.0f - noiseDuckAmt * env;
                nl *= gain;
                nr *= gain;
            }
            if (noiseEnabled && noisePostMix < 1.0f) {
                xl += nl * (1.0f - noisePostMix);
                xr += nr * (1.0f - noisePostMix);
            }

            // --------------------------------------------------------- Wobble --
            if (wobbleEnabled) {
                const auto dryL = xl;
                const auto dryR = xr;
                auto shapeMod = [wobbleShapeAmt](float s) noexcept {
                    const auto k = 1.0f + wobbleShapeAmt * 6.0f;
                    return std::tanh(s * k) / std::tanh(k);
                };
                const auto drift = fluxAmt > 0.0f
                                       ? fluxAmt * 0.5f * fluxWobble.next(rng, 0.3, sr)
                                       : 0.0f;
                auto modL = shapeMod(wowL.process()) * (1.0f - wobbleBalanceAmt) +
                            shapeMod(flutterL.process()) * wobbleBalanceAmt + drift;
                auto modR = shapeMod(wowR.process()) * (1.0f - wobbleBalanceAmt) +
                            shapeMod(flutterR.process()) * wobbleBalanceAmt + drift;
                if (wobbleWarpAmt != 0.0f) {
                    const auto w = 1.0f + wobbleWarpAmt * 0.7f;
                    modL = std::copysign(std::pow(std::abs(modL), w), modL);
                    modR = std::copysign(std::pow(std::abs(modR), w), modR);
                }

                float wetL = xl;
                float wetR = xr;
                const auto wobBandL = wobFocusHiL.process(wetL) - wobFocusLoL.process(wetL);
                const auto wobBandR = wobFocusHiR.process(wetR) - wobFocusLoR.process(wetR);
                if (wobbleFocusActive) {
                    float wBandL = wobBandL;
                    float wBandR = wobBandR;
                    wobbleDelay.process(wBandL, wBandR, modL, modR);
                    wetL = (wetL - wobBandL) + wBandL;
                    wetR = (wetR - wobBandR) + wBandR;
                } else {
                    wobbleDelay.process(wetL, wetR, modL, modR);
                }

                xl = dryL + (wetL - dryL) * wobbleMixAmt;
                xr = dryR + (wetR - dryR) * wobbleMixAmt;
            }

            // ------------------------------------------------------- Distortion --
            if (distortEnabled) {
                const auto envLevel = std::clamp(std::sqrt(noiseEnvSq) * 1.41421356f, 0.0f,
                                                 1.0f);
                const auto overloadDb = distortOverloadAmt * envLevel * 18.0f;
                const auto drive =
                    fluxAmt > 0.0f
                        ? gainFromDb(distortDriveDb + overloadDb +
                                     fluxAmt * 6.0f * fluxDistort.next(rng, 0.5, sr))
                        : gainFromDb(distortDriveDb + overloadDb);
                const auto norm = std::pow(drive, -0.4f);

                const auto bandL = focusHiL.process(xl) - focusLoL.process(xl);
                const auto bandR = focusHiR.process(xr) - focusLoR.process(xr);

                const auto wL = distDcL.hp(odsp::shape(bandL * drive, distortModeIdx) * norm);
                const auto wR = distDcR.hp(odsp::shape(bandR * drive, distortModeIdx) * norm);

                const auto wetL = distortCutOn ? wL : (xl - bandL + wL);
                const auto wetR = distortCutOn ? wR : (xr - bandR + wR);
                xl = xl * (1.0f - distortMixAmt) + wetL * distortMixAmt;
                xr = xr * (1.0f - distortMixAmt) + wetR * distortMixAmt;
            }

            // ------------------------------------------------------- Saturation --
            if (satEnabled) {
                const float stackTrim = (distortEnabled && distortMixAmt > 0.0f)
                                            ? 1.0f / (1.0f + 0.5f * fixedDrive * distortMixAmt)
                                            : 1.0f;
                const float coreAmt = std::clamp(satGainAmt * 1.4f - 0.4f, 0.0f, 1.0f);
                const float inL = xl * stackTrim;
                const float inR = xr * stackTrim;
                const float preL = coreAmt > 0.0f
                                       ? odsp::transformerSat(inL, coreAmt, satSecondAmt * 0.5f)
                                       : inL;
                const float preR = coreAmt > 0.0f
                                       ? odsp::transformerSat(inR, coreAmt, satSecondAmt * 0.5f)
                                       : inR;

                const float makeup = 1.0f / std::sqrt(stackTrim);
                const float wetL = satDcL.hp(odsp::circuitShape(preL, satModelIdx, satSecondAmt,
                                                               satThirdAmt, satGainAmt)) *
                                   makeup;
                const float wetR = satDcR.hp(odsp::circuitShape(preR, satModelIdx, satSecondAmt,
                                                               satThirdAmt, satGainAmt)) *
                                   makeup;
                xl = xl * (1.0f - satMixAmt) + wetL * satMixAmt;
                xr = xr * (1.0f - satMixAmt) + wetR * satMixAmt;
            }

            // -------------------------------------------------------- Digital --
            if (digitalEnabled) {
                const auto bandL = digitHiL.process(digitLoL.process(xl));
                const auto bandR = digitHiR.process(digitLoR.process(xr));

                const auto digEnvIn = 0.5f * (bandL * bandL + bandR * bandR);
                sputterEnv = digEnvIn + (sputterEnv - digEnvIn) *
                                            (digEnvIn > sputterEnv ? 0.995f : 0.9995f);
                const auto sputterLevel =
                    std::clamp(std::sqrt(sputterEnv) * 8.0f, 0.0f, 1.0f);
                const auto sputterGate =
                    digitalSputterAmt > 0.0f
                        ? std::pow(sputterLevel, 0.5f + digitalSputterAmt * 2.5f)
                        : 1.0f;

                if (holdPhase >= 1.0) {
                    holdPhase -= std::floor(holdPhase);
                    holdL = bandL;
                    holdR = bandR;
                    holdInc = std::clamp(
                        (1.0 / holdLen) *
                            (1.0 + static_cast<double>(fluxAmt * 0.5f * std::abs(rng.bipolar()))),
                        1.0e-4, 1.0);
                }
                holdPhase += holdInc;

                const auto driveGain = 1.0f + digitalDriveAmt * 8.0f;
                const auto driveComp = 1.0f / std::sqrt(driveGain);
                const auto crushLevels = std::max(2.0f, levels * (0.35f + 0.65f * sputterGate));
                const auto crushL = digitSmoothL.process(
                    std::round(holdL * driveGain * crushLevels) / crushLevels * driveComp *
                    sputterGate);
                const auto crushR = digitSmoothR.process(
                    std::round(holdR * driveGain * crushLevels) / crushLevels * driveComp *
                    sputterGate);

                const auto wetL = digitalCutOn ? crushL : xl - bandL + crushL;
                const auto wetR = digitalCutOn ? crushR : xr - bandR + crushR;

                xl = xl * (1.0f - digitalMixAmt) + wetL * digitalMixAmt;
                xr = xr * (1.0f - digitalMixAmt) + wetR * digitalMixAmt;
            }

            // ---------------------------------------------------------- Space --
            if (spaceEnabled) {
                const auto dl = xl;
                const auto dr = xr;
                float inL = xl;
                float inR = xr;
                const auto spBandL = spaceFocusHiL.process(inL) - spaceFocusLoL.process(inL);
                const auto spBandR = spaceFocusHiR.process(inR) - spaceFocusLoR.process(inR);
                if (spaceFocusActive) {
                    inL = spBandL;
                    inR = spBandR;
                }
                const auto spEnvIn = 0.5f * (dl * dl + dr * dr);
                spaceDuckEnv = spEnvIn + (spaceDuckEnv - spEnvIn) *
                                            (spEnvIn > spaceDuckEnv ? 0.99f : 0.9992f);
                const auto duck =
                    1.0f - spaceDuckAmt *
                               std::clamp(std::sqrt(spaceDuckEnv) * 2.0f, 0.0f, 1.0f);
                float wl = inL;
                float wr = inR;
                predelay.process(wl, wr, predelaySamples);
                reverb.processStereo(&wl, &wr, 1);
                wl *= duck;
                wr *= duck;
                const float pan = std::clamp(spacePanAmt, -1.0f, 1.0f);
                wl *= pan > 0.0f ? (1.0f - pan) : 1.0f;
                wr *= pan < 0.0f ? (1.0f + pan) : 1.0f;
                xl = dl * (1.0f - spaceMixAmt) + wl * spaceMixAmt;
                xr = dr * (1.0f - spaceMixAmt) + wr * spaceMixAmt;
            }

            // ------------------------------------------- Magnetic / Codec Loss --
            if (magneticEnabled) {
                if (magneticModeIdx == 1) {
                    const float q = std::clamp(codecQualityAmt, 0.0f, 1.0f);
                    const float lossy = 1.0f - std::clamp(codecLossyFormantAmt, 0.0f, 1.0f);
                    const float formant = std::clamp(codecLossyFormantAmt, 0.0f, 1.0f);
                    const float amount =
                        std::clamp(q * (0.7f + 0.3f * magneticMixAmt), 0.0f, 1.0f);
                    const float speedMul = 2.4f + std::clamp(codecSpeedAmt, 0.0f, 1.0f) *
                                                      (0.35f - 2.4f);
                    const float holdLenC =
                        std::max(1.0f, (1.0f + amount * (18.0f + 18.0f * lossy)) * speedMul);
                    const float cutAmt = std::clamp(codecCutAmt, 0.0f, 1.0f);
                    const float cutoff = std::clamp(
                        18000.0f * std::pow(0.06f, amount * (0.75f + 0.45f * lossy +
                                                             0.25f * formant) +
                                                       cutAmt * 0.45f),
                        700.0f, 18000.0f);
                    codecLpL.setLowpass(cutoff, sr);
                    codecLpR.setLowpass(cutoff, sr);
                    const float blurHz = std::clamp(
                        16000.0f * std::pow(0.05f, codecBlurAmt * amount + cutAmt * 0.25f),
                        500.0f, 18000.0f);
                    codecBlurL.setLowpass(blurHz, sr);
                    codecBlurR.setLowpass(blurHz, sr);
                    const float focusLo = std::clamp(codecFocusLoHz, 20.0f, 2000.0f);
                    codecHpL.setLowpass(static_cast<double>(focusLo), sr);
                    codecHpR.setLowpass(static_cast<double>(focusLo), sr);

                    float cInL = xl;
                    float cInR = xr;
                    if (codecStereoModeIdx == 1) {
                        cInL = (xl + xr) * 0.5f;
                        cInR = (xl - xr) * 0.5f;
                    } else if (codecStereoModeIdx == 2) {
                        cInL = cInR = (xl + xr) * 0.5f;
                    }

                    float procL = cInL;
                    float procR = cInR;
                    if (codecWeightingIdx == 0) {
                        const float pe = 0.35f + 0.45f * amount;
                        const float preL = cInL - codecPreEmpL;
                        codecPreEmpL += (cInL - codecPreEmpL) * 0.2f;
                        const float preR = cInR - codecPreEmpR;
                        codecPreEmpR += (cInR - codecPreEmpR) * 0.2f;
                        procL = cInL + preL * pe;
                        procR = cInR + preR * pe;
                    }

                    const bool spectralMode = (codecDropoutModeIdx == 4);
                    if (codecDropoutsAmt > 0.0f && codecDropoutLeft <= 0) {
                        const float prob = codecDropoutsAmt * codecDropoutsAmt * 0.0008f;
                        if (rng.uni() < prob) {
                            codecDropoutLeft = static_cast<int>(
                                sr * (0.01f + 0.12f * rng.uni() * codecDropoutsAmt));
                            codecDropoutL = codecHoldL;
                            codecDropoutR = codecHoldR;
                            if (codecDropoutModeIdx == 3) {
                                plcL.beginLoss();
                                plcR.beginLoss();
                            }
                        }
                    }

                    float wetL = procL;
                    float wetR = procR;
                    const bool useMp3 = (codecAlgorithmIdx == 1);
                    if (useMp3) {
                        const int wantBr =
                            std::clamp(static_cast<int>(std::lround(codecBitrateKbps)), 8, 320);
                        mp3Codec.setBitrate(wantBr);
                        if (mp3Codec.isReady()) {
                            wetL = procL;
                            wetR = procR;
                            mp3Codec.processStereo(wetL, wetR);
                        }
                    }

                    if (!useMp3 || !mp3Codec.isReady()) {
                        if (codecPhase >= 1.0) {
                            codecPhase -= std::floor(codecPhase);
                            if (codecDropoutLeft > 0 && codecDropoutModeIdx == 0) {
                                codecHoldL = codecDropoutL;
                                codecHoldR = codecDropoutR;
                            } else {
                                codecHoldL = procL;
                                codecHoldR = procR;
                            }
                        }
                        const double jitter =
                            codecJitterAmt > 0.0f
                                ? 1.0 + static_cast<double>(codecJitterAmt) *
                                             static_cast<double>(rng.bipolar()) * 0.9
                                : 1.0;
                        codecPhase += (1.0 / static_cast<double>(holdLenC)) *
                                      std::max(0.05, jitter);

                        float srcL = codecHoldL;
                        float srcR = codecHoldR;
                        if (codecDropoutModeIdx == 3) {
                            const bool lost = (codecDropoutLeft > 0);
                            srcL = plcL.process(procL, lost);
                            srcR = plcR.process(procR, lost);
                            if (codecDropoutLeft > 0) --codecDropoutLeft;
                            if (codecDropoutLeft <= 0) codecDropoutL = codecDropoutR = 0.0f;
                        } else if (codecDropoutLeft > 0) {
                            if (codecDropoutModeIdx == 0 || codecDropoutModeIdx == 1) {
                                srcL = codecDropoutL;
                                srcR = codecDropoutR;
                            } else if (codecDropoutModeIdx == 2) {
                                srcL = 0.0f;
                                srcR = 0.0f;
                            } else if (spectralMode) {
                                srcL = procL;
                                srcR = procR;
                            }
                            --codecDropoutLeft;
                            if (codecDropoutLeft <= 0) codecDropoutL = codecDropoutR = 0.0f;
                        } else {
                            plcL.pushGood(procL);
                            plcR.pushGood(procR);
                        }

                        wetL = codecBlurL.lp(codecLpL.lp(srcL));
                        wetR = codecBlurR.lp(codecLpR.lp(srcR));
                    } else {
                        if (codecDropoutModeIdx == 3) {
                            const bool lost = (codecDropoutLeft > 0);
                            wetL = plcL.process(wetL, lost);
                            wetR = plcR.process(wetR, lost);
                            if (codecDropoutLeft > 0) --codecDropoutLeft;
                            if (codecDropoutLeft <= 0) codecDropoutL = codecDropoutR = 0.0f;
                        } else if (codecDropoutLeft > 0) {
                            if (codecDropoutModeIdx == 2) {
                                wetL = 0.0f;
                                wetR = 0.0f;
                            } else if (codecDropoutModeIdx == 0 ||
                                       codecDropoutModeIdx == 1) {
                                wetL = codecDropoutL;
                                wetR = codecDropoutR;
                            }
                            --codecDropoutLeft;
                            if (codecDropoutLeft <= 0) codecDropoutL = codecDropoutR = 0.0f;
                        } else {
                            plcL.pushGood(procL);
                            plcR.pushGood(procR);
                        }
                        wetL = codecBlurL.lp(codecLpL.lp(wetL));
                        wetR = codecBlurR.lp(codecLpR.lp(wetR));
                    }

                    if (spectralMode) {
                        const bool freezeNow =
                            (codecDropoutLeft > 0) || (codecDropoutsAmt >= 0.999f);
                        const float freezeMix = std::clamp(amount, 0.0f, 1.0f);
                        const float smear = std::clamp(codecSmearAmt, 0.0f, 1.0f);
                        spectralFreezeL.setFrozen(freezeNow);
                        spectralFreezeR.setFrozen(freezeNow);
                        wetL = spectralFreezeL.processSample(useMp3 ? wetL : procL, freezeMix,
                                                            smear, fluxAmt);
                        wetR = spectralFreezeR.processSample(useMp3 ? wetR : procR, freezeMix,
                                                            smear, fluxAmt);
                        spectralFreezeWasActive = freezeNow;
                    } else if (spectralFreezeWasActive) {
                        spectralFreezeL.setFrozen(false);
                        spectralFreezeR.setFrozen(false);
                        spectralFreezeWasActive = false;
                    }

                    if (formant > 0.0f) {
                        const float dark = 1.0f - 0.35f * formant * amount;
                        wetL *= dark;
                        wetR *= dark;
                    }

                    if (codecStretchAmt > 0.0f) {
                        const float hiL = xl - codecHpL.lp(xl);
                        const float hiR = xr - codecHpR.lp(xr);
                        const float s = codecStretchAmt * amount * 0.6f;
                        wetL += hiL * s;
                        wetR += hiR * s;
                    }

                    if (codecSmearAmt > 0.001f) {
                        const int smearSamps = std::clamp(
                            static_cast<int>(codecSmearAmt * amount * 120.0f), 1, 255);
                        auto readHist = [](const std::array<float, 256>& h, int w, int d) {
                            const int idx =
                                (w + static_cast<int>(h.size()) - d) % static_cast<int>(h.size());
                            return h[static_cast<std::size_t>(idx)];
                        };
                        const float sL = readHist(codecHistL, codecHistW, smearSamps);
                        const float sR = readHist(codecHistR, codecHistW, smearSamps);
                        wetL = wetL * (1.0f - 0.35f * codecSmearAmt) + sL * 0.35f * codecSmearAmt;
                        wetR = wetR * (1.0f - 0.35f * codecSmearAmt) + sR * 0.35f * codecSmearAmt;
                    }
                    codecHistL[static_cast<std::size_t>(codecHistW)] = wetL;
                    codecHistR[static_cast<std::size_t>(codecHistW)] = wetR;
                    codecHistW = (codecHistW + 1) % static_cast<int>(codecHistL.size());

                    const float noise = codecNoiseAmt * amount;
                    if (noise > 0.0f) {
                        const float n1 = rng.bipolar() * noise * 0.08f;
                        const float n2 = rng.bipolar() * noise * 0.08f;
                        const float monoN = (n1 + n2) * 0.5f;
                        wetL += n1 * codecWidthAmt + monoN * (1.0f - codecWidthAmt);
                        wetR += n2 * codecWidthAmt + monoN * (1.0f - codecWidthAmt);
                    }

                    if (fluxAmt > 0.0f) {
                        const float f =
                            1.0f - fluxAmt * 0.08f * (0.5f + 0.5f * rng.bipolar());
                        wetL *= f;
                        wetR *= f;
                    }

                    if (codecStereoModeIdx == 1) {
                        const float m = wetL;
                        const float s = wetR;
                        wetL = m + s;
                        wetR = m - s;
                    } else if (codecStereoModeIdx == 2) {
                        const float mono = (wetL + wetR) * 0.5f;
                        wetL = wetR = mono;
                    }

                    if (codecInverseOn) {
                        wetL = xl - wetL;
                        wetR = xr - wetR;
                    }

                    if (codecGateAmt > 0.0f) {
                        const float inLvl = 0.5f * (std::abs(xl) + std::abs(xr));
                        const float gateTh = codecGateAmt * codecGateAmt * 0.25f;
                        const float gc = inLvl > gateTh ? 0.995f : 0.90f;
                        codecGateEnv = std::clamp(
                            codecGateEnv * gc + (inLvl > gateTh ? 1.0f : 0.0f) * (1.0f - gc),
                            0.0f, 1.0f);
                        wetL *= codecGateEnv;
                        wetR *= codecGateEnv;
                    } else {
                        codecGateEnv = 1.0f;
                    }

                    if (codecAutoGainOn) {
                        const float agcTarget =
                            1.0f / std::max(0.55f, 1.0f - amount * 0.35f);
                        codecAgc += (agcTarget - codecAgc) * 0.0008f;
                        wetL *= codecAgc;
                        wetR *= codecAgc;
                    }

                    const float cmix = std::clamp(codecMixAmt, 0.0f, 1.0f);
                    wetL = xl * (1.0f - cmix) + wetL * cmix;
                    wetR = xr * (1.0f - cmix) + wetR * cmix;
                    xl = xl * (1.0f - magneticMixAmt) + wetL * magneticMixAmt;
                    xr = xr * (1.0f - magneticMixAmt) + wetR * magneticMixAmt;
                } else {
                    const auto wearRate = 2.0 + 6.0 * static_cast<double>(magneticWearAmt);
                    const auto extra = fluxAmt > 0.0f
                                           ? fluxAmt * 0.2f *
                                                 std::abs(fluxMagnetic.next(rng, 0.9, sr))
                                           : 0.0f;
                    const auto fl =
                        std::sin(static_cast<float>(magFlutterPhase) * odsp::kTwoPi) * 0.5f +
                        0.5f;
                    magFlutterPhase += static_cast<double>(magneticRateHz) / sr;
                    magFlutterPhase -= std::floor(magFlutterPhase);

                    auto gainFor = [&](odsp::Walker& wear, odsp::Dropout& drop) {
                        const auto w = wear.next(rng, wearRate, sr) * 0.5f + 0.5f;
                        const auto g = 1.0f - magneticWearAmt * 0.5f * (1.0f - w) -
                                       magneticFlutterAmt * 0.15f * (1.0f - fl) - extra;
                        return std::max(0.0f, g) * drop.next(rng, magneticDropAmt, sr);
                    };

                    const auto gL = gainFor(wearL, dropL);
                    const auto gR = magneticStereoOn ? gainFor(wearR, dropR) : gL;
                    const auto volAmt = 1.0f - magneticToneAmt;
                    const auto filtAmt = magneticToneAmt;
                    const auto wetVolL = xl * gL;
                    const auto wetVolR = xr * gR;
                    const auto wetFiltL =
                        magToneLpL.process(xl) * (1.0f - filtAmt * (1.0f - gL));
                    const auto wetFiltR =
                        magToneLpR.process(xr) * (1.0f - filtAmt * (1.0f - gR));
                    const auto wetL = wetVolL * volAmt + wetFiltL * filtAmt;
                    const auto wetR = wetVolR * volAmt + wetFiltR * filtAmt;
                    xl = xl * (1.0f - magneticMixAmt) + wetL * magneticMixAmt;
                    xr = xr * (1.0f - magneticMixAmt) + wetR * magneticMixAmt;
                }
            } else {
                magToneLpL.process(xl);
                magToneLpR.process(xr);
            }

            // ----------------------------------------------------------- Echo --
            if (!echoBufL.empty()) {
                const int bufSize = static_cast<int>(echoBufL.size());
                if (echoEnabled) {
                    const float mod =
                        echoModAmt > 0.0f
                            ? static_cast<float>(std::sin(echoModPhase * 2.0 * 3.141592653589793)) *
                                  echoModAmt * 0.003f * static_cast<float>(sr)
                            : 0.0f;
                    echoModPhase += 0.35 / std::max(1.0, sr);
                    echoModPhase -= std::floor(echoModPhase);
                    const float delaySamples = std::clamp(
                        static_cast<float>(echoTimeMs * 0.001 * sr) + mod, 1.0f,
                        static_cast<float>(bufSize - 2));
                    auto readDelay = [bufSize, delaySamples, this](const std::vector<float>& buf) {
                        float rp = static_cast<float>(echoWrite) - delaySamples;
                        while (rp < 0.0f) rp += static_cast<float>(bufSize);
                        const int i0 = static_cast<int>(rp);
                        const int i1 = (i0 + 1) % bufSize;
                        const float f = rp - static_cast<float>(i0);
                        return buf[static_cast<std::size_t>(i0)] +
                               (buf[static_cast<std::size_t>(i1)] -
                                buf[static_cast<std::size_t>(i0)]) *
                                   f;
                    };

                    float dl = readDelay(echoBufL);
                    float dr = readDelay(echoBufR);

                    const float toneHz =
                        std::clamp(4000.0f * std::pow(4.0f, echoToneAmt), 400.0f, 16000.0f);
                    const float toneC = std::exp(-2.0f * 3.14159265358979f * toneHz /
                                                 static_cast<float>(sr));
                    echoLpL = dl * (1.0f - toneC) + echoLpL * toneC;
                    echoLpR = dr * (1.0f - toneC) + echoLpR * toneC;
                    dl = echoSmoothLpL.lp(echoCutLpL.lp(echoHpL.hp(echoLpL)));
                    dr = echoSmoothLpR.lp(echoCutLpR.lp(echoHpR.hp(echoLpR)));

                    const float mid = (dl + dr) * 0.5f;
                    const float side = (dl - dr) * 0.5f *
                                       std::clamp(echoWidthAmt, 0.0f, 2.0f);
                    dl = mid + side;
                    dr = mid - side;

                    const float echoInSq = 0.5f * (xl * xl + xr * xr);
                    echoDuckEnv = echoInSq + (echoDuckEnv - echoInSq) *
                                              (echoInSq > echoDuckEnv ? 0.99f : 0.9995f);
                    const float duck =
                        1.0f - echoDuckAmt *
                                   std::clamp(std::sqrt(echoDuckEnv) * 2.0f, 0.0f, 1.0f);
                    dl *= duck;
                    dr *= duck;

                    const float fb = std::clamp(echoFeedbackAmt, 0.0f, 1.2f);
                    const float pp = std::clamp(echoPingPongAmt, 0.0f, 1.0f);
                    const float fbL = dl * (1.0f - 0.5f * pp) + dr * (0.5f * pp);
                    const float fbR = dr * (1.0f - 0.5f * pp) + dl * (0.5f * pp);
                    auto softLim = [](float v) { return std::tanh(v * 0.7f) / 0.7f; };
                    echoBufL[static_cast<std::size_t>(echoWrite)] = softLim(xl + fbL * fb);
                    echoBufR[static_cast<std::size_t>(echoWrite)] = softLim(xr + fbR * fb);

                    xl = xl * (1.0f - echoMixAmt) + dl * echoMixAmt;
                    xr = xr * (1.0f - echoMixAmt) + dr * echoMixAmt;
                } else {
                    echoBufL[static_cast<std::size_t>(echoWrite)] = xl;
                    echoBufR[static_cast<std::size_t>(echoWrite)] = xr;
                    echoLpL *= 0.995f;
                    echoLpR *= 0.995f;
                }

                echoWrite++;
                if (echoWrite >= bufSize) echoWrite = 0;
            }

            // ------------------------------------------------------ Master EQ --
            if (eqEnabled) {
                if (midMode) {
                    xl = toneMidL.process(xl);
                    xr = toneMidR.process(xr);
                } else if (lofiMode) {
                    const auto filtL = toneHighL.process(toneLowL.process(xl));
                    const auto filtR = toneHighR.process(toneLowR.process(xr));
                    const auto lofiMix = std::clamp(toneAmt, 0.0f, 1.0f);
                    const auto hollow = std::clamp(-toneAmt, 0.0f, 1.0f);
                    auto outL = xl * (1.0f - lofiMix) + filtL * lofiMix;
                    auto outR = xr * (1.0f - lofiMix) + filtR * lofiMix;
                    if (hollow > 0.0f) {
                        outL = outL - filtL * hollow * 0.5f;
                        outR = outR - filtR * hollow * 0.5f;
                    }
                    xl = toneMidL.process(outL);
                    xr = toneMidR.process(outR);
                } else {
                    xl = toneLowL.process(xl);
                    xr = toneLowR.process(xr);
                    xl = toneHighL.process(xl);
                    xr = toneHighR.process(xr);
                }

                for (int s = 0; s < cutStages; ++s) {
                    if (lowCutOn) {
                        xl = hpL[static_cast<std::size_t>(s)].process(xl);
                        xr = hpR[static_cast<std::size_t>(s)].process(xr);
                    }
                    if (highCutOn) {
                        xl = lpL[static_cast<std::size_t>(s)].process(xl);
                        xr = lpR[static_cast<std::size_t>(s)].process(xr);
                    }
                }
            }

            if (noiseEnabled && noisePostMix > 0.0f) {
                xl += nl * noisePostMix;
                xr += nr * noisePostMix;
            }

            // ---------------------------- Master dynamics / output ------------
            if (compressAmt > 0.0f) {
                const auto compIn = std::max(std::abs(xl), std::abs(xr));
                const auto cAtt = 0.99f;
                const auto cRel = 0.9995f;
                compEnv = compIn + (compEnv - compIn) * (compIn > compEnv ? cAtt : cRel);
                const auto thresh = 0.35f;
                const auto ratio = 1.0f + compressAmt * 5.0f;
                const auto over = std::max(compEnv / thresh, 1.0f);
                const auto gr = std::pow(over, (1.0f / ratio) - 1.0f);
                const auto makeup = 1.0f + compressAmt * 0.35f;
                xl *= gr * makeup;
                xr *= gr * makeup;
            }

            if (clipAmt > 0.0f) {
                const auto drive = 1.0f + clipAmt * 4.0f;
                const auto norm = 1.0f / std::tanh(drive);
                xl = std::tanh(xl * drive) * norm;
                xr = std::tanh(xr * drive) * norm;
            }

            if (std::abs(widthAmt - 1.0f) > 1.0e-4f) {
                const auto m = (xl + xr) * 0.5f;
                const auto s = (xl - xr) * 0.5f * widthAmt;
                xl = m + s;
                xr = m - s;
            }

            const auto gOut = outGainSm.next();
            xl *= gOut;
            xr *= gOut;

            l[i] = xl;
            if (r != l) r[i] = xr;
            blockPeakL = std::max(blockPeakL, std::abs(xl));
            blockPeakR = std::max(blockPeakR, std::abs(xr));
            blockPeak = std::max(blockPeak, std::max(blockPeakL, blockPeakR));
            scope_.write(xl, xr);
        }

        const auto meterDecay = std::pow(0.001f, static_cast<float>(n) / static_cast<float>(sr) * 6.67f);
        inLevel.store(std::max(blockInPeak, inLevel.load() * meterDecay));
        outLevel.store(std::max(blockPeak, outLevel.load() * meterDecay));
        meters_.setValue(meterL_, 20.0f * std::log10(std::max(blockPeakL, 1e-6f)));
        meters_.setValue(meterR_, 20.0f * std::log10(std::max(blockPeakR, 1e-6f)));
    }

    // --------------------------------------------------------------- params --
    void paramChanged(ParamIndex index, float plainValue) noexcept override {
        if (index < 0 || index >= kNumParams) return;
        targets_[static_cast<std::size_t>(index)].store(plainValue,
                                                        std::memory_order_relaxed);
        // The codec bitrate re-initialises the encoder; that allocates, so it
        // must happen here on the message thread, never in process().
        if (index == kCodecBitrate) {
            mp3Codec.setBitrate(static_cast<int>(std::lround(plainValue)));
            mp3Codec.applyPendingBitrate();
        }
    }

    float paramValue(ParamIndex index) const noexcept override {
        if (index < 0 || index >= kNumParams) return 0.0f;
        return targets_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed);
    }

    // ---------------------------------------------------------------- state --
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
        if (count > static_cast<std::uint32_t>(kNumParams)) return false;

        for (std::uint32_t n = 0; n < count; ++n) {
            std::uint64_t id = 0;
            float normalised = 0.0f;
            if (!reader.readU64(id) || !reader.readF32(normalised)) return false;
            const ParamIndex index = params_.find(id);
            if (index != kInvalidParam)
                targets_[static_cast<std::size_t>(index)].store(
                    params_.denormalise(index, normalised), std::memory_order_relaxed);
        }

        mp3Codec.setBitrate(
            static_cast<int>(std::lround(targets_[static_cast<std::size_t>(kCodecBitrate)]
                                            .load(std::memory_order_relaxed))));
        mp3Codec.applyPendingBitrate();
        return true;
    }

  private:
    void snapshotParams() noexcept {
        for (int i = 0; i < kNumParams; ++i)
            v_[static_cast<std::size_t>(i)] =
                targets_[static_cast<std::size_t>(i)].load(std::memory_order_relaxed);
    }

    float p(Param param) const noexcept { return v_[static_cast<std::size_t>(param)]; }
    bool b(Param param) const noexcept { return p(param) > 0.5f; }

    static float gainFromDb(float db) noexcept { return std::pow(10.0f, db * 0.05f); }

    // Preamp tone/EQ frequency tables (same choices as the params).
    static constexpr double k610LowHz[3] = {70.0, 100.0, 200.0};
    static constexpr double k610HighHz[3] = {4500.0, 7000.0, 10000.0};
    static constexpr double k1073MidHz[6] = {360.0, 700.0, 1600.0, 3200.0, 4800.0, 7200.0};

    fx::Reverb::Parameters reverbParams() const noexcept {
        fx::Reverb::Parameters rp;
        const auto decay = std::clamp(p(kSpaceDecay), 0.0f, 1.0f);
        const auto damp = std::clamp(p(kSpaceDamping), 0.0f, 1.0f);
        const auto width = std::clamp(p(kSpaceWidth), 0.0f, 1.0f);
        const auto stretch = std::clamp(p(kSpaceStretch), -1.0f, 1.0f);
        const int type = static_cast<int>(p(kSpaceType));
        rp.roomSize = std::clamp(decay + stretch * 0.18f, 0.0f, 1.0f);
        rp.damping = std::clamp(damp - stretch * 0.12f, 0.0f, 1.0f);
        rp.wetLevel = 1.0f;
        rp.dryLevel = 0.0f;
        rp.width = width;
        rp.freezeMode = 0.0f;
        switch (type) {
            case 1:
                rp.roomSize = std::clamp(decay * 0.55f + 0.15f, 0.0f, 1.0f);
                rp.damping = std::min(1.0f, damp + 0.15f);
                break;
            case 2:
                rp.roomSize = std::clamp(decay * 0.75f + 0.20f, 0.0f, 1.0f);
                rp.damping = std::max(0.0f, damp - 0.10f);
                break;
            case 3:
                rp.roomSize = std::clamp(decay * 0.45f + 0.10f, 0.0f, 1.0f);
                rp.damping = std::min(1.0f, damp + 0.30f);
                rp.width = std::max(0.0f, width - 0.25f);
                break;
            case 4:
                rp.roomSize = std::clamp(decay * 0.35f + 0.05f, 0.0f, 1.0f);
                rp.damping = std::min(1.0f, damp + 0.45f);
                rp.width = std::max(0.0f, width - 0.35f);
                break;
            case 5:
                rp.roomSize = std::clamp(decay * 0.85f + 0.10f, 0.0f, 1.0f);
                rp.damping = std::min(1.0f, damp + 0.10f);
                rp.width = std::min(1.0f, width + 0.10f);
                break;
            case 6:
                rp.roomSize = std::clamp(decay * 0.60f + 0.20f, 0.0f, 1.0f);
                rp.damping = std::min(1.0f, damp + 0.20f);
                break;
            case 7:
                rp.roomSize = std::clamp(decay * 0.80f + 0.15f, 0.0f, 1.0f);
                rp.damping = std::max(0.0f, damp - 0.20f);
                rp.width = std::min(1.0f, width + 0.10f);
                break;
            case 8:
                rp.roomSize = std::clamp(decay * 0.50f + 0.10f, 0.0f, 1.0f);
                rp.damping = std::min(1.0f, damp + 0.35f);
                rp.width = std::max(0.0f, width - 0.15f);
                break;
            case 9:
                rp.roomSize = std::clamp(decay * 0.65f + 0.10f, 0.0f, 1.0f);
                rp.damping = std::min(1.0f, damp + 0.40f);
                rp.width = std::max(0.0f, width - 0.20f);
                break;
            case 10:
                rp.roomSize = std::clamp(decay * 0.90f + 0.08f, 0.0f, 1.0f);
                rp.damping = std::min(1.0f, damp + 0.25f);
                rp.width = 1.0f;
                break;
            case 11:
                rp.roomSize = std::clamp(decay * 0.95f + 0.05f, 0.0f, 1.0f);
                rp.damping = std::min(1.0f, damp + 0.15f);
                rp.width = 1.0f;
                break;
            case 12:
                rp.roomSize = std::clamp(decay * 0.40f + 0.10f, 0.0f, 1.0f);
                rp.damping = std::min(1.0f, damp + 0.10f);
                rp.width = std::clamp(width * 0.8f + 0.1f, 0.0f, 1.0f);
                break;
            case 13:
                rp.roomSize = std::clamp(decay * 0.70f + 0.10f, 0.0f, 1.0f);
                rp.damping = std::max(0.0f, damp - 0.15f);
                rp.width = std::min(1.0f, width + 0.15f);
                break;
            case 14:
                rp.roomSize = std::clamp(decay * 0.30f + 0.08f, 0.0f, 1.0f);
                rp.damping = std::min(1.0f, damp + 0.50f);
                rp.width = std::max(0.0f, width - 0.30f);
                break;
            case 15:
                rp.roomSize = std::clamp(decay * 0.78f + 0.18f, 0.0f, 1.0f);
                rp.damping = std::max(0.0f, damp - 0.05f);
                rp.width = 1.0f;
                break;
            case 16:
                rp.roomSize = std::clamp(decay * 0.25f + 0.08f, 0.0f, 1.0f);
                rp.damping = std::min(1.0f, damp + 0.20f);
                rp.width = std::max(0.0f, width - 0.20f);
                break;
            case 17:
                rp.roomSize = std::clamp(decay * 0.92f + 0.08f, 0.0f, 1.0f);
                rp.damping = std::min(1.0f, damp + 0.12f);
                rp.width = 1.0f;
                break;
            case 18:
                rp.roomSize = std::clamp(decay * 0.50f + 0.10f, 0.0f, 1.0f);
                rp.damping = std::min(1.0f, damp + 0.15f);
                rp.width = std::max(0.0f, width - 0.15f);
                break;
            case 19:
                rp.roomSize = std::clamp(decay * 0.72f + 0.18f, 0.0f, 1.0f);
                rp.damping = std::min(1.0f, damp + 0.25f);
                rp.width = std::min(1.0f, width + 0.05f);
                break;
            case 20:
                rp.roomSize = std::clamp(decay * 0.60f + 0.15f, 0.0f, 1.0f);
                rp.damping = std::min(1.0f, damp + 0.30f);
                rp.width = std::min(1.0f, width + 0.15f);
                break;
            case 21:
                rp.roomSize = std::clamp(decay * 0.35f + 0.08f, 0.0f, 1.0f);
                rp.damping = std::min(1.0f, damp + 0.40f);
                rp.width = std::max(0.0f, width - 0.30f);
                break;
            case 22:
                rp.roomSize = std::clamp(decay * 0.45f + 0.12f, 0.0f, 1.0f);
                rp.damping = std::min(1.0f, damp + 0.35f);
                rp.width = std::max(0.0f, width - 0.10f);
                break;
            case 23:
                rp.roomSize = std::clamp(decay * 0.68f + 0.12f, 0.0f, 1.0f);
                rp.damping = std::max(0.0f, damp - 0.10f);
                rp.width = std::min(1.0f, width + 0.10f);
                break;
            case 0:
            default:
                break;
        }
        return rp;
    }

    // -------------------------------------------------------------- members --
    ParamRegistry params_;
    MeterRegistry meters_;
    MeterIndex meterL_ = kInvalidMeter;
    MeterIndex meterR_ = kInvalidMeter;
    Scope scope_;

    // Mic preamp (one instance per channel, auto-gain linked) and the dry ring
    // buffer that compensates its latency while the stage is bypassed.
    std::array<vocalprep::Preamp, 2> preamp_;
    bool preWasOn_ = false;
    std::array<std::vector<float>, 2> preampBypass_;
    std::array<int, 2> preampBypassPos_{0, 0};
    std::array<std::vector<float>, 2> preampScratch_;

    std::array<std::atomic<float>, kNumParams> targets_{};
    float v_[kNumParams] {};

    double sr = kDefaultSampleRate;
    int maxBlock_ = kDefaultBlockSize;
    bool prepared_ = false;

    // Wobble
    fx::Lfo wowL, wowR, flutterL, flutterR;
    fx::ModDelay wobbleDelay;

    // Space
    odsp::PreDelay predelay;
    fx::Reverb reverb;

    // Filters
    fx::Biquad digitSmoothL, digitSmoothR, digitLoL, digitLoR, digitHiL, digitHiR;
    fx::Biquad toneLowL, toneLowR, toneHighL, toneHighR, toneMidL, toneMidR;
    fx::Biquad focusLoL, focusLoR, focusHiL, focusHiR;
    fx::Biquad wobFocusLoL, wobFocusLoR, wobFocusHiL, wobFocusHiR;
    fx::Biquad spaceFocusLoL, spaceFocusLoR, spaceFocusHiL, spaceFocusHiR;
    fx::Biquad noiseCutLoL, noiseCutLoR, noiseCutHiL, noiseCutHiR;
    fx::Biquad magToneLpL, magToneLpR;
    fx::Biquad hpL[2], hpR[2], lpL[2], lpR[2];
    odsp::OnePole distDcL, distDcR;
    odsp::OnePole satDcL, satDcR;

    // Noise generators
    odsp::Rng rng;
    odsp::Pink pinkL, pinkR;
    odsp::Crackle crackleL, crackleR, popL, popR;
    odsp::OnePole surfHpL, surfHpR, surfLpL, surfLpR, rumbleLp, tapeHpL, tapeHpR;
    odsp::OnePole noiseToneL, noiseToneR;
    odsp::Walker tapeGrain;
    odsp::Walker vinylWow;
    odsp::PreDelay vinylWowDelay;
    double humPhase = 0.0;
    double noiseReadPos = 0.0;

    // Digital
    float holdL = 0.0f, holdR = 0.0f;
    double holdPhase = 1.0, holdInc = 1.0;

    // Magnetic
    odsp::Walker wearL, wearR;
    odsp::Dropout dropL, dropR;
    double magFlutterPhase = 0.0;

    // Flux
    odsp::Walker fluxNoise, fluxWobble, fluxDistort, fluxMagnetic;

    // Keyboard drift
    odsp::KeyDrift keyDrift;

    // Envelopes
    float noiseEnvSq = 0.0f, noiseEnvAttackC = 0.0f, noiseEnvReleaseC = 0.0f;
    float spaceDuckEnv = 0.0f, echoDuckEnv = 0.0f, compEnv = 0.0f, sputterEnv = 0.0f;
    synth_foundation::SmoothedValue inGainSm, outGainSm;

    // Echo
    std::vector<float> echoBufL, echoBufR;
    int echoWrite = 0;
    float echoLpL = 0.0f, echoLpR = 0.0f;
    double echoModPhase = 0.0;
    odsp::OnePole echoHpL, echoHpR, echoCutLpL, echoCutLpR, echoSmoothLpL, echoSmoothLpR;

    // Codec loss
    float codecHoldL = 0.0f, codecHoldR = 0.0f;
    double codecPhase = 1.0;
    odsp::OnePole codecLpL, codecLpR, codecBlurL, codecBlurR, codecHpL, codecHpR;
    int codecDropoutLeft = 0;
    float codecDropoutL = 0.0f, codecDropoutR = 0.0f;
    float codecGateEnv = 0.0f;
    float codecAgc = 1.0f;
    float codecSmearL = 0.0f, codecSmearR = 0.0f;
    std::array<float, 256> codecHistL{}, codecHistR{};
    int codecHistW = 0;
    float codecPreEmpL = 0.0f, codecPreEmpR = 0.0f;
    odsp::Mp3Codec mp3Codec;
    odsp::OpusPlcModel plcL, plcR;
    odsp::SpectralFreeze spectralFreezeL, spectralFreezeR;
    bool spectralFreezeWasActive = false;

    struct FilterCache {
        float focusLo{-1.0f}, focusHi{-1.0f};
        float digitLo{-1.0f}, digitHi{-1.0f}, digitSmooth{-1.0f};
        float wobLo{-1.0f}, wobHi{-1.0f};
        float spaceLo{-1.0f}, spaceHi{-1.0f};
        float noiseLo{-1.0f}, noiseHi{-1.0f};
        float magTone{-2.0f};
        float tilt{1.0e9f}, mid{1.0e9f};
        float lowCut{-1.0f}, highCut{-1.0f};
    } filterCache;

    std::atomic<float> outLevel{0.0f}, inLevel{0.0f};
};

} // namespace opk::plugins
