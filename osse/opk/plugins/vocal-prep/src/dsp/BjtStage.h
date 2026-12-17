#pragma once
// Ebers-Moll common-emitter gain stage, built on the reference circuit used in
// the WDF literature (Massi et al., DAFx-23; Yeh & Holters, IEEE TASLP 2011):
//
//   Vcc -- R1 -- base -- Rin -- input
//               base -- R2 -- ground
//               collector -- Rc -- Vcc
//               emitter -- Re -- ground
//
// Solved with damped Newton on the three node voltages. Every iterate is
// clamped, the state is bounded and the output is normalised by the measured
// small-signal gain, so the stage can never leave the representable range.
// No allocation, no locks: safe for the audio thread.

#include <algorithm>
#include <array>
#include <cmath>

namespace vocalprep {

class BjtStage {
  public:
    struct Circuit {
        double vcc = 18.0;
        double rin = 1000.0;
        double r1 = 27350.0;
        double r2 = 2650.0;
        double re = 220.0;
        double rc = 1780.0;
        double is1 = 10.05e-15; // B-E saturation current
        double is2 = 13.33e-15; // B-C saturation current
        double alphaF = 0.995;
        double alphaR = 0.75;
        double etaF = 1.5;
        double etaR = 1.5;
        double vt = 0.02585;
    };

    void prepare(double sampleRate) { prepare(sampleRate, Circuit{}); }

    void prepare(double sampleRate, const Circuit& circuit) {
        sr_ = sampleRate > 0.0 ? sampleRate : 48000.0;
        circuit_ = circuit;
        // Start in the forward-active region from the bias divider.
        vb_ = circuit_.vcc * circuit_.r2 / (circuit_.r1 + circuit_.r2);
        ve_ = std::max(0.05, vb_ - 0.65);
        vc_ = circuit_.vcc - (ve_ / circuit_.re) * circuit_.rc;
        solveDc();
    }

    void reset() noexcept {
        vb_ = dcVb_;
        vc_ = dcVc_;
        ve_ = dcVe_;
    }

    float process(float x) noexcept {
        const double vin = dcVb_ + std::clamp(static_cast<double>(x), -2.0, 2.0);
        solve(vin);
        // The common-emitter stage inverts: a positive input lowers the collector.
        const double out = (dcVc_ - vc_) / std::max(1.0e-6, slope_);
        if (!std::isfinite(out)) return 0.0f;
        return static_cast<float>(std::clamp(out, -4.0, 4.0));
    }

    double smallSignalGain() const noexcept { return slope_; }
    double dcCollector() const noexcept { return dcVc_; }

  private:
    struct Currents {
        double ib, ic, ie;
    };

    Currents currents(double vb, double vc, double ve) const noexcept {
        const double vbe = vb - ve;
        const double vbc = vb - vc;
        const double exF = std::exp(std::min(vbe, 1.2) / (circuit_.etaF * circuit_.vt));
        const double exR = std::exp(std::min(vbc, 1.2) / (circuit_.etaR * circuit_.vt));
        const double ifwd = circuit_.is1 * (exF - 1.0);
        const double irev = circuit_.is2 * (exR - 1.0);
        Currents out;
        out.ic = circuit_.alphaF * ifwd - irev;
        out.ib = (1.0 - circuit_.alphaF) * ifwd + (1.0 - circuit_.alphaR) * irev;
        out.ie = out.ic + out.ib;
        return out;
    }

