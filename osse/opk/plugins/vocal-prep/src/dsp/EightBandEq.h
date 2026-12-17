#pragma once
// Eight-band parametric EQ.
//
// Bell and shelf bands run on magnitude-matched biquads (MatchedBiquad.h),
// which track the analog prototype far better near Nyquist than a bilinear
// SVF. Matched coefficients are ramped by SmoothedBiquad across parameter
// changes so the TDF-II state never sees a step. Cuts and notch stay on the
// TPT SVF, which is inherently safe under modulation.
//
// Each band is on/off with a shape, frequency, gain and Q. Shapes cover the
// musical set: bell, low/high shelf, low/high cut (12 or 24 dB/oct) and notch.
// Coefficients are cached per band and only re-derived when the band settings
// actually change; zero-gain static bands are skipped in the audio path.

#include "EqBandSettings.h"
#include "EqHardware.h"
#include "MatchedBiquad.h"
#include "Svf.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>

namespace vocalprep {

class EqBand {
  public:
    void prepare(double sampleRate) {
        sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;
        // 5 ms coefficient ramps for the matched path and the TPT cuts/notch, the
        // same safety window the Param Eq DynamicBand uses for coefficient
        // changes. Band bypass also fades over this window.
        const int ramp = std::max(1, static_cast<int>(std::lround(sampleRate_ * 0.005)));
        matched_.setRampSamples(ramp);
        svfRampSamples_ = ramp;
        fadeInc_ = 1.0f / static_cast<float>(ramp);
        // Fixed, musical ballistics for the band dynamics.
        attackCoeff_ = 1.0f - std::exp(-1.0f / (0.008f * static_cast<float>(sampleRate_)));
        releaseCoeff_ = 1.0f - std::exp(-1.0f / (0.120f * static_cast<float>(sampleRate_)));
        // A new sample rate invalidates the cached designs and the states.
        prepared_ = false;
        reset();
    }

    void reset() {
        for (auto& state : state_) state.reset();
        matched_.reset();
        // Keep the designed response across a transport reset: reset() clears
        // SmoothedBiquad's target, so re-apply the cached one.
        matched_.setTarget(matchedTarget_, true);
        for (auto& ramp : svfRamps_) ramp.snapToTarget();
        env_ = 0.0f;
        gain_ = 1.0f;
        fade_ = settings_.on ? 1.0f : 0.0f;
    }

    void set(const EqBandSettings& settings) {
        EqBandSettings clamped = settings;
        clamped.freq = std::clamp(clamped.freq, 10.0f,
                                  static_cast<float>(sampleRate_ * 0.49));
        clamped.q = std::clamp(clamped.q, 0.05f, 40.0f);
        clamped.dynRatio = std::max(1.0f, clamped.dynRatio);
        clamped.dynRangeDb = std::clamp(clamped.dynRangeDb, 0.0f, 48.0f);

        // Fast path: the host calls set() for every band on every parameter
        // change. Re-deriving identical coefficients is pure CPU, and
        // re-arming the matched ramp would stall it at t = 0.
        if (prepared_ && sameSettings(clamped, settings_)) return;

        const bool typeChanged = clamped.type != settings_.type;
        const bool engineChanged = usesMatched(clamped.type) != usesMatched(settings_.type);
        const bool turnedOn = clamped.on && !settings_.on;
        settings_ = clamped;
        prepared_ = true;

        if (!settings_.dynOn) {
            env_ = 0.0f;
            gain_ = 1.0f;
        }
        updateCoefficients(typeChanged || engineChanged, turnedOn);
    }

