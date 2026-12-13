#pragma once
// One dynamic EQ band + the shared lookahead delay.
//
// Lookahead architecture (important for chains):
//   - the DETECTOR reads the undelayed plugin input,
//   - the AUDIO path goes through ONE LookaheadDelay for the whole plugin,
//   - every band's gain is computed from the undelayed signal and applied to
//     the delayed audio, so latency is constant and does not add per band.
// Consequence: bands detect on the plugin input, not on the output of the
// previous band.
//
// Shapes: Bell, Low Shelf, High Shelf, Low Cut (HighPass), High Cut (LowPass)
// (HighPass), Notch, Band Pass, Tilt Shelf, Flat Tilt, All Pass. Slopes are
// realised by cascading 12 dB/oct sections (bell/tilt stay single-section).
// Placement: Stereo, Mid, Side, Left, Right.

#include "MatchedBiquad.h"
#include "Svf.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace dyneq {

// ---------------------------------------------------------------- delay ----
class LookaheadDelay {
public:
    void prepare(double sampleRate, int numChannels, double maxMs) {
        fs_ = sampleRate;
        numCh_ = numChannels;
        maxDelay_ = static_cast<int>(std::ceil(maxMs * 1e-3 * sampleRate));
        size_ = maxDelay_ + 1;
        buf_.assign(static_cast<size_t>(numCh_), std::vector<float>(static_cast<size_t>(size_), 0.0f));
        w_ = 0;
        delay_ = oldDelay_ = 0;
        xfadeLeft_ = 0;
        xfadeLen_ = std::max(1, static_cast<int>(std::lround(fs_ * 0.005))); // 5 ms
        pristine_ = true;
    }
    // Runtime changes crossfade to avoid clicks. Hosts should still re-read latency
    // only at safe points; reported latency follows the target delay.
    void setDelaySamples(int d) {
        d = std::clamp(d, 0, maxDelay_);
        if (d == delay_) return;
        if (pristine_) {
            delay_ = oldDelay_ = d;
            xfadeLeft_ = 0;
            return;
        }
        if (xfadeLeft_ > 0) oldDelay_ = currentDelayForXfade();
        else oldDelay_ = delay_;
        delay_ = d;
        xfadeLeft_ = xfadeLen_;
    }
    void setDelayMs(double ms) { setDelaySamples(static_cast<int>(std::lround(ms * 1e-3 * fs_))); }
    int latencySamples() const { return delay_; }
    int maxDelaySamples() const { return maxDelay_; }
    void reset() {
        for (auto& b : buf_) std::fill(b.begin(), b.end(), 0.0f);
        w_ = 0;
        oldDelay_ = delay_;
        xfadeLeft_ = 0;
        pristine_ = true;
    }

    void process(float* const* ch, int n) {
        if (maxDelay_ == 0) return;
        pristine_ = false;
        for (int i = 0; i < n; ++i) {
            const int oldD = xfadeLeft_ > 0 ? oldDelay_ : delay_;
            const int newD = delay_;
            int rOld = w_ - oldD;
            int rNew = w_ - newD;
            if (rOld < 0) rOld += size_;
            if (rNew < 0) rNew += size_;
            const bool doXfade = xfadeLeft_ > 0;
            const double tNew = doXfade ? 1.0 - static_cast<double>(xfadeLeft_) / static_cast<double>(xfadeLen_) : 1.0;
            for (int c = 0; c < numCh_; ++c) {
                auto& b = buf_[static_cast<size_t>(c)];
                b[static_cast<size_t>(w_)] = ch[c][i];
                const double outOld = b[static_cast<size_t>(rOld)];
                const double outNew = b[static_cast<size_t>(rNew)];
                ch[c][i] = static_cast<float>(doXfade ? (outOld + (outNew - outOld) * tNew) : outNew);
            }
            if (doXfade) {
                --xfadeLeft_;
                if (xfadeLeft_ == 0) oldDelay_ = delay_;
            }
            if (++w_ == size_) w_ = 0;
        }
    }

private:
    int currentDelayForXfade() const {
        if (xfadeLeft_ <= 0) return delay_;
        const double tNew = 1.0 - static_cast<double>(xfadeLeft_) / static_cast<double>(xfadeLen_);
        return static_cast<int>(std::lround(oldDelay_ + (delay_ - oldDelay_) * tNew));
    }

    std::vector<std::vector<float>> buf_;
    double fs_ = 48000.0;
    int numCh_ = 0, maxDelay_ = 0, size_ = 1, w_ = 0, delay_ = 0;
    int oldDelay_ = 0, xfadeLeft_ = 0, xfadeLen_ = 240;
    bool pristine_ = true;
};

// ----------------------------------------------------------------- band ----
// Down: signal above threshold pushes the band gain DOWN (compressor).
// Up:   signal above threshold pushes the band gain UP (upward expander-like boost).
// Expand: signal below threshold pushes the band gain DOWN (downward expander).
// Static: plain EQ band, detector not run.
enum class DynMode { Static, Down, Up, Expand };
enum class DetectorMode { Peak, Rms };
enum class DetectorChannel { StereoLink, PerChannel, MidSide };
enum class BandChannel { Stereo, Mid, Side, Left, Right };
// Svf: TPT filter, safe under fast modulation, cramps near Nyquist.
// Matched: magnitude-matched biquad (see MatchedBiquad.h), tracks the analog
//          shape much better near Nyquist for bells/shelves. Coefficients are
//          interpolated when fc/Q/type change to avoid TDF-II state/coeff
//          mismatch blow-ups; gain-only changes remain immediate.
enum class EqEngine { Svf, Matched };

