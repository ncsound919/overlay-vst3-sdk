#include "La2aModel.h"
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
bool isLimitMode(std::string_view modeSwitch) {
    const auto m = lowerAsciiShort<16>(modeSwitch);
    return m.view().find("limit") != std::string_view::npos;
}
} // namespace

void La2aModel::prepare(const ProcessSpec& spec) {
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
    optoL_.prepare(osRate);
    optoR_.prepare(osRate);
    satL_.prepare(osRate);
    satR_.prepare(osRate);

    const int maxN = std::max(1, spec.maximumBlockSize);
    // Size dry delay for max OS latency (X4 = 12 base samples) so OS mode changes
    // never reallocate on the audio thread.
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
    grBuf_.assign(static_cast<size_t>(maxN), 0.0f);
    reset();
}

void La2aModel::reset() {
    detector_.reset(); scFilter_.reset(); scFilterOs_.reset(); lookahead_.reset();
    optoL_.reset(); optoR_.reset();
    satL_.reset(); satR_.reset();
    os_.reset();
    grDb_ = 0.0f;
    prevOptoGainL_ = prevOptoGainR_ = 1.0f;
    r37LpL_ = r37LpR_ = 0.0f;
    r37OsLpL_ = r37OsLpR_ = 0.0f;
    inputSmooth_.reset(dbToLinear(params_.inputGainDb));
    outputSmooth_.reset(dbToLinear(params_.bypass ? 0.0f : params_.outputGainDb));
    mixSmooth_.reset(params_.mixPct / 100.0f);
    for (int c = 0; c < 2; ++c) {
        std::fill(dryDelay_[c].begin(), dryDelay_[c].end(), 0.0f);
        dryDelayPos_[c] = 0;
    }
}

void La2aModel::setCalibration(const CalibrationProfile& profile) {
    cal_ = profile;
    CalibrationSchema::applyDefaults(cal_);
    CalibrationSchema::clampToSchema(cal_);
    optoL_.setCalibration(cal_);
    optoR_.setCalibration(cal_);
    satL_.setCalibration(cal_);
    satR_.setCalibration(cal_);
    r37Amount_ = cal_.detector.count("r37HfEmph") ? std::clamp(cal_.detector.at("r37HfEmph"), 0.0f, 1.0f) : 0.0f;
}

void La2aModel::updateParameters(const ModelParams& params) {
    params_ = params;
    optoL_.setQuality(params_.quality);
    optoR_.setQuality(params_.quality);
    cachedLimit_ = isLimitMode(params_.modeSwitch);
    inputSmooth_.setTarget(dbToLinear(params_.inputGainDb));
    outputSmooth_.setTarget(dbToLinear(params_.bypass ? 0.0f : params_.outputGainDb));
    mixSmooth_.setTarget(std::clamp(params_.mixPct / 100.0f, 0.0f, 1.0f));
    // HF emphasis switch (FLAT/HF3/HF6) overrides the calibration default.
    {
        const auto sec = lowerAsciiShort<16>(params_.secondarySwitch.view());
        const std::string_view sv = sec.view();
        if (sv.find("hf6") != std::string_view::npos) r37Amount_ = 1.0f;
        else if (sv.find("hf3") != std::string_view::npos) r37Amount_ = 0.5f;
        else if (sv.find("flat") != std::string_view::npos) r37Amount_ = 0.0f;
    }
    scFilter_.update(params_.sidechain);
    scFilterOs_.update(params_.sidechain);
    lookahead_.setLookaheadMs(params_.sidechain.lookaheadMs);
    satL_.setMode(params_.saturationMode);
    satR_.setMode(params_.saturationMode);

    TransformerSaturator::Params sp;
    sp.drive = 1.0f + std::clamp(params_.saturationPct, 0.0f, 100.0f) * 0.04f;
    sp.even = cal_.color.count("xfmr.even") ? cal_.color.at("xfmr.even") : 0.06f;
    sp.odd  = cal_.color.count("xfmr.odd")  ? cal_.color.at("xfmr.odd")  : 0.08f;
    sp.lfMemory = cal_.color.count("xfmr.lfMemory") ? cal_.color.at("xfmr.lfMemory") : 0.03f;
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
        optoL_.prepare(osRate); optoR_.prepare(osRate);
        satL_.prepare(osRate); satR_.prepare(osRate);
        optoL_.setCalibration(cal_); optoR_.setCalibration(cal_);
        satL_.setCalibration(cal_); satR_.setCalibration(cal_);
        satL_.setParams(sp); satR_.setParams(sp);
        grDb_ = 0.0f;
        prevOptoGainL_ = prevOptoGainR_ = 1.0f;
        for (int c = 0; c < 2; ++c) {
            std::fill(dryDelay_[c].begin(), dryDelay_[c].end(), 0.0f);
            dryDelayPos_[c] = 0;
        }
    }
}

