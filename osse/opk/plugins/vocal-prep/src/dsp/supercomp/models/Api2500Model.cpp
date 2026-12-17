#include "Api2500Model.h"
#include "ModelRegistry.h"
#include "../core/Decibels.h"
#include "../core/DenormalGuard.h"
#include "../dynamics/GainComputer.h"
#include "../calibration/CalibrationSchema.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <string>

namespace supercomp::dsp {

namespace {
ShortString<16> lowerAscii(std::string_view s) { return lowerAsciiShort<16>(s); }
} // namespace

void Api2500Model::prepare(const ProcessSpec& spec) {
    spec_ = spec;
    os_.prepare(spec, params_.oversampling);
    const double osRate = spec.sampleRate * std::max(1, os_.factor());
    detector_.prepare(osRate);
    scFilter_.prepare(spec.sampleRate, spec.maximumBlockSize);
    fbScFilter_.prepare(osRate, spec.maximumBlockSize);
    lookahead_.prepare(spec.sampleRate, spec.maximumBlockSize, spec.numChannels, 10.0f);
    inputSmooth_.prepare(spec.sampleRate, 10.0f);
    outputSmooth_.prepare(spec.sampleRate, 10.0f);
    mixSmooth_.prepare(spec.sampleRate, 10.0f);
    vcaL_.prepare(osRate); vcaR_.prepare(osRate);
    satL_.prepare(osRate); satR_.prepare(osRate);

    const int maxN = std::max(1, spec.maximumBlockSize);
    constexpr int kMaxOsLatencySamples = OversamplingManager::kMaxLatencySamples;
    const int maxLookahead = static_cast<int>(std::ceil(0.010 * spec.sampleRate));
    const int maxDryDelay = std::max(1, kMaxOsLatencySamples + maxLookahead);
    for (int c = 0; c < 2; ++c) {
        dryBuf_[c].assign(static_cast<size_t>(maxN), 0.0f);
        procBuf_[c].assign(static_cast<size_t>(maxN), 0.0f);
        wetBase_[c].assign(static_cast<size_t>(maxN), 0.0f);
        dryDelay_[c].assign(static_cast<size_t>(maxDryDelay), 0.0f);
        dryDelayPos_[c] = 0;
    }
    scL_.assign(static_cast<size_t>(maxN), 0.0f);
    scR_.assign(static_cast<size_t>(maxN), 0.0f);
    reset();
}

void Api2500Model::reset() {
    detector_.reset(); scFilter_.reset(); fbScFilter_.reset(); lookahead_.reset();
    vcaL_.reset(); vcaR_.reset(); satL_.reset(); satR_.reset(); os_.reset();
    grDb_ = 0.0f;
    fbTapL_ = fbTapR_ = 0.0f;
    thrustLpL_ = thrustLpR_ = thrustHpL_ = thrustHpR_ = 0.0f;
    inputSmooth_.reset(dbToLinear(params_.inputGainDb));
    outputSmooth_.reset(dbToLinear(params_.bypass ? 0.0f : params_.outputGainDb));
    mixSmooth_.reset(params_.mixPct / 100.0f);
    for (int c = 0; c < 2; ++c) { std::fill(dryDelay_[c].begin(), dryDelay_[c].end(), 0.0f); dryDelayPos_[c] = 0; }
}

void Api2500Model::setCalibration(const CalibrationProfile& profile) {
    cal_ = profile;
    CalibrationSchema::applyDefaults(cal_);
    CalibrationSchema::clampToSchema(cal_);
    vcaL_.setCalibration(cal_); vcaR_.setCalibration(cal_);
    satL_.setCalibration(cal_); satR_.setCalibration(cal_);
}

void Api2500Model::updateParameters(const ModelParams& params) {
    params_ = params;
    const auto mode = lowerAscii(params_.modeSwitch.view());
    const auto sec = lowerAscii(params_.secondarySwitch.view());
    const std::string_view modeSv = mode.view();
    const std::string_view secSv = sec.view();
    // Type switch: OLD/FB selects the feedback tap. It lives on the secondary
    // switch in the shipped UI ("OLD SOFT") and on the mode switch in tests,
    // so both tokens are parsed; an explicit "new" always wins.
    const bool oldToken = modeSv.find("old") != std::string_view::npos ||
                          secSv.find("old") != std::string_view::npos ||
                          modeSv.find("fb") != std::string_view::npos ||
                          secSv.find("fb") != std::string_view::npos ||
                          modeSv.find("feedback") != std::string_view::npos ||
                          secSv.find("feedback") != std::string_view::npos;
    const bool newToken = modeSv.find("new") != std::string_view::npos ||
                          secSv.find("new") != std::string_view::npos;
    cachedFeedback_ = oldToken && !newToken;
    // Knee shape: hard/med/soft via secondary switch or knee param. HARD is a
    // true hard knee (no transition width); SOFT widens the same knee control.
    if (secSv.find("hard") != std::string_view::npos) cachedKneeMult_ = 0.0f;
    else if (secSv.find("soft") != std::string_view::npos) cachedKneeMult_ = 1.5f;
    else cachedKneeMult_ = 1.0f;

    // Thrust contour amount by mode (Norm/Med/Loud), calibrated per model.
    const float prevThrust = cachedThrustAmount_;
    if (params_.sidechain.detectorMode == ScDetectorMode::Thrust) {
        auto calOr = [this](const char* key, float fallback) {
            const auto it = cal_.detector.find(key);
            return it != cal_.detector.end() ? it->second : fallback;
        };
        if (modeSv.find("norm") != std::string_view::npos) cachedThrustAmount_ = calOr("thrustNorm", 0.0f);
        else if (modeSv.find("loud") != std::string_view::npos) cachedThrustAmount_ = calOr("thrustLoud", 1.0f);
        else cachedThrustAmount_ = calOr("thrustMed", 0.5f);
        cachedThrustAmount_ = std::clamp(cachedThrustAmount_, 0.0f, 1.0f);
    } else {
        cachedThrustAmount_ = -1.0f;
    }
    if (cachedThrustAmount_ < 0.0f || prevThrust != cachedThrustAmount_) {
        thrustLpL_ = thrustLpR_ = thrustHpL_ = thrustHpR_ = 0.0f;
    }

    inputSmooth_.setTarget(dbToLinear(params_.inputGainDb));
    outputSmooth_.setTarget(dbToLinear(params_.bypass ? 0.0f : params_.outputGainDb));
    mixSmooth_.setTarget(std::clamp(params_.mixPct / 100.0f, 0.0f, 1.0f));
    scFilter_.update(params_.sidechain);
    fbScFilter_.update(params_.sidechain);
    lookahead_.setLookaheadMs(params_.sidechain.lookaheadMs);
    satL_.setMode(params_.saturationMode); satR_.setMode(params_.saturationMode);

    TransformerSaturator::Params sp;
    // 2520 discrete op-amp: adds drive and its own harmonic signature on top of
    // the 2510 output transformer. `opampDrive` is a shipped calibration key.
    const float opampDrive = cal_.color.count("opampDrive") ? std::clamp(cal_.color.at("opampDrive"), 0.0f, 2.0f) : 0.15f;
    sp.drive = (1.0f + std::clamp(params_.saturationPct, 0.0f, 100.0f) * 0.035f) * (1.0f + opampDrive * 0.6f);
    sp.even = (cal_.color.count("xfmr.even") ? cal_.color.at("xfmr.even") : 0.03f) + opampDrive * 0.10f;
    sp.odd  = (cal_.color.count("xfmr.odd")  ? cal_.color.at("xfmr.odd")  : 0.07f) + opampDrive * 0.18f;
    sp.lfMemory = cal_.color.count("xfmr.lfMemory") ? cal_.color.at("xfmr.lfMemory") : 0.015f;
    sp.hfTiltDbPerOct = cal_.color.count("xfmr.hfTiltDbPerOct") ? cal_.color.at("xfmr.hfTiltDbPerOct") : 0.0f;
    sp.outputTrim = cal_.color.count("xfmr.outputTrim") ? cal_.color.at("xfmr.outputTrim") : 1.0f;
    satL_.setParams(sp); satR_.setParams(sp);

    if (os_.mode() != params_.oversampling) {
        os_.setMode(params_.oversampling);
        const double osRate = spec_.sampleRate * std::max(1, os_.factor());
        detector_.prepare(osRate);
        fbScFilter_.prepare(osRate, spec_.maximumBlockSize);
        vcaL_.prepare(osRate); vcaR_.prepare(osRate);
        satL_.prepare(osRate); satR_.prepare(osRate);
        vcaL_.setCalibration(cal_); vcaR_.setCalibration(cal_);
        satL_.setCalibration(cal_); satR_.setCalibration(cal_);
        satL_.setParams(sp); satR_.setParams(sp);
        grDb_ = 0.0f;
        for (int c = 0; c < 2; ++c) { std::fill(dryDelay_[c].begin(), dryDelay_[c].end(), 0.0f); dryDelayPos_[c] = 0; }
    }
}

float Api2500Model::delayDry(int ch, float x) noexcept {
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

void Api2500Model::process(ProcessContext& ctx, MeteringFrame& meters) {
    DenormalGuard guard;
    if (ctx.numSamples <= 0 || ctx.numChannels <= 0 || ctx.channels == nullptr) return;
    if (params_.bypass) {
        float peak = 0.0f;
        for (int c = 0; c < ctx.numChannels; ++c)
            for (int i = 0; i < ctx.numSamples; ++i) peak = std::max(peak, std::abs(ctx.channels[c][i]));
        meters.inputDbL = meters.inputDbR = linearToDb(peak);
        meters.outputDbL = meters.outputDbR = meters.inputDbL;
        meters.gainReductionDb = 0.0f; meters.autoGainDb = 0.0f;
        // Keep the latency-compensation delay running while bypassed so host PDC stays valid.
        for (int i = 0; i < ctx.numSamples; ++i) {
            ctx.channels[0][i] = delayDry(0, ctx.channels[0][i]);
            if (ctx.numChannels > 1) ctx.channels[1][i] = delayDry(1, ctx.channels[1][i]);
        }
        grDb_ = 0.0f;
        return;
    }
    const int maxN = static_cast<int>(dryBuf_[0].size());
    if (maxN <= 0) return;
    if (ctx.numSamples <= maxN) { processBlockStereo(ctx, meters); return; }
    const int chs = std::min(ctx.numChannels, 2);
    std::array<float*, 2> subCh{{nullptr, nullptr}};
    std::array<const float*, 2> subSc{{nullptr, nullptr}};
    for (int pos = 0; pos < ctx.numSamples; pos += maxN) {
        const int n = std::min(maxN, ctx.numSamples - pos);
        for (int c = 0; c < chs; ++c) subCh[static_cast<size_t>(c)] = ctx.channels[c] + pos;
        const float* const* scPtr = nullptr;
        if (ctx.sidechain != nullptr) { for (int c = 0; c < chs; ++c) subSc[static_cast<size_t>(c)] = ctx.sidechain[c] + pos; scPtr = subSc.data(); }
        ProcessContext sub{ subCh.data(), scPtr, ctx.numChannels, n, ctx.sampleRate, ctx.bypassed };
        processBlockStereo(sub, meters);
    }
}

void Api2500Model::processBlockStereo(ProcessContext& ctx, MeteringFrame& meters) {
    const int n = ctx.numSamples;
    const int chs = std::min(ctx.numChannels, 2);
    const bool externalSc = externalSidechainActive(params_, ctx);
    for (int c = 0; c < chs; ++c) {
        if (static_cast<int>(dryBuf_[c].size()) < n) return;
        if (static_cast<int>(procBuf_[c].size()) < n) return;
        if (static_cast<int>(wetBase_[c].size()) < n) return;
    }

    float inPeak = 0.0f;
    for (int i = 0; i < n; ++i) {
        const float inGain = inputSmooth_.next();
        const float l = ctx.channels[0][i];
        const float r = chs > 1 ? ctx.channels[1][i] : l;
        dryBuf_[0][static_cast<size_t>(i)] = l; dryBuf_[1][static_cast<size_t>(i)] = r;
        wetBase_[0][static_cast<size_t>(i)] = l * inGain; wetBase_[1][static_cast<size_t>(i)] = r * inGain;
        inPeak = std::max(inPeak, std::max(std::abs(wetBase_[0][static_cast<size_t>(i)]), std::abs(wetBase_[1][static_cast<size_t>(i)])));
    }

    if (static_cast<int>(scL_.size()) < n) return;
    scFilter_.update(params_.sidechain);
    fbScFilter_.update(params_.sidechain);
    lookahead_.setLookaheadMs(params_.sidechain.lookaheadMs);
    if (externalSc) {
        copyExternalSidechain(ctx, chs, scL_.data(), scR_.data(), n);
    } else {
        for (int i = 0; i < n; ++i) { scL_[static_cast<size_t>(i)] = wetBase_[0][static_cast<size_t>(i)]; scR_[static_cast<size_t>(i)] = wetBase_[1][static_cast<size_t>(i)]; }
    }
    scFilter_.processBlock(scL_.data(), scR_.data(), n);
    if (params_.sidechain.listen && !params_.bypass) {
        float pk = 0.0f;
        for (int i = 0; i < n; ++i) {
            const float l = scL_[static_cast<size_t>(i)], r = scR_[static_cast<size_t>(i)];
            ctx.channels[0][i] = l; if (chs > 1) ctx.channels[1][i] = r;
            pk = std::max(pk, std::max(std::abs(l), std::abs(r)));
        }
        lookahead_.processBlock(ctx.channels, ctx.numChannels, n);
        meters.inputDbL = meters.inputDbR = linearToDb(pk);
        meters.outputDbL = meters.outputDbR = meters.inputDbL;
        meters.gainReductionDb = 0.0f; meters.autoGainDb = 0.0f;
        meters.sidechainLevelDb = detector_.envelopeDb();
        return;
    }

    DetectorConfig dc{};
    // The Thrust contour is applied by the model (below), so the shared
    // detector always runs its RMS law here.
    dc.mode = ScDetectorMode::Rms;
    dc.attackMs = std::max(0.1f, params_.attackMs);
    dc.releaseMs = std::max(1.0f, params_.releaseMs);
    dc.stereoLinkPct = params_.sidechain.stereoLinkPct;
    dc.msBalancePct = params_.sidechain.msBalancePct;
    {
        const auto it = cal_.detector.find("rmsWindowMs");
        dc.rmsWindowMs = std::clamp(it != cal_.detector.end() ? it->second : 10.0f, 1.0f, 200.0f);
    }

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

    const float ratio = std::max(1.0f, params_.ratio);
    const float knee = std::max(0.0f, params_.kneeDb) * cachedKneeMult_;
    const int osf = std::max(1, os_.factor());
    const double osRate = spec_.sampleRate * osf;
    const float attCoeff = static_cast<float>(1.0 - std::exp(-1.0 / (std::max(0.1f, dc.attackMs) * 0.001 * osRate)));
    const float relCoeff = static_cast<float>(1.0 - std::exp(-1.0 / (std::max(1.0f, dc.releaseMs) * 0.001 * osRate)));

    // Thrust loudness contour at the oversampled rate. The published response
    // is the inverse of the pink-noise curve: about -15 dB at 20 Hz rising to
    // +15 dB at 20 kHz in LOUD, with MED flattening the midrange. A low shelf
    // plus high shelf reproduces that tilt while staying flat around 1 kHz.
    const bool thrustOn = cachedThrustAmount_ >= 0.0f;
    const float tAmt = thrustOn ? cachedThrustAmount_ : 0.0f;
    const float thrustLpA = static_cast<float>(std::exp(-2.0 * 3.14159265358979323846 * 200.0 / osRate));
    const float thrustHpA = static_cast<float>(std::exp(-2.0 * 3.14159265358979323846 * 3000.0 / osRate));
    const float thrustLowGain = dbToLinear(-(2.0f + 13.0f * tAmt));
    const float thrustHighGain = dbToLinear(0.5f + 13.5f * tAmt);
    // Ratio-dependent knee: the 2500 knee tightens as the ratio rises.
    const float ratioNorm = std::clamp((ratio - 1.0f) / 19.0f, 0.0f, 1.0f);
    const float kneeEff = knee * (1.0f - 0.30f * ratioNorm);

    for (int i = 0; i < upCount; ++i) {
        float l = upL[i], r = upR[i];
        const int bi = std::min(n - 1, i / osf);
        // New/FF taps the sidechain-filtered input; Old/FB taps the VCA output
        // (one sample delayed, forming the real feedback loop).
        float detL = cachedFeedback_ ? fbTapL_ : scL_[static_cast<size_t>(bi)];
        float detR = cachedFeedback_ ? fbTapR_ : scR_[static_cast<size_t>(bi)];
        // In feedback mode the sidechain filter lives in the feedback path.
        if (cachedFeedback_) fbScFilter_.processSample(detL, detR);
        // External bus replaces either detector tap with the base-rate filtered signal.
        if (externalSc) {
            detL = scL_[static_cast<size_t>(bi)];
            detR = scR_[static_cast<size_t>(bi)];
        }
        if (thrustOn) {
            thrustLpL_ += (1.0f - thrustLpA) * (detL - thrustLpL_);
            thrustLpR_ += (1.0f - thrustLpA) * (detR - thrustLpR_);
            thrustHpL_ += (1.0f - thrustHpA) * (detL - thrustHpL_);
            thrustHpR_ += (1.0f - thrustHpA) * (detR - thrustHpR_);
            detL = detL + (thrustLowGain - 1.0f) * thrustLpL_ + (thrustHighGain - 1.0f) * (detL - thrustHpL_);
            detR = detR + (thrustLowGain - 1.0f) * thrustLpR_ + (thrustHighGain - 1.0f) * (detR - thrustHpR_);
        }
        const float detDb = detector_.processSample(detL, detR, dc);
        const float targetGr = GainComputer::computeGrDb(detDb, params_.thresholdDb, ratio, kneeEff);
        grDb_ += (targetGr - grDb_) * (targetGr > grDb_ ? attCoeff : relCoeff);

        l = vcaL_.processSample(l, grDb_);
        r = vcaR_.processSample(r, grDb_);
        fbTapL_ = l; fbTapR_ = r;
        if (params_.saturationEnabled && params_.saturationPct > 0.0f) { l = satL_.processSample(l); r = satR_.processSample(r); }
        upL[i] = flushDenormal(l); upR[i] = flushDenormal(r);
    }

    os_.downsample(0, upL, upCount, procBuf_[0].data());
    os_.downsample(1, upR, upCount, procBuf_[1].data());

    const float autoGainDb = GainComputer::calculateAutoGainDb(params_, defaultModelSpec(id()).usesInputAsThreshold, grDb_);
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
        ctx.channels[0][i] = oL; if (chs > 1) ctx.channels[1][i] = oR;
        outPeak = std::max(outPeak, std::max(std::abs(oL), std::abs(oR)));
    }

    meters.inputDbL = meters.inputDbR = linearToDb(inPeak);
    meters.outputDbL = meters.outputDbR = linearToDb(outPeak);
    meters.gainReductionDb = std::max(0.0f, grDb_);
    meters.autoGainDb = autoGainDb;
    meters.sidechainLevelDb = detector_.envelopeDb();
}

} // namespace supercomp::dsp