struct BandParams {
    FilterType type = FilterType::Bell;
    double freqHz = 1000.0, q = 1.0, gainDb = 0.0;
    DynMode mode = DynMode::Static;
    DetectorMode detector = DetectorMode::Rms;
    DetectorChannel detectorChannel = DetectorChannel::StereoLink;
    BandChannel channel = BandChannel::Stereo;
    EqEngine engine = EqEngine::Svf;
    double thresholdDb = -30.0;
    double ratio = 4.0;     // >= 1
    double kneeDb = 6.0;    // >= 0
    double rangeDb = 12.0;  // max dynamic movement, >= 0
    double attackMs = 5.0, releaseMs = 100.0;
    double slopeDbPerOct = 12.0; // 12..144 for cuts, 6..48 for shelves
    bool solo = false;
    // Optional per-band sidechain filter, applied to the detector input before
    // the band-matched detector filter. Only active when the caller marks the
    // detector source as the external sidechain (process(..., true)).
    bool scFilterOn = false;
    FilterType scFilterType = FilterType::HighPass;
    double scFilterFreq = 1000.0, scFilterQ = 0.70710678;
    // Which channels the band processes (bit c = channel c). Default: all.
    // Used for surround speaker placement; ignored by the stereo Mid/Side and
    // Left/Right placement modes.
    uint32_t channelMask = 0xFFFFFFFFu;
};

class DynamicBand {
public:
    // Up to 7.1.4 / any 8-channel surround layout. Stereo paths (Mid/Side,
    // pan, width) still use the first two channels; everything else runs on
    // every channel selected by BandParams::channelMask.
    static constexpr int kMaxChannels = 8;
    // 12 sections cover the 144 dB/oct Brickwall cut cascade; Flat Tilt uses
    // 12 first-order shelves (one per ~octave), which measured 0.13 dB
    // worst-case deviation from a straight line over 20 Hz-20 kHz at 48 kHz.
    static constexpr int kMaxSections = 12;
    static constexpr int kFlatTiltSections = 12;
    static constexpr int kUpdateInterval = 16; // samples between coefficient updates

private:
    struct ChannelState; // defined below; needed by member signatures above it
public:

    void prepare(double sampleRate, int numChannels) {
        fs_ = sampleRate;
        numCh_ = std::clamp(numChannels, 1, kMaxChannels);
        coeffRampSamples_ = std::max(1, static_cast<int>(std::lround(fs_ * 0.005))); // 5 ms
        smoothCoef_ = 1.0 - std::exp(-(double)kSmoothTick / (0.010 * fs_));
        // Force a full re-derivation: the cached coefficients belong to the
        // previous sample rate.
        applyParams(params_, true);
        reset();
    }

    void setParams(const BandParams& p) { applyParams(p, false); }

private:
    // True when every field of `a` and `b` is equal. Used to skip the per-block
    // re-derivation of coefficients for unchanged parameters.
    static bool sameParams(const BandParams& a, const BandParams& b) {
        return a.type == b.type && a.freqHz == b.freqHz && a.q == b.q && a.gainDb == b.gainDb
            && a.mode == b.mode && a.detector == b.detector && a.detectorChannel == b.detectorChannel
            && a.channel == b.channel && a.engine == b.engine && a.thresholdDb == b.thresholdDb
            && a.ratio == b.ratio && a.kneeDb == b.kneeDb && a.rangeDb == b.rangeDb
            && a.attackMs == b.attackMs && a.releaseMs == b.releaseMs
            && a.slopeDbPerOct == b.slopeDbPerOct && a.solo == b.solo
            && a.scFilterOn == b.scFilterOn && a.scFilterType == b.scFilterType
            && a.scFilterFreq == b.scFilterFreq && a.scFilterQ == b.scFilterQ
            && a.channelMask == b.channelMask;
    }

