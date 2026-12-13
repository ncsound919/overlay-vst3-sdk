#include "Preamp.h"

#include <algorithm>

namespace vocalprep {

namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr double kFluxCornerHz = 20.0; // transformer low-frequency corner
constexpr double kDcBlockHz = 5.0;

// Langevin function: the anhysteretic magnetization curve.
double langevin(double q) noexcept {
    if (std::fabs(q) < 1e-3) return q / 3.0;
    return 1.0 / std::tanh(q) - 1.0 / q;
}
} // namespace

void Preamp::prepare(double sr, int maxBlockSize) {
    sr_ = sr > 0.0 ? sr : 48000.0;
    maxBlock_ = std::max(16, maxBlockSize);
    osSr_ = sr_ * 4.0;

    // 4x oversampling: fixed factor keeps reported latency stable.
    os_.prepare();
    os_.reset();

    lowShelf_.setSampleRate(sr_);
    trafoHf_.setSampleRate(sr_);
    modelHp_.setSampleRate(sr_);
    modelLp_.setSampleRate(sr_);

    gainSmoother_.set(2.0, osSr_);
    // The curve itself is smoothed so host automation cannot step the
    // non-linearity (gain/trim are smoothed separately).
    driveSmoother_.set(25.0, osSr_);
    driveSmoother_.reset(drive_);
    driveSmoother_.setTarget(drive_);
    h2Smoother_.set(25.0, osSr_);
    h2Smoother_.reset(h2_);
    h2Smoother_.setTarget(h2_);
    h3Smoother_.set(25.0, osSr_);
    h3Smoother_.reset(h3_);
    h3Smoother_.setTarget(h3_);
    autoSmoother_.set(120.0, sr_);
    outSmoother_.set(2.0, sr_);

    // Start at unity so the first block is not silenced by a zero target.
    autoSmoother_.setTarget(1.0f);
    autoSmoother_.reset(1.0f);
    outSmoother_.setTarget(1.0f);
    outSmoother_.reset(1.0f);

    // Snap the input gain to whatever the plugin last requested instead of
    // ramping up from zero on every prepare (that fade is an audible dip).
    gainSmoother_.snapToTarget();

    // Exact one-pole DC-blocker pole (the linear approximation drifts at low
    // sample rates and with high cutoffs).
    dcR_ = std::exp(-2.0 * kPi * kDcBlockHz / osSr_);
    fluxA_ = std::exp(-2.0 * kPi * kFluxCornerHz / osSr_);

    // ~300 ms RMS windows for the auto gain (base and oversampled rates).
    kEnvBase_ = 1.0 - std::exp(-1.0 / (0.3 * sr_));
    kEnvOs_ = 1.0 - std::exp(-1.0 / (0.3 * osSr_));

    flux_ = 0.0;
    hystM_ = 0.0;
    hystMirr_ = 0.0;
    hystH_ = 0.0;
    hystPrev_ = 0.0;
    autoPreEnv_ = 0.0;
    autoPostEnv_ = 0.0;
    dcX1_ = 0.0f;
    dcY1_ = 0.0f;

    updateTrafoCoeffs();
    updateModelCoeffs();

    // Coefficients belong to the previous sample rate; let the next
    // setLowShelf() call rebuild them.
    lowShelfValid_ = false;
}

void Preamp::updateModelCoeffs() noexcept {
    // Coupling capacitors and stage bandwidth per circuit. The low cut is the
    // stage's input coupling; the top cut models the active device/caps.
    double hp = 25.0, lp = 18000.0;

    switch (model_) {
        case PreModel::clean:
            hp = 8.0;
            lp = 22000.0;
            break; // precision op-amp
        case PreModel::warm:
            hp = 25.0;
            lp = 18000.0;
            break; // discrete class-A
        case PreModel::iron:
            hp = 20.0;
            lp = 15000.0;
            break; // transformer stage
        case PreModel::tube:
        default:
            hp = 30.0;
            lp = 20000.0;
            break; // 12AX7-ish
    }

    modelHp_.setHighPass(hp, 0.707);
    modelLp_.setLowPass(std::min(lp, sr_ * 0.45), 0.707);
}

