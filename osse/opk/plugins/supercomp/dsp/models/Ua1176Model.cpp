#include "Ua1176Model.h"
#include "ModelRegistry.h"
#include "../core/Decibels.h"
#include "../core/DenormalGuard.h"
#include "../calibration/CalibrationSchema.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <string>

namespace supercomp::dsp {

namespace {
ShortString<16> lowerAscii(std::string_view s) { return lowerAsciiShort<16>(s); }

struct Ua1176Mode {
    float ratio = 4.0f;
    bool allButtons = false;
};

Ua1176Mode resolveUa1176Mode(const ModelParams& p) {
    const auto m = lowerAscii(p.modeSwitch.view());
    const std::string_view sv = m.view();
    Ua1176Mode out{};
    out.ratio = std::max(1.0f, p.ratio);
    if (sv == "4:1" || sv == "4") out.ratio = 4.0f;
    else if (sv == "8:1" || sv == "8") out.ratio = 8.0f;
    else if (sv == "12:1" || sv == "12") out.ratio = 12.0f;
    else if (sv == "20:1" || sv == "20") out.ratio = 20.0f;
    else if (sv == "all" || sv == "all-buttons" || sv == "allbuttons" || sv == "all buttons") {
        out.allButtons = true;
        // All-buttons is a circuit/bias interaction, not just a fixed ratio.
        // Keep ratio aggressive but finite; extra bias is applied in the control path.
        out.ratio = std::max(out.ratio, 20.0f);
    }
    return out;
}
} // namespace

void Ua1176Model::prepare(const ProcessSpec& spec) {
    spec_ = spec;
    os_.prepare(spec, params_.oversampling);
    const double osRate = spec.sampleRate * std::max(1, os_.factor());
    detector_.prepare(osRate);
    scFilter_.prepare(spec.sampleRate, spec.maximumBlockSize);
    scFilterOs_.prepare(osRate, spec.maximumBlockSize * std::max(1, os_.factor()));
    lookahead_.prepare(spec.sampleRate, spec.maximumBlockSize, spec.numChannels, 10.0f);
    inputSmooth_.prepare(spec.sampleRate, 10.0f);
    outputSmooth_.prepare(spec.sampleRate, 10.0f);
    mixSmooth_.prepare(spec.sampleRate, 10.0f);
    fetL_.prepare(osRate);
    fetR_.prepare(osRate);
    satL_.prepare(osRate);
    satR_.prepare(osRate);

    const int maxN = std::max(1, spec.maximumBlockSize);
    // Size dry delay for max OS latency (X4 = 12 base samples) so OS mode changes
    // never reallocate on the audio thread.
    constexpr int kMaxOsLatencySamples = OversamplingManager::kMaxLatencySamples;
    const int maxLookaheadSamples = static_cast<int>(std::ceil(0.010 * spec.sampleRate));
    const int maxDryDelay = std::max(1, kMaxOsLatencySamples + maxLookaheadSamples + 1);
    scL_.assign(static_cast<size_t>(maxN), 0.0f);
    scR_.assign(static_cast<size_t>(maxN), 0.0f);
    for (int c = 0; c < 2; ++c) {
        dryBuf_[c].assign(static_cast<size_t>(maxN), 0.0f);
        procBuf_[c].assign(static_cast<size_t>(maxN), 0.0f);
        wetBase_[c].assign(static_cast<size_t>(maxN), 0.0f);
        dryDelay_[c].assign(static_cast<size_t>(maxDryDelay), 0.0f);
        dryDelayPos_[c] = 0;
    }
    reset();
}

void Ua1176Model::reset() {
    detector_.reset();
    scFilter_.reset();
    scFilterOs_.reset();
    lookahead_.reset();
    fetL_.reset(); fetR_.reset();
    satL_.reset(); satR_.reset();
    os_.reset();
    grDb_ = 0.0f;
    fbCtrl_ = 0.0f;
    inputSmooth_.reset(dbToLinear(params_.inputGainDb));
    outputSmooth_.reset(dbToLinear(params_.bypass ? 0.0f : params_.outputGainDb));
    mixSmooth_.reset(params_.mixPct / 100.0f);
    for (int c = 0; c < 2; ++c) {
        std::fill(dryDelay_[c].begin(), dryDelay_[c].end(), 0.0f);
        dryDelayPos_[c] = 0;
    }
}

void Ua1176Model::setCalibration(const CalibrationProfile& profile) {
    cal_ = profile;
    CalibrationSchema::applyDefaults(cal_);
    CalibrationSchema::clampToSchema(cal_);
    {
        auto it = cal_.gainElement.find("fet.grSpanDb");
        grSpanDb_ = (it != cal_.gainElement.end()) ? std::clamp(it->second, 6.0f, 60.0f) : 30.0f;
    }
    {
        auto it = cal_.gainElement.find("fet.ratioExp");
        ratioExp_ = (it != cal_.gainElement.end()) ? std::clamp(it->second, 0.0f, 2.0f) : 0.0f;
    }
    {
        auto it = cal_.gainElement.find("fet.ratioDrive");
        ratioDrive_ = (it != cal_.gainElement.end()) ? std::clamp(it->second, 0.1f, 50.0f) : 1.0f;
    }
    {
        auto it = cal_.gainElement.find("fet.servo");
        servo_ = (it != cal_.gainElement.end()) && it->second >= 0.5f;
    }
    fetL_.setCalibration(cal_);
    fetR_.setCalibration(cal_);
    satL_.setCalibration(cal_);
    satR_.setCalibration(cal_);
}

void Ua1176Model::updateParameters(const ModelParams& params) {
    params_ = params;
    fetL_.setQuality(params_.quality);
    fetR_.setQuality(params_.quality);
    const Ua1176Mode mode = resolveUa1176Mode(params_);
    cachedRatio_ = mode.ratio;
    cachedAllButtons_ = mode.allButtons;
    inputSmooth_.setTarget(dbToLinear(params_.inputGainDb));
    outputSmooth_.setTarget(dbToLinear(params_.bypass ? 0.0f : params_.outputGainDb));
    mixSmooth_.setTarget(std::clamp(params_.mixPct / 100.0f, 0.0f, 1.0f));
    scFilter_.update(params_.sidechain);
    scFilterOs_.update(params_.sidechain);
    lookahead_.setLookaheadMs(params_.sidechain.lookaheadMs);
    satL_.setMode(params_.saturationMode);
    satR_.setMode(params_.saturationMode);

    TransformerSaturator::Params sp;
    sp.drive = 1.0f + std::clamp(params_.saturationPct, 0.0f, 100.0f) * 0.06f;
    sp.even = cal_.color.count("xfmr.even") ? cal_.color.at("xfmr.even") : 0.05f;
    sp.odd  = cal_.color.count("xfmr.odd")  ? cal_.color.at("xfmr.odd")  : 0.10f;
    sp.lfMemory = cal_.color.count("xfmr.lfMemory") ? cal_.color.at("xfmr.lfMemory") : 0.02f;
    sp.hfTiltDbPerOct = cal_.color.count("xfmr.hfTiltDbPerOct") ? cal_.color.at("xfmr.hfTiltDbPerOct") : 0.0f;
    sp.outputTrim = cal_.color.count("xfmr.outputTrim") ? cal_.color.at("xfmr.outputTrim") : 1.0f;
    satL_.setParams(sp); satR_.setParams(sp);

    if (os_.mode() != params_.oversampling) {
        // RT-safe reconfig: OversamplingManager/setMode and component prepare()
        // methods here do not allocate; buffers were sized for max OS in prepare().
        os_.setMode(params_.oversampling);
        const double osRate = spec_.sampleRate * std::max(1, os_.factor());
        detector_.prepare(osRate);
        scFilterOs_.prepare(osRate, spec_.maximumBlockSize * std::max(1, os_.factor()));
        scFilterOs_.update(params_.sidechain);
        fetL_.prepare(osRate); fetR_.prepare(osRate);
        satL_.prepare(osRate); satR_.prepare(osRate);
        fetL_.setCalibration(cal_); fetR_.setCalibration(cal_);
        satL_.setCalibration(cal_); satR_.setCalibration(cal_);
        satL_.setParams(sp); satR_.setParams(sp);
        grDb_ = 0.0f; fbCtrl_ = 0.0f;
        for (int c = 0; c < 2; ++c) {
            std::fill(dryDelay_[c].begin(), dryDelay_[c].end(), 0.0f);
            dryDelayPos_[c] = 0;
        }
    }
}

float Ua1176Model::delayDry(int ch, float x) noexcept {
    const int d = os_.latencySamples() + lookahead_.latencySamples();
    if (d <= 0) return x;
    auto& buf = dryDelay_[ch];
    const int size = static_cast<int>(buf.size());
    if (size <= 0) return x;
    const int pos = dryDelayPos_[ch];
    const int readPos = (pos - d + size * 2) % size;
    const float y = buf[static_cast<size_t>(readPos)];
    buf[static_cast<size_t>(pos)] = x;
    dryDelayPos_[ch] = (pos + 1) % size;
    return y;
}

void Ua1176Model::process(ProcessContext& ctx, MeteringFrame& meters) {
    DenormalGuard guard;
    if (ctx.numSamples <= 0 || ctx.numChannels <= 0 || ctx.channels == nullptr) return;
    if (params_.bypass) {
        float peak = 0.0f;
        for (int c = 0; c < ctx.numChannels; ++c)
            for (int i = 0; i < ctx.numSamples; ++i) peak = std::max(peak, std::abs(ctx.channels[c][i]));
        meters.inputDbL = meters.inputDbR = linearToDb(peak);
        meters.outputDbL = meters.outputDbR = meters.inputDbL;
        meters.gainReductionDb = 0.0f;
        // Keep the latency-compensation delay running while bypassed so host PDC stays valid.
        for (int i = 0; i < ctx.numSamples; ++i) {
            ctx.channels[0][i] = delayDry(0, ctx.channels[0][i]);
            if (ctx.numChannels > 1) ctx.channels[1][i] = delayDry(1, ctx.channels[1][i]);
        }
        grDb_ = 0.0f; fbCtrl_ = 0.0f;
        return;
    }
    const int maxN = static_cast<int>(dryBuf_[0].size());
    if (maxN <= 0) return;
    if (ctx.numSamples <= maxN) {
        processBlockStereo(ctx, meters);
        return;
    }
    // Robustness: process oversized blocks in prepared-capacity slices.
    const int chs = std::min(ctx.numChannels, 2);
    std::array<float*, 2> subCh{{nullptr, nullptr}};
    std::array<const float*, 2> subSc{{nullptr, nullptr}};
    for (int pos = 0; pos < ctx.numSamples; pos += maxN) {
        const int n = std::min(maxN, ctx.numSamples - pos);
        for (int c = 0; c < chs; ++c) subCh[static_cast<size_t>(c)] = ctx.channels[c] + pos;
        const float* const* scPtr = nullptr;
        if (ctx.sidechain != nullptr) {
            for (int c = 0; c < chs; ++c) subSc[static_cast<size_t>(c)] = ctx.sidechain[c] + pos;
            scPtr = subSc.data();
        }
        ProcessContext sub{ subCh.data(), scPtr, ctx.numChannels, n, ctx.sampleRate, ctx.bypassed };
        processBlockStereo(sub, meters);
    }
}

void Ua1176Model::processBlockStereo(ProcessContext& ctx, MeteringFrame& meters) {
    const int n = ctx.numSamples;
    const int chs = std::min(ctx.numChannels, 2);
    const bool externalSc = externalSidechainActive(params_, ctx);
    for (int c = 0; c < chs; ++c) {
        if (static_cast<int>(dryBuf_[c].size()) < n) return; // should be preallocated in prepare
        if (static_cast<int>(procBuf_[c].size()) < n) return;
        if (static_cast<int>(wetBase_[c].size()) < n) return;
    }

    float inPeak = 0.0f;
    for (int i = 0; i < n; ++i) {
        const float inGain = inputSmooth_.next();
        const float l = ctx.channels[0][i];
        const float r = chs > 1 ? ctx.channels[1][i] : l;
        dryBuf_[0][static_cast<size_t>(i)] = l;
        dryBuf_[1][static_cast<size_t>(i)] = r;
        wetBase_[0][static_cast<size_t>(i)] = l * inGain;
        wetBase_[1][static_cast<size_t>(i)] = r * inGain;
        inPeak = std::max(inPeak, std::max(std::abs(wetBase_[0][static_cast<size_t>(i)]), std::abs(wetBase_[1][static_cast<size_t>(i)])));
    }

    if (static_cast<int>(scL_.size()) < n) return;
    if (externalSc) {
        copyExternalSidechain(ctx, chs, scL_.data(), scR_.data(), n);
    } else {
        for (int i = 0; i < n; ++i) {
            scL_[static_cast<size_t>(i)] = wetBase_[0][static_cast<size_t>(i)];
            scR_[static_cast<size_t>(i)] = wetBase_[1][static_cast<size_t>(i)];
        }
    }
    scFilter_.update(params_.sidechain);
    scFilterOs_.update(params_.sidechain);
    lookahead_.setLookaheadMs(params_.sidechain.lookaheadMs);
    scFilter_.processBlock(scL_.data(), scR_.data(), n);
    if (params_.sidechain.listen && !params_.bypass) {
        float scPeak = 0.0f;
        for (int i = 0; i < n; ++i) {
            const float l = scL_[static_cast<size_t>(i)];
            const float r = scR_[static_cast<size_t>(i)];
            ctx.channels[0][i] = l;
            if (chs > 1) ctx.channels[1][i] = r;
            scPeak = std::max(scPeak, std::max(std::abs(l), std::abs(r)));
        }
        lookahead_.processBlock(ctx.channels, ctx.numChannels, n);
        meters.inputDbL = meters.inputDbR = linearToDb(scPeak);
        meters.outputDbL = meters.outputDbR = meters.inputDbL;
        meters.gainReductionDb = 0.0f;
        meters.autoGainDb = 0.0f;
        meters.sidechainLevelDb = detector_.envelopeDb();
        return;
    }

    DetectorConfig dc{};
    dc.mode = params_.sidechain.detectorMode;
    dc.attackMs = params_.attackMs;
    dc.releaseMs = params_.releaseMs;
    dc.stereoLinkPct = params_.sidechain.stereoLinkPct;
    dc.msBalancePct = params_.sidechain.msBalancePct;

    // True lookahead: delay audio path so GR (detected on undelayed SC) applies to delayed signal.
    const int laSamples = lookahead_.latencySamples();
    if (laSamples > 0) {
        for (int i = 0; i < n; ++i) {
            wetBase_[0][static_cast<size_t>(i)] = lookahead_.pushSample(0, wetBase_[0][static_cast<size_t>(i)]);
            wetBase_[1][static_cast<size_t>(i)] = lookahead_.pushSample(1, wetBase_[1][static_cast<size_t>(i)]);
            lookahead_.advance();
        }
    }

    int upN = n;
    float* upL = os_.upsample(0, wetBase_[0].data(), n, upN);
    int upNr = n;
    float* upR = os_.upsample(1, wetBase_[1].data(), n, upNr);
    if (upL == nullptr || upR == nullptr) return;
    const int upCount = std::min(upN, upNr);

    const float ratio = std::max(1.0f, cachedRatio_);
    const float knee = std::max(0.0f, params_.kneeDb);
    const float fixedThreshold = params_.thresholdDb;
    // Ratio-dependent control mapping: the 1176 ratio switch changes feedback around the
    // FET stage, so control-path gain rises with the selected ratio. ratioExp=0 is identity.
    // In servo mode ratioDrive sets the 4:1 baseline of the target law.
    const float controlScale = std::pow(ratio / 4.0f, ratioExp_) * (servo_ ? ratioDrive_ : 1.0f);
    const float allButtonsBias = cachedAllButtons_ ? 0.08f : 0.0f;
    // Compensate rest-loss from all-buttons bias so mode doesn't add static attenuation.
    const float restVcEff = allButtonsBias * 0.5f;
    const float restCompL = restVcEff > 1.0e-6f ? (1.0f / std::max(1.0e-6f, fetL_.attenuation(restVcEff))) : 1.0f;
    const float restCompR = restVcEff > 1.0e-6f ? (1.0f / std::max(1.0e-6f, fetR_.attenuation(restVcEff))) : 1.0f;
    float gainSum = 0.0f;

    const int osf = std::max(1, os_.factor());
    const double osRate = spec_.sampleRate * osf;
    const float grCoeff = static_cast<float>(1.0 - std::exp(-1.0 / (0.00015 * osRate)));   // ~0.15ms GR smoothing
    const float fbCoeff = static_cast<float>(1.0 - std::exp(-1.0 / (0.00010 * osRate)));   // ~0.10ms control smoothing

    for (int i = 0; i < upCount; ++i) {
        float l = upL[i];
        float r = upR[i];

        const float vc = std::clamp(fbCtrl_, 0.0f, 0.99f);
        const float vcEff = std::clamp(vc + allButtonsBias * (0.5f + 0.5f * vc), 0.0f, 0.99f);
        l = fetL_.processSample(l, vcEff) * restCompL;
        r = fetR_.processSample(r, vcEff) * restCompR;
        const float appliedGain = fetL_.lastGain() * restCompL;
        gainSum += appliedGain * appliedGain;

        // True 1176 feedback tap: post-FET (post-GR) sidechain, filtered at OS rate.
        // External bus replaces the feedback tap with the base-rate filtered signal.
        float scL = l;
        float scR = r;
        scFilterOs_.processSample(scL, scR);
        if (externalSc) {
            const int bi = std::min(n - 1, i / osf);
            scL = scL_[static_cast<size_t>(bi)];
            scR = scR_[static_cast<size_t>(bi)];
        }
        const float detDb = detector_.processSample(scL, scR, dc);
        const float targetGr = GainComputer::computeGrDb(detDb, fixedThreshold, ratio, knee);
        grDb_ += (targetGr - grDb_) * grCoeff;
        if (servo_) {
            // Servo mode: invert the FET curve so the applied gain tracks the requested
            // GR exactly. The FET curve then shapes tone/HD, not loop gain.
            const float targetGain = dbToLinear(-grDb_ * controlScale);
            const float fetGain = std::clamp(targetGain / std::max(1.0e-6f, restCompL), 1.0e-4f, 1.0f);
            const float vcTarget = fetL_.controlForGain(fetGain);
            fbCtrl_ += (vcTarget - fbCtrl_) * fbCoeff;
        } else {
            // vc->GR mapping (model-fit): grSpanDb maps to full FET control range, scaled by
            // the ratio-dependent control mapping. Calibrate fet.*, fet.grSpanDb and
            // fet.ratioExp against measured transfer curves for revision accuracy.
            const float grNorm = std::clamp(grDb_ / std::max(1.0f, grSpanDb_) * controlScale, 0.0f, 0.99f);
            fbCtrl_ += (grNorm - fbCtrl_) * fbCoeff;
        }

        if (params_.saturationEnabled && params_.saturationPct > 0.0f) {
            l = satL_.processSample(l);
            r = satR_.processSample(r);
        }

        upL[i] = flushDenormal(l);
        upR[i] = flushDenormal(r);
    }

    os_.downsample(0, upL, upCount, procBuf_[0].data());
    os_.downsample(1, upR, upCount, procBuf_[1].data());

    const float meanGain = std::sqrt(gainSum / static_cast<float>(std::max(1, upCount)));
    const float meterGrDb = -linearToDb(std::max(1.0e-6f, meanGain));

    const float autoGainDb = GainComputer::calculateAutoGainDb(params_, supercomp::dsp::defaultModelSpec(id()).usesInputAsThreshold, grDb_);
    const float autoGainLin = dbToLinear(autoGainDb);

    float outPeak = 0.0f;
    for (int i = 0; i < n; ++i) {
        const float outGain = outputSmooth_.next() * autoGainLin;
        const float mix = mixSmooth_.next();
        const float dryL = delayDry(0, dryBuf_[0][static_cast<size_t>(i)]);
        const float dryR = delayDry(1, dryBuf_[1][static_cast<size_t>(i)]);
        const float wetL = procBuf_[0][static_cast<size_t>(i)] * outGain;
        const float wetR = procBuf_[1][static_cast<size_t>(i)] * outGain;
        const float oL = flushDenormal(dryL * (1.0f - mix) + wetL * mix);
        const float oR = flushDenormal(dryR * (1.0f - mix) + wetR * mix);
        ctx.channels[0][i] = oL;
        if (chs > 1) ctx.channels[1][i] = oR;
        outPeak = std::max(outPeak, std::max(std::abs(oL), std::abs(oR)));
    }

    meters.inputDbL = meters.inputDbR = linearToDb(inPeak);
    meters.outputDbL = meters.outputDbR = linearToDb(outPeak);
    meters.gainReductionDb = std::max(0.0f, meterGrDb);
    meters.autoGainDb = autoGainDb;
    meters.sidechainLevelDb = detector_.envelopeDb();
}

} // namespace supercomp::dsp