    void applyParams(const BandParams& p, bool force) {
        if (!force && sameParams(p, params_)) return;
        const bool engineChanged = p.engine != params_.engine;
        const bool channelModeChanged = p.detectorChannel != params_.detectorChannel
                                        || p.channel != params_.channel;
        const bool detectorChanged = p.detector != params_.detector;
        const bool dynModeChanged = p.mode != params_.mode;
        const bool scFilterChanged = p.scFilterOn != params_.scFilterOn
            || p.scFilterType != params_.scFilterType || p.scFilterFreq != params_.scFilterFreq
            || p.scFilterQ != params_.scFilterQ;
        const bool shapeChanged = p.type != params_.type || p.freqHz != params_.freqHz
            || p.q != params_.q || p.slopeDbPerOct != params_.slopeDbPerOct || engineChanged;
        // Continuously-varying tone parameters are smoothed on the SVF path
        // (the matched path already ramps its coefficients). A shape or slope
        // change alters the section topology, so it snaps instead.
        const bool toneChanged = !force && p.type == params_.type && !engineChanged
            && p.slopeDbPerOct == params_.slopeDbPerOct
            && (p.freqHz != params_.freqHz || p.q != params_.q || p.gainDb != params_.gainDb);
        const BandParams old = params_;
        params_ = p;
        if (toneChanged && !usesMatched()) {
            if (!smoothActive_) {
                curFreq_ = old.freqHz;
                curQ_ = old.q;
                curGain_ = old.gainDb;
            }
            smoothActive_ = true;
            smoothTick_ = 0;
        } else if (force || shapeChanged) {
            smoothActive_ = false;
            curFreq_ = params_.freqHz;
            curQ_ = params_.q;
            curGain_ = params_.gainDb;
        }
        params_.ratio = std::max(1.0, p.ratio);
        params_.kneeDb = std::max(0.0, p.kneeDb);
        params_.rangeDb = std::max(0.0, p.rangeDb);
        params_.q = std::max(kMinQ, p.q);
        params_.slopeDbPerOct = std::clamp(p.slopeDbPerOct, 0.0, 144.0);
        if (!smoothActive_) {
            tanW_ = prewarp(p.freqHz, fs_);
            detCoeffs_ = designDetector(p.type, tanW_, params_.q);
            const double tau = std::clamp(6.0 / std::max(p.freqHz, 1.0), 0.5e-3, 50e-3);
            detDecay_ = std::exp(-1.0 / (tau * fs_));
        }
        atk_ = std::exp(-1.0 / (std::max(p.attackMs, 0.01) * 1e-3 * fs_));
        rel_ = std::exp(-1.0 / (std::max(p.releaseMs, 0.01) * 1e-3 * fs_));
        if (scFilterChanged) {
            if (params_.scFilterOn)
                scCoeffs_ = designEq(params_.scFilterType, prewarp(params_.scFilterFreq, fs_),
                                     params_.scFilterQ, 0.0);
            // A type change swaps the coefficient topology; stale state clicks.
            if (!params_.scFilterOn || p.scFilterType != old.scFilterType)
                for (auto& f : scFilter_) f.reset();
        }
        if (engineChanged || channelModeChanged) {
            // The filter states were written under the old coefficients (or the
            // old L/R vs M/S layout); reusing them transients or clicks.
            for (auto& bank : eq_) for (auto& f : bank) f.reset();
            for (auto& bank : bq_) for (auto& f : bank) f.reset();
            for (auto& s : ch_) {
                s.env = s.ms = s.red = 0.0;
                s.levelDb = -100.0;
                for (int k = 0; k < kMaxSections; ++k) s.coeffRampLeft[k] = 0;
            }
        }
        if (engineChanged || channelModeChanged || detectorChanged || dynModeChanged) {
            // Peak <-> RMS have different envelope units; Down <-> Up reuse a
            // reduction as a boost. Start from rest.
            for (auto& f : det_) f.reset();
            for (auto& s : ch_) { s.env = s.ms = s.red = 0.0; }
        }
        updateCoeffs(shapeChanged && usesMatched());
        if ((engineChanged || channelModeChanged) && usesMatched()) {
            // The target was just redesigned for the new engine: snap to it
            // instead of overwriting it with the previous engine's coefficient.
            for (auto& s : ch_)
                for (int k = 0; k < kMaxSections; ++k) {
                    s.mCoeffsCur[k] = s.mCoeffs[k] = s.mCoeffsTgt[k];
                    s.coeffRampLeft[k] = 0;
                }
        }
    }

public:
    void reset() {
        smoothActive_ = false;
        smoothTick_ = 0;
        curFreq_ = params_.freqHz;
        curQ_ = params_.q;
        curGain_ = params_.gainDb;
        for (auto& bank : eq_) for (auto& f : bank) f.reset();
        for (auto& bank : bq_) for (auto& f : bank) f.reset();
        for (auto& f : det_) f.reset();
        for (auto& f : scFilter_) f.reset();
        counter_ = 0;
        for (auto& s : ch_) {
            s.env = s.ms = s.red = 0.0;
            s.levelDb = -100.0;
            s.gainNow = params_.gainDb;
            for (int k = 0; k < kMaxSections; ++k) s.coeffRampLeft[k] = 0;
            s.tiltTrim = s.tiltFrom = s.tiltTo = tiltTrimFor(s.gainNow);
            s.tiltLeft = 0;
            if (usesMatched()) {
                for (int k = 0; k < kMaxSections; ++k) {
                    s.mCoeffs[k] = designBiquadSection(k, s.gainNow);
                    s.mCoeffsCur[k] = s.mCoeffsTgt[k] = s.mCoeffs[k];
                }
            } else {
                for (int k = 0; k < kMaxSections; ++k)
                    s.coeffs[k] = designEq(sectionType(k), tanW_, sectionQ(k), sectionGain(k, s.gainNow));
            }
        }
        lastMatchedType_ = params_.type;
        lastMatchedFreq_ = params_.freqHz;
        lastMatchedQ_ = params_.q;
        lastMatchedSlope_ = params_.slopeDbPerOct;
    }

