#pragma once
// Magnitude-matched biquad EQ designs.
//
// Poles: analog poles mapped with z = exp(sT) (matched-z), so the resonance
// behaves like the analog prototype.
// Zeros: numerator chosen so |H| equals the analog prototype's |H| at three
// points: DC, the band frequency, and Nyquist. A plain bilinear transform
// forces H(Nyquist) = H(inf) and cramps everything near it; this does not.
//
// Method after M. Vicanek, "Matched Second Order Digital Filters" (2016),
// re-derived here and verified numerically in tests, not copied.
//
// Only 3 points are matched: between them the digital curve can still differ
// from the analog one; tests report how much.
//
// Structure is transposed direct form II. Unlike the TPT SVF it is NOT
// guaranteed friendly to fast coefficient modulation; see tests.

#include "Svf.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <utility>

namespace dyneq {

struct BiquadCoeffs {
    double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
};

struct Biquad {
    double z1 = 0.0, z2 = 0.0;
    void reset() { z1 = z2 = 0.0; }
    inline double process(double x, const BiquadCoeffs& c) {
        const double y = c.b0 * x + z1;
        z1 = c.b1 * x - c.a1 * y + z2;
        z2 = c.b2 * x - c.a2 * y;
        return y;
    }
};

// Safe wrapper for modulated matched coefficients. TDF-II state is consistent
// only when coefficients change gradually; this ramps coefficients over N samples.
class SmoothedBiquad {
public:
    void reset() { bq_.reset(); rampLeft_ = 0; cur_ = tgt_ = applied_ = {}; }
    void setRampSamples(int n) { rampSamples_ = std::max(1, n); }
    static bool sameCoeffs(const BiquadCoeffs& a, const BiquadCoeffs& b) {
        return a.b0 == b.b0 && a.b1 == b.b1 && a.b2 == b.b2
            && a.a1 == b.a1 && a.a2 == b.a2;
    }
    void setTarget(const BiquadCoeffs& c, bool immediate = false) {
        if (immediate) {
            tgt_ = c;
            cur_ = applied_ = tgt_;
            rampLeft_ = 0;
            rampLen_ = 1;
            return;
        }
        // Same target: let an in-flight ramp finish instead of re-arming it.
        if (sameCoeffs(c, tgt_)) return;
        tgt_ = c;
        // Start from what is actually applied, not from the target:
        // otherwise the ramp interpolates target -> target and the
        // coefficient jumps immediately.
        cur_ = applied_;
        rampLeft_ = rampSamples_;
        rampLen_ = rampSamples_;
    }
    bool isRamping() const { return rampLeft_ > 0; }
    inline double process(double x) {
        if (rampLeft_ > 0) {
            const double t = 1.0 - static_cast<double>(rampLeft_) / static_cast<double>(rampLen_);
            applied_.b0 = cur_.b0 + (tgt_.b0 - cur_.b0) * t;
            applied_.b1 = cur_.b1 + (tgt_.b1 - cur_.b1) * t;
            applied_.b2 = cur_.b2 + (tgt_.b2 - cur_.b2) * t;
            applied_.a1 = cur_.a1 + (tgt_.a1 - cur_.a1) * t;
            applied_.a2 = cur_.a2 + (tgt_.a2 - cur_.a2) * t;
            --rampLeft_;
            if (rampLeft_ == 0) applied_ = tgt_;
        }
        return bq_.process(x, applied_);
    }
    const BiquadCoeffs& coeffs() const { return applied_; }

private:
    Biquad bq_;
    BiquadCoeffs cur_{}, tgt_{}, applied_{};
    int rampSamples_ = 240;
    int rampLeft_ = 0, rampLen_ = 1;
};

// |H(e^jw)|^2 of a biquad.
inline double biquadMagSq(const BiquadCoeffs& c, double w) {
    const std::complex<double> e1 = std::polar(1.0, -w), e2 = std::polar(1.0, -2.0 * w);
    return std::norm(c.b0 + c.b1 * e1 + c.b2 * e2) / std::norm(1.0 + c.a1 * e1 + c.a2 * e2);
}

namespace detail {
// Analog prototype in normalised s (band frequency = 1 rad/s):
// H(s) = (n2 s^2 + n1 s + n0) / (d2 s^2 + d1 s + d0)   (RBJ shapes)
struct AnalogEq {
    double n2, n1, n0, d2, d1, d0;
};

inline AnalogEq analogEq(FilterType t, double q, double gainDb) {
    const double A = std::pow(10.0, gainDb / 40.0), sA = std::sqrt(A);
    switch (t) {
    case FilterType::Bell:
        return {1.0, A / q, 1.0, 1.0, 1.0 / (A * q), 1.0};
    case FilterType::LowShelf:
        return {A, A * sA / q, A * A, A, sA / q, 1.0};
    case FilterType::HighShelf:
    case FilterType::Tilt:
    case FilterType::FlatTilt:
        return {A * A, A * sA / q, A, 1.0, sA / q, A};
    case FilterType::LowPass:
        return {0.0, 0.0, 1.0, 1.0, 1.0 / q, 1.0};
    case FilterType::HighPass:
        return {1.0, 0.0, 0.0, 1.0, 1.0 / q, 1.0};
    case FilterType::Notch:
        return {1.0, 0.0, 1.0, 1.0, 1.0 / q, 1.0};
    case FilterType::BandPass:
        return {0.0, 1.0, 0.0, 1.0, 1.0 / q, 1.0};
    case FilterType::AllPass:
        return {1.0, -1.0 / q, 1.0, 1.0, 1.0 / q, 1.0};
    }
    return {1, 0, 1, 1, 0, 1};
}

inline double analogMagSq(const AnalogEq& h, double x) { // x = Omega / Omega_band
    const std::complex<double> s(0.0, x);
    return std::norm((h.n2 * s + h.n1) * s + h.n0) / std::norm((h.d2 * s + h.d1) * s + h.d0);
}
} // namespace detail

// Aleksey Vaneev's perfect biquad bell design (2026). It uses the same analog
// peak prototype as the RBJ bell, but solves directly in the z plane instead
// of matching three magnitude points. `rs` is the response-skew parameter:
// 2.0 is the published default, 1.7 biases toward the analog prototype.
inline BiquadCoeffs designVaneevPeak(double fc, double q, double gainDb, double fs, double rs = 1.7) {
    BiquadCoeffs c;
    fc = std::clamp(fc, 5.0, 0.49 * fs);
    q = std::max(q, kMinQ);
    if (std::abs(gainDb) < 1e-6) return c; // identity

    const double lvl = std::pow(10.0, gainDb / 20.0); // linear amplitude
    const double f0 = fc / fs;
    const double fb = f0 * q / (0.5 + std::sqrt(q * q + 0.25));
    const double den = rs * fb * (0.25 - f0 * f0);
    if (std::abs(den) < 1e-12) return c;
    const double r = (f0 * f0 - fb * fb) / den;
    const double y = r * r;

    const double g0 = 1.0;
    const double gb = lvl;
    const double gp = lvl * lvl;
    const double v = std::sqrt(lvl / (lvl + y));
    const double gn = (1.0 + lvl * y) * v * v;

    const double xp = std::pow(std::tan(kPi * f0), 2.0);
    const double xb = std::pow(std::tan(kPi * fb), 2.0);
    const double w = xp * v;
    const double gc = std::sqrt(std::max(gn, 0.0));
    const double g0w = g0 * w;

    const double tp = w - xp;
    const double up = g0w - gc * xp;
    const double r1 = (gp * tp * tp - up * up) / xp;

    const double tb = w - xb;
    const double ub = g0w - gc * xb;
    const double r2 = (gb * tb * tb - ub * ub) / xb;

    const double a2 = (r1 - r2) / (gb - gp);
    const double b2 = r2 + gb * a2;
    if (!(a2 > 0.0) || !(b2 > 0.0)) return c; // caller falls back

    const double a = std::sqrt(a2);
    const double b = std::sqrt(b2);
    const double a02 = 1.0 + w;
    const double b02 = gc + g0w;
    const double b0m = b02 + b;
    const double b1m = 2.0 * (g0w - gc);
    const double b2m = b02 - b;
    const double a0m = a02 + a;
    const double a1m = 2.0 * (w - 1.0);
    const double a2m = a02 - a;
    const double inv = 1.0 / a0m;

    c.b0 = b0m * inv;
    c.b1 = b1m * inv;
    c.b2 = b2m * inv;
    c.a1 = a1m * inv;
    c.a2 = a2m * inv;
    return c;
}

// The original three-point Vicanek design. Kept as the shelf/fallback path and
// as the reference in tests/tests_precision.cpp.
inline BiquadCoeffs designVicanek(FilterType type, double fc, double q, double gainDb, double fs) {
    using cd = std::complex<double>;
    fc = std::clamp(fc, 5.0, 0.49 * fs);
    q = std::max(q, kMinQ);
    const detail::AnalogEq h = detail::analogEq(type, q, gainDb);
    const double wc = 2.0 * kPi * fc;          // rad/s
    const double wcd = wc / fs;                // digital band frequency, rad/sample

    // Poles: roots of d2 s^2 + d1 s + d0 (normalised), mapped with exp(sT).
    const cd disc = std::sqrt(cd(h.d1 * h.d1 - 4.0 * h.d2 * h.d0, 0.0));
    const cd p1 = (-h.d1 + disc) / (2.0 * h.d2), p2 = (-h.d1 - disc) / (2.0 * h.d2);
    const cd z1 = std::exp(p1 * wcd), z2 = std::exp(p2 * wcd);
    BiquadCoeffs c;
    c.a1 = -(z1 + z2).real();
    c.a2 = (z1 * z2).real();

    // Target |B|^2 = |H_analog|^2 * |A|^2 at w = 0, wcd, pi.
    auto target = [&](double w) {
        const double xs = (w * fs) / wc; // analog Omega / band Omega
        const std::complex<double> e1 = std::polar(1.0, -w), e2 = std::polar(1.0, -2.0 * w);
        return detail::analogMagSq(h, xs) * std::norm(1.0 + c.a1 * e1 + c.a2 * e2);
    };
    const double B0 = target(0.0);
    const double B1 = target(kPi);
    const double s2 = std::sin(0.5 * wcd) * std::sin(0.5 * wcd);
    const double phi0 = 1.0 - s2, phi1 = s2, phi2 = 4.0 * phi0 * phi1;
    const double B2 = (target(wcd) - B0 * phi0 - B1 * phi1) / phi2;

    const double r0 = std::sqrt(B0), r1 = std::sqrt(B1);
    const double W = 0.5 * (r0 + r1);
    c.b0 = 0.5 * (W + std::sqrt(std::max(W * W + B2, 0.0)));
    if (!(c.b0 > 1e-12) || !std::isfinite(c.b0)) return {};
    c.b2 = -B2 / (4.0 * c.b0);
    c.b1 = r0 - c.b0 - c.b2;
    return c;
}

// Orfanidis/Ivantsov-style Nyquist-aware shelf design. The sigma parameter
// warps the frequency axis so the digital magnitude stays close to the analog
// prototype near Nyquist. This is the variable-Q companion to the Butterworth
// Vicanek shelf below.
inline double approxSigma2(double f0) {
    const double n0 = 2.0 * kPi * kPi / 3.0;
    const double n2 = -20.2664132081;
    const double n4 = 10.7667358364;
    const double d0 = 1.0;
    const double d2 = -2.09317424535;
    const double d4 = 1.11691280197;
    const double x2 = f0 * f0;
    const double num = (n4 * x2 + n2) * x2 + n0;
    const double den = (d4 * x2 + d2) * x2 + d0;
    return std::clamp(num / den, 4.0, 6.58);
}

inline std::pair<double, double> ivantsovPhi12(double x2, double y2, double sigma2) {
    const double x4 = x2 * x2;
    const double sigma4 = sigma2 * sigma2;
    const double nu = std::sqrt(std::max(0.0,
        x4 + 2.0 * sigma2 * x2 * (2.0 * y2 - 1.0) + sigma4));
    const double kappa = x2 * (2.0 * y2 - 1.0) + sigma2;
    const double d1 = kPi * kPi + nu;
    const double d2 = kPi * std::sqrt(2.0) * std::sqrt(std::max(nu + kappa, 0.0));
    const double den = d1 + d2;
    if (std::abs(den) < 1e-15) return { 0.0, 0.0 };
    return { (2.0 * kPi * kPi - 2.0 * nu) / den, (d1 - d2) / den };
}

inline BiquadCoeffs designIvantsovShelf(FilterType type, double fc, double q, double gainDb, double fs) {
    BiquadCoeffs c;
    fc = std::clamp(fc, 5.0, 0.49 * fs);
    q = std::max(q, kMinQ);
    if (std::abs(gainDb) < 1e-6) return c;

    const double f0 = fc / fs;
    const double lvl = std::pow(10.0, gainDb / 20.0);
    const double sigma2 = approxSigma2(f0);
    const double omega2 = kPi * kPi / std::pow(std::tan(kPi * f0), 2.0) + sigma2;
    const double zeta2 = std::pow(0.5 / q, 2.0);
    const double lSqrt = std::sqrt(lvl);

    const auto a = (type == FilterType::HighShelf)
        ? ivantsovPhi12(omega2 * lSqrt, zeta2, sigma2)
        : ivantsovPhi12(omega2 / lSqrt, zeta2, sigma2);
    const auto b = (type == FilterType::HighShelf)
        ? ivantsovPhi12(omega2 / lSqrt, zeta2, sigma2)
        : ivantsovPhi12(omega2 * lSqrt, zeta2, sigma2);

    const double alpha1 = a.first, alpha2 = a.second;
    const double beta1 = b.first, beta2 = b.second;
    const double g = (type == FilterType::HighShelf)
        ? 1.0 / (1.0 + alpha1 + alpha2)
        : lvl / (1.0 + alpha1 + alpha2);
    const double fbk = 1.0 + beta1 + beta2;
    const double mul = g * fbk;

    c.b0 = mul;
    c.b1 = mul * alpha1;
    c.b2 = mul * alpha2;
    c.a1 = beta1;
    c.a2 = beta2;
    return c;
}

// Vicanek's two-pole shelving fit (2024). This is a dedicated Butterworth
// shelf solution, not a three-point magnitude fit. It is used for the common
// Q = 1/sqrt(2) shelf; other Q values keep the three-point fit.
inline BiquadCoeffs designVicanekShelf(FilterType type, double fc, double gainDb, double fs) {
    BiquadCoeffs c;
    fc = std::clamp(fc, 5.0, 0.49 * fs);
    const double lvl = std::pow(10.0, gainDb / 20.0);
    if (std::abs(gainDb) < 1e-6) return c;

    const double f0 = fc / fs;
    const double g = (type == FilterType::LowShelf) ? 1.0 / lvl : lvl;
    const double gInv = 1.0 / g;
    const double fcNy = 2.0 * f0; // frequency relative to Nyquist
    const double fc2 = fcNy * fcNy;
    const double fc4 = fc2 * fc2;

    const double hNy = (fc4 + g) / (fc4 + gInv);
    const double f1 = fcNy / std::sqrt(0.160 + 1.543 * fc2);
    const double f2 = fcNy / std::sqrt(0.947 + 3.806 * fc2);
    const double f14 = f1 * f1 * f1 * f1;
    const double f24 = f2 * f2 * f2 * f2;
    const double h1 = (fc4 + f14 * g) / (fc4 + f14 * gInv);
    const double h2 = (fc4 + f24 * g) / (fc4 + f24 * gInv);
    const double phi1 = std::pow(std::sin(0.5 * kPi * f1), 2.0);
    const double phi2 = std::pow(std::sin(0.5 * kPi * f2), 2.0);

    const double d1 = (h1 - 1.0) * (1.0 - phi1);
    const double d2 = (h2 - 1.0) * (1.0 - phi2);
    const double c11 = -phi1 * d1;
    const double c21 = -phi2 * d2;
    const double c12 = (hNy - h1) * phi1 * phi1;
    const double c22 = (hNy - h2) * phi2 * phi2;
    const double den = c22 * c11 - c12 * c21;
    if (std::abs(den) < 1e-15) return c;
    const double alpha1 = (c22 * d1 - c12 * d2) / den;
    const double alpha2 = (d1 - c11 * alpha1) / c12;
    const double beta1 = alpha1;
    const double beta2 = hNy * alpha2;

    const double aa1 = alpha2;
    const double bb1 = beta2;
    const double aa2 = 0.25 * (alpha1 - alpha2);
    const double bb2 = 0.25 * (beta1 - beta2);

    const double v = 0.5 * (1.0 + std::sqrt(std::max(0.0, aa1)));
    const double w = 0.5 * (1.0 + std::sqrt(std::max(0.0, bb1)));
    const double a0 = 0.5 * (v + std::sqrt(std::max(0.0, v * v + aa2)));
    if (std::abs(a0) < 1e-15) return c;
    const double a0r = 1.0 / a0;
    const double b0m = 0.5 * (w + std::sqrt(std::max(0.0, w * w + bb2)));
    if (std::abs(b0m) < 1e-15) return c;
    const double a1m = 1.0 - v;
    const double b1m = 1.0 - w;
    const double a2m = -0.25 * aa2 * a0r;
    const double b2m = -0.25 * bb2 / b0m;

    c.b0 = b0m * a0r;
    c.b1 = b1m * a0r;
    c.b2 = b2m * a0r;
    c.a1 = a1m * a0r;
    c.a2 = a2m * a0r;
    if (type == FilterType::LowShelf) {
        c.b0 *= lvl;
        c.b1 *= lvl;
        c.b2 *= lvl;
    }
    return c;
}

// First-order high shelf (DC gain 1, Nyquist gain 10^(gainDb/20)), bilinear
// transform prewarped at fc. Flat Tilt is a cascade of these: octave-spaced
// corners with equal dB steps sum to a straight line in the log-frequency
// magnitude plot, unlike the two-shelf approximation which flattens at both
// ends. A first-order section is a biquad with b2 = a2 = 0.
inline BiquadCoeffs designFirstOrderShelf(double fc, double gainDb, double fs) {
    BiquadCoeffs c;
    fc = std::clamp(fc, 1.0, 0.49 * fs);
    const double r = std::pow(10.0, gainDb / 20.0);
    if (std::abs(r - 1.0) < 1e-12) return c; // identity
    const double g = std::tan(kPi * fc / fs);
    const double a0 = g + 1.0;
    c.b0 = (g + r) / a0;
    c.b1 = (g - r) / a0;
    c.a1 = (g - 1.0) / a0;
    c.b2 = 0.0;
    c.a2 = 0.0;
    return c;
}

inline BiquadCoeffs designMatched(FilterType type, double fc, double q, double gainDb, double fs) {
    // Vaneev's direct z-plane bell design wins the precision grid 180/180
    // (worst error 0.43 dB vs Vicanek's 24.7 dB).
    if (type == FilterType::Bell && std::abs(gainDb) >= 1e-6) {
        const auto v = designVaneevPeak(fc, q, gainDb, fs, 1.7);
        const bool identity = std::abs(v.b0 - 1.0) < 1e-12
                           && std::abs(v.b1) < 1e-12
                           && std::abs(v.a1) < 1e-12;
        if (!identity) return v;
    }
    // Dedicated Butterworth shelf fit for the common Q, Ivantsov's
    // variable-Q Nyquist-aware design for the rest.
    if (type == FilterType::LowShelf || type == FilterType::HighShelf) {
        if (std::abs(q - 0.7071067811865476) < 0.06) {
            const auto s = designVicanekShelf(type, fc, gainDb, fs);
            if (!(std::abs(s.b0 - 1.0) < 1e-12 && std::abs(s.b1) < 1e-12 && std::abs(s.a1) < 1e-12))
                return s;
        } else {
            const auto s = designIvantsovShelf(type, fc, q, gainDb, fs);
            if (std::isfinite(s.b0) && std::isfinite(s.a1) && std::isfinite(s.a2)
                && std::abs(s.a2) < 1.0 && std::abs(s.b0) > 1e-12)
                return s;
        }
    }
    return designVicanek(type, fc, q, gainDb, fs);
}

} // namespace dyneq
