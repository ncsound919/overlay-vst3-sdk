#include "SslGBusModel.h"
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
// Soft-knee excess level: 0 below the knee, equal to x above it, quadratic inside.
float kneeExcess(float levelDb, float thresholdDb, float kneeDb) noexcept {
    const float x = levelDb - thresholdDb;
    const float k = std::max(0.0f, kneeDb);
    const float half = k * 0.5f;
    if (k <= 0.0f || x <= -half) return x;
    if (x >= half) return x;
    const float diff = x + half;
    return diff * diff / (2.0f * k);
}

float snapStepped(float value, const std::initializer_list<float>& steps) {
    float best = *steps.begin();
    float bestD = std::abs(value - best);
    for (float s : steps) {
        const float d = std::abs(value - s);
        if (d < bestD) { bestD = d; best = s; }
    }
    return best;
}
ShortString<16> lowerAscii(std::string_view s) { return lowerAsciiShort<16>(s); }
} // namespace

void SslGBusModel::prepare(const ProcessSpec& spec) {
    spec_ = spec;
    os_.prepare(spec, params_.oversampling);
    scFilter_.prepare(spec.sampleRate, spec.maximumBlockSize);
    lookahead_.prepare(spec.sampleRate, spec.maximumBlockSize, spec.numChannels, 10.0f);
    inputSmooth_.prepare(spec.sampleRate, 10.0f);
    outputSmooth_.prepare(spec.sampleRate, 10.0f);
    mixSmooth_.prepare(spec.sampleRate, 10.0f);
    const double osRate = spec.sampleRate * std::max(1, os_.factor());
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

void SslGBusModel::reset() {
    scFilter_.reset(); lookahead_.reset();
    vcaL_.reset(); vcaR_.reset(); satL_.reset(); satR_.reset(); os_.reset();
    grDb_ = 0.0f; grFast_ = 0.0f; grSlow_ = 0.0f;
    rectEnv_ = 0.0f; lastRectDb_ = -100.0f; scVcaDb_ = 0.0f;
    inputSmooth_.reset(dbToLinear(params_.inputGainDb));
    outputSmooth_.reset(dbToLinear(params_.bypass ? 0.0f : params_.outputGainDb));
    mixSmooth_.reset(params_.mixPct / 100.0f);
    for (int c = 0; c < 2; ++c) { std::fill(dryDelay_[c].begin(), dryDelay_[c].end(), 0.0f); dryDelayPos_[c] = 0; }
}

void SslGBusModel::setCalibration(const CalibrationProfile& profile) {
    cal_ = profile;
    CalibrationSchema::applyDefaults(cal_);
    CalibrationSchema::clampToSchema(cal_);
    vcaL_.setCalibration(cal_); vcaR_.setCalibration(cal_);
    satL_.setCalibration(cal_); satR_.setCalibration(cal_);
    auto itF = cal_.detector.find("autoReleaseFastMs");
    auto itS = cal_.detector.find("autoReleaseSlowMs");
    auto itSA = cal_.detector.find("autoReleaseSlowAttackMs");
    auto itLk = cal_.detector.find("autoReleaseFastLeak");
    autoRelFastMs_ = std::max(1.0f, itF != cal_.detector.end() ? itF->second : 100.0f);
    autoRelSlowMs_ = std::max(autoRelFastMs_, itS != cal_.detector.end() ? itS->second : 1200.0f);
    autoRelSlowAttackMs_ = std::max(10.0f, itSA != cal_.detector.end() ? itSA->second : 400.0f);
    autoRelFastLeak_ = std::max(0.0f, itLk != cal_.detector.end() ? itLk->second : 4.0f);
    auto itTh = cal_.detector.find("thresholdOffsetDb");
    auto itKn = cal_.detector.find("kneeOffsetDb");
    thresholdOffsetDb_ = itTh != cal_.detector.end() ? itTh->second : 0.0f;
    kneeOffsetDb_ = itKn != cal_.detector.end() ? itKn->second : 0.0f;
}

void SslGBusModel::updateParameters(const ModelParams& params) {
    params_ = params;
    char modeBuf[32]{};
    const auto ms = params_.modeSwitch.view();
    const auto ss = params_.secondarySwitch.view();
    const size_t a = std::min(ms.size(), size_t{15});
    const size_t b = std::min(ss.size(), size_t{15});
    for (size_t i = 0; i < a; ++i) modeBuf[i] = ms[i];
    modeBuf[a] = ' ';
    for (size_t i = 0; i < b; ++i) modeBuf[a + 1 + i] = ss[i];
    const auto mode = lowerAscii(std::string_view(modeBuf, a + 1 + b));
    cachedAutoRelease_ = (mode.view().find("auto") != std::string_view::npos);
    // The ratio bank is a stepped switch on the hardware; its token is authoritative.
    modeRatio_ = 0.0f;
    if (mode.view().find("2:1") != std::string_view::npos) modeRatio_ = 2.0f;
    else if (mode.view().find("4:1") != std::string_view::npos) modeRatio_ = 4.0f;
    else if (mode.view().find("10:1") != std::string_view::npos) modeRatio_ = 10.0f;
    inputSmooth_.setTarget(dbToLinear(params_.inputGainDb));
    outputSmooth_.setTarget(dbToLinear(params_.bypass ? 0.0f : params_.outputGainDb));
    mixSmooth_.setTarget(std::clamp(params_.mixPct / 100.0f, 0.0f, 1.0f));
    scFilter_.update(params_.sidechain);
    lookahead_.setLookaheadMs(params_.sidechain.lookaheadMs);
    satL_.setMode(params_.saturationMode); satR_.setMode(params_.saturationMode);

    TransformerSaturator::Params sp;
    sp.drive = 1.0f + std::clamp(params_.saturationPct, 0.0f, 100.0f) * 0.03f;
    sp.even = cal_.color.count("xfmr.even") ? cal_.color.at("xfmr.even") : 0.02f;
    sp.odd  = cal_.color.count("xfmr.odd")  ? cal_.color.at("xfmr.odd")  : 0.04f;
    sp.lfMemory = cal_.color.count("xfmr.lfMemory") ? cal_.color.at("xfmr.lfMemory") : 0.01f;
    sp.hfTiltDbPerOct = cal_.color.count("xfmr.hfTiltDbPerOct") ? cal_.color.at("xfmr.hfTiltDbPerOct") : 0.0f;
    sp.outputTrim = cal_.color.count("xfmr.outputTrim") ? cal_.color.at("xfmr.outputTrim") : 1.0f;
    satL_.setParams(sp); satR_.setParams(sp);

    if (os_.mode() != params_.oversampling) {
        os_.setMode(params_.oversampling);
        const double osRate = spec_.sampleRate * std::max(1, os_.factor());
        vcaL_.prepare(osRate); vcaR_.prepare(osRate);
        satL_.prepare(osRate); satR_.prepare(osRate);
        vcaL_.setCalibration(cal_); vcaR_.setCalibration(cal_);
        satL_.setCalibration(cal_); satR_.setCalibration(cal_);
        satL_.setParams(sp); satR_.setParams(sp);
        grDb_ = 0.0f; grFast_ = 0.0f; grSlow_ = 0.0f;
        rectEnv_ = 0.0f; lastRectDb_ = -100.0f; scVcaDb_ = 0.0f;
        for (int c = 0; c < 2; ++c) { std::fill(dryDelay_[c].begin(), dryDelay_[c].end(), 0.0f); dryDelayPos_[c] = 0; }
    }
}

float SslGBusModel::delayDry(int ch, float x) noexcept {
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

void SslGBusModel::process(ProcessContext& ctx, MeteringFrame& meters) {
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
        grDb_ = 0.0f; grFast_ = 0.0f; grSlow_ = 0.0f;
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

void SslGBusModel::processBlockStereo(ProcessContext& ctx, MeteringFrame& meters) {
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
        meters.sidechainLevelDb = lastRectDb_;
        return;
    }

    // SSL stepped attack/release + 2/4/10 ratios.
    const float attackMs = snapStepped(params_.attackMs, {0.1f, 0.3f, 1.0f, 3.0f, 10.0f, 30.0f});
    const float releaseMs = cachedAutoRelease_ ? 100.0f : snapStepped(params_.releaseMs, {100.0f, 300.0f, 600.0f, 1200.0f});
    const float ratio = snapStepped(std::max(1.0f, modeRatio_ > 0.0f ? modeRatio_ : params_.ratio),
                                   {2.0f, 4.0f, 10.0f});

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

    const int osf = std::max(1, os_.factor());
    const double osRate = spec_.sampleRate * osf;
    const float attCoeff = static_cast<float>(1.0 - std::exp(-1.0 / (std::max(0.1f, attackMs) * 0.001 * osRate)));
    const float fastRelMs = std::max(1.0f, autoRelFastMs_);
    const float slowRelMs = std::max(fastRelMs + 1.0f, autoRelSlowMs_);
    const float fastRelCoeff = static_cast<float>(1.0 - std::exp(-1.0 / (fastRelMs * 0.001 * osRate)));
    const float slowAttCoeff = static_cast<float>(1.0 - std::exp(-1.0 / (std::max(10.0f, autoRelSlowAttackMs_) * 0.001 * osRate)));
    const float slowRelCoeff = static_cast<float>(1.0 - std::exp(-1.0 / (slowRelMs * 0.001 * osRate)));

    // Documented SSL sidechain: full-wave rectifier -> sidechain VCA (threshold)
    // -> ratio stage -> attack/release timing -> main VCA.
    const float effThreshold = params_.thresholdDb + thresholdOffsetDb_;
    const float effKnee = std::max(0.0f, params_.kneeDb + kneeOffsetDb_);
    const float ratioStage = 1.0f - 1.0f / std::max(1.0f, ratio);
    const float rectCoeff = static_cast<float>(1.0 - std::exp(-1.0 / (0.002 * osRate)));
    const float scVcaCoeff = static_cast<float>(1.0 - std::exp(-1.0 / (0.0002 * osRate)));
    const float link = std::clamp(params_.sidechain.stereoLinkPct / 100.0f, 0.0f, 1.0f);
    const float msOffsetDb = (std::clamp(params_.sidechain.msBalancePct, -100.0f, 100.0f) / 100.0f) * 0.15f * 4.0f;

    for (int i = 0; i < upCount; ++i) {
        float l = upL[i], r = upR[i];
        const int bi = std::min(n - 1, i / osf);
        const float absL = std::abs(scL_[static_cast<size_t>(bi)]);
        const float absR = std::abs(scR_[static_cast<size_t>(bi)]);
        const float rectIn = std::max(absL, absR) * link + 0.5f * (absL + absR) * (1.0f - link);
        rectEnv_ += (rectIn - rectEnv_) * rectCoeff;
        lastRectDb_ = linearToDb(std::max(rectEnv_, 1.0e-6f)) + msOffsetDb;
        const float excess = kneeExcess(lastRectDb_, effThreshold, effKnee);
        const float scTargetDb = -std::clamp(excess, 0.0f, 40.0f);
        scVcaDb_ += (scTargetDb - scVcaDb_) * scVcaCoeff;
        const float targetGr = -scVcaDb_ * ratioStage;

        if (cachedAutoRelease_) {
            // Two-stage auto-release (SSL-style): fast path recovers quickly after transients,
            // slow path charges with separate slow attack and releases slowly on sustained program.
            const float slowProg = std::clamp(grSlow_ / 10.0f, 0.0f, 1.0f);
            // Limit fast-path build-up when slow program hasn't engaged (auto-release breathing).
            // Detector already provides attack smoothing; fast path follows scaled target on attack.
            const float fastTarget = targetGr * (1.0f - (1.0f - slowProg) * std::clamp(autoRelFastLeak_ * 0.1f, 0.0f, 0.8f));
            grFast_ += (fastTarget - grFast_) * (fastTarget > grFast_ ? 1.0f : fastRelCoeff);
            grSlow_ += (targetGr - grSlow_) * (targetGr > grSlow_ ? slowAttCoeff : slowRelCoeff);
            grDb_ = std::max(grFast_, grSlow_);
        } else {
            const float relCoeff = static_cast<float>(1.0 - std::exp(-1.0 / (std::max(1.0f, releaseMs) * 0.001 * osRate)));
            grDb_ += (targetGr - grDb_) * (targetGr > grDb_ ? attCoeff : relCoeff);
        }

        l = vcaL_.processSample(l, grDb_);
        r = vcaR_.processSample(r, grDb_);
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
    meters.sidechainLevelDb = lastRectDb_;
}

} // namespace supercomp::dsp