    // Current dynamic movement in dB (>= 0), for the UI. Channel 0 / linked.
    double reductionDb() const { return ch_[0].red; }
    double reductionDb(int ch) const { return ch_[std::clamp(ch, 0, kMaxChannels - 1)].red; }
    // Current total band gain in dB. Channel 0 / linked.
    double currentGainDb() const { return ch_[0].gainNow; }
    double currentGainDb(int ch) const { return ch_[std::clamp(ch, 0, kMaxChannels - 1)].gainNow; }
    // Post-band-filter detector level in dBFS. Lets the UI offer one-click
    // "auto threshold" instead of making the user guess a starting point.
    double detectorLevelDb() const { return ch_[0].levelDb; }
    double detectorLevelDb(int ch) const { return ch_[std::clamp(ch, 0, kMaxChannels - 1)].levelDb; }

    // Add this band's magnitude response (dB) at each frequency to ioDb.
    // Evaluated from the *target* parameters, not the smoothed in-flight
    // coefficients, so the result is correct even before any audio has run.
    // Coefficients are designed once per call, then evaluated per frequency.
    // Used by the linear-phase FIR designer and by tests.
    void addResponse(const double* freqs, float* ioDb, int count) const {
        const int nsec = sectionCount();
        const double tanW = prewarp(params_.freqHz, fs_);
        struct Sec {
            BiquadCoeffs m {};
            SvfCoeffs s {};
            double g = 0.0, kk = 0.0;
            bool matched = false;
        };
        Sec secs[kMaxSections];
        for (int k = 0; k < nsec; ++k) {
            Sec& sc = secs[k];
            if (params_.type == FilterType::FlatTilt) {
                sc.matched = true;
                sc.m = designFirstOrderShelf(flatTiltCorner(k), flatTiltStep(k, params_.gainDb), fs_);
            } else if (usesMatched()) {
                sc.matched = true;
                sc.m = designMatched(sectionType(k), params_.freqHz, params_.q,
                                     sectionGain(k, params_.gainDb), fs_);
            } else {
                sc.s = designEq(sectionType(k), tanW, sectionQFor(k, params_.q),
                                sectionGain(k, params_.gainDb));
                // finish() stores a1 = 1/(1+g(g+k)), a2 = g a1, a3 = g a2.
                sc.g = std::abs(sc.s.a2) > 1e-15 ? sc.s.a3 / sc.s.a2 : tanW;
                sc.kk = (std::abs(sc.g) > 1e-12 && std::abs(sc.s.a1) > 1e-15)
                    ? ((1.0 / sc.s.a1) - 1.0) / sc.g - sc.g
                    : 1.0 / std::max(params_.q, kMinQ);
            }
        }
        const double trim = params_.type == FilterType::FlatTilt
            ? tiltTrimFor(params_.gainDb) : 1.0;
        for (int i = 0; i < count; ++i) {
            const double w = 2.0 * kPi * std::clamp(freqs[i], 1.0, 0.499 * fs_) / fs_;
            const std::complex<double> z1 = std::polar(1.0, -w);
            const std::complex<double> z2 = z1 * z1;
            double magSq = trim * trim;
            for (int k = 0; k < nsec; ++k) {
                const Sec& sc = secs[k];
                if (sc.matched) {
                    magSq *= biquadMagSq(sc.m, w);
                } else {
                    const std::complex<double> D = (1.0 + sc.g * sc.kk + sc.g * sc.g)
                        + 2.0 * (sc.g * sc.g - 1.0) * z1
                        + (1.0 - sc.g * sc.kk + sc.g * sc.g) * z2;
                    const std::complex<double> lp = (sc.g * sc.g) * (1.0 + z1) * (1.0 + z1) / D;
                    const std::complex<double> bp = sc.g * (1.0 - z2) / D;
                    magSq *= std::norm(sc.s.m0 + sc.s.m1 * bp + sc.s.m2 * lp);
                }
            }
            ioDb[i] += (float)(10.0 * std::log10(std::max(magSq, 1e-30)));
        }
    }

    double responseDb(double f) const {
        float out[1] = { 0.0f };
        addResponse(&f, out, 1);
        return (double)out[0];
    }