void Preamp::setChar(double c) noexcept {
    if (c < 0.0) c = 0.0;
    if (c > 1.0) c = 1.0;
    // drive = 1..4; more non-linearity as Drive increases.
    drive_ = static_cast<float>(1.0 + c * 3.0);
    driveSmoother_.setTarget(drive_);
}

void Preamp::setHarmonics(double percent2, double percent3) noexcept {
    h2_ = static_cast<float>(std::fmax(0.0, std::fmin(1.0, percent2 / 100.0)));
    h3_ = static_cast<float>(std::fmax(0.0, std::fmin(1.0, percent3 / 100.0)));
    h2Smoother_.setTarget(h2_);
    h3Smoother_.setTarget(h3_);
}

void Preamp::setTransformer(double percent) noexcept {
    const float t = static_cast<float>(std::fmax(0.0, std::fmin(1.0, percent / 100.0)));
    if (t == trafo_) return;

    // Switching the core back in must not replay stale flux/magnetisation.
    if (t > 0.001f && trafo_ <= 0.001f) {
        flux_ = 0.0;
        hystM_ = 0.0;
        hystMirr_ = 0.0;
        hystH_ = 0.0;
        hystPrev_ = 0.0;
    }

    trafo_ = t;
    updateTrafoCoeffs();
}

void Preamp::setHysteresis(double percent) noexcept {
    hyst_ = static_cast<float>(std::fmax(0.0, std::fmin(1.0, percent / 100.0)));
}

double Preamp::hysteresis(double H) noexcept {
    // Normalised Jiles-Atherton style core: Langevin anhysteretic curve with
    // an irreversible (rate-dependent) lag that opens the hysteresis loop.
    constexpr double Ms = 1.0;
    constexpr double aA = 0.35;
    constexpr double alpha = 0.03;
    constexpr double kBase = 0.45;
    constexpr double c = 0.30;

    const double He = H + alpha * hystM_;
    const double Man = Ms * langevin(He / aA);
    const double h = static_cast<double>(hyst_);

    if (h <= 0.001) {
        hystM_ = Man;
        hystH_ = H;
        return Man;
    }

    const double delta = (H >= hystH_) ? 1.0 : -1.0;
    const double dH = H - hystH_;
    const double kEff = std::max(1e-3, kBase * h);

    double dMirr = (Man - hystMirr_) * dH / (kEff * delta);
    dMirr = std::max(-0.5, std::min(0.5, dMirr));

    hystMirr_ = std::max(-2.0, std::min(2.0, hystMirr_ + dMirr));
    hystM_ = std::max(-4.0, std::min(4.0, hystMirr_ + c * (Man - hystMirr_)));

    hystH_ = H;
    return hystM_;
}

void Preamp::updateTrafoCoeffs() noexcept {
    if (trafo_ <= 0.001f) {
        trafoHf_.setIdentity();
        return;
    }

    // Leakage-inductance style top-end roll-off (core + coupling). Clamp for
    // low sample rates so the cutoff always stays below Nyquist.
    trafoHf_.setLowPass(std::min(18000.0, sr_ * 0.45), 0.6);
}

float Preamp::saturate(float x, float d) const noexcept {
    switch (model_) {
        case PreModel::clean:
            return std::tanh(x * d) / d;

        case PreModel::warm: {
            constexpr float b = 0.10f;
            const float tb = std::tanh(b);
            return (std::tanh(x * d + b) - tb) / (d * (1.0f - tb * tb));
        }

        case PreModel::iron: {
            // Summed odd harmonics; unity slope at 0.
            return (std::tanh(x * d * 1.4f) + 0.15f * std::tanh(x * d * 3.0f)) / (d * 1.85f);
        }

        case PreModel::tube:
        default: {
            constexpr float b = 0.22f;
            const float tb = std::tanh(b);
            return (std::tanh(x * d * 1.2f + b) - tb) / (d * 1.2f * (1.0f - tb * tb));
        }
    }
}

void Preamp::setLowShelf(double freqHz, double gainDb) noexcept {
    // The plugin calls this every block; only recompute when it changes.
    if (lowShelfValid_ && freqHz == lowShelfFreq_ && gainDb == lowShelfGain_) return;

    lowShelfFreq_ = freqHz;
    lowShelfGain_ = gainDb;
    lowShelfValid_ = true;
    lowShelf_.setShelfLow(freqHz, 0.7, gainDb, 2.2);
}