float La2aModel::delayDry(int ch, float x) noexcept {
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

void La2aModel::process(ProcessContext& ctx, MeteringFrame& meters) {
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
        grDb_ = 0.0f;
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

void La2aModel::processBlockStereo(ProcessContext& ctx, MeteringFrame& meters) {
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
        dryBuf_[0][static_cast<size_t>(i)] = l;
        dryBuf_[1][static_cast<size_t>(i)] = r;
        wetBase_[0][static_cast<size_t>(i)] = l * inGain;
        wetBase_[1][static_cast<size_t>(i)] = r * inGain;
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
    if (r37Amount_ > 0.0f) {
        const float r37Coeff = static_cast<float>(1.0 - std::exp(-2.0 * 3.14159265358979323846 * 1000.0 / std::max(1.0, spec_.sampleRate)));
        for (int i = 0; i < n; ++i) {
            const float l = scL_[static_cast<size_t>(i)];
            const float r = scR_[static_cast<size_t>(i)];
            r37LpL_ += (l - r37LpL_) * r37Coeff;
            r37LpR_ += (r - r37LpR_) * r37Coeff;
            scL_[static_cast<size_t>(i)] = l + r37Amount_ * (l - r37LpL_);
            scR_[static_cast<size_t>(i)] = r + r37Amount_ * (r - r37LpR_);
        }
    }
    if (params_.sidechain.listen && !params_.bypass) {
        float pk = 0.0f;
        for (int i = 0; i < n; ++i) {
            const float l = scL_[static_cast<size_t>(i)];
            const float r = scR_[static_cast<size_t>(i)];
            ctx.channels[0][i] = l;
            if (chs > 1) ctx.channels[1][i] = r;
            pk = std::max(pk, std::max(std::abs(l), std::abs(r)));
        }
        lookahead_.processBlock(ctx.channels, ctx.numChannels, n);
        meters.inputDbL = meters.inputDbR = linearToDb(pk);
        meters.outputDbL = meters.outputDbR = meters.inputDbL;
        meters.gainReductionDb = 0.0f;
        meters.autoGainDb = 0.0f;
        meters.sidechainLevelDb = detector_.envelopeDb();
        return;
    }

    DetectorConfig dc{};
    dc.mode = ScDetectorMode::Rms;
    dc.attackMs = std::max(0.1f, params_.attackMs);
    dc.releaseMs = std::max(1.0f, params_.releaseMs);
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

    // LA-2A: program-dependent opto, input drives circuit. Comp/Limit affects drive/ratio feel.
    const bool limit = cachedLimit_;
    // Limit mode drives the opto cell harder for a flatter, more assertive response.
    const float driveScale = limit ? 1.55f : 1.0f;
    // Hidden/visible params may be defaults; keep a stable LA-2A reference threshold.
    const float thresholdDb = (params_.thresholdDb <= -59.9f || params_.thresholdDb >= -0.1f) ? -18.0f : params_.thresholdDb;
    const int osf = std::max(1, os_.factor());
    const double osRate = spec_.sampleRate * osf;
    const float grCoeff = static_cast<float>(1.0 - std::exp(-1.0 / (0.005 * osRate))); // ~5ms meter smoothing
    const float r37OsCoeff = static_cast<float>(1.0 - std::exp(-2.0 * 3.14159265358979323846 * 1000.0 / osRate));

    for (int i = 0; i < upCount; ++i) {
        float l = upL[i];
        float r = upR[i];

        // True feedback-leveling tap: the detector sees the post-opto (output)
        // level, filtered at OS rate. One sample of gain memory closes the
        // algebraic loop without changing the audible timing.
        float fbL = l * prevOptoGainL_;
        float fbR = r * prevOptoGainR_;
        scFilterOs_.processSample(fbL, fbR);
        // R37 HF emphasis belongs to the detector path, so it must run at OS rate
        // on the feedback signal (the base-rate pass above only feeds Listen).
        if (r37Amount_ > 0.0f) {
            r37OsLpL_ += (fbL - r37OsLpL_) * r37OsCoeff;
            r37OsLpR_ += (fbR - r37OsLpR_) * r37OsCoeff;
            fbL += r37Amount_ * (fbL - r37OsLpL_);
            fbR += r37Amount_ * (fbR - r37OsLpR_);
        }
        // External bus replaces the feedback tap with the base-rate filtered signal.
        if (externalSc) {
            const int bi = std::min(n - 1, i / osf);
            fbL = scL_[static_cast<size_t>(bi)];
            fbR = scR_[static_cast<size_t>(bi)];
        }
        const float detDb = detector_.processSample(fbL, fbR, dc);
        // Map excess level to opto drive. Input gain already in signal; threshold is fixed-ish.
        const float excessDb = std::max(0.0f, detDb - thresholdDb);
        // Linear-in-dB drive into opto cell; OptoLdr handles program-dependent memory/recovery.
        const float scLevel = std::clamp(excessDb * 0.35f, 0.0f, 12.0f) * driveScale;

        const float gainL = optoL_.processSample(scLevel);
        const float gainR = optoR_.processSample(scLevel);
        prevOptoGainL_ = gainL;
        prevOptoGainR_ = gainR;
        l *= gainL;
        r *= gainR;

        if (params_.saturationEnabled && params_.saturationPct > 0.0f) {
            l = satL_.processSample(l);
            r = satR_.processSample(r);
        }

        upL[i] = flushDenormal(l);
        upR[i] = flushDenormal(r);

        const float g = 0.5f * (gainL + gainR);
        const float instGr = linearToDb(std::max(1.0e-6f, g));
        grDb_ += (-instGr - grDb_) * grCoeff;
    }

    os_.downsample(0, upL, upCount, procBuf_[0].data());
    os_.downsample(1, upR, upCount, procBuf_[1].data());

    // Auto-gain: use generic calculator for parity, but LA-2A opto GR is the source.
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
        ctx.channels[0][i] = oL;
        if (chs > 1) ctx.channels[1][i] = oR;
        outPeak = std::max(outPeak, std::max(std::abs(oL), std::abs(oR)));
    }

    meters.inputDbL = meters.inputDbR = linearToDb(inPeak);
    meters.outputDbL = meters.outputDbR = linearToDb(outPeak);
    meters.gainReductionDb = std::max(0.0f, grDb_);
    meters.autoGainDb = autoGainDb;
    meters.sidechainLevelDb = detector_.envelopeDb();
}

} // namespace supercomp::dsp