    // audio: in/out, already delayed by the shared LookaheadDelay (if any).
    // detector: undelayed input (may be null -> uses audio, i.e. no lookahead).
    // detector and audio may alias; the detector sample is read first.
    // detectorIsSidechain: the detector input is the host sidechain, so the
    // per-band sidechain filter (if enabled) applies to it.
    void process(float* const* audio, const float* const* detector, int n,
                 bool detectorIsSidechain = false) {
        const bool dynamic = params_.mode != DynMode::Static;
        const bool twoCh = numCh_ == 2;
        const bool midSideDetect = params_.detectorChannel == DetectorChannel::MidSide && twoCh;
        const bool perChannelDetect = params_.detectorChannel == DetectorChannel::PerChannel;
        const bool midPlace = params_.channel == BandChannel::Mid && numCh_ >= 2;
        const bool sidePlace = params_.channel == BandChannel::Side && numCh_ >= 2;
        // MidSide detection means M/S processing when no explicit placement was
        // chosen; explicit Mid/Side/Left/Right placement overrides it. Only for
        // a true stereo bus: a surround band stays one filter per channel.
        const bool midSideAudio = params_.detectorChannel == DetectorChannel::MidSide
                                  && params_.channel == BandChannel::Stereo && twoCh;
        auto sane = [](float v) { return std::isfinite(v) ? v : 0.0f; };
        const bool scFilter = detectorIsSidechain && params_.scFilterOn;
        // Switching a band between program and sidechain leaves stale state in
        // the sidechain filter; clear it once instead of replaying it.
        if (scFilter != scWasActive_) {
            for (auto& f : scFilter_) f.reset();
            scWasActive_ = scFilter;
        }
        // Read one detector sample, optionally through the per-band sidechain
        // filter. Kept inline so the common (no filter) path is unchanged.
        auto detIn = [&](int c, int i) {
            double v = sane(detector ? detector[c][i] : audio[c][i]);
            if (scFilter) v = scFilter_[c].process(v, scCoeffs_);
            return v;
        };

        for (int i = 0; i < n; ++i) {
            if (smoothActive_ && ++smoothTick_ >= kSmoothTick) {
                smoothTick_ = 0;
                smoothStep();
            }
            if (dynamic) {
                if (midSideDetect) {
                    const double lDet = detIn(0, i);
                    const double rDet = detIn(1, i);
                    const double mIn = 0.5 * (lDet + rDet);
                    const double sIn = 0.5 * (lDet - rDet);
                    const double detVals[2] = { det_[0].process(mIn, detCoeffs_), det_[1].process(sIn, detCoeffs_) };
                    for (int k = 0; k < 2; ++k) updateReduction(ch_[k], detVals[k]);
                    for (int c = 2; c < kMaxChannels; ++c) ch_[c].red = ch_[0].red;
                } else if (perChannelDetect) {
                    for (int c = 0; c < numCh_; ++c) {
                        const double in = detIn(c, i);
                        updateReduction(ch_[c], det_[c].process(in, detCoeffs_));
                    }
                } else {
                    double peak = 0.0, sumSq = 0.0;
                    for (int c = 0; c < numCh_; ++c) {
                        const double in = detIn(c, i);
                        const double y = det_[c].process(in, detCoeffs_);
                        peak = std::max(peak, std::fabs(y));
                        sumSq += y * y;
                    }
                    const double linked = (params_.detector == DetectorMode::Peak)
                        ? peak : std::sqrt(std::max(0.0, sumSq / std::max(1, numCh_)));
                    updateReductionLinked(ch_[0], linked);
                    for (int c = 1; c < kMaxChannels; ++c) ch_[c].red = ch_[0].red;
                }

                // Both engines redesign at the same cadence: the SVF path
                // already smooths continuous changes over 10 ms, so per-sample
                // redesigns only burn CPU (a dynamic Brickwall cut was 68 % of
                // a core; the 16-sample cadence is inaudible).
                if (++counter_ >= kUpdateInterval) {
                    counter_ = 0;
                    updateCoeffs();
                }
            }

            if (midPlace || sidePlace || midSideAudio) {
                double m = 0.5 * (static_cast<double>(sane(audio[0][i])) + sane(audio[1][i]));
                double s = 0.5 * (static_cast<double>(sane(audio[0][i])) - sane(audio[1][i]));
                if (midSideAudio) { m = processChain(0, m); s = processChain(1, s); }
                else if (midPlace) m = processChain(0, m);
                else s = processChain(1, s);
                float outL = static_cast<float>(m + s);
                float outR = static_cast<float>(m - s);
                if (!std::isfinite(outL) || !std::isfinite(outR)) { reset(); outL = 0.0f; outR = 0.0f; }
                audio[0][i] = outL;
                audio[1][i] = outR;
            } else {
                const int first = params_.channel == BandChannel::Left ? 0
                                : params_.channel == BandChannel::Right ? std::min(1, numCh_ - 1) : 0;
                const int last = params_.channel == BandChannel::Left ? 0
                               : params_.channel == BandChannel::Right ? std::min(1, numCh_ - 1) : numCh_ - 1;
                // Explicit Left/Right placement names the channel; the
                // surround speaker mask only narrows a Stereo-placed band.
                const bool useMask = params_.channel == BandChannel::Stereo;
                for (int c = first; c <= last; ++c) {
                    if (useMask && (params_.channelMask & (1u << c)) == 0) continue;
                    float out = static_cast<float>(processChain(c, sane(audio[c][i])));
                    if (!std::isfinite(out)) { reset(); out = 0.0f; }
                    audio[c][i] = out;
                }
            }
        }
    }

private:
    // Smoothed values used for coefficient design on the SVF path. Outside a
    // ramp they equal the target parameters exactly.
    double effectiveQ() const {
        return (!usesMatched() && smoothActive_) ? curQ_ : params_.q;
    }
    double effectiveGainDb() const {
        return (!usesMatched() && smoothActive_) ? curGain_ : params_.gainDb;
    }

    int sectionCount() const {
        if (params_.type == FilterType::FlatTilt) return kFlatTiltSections;
        if (params_.type == FilterType::Tilt) return 2;
        return sectionsFor(params_.type, params_.slopeDbPerOct);
    }