void Preamp::reset() noexcept {
    os_.reset();
    lowShelf_.reset();
    trafoHf_.reset();
    modelHp_.reset();
    modelLp_.reset();
    flux_ = 0.0;
    hystM_ = 0.0;
    hystMirr_ = 0.0;
    hystH_ = 0.0;
    hystPrev_ = 0.0;
    autoPreEnv_ = 0.0;
    autoPostEnv_ = 0.0;
    dcX1_ = 0.0f;
    dcY1_ = 0.0f;
    gainSmoother_.snapToTarget();
    driveSmoother_.snapToTarget();
    h2Smoother_.snapToTarget();
    h3Smoother_.snapToTarget();
    autoSmoother_.setTarget(1.0f);
    autoSmoother_.reset(1.0f);
    outSmoother_.snapToTarget();
}

void Preamp::process(float* x, int n) noexcept {
    if (n <= 0) return;

    // Input coupling of the selected circuit (runs at the base rate).
    modelHp_.process(x, n);

    const bool trafoOn = trafo_ > 0.001f;
    const float trim = (pad_ ? 0.1f : 1.0f) * (phase_ ? -1.0f : 1.0f);
    const float dcR = static_cast<float>(dcR_);
    const double a = fluxA_;
    const double tDrive = 1.0 + 8.0 * trafo_;

    for (int i = 0; i < n; ++i) {
        x[i] = os_.process(x[i], [&](double v) {
            // Auto-gain reference is the signal after the pad/phase trim but
            // before PRE GAIN, so the pad attenuates the output as expected
            // while PRE GAIN still acts as drive with automatic makeup for
            // the non-linear loss.
            const float padded = static_cast<float>(v) * trim;
            autoPreEnv_ += (static_cast<double>(padded) * static_cast<double>(padded) - autoPreEnv_) * kEnvOs_;

            const float pre = padded * gainSmoother_.tick();

            const float drv = driveSmoother_.tick();
            const bool saturateOn = drv > 1.0001f;
            const float shaped = saturateOn ? saturate(pre, drv) : pre;
            const float sq = shaped * shaped;
            const float c2 = h2Smoother_.tick() * 0.8f;
            const float c3 = h3Smoother_.tick() * 1.2f;
            double y = static_cast<double>(shaped) + c2 * sq + c3 * sq * shaped;

            if (trafoOn) {
                // Leaky integrator (flux) -> J-A hysteresis core ->
                // differentiator. Distorts lows more than highs and
                // reconstructs highs cleanly.
                flux_ = a * flux_ + (1.0 - a) * y;
                // Drive the core, then normalise back so the small-signal gain
                // stays unity (same convention as tanh(x*d)/d).
                const double M = hysteresis(flux_ * tDrive) / tDrive;
                y = (M - a * hystPrev_) / (1.0 - a);
                hystPrev_ = M;
            }

            // DC blocker after the non-linearities (asymmetric terms need it).
            const float yf = static_cast<float>(y);
            const float out = yf - dcX1_ + dcR * dcY1_;
            dcX1_ = yf;
            dcY1_ = out;
            return static_cast<double>(out);
        });
    }

    // Output bandwidth of the selected circuit.
    modelLp_.process(x, n);

    if (trafoOn) trafoHf_.process(x, n);

    lowShelf_.process(x, n);

    // Auto gain: hold the post-stage RMS at the pre-stage level, so drive and
    // colour changes do not move the output. Then the manual output trim.
    for (int i = 0; i < n; ++i) {
        autoPostEnv_ += (static_cast<double>(x[i]) * static_cast<double>(x[i]) - autoPostEnv_) * kEnvBase_;

        if (autoGain_) {
            // Only correct once both envelopes carry signal; otherwise hold
            // unity so silence and start-up do not cause a boost.
            double ratio = 1.0;
            if (autoPreEnv_ > 1e-9 && autoPostEnv_ > 1e-9) ratio = std::sqrt(autoPreEnv_ / autoPostEnv_);

            const float clamped = static_cast<float>(std::max(0.063, std::min(4.0, ratio))); // -24..+12 dB
            autoSmoother_.setTarget(clamped);
            x[i] *= autoSmoother_.tick();
        }

        x[i] *= outSmoother_.tick();
    }
}

} // namespace vocalprep