    void process(float* x, int n) {
        const bool wantOn = settings_.on;
        // Fully faded-out bypass is an exact skip.
        if (!wantOn && fade_ <= 0.0f) return;
        // A settled static gain band at 0 dB is an exact identity. While a
        // coefficient ramp is in flight keep processing so a return to flat
        // glides instead of jumping to dry.
        const bool flatStatic = !settings_.dynOn && isGainShape(settings_.type)
            && settings_.gainDb == 0.0f;
        if (wantOn && flatStatic && fade_ >= 1.0f && !matched_.isRamping()) return;

        const bool matched = usesMatched(settings_.type);
        for (int i = 0; i < n; ++i) {
            // 5 ms bypass fade so toggling a band does not step the signal.
            if (wantOn) {
                if (fade_ < 1.0f) {
                    fade_ += fadeInc_;
                    if (fade_ > 1.0f) fade_ = 1.0f;
                }
            } else {
                if (fade_ > 0.0f) {
                    fade_ -= fadeInc_;
                    if (fade_ <= 0.0f) {
                        fade_ = 0.0f;
                        break; // remaining samples stay dry
                    }
                }
            }

            const float dry = x[i];
            double wet = static_cast<double>(dry);
            if (matched) {
                wet = matched_.process(wet);
            } else {
                for (int section = 0; section < sections_; ++section) {
                    wet = state_[static_cast<std::size_t>(section)].process(
                        wet, svfRamps_[static_cast<std::size_t>(section)].tick());
                }
            }

            if (!settings_.dynOn) {
                const float wetF = static_cast<float>(wet);
                x[i] = (fade_ >= 1.0f) ? wetF : dry + (wetF - dry) * fade_;
                continue;
            }

            // Envelope on the band output, then a soft-knee-free gain computer
            // clamped to the range. The gain rides the band's delta so the
            // rest of the signal is untouched.
            const float level = std::fabs(static_cast<float>(wet));
            env_ += (level - env_) * (level > env_ ? attackCoeff_ : releaseCoeff_);
            const float levelDb = 20.0f * std::log10(std::max(env_, 1.0e-6f));
            float reductionDb = 0.0f;
            if (levelDb > settings_.dynThresholdDb)
                reductionDb = (levelDb - settings_.dynThresholdDb) *
                              (1.0f - 1.0f / settings_.dynRatio);
            reductionDb = std::min(reductionDb, settings_.dynRangeDb);
            const float target = std::pow(10.0f, -reductionDb / 20.0f);
            gain_ += (target - gain_) * (target < gain_ ? attackCoeff_ : releaseCoeff_);
            const float shaped = dry + static_cast<float>(wet - static_cast<double>(dry)) * gain_;
            x[i] = (fade_ >= 1.0f) ? shaped : dry + (shaped - dry) * fade_;
        }
    }

    double magnitudeDb(double hz) const {
        if (!settings_.on) return 0.0;
        const double nyquist = sampleRate_ * 0.5;
        const double clamped = std::clamp(hz, 1.0, nyquist - 1.0);
        const double w = 2.0 * dyneq::kPi * clamped / sampleRate_;
        double db = 0.0;
        if (usesMatched(settings_.type)) {
            // Target coefficients, not the in-flight ramp, so the UI curve is
            // correct before any audio has run.
            db = 10.0 * std::log10(std::max(dyneq::biquadMagSq(matchedTarget_, w), 1.0e-20));
        } else {
            for (int section = 0; section < sections_; ++section)
                db += sectionMagnitudeDb(svfRamps_[static_cast<std::size_t>(section)].target, w);
        }
        return db;
    }

  private:
    static double sectionMagnitudeDb(const dyneq::SvfCoeffs& c, double w) {
        const std::complex<double> zi = std::polar(1.0, -w);
        const std::complex<double> a = 1.0 - c.a1 * zi;
        const std::complex<double> b = c.a2 * zi;
        const std::complex<double> cc = -c.a2 * zi;
        const std::complex<double> d = 1.0 - zi + c.a3 * zi;
        const std::complex<double> det = a * d - b * cc;
        if (std::abs(det) < 1.0e-18) return 0.0;
        const std::complex<double> v1 = (c.a2 * d - b * c.a3) / det;
        const std::complex<double> v2 = (a * c.a3 - cc * c.a2) / det;
        const std::complex<double> h = c.m0 + c.m1 * v1 + c.m2 * v2;
        return 20.0 * std::log10(std::max(std::abs(h), 1.0e-12));
    }

    static bool isGainShape(EqBandType type) {
        return type == EqBandType::Bell || type == EqBandType::LowShelf
            || type == EqBandType::HighShelf;
    }

    // Magnitude-matched designs track the analog prototype near Nyquist; the
    // SVF stays for cuts/notch, where its modulation safety matters most.
    static bool usesMatched(EqBandType type) { return isGainShape(type); }