    // Flat Tilt geometry: first-order shelves at log-spaced corners spanning
    // 5 Hz to just below Nyquist. The slope is referenced to the 10 Hz-30 kHz
    // span (clamped to Nyquist) so it does not change with sample rate, and a
    // scalar trim re-centres the line on the band frequency (0 dB at fc).
    double flatTiltRefSpan() const {
        const double high = std::min(0.45 * fs_, 30000.0);
        return std::max(1.0, std::log2(high / 10.0));
    }
    double flatTiltSpan() const {
        return std::max(1.0, std::log2(0.45 * fs_ / 5.0));
    }
    double flatTiltCorner(int k) const {
        const double low = 5.0, high = 0.45 * fs_;
        return low * std::pow(high / low, (k + 0.5) / kFlatTiltSections);
    }
    double flatTiltSlope(double totalGainDb) const { return totalGainDb / flatTiltRefSpan(); }
    double flatTiltStep(int, double totalGainDb) const {
        return flatTiltSlope(totalGainDb) * flatTiltSpan() / kFlatTiltSections;
    }
    double flatTiltTrimDb(double totalGainDb) const {
        const double f0 = std::sqrt(5.0 * 0.45 * fs_);
        return flatTiltSlope(totalGainDb) * (std::log2(f0 / params_.freqHz) - 0.5 * flatTiltSpan());
    }
    double tiltTrimFor(double totalGainDb) const {
        return params_.type == FilterType::FlatTilt
            ? std::pow(10.0, flatTiltTrimDb(totalGainDb) / 20.0) : 1.0;
    }

    // Butterworth Q distribution for cascaded cuts. A plain cascade of equal-Q
    // sections puts -6 dB (or worse) at the cutoff; Pro-Q uses a maximally flat
    // response, so 24 dB/oct must be the 4th-order Butterworth pair, etc.
    // The user Q scales the whole set, preserving the Q control.
    double sectionQ(int k) const { return sectionQFor(k, effectiveQ()); }
    // Pure version: response analysis must use the target Q, never the
    // smoothed in-flight value (which only advances while audio runs).
    double sectionQFor(int k, double q) const {
        if (params_.type == FilterType::LowPass || params_.type == FilterType::HighPass) {
            // N cascaded biquads = a 2N-order Butterworth. Q_k is the standard
            // 1/(2 cos((2k+1)pi/(4N))) distribution.
            const int order = std::clamp(sectionCount(), 1, kMaxSections);
            const int kk = std::clamp(k, 0, order - 1);
            const double qk = 1.0 / (2.0 * std::cos((2.0 * kk + 1.0) * kPi / (4.0 * order)));
            // The cascade's peak is the PRODUCT of the section peaks, so a
            // linear user-Q multiplier made a 144 dB/oct cut hit +400 dB at
            // Q=40. Applying the requested resonance as an order-th root keeps
            // the combined peak at the single-section value (Q=40 -> +32 dB),
            // and leaves the Butterworth set untouched at the default Q.
            const double user = std::pow(std::max(q, 0.1) / 0.70710678, 1.0 / (double)order);
            return qk * user;
        }
        return q;
    }

    bool usesMatched() const {
        // Flat Tilt is a first-order shelf cascade; there is no SVF form for
        // it, so it always runs on the biquad path regardless of engine.
        if (params_.type == FilterType::FlatTilt) return true;
        if (params_.engine != EqEngine::Matched) return false;
        return params_.type == FilterType::Bell
            || params_.type == FilterType::LowShelf
            || params_.type == FilterType::HighShelf
            || params_.type == FilterType::Tilt
            || params_.type == FilterType::FlatTilt;
    }

    FilterType sectionType(int k) const {
        if (params_.type == FilterType::Tilt)
            return k == 0 ? FilterType::LowShelf : FilterType::HighShelf;
        return params_.type;
    }

    BiquadCoeffs designBiquadSection(int k, double gainDb) const {
        if (params_.type == FilterType::FlatTilt)
            return designFirstOrderShelf(flatTiltCorner(k), flatTiltStep(k, gainDb), fs_);
        return designMatched(sectionType(k), params_.freqHz, params_.q, sectionGain(k, gainDb), fs_);
    }

    double sectionGain(int k, double totalGainDb) const {
        if (params_.type == FilterType::Tilt) {
            const double half = totalGainDb * 0.5;
            return k == 0 ? -half : half;
        }
        if (params_.type == FilterType::LowShelf || params_.type == FilterType::HighShelf
            || params_.type == FilterType::Bell)
            return totalGainDb / sectionCount();
        return 0.0;
    }

    double processChain(int c, double x) {
        const int nsec = sectionCount();
        ChannelState& st = ch_[c];
        if (usesMatched()) {
            for (int k = 0; k < nsec; ++k) {
                if (st.coeffRampLeft[k] > 0) {
                    const double t = 1.0 - static_cast<double>(st.coeffRampLeft[k]) / static_cast<double>(st.coeffRampLen[k]);
                    st.mCoeffs[k] = lerpCoeffs(st.mCoeffsCur[k], st.mCoeffsTgt[k], t);
                    --st.coeffRampLeft[k];
                    if (st.coeffRampLeft[k] == 0) st.mCoeffs[k] = st.mCoeffsTgt[k];
                }
                x = bq_[c][k].process(x, st.mCoeffs[k]);
            }
        } else {
            for (int k = 0; k < nsec; ++k)
                x = eq_[c][k].process(x, st.coeffs[k]);
        }
        if (params_.type == FilterType::FlatTilt) {
            // The trim must glide with the shelf coefficients: applying it
            // instantly while the shelves ramp clicks on gain jumps.
            if (st.tiltLeft > 0) {
                const double t = 1.0 - (double)st.tiltLeft / (double)st.tiltLen;
                st.tiltTrim = st.tiltFrom + (st.tiltTo - st.tiltFrom) * t;
                --st.tiltLeft;
                if (st.tiltLeft == 0) st.tiltTrim = st.tiltTo;
            }
            x *= st.tiltTrim;
        }
        return x;
    }

