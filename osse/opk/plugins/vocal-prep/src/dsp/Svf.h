#pragma once
// TPT / ZDF state-variable filter (Simper/Cytomic topology).
//
// Vendored from the "Param Eq" (UltraEq) dyneq-band library,
// include/dyneq/Svf.h. It is kept verbatim so the EQ shapes stay identical to
// the reference. The upstream project declares no public license yet: see the
// licensing note in the plugin README before shipping.
//
// Chosen over direct-form biquads because coefficients can change without the
// state blow-ups and clicks DF biquads give.
//
// Output = m0*x + m1*bandpass + m2*lowpass.
// Bell/shelf designs are the RBJ analog prototypes through a bilinear
// transform pre-warped at the band frequency. NOT magnitude-matched:
// response near Nyquist is cramped relative to the analog prototype.
//
// Shapes follow the Pro-Q 4 set: Bell, Low Shelf, High Shelf, Low Cut
// (LowPass), High Cut (HighPass), Notch, Band Pass, Tilt Shelf, Flat Tilt,
// All Pass.

#include <algorithm>
#include <cmath>

namespace dyneq {

constexpr double kPi = 3.14159265358979323846;
// Widest usable band. Pro-Q goes down to Q 0.025; below ~0.02 the RBJ designs
// stop being meaningful.
constexpr double kMinQ = 0.025;

enum class FilterType {
    Bell,
    LowShelf,
    HighShelf,
    LowPass,   // "High Cut" in Pro-Q
    HighPass,  // "Low Cut" in Pro-Q
    Notch,
    BandPass,
    AllPass,
    Tilt,      // Tilt Shelf
    FlatTilt   // Flat Tilt
};

struct SvfCoeffs {
    double a1 = 1.0, a2 = 0.0, a3 = 0.0;
    double m0 = 1.0, m1 = 0.0, m2 = 0.0;
};

// tan(pi*fc/fs), with fc kept away from Nyquist.
inline double prewarp(double fc, double fs) {
    fc = std::clamp(fc, 5.0, 0.49 * fs);
    return std::tan(kPi * fc / fs);
}

inline SvfCoeffs finish(double g, double k, double m0, double m1, double m2) {
    SvfCoeffs c;
    c.a1 = 1.0 / (1.0 + g * (g + k));
    c.a2 = g * c.a1;
    c.a3 = g * c.a2;
    c.m0 = m0;
    c.m1 = m1;
    c.m2 = m2;
    return c;
}

// EQ band. gainDb is the gain at the band centre (bell) or the shelf plateau.
inline SvfCoeffs designEq(FilterType type, double tanW, double q, double gainDb) {
    const double A = std::pow(10.0, gainDb / 40.0);
    const double k = 1.0 / std::max(q, kMinQ);
    switch (type) {
    case FilterType::Bell: {
        const double kq = 1.0 / std::max(q, kMinQ);
        const double kb = kq / A;
        return finish(tanW, kb, 1.0, kb * (A * A - 1.0), 0.0);
    }
    case FilterType::LowShelf:
        return finish(tanW / std::sqrt(A), k, 1.0, k * (A - 1.0), A * A - 1.0);
    case FilterType::HighShelf:
        return finish(tanW * std::sqrt(A), k, A * A, k * (1.0 - A) * A, 1.0 - A * A);
    case FilterType::LowPass:
        return finish(tanW, k, 0.0, 0.0, 1.0);
    case FilterType::HighPass:
        return finish(tanW, k, 1.0, -k, -1.0);
    case FilterType::Notch:
        return finish(tanW, k, 1.0, -k, 0.0);
    case FilterType::BandPass:
        return finish(tanW, k, 0.0, k, 0.0);
    case FilterType::AllPass:
        return finish(tanW, k, 1.0, -2.0 * k, 0.0);
    case FilterType::Tilt:
    case FilterType::FlatTilt:
        return finish(tanW * std::sqrt(A), k, A * A, k * (1.0 - A) * A, 1.0 - A * A);
    }
    return {};
}

struct Svf {
    double ic1 = 0.0, ic2 = 0.0;

    void reset() { ic1 = ic2 = 0.0; }

    inline double process(double x, const SvfCoeffs& c) {
        const double v3 = x - ic2;
        const double v1 = c.a1 * ic1 + c.a2 * v3;
        const double v2 = ic2 + c.a2 * ic1 + c.a3 * v3;
        ic1 = 2.0 * v1 - ic1;
        ic2 = 2.0 * v2 - ic2;
        return c.m0 * x + c.m1 * v1 + c.m2 * v2;
    }
};

} // namespace dyneq