    // One damped Newton step; returns the residual norm before the update.
    // `includeInput` is false for the bias-only DC solution: the real input is
    // AC-coupled, so the source must not load the base divider at DC.
    double newtonStep(double vin, bool includeInput = true) noexcept {
        const Currents cur = currents(vb_, vc_, ve_);
        const double vbe = vb_ - ve_;
        const double vbc = vb_ - vc_;
        const double gf = (circuit_.is1 / (circuit_.etaF * circuit_.vt)) *
                          std::exp(std::min(vbe, 1.2) / (circuit_.etaF * circuit_.vt));
        const double gr = (circuit_.is2 / (circuit_.etaR * circuit_.vt)) *
                          std::exp(std::min(vbc, 1.2) / (circuit_.etaR * circuit_.vt));

        const double inputTerm = includeInput ? (vb_ - vin) / circuit_.rin : 0.0;
        const double fB = inputTerm + (vb_ - circuit_.vcc) / circuit_.r1 +
                          vb_ / circuit_.r2 + cur.ib;
        const double fC = (vc_ - circuit_.vcc) / circuit_.rc + cur.ic;
        const double fE = ve_ / circuit_.re - cur.ie;

        const double jbb = (includeInput ? 1.0 / circuit_.rin : 0.0) + 1.0 / circuit_.r1 +
                           1.0 / circuit_.r2 + (1.0 - circuit_.alphaF) * gf +
                           (1.0 - circuit_.alphaR) * gr;
        const double jbc = -(1.0 - circuit_.alphaR) * gr;
        const double jbe = -(1.0 - circuit_.alphaF) * gf;
        const double jcb = circuit_.alphaF * gf - gr;
        const double jcc = 1.0 / circuit_.rc + gr;
        const double jce = -circuit_.alphaF * gf;
        const double jeb = -gf + circuit_.alphaR * gr;
        const double jec = -circuit_.alphaR * gr;
        const double jee = 1.0 / circuit_.re + gf;

        // 3x3 solve by Cramer's rule.
        const double det = jbb * (jcc * jee - jce * jec) - jbc * (jcb * jee - jce * jeb) +
                           jbe * (jcb * jec - jcc * jeb);
        if (std::fabs(det) < 1.0e-18) return 1.0e9;

        const double rb = -fB, rc = -fC, re = -fE;
        const double dvb = (rb * (jcc * jee - jce * jec) - jbc * (rc * jee - jce * re) +
                            jbe * (rc * jec - jcc * re)) / det;
        const double dvc = (jbb * (rc * jee - jce * re) - rb * (jcb * jee - jce * jeb) +
                            jbe * (jcb * re - rc * jeb)) / det;
        const double dve = (jbb * (jcc * re - rc * jec) - jbc * (jcb * re - rc * jeb) +
                            rb * (jcb * jec - jcc * jeb)) / det;

        const double damp = 0.4;
        vb_ = std::clamp(vb_ + damp * dvb, -2.0, circuit_.vcc + 2.0);
        vc_ = std::clamp(vc_ + damp * dvc, -2.0, circuit_.vcc + 2.0);
        ve_ = std::clamp(ve_ + damp * dve, -2.0, circuit_.vcc + 2.0);
        return std::sqrt(fB * fB + fC * fC + fE * fE);
    }

    void solve(double vin) noexcept {
        for (int iteration = 0; iteration < 12; ++iteration) {
            if (newtonStep(vin) < 1.0e-10) break;
        }
    }

    void solveDc() noexcept {
        for (int iteration = 0; iteration < 400; ++iteration) {
            if (newtonStep(0.0, false) < 1.0e-12) break;
        }
        dcVb_ = vb_;
        dcVc_ = vc_;
        dcVe_ = ve_;

        // Small-signal gain around the operating point, injected through the
        // AC-coupled input.
        const double saveB = vb_, saveC = vc_, saveE = ve_;
        vb_ = dcVb_; vc_ = dcVc_; ve_ = dcVe_;
        solve(dcVb_ + 0.001);
        const double plus = vc_;
        vb_ = saveB; vc_ = saveC; ve_ = saveE;
        solve(dcVb_ - 0.001);
        const double minus = vc_;
        // Positive magnitude of the inverting stage's gain.
        slope_ = std::max(1.0e-3, (minus - plus) / 0.002);
        reset();
    }

    Circuit circuit_{};
    double sr_ = 48000.0;
    double vb_ = 0.6;
    double vc_ = 9.0;
    double ve_ = 0.1;
    double dcVb_ = 0.6;
    double dcVc_ = 9.0;
    double dcVe_ = 0.1;
    double slope_ = 1.0;
};

} // namespace vocalprep