    void updateReduction(ChannelState& st, double filtered) {
        double level;
        if (params_.detector == DetectorMode::Peak) {
            st.env = std::max(std::fabs(filtered), st.env * detDecay_);
            level = st.env;
        } else {
            st.ms = st.ms * detDecay_ + (1.0 - detDecay_) * (filtered * filtered);
            level = std::sqrt(2.0 * st.ms);
        }
        const double levelDb = 6.020599913279624 * std::log2(std::max(level, 1e-9));
        st.levelDb = levelDb;
        const double target = computeAmount(levelDb);
        st.red = target + (target > st.red ? atk_ : rel_) * (st.red - target);
    }

    void updateReductionLinked(ChannelState& st, double level) {
        double db;
        if (params_.detector == DetectorMode::Peak) {
            st.env = std::max(level, st.env * detDecay_);
            db = st.env;
        } else {
            st.ms = st.ms * detDecay_ + (1.0 - detDecay_) * (level * level);
            db = std::sqrt(2.0 * st.ms);
        }
        const double levelDb = 6.020599913279624 * std::log2(std::max(db, 1e-9));
        st.levelDb = levelDb;
        const double target = computeAmount(levelDb);
        st.red = target + (target > st.red ? atk_ : rel_) * (st.red - target);
    }

    // Soft-knee dynamics curve, expressed as "dB of movement".
    // Down/Up: movement when level is above threshold.
    // Expand: movement when level is below threshold (downward expander).
    double computeAmount(double levelDb) const {
        const double w = params_.kneeDb;
        // Down is a compressor: gain = (1 - 1/R) * over. Up and Expand are
        // expanders: the ratio describes how much the level is stretched, so
        // the gain is (R - 1) * distance. Using the compressor slope for all
        // three made every expander cap out below 2:1.
        const double slope = (params_.mode == DynMode::Down)
            ? 1.0 - 1.0 / params_.ratio
            : params_.ratio - 1.0;
        if (params_.mode == DynMode::Expand) {
            const double under = params_.thresholdDb - levelDb;
            double amt;
            if (2.0 * under <= -w) amt = 0.0;
            else if (2.0 * under >= w) amt = slope * under;
            else {
                const double t = under + 0.5 * w;
                amt = slope * t * t / (2.0 * w);
            }
            return std::clamp(amt, 0.0, params_.rangeDb);
        }
        const double over = levelDb - params_.thresholdDb;
        double amt;
        if (2.0 * over <= -w) amt = 0.0;
        else if (2.0 * over >= w) amt = slope * over;
        else {
            const double t = over + 0.5 * w;
            amt = slope * t * t / (2.0 * w);
        }
        return std::clamp(amt, 0.0, params_.rangeDb);
    }

    struct ChannelState {
        double env = 0.0;
        double ms = 0.0;
        double red = 0.0;
        double gainNow = 0.0;
        double tiltTrim = 1.0, tiltFrom = 1.0, tiltTo = 1.0;
        int tiltLeft = 0, tiltLen = 1;
        double levelDb = -100.0;
        SvfCoeffs coeffs[kMaxSections]{};
        BiquadCoeffs mCoeffs[kMaxSections]{}, mCoeffsCur[kMaxSections]{}, mCoeffsTgt[kMaxSections]{};
        int coeffRampLeft[kMaxSections] = {}, coeffRampLen[kMaxSections] = {};
    };

    static inline BiquadCoeffs lerpCoeffs(const BiquadCoeffs& a, const BiquadCoeffs& b, double t) {
        BiquadCoeffs c;
        c.b0 = a.b0 + (b.b0 - a.b0) * t;
        c.b1 = a.b1 + (b.b1 - a.b1) * t;
        c.b2 = a.b2 + (b.b2 - a.b2) * t;
        c.a1 = a.a1 + (b.a1 - a.a1) * t;
        c.a2 = a.a2 + (b.a2 - a.a2) * t;
        return c;
    }

    void setMatchedTarget(ChannelState& s, int k, const BiquadCoeffs& target, int rampSamples) {
        // Re-arming an identical target restarts the ramp at t=0 every time it
        // is called. With small blocks that can stall the interpolation
        // completely (block size 1 never advances), so only re-arm on a real
        // target change; an in-flight ramp keeps progressing otherwise.
        if (target.b0 == s.mCoeffsTgt[k].b0 && target.b1 == s.mCoeffsTgt[k].b1
            && target.b2 == s.mCoeffsTgt[k].b2 && target.a1 == s.mCoeffsTgt[k].a1
            && target.a2 == s.mCoeffsTgt[k].a2)
            return;
        s.mCoeffsTgt[k] = target;
        if (rampSamples <= 0) {
            s.mCoeffsCur[k] = s.mCoeffsTgt[k];
            s.mCoeffs[k] = s.mCoeffsTgt[k];
            s.coeffRampLeft[k] = 0;
            s.coeffRampLen[k] = 1;
        } else {
            s.mCoeffsCur[k] = s.mCoeffs[k];
            s.coeffRampLeft[k] = rampSamples;
            s.coeffRampLen[k] = rampSamples;
        }
    }

