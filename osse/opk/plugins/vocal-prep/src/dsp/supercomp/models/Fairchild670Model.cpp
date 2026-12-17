#include "Fairchild670Model.h"
#include "ModelRegistry.h"
#include "../core/Decibels.h"
#include "../core/DenormalGuard.h"
#include "../dynamics/GainComputer.h"
#include "../calibration/CalibrationSchema.h"
#include "../metering/MeteringUtils.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <string>

namespace supercomp::dsp {

namespace {
ShortString<16> lowerAscii(std::string_view s) { return lowerAsciiShort<16>(s); }
// Time-constant selection is handled in updateParameters using calibrated tcAtkMs_/tcRelMs_.
} // namespace

void Fairchild670Model::prepare(const ProcessSpec& spec) {
    spec_ = spec;
    os_.prepare(spec, params_.oversampling);
    const double osRate = spec.sampleRate * std::max(1, os_.factor());
    scFilter_.prepare(spec.sampleRate, spec.maximumBlockSize);
    fbScFilter_.prepare(osRate, spec.maximumBlockSize);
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

void Fairchild670Model::reset() {
    scFilter_.reset(); fbScFilter_.reset(); lookahead_.reset();
    variMuL_.reset(); variMuR_.reset(); satL_.reset(); satR_.reset(); os_.reset();
    grDb_ = 0.0f; grDbR_ = 0.0f; biasState_ = 0.0f; biasStateR_ = 0.0f;
    fbTapL_ = fbTapR_ = 0.0f;
    cvL_.reset(); cvR_.reset();
    inputSmooth_.reset(dbToLinear(params_.inputGainDb));
    outputSmooth_.reset(dbToLinear(params_.bypass ? 0.0f : params_.outputGainDb));
    mixSmooth_.reset(params_.mixPct / 100.0f);
    for (int c = 0; c < 2; ++c) { std::fill(dryDelay_[c].begin(), dryDelay_[c].end(), 0.0f); dryDelayPos_[c] = 0; }
}

void Fairchild670Model::setCalibration(const CalibrationProfile& profile) {
    cal_ = profile;
    CalibrationSchema::applyDefaults(cal_);
    CalibrationSchema::clampToSchema(cal_);
    variMuL_.setCalibration(cal_); variMuR_.setCalibration(cal_);
    satL_.setCalibration(cal_); satR_.setCalibration(cal_);
    auto getD = [&](const char* k, float fb) {
        auto it = cal_.detector.find(k); return it != cal_.detector.end() ? it->second : fb;
    };
    tcAtkMs_[0]=std::max(0.05f,getD("fairchildTc1AtkMs",tcAtkMs_[0])); tcRelMs_[0]=std::max(10.0f,getD("fairchildTc1RelMs",tcRelMs_[0]));
    tcAtkMs_[1]=std::max(0.05f,getD("fairchildTc2AtkMs",tcAtkMs_[1])); tcRelMs_[1]=std::max(10.0f,getD("fairchildTc2RelMs",tcRelMs_[1]));
    tcAtkMs_[2]=std::max(0.05f,getD("fairchildTc3AtkMs",tcAtkMs_[2])); tcRelMs_[2]=std::max(10.0f,getD("fairchildTc3RelMs",tcRelMs_[2]));
    tcAtkMs_[3]=std::max(0.05f,getD("fairchildTc4AtkMs",tcAtkMs_[3])); tcRelMs_[3]=std::max(10.0f,getD("fairchildTc4RelMs",tcRelMs_[3]));
    tcAtkMs_[4]=std::max(0.05f,getD("fairchildTc5AtkMs",tcAtkMs_[4])); tcRelMs_[4]=std::max(10.0f,getD("fairchildTc5RelMs",tcRelMs_[4]));
    tcAtkMs_[5]=std::max(0.05f,getD("fairchildTc6AtkMs",tcAtkMs_[5])); tcRelMs_[5]=std::max(10.0f,getD("fairchildTc6RelMs",tcRelMs_[5]));
    auto getT = [&](const char* k, float fb) {
        auto it = cal_.hiddenTrims.find(k); return it != cal_.hiddenTrims.end() ? it->second : fb;
    };
    dcKneeNorm_ = std::clamp(getT("fairchildDcKnee", 0.55f), 0.0f, 1.0f);
    scDrive_ = std::clamp(getT("fairchildScDrive", 1.0f), 0.1f, 8.0f);
}

void Fairchild670Model::updateParameters(const ModelParams& params) {
    params_ = params;
    variMuL_.setQuality(params_.quality);
    variMuR_.setQuality(params_.quality);
    int tcIdx = 1; // default TC2
    {
        const auto m = lowerAscii(params_.modeSwitch.view());
        const std::string_view sv = m.view();
        bool found = false;
        for (int i = 1; i <= 6; ++i) {
            // Allocation-free equivalent of "tc"+i / "time "+i comparisons:
            // this runs on the audio thread when a parameter changes.
            const char digit = static_cast<char>('0' + i);
            const char tcStr[3] = {'t', 'c', digit};
            const char timeStr[6] = {'t', 'i', 'm', 'e', ' ', digit};
            const bool isDigit = sv.size() == 1 && sv[0] == digit;
            if (isDigit || sv.find(std::string_view(tcStr, 3)) != std::string_view::npos ||
                sv.find(std::string_view(timeStr, 6)) != std::string_view::npos) {
                tcIdx = i - 1;
                found = true;
                break;
            }
        }
        if (!found) for (char c : sv) { if (c >= '1' && c <= '6') { tcIdx = c - '1'; break; } }
    }
    cachedTcIdx_ = tcIdx;
    // 6386 remote-cutoff curve shape, separated from the Manley calibration.
    {
        VariMu::Params vp = variMuL_.params();
        vp.cutoffShape = cal_.gainElement.count("varimu.fcCutoffShape")
                             ? std::clamp(cal_.gainElement.at("varimu.fcCutoffShape"), 0.2f, 4.0f)
                             : 1.6f;
        // The fast 670 CV loop leaves little room for a long cathode memory
        // before HD shifts the operating level; keep it short but audible.
        vp.hdBiasMs = cal_.gainElement.count("varimu.fcHdBiasMs")
                          ? std::clamp(cal_.gainElement.at("varimu.fcHdBiasMs"), 0.05f, 20.0f)
                          : 2.0f;
        variMuL_.setParams(vp); variMuR_.setParams(vp);
    }
    const auto sec = lowerAscii(params_.secondarySwitch.view());
    const std::string_view secSv = sec.view();
    const bool hasLat = secSv.find("lat") != std::string_view::npos;
    const bool hasVert = secSv.find("vert") != std::string_view::npos;
    msMatrix_ = hasVert; // VERT or LAT/VERT: M/S encode-decode matrix
    if (hasLat && hasVert) matrixLinkPct_ = 50.0f;      // LAT/VERT (M/S, partial link)
    else if (hasVert)      matrixLinkPct_ = 0.0f;        // VERT (M/S, dual mono)
    else                   matrixLinkPct_ = 100.0f;      // LAT (L/R, linked)
    inputSmooth_.setTarget(dbToLinear(params_.inputGainDb));
    outputSmooth_.setTarget(dbToLinear(params_.bypass ? 0.0f : params_.outputGainDb));
    mixSmooth_.setTarget(std::clamp(params_.mixPct / 100.0f, 0.0f, 1.0f));
    scFilter_.update(params_.sidechain);
    fbScFilter_.update(params_.sidechain);
    lookahead_.setLookaheadMs(params_.sidechain.lookaheadMs);
    satL_.setMode(params_.saturationMode); satR_.setMode(params_.saturationMode);

    TransformerSaturator::Params sp;
    sp.drive = 1.0f + std::clamp(params_.saturationPct, 0.0f, 100.0f) * 0.05f;
    sp.even = cal_.color.count("xfmr.even") ? cal_.color.at("xfmr.even") : 0.08f;
    sp.odd  = cal_.color.count("xfmr.odd")  ? cal_.color.at("xfmr.odd")  : 0.06f;
    sp.lfMemory = cal_.color.count("xfmr.lfMemory") ? cal_.color.at("xfmr.lfMemory") : 0.04f;
    sp.hfTiltDbPerOct = cal_.color.count("xfmr.hfTiltDbPerOct") ? cal_.color.at("xfmr.hfTiltDbPerOct") : 0.0f;
    sp.outputTrim = cal_.color.count("xfmr.outputTrim") ? cal_.color.at("xfmr.outputTrim") : 1.0f;
    satL_.setParams(sp); satR_.setParams(sp);

    if (os_.mode() != params_.oversampling) {
        os_.setMode(params_.oversampling);
        const double osRate = spec_.sampleRate * std::max(1, os_.factor());
        fbScFilter_.prepare(osRate, spec_.maximumBlockSize);
        fbScFilter_.update(params_.sidechain);
        variMuL_.prepare(osRate); variMuR_.prepare(osRate);
        satL_.prepare(osRate); satR_.prepare(osRate);
        variMuL_.setCalibration(cal_); variMuR_.setCalibration(cal_);
        satL_.setCalibration(cal_); satR_.setCalibration(cal_);
        satL_.setParams(sp); satR_.setParams(sp);
        grDb_ = 0.0f; grDbR_ = 0.0f; biasState_ = 0.0f; biasStateR_ = 0.0f;
        for (int c = 0; c < 2; ++c) { std::fill(dryDelay_[c].begin(), dryDelay_[c].end(), 0.0f); dryDelayPos_[c] = 0; }
    }
}

float Fairchild670Model::delayDry(int ch, float x) noexcept {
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

void Fairchild670Model::process(ProcessContext& ctx, MeteringFrame& meters) {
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
        populateStereoImageMeters(meters, ctx.channels[0], ctx.numChannels > 1 ? ctx.channels[1] : nullptr, ctx.numSamples);
        cvL_.reset(); cvR_.reset();
        fbTapL_ = fbTapR_ = 0.0f;
        grDb_ = 0.0f; grDbR_ = 0.0f; biasState_ = 0.0f; biasStateR_ = 0.0f;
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

void Fairchild670Model::processBlockStereo(ProcessContext& ctx, MeteringFrame& meters) {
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
        meters.sidechainLevelDb = linearToDb(pk);
        populateStereoImageMeters(meters, ctx.channels[0], chs > 1 ? ctx.channels[1] : nullptr, n);
        return;
    }

    // True LAT/VERT matrix: VERT/LAT+VERT operate in M/S domain (encode -> process -> decode).
    // LAT remains linked L/R. This is a fidelity upgrade from stereo-link-only approximation.
    const bool useMs = msMatrix_ && chs > 1;
    if (useMs) {
        for (int i = 0; i < n; ++i) {
            const float l = scL_[static_cast<size_t>(i)];
            const float r = scR_[static_cast<size_t>(i)];
            scL_[static_cast<size_t>(i)] = 0.5f * (l + r); // M
            scR_[static_cast<size_t>(i)] = 0.5f * (l - r); // S
        }
        for (int i = 0; i < n; ++i) {
            const float l = wetBase_[0][static_cast<size_t>(i)];
            const float r = wetBase_[1][static_cast<size_t>(i)];
            wetBase_[0][static_cast<size_t>(i)] = 0.5f * (l + r);
            wetBase_[1][static_cast<size_t>(i)] = 0.5f * (l - r);
        }
    }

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

    const int osf = std::max(1, os_.factor());
    const double osRate = spec_.sampleRate * osf;
    // Grid/cathode inertia of the 6386 stage (calibratable, ~ms).
    const float biasCoeff = static_cast<float>(1.0 - std::exp(-1.0 / (0.0020 * osRate)));

    // --- Sidechain CV network (documented 670 topology) --------------------
    // Positions 1-4: one release branch. 5 adds C_U, 6 adds C_U and C_V, so
    // sustained level charges the hold capacitors and lengthens release.
    const int tc = std::clamp(cachedTcIdx_, 0, 5);
    const float attackMs = std::max(0.05f, tcAtkMs_[static_cast<size_t>(tc)]);
    // Manual: pos 5 = 2 s peaks / 10 s multiple; pos 6 = 0.3 s / 10 s / 25 s.
    const float mainRelMs = tc <= 3 ? tcRelMs_[static_cast<size_t>(tc)] : (tc == 4 ? 2000.0f : 300.0f);
    const float slowURelMs = (tc >= 4) ? 10000.0f : 0.0f;
    const float slowVRelMs = (tc >= 5) ? 25000.0f : 0.0f;
    const float atkCoeff = static_cast<float>(1.0 - std::exp(-1.0 / (attackMs * 0.001 * osRate)));
    auto onePole = [osRate](float ms) { return static_cast<float>(1.0 - std::exp(-1.0 / (std::max(0.05f, ms) * 0.001 * osRate))); };
    const float mainRelCoeff = onePole(mainRelMs);
    // Program-sensing charge of the hold capacitors (~200 ms): brief peaks
    // barely charge them, sustained level charges them fully.
    const float memChargeUCoeff = onePole(200.0f);
    const float memChargeVCoeff = onePole(200.0f);
    const float slowUCoeff = onePole(slowURelMs > 0.0f ? slowURelMs : 1.0f);
    const float slowVCoeff = onePole(slowVRelMs > 0.0f ? slowVRelMs : 1.0f);
    const bool slowU = slowURelMs > 0.0f;
    const bool slowV = slowVRelMs > 0.0f;
    const float link = std::clamp(matrixLinkPct_ / 100.0f, 0.0f, 1.0f);
    const float vf = 0.01f; // tube rectifier forward drop, normalized
    const float spanDb = 4.0f + 20.0f * dcKneeNorm_;
    const float driveDb = linearToDb(std::max(scDrive_, 1.0e-3f));
    // M/S balance weighting, same law as the shared detector (-100 side .. +100 mid).
    const float msOffsetDb = (std::clamp(params_.sidechain.msBalancePct, -100.0f, 100.0f) / 100.0f) * 0.15f * 4.0f;

    // Tube full-wave rectifier: soft square-law onset with forward drop.
    auto tubeRect = [vf](float x) {
        const float ax = std::abs(x);
        return std::sqrt(ax * ax + vf * vf) - vf;
    };
    auto stepCv = [&](CvState& s, float in) {
        // The rectifier conducts only while the input drives the main branch
        // upward. C_U/C_V accumulate during that drive and bleed afterwards, so
        // sustained program blends the release toward its slow value while a
        // single peak recovers on the fast one.
        const bool driven = in > s.main;
        const bool programPresent = in > 1.0e-3f; // above the signal floor
        float releaseCoeff = mainRelCoeff;
        if (slowU || slowV) {
            s.memU += ((programPresent ? 1.0f : 0.0f) - s.memU) * (programPresent ? memChargeUCoeff : slowUCoeff);
            s.memV += ((programPresent ? 1.0f : 0.0f) - s.memV) * (programPresent ? memChargeVCoeff : slowVCoeff);
            if (slowU) releaseCoeff = releaseCoeff * (1.0f - s.memU) + slowUCoeff * s.memU;
            if (slowV) releaseCoeff = releaseCoeff * (1.0f - s.memV) + slowVCoeff * s.memV;
        }
        s.main += (in - s.main) * (driven ? atkCoeff : releaseCoeff);
        return s.main;
    };
    // Progressive vari-mu ratio: the ratio rises with level, and the DC
    // threshold control widens (softer) or narrows (harder) the knee.
    auto grFromCv = [&](float cv) {
        const float cvDb = linearToDb(std::max(cv, 1.0e-6f)) + driveDb + msOffsetDb;
        const float excess = std::max(0.0f, cvDb - params_.thresholdDb);
        const float progress = 1.0f - std::exp(-excess / spanDb);
        const float ratioEff = 1.0f + (20.0f - 1.0f) * progress; // documented 1:1 .. 1:20
        const float kneeEff = (2.0f + 8.0f * dcKneeNorm_) * (1.0f - 0.5f * progress);
        return GainComputer::computeGrDb(cvDb, params_.thresholdDb, ratioEff, kneeEff);
    };

    const bool dualIndependent = (useMs && matrixLinkPct_ <= 0.0f);
    float gainSumL = 0.0f;
    float gainSumR = 0.0f;

    for (int i = 0; i < upCount; ++i) {
        float l = upL[i], r = upR[i]; // M,S in msMatrix_ mode else L,R
        // Feedback tap: the sidechain monitors the gain-cell output. The tap is
        // one sample old, which closes the loop without an algebraic cycle. The
        // sidechain filter sits in the feedback path at the oversampled rate.
        float tapL = fbTapL_, tapR = fbTapR_;
        fbScFilter_.processSample(tapL, tapR);
        // External bus replaces the feedback tap with the base-rate filtered signal.
        if (externalSc) {
            const int bi = std::min(n - 1, i / osf);
            tapL = scL_[static_cast<size_t>(bi)];
            tapR = scR_[static_cast<size_t>(bi)];
        }
        const float rectL = tubeRect(tapL);
        const float rectR = tubeRect(tapR);

        if (dualIndependent) {
            const float cvM = stepCv(cvL_, rectL);
            const float cvS = stepCv(cvR_, rectR);
            const float targetGrM = grFromCv(cvM);
            const float targetGrS = grFromCv(cvS);
            biasState_ += (targetGrM - biasState_) * biasCoeff;
            biasStateR_ += (targetGrS - biasStateR_) * biasCoeff;
            grDb_ = biasState_;
            grDbR_ = biasStateR_;
            l = variMuL_.processSample(l, std::clamp(grDb_ / 24.0f, 0.0f, 1.5f));
            r = variMuR_.processSample(r, std::clamp(grDbR_ / 24.0f, 0.0f, 1.5f));
        } else {
            const float rectIn = std::max(rectL, rectR) * link + 0.5f * (rectL + rectR) * (1.0f - link);
            const float cv = stepCv(cvL_, rectIn);
            const float targetGr = grFromCv(cv);
            biasState_ += (targetGr - biasState_) * biasCoeff;
            grDb_ = biasState_;
            grDbR_ = grDb_;
            const float bias = std::clamp(grDb_ / 24.0f, 0.0f, 1.5f);
            l = variMuL_.processSample(l, bias);
            r = variMuR_.processSample(r, bias);
        }
        fbTapL_ = l; fbTapR_ = r;
        gainSumL += variMuL_.currentGain() * variMuL_.currentGain();
        gainSumR += variMuR_.currentGain() * variMuR_.currentGain();

        if (params_.saturationEnabled && params_.saturationPct > 0.0f) { l = satL_.processSample(l); r = satR_.processSample(r); }
        upL[i] = flushDenormal(l); upR[i] = flushDenormal(r);
    }

    os_.downsample(0, upL, upCount, procBuf_[0].data());
    os_.downsample(1, upR, upCount, procBuf_[1].data());

    if (useMs) {
        for (int i = 0; i < n; ++i) {
            const float m = procBuf_[0][static_cast<size_t>(i)];
            const float s = procBuf_[1][static_cast<size_t>(i)];
            procBuf_[0][static_cast<size_t>(i)] = m + s; // L
            procBuf_[1][static_cast<size_t>(i)] = m - s; // R
        }
    }

    const float grReport = std::max(grDb_, grDbR_);
    const float invCount = 1.0f / static_cast<float>(std::max(1, upCount));
    const float meterGrL = -linearToDb(std::max(1.0e-6f, std::sqrt(gainSumL * invCount)));
    const float meterGrR = -linearToDb(std::max(1.0e-6f, std::sqrt(gainSumR * invCount)));
    const float autoGainDb = GainComputer::calculateAutoGainDb(params_, defaultModelSpec(id()).usesInputAsThreshold, grReport);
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
    meters.gainReductionDb = std::max({0.0f, meterGrL, meterGrR});
    meters.gainReductionDbL = std::max(0.0f, meterGrL);
    meters.gainReductionDbR = std::max(0.0f, meterGrR);
    meters.autoGainDb = autoGainDb;
    meters.sidechainLevelDb = linearToDb(std::max(cvL_.main, 1.0e-6f));
    populateStereoImageMeters(meters, ctx.channels[0], chs > 1 ? ctx.channels[1] : nullptr, n);
}

} // namespace supercomp::dsp
