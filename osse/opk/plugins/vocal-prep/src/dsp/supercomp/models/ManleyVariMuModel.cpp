#include "ManleyVariMuModel.h"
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
    for (char c : modeSwitch) {
        const char lc = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (modeSwitch.size() >= 5) { /* fallthrough to find */ }
        (void)lc;
    }
    const auto m = lowerAsciiShort<16>(modeSwitch);
    return m.view().find("limit") != std::string_view::npos;
}
} // namespace

void ManleyVariMuModel::prepare(const ProcessSpec& spec) {
    spec_ = spec;
    os_.prepare(spec, params_.oversampling);
    const double osRate = spec.sampleRate * std::max(1, os_.factor());
    detector_.prepare(osRate);
    scFilter_.prepare(spec.sampleRate, spec.maximumBlockSize);
    lookahead_.prepare(spec.sampleRate, spec.maximumBlockSize, spec.numChannels, 10.0f);
    inputSmooth_.prepare(spec.sampleRate, 10.0f);
    outputSmooth_.prepare(spec.sampleRate, 10.0f);
    mixSmooth_.prepare(spec.sampleRate, 10.0f);
    variMuL_.prepare(osRate); variMuR_.prepare(osRate);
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

void ManleyVariMuModel::reset() {
    detector_.reset(); scFilter_.reset(); lookahead_.reset();
    variMuL_.reset(); variMuR_.reset(); satL_.reset(); satR_.reset(); os_.reset();
    grDb_ = 0.0f; rectEnv_ = 0.0f;
    inputSmooth_.reset(dbToLinear(params_.inputGainDb));
    outputSmooth_.reset(dbToLinear(params_.bypass ? 0.0f : params_.outputGainDb));
    mixSmooth_.reset(params_.mixPct / 100.0f);
    for (int c = 0; c < 2; ++c) { std::fill(dryDelay_[c].begin(), dryDelay_[c].end(), 0.0f); dryDelayPos_[c] = 0; }
}

void ManleyVariMuModel::setCalibration(const CalibrationProfile& profile) {
    cal_ = profile;
    CalibrationSchema::applyDefaults(cal_);
    CalibrationSchema::clampToSchema(cal_);
    variMuL_.setCalibration(cal_); variMuR_.setCalibration(cal_);
    satL_.setCalibration(cal_); satR_.setCalibration(cal_);
    auto it = cal_.detector.find("manleyHpScHz");
    hpScHz_ = (it != cal_.detector.end()) ? std::clamp(it->second, 20.0f, 500.0f) : 100.0f;
    it = cal_.detector.find("manleyProgLimit");
    progLimit_ = (it != cal_.detector.end()) ? std::clamp(it->second, 0.0f, 1.0f) : 1.0f;
}

void ManleyVariMuModel::updateParameters(const ModelParams& params) {
    params_ = params;
    variMuL_.setQuality(params_.quality);
    variMuR_.setQuality(params_.quality);
    cachedLimit_ = isLimitMode(params_.modeSwitch.view());
    {
        const auto sec = lowerAsciiShort<16>(params_.secondarySwitch.view());
        const std::string_view sv = sec.view();
        msMode_ = (sv.find("m/s") != std::string_view::npos || sv.find("mid") != std::string_view::npos);
        hpScOn_ = (sv.find("100") != std::string_view::npos);
    }
    inputSmooth_.setTarget(dbToLinear(params_.inputGainDb));
    outputSmooth_.setTarget(dbToLinear(params_.bypass ? 0.0f : params_.outputGainDb));
    mixSmooth_.setTarget(std::clamp(params_.mixPct / 100.0f, 0.0f, 1.0f));
    // HP SC reference for Manley; the front-panel switch engages the 100 Hz filter.
    SidechainParams sc = params_.sidechain;
    if (hpScOn_) sc.hpfHz = std::max(sc.hpfHz, hpScHz_);
    else if (sc.hpfHz < 20.0f) sc.hpfHz = hpScHz_;
    scFilter_.update(sc);
    lookahead_.setLookaheadMs(params_.sidechain.lookaheadMs);
    satL_.setMode(params_.saturationMode); satR_.setMode(params_.saturationMode);

    TransformerSaturator::Params sp;
    sp.drive = 1.0f + std::clamp(params_.saturationPct, 0.0f, 100.0f) * 0.045f;
    sp.even = cal_.color.count("xfmr.even") ? cal_.color.at("xfmr.even") : 0.07f;
    sp.odd  = cal_.color.count("xfmr.odd")  ? cal_.color.at("xfmr.odd")  : 0.05f;
    sp.lfMemory = cal_.color.count("xfmr.lfMemory") ? cal_.color.at("xfmr.lfMemory") : 0.035f;
    sp.hfTiltDbPerOct = cal_.color.count("xfmr.hfTiltDbPerOct") ? cal_.color.at("xfmr.hfTiltDbPerOct") : 0.0f;
    sp.outputTrim = cal_.color.count("xfmr.outputTrim") ? cal_.color.at("xfmr.outputTrim") : 1.0f;
    satL_.setParams(sp); satR_.setParams(sp);

    if (os_.mode() != params_.oversampling) {
        os_.setMode(params_.oversampling);
        const double osRate = spec_.sampleRate * std::max(1, os_.factor());
        detector_.prepare(osRate);
        variMuL_.prepare(osRate); variMuR_.prepare(osRate);
        satL_.prepare(osRate); satR_.prepare(osRate);
        variMuL_.setCalibration(cal_); variMuR_.setCalibration(cal_);
        satL_.setCalibration(cal_); satR_.setCalibration(cal_);
        satL_.setParams(sp); satR_.setParams(sp);
        grDb_ = 0.0f; rectEnv_ = 0.0f;
        for (int c = 0; c < 2; ++c) { std::fill(dryDelay_[c].begin(), dryDelay_[c].end(), 0.0f); dryDelayPos_[c] = 0; }
    }
}

float ManleyVariMuModel::delayDry(int ch, float x) noexcept {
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

void ManleyVariMuModel::process(ProcessContext& ctx, MeteringFrame& meters) {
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
        grDb_ = 0.0f; rectEnv_ = 0.0f;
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

void ManleyVariMuModel::processBlockStereo(ProcessContext& ctx, MeteringFrame& meters) {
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
    SidechainParams sc = params_.sidechain;
    if (hpScOn_) sc.hpfHz = std::max(sc.hpfHz, hpScHz_);
    else if (sc.hpfHz < 20.0f) sc.hpfHz = hpScHz_;
    scFilter_.update(sc);
    lookahead_.setLookaheadMs(params_.sidechain.lookaheadMs);
    if (msMode_ && chs > 1) {
        for (int i = 0; i < n; ++i) {
            const float l = wetBase_[0][static_cast<size_t>(i)];
            const float r = wetBase_[1][static_cast<size_t>(i)];
            wetBase_[0][static_cast<size_t>(i)] = 0.5f * (l + r);
            wetBase_[1][static_cast<size_t>(i)] = 0.5f * (l - r);
        }
    }
    if (externalSc) {
        copyExternalSidechain(ctx, chs, scL_.data(), scR_.data(), n);
    } else {
        for (int i = 0; i < n; ++i) { scL_[static_cast<size_t>(i)] = wetBase_[0][static_cast<size_t>(i)]; scR_[static_cast<size_t>(i)] = wetBase_[1][static_cast<size_t>(i)]; }
    }
    scFilter_.processBlock(scL_.data(), scR_.data(), n);
    if (params_.sidechain.listen && !params_.bypass) {
        float pk = 0.0f;
        for (int i = 0; i < n; ++i) {
            float l = scL_[static_cast<size_t>(i)], r = scR_[static_cast<size_t>(i)];
            if (msMode_ && chs > 1) { const float m = l, s = r; l = m + s; r = m - s; }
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
    dc.mode = ScDetectorMode::Rms;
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

    const float ratio = cachedLimit_ ? std::max(4.0f, params_.ratio <= 0 ? 8.0f : params_.ratio) : std::max(1.5f, params_.ratio <= 0 ? 1.5f : params_.ratio);
    const float knee = cachedLimit_ ? 2.0f : 6.0f;
    const int osf = std::max(1, os_.factor());
    const double osRate = spec_.sampleRate * osf;
    const float rectCoeff = static_cast<float>(1.0 - std::exp(-1.0 / (0.015 * osRate))); // tube rectifier smoothing
    float gainSum = 0.0f;

    for (int i = 0; i < upCount; ++i) {
        float l = upL[i], r = upR[i];
        const int bi = std::min(n - 1, i / osf);
        const float detDb = detector_.processSample(scL_[static_cast<size_t>(bi)], scR_[static_cast<size_t>(bi)], dc);
        // Documented progressive limit ratio: beyond ~12 dB the 4:1 curve rises toward 20:1.
        const float depth = std::clamp(grDb_ / 12.0f, 0.0f, 1.0f);
        const float ratioEff = cachedLimit_ ? std::min(20.0f, ratio + (20.0f - ratio) * depth * progLimit_) : ratio;
        const float targetGr = GainComputer::computeGrDb(detDb, params_.thresholdDb, ratioEff, knee);
        rectEnv_ += (targetGr - rectEnv_) * rectCoeff;
        grDb_ = rectEnv_;
        const float bias = std::clamp(grDb_ / 20.0f, 0.0f, 1.5f);
        l = variMuL_.processSample(l, bias);
        r = variMuR_.processSample(r, bias);
        gainSum += variMuL_.currentGain() * variMuL_.currentGain();
        if (params_.saturationEnabled && params_.saturationPct > 0.0f) { l = satL_.processSample(l); r = satR_.processSample(r); }
        upL[i] = flushDenormal(l); upR[i] = flushDenormal(r);
    }

    os_.downsample(0, upL, upCount, procBuf_[0].data());
    os_.downsample(1, upR, upCount, procBuf_[1].data());
    if (msMode_ && chs > 1) {
        for (int i = 0; i < n; ++i) {
            const float m = procBuf_[0][static_cast<size_t>(i)];
            const float s = procBuf_[1][static_cast<size_t>(i)];
            procBuf_[0][static_cast<size_t>(i)] = m + s;
            procBuf_[1][static_cast<size_t>(i)] = m - s;
        }
    }

    const float meterGrDb = -linearToDb(std::max(1.0e-6f, std::sqrt(gainSum / static_cast<float>(std::max(1, upCount)))));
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
    meters.gainReductionDb = std::max(0.0f, meterGrDb);
    meters.autoGainDb = autoGainDb;
    meters.sidechainLevelDb = detector_.envelopeDb();
}

} // namespace supercomp::dsp
