#include "Dbx160Model.h"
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
bool isOverEasy(std::string_view modeSwitch, std::string_view secondarySwitch) {
    char buf[32]{};
    const size_t a = std::min(modeSwitch.size(), size_t{15});
    const size_t b = std::min(secondarySwitch.size(), size_t{15});
    for (size_t i = 0; i < a; ++i) buf[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(modeSwitch[i])));
    buf[a] = ' ';
    for (size_t i = 0; i < b; ++i) buf[a + 1 + i] = static_cast<char>(std::tolower(static_cast<unsigned char>(secondarySwitch[i])));
    const std::string_view m(buf, a + 1 + b);
    return m.find("overeasy") != std::string_view::npos || m.find("over easy") != std::string_view::npos || m.find("easy") != std::string_view::npos;
}
} // namespace

void Dbx160Model::prepare(const ProcessSpec& spec) {
    spec_ = spec;
    os_.prepare(spec, params_.oversampling);
    const double osRate = spec.sampleRate * std::max(1, os_.factor());
    detector_.prepare(osRate);
    scFilter_.prepare(spec.sampleRate, spec.maximumBlockSize);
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

void Dbx160Model::reset() {
    detector_.reset(); scFilter_.reset(); lookahead_.reset();
    vcaL_.reset(); vcaR_.reset(); satL_.reset(); satR_.reset(); os_.reset();
    grDb_ = 0.0f;
    releaseMemory_ = 0.0f;
    inputSmooth_.reset(dbToLinear(params_.inputGainDb));
    outputSmooth_.reset(dbToLinear(params_.bypass ? 0.0f : params_.outputGainDb));
    mixSmooth_.reset(params_.mixPct / 100.0f);
    for (int c = 0; c < 2; ++c) { std::fill(dryDelay_[c].begin(), dryDelay_[c].end(), 0.0f); dryDelayPos_[c] = 0; }
}

void Dbx160Model::setCalibration(const CalibrationProfile& profile) {
    cal_ = profile;
    CalibrationSchema::applyDefaults(cal_);
    CalibrationSchema::clampToSchema(cal_);
    vcaL_.setCalibration(cal_); vcaR_.setCalibration(cal_);
    satL_.setCalibration(cal_); satR_.setCalibration(cal_);
    auto it = cal_.detector.find("overEasyWidthDb");
    overEasyWidthDb_ = std::clamp(it != cal_.detector.end() ? it->second : 8.0f, 0.0f, 24.0f);
    it = cal_.detector.find("rmsWindowMs");
    rmsWindowMs_ = std::clamp(it != cal_.detector.end() ? it->second : 10.0f, 1.0f, 200.0f);
    it = cal_.detector.find("dbxProgRel");
    progRelAmount_ = std::clamp(it != cal_.detector.end() ? it->second : 0.8f, 0.0f, 1.0f);
    it = cal_.detector.find("attackScale");
    attackScale_ = std::clamp(it != cal_.detector.end() ? it->second : 1.0f, 0.1f, 10.0f);
    it = cal_.detector.find("releaseScale");
    releaseScale_ = std::clamp(it != cal_.detector.end() ? it->second : 1.0f, 0.1f, 10.0f);
}

void Dbx160Model::updateParameters(const ModelParams& params) {
    params_ = params;
    cachedOverEasy_ = isOverEasy(params_.modeSwitch, params_.secondarySwitch);
    // The 160's detector is true RMS at every ratio setting (manual:
    // "true rms level-detection"; lock MUST "RMS detector, not peak-only").
    // "Infinity" is the top of the Compression control (~120:1), not a
    // detector switch, so it only changes the ratio.
    const auto secLower = lowerAsciiShort<16>(params_.secondarySwitch.view());
    const std::string_view secSv = secLower.view();
    cachedInfinity_ = secSv.find("inf") != std::string_view::npos;
    // Blackmer 202 VCA law: exponential control with a mild bend and drive.
    VcaGain::Params vp;
    auto geOr = [this](const char* key, float fallback) {
        const auto it = cal_.gainElement.find(key);
        return it != cal_.gainElement.end() ? it->second : fallback;
    };
    vp.lawKnee = std::clamp(geOr("dbx.vcaLaw", 0.12f), 0.0f, 1.0f);
    vp.drive = std::clamp(geOr("vca.drive", 0.0f), 0.0f, 1.0f);
    vcaL_.setParams(vp); vcaR_.setParams(vp);
    inputSmooth_.setTarget(dbToLinear(params_.inputGainDb));
    outputSmooth_.setTarget(dbToLinear(params_.bypass ? 0.0f : params_.outputGainDb));
    mixSmooth_.setTarget(std::clamp(params_.mixPct / 100.0f, 0.0f, 1.0f));
    scFilter_.update(params_.sidechain);
    lookahead_.setLookaheadMs(params_.sidechain.lookaheadMs);
    satL_.setMode(params_.saturationMode); satR_.setMode(params_.saturationMode);

    TransformerSaturator::Params sp;
    sp.drive = 1.0f + std::clamp(params_.saturationPct, 0.0f, 100.0f) * 0.03f;
    sp.even = cal_.color.count("xfmr.even") ? cal_.color.at("xfmr.even") : 0.02f;
    sp.odd  = cal_.color.count("xfmr.odd")  ? cal_.color.at("xfmr.odd")  : 0.05f;
    sp.lfMemory = cal_.color.count("xfmr.lfMemory") ? cal_.color.at("xfmr.lfMemory") : 0.01f;
    sp.hfTiltDbPerOct = cal_.color.count("xfmr.hfTiltDbPerOct") ? cal_.color.at("xfmr.hfTiltDbPerOct") : 0.0f;
    sp.outputTrim = cal_.color.count("xfmr.outputTrim") ? cal_.color.at("xfmr.outputTrim") : 1.0f;
    satL_.setParams(sp); satR_.setParams(sp);

    if (os_.mode() != params_.oversampling) {
        os_.setMode(params_.oversampling);
        const double osRate = spec_.sampleRate * std::max(1, os_.factor());
        detector_.prepare(osRate);
        vcaL_.prepare(osRate); vcaR_.prepare(osRate);
        satL_.prepare(osRate); satR_.prepare(osRate);
        vcaL_.setCalibration(cal_); vcaR_.setCalibration(cal_);
        satL_.setCalibration(cal_); satR_.setCalibration(cal_);
        satL_.setParams(sp); satR_.setParams(sp);
        vcaL_.setParams(vp); vcaR_.setParams(vp);
        grDb_ = 0.0f;
        releaseMemory_ = 0.0f;
        for (int c = 0; c < 2; ++c) { std::fill(dryDelay_[c].begin(), dryDelay_[c].end(), 0.0f); dryDelayPos_[c] = 0; }
    }
}

float Dbx160Model::delayDry(int ch, float x) noexcept {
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

void Dbx160Model::process(ProcessContext& ctx, MeteringFrame& meters) {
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

void Dbx160Model::processBlockStereo(ProcessContext& ctx, MeteringFrame& meters) {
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
        meters.sidechainLevelDb = detector_.envelopeDb();
        return;
    }

    // dbx 160: true RMS detector, OverEasy/Hard knee and program-dependent
    // punch. Infinity is a ratio position on the same RMS detector.
    DetectorConfig dc{};
    dc.mode = ScDetectorMode::Rms;
    dc.rmsWindowMs = rmsWindowMs_;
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

    int upN = n;
    float* upL = os_.upsample(0, wetBase_[0].data(), n, upN);
    int upNr = n;
    float* upR = os_.upsample(1, wetBase_[1].data(), n, upNr);
    if (upL == nullptr || upR == nullptr) return;
    const int upCount = std::min(upN, upNr);

    // OverEasy uses the calibrated knee width; Hard is a true hard knee (the
    // knee control is hidden for this model, so it must not leak in here).
    const float knee = cachedOverEasy_ ? std::max(0.0f, overEasyWidthDb_) : 0.0f;
    // Infinity is the limiting position: same RMS detector driven to the
    // manual's ~120:1 maximum ratio.
    const float ratio = cachedInfinity_ ? std::max(params_.ratio, 120.0f) : std::max(1.0f, params_.ratio);
    const int osf = std::max(1, os_.factor());
    const double osRate = spec_.sampleRate * osf;
    // The 160's attack tracks the amount of level change (manual: 15 ms for a
    // 10 dB change, 5 ms for 20 dB, 3 ms for 30 dB). Fit t(GR) = 15*(10/GR)^1.5,
    // normalized to the knob value at <=10 dB GR, so deeper compression is
    // faster while the Attack control still sets the shallow-GR time.
    const float grForTrack = std::max(10.0f, grDb_);
    const float depthScale = std::pow(10.0f / grForTrack, 1.5f);
    const float attackMsEff = std::max(0.1f, params_.attackMs) * attackScale_ * depthScale;
    const float attCoeff = static_cast<float>(1.0 - std::exp(-1.0 / (attackMsEff * 0.001 * osRate)));
    const float relCoeff = static_cast<float>(1.0 - std::exp(-1.0 / (std::max(1.0f, params_.releaseMs) * releaseScale_ * 0.001 * osRate)));
    // Release-memory charge: slow enough to sense how long compression lasted
    // (~150 ms), discharged on the program release time.
    const float memChargeCoeff = static_cast<float>(1.0 - std::exp(-1.0 / (0.15 * osRate)));
    const float memDischargeCoeff = static_cast<float>(1.0 - std::exp(-1.0 / (std::max(1.0f, params_.releaseMs) * 0.5f * 0.001 * osRate)));

    for (int i = 0; i < upCount; ++i) {
        float l = upL[i], r = upR[i];
        const int bi = std::min(n - 1, i / osf);
        const float detDb = detector_.processSample(scL_[static_cast<size_t>(bi)], scR_[static_cast<size_t>(bi)], dc);
        const float targetGr = GainComputer::computeGrDb(detDb, params_.thresholdDb, ratio, knee);
        // Program-dependent release: sustained/deep GR charges a memory that
        // holds the release back, then lets it accelerate as GR decays.
        const float memTarget = std::clamp(grDb_ / 10.0f, 0.0f, 1.0f);
        releaseMemory_ += (memTarget - releaseMemory_) * (targetGr > grDb_ ? memChargeCoeff : memDischargeCoeff);
        const float relEff = relCoeff * (1.0f - progRelAmount_ * releaseMemory_);
        grDb_ += (targetGr - grDb_) * (targetGr > grDb_ ? attCoeff : relEff);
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
    // Report the attenuation actually applied by the VCA law, not the raw
    // control dB, so the meter matches the measured path reduction.
    meters.gainReductionDb = std::max(0.0f, -linearToDb(std::max(vcaL_.gainFromGrDb(grDb_), 1.0e-6f)));
    meters.autoGainDb = autoGainDb;
    meters.sidechainLevelDb = detector_.envelopeDb();
}

} // namespace supercomp::dsp
