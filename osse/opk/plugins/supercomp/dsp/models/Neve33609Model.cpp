#include "Neve33609Model.h"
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
int resolveRecoveryMode(std::string_view secondarySwitch) {
    const auto m = lowerAscii(secondarySwitch);
    const std::string_view sv = m.view();
    if (sv.find("a2") != std::string_view::npos) return 2;
    if (sv.find("a1") != std::string_view::npos) return 1;
    return 0; // MAN/default
}
bool hasLimiter(std::string_view modeSwitch) {
    const auto m = lowerAscii(modeSwitch);
    const std::string_view sv = m.view();
    return sv.find("lim") != std::string_view::npos || sv.find("comp+lim") != std::string_view::npos || sv.find("comp/lim") != std::string_view::npos;
}
} // namespace

void Neve33609Model::prepare(const ProcessSpec& spec) {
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
    bridgeL_.prepare(osRate); bridgeR_.prepare(osRate);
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

void Neve33609Model::reset() {
    detector_.reset(); scFilter_.reset(); scFilterOs_.reset(); lookahead_.reset();
    bridgeL_.reset(); bridgeR_.reset(); satL_.reset(); satR_.reset(); os_.reset();
    grDb_ = 0.0f; grFastDb_ = 0.0f; grSlowDb_ = 0.0f; programState_ = 0.0f;
    limGrDb_ = 0.0f; fbCtrl_ = 0.0f;
    inputSmooth_.reset(dbToLinear(params_.inputGainDb));
    outputSmooth_.reset(dbToLinear(params_.bypass ? 0.0f : params_.outputGainDb));
    mixSmooth_.reset(params_.mixPct / 100.0f);
    for (int c = 0; c < 2; ++c) { std::fill(dryDelay_[c].begin(), dryDelay_[c].end(), 0.0f); dryDelayPos_[c] = 0; }
}

void Neve33609Model::setCalibration(const CalibrationProfile& profile) {
    cal_ = profile;
    CalibrationSchema::applyDefaults(cal_);
    CalibrationSchema::clampToSchema(cal_);
    bridgeL_.setCalibration(cal_); bridgeR_.setCalibration(cal_);
    satL_.setCalibration(cal_); satR_.setCalibration(cal_);
    auto getD = [&](const char* mapDet, float fb) {
        auto it = cal_.detector.find(mapDet);
        return it != cal_.detector.end() ? it->second : fb;
    };
    a1FastMs_ = std::max(1.0f, getD("recoveryA1FastMs", a1FastMs_));
    a1SlowMs_ = std::max(a1FastMs_, getD("recoveryA1SlowMs", a1SlowMs_));
    a2FastMs_ = std::max(1.0f, getD("recoveryA2FastMs", a2FastMs_));
    a2SlowMs_ = std::max(a2FastMs_, getD("recoveryA2SlowMs", a2SlowMs_));
    limThreshOffDb_ = std::clamp(getD("neveLimThreshOffDb", limThreshOffDb_), 0.0f, 30.0f);
    {
        auto it = cal_.gainElement.find("diode.spanDb");
        bridgeSpanDb_ = std::clamp(it != cal_.gainElement.end() ? it->second : bridgeSpanDb_, 6.0f, 60.0f);
    }
    auto itTh = cal_.detector.find("thresholdOffsetDb");
    auto itKn = cal_.detector.find("kneeOffsetDb");
    thresholdOffsetDb_ = itTh != cal_.detector.end() ? itTh->second : 0.0f;
    kneeOffsetDb_ = itKn != cal_.detector.end() ? itKn->second : 0.0f;
}

void Neve33609Model::updateParameters(const ModelParams& params) {
    params_ = params;
    bridgeL_.setQuality(params_.quality);
    bridgeR_.setQuality(params_.quality);
    cachedLimiter_ = hasLimiter(params_.modeSwitch);
    cachedRecoveryMode_ = resolveRecoveryMode(params_.secondarySwitch);
    inputSmooth_.setTarget(dbToLinear(params_.inputGainDb));
    outputSmooth_.setTarget(dbToLinear(params_.bypass ? 0.0f : params_.outputGainDb));
    mixSmooth_.setTarget(std::clamp(params_.mixPct / 100.0f, 0.0f, 1.0f));
    scFilter_.update(params_.sidechain);
    scFilterOs_.update(params_.sidechain);
    lookahead_.setLookaheadMs(params_.sidechain.lookaheadMs);
    satL_.setMode(params_.saturationMode); satR_.setMode(params_.saturationMode);

    TransformerSaturator::Params sp;
    sp.drive = 1.0f + std::clamp(params_.saturationPct, 0.0f, 100.0f) * 0.04f;
    sp.even = cal_.color.count("xfmr.even") ? cal_.color.at("xfmr.even") : 0.05f;
    sp.odd  = cal_.color.count("xfmr.odd")  ? cal_.color.at("xfmr.odd")  : 0.06f;
    sp.lfMemory = cal_.color.count("xfmr.lfMemory") ? cal_.color.at("xfmr.lfMemory") : 0.025f;
    sp.hfTiltDbPerOct = cal_.color.count("xfmr.hfTiltDbPerOct") ? cal_.color.at("xfmr.hfTiltDbPerOct") : 0.0f;
    sp.outputTrim = cal_.color.count("xfmr.outputTrim") ? cal_.color.at("xfmr.outputTrim") : 1.0f;
    satL_.setParams(sp); satR_.setParams(sp);

    if (os_.mode() != params_.oversampling) {
        os_.setMode(params_.oversampling);
        const double osRate = spec_.sampleRate * std::max(1, os_.factor());
        detector_.prepare(osRate);
        scFilterOs_.prepare(osRate, spec_.maximumBlockSize * std::max(1, os_.factor()));
        scFilterOs_.update(params_.sidechain);
        bridgeL_.prepare(osRate); bridgeR_.prepare(osRate);
        satL_.prepare(osRate); satR_.prepare(osRate);
        bridgeL_.setCalibration(cal_); bridgeR_.setCalibration(cal_);
        satL_.setCalibration(cal_); satR_.setCalibration(cal_);
        satL_.setParams(sp); satR_.setParams(sp);
        grDb_ = 0.0f; grFastDb_ = 0.0f; grSlowDb_ = 0.0f; programState_ = 0.0f;
        limGrDb_ = 0.0f; fbCtrl_ = 0.0f;
        for (int c = 0; c < 2; ++c) { std::fill(dryDelay_[c].begin(), dryDelay_[c].end(), 0.0f); dryDelayPos_[c] = 0; }
    }
}

float Neve33609Model::delayDry(int ch, float x) noexcept {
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

void Neve33609Model::process(ProcessContext& ctx, MeteringFrame& meters) {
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
        grDb_ = 0.0f; grFastDb_ = 0.0f; grSlowDb_ = 0.0f; programState_ = 0.0f;
        limGrDb_ = 0.0f; fbCtrl_ = 0.0f;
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

void Neve33609Model::processBlockStereo(ProcessContext& ctx, MeteringFrame& meters) {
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
        const float l = ctx.channels[0][i], r = chs > 1 ? ctx.channels[1][i] : l;
        dryBuf_[0][static_cast<size_t>(i)] = l; dryBuf_[1][static_cast<size_t>(i)] = r;
        wetBase_[0][static_cast<size_t>(i)] = l * inGain; wetBase_[1][static_cast<size_t>(i)] = r * inGain;
        inPeak = std::max(inPeak, std::max(std::abs(wetBase_[0][static_cast<size_t>(i)]), std::abs(wetBase_[1][static_cast<size_t>(i)])));
    }

    if (static_cast<int>(scL_.size()) < n) return;
    scFilter_.update(params_.sidechain);
    scFilterOs_.update(params_.sidechain);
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
    dc.mode = params_.sidechain.detectorMode;
    dc.attackMs = std::max(0.1f, params_.attackMs);
    dc.releaseMs = std::max(1.0f, params_.releaseMs);
    dc.stereoLinkPct = params_.sidechain.stereoLinkPct;
    dc.msBalancePct = params_.sidechain.msBalancePct;

    const int laSamples = lookahead_.latencySamples();
    if (laSamples > 0) {
        for (int i = 0; i < n; ++i) {
            wetBase_[0][static_cast<size_t>(i)] = lookahead_.pushSample(0, wetBase_[0][static_cast<size_t>(i)]);
            wetBase_[1][static_cast<size_t>(i)] = lookahead_.pushSample(1, wetBase_[1][static_cast<size_t>(i)]);
            lookahead_.advance();
        }
    }

    int upN = n; float* upL = os_.upsample(0, wetBase_[0].data(), n, upN);
    int upNr = n; float* upR = os_.upsample(1, wetBase_[1].data(), n, upNr);
    if (upL == nullptr || upR == nullptr) return;
    const int upCount = std::min(upN, upNr);

    const float ratio = std::max(1.0f, params_.ratio);
    const float knee = std::max(0.0f, params_.kneeDb);
    const int osf = std::max(1, os_.factor());
    const double osRate = spec_.sampleRate * osf;
    // Recovery: MAN uses release param; A1/A2 use explicit dual-recovery state machine.
    const float attCoeff = static_cast<float>(1.0 - std::exp(-1.0 / (std::max(0.1f, dc.attackMs) * 0.001 * osRate)));
    const float manRelCoeff = static_cast<float>(1.0 - std::exp(-1.0 / (std::max(1.0f, dc.releaseMs) * 0.001 * osRate)));
    const float a1Fast = static_cast<float>(1.0 - std::exp(-1.0 / (std::max(1.0f, a1FastMs_) * 0.001 * osRate)));
    const float a1Slow = static_cast<float>(1.0 - std::exp(-1.0 / (std::max(1.0f, a1SlowMs_) * 0.001 * osRate)));
    const float a2Fast = static_cast<float>(1.0 - std::exp(-1.0 / (std::max(1.0f, a2FastMs_) * 0.001 * osRate)));
    const float a2Slow = static_cast<float>(1.0 - std::exp(-1.0 / (std::max(1.0f, a2SlowMs_) * 0.001 * osRate)));
    // Program detector: rises slowly on sustained compression, falls faster on silence/transients.
    const float progRise = static_cast<float>(1.0 - std::exp(-1.0 / (0.300 * osRate)));
    const float progFall = static_cast<float>(1.0 - std::exp(-1.0 / (0.150 * osRate)));
    const float fbCoeff  = static_cast<float>(1.0 - std::exp(-1.0 / (0.0002 * osRate)));
    float gainSum = 0.0f;

    for (int i = 0; i < upCount; ++i) {
        float l = upL[i], r = upR[i];

        // Feedback control drives diode bridge current. The bridge attenuates
        // ~linearly in dB with log(ic), so make ic exponential in the control:
        // fbCtrl 0..1 then spans bridgeSpanDb of actual attenuation.
        const float restIc = std::max(1.0e-7f, bridgeL_.params().restIc);
        // The feedback loop's effective ratio is set by the element mapping slope:
        // with slope = ratio, the closed-loop law is exactly the requested ratio.
        const float control = std::clamp(fbCtrl_ * std::max(1.0f, params_.ratio), 0.0f, 1.0f);
        const float ic = restIc * std::pow(10.0f, control * bridgeSpanDb_ / 20.0f);
        l = bridgeL_.processSample(l, ic);
        r = bridgeR_.processSample(r, ic);
        const float bridgeGain = 0.5f * (bridgeL_.lastGain() + bridgeR_.lastGain());

        // Feedback tap: post-bridge, filtered at OS rate.
        // External bus replaces the feedback tap with the base-rate filtered signal.
        float scL = l, scR = r;
        scFilterOs_.processSample(scL, scR);
        if (externalSc) {
            const int bi = std::min(n - 1, i / osf);
            scL = scL_[static_cast<size_t>(bi)];
            scR = scR_[static_cast<size_t>(bi)];
        }
        const float detDb = detector_.processSample(scL, scR, dc);
        const float effThreshold = params_.thresholdDb + thresholdOffsetDb_;
        const float effKnee = std::max(0.0f, knee + kneeOffsetDb_);
        const float compGr = GainComputer::computeGrDb(detDb, effThreshold, ratio, effKnee);
        const float targetGr = compGr;
        // The limiter is a separate stage after the compressor / feedback loop.
        // Putting it inside the loop would self-cancel (the loop just re-levels).
        float limGain = 1.0f;
        if (cachedLimiter_) {
            const float limThresh = std::min(0.0f, effThreshold + limThreshOffDb_);
            // The feedback loop keeps the post-bridge level near the comp threshold,
            // so the limiter must see the pre-compressor level: detector + applied GR.
            const float preCompDb = detDb + grDb_;
            const float limGr = GainComputer::computeGrDb(preCompDb, limThresh, 20.0f, 1.0f);
            limGrDb_ += (limGr - limGrDb_) * (limGr > limGrDb_ ? attCoeff : manRelCoeff);
            limGain = dbToLinear(-limGrDb_);
        } else {
            limGrDb_ += (0.0f - limGrDb_) * manRelCoeff;
        }
        if (cachedRecoveryMode_ > 0) {
            const float fastRel = (cachedRecoveryMode_ == 1) ? a1Fast : a2Fast;
            const float slowRel = (cachedRecoveryMode_ == 1) ? a1Slow : a2Slow;
            if (targetGr > grFastDb_) grFastDb_ += (targetGr - grFastDb_) * attCoeff;
            else                      grFastDb_ += (targetGr - grFastDb_) * fastRel;
            if (targetGr > grSlowDb_) grSlowDb_ += (targetGr - grSlowDb_) * attCoeff;
            else                      grSlowDb_ += (targetGr - grSlowDb_) * slowRel;
            // Program dependency: sustained GR raises program state, selecting slower recovery.
            const float progTarget = targetGr > 0.5f ? 1.0f : 0.0f;
            programState_ += (progTarget - programState_) * (progTarget > programState_ ? progRise : progFall);
            grDb_ = grFastDb_ + (grSlowDb_ - grFastDb_) * std::clamp(programState_, 0.0f, 1.0f);
        } else {
            grDb_ += (targetGr - grDb_) * (targetGr > grDb_ ? attCoeff : manRelCoeff);
            grFastDb_ = grDb_; grSlowDb_ = grDb_; programState_ = 0.0f;
        }

        const float grNorm = std::clamp(grDb_ / 30.0f, 0.0f, 1.0f);
        fbCtrl_ += (grNorm - fbCtrl_) * fbCoeff;

        l *= limGain;
        r *= limGain;
        const float totalGain = bridgeGain * limGain;
        gainSum += totalGain * totalGain;
        if (params_.saturationEnabled && params_.saturationPct > 0.0f) { l = satL_.processSample(l); r = satR_.processSample(r); }
        upL[i] = flushDenormal(l); upR[i] = flushDenormal(r);
    }

    os_.downsample(0, upL, upCount, procBuf_[0].data());
    os_.downsample(1, upR, upCount, procBuf_[1].data());

    // The bridge has a fixed insertion loss. Compensate it after the feedback loop so the
    // loop keeps operating in the bridge's own domain while the plugin output is unity at rest.
    const float bridgeMakeup = 1.0f / std::max(1.0e-6f, bridgeL_.restGain());
    const float meterGrDb = -linearToDb(std::max(1.0e-6f,
        std::sqrt(gainSum / static_cast<float>(std::max(1, upCount))) * bridgeMakeup));
    const float autoGainDb = GainComputer::calculateAutoGainDb(params_, defaultModelSpec(id()).usesInputAsThreshold, grDb_);
    const float autoGainLin = dbToLinear(autoGainDb);
    float outPeak = 0.0f;
    for (int i = 0; i < n; ++i) {
        const float outGain = outputSmooth_.next() * autoGainLin;
        const float mix = mixSmooth_.next();
        const float dryL = delayDry(0, dryBuf_[0][static_cast<size_t>(i)]);
        const float dryR = delayDry(1, dryBuf_[1][static_cast<size_t>(i)]);
        const float wetL = procBuf_[0][static_cast<size_t>(i)] * outGain * bridgeMakeup;
        const float wetR = procBuf_[1][static_cast<size_t>(i)] * outGain * bridgeMakeup;
        const float oL = flushDenormal(dryL * (1.0f - mix) + wetL * mix);
        const float oR = flushDenormal(dryR * (1.0f - mix) + wetR * mix);
        ctx.channels[0][i] = oL; if (chs > 1) ctx.channels[1][i] = oR;
        outPeak = std::max(outPeak, std::max(std::abs(oL), std::abs(oR)));
    }

    meters.inputDbL = meters.inputDbR = linearToDb(inPeak);
    meters.outputDbL = meters.outputDbR = linearToDb(outPeak);
    meters.gainReductionDb = std::max(0.0f, meterGrDb);
    meters.autoGainDb = autoGainDb;
    meters.sidechainLevelDb = detector_.envelopeDb();
}

} // namespace supercomp::dsp






