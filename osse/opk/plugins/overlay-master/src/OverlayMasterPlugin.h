#pragma once

// Overlay Master on OPK. The JUCE mastering processor (Overlay-Master) is
// re-expressed against opk::Plugin with the same parameter ranges, defaults
// and module DSP:
//
//   input -> DC blockers -> [EQ -> Dyn EQ -> Dynamics -> Exciter -> Imager]
//   -> output trim -> maximizer -> compare -> monitor utilities -> dither ->
//   safety clamp -> output
//
// The module chain is the original's default order, fixed. Reference-track
// monitoring, factory presets and module reordering are not ported; the
// loudness meters, peaks and correlation are.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include <opk/plugin.h>
#include <opk/rt/ScopedNoDenormals.h>
#include <opk/rt/realtime.h>
#include <opk/scope.h>

#include "MasterDsp.h"
#include "OverlayMasterParams.h"
#include "dsp/Dither.h"
#include "dsp/Loudness.h"
#include "dsp/MasterLimiter.h"
#include "opk_params.generated.h"
#include "supalevel/SupaLevelEngine.h"

namespace dsp = ::overlay::master::dsp;

namespace opk::plugins {

class OverlayMasterPlugin final : public Plugin {
  public:
    OverlayMasterPlugin() noexcept {
        static_assert(opk::generated::kOverlayMasterParams.size() == kNumParams,
                      "params.json and the Param enum are out of sync");
        opk::generated::registerOverlayMasterParams(params_);
        opk::generated::registerOverlayMasterMeters(meters_);
        meterOutL_ = meters_.find("out.l");
        meterOutR_ = meters_.find("out.r");
        meterMaxGr_ = meters_.find("max.gr");
        meterCorr_ = meters_.find("corr");
        meterSlTruePeak_ = meters_.find("sl_true_peak");
        meterSlMatch_ = meters_.find("sl_match");
        meterSlLimit_ = meters_.find("sl_limit_active");

        for (int i = 0; i < kNumParams; ++i)
            targets_[static_cast<std::size_t>(i)].store(params_.info(i).defaultValue,
                                                        std::memory_order_relaxed);

        auto findBand = [this](const char* prefix, int n, const char* suffix) {
            std::string id(prefix);
            id += std::to_string(n);
            id += "_";
            id += suffix;
            return params_.find(id);
        };
        static const char* eqSuffix[7] = {"on", "type", "freq", "gain", "q", "slope", "ch"};
        static const char* deqSuffix[9] = {"on", "type", "freq", "q", "thresh",
                                          "range", "atk", "rel", "ch"};
        static const char* dynSuffix[6] = {"on", "thresh", "ratio", "atk", "rel", "gain"};
        static const char* excSuffix[3] = {"drive", "mix", "mode"};
        for (int n = 0; n < 8; ++n)
            for (int k = 0; k < 7; ++k)
                eqIdx_[static_cast<std::size_t>(n)][static_cast<std::size_t>(k)] =
                    findBand("eq", n + 1, eqSuffix[k]);
        for (int n = 0; n < 4; ++n) {
            for (int k = 0; k < 9; ++k)
                deqIdx_[static_cast<std::size_t>(n)][static_cast<std::size_t>(k)] =
                    findBand("deq", n + 1, deqSuffix[k]);
            for (int k = 0; k < 6; ++k)
                dynIdx_[static_cast<std::size_t>(n)][static_cast<std::size_t>(k)] =
                    findBand("dyn", n + 1, dynSuffix[k]);
            for (int k = 0; k < 3; ++k)
                excIdx_[static_cast<std::size_t>(n)][static_cast<std::size_t>(k)] =
                    findBand("exc", n + 1, excSuffix[k]);
            imgIdx_[static_cast<std::size_t>(n)] = findBand("img", n + 1, "width");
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
        sr = context.sampleRate > 0.0 ? context.sampleRate : kDefaultSampleRate;
        maxBlock = std::max(1, context.maxBlockSize);

        eq.prepare(sr);
        deq.prepare(sr);
        dyn.prepare(sr);
        exc.prepare(sr, maxBlock);
        img.prepare(sr);
        supa_.prepare(sr, maxBlock);
        lim.prepare(sr);
        dither.reset();
        inMeter.prepare(sr, 2);
        outMeter.prepare(sr, 2);

        // Compare's dry tap must cover the full worst-case latency at the
        // highest supported rate (linear-phase EQ + dynamics lookahead +
        // maximizer oversampling/lookahead + Supa Level STFT).
        dryDelayL.assign(65536, 0.0f);
        dryDelayR.assign(65536, 0.0f);
        dryWrite = 0;
        workL.assign(static_cast<std::size_t>(maxBlock), 0.0f);
        workR.assign(static_cast<std::size_t>(maxBlock), 0.0f);

        compareMix = b(kCompare) ? 1.0f : 0.0f;
        matchGainSmoothed = 1.0f;
        corrLR = corrLL = corrRR = 0.0;

        dcR = static_cast<float>(std::exp(-2.0 * 3.14159265358979323846 * 5.0 / sr));
        for (int ch = 0; ch < 2; ++ch) {
            dcX[ch] = dcY[ch] = 0.0;
            dcX1[ch] = dcY1[ch] = 0.0f;
        }

        readModuleParams();
        updateLatency();
        scope_.clear();
        prepared_ = true;
    }

    void reset() override {
        if (!prepared_) return;
        eq.reset();
        deq.reset();
        dyn.reset();
        exc.reset();
        img.reset();
        supa_.reset();
        supaWasOn_ = false;
        lim.reset();
        dither.reset();
        inMeter.resetIntegrated();
        outMeter.resetIntegrated();
        std::fill(dryDelayL.begin(), dryDelayL.end(), 0.0f);
        std::fill(dryDelayR.begin(), dryDelayR.end(), 0.0f);
        dryWrite = 0;
        for (int ch = 0; ch < 2; ++ch) {
            dcX[ch] = dcY[ch] = 0.0;
            dcX1[ch] = dcY1[ch] = 0.0f;
        }
        corrLR = corrLL = corrRR = 0.0;
        scope_.clear();
    }

    int latencySamples() const override {
        return latency_.load(std::memory_order_relaxed);
    }

    // -------------------------------------------------------------- process --
    OPK_NONBLOCKING void process(const ProcessContext&, const AudioBlock& audio,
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

        const int numCh = audio.numChannels;
        const int total = audio.numFrames;
        if (numCh == 0 || total == 0) return;

        // Sanitize NaN/Inf so the loudness/correlation accumulators cannot be
        // poisoned permanently by one bad sample.
        for (int ch = 0; ch < numCh; ++ch)
            for (int i = 0; i < total; ++i)
                if (!std::isfinite(audio.channels[ch][i])) audio.channels[ch][i] = 0.0f;

        for (int start = 0; start < total; start += maxBlock) {
            const int n = std::min(maxBlock, total - start);
            float* l = audio.channels[0] + start;
            float* r = numCh > 1 ? audio.channels[1] + start : nullptr;
            if (numCh == 1) {
                std::copy(l, l + n, workL.begin());
                std::copy(l, l + n, workR.begin());
                l = workL.data();
                r = workR.data();
            }

            readModuleParams();
            updateLatency();

            // ---- Global DC blockers (5 Hz).
            for (int i = 0; i < n; ++i) {
                const float xL = l[i];
                l[i] = xL - dcX1[0] + dcR * dcY1[0];
                dcX1[0] = xL;
                dcY1[0] = l[i];
                const float xR = r[i];
                r[i] = xR - dcX1[1] + dcR * dcY1[1];
                dcX1[1] = xR;
                dcY1[1] = r[i];
            }
            for (int i = 0; i < n; ++i) {
                const double xL = static_cast<double>(l[i]);
                const double yL = xL - dcX[0] + dcR * dcY[0];
                dcX[0] = xL;
                dcY[0] = yL;
                l[i] = static_cast<float>(yL);
                const double xR = static_cast<double>(r[i]);
                const double yR = xR - dcX[1] + dcR * dcY[1];
                dcX[1] = xR;
                dcY[1] = yR;
                r[i] = static_cast<float>(yR);
            }

            // ---- Input: loudness meter, peaks, dry copy for Compare.
            {
                const float* in[2] = {l, r};
                inMeter.process(in, 2, n);
                float pl = 0.0f, pr = 0.0f;
                for (int i = 0; i < n; ++i) {
                    pl = std::max(pl, std::abs(l[i]));
                    pr = std::max(pr, std::abs(r[i]));
                }
                inPeak[0].store(pl, std::memory_order_relaxed);
                inPeak[1].store(pr, std::memory_order_relaxed);
                const int dlen = static_cast<int>(dryDelayL.size());
                for (int i = 0; i < n; ++i) {
                    const int w = (dryWrite + i) % dlen;
                    dryDelayL[static_cast<std::size_t>(w)] = l[i];
                    dryDelayR[static_cast<std::size_t>(w)] = r[i];
                }
            }

            // ---- Modules in the default order.
            if (b(kEqOn)) eq.process(l, r, n);
            if (b(kDeqOn)) deq.process(l, r, n);
            if (b(kDynOn)) dyn.process(l, r, n);
            if (b(kExcOn)) exc.process(l, r, n);
            if (b(kImgOn)) img.process(l, r, n);

            // ---- Supa Level spectral balancer.
            processSupa(l, r, n);

            // ---- Output trim (pre-maximizer drive) then maximizer.
            const float trim = gainFromDb(p(kOutputTrim));
            if (std::abs(trim - 1.0f) > 1.0e-6f)
                for (int i = 0; i < n; ++i) {
                    l[i] *= trim;
                    r[i] *= trim;
                }

            const float ceilingLin = gainFromDb(p(kMaxCeiling));
            if (b(kMaxOn)) lim.process(l, r, n);

            // ---- Loudness of the master.
            {
                const float* out[2] = {l, r};
                outMeter.process(out, 2, n);
            }

            // ---- Compare: input, latency-aligned and loudness-matched.
            {
                const float inSt = inMeter.shortTerm();
                const float outSt = outMeter.shortTerm();
                if (inSt > -60.0f && outSt > -60.0f)
                    matchDb.store(std::clamp(outSt - inSt, -24.0f, 24.0f),
                                  std::memory_order_relaxed);
                const float targetGain = gainFromDb(matchDb.load(std::memory_order_relaxed));
                const float want = b(kCompare) ? 1.0f : 0.0f;
                const float stepMix = 1.0f / (0.020f * static_cast<float>(sr));
                const float gainCoef = std::exp(-1.0f / (0.2f * static_cast<float>(sr)));
                const int dlen = static_cast<int>(dryDelayL.size());
                const int latency = latency_.load(std::memory_order_relaxed);
                if (compareMix > 0.0f || want > 0.0f) {
                    for (int i = 0; i < n; ++i) {
                        compareMix = want > compareMix
                                         ? std::min(want, compareMix + stepMix)
                                         : std::max(want, compareMix - stepMix);
                        matchGainSmoothed =
                            targetGain + (matchGainSmoothed - targetGain) * gainCoef;
                        const int rd = (dryWrite + i - latency + 2 * dlen) % dlen;
                        const float dl = dryDelayL[static_cast<std::size_t>(rd)] *
                                         matchGainSmoothed;
                        const float dr = dryDelayR[static_cast<std::size_t>(rd)] *
                                         matchGainSmoothed;
                        l[i] += compareMix * (dl - l[i]);
                        r[i] += compareMix * (dr - r[i]);
                    }
                } else {
                    matchGainSmoothed = targetGain;
                }
                dryWrite = (dryWrite + n) % dlen;
            }

            // ---- Dither last.
            if (b(kDitherOn))
                for (int i = 0; i < n; ++i) {
                    l[i] = dither.processSample(0, l[i]);
                    r[i] = dither.processSample(1, r[i]);
                }

            // ---- Final safety clamp and over-ceiling metering.
            {
                const float limit = b(kMaxOn) ? ceilingLin : 1.0f;
                const bool clamp = b(kMaxOn) && b(kMaxIspSafe);
                float over = 0.0f;
                for (int i = 0; i < n; ++i) {
                    const float al = std::abs(l[i]);
                    const float ar = std::abs(r[i]);
                    over = std::max(over, std::max(al, ar) - limit);
                    if (clamp) {
                        l[i] = std::clamp(l[i], -limit, limit);
                        r[i] = std::clamp(r[i], -limit, limit);
                    }
                }
                if (over > 0.0f) {
                    const float overDbNow =
                        gainToDb(1.0f + over / std::max(limit, 1.0e-6f));
                    outOverDb = std::max(outOverDb, overDbNow);
                    outOverLatch = true;
                }
            }

            // ---- Monitor/output utilities.
            {
                const float width = std::clamp(p(kMonWidth) / 100.0f, 0.0f, 2.0f);
                const float bal = std::clamp(p(kMonBalance) / 100.0f, -1.0f, 1.0f);
                const float gainL = bal > 0.0f ? (1.0f - bal) : 1.0f;
                const float gainR = bal < 0.0f ? (1.0f + bal) : 1.0f;
                const bool mono = b(kMonMono);
                const bool dim = b(kMonDim);
                const bool phL = b(kMonPhaseL);
                const bool phR = b(kMonPhaseR);
                const float dimGain = dim ? gainFromDb(-20.0f) : 1.0f;
                if (width != 1.0f || bal != 0.0f || mono || dim || phL || phR) {
                    for (int i = 0; i < n; ++i) {
                        float a = l[i] * gainL;
                        float c = r[i] * gainR;
                        if (phL) a = -a;
                        if (phR) c = -c;
                        if (mono) {
                            const float m = 0.5f * (a + c);
                            a = m;
                            c = m;
                        }
                        const float mid = 0.5f * (a + c);
                        const float side = 0.5f * (a - c) * width;
                        l[i] = (mid + side) * dimGain;
                        r[i] = (mid - side) * dimGain;
                    }
                }
            }

            // ---- What you hear: peaks, correlation, scope.
            {
                float pl = 0.0f, pr = 0.0f;
                const double k = std::exp(-static_cast<double>(n) / (0.3 * sr));
                double lr = 0.0, ll = 0.0, rr = 0.0;
                for (int i = 0; i < n; ++i) {
                    pl = std::max(pl, std::abs(l[i]));
                    pr = std::max(pr, std::abs(r[i]));
                    lr += static_cast<double>(l[i]) * r[i];
                    ll += static_cast<double>(l[i]) * l[i];
                    rr += static_cast<double>(r[i]) * r[i];
                    scope_.write(l[i], r[i]);
                }
                corrLR = corrLR * k + lr;
                corrLL = corrLL * k + ll;
                corrRR = corrRR * k + rr;
                const double den = std::sqrt(corrLL * corrRR);
                const float correlation =
                    den > 1.0e-9 ? static_cast<float>(corrLR / den) : 0.0f;

                meters_.setValue(meterOutL_, gainToDb(pl));
                meters_.setValue(meterOutR_, gainToDb(pr));
                meters_.setValue(meterMaxGr_,
                                 b(kMaxOn) ? lim.gainReductionDb() : 0.0f);
                meters_.setValue(meterCorr_, correlation);

                const float blockPeakDb =
                    gainToDb(std::max(pl, pr), -120.0f);
                outSamplePeakDb = std::max(outSamplePeakDb, blockPeakDb);
            }

            if (numCh == 1) {
                float* out = audio.channels[0] + start;
                for (int i = 0; i < n; ++i) out[i] = 0.5f * (l[i] + r[i]);
            }
        }
    }
    // --------------------------------------------------------------- params --
    void paramChanged(ParamIndex index, float plainValue) noexcept override {
        if (index < 0 || index >= kNumParams) return;
        targets_[static_cast<std::size_t>(index)].store(plainValue,
                                                        std::memory_order_relaxed);
        switch (index) {
            case kEqOn:
            case kEqMode:
            case kDynOn:
            case kDynLook:
            case kExcOn:
            case kMaxOn:
            case kSlOn:
                if (prepared_) updateLatency();
                break;
            default:
                break;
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
        if (prepared_) updateLatency();
        return true;
    }

  private:
    float p(Param param) const noexcept {
        return targets_[static_cast<std::size_t>(param)].load(std::memory_order_relaxed);
    }
    bool b(Param param) const noexcept { return p(param) > 0.5f; }
    float pIdx(ParamIndex index) const noexcept {
        return targets_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed);
    }

    static float gainFromDb(float db) noexcept { return std::pow(10.0f, db * 0.05f); }
    static float gainToDb(float gain, float floor = -120.0f) noexcept {
        return std::max(floor, 20.0f * std::log10(std::max(gain, 1.0e-6f)));
    }

    std::array<dsp::EqBand, 8> eqBandsNow() const noexcept {
        std::array<dsp::EqBand, 8> bands;
        for (int n = 0; n < 8; ++n) {
            const auto& q = eqIdx_[static_cast<std::size_t>(n)];
            bands[static_cast<std::size_t>(n)] = {
                pIdx(q[0]) > 0.5f, static_cast<int>(pIdx(q[1])), pIdx(q[2]), pIdx(q[3]),
                pIdx(q[4]), static_cast<int>(pIdx(q[5])), static_cast<int>(pIdx(q[6]))};
        }
        return bands;
    }

    void readModuleParams() noexcept {
        eq.setLinearPhase(static_cast<int>(p(kEqMode)) == 1);
        if (b(kEqOn)) eq.setBands(eqBandsNow());

        if (b(kDeqOn)) {
            std::array<dsp::DynEqBand, 4> bands;
            for (int n = 0; n < 4; ++n) {
                const auto& q = deqIdx_[static_cast<std::size_t>(n)];
                bands[static_cast<std::size_t>(n)] = {
                    pIdx(q[0]) > 0.5f, static_cast<int>(pIdx(q[1])), pIdx(q[2]), pIdx(q[3]),
                    pIdx(q[4]), pIdx(q[5]), pIdx(q[6]), pIdx(q[7]),
                    static_cast<int>(pIdx(q[8]))};
            }
            deq.setBands(bands);
        }

        if (b(kDynOn)) {
            std::array<dsp::DynBand, 4> bands;
            for (int k = 0; k < 4; ++k) {
                const auto& q = dynIdx_[static_cast<std::size_t>(k)];
                bands[static_cast<std::size_t>(k)] = {
                    pIdx(q[0]) > 0.5f, pIdx(q[1]), pIdx(q[2]), pIdx(q[3]), pIdx(q[4]),
                    pIdx(q[5])};
            }
            dyn.setParams(1 + static_cast<int>(p(kDynBands)), p(kDynX1), p(kDynX2),
                          p(kDynX3), p(kDynKnee), static_cast<int>(p(kDynDetect)) == 1,
                          p(kDynMix), p(kDynLook), p(kDynHold), p(kDynRange), b(kDynAutoRel),
                          b(kDynAutoGain), p(kDynAmount), p(kDynScHpf), bands);
            dyn.setSolo(static_cast<int>(p(kDynSolo)));
        }

        if (b(kExcOn)) {
            std::array<dsp::ExcBand, 4> bands;
            for (int k = 0; k < 4; ++k) {
                const auto& q = excIdx_[static_cast<std::size_t>(k)];
                bands[static_cast<std::size_t>(k)] = {
                    pIdx(q[0]), pIdx(q[1]), static_cast<int>(pIdx(q[2]))};
            }
            exc.setParams(1 + static_cast<int>(p(kExcBands)), p(kExcX1), p(kExcX2),
                          p(kExcX3), bands);
            exc.setSolo(static_cast<int>(p(kExcSolo)));
        }

        if (b(kImgOn)) {
            std::array<float, 4> w {};
            for (int k = 0; k < 4; ++k)
                w[static_cast<std::size_t>(k)] = pIdx(imgIdx_[static_cast<std::size_t>(k)]);
            img.setParams(1 + static_cast<int>(p(kImgBands)), p(kImgX1), p(kImgX2),
                          p(kImgX3), w, p(kImgMono));
            img.setSolo(static_cast<int>(p(kImgSolo)));
        }

        fx::LookaheadLimiter::Params lp;
        lp.thresholdDb = p(kMaxThresh);
        lp.ceilingDb = p(kMaxCeiling);
        lp.releaseMs = p(kMaxRelease);
        lp.mode = static_cast<fx::LookaheadLimiter::Mode>(
            std::clamp(static_cast<int>(p(kMaxMode)), 0, 2));
        lp.transient = p(kMaxTransient);
        lp.link = p(kMaxLink);
        lim.setParams(lp);
        lim.setDetectFactor(2 << std::clamp(static_cast<int>(p(kMaxOversample)), 0, 3));

        dither.setBits(static_cast<int>(p(kDitherBits)) == 1 ? 24 : 16);
        dither.setShaped(b(kDitherShaped));
        dither.setAutoBlank(b(kDitherAutoBlank));
    }

    void processSupa(float* l, float* r, int n) noexcept {
        const bool supaOn = b(kSlOn);
        if (supaOn && !supaWasOn_) supa_.reset();
        supaWasOn_ = supaOn;
        if (!supaOn) {
            meters_.setValue(meterSlTruePeak_, -140.0f);
            meters_.setValue(meterSlMatch_, 0.0f);
            meters_.setValue(meterSlLimit_, 0.0f);
            return;
        }
        supalevel::dsp::SupaLevelEngine::Params sp;
        sp.recover = p(kSlRecover);
        sp.tame = p(kSlTame);
        sp.bias = p(kSlBias);
        sp.brighten = p(kSlBrighten);
        sp.boost = p(kSlBoost);
        sp.listen = static_cast<int>(p(kSlListen) + 0.5f);
        sp.limit = b(kSlLimit);
        sp.outGainDb = p(kSlOutGain);
        sp.link = b(kSlLink);
        sp.minPhase = b(kSlMinPhase);
        sp.punch = b(kSlPunch);
        sp.earWeighting = b(kSlEarWt);
        sp.loudMatch = b(kSlLoudMatch);
        sp.toneLearn = b(kSlToneLearn);
        supa_.setParams(sp);
        supa_.process(l, r, n);
        meters_.setValue(meterSlTruePeak_, static_cast<float>(supa_.truePeakDb()));
        meters_.setValue(meterSlMatch_, static_cast<float>(supa_.matchDb()));
        meters_.setValue(meterSlLimit_, supa_.limitActive() ? 1.0f : 0.0f);
    }

    void updateLatency() noexcept {
        const int dynLook = b(kDynOn)
                                ? static_cast<int>(std::lround(
                                      std::clamp(p(kDynLook), 0.0f, 20.0f) * 0.001f *
                                      static_cast<float>(sr)))
                                : 0;
        const int eqLat = (b(kEqOn) && static_cast<int>(p(kEqMode)) == 1)
                              ? dsp::LinearPhaseFir::latency
                              : 0;
        const int want = (b(kExcOn) ? exc.latencySamples() : 0) +
                         (b(kMaxOn) ? lim.latencySamples() : 0) + dynLook + eqLat +
                         (b(kSlOn) ? supa_.latencySamples() : 0);
        latency_.store(want, std::memory_order_relaxed);
    }

    // -------------------------------------------------------------- members --
    ParamRegistry params_;
    MeterRegistry meters_;
    MeterIndex meterOutL_ = kInvalidMeter;
    MeterIndex meterOutR_ = kInvalidMeter;
    MeterIndex meterMaxGr_ = kInvalidMeter;
    MeterIndex meterCorr_ = kInvalidMeter;
    MeterIndex meterSlTruePeak_ = kInvalidMeter;
    MeterIndex meterSlMatch_ = kInvalidMeter;
    MeterIndex meterSlLimit_ = kInvalidMeter;
    Scope scope_;

    std::array<std::atomic<float>, kNumParams> targets_ {};

    std::array<std::array<ParamIndex, 7>, 8> eqIdx_ {};
    std::array<std::array<ParamIndex, 9>, 4> deqIdx_ {};
    std::array<std::array<ParamIndex, 6>, 4> dynIdx_ {};
    std::array<std::array<ParamIndex, 3>, 4> excIdx_ {};
    std::array<ParamIndex, 4> imgIdx_ {};

    dsp::EqModule eq;
    dsp::DynEqModule deq;
    dsp::DynamicsModule dyn;
    dsp::ExciterModule exc;
    dsp::ImagerModule img;
    fx::LookaheadLimiter lim;
    fx::Dither dither;
    supalevel::dsp::SupaLevelEngine supa_;
    bool supaWasOn_ = false;

    fx::LoudnessMeter inMeter, outMeter;
    std::array<std::atomic<float>, 2> inPeak {};

    std::vector<float> dryDelayL, dryDelayR;
    int dryWrite { 0 };
    float compareMix { 0.0f };
    float matchGainSmoothed { 1.0f };
    std::atomic<float> matchDb { 0.0f };

    float dcR { 0.9995f };
    double dcX[2] {}, dcY[2] {};
    float dcX1[2] {}, dcY1[2] {};
    double corrLR { 0.0 }, corrLL { 0.0 }, corrRR { 0.0 };

    std::vector<float> workL, workR;
    std::atomic<int> latency_ { 0 };
    float outOverDb { 0.0f };
    bool outOverLatch { false };
    float outSamplePeakDb { -120.0f };

    double sr { 48000.0 };
    int maxBlock { 512 };
    bool prepared_ { false };
};

} // namespace opk::plugins