    static dyneq::FilterType matchedType(EqBandType type) {
        switch (type) {
        case EqBandType::LowShelf: return dyneq::FilterType::LowShelf;
        case EqBandType::HighShelf: return dyneq::FilterType::HighShelf;
        default: return dyneq::FilterType::Bell;
        }
    }

    static bool sameSettings(const EqBandSettings& a, const EqBandSettings& b) {
        return a.on == b.on && a.type == b.type && a.freq == b.freq
            && a.gainDb == b.gainDb && a.q == b.q
            && a.dynOn == b.dynOn && a.dynThresholdDb == b.dynThresholdDb
            && a.dynRatio == b.dynRatio && a.dynRangeDb == b.dynRangeDb;
    }

    void updateCoefficients(bool shapeChanged, bool turnedOn) {
        const bool matched = usesMatched(settings_.type);
        const double tanW = dyneq::prewarp(settings_.freq, sampleRate_);
        const double q = settings_.q;
        const double gain = settings_.gainDb;
        dyneq::SvfCoeffs newCoeffs[kMaxSections]{};

        if (matched) {
            sections_ = 1;
            // 0 dB is exactly flat: force identity instead of trusting the
            // design's numerical residue.
            matchedTarget_ = gain == 0.0f
                ? dyneq::BiquadCoeffs{}
                : dyneq::designMatched(matchedType(settings_.type), settings_.freq,
                                       q, gain, sampleRate_);
        } else {
            switch (settings_.type) {
            // dyneq names the shapes by what they pass: HighPass is a low cut
            // and LowPass is a high cut.
            case EqBandType::LowCut12:
                sections_ = 1;
                newCoeffs[0] = dyneq::designEq(dyneq::FilterType::HighPass, tanW, q, 0.0);
                break;
            case EqBandType::HighCut12:
                sections_ = 1;
                newCoeffs[0] = dyneq::designEq(dyneq::FilterType::LowPass, tanW, q, 0.0);
                break;
            case EqBandType::LowCut24:
                sections_ = 2;
                designCut(newCoeffs, dyneq::FilterType::HighPass, tanW, q);
                break;
            case EqBandType::HighCut24:
                sections_ = 2;
                designCut(newCoeffs, dyneq::FilterType::LowPass, tanW, q);
                break;
            case EqBandType::Notch:
                sections_ = 1;
                newCoeffs[0] = dyneq::designEq(dyneq::FilterType::Notch, tanW, q, 0.0);
                break;
            default:
                sections_ = 0;
                break;
            }
        }

        if (shapeChanged || turnedOn) {
            // The state belongs to the old topology (or to the disabled band):
            // replaying it would click. Fade the new response in from dry and
            // reset the matched biquad so it ramps from identity.
            for (auto& state : state_) state.reset();
            matched_.reset();
            env_ = 0.0f;
            gain_ = 1.0f;
            fade_ = 0.0f;
        }
        if (matched) {
            matched_.setTarget(matchedTarget_, false);
        } else if (shapeChanged || turnedOn) {
            for (int section = 0; section < sections_; ++section)
                svfRamps_[static_cast<std::size_t>(section)].snap(
                    newCoeffs[static_cast<std::size_t>(section)]);
        } else {
            for (int section = 0; section < sections_; ++section)
                svfRamps_[static_cast<std::size_t>(section)].setTarget(
                    newCoeffs[static_cast<std::size_t>(section)], svfRampSamples_);
        }

        for (int section = sections_; section < kMaxSections; ++section)
            state_[static_cast<std::size_t>(section)].reset();
    }

    // Smoothed TPT-SVF coefficients: the SVF state is modulation-safe, but a
    // 5 ms linear ramp removes the zipper/click on automated cut/notch edges.
    struct SvfRamp {
        dyneq::SvfCoeffs applied{};
        dyneq::SvfCoeffs target{};
        dyneq::SvfCoeffs from{};
        int left = 0;
        int len = 1;