    double gainForReduction(double red) const {
        const double base = effectiveGainDb();
        if (params_.mode == DynMode::Down) return base - red;
        if (params_.mode == DynMode::Up) return base + red;
        if (params_.mode == DynMode::Expand) return base - red;
        return base;
    }

    // One 10 ms one-pole step, evaluated every kSmoothTick samples while a
    // parameter ramp is in flight. Redesigns the sections from the smoothed
    // values so automation glides instead of stepping at block boundaries.
    void smoothStep() {
        const double a = smoothCoef_;
        const double prevF = curFreq_, prevQ = curQ_;
        curFreq_ += a * (params_.freqHz - curFreq_);
        curQ_ += a * (params_.q - curQ_);
        curGain_ += a * (params_.gainDb - curGain_);
        const double fTol = std::max(0.01, params_.freqHz * 1e-4);
        if (std::abs(params_.freqHz - curFreq_) < fTol
            && std::abs(params_.q - curQ_) < 1e-4
            && std::abs(params_.gainDb - curGain_) < 1e-4) {
            curFreq_ = params_.freqHz;
            curQ_ = params_.q;
            curGain_ = params_.gainDb;
            smoothActive_ = false;
        }
        if (curFreq_ != prevF || curQ_ != prevQ) {
            tanW_ = prewarp(curFreq_, fs_);
            detCoeffs_ = designDetector(params_.type, tanW_, curQ_);
            const double tau = std::clamp(6.0 / std::max(curFreq_, 1.0), 0.5e-3, 50e-3);
            detDecay_ = std::exp(-1.0 / (tau * fs_));
        }
        updateCoeffs();
    }

    void updateCoeffs(bool forceRamp = false) {
        const bool shapeChanged = forceRamp
            || params_.type != lastMatchedType_
            || params_.freqHz != lastMatchedFreq_
            || params_.q != lastMatchedQ_
            || params_.slopeDbPerOct != lastMatchedSlope_;
        const int ramp = shapeChanged ? coeffRampSamples_ : kUpdateInterval;
        const int nsec = sectionCount();
        // Only the channels this instance actually runs. The old loop paid for
        // all kMaxChannels states even on a mono/stereo bus.
        for (int c = 0; c < numCh_; ++c) {
            ChannelState& s = ch_[c];
            s.gainNow = gainForReduction(s.red);
            const double trimTarget = tiltTrimFor(s.gainNow);
            if (trimTarget != s.tiltTo) {
                s.tiltFrom = s.tiltTrim;
                s.tiltTo = trimTarget;
                s.tiltLeft = std::max(1, ramp);
                s.tiltLen = s.tiltLeft;
            }
            for (int k = 0; k < nsec; ++k) {
                const FilterType st = sectionType(k);
                const double g = sectionGain(k, s.gainNow);
                if (usesMatched()) {
                    const BiquadCoeffs target = designBiquadSection(k, s.gainNow);
                    setMatchedTarget(s, k, target, ramp);
                } else {
                    s.coeffs[k] = designEq(st, tanW_, sectionQ(k), g);
                    s.coeffRampLeft[k] = 0;
                }
            }
        }
        lastMatchedType_ = params_.type;
        lastMatchedFreq_ = params_.freqHz;
        lastMatchedQ_ = params_.q;
        lastMatchedSlope_ = params_.slopeDbPerOct;
    }

    BandParams params_;
    SvfCoeffs detCoeffs_;
    SvfCoeffs scCoeffs_;
    ChannelState ch_[kMaxChannels];
    Svf eq_[kMaxChannels][kMaxSections];
    Svf det_[kMaxChannels];
    Svf scFilter_[kMaxChannels];
    Biquad bq_[kMaxChannels][kMaxSections];
    double fs_ = 48000.0, tanW_ = 0.0;
    double detDecay_ = 0.99, atk_ = 0.99, rel_ = 0.99;
    int numCh_ = 1, counter_ = 0;
    // Matched coeff ramp: interpolates on fc/Q/type changes to keep TDF-II safe.
    int coeffRampSamples_ = 240; // ~5 ms @ 48k
    // SVF tone-parameter smoother (10 ms one-pole, evaluated every 8 samples).
    static constexpr int kSmoothTick = 8;
    double smoothCoef_ = 0.2;
    double curFreq_ = 1000.0, curQ_ = 1.0, curGain_ = 0.0;
    bool smoothActive_ = false;
    bool scWasActive_ = false;
    int smoothTick_ = 0;
    FilterType lastMatchedType_ = FilterType::Bell;
    double lastMatchedFreq_ = 0.0, lastMatchedQ_ = 0.0, lastMatchedSlope_ = 12.0;
};

} // namespace dyneq