        static bool same(const dyneq::SvfCoeffs& a, const dyneq::SvfCoeffs& b) noexcept {
            return a.a1 == b.a1 && a.a2 == b.a2 && a.a3 == b.a3
                && a.m0 == b.m0 && a.m1 == b.m1 && a.m2 == b.m2;
        }
        void snap(const dyneq::SvfCoeffs& c) noexcept {
            applied = target = from = c;
            left = 0;
            len = 1;
        }
        void snapToTarget() noexcept {
            applied = target;
            from = applied;
            left = 0;
            len = 1;
        }
        void setTarget(const dyneq::SvfCoeffs& c, int samples) noexcept {
            if (same(c, target)) return;
            target = c;
            from = applied;
            len = std::max(1, samples);
            left = len;
        }
        const dyneq::SvfCoeffs& tick() noexcept {
            if (left > 0) {
                const double t = 1.0 - static_cast<double>(left) / static_cast<double>(len);
                applied.a1 = from.a1 + (target.a1 - from.a1) * t;
                applied.a2 = from.a2 + (target.a2 - from.a2) * t;
                applied.a3 = from.a3 + (target.a3 - from.a3) * t;
                applied.m0 = from.m0 + (target.m0 - from.m0) * t;
                applied.m1 = from.m1 + (target.m1 - from.m1) * t;
                applied.m2 = from.m2 + (target.m2 - from.m2) * t;
                --left;
                if (left == 0) applied = target;
            }
            return applied;
        }
    };

    void designCut(dyneq::SvfCoeffs* out, dyneq::FilterType type, double tanW, double q) {
        // Butterworth pair for the 24 dB/oct cut, scaled by the user's Q so the
        // knob still controls resonance around the default.
        static constexpr double kButterQ[2] = {0.54119610, 1.30656296};
        const double scale = q / 0.70710678;
        for (int section = 0; section < 2; ++section) {
            const double sectionQ = std::clamp(kButterQ[section] * scale, 0.05, 40.0);
            out[section] = dyneq::designEq(type, tanW, sectionQ, 0.0);
        }
    }

    static constexpr int kMaxSections = 2;

    EqBandSettings settings_{};
    SvfRamp svfRamps_[kMaxSections]{};
    dyneq::Svf state_[kMaxSections]{};
    // Bell/shelf are always one section, so one matched biquad per band.
    dyneq::BiquadCoeffs matchedTarget_{};
    dyneq::SmoothedBiquad matched_;
    int sections_ = 0;
    bool prepared_ = false;
    double sampleRate_ = 48000.0;
    int svfRampSamples_ = 240;
    float attackCoeff_ = 0.0f;
    float releaseCoeff_ = 0.0f;
    float env_ = 0.0f;
    float gain_ = 1.0f;
    float fade_ = 0.0f;
    float fadeInc_ = 1.0f / 240.0f;
};

class EightBandEq {
  public:
    static constexpr int kNumBands = 8;

    void prepare(double sampleRate) {
        sampleRate_ = sampleRate;
        for (auto& band : bands_) band.prepare(sampleRate);
    }

    void reset() {
        for (auto& band : bands_) band.reset();
    }

    // The hardware mode maps the modern band controls onto a classic unit's
    // detents, gain ranges and Q laws (see EqHardware.h). Re-applying the
    // stored raw settings keeps bands in sync when only the mode changes.
    void setHwMode(EqHwMode mode) {
        if (mode == hwMode_) return;
        hwMode_ = mode;
        for (int i = 0; i < kNumBands; ++i) {
            if (rawSet_[static_cast<std::size_t>(i)]) {
                bands_[static_cast<std::size_t>(i)].set(
                    applyHardware(raw_[static_cast<std::size_t>(i)], hwMode_));
            }
        }
    }

    EqHwMode hwMode() const { return hwMode_; }

    void setBand(int index, const EqBandSettings& settings) {
        if (index < 0 || index >= kNumBands) return;
        const auto slot = static_cast<std::size_t>(index);
        raw_[slot] = settings;
        rawSet_[slot] = true;
        bands_[slot].set(applyHardware(settings, hwMode_));
    }

    void process(float* x, int n) {
        for (auto& band : bands_) band.process(x, n);
    }

    double magnitudeDb(double hz) const {
        double db = 0.0;
        for (const auto& band : bands_) db += band.magnitudeDb(hz);
        return db;
    }

    double sampleRate() const { return sampleRate_; }

  private:
    std::array<EqBand, kNumBands> bands_{};
    std::array<EqBandSettings, kNumBands> raw_{};
    std::array<bool, kNumBands> rawSet_{};
    EqHwMode hwMode_ = EqHwMode::Modern;
    double sampleRate_ = 48000.0;
};

} // namespace vocalprep
