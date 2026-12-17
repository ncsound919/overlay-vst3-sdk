#include "Preamp.h"

#include "mpm/GearbaseModels.h"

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

// Padé [7/6] tanh approximation, accurate to ~1e-7 for |x| <= 3.5 and
// ~4e-5 at the 4.5 clamp. Avoids the libm tanhf/expm1f path in the 4x
// oversampled saturation loop while preserving the curve (and its symmetry)
// for audio-rate signals.
inline float rationalTanh(float x) noexcept {
    if (x >= 4.5f) return 1.0f;
    if (x <= -4.5f) return -1.0f;
    const float x2 = x * x;
    const float num = x * (135135.0f + x2 * (17325.0f + x2 * (378.0f + x2)));
    const float den = 135135.0f + x2 * (62370.0f + x2 * (3150.0f + 28.0f * x2));
    return num / den;
}
} // namespace

void Preamp::prepare(double sr, int maxBlockSize) {
    sr_ = sr > 0.0 ? sr : 48000.0;
    maxBlock_ = std::max(16, maxBlockSize);
    osSr_ = sr_ * 4.0;

    // 4x oversampling: fixed factor keeps reported latency stable.
    os_.prepare();
    os_.reset();

    // 5 ms coefficient ramps for the base-rate tone/EQ/coupling biquads so
    // automated gains and pad/transformer impedance changes do not step the
    // direct-form state. Prepared before any design is applied.
    const int filterRamp = std::max(1, static_cast<int>(std::lround(sr_ * 0.005)));
    for (Biquad* bq : {&lowShelf_, &trafoHf_, &trafoRes_, &phantomBlock_, &millerLp_,
                       &bypassShelf_, &feedbackHf_, &modelHp_, &modelLp_, &modelShapeA_,
                       &modelShapeB_, &toneLow_, &toneHigh_, &eqLow_, &eqMid_, &eqHigh_})
        bq->setRampSamples(filterRamp);

    lowShelf_.setSampleRate(sr_);
    trafoHf_.setSampleRate(sr_);
    trafoRes_.setSampleRate(sr_);
    phantomBlock_.setSampleRate(sr_);
    millerLp_.setSampleRate(sr_);
    bypassShelf_.setSampleRate(sr_);
    feedbackHf_.setSampleRate(sr_);
    modelHp_.setSampleRate(sr_);
    modelLp_.setSampleRate(sr_);
    modelShapeA_.setSampleRate(sr_);
    modelShapeB_.setSampleRate(sr_);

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

    // Input trim, core loop width and transformer drive are smoothed so host
    // automation and pad/phase/transformer toggles cannot step the signal.
    const float trim = trimTarget();
    trimSmoother_.set(5.0, osSr_);
    trimSmoother_.reset(trim);
    trimSmoother_.setTarget(trim);
    trafoSmoother_.set(25.0, osSr_);
    trafoSmoother_.reset(trafo_);
    trafoSmoother_.setTarget(trafo_);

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

    toneLow_.setSampleRate(sr_);
    toneHigh_.setSampleRate(sr_);
    eqLow_.setSampleRate(sr_);
    eqMid_.setSampleRate(sr_);
    eqHigh_.setSampleRate(sr_);
    toneLow_.reset();
    toneHigh_.reset();
    eqLow_.reset();
    eqMid_.reset();
    eqHigh_.reset();

    // Gearbase-derived model bank (indices 4-9), prepared once at the 4x rate.
    {
        mpm::ProcessSpec spec;
        spec.sampleRate = osSr_;
        spec.maxBlockSize = maxBlock_ * 4;

        {
            mpm::Tube2Model::Params p;
            p.driveDb = 6.0;
            p.bias = 0.3;
            p.asymmetry = 0.5;
            p.xfmrDrive = 0.4;
            p.hpHz = 20.0;
            p.lpHz = 18000.0;
            auto model = std::make_unique<GearbaseModel>(
                GearbaseModel::Config{osSr_, maxBlock_, 1, 1, mpm::SaturationStage::Params{}});
            model->components()[0] = std::make_unique<mpm::Tube2Model>(p);
            model->components()[0]->prepare(spec);
            gearbaseModels_[0] = std::move(model);
        }
        {
            mpm::TapeModel::Params p;
            p.driveDb = 8.0;
            p.bias = 0.0;
            p.hysteresis = 0.25;
            p.hpHz = 5.0;
            p.lpHz = 12000.0;
            auto model = std::make_unique<GearbaseModel>(
                GearbaseModel::Config{osSr_, maxBlock_, 1, 1, mpm::SaturationStage::Params{}});
            model->components()[0] = std::make_unique<mpm::TapeModel>(p);
            model->components()[0]->prepare(spec);
            gearbaseModels_[1] = std::move(model);
        }
        {
            mpm::TransformerModel::Params p;
            p.driveDb = 6.0;
            p.hpHz = 25.0;
            p.lpHz = 16000.0;
            auto model = std::make_unique<GearbaseModel>(
                GearbaseModel::Config{osSr_, maxBlock_, 1, 1, mpm::SaturationStage::Params{}});
            model->components()[0] = std::make_unique<mpm::TransformerModel>(p);
            model->components()[0]->prepare(spec);
            gearbaseModels_[2] = std::move(model);
        }
        {
            mpm::ConsoleModel::Params p;
            p.inputDrive = 0.3;
            p.charDrive = 0.4;
            p.hpHz = 10.0;
            p.lpHz = 20000.0;
            auto model = std::make_unique<GearbaseModel>(
                GearbaseModel::Config{osSr_, maxBlock_, 1, 1, mpm::SaturationStage::Params{}});
            model->components()[0] = std::make_unique<mpm::ConsoleModel>(p);
            model->components()[0]->prepare(spec);
            gearbaseModels_[3] = std::move(model);
        }
        {
            mpm::Ua610Model::Params p;
            auto model = std::make_unique<GearbaseModel>(
                GearbaseModel::Config{osSr_, maxBlock_, 1, 1, mpm::SaturationStage::Params{}});
            model->components()[0] = std::make_unique<mpm::Ua610Model>(p);
            model->components()[0]->prepare(spec);
            gearbaseModels_[4] = std::move(model);
        }
        {
            mpm::Neve1073Model::Params p;
            auto model = std::make_unique<GearbaseModel>(
                GearbaseModel::Config{osSr_, maxBlock_, 1, 1, mpm::SaturationStage::Params{}});
            model->components()[0] = std::make_unique<mpm::Neve1073Model>(p);
            model->components()[0]->prepare(spec);
            gearbaseModels_[5] = std::move(model);
        }

        gearbaseLatencyBase_ = 0;
        for (const auto& model : gearbaseModels_) {
            if (model) gearbaseLatencyBase_ = std::max(gearbaseLatencyBase_,
                                                       model->latencySamplesBaseRate());
        }
        compDelay_.assign(static_cast<std::size_t>(gearbaseLatencyBase_), 0.0f);
        compDelayPos_ = 0;
        osScratch_.assign(static_cast<std::size_t>(maxBlock_ * 4), 0.0f);
    }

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
            // Avalon M5: transformer input, DC-coupled output, 1 Hz-120 kHz
            // (-3 dB), +30 dB headroom, 0.05 % THD nominal.
            hp = 1.0;
            lp = 120000.0;
            break;
        case PreModel::warm:
            hp = 18.0;
            lp = 20000.0;
            break; // Neve 1073 / API 512 / TG2: transformer class-A
        case PreModel::iron:
            hp = 25.0;
            lp = 14000.0;
            break; // Marinair / UTC output iron
        case PreModel::tube:
            hp = 30.0;
            lp = 16000.0;
            break; // V76 / REDD.47 / 610: soft top, big lows
        case PreModel::tube2:
            hp = 20.0;
            lp = 18000.0;
            break; // triode + transformer
        case PreModel::tape:
            hp = 15.0;
            lp = 14000.0;
            break; // tape head roll-off
        case PreModel::transformer:
            hp = 25.0;
            lp = 16000.0;
            break; // transformer saturation
        case PreModel::console:
            hp = 10.0;
            lp = 20000.0;
            break; // console input transformer
        case PreModel::ua610:
            hp = 20.0;
            lp = 20000.0;
            break; // 610: tube coupling, ~20 kHz top
        case PreModel::neve1073:
            hp = 10.0;
            lp = 40000.0;
            break; // 1073N: +/-0.5 dB 20 Hz-20 kHz, -3 dB at 40 kHz
    }

    // Assembled tone signature: features taken from several references of
    // each family rather than one unit.
    //   clean : Avalon M5 (anchor: transformer input, DC-coupled output,
    //           1 Hz-120 kHz, very low THD), with the wide, soft-top traits
    //           of Millennia HV-3 / Grace m108
    //   warm  : Neve 1073 (low-mid weight, sheen), API 512 (mid push),
    //           Chandler TG2 (upper-mid aggression)
    //   iron  : Marinair / St Ives output transformers, UTC and Jensen iron
    //   tube  : Telefunken V76 (muffled top, huge lows), REDD.47 (rich mids),
    //           UA 610 (round, fat, dark top)
    modelShapeA_.setIdentity();
    modelShapeB_.setIdentity();
    modelH2_ = 0.0f;
    modelH3_ = 0.0f;
    switch (model_) {
        case PreModel::clean:
            // M5: very low distortion, a whisper of transformer 3rd, and the
            // gentle low/high extension of a low-ratio input transformer.
            modelH2_ = 0.003f;
            modelH3_ = 0.006f;
            modelShapeA_.setShelfLow(70.0, 0.7, 0.3, 2.2);
            modelShapeB_.setShelfHigh(14000.0, 0.7, 0.3, 2.2);
            break;
        case PreModel::warm:
            modelH2_ = 0.050f;
            modelH3_ = 0.020f;
            modelShapeA_.setShelfLow(120.0, 0.7, 0.5, 2.2);
            modelShapeB_.setShelfHigh(12000.0, 0.7, -0.4, 2.2);
            break;
        case PreModel::iron:
            modelH2_ = 0.015f;
            modelH3_ = 0.060f;
            modelShapeA_.setShelfLow(90.0, 0.7, 0.8, 2.2);
            modelShapeB_.setPeaking(2500.0, 1.1, 0.5);
            break;
        case PreModel::tube:
            modelH2_ = 0.090f;
            modelH3_ = 0.035f;
            modelShapeA_.setShelfLow(80.0, 0.7, 0.9, 2.2);
            modelShapeB_.setShelfHigh(10000.0, 0.7, -1.0, 2.2);
            break;
        default:
            break;
    }

    // Core material of the selected family: nickel is soft and largely
    // reversible, steel opens a wider loop with more loss.
    coreA_ = 0.35;
    coreAlpha_ = 0.03;
    coreK_ = 0.45;
    coreC_ = 0.30;
    eddyScale_ = 1.0;
    switch (model_) {
        case PreModel::clean:
            coreK_ = 0.30;
            coreC_ = 0.42;
            eddyScale_ = 0.5;
            break;
        case PreModel::warm:
            coreA_ = 0.30;
            coreAlpha_ = 0.02;
            coreK_ = 0.38;
            coreC_ = 0.35;
            eddyScale_ = 0.8;
            break;
        case PreModel::iron:
            coreA_ = 0.40;
            coreAlpha_ = 0.04;
            coreK_ = 0.58;
            coreC_ = 0.24;
            eddyScale_ = 1.2;
            break;
        case PreModel::tube:
            coreA_ = 0.36;
            coreK_ = 0.46;
            eddyScale_ = 0.9;
            break;
        case PreModel::transformer:
            coreK_ = 0.62;
            coreC_ = 0.22;
            eddyScale_ = 1.3;
            break;
        default:
            break;
    }

    modelHp_.setHighPass(hp, 0.707);
    modelLp_.setLowPass(std::min(lp, sr_ * 0.45), 0.707);
}

void Preamp::setModel(PreModel model) noexcept {
    // Clamp to the valid enum range (0..9).
    const int maxModel = static_cast<int>(PreModel::neve1073);
    int m = static_cast<int>(model);
    if (m < 0) m = 0;
    if (m > maxModel) m = maxModel;
    const PreModel clamped = static_cast<PreModel>(m);
    if (clamped == model_) return;

    model_ = clamped;
    usingGearbaseModel_ = (m >= 4);

    // A model switch must not replay the previous circuit's state.
    if (!compDelay_.empty()) {
        std::fill(compDelay_.begin(), compDelay_.end(), 0.0f);
        compDelayPos_ = 0;
    }
    toneLow_.reset();
    toneHigh_.reset();
    eqLow_.reset();
    eqMid_.reset();
    eqHigh_.reset();

    if (usingGearbaseModel_) {
        const int idx = m - 4;
        if (idx >= 0 && idx < 6 && gearbaseModels_[static_cast<std::size_t>(idx)])
            gearbaseModels_[static_cast<std::size_t>(idx)]->reset();
    } else {
        updateModelCoeffs();
    }
    updateTrafoCoeffs();
}

void Preamp::setTone610(double freqLo, double gainLo, double freqHi, double gainHi) noexcept {
    toneLow_.setShelfLow(std::min(freqLo, sr_ * 0.45), 0.707, gainLo, 1.0);
    toneHigh_.setShelfHigh(std::min(freqHi, sr_ * 0.45), 0.707, gainHi, 1.0);
}

void Preamp::setEq1073(double midFreq, double gainLo, double gainMid, double gainHi) noexcept {
    eqLow_.setShelfLow(std::min(110.0, sr_ * 0.45), 0.707, gainLo, 1.0);
    eqMid_.setPeaking(std::min(midFreq, sr_ * 0.45), 0.9, gainMid);
    eqHigh_.setShelfHigh(std::min(12000.0, sr_ * 0.45), 0.707, gainHi, 1.0);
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
    trafoSmoother_.setTarget(t);
    updateTrafoCoeffs();
}

void Preamp::setHysteresis(double percent) noexcept {
    hyst_ = static_cast<float>(std::fmax(0.0, std::fmin(1.0, percent / 100.0)));
}

double Preamp::hysteresis(double H) noexcept {
    // Normalised Jiles-Atherton style core: Langevin anhysteretic curve with
    // an irreversible (rate-dependent) lag that opens the hysteresis loop.
    constexpr double Ms = 1.0;

    const double He = H + coreAlpha_ * hystM_;
    const double Man = Ms * langevin(He / coreA_);
    const double h = static_cast<double>(hyst_);

    if (h <= 0.001) {
        hystM_ = Man;
        hystH_ = H;
        return Man;
    }

    const double delta = (H >= hystH_) ? 1.0 : -1.0;
    const double dH = H - hystH_;
    // Eddy-current loss grows with the flux rate, so fast (HF) flux swings
    // see a wider effective loop than slow (LF) ones.
    const double rateLoss = 1.0 + eddyScale_ * std::min(1.0, std::fabs(dH) * 40.0);
    const double kEff = std::max(1e-3, coreK_ * h * rateLoss);

    double dMirr = (Man - hystMirr_) * dH / (kEff * delta);
    dMirr = std::max(-0.5, std::min(0.5, dMirr));

    hystMirr_ = std::max(-2.0, std::min(2.0, hystMirr_ + dMirr));
    hystM_ = std::max(-4.0, std::min(4.0, hystMirr_ + coreC_ * (Man - hystMirr_)));

    hystH_ = H;
    return hystM_;
}

void Preamp::updateTrafoCoeffs() noexcept {
    // Phantom feed: the 6.8k pair sits in parallel with the input load and the
    // 47 uF DC-blocking caps set the infrasonic corner with it.
    const double sourceOhm = pad_ ? 300.0 : 1500.0;
    const double phantomOhm = 3400.0; // 2 x 6.8k
    const double blockingHz = 1.0 / (2.0 * kPi * 47.0e-6 * (sourceOhm + phantomOhm));
    phantomBlock_.setHighPass(std::min(blockingHz, sr_ * 0.45), 0.707);

    // Miller/compensation capacitance, emitter bypass and the feedback cap.
    millerLp_.setLowPass(std::min(17000.0, sr_ * 0.45), 0.7);
    bypassShelf_.setShelfHigh(900.0, 0.7, 0.35, 1.0);
    feedbackHf_.setShelfHigh(8000.0, 0.7, -0.35, 1.0);

    if (trafo_ <= 0.001f) {
        trafoHf_.setIdentity();
        trafoRes_.setIdentity();
        trafoRatio_ = 1.0f;
        trafoLoad_ = 1.0f;
        coreBias_ = 0.0f;
        return;
    }

    // Input/output transformer network: winding resistance, leakage
    // inductance and winding capacitance form a damped 2nd-order resonance,
    // loaded by the source impedance and the output load. The pad switches
    // the source impedance, so it also changes the damping.
    const double load = pad_ ? 0.55 : 1.0;
    trafoLoad_ = static_cast<float>(0.85 + 0.15 * load);
    trafoRes_.setLowPass(std::min(24000.0, sr_ * 0.45), static_cast<float>(0.5 + 0.4 * load));

    // Leakage-inductance style top-end roll-off (core + coupling). Clamp for
    // low sample rates so the cutoff always stays below Nyquist.
    trafoHf_.setLowPass(std::min(18000.0, sr_ * 0.45), 0.6);

    // Effective turns ratio per circuit: a step-up input transformer drives
    // the core harder, a low-ratio output transformer less.
    switch (model_) {
        case PreModel::clean:
            trafoRatio_ = 0.85f;
            break;
        case PreModel::warm:
            trafoRatio_ = 1.10f;
            break;
        case PreModel::iron:
            trafoRatio_ = 1.25f;
            break;
        case PreModel::tube:
            trafoRatio_ = 1.00f;
            break;
        default:
            trafoRatio_ = 1.05f;
            break;
    }

    // Class-A stages push DC through the primary, shifting the B-H operating
    // point away from the origin. The M5's output is DC-coupled, so the clean
    // model has no output-transformer bias.
    coreBias_ = model_ == PreModel::clean
                    ? 0.0f
                    : static_cast<float>(0.04 + 0.08 * trafo_) *
                          (model_ == PreModel::iron ? 1.25f : 1.0f);
}

float Preamp::saturate(float x, float d) const noexcept {
    switch (model_) {
        case PreModel::clean: {
            // High-headroom front end: the drive control barely moves the
            // curve before clipping, like the M5's +30 dB Class A stage.
            const float dEff = 1.0f + (d - 1.0f) * 0.25f;
            return rationalTanh(x * dEff) / dEff;
        }

        case PreModel::warm: {
            constexpr float b = 0.10f;
            const float tb = rationalTanh(b);
            return (rationalTanh(x * d + b) - tb) / (d * (1.0f - tb * tb));
        }

        case PreModel::iron: {
            // Summed odd harmonics; unity slope at 0.
            return (rationalTanh(x * d * 1.4f) + 0.15f * rationalTanh(x * d * 3.0f)) / (d * 1.85f);
        }

        case PreModel::tube:
        default: {
            constexpr float b = 0.22f;
            const float tb = rationalTanh(b);
            return (rationalTanh(x * d * 1.2f + b) - tb) / (d * 1.2f * (1.0f - tb * tb));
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
    trafoRes_.reset();
    phantomBlock_.reset();
    millerLp_.reset();
    bypassShelf_.reset();
    feedbackHf_.reset();
    modelHp_.reset();
    modelLp_.reset();
    modelShapeA_.reset();
    modelShapeB_.reset();
    toneLow_.reset();
    toneHigh_.reset();
    eqLow_.reset();
    eqMid_.reset();
    eqHigh_.reset();
    if (!compDelay_.empty()) {
        std::fill(compDelay_.begin(), compDelay_.end(), 0.0f);
        compDelayPos_ = 0;
    }
    flux_ = 0.0;
    hystM_ = 0.0;
    hystMirr_ = 0.0;
    hystH_ = 0.0;
    hystPrev_ = 0.0;
    autoPreEnv_ = 0.0;
    autoPostEnv_ = 0.0;
    dcX1_ = 0.0f;
    dcY1_ = 0.0f;
    for (Biquad* bq : {&lowShelf_, &trafoHf_, &trafoRes_, &phantomBlock_, &millerLp_,
                       &bypassShelf_, &feedbackHf_, &modelHp_, &modelLp_, &modelShapeA_,
                       &modelShapeB_, &toneLow_, &toneHigh_, &eqLow_, &eqMid_, &eqHigh_})
        bq->snapRamp();
    trimSmoother_.snapToTarget();
    trafoSmoother_.snapToTarget();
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
    if (usingGearbaseModel_) {
        processGearbase(x, n);
        return;
    }

    // Input coupling of the selected circuit (runs at the base rate).
    phantomBlock_.process(x, n);
    modelHp_.process(x, n);

    const bool trafoOn = trafo_ > 0.001f;
    const float dcR = static_cast<float>(dcR_);
    const double a = fluxA_;

    for (int i = 0; i < n; ++i) {
        x[i] = os_.process(x[i], [&](double v) {
            // Auto-gain reference is the signal after the pad/phase trim but
            // before PRE GAIN, so the pad attenuates the output as expected
            // while PRE GAIN still acts as drive with automatic makeup for
            // the non-linear loss.
            const float trim = trimSmoother_.tick();
            const float padded = static_cast<float>(v) * trim;
            autoPreEnv_ += (static_cast<double>(padded) * static_cast<double>(padded) - autoPreEnv_) * kEnvOs_;

            const float pre = padded * gainSmoother_.tick();

            const float drv = driveSmoother_.tick();
            const bool saturateOn = drv > 1.0001f;
            const float shaped = saturateOn ? saturate(pre, drv) : pre;
            const float sq = shaped * shaped;
            // The circuit's own harmonic signature fades in with drive so
            // Drive = 0 % stays neutral.
            const float modelScale = std::clamp((drv - 1.0f) / 3.0f, 0.0f, 1.0f);
            const float c2 = h2Smoother_.tick() * 0.8f + modelH2_ * modelScale;
            const float c3 = h3Smoother_.tick() * 1.2f + modelH3_ * modelScale;
            double y = static_cast<double>(shaped) + c2 * sq + c3 * sq * shaped;
            const float trafoNow = trafoSmoother_.tick();
            const double tDrive = 1.0 + 8.0 * static_cast<double>(trafoNow);

            if (trafoNow > 0.001f) {
                // Leaky integrator (flux) -> J-A hysteresis core ->
                // differentiator. Distorts lows more than highs and
                // reconstructs highs cleanly.
                flux_ = a * flux_ + (1.0 - a) * y;
                // Drive the core, then normalise back so the small-signal gain
                // stays unity (same convention as tanh(x*d)/d).
                const double ratio = static_cast<double>(trafoRatio_);
                const double M = hysteresis(flux_ * tDrive * ratio + static_cast<double>(coreBias_)) /
                                 (tDrive * ratio);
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

    millerLp_.process(x, n);

    // Output bandwidth and assembled tone signature of the selected circuit.
    modelLp_.process(x, n);
    modelShapeA_.process(x, n);
    modelShapeB_.process(x, n);
    bypassShelf_.process(x, n);
    feedbackHf_.process(x, n);

    if (trafoOn || trafoSmoother_.current() > 0.001f) {
        trafoRes_.process(x, n);
        trafoHf_.process(x, n);
        for (int i = 0; i < n; ++i) x[i] *= trafoLoad_;
    }

    lowShelf_.process(x, n);

    // Auto gain: hold the post-stage RMS at the pre-stage level, so drive and
    // colour changes do not move the output. Then the manual output trim.
    // The makeup smoother keeps running while auto gain is off so toggling it
    // returns to unity smoothly instead of stepping from the last makeup.
    for (int i = 0; i < n; ++i) {
        autoPostEnv_ += (static_cast<double>(x[i]) * static_cast<double>(x[i]) - autoPostEnv_) * kEnvBase_;

        if (autoGain_) {
            // Only correct once both envelopes carry signal; otherwise hold
            // unity so silence and start-up do not cause a boost.
            double ratio = 1.0;
            if (autoPreEnv_ > 1e-9 && autoPostEnv_ > 1e-9) ratio = std::sqrt(autoPreEnv_ / autoPostEnv_);

            const float clamped = static_cast<float>(std::max(0.063, std::min(8.0, ratio))); // -24..+18 dB
            autoSmoother_.setTarget(clamped);
        } else {
            autoSmoother_.setTarget(1.0f);
        }
        x[i] *= autoSmoother_.tick();
        x[i] *= outSmoother_.tick();
    }
}

void Preamp::processGearbase(float* x, int n) noexcept {
    // Input coupling of the selected circuit (base rate).
    phantomBlock_.process(x, n);
    modelHp_.process(x, n);

    // Pre Gain and its auto-gain reference, exactly as the legacy path does.
    for (int i = 0; i < n; ++i) {
        const float gained = x[i] * gainSmoother_.tick();
        autoPreEnv_ += (static_cast<double>(gained) * static_cast<double>(gained) - autoPreEnv_) * kEnvBase_;
        x[i] = gained;
    }

    const int idx = static_cast<int>(model_) - 4;
    GearbaseModel* model =
        (idx >= 0 && idx < 6) ? gearbaseModels_[static_cast<std::size_t>(idx)].get() : nullptr;

    // Block up -> model at 4x -> block down. Chunked to the prepared max block.
    int done = 0;
    while (done < n) {
        const int chunk = std::min(n - done, maxBlock_);
        os_.upBlock(x + done, osScratch_.data(), chunk);
        if (model != nullptr) {
            float* io = osScratch_.data();
            model->process(&io, chunk * 4, 1);
        }
        os_.downBlock(osScratch_.data(), x + done, chunk);
        done += chunk;
    }

    // Base-rate compensation delay for constant latency across the bank.
    if (!compDelay_.empty()) {
        const int len = static_cast<int>(compDelay_.size());
        for (int i = 0; i < n; ++i) {
            const float delayed = compDelay_[static_cast<std::size_t>(compDelayPos_)];
            compDelay_[static_cast<std::size_t>(compDelayPos_)] = x[i];
            compDelayPos_ = (compDelayPos_ + 1) % len;
            x[i] = delayed;
        }
    }

    millerLp_.process(x, n);
    modelLp_.process(x, n);
    modelShapeA_.process(x, n);
    modelShapeB_.process(x, n);
    bypassShelf_.process(x, n);
    feedbackHf_.process(x, n);
    lowShelf_.process(x, n);

    // Auto gain makeup + manual output trim (the pre-stage envelope is only
    // fed by the legacy path, matching the JUCE processor). The smoother runs
    // while auto gain is off so toggling it returns to unity smoothly.
    for (int i = 0; i < n; ++i) {
        autoPostEnv_ +=
            (static_cast<double>(x[i]) * static_cast<double>(x[i]) - autoPostEnv_) * kEnvBase_;

        if (autoGain_) {
            double ratio = 1.0;
            if (autoPreEnv_ > 1e-9 && autoPostEnv_ > 1e-9)
                ratio = std::sqrt(autoPreEnv_ / autoPostEnv_);
            const float clamped = static_cast<float>(std::max(0.063, std::min(8.0, ratio)));
            autoSmoother_.setTarget(clamped);
        } else {
            autoSmoother_.setTarget(1.0f);
        }

        x[i] *= autoSmoother_.tick();
        x[i] *= outSmoother_.tick();
    }

    // Circuit tone stack at the base rate.
    switch (model_) {
        case PreModel::ua610:
            toneLow_.process(x, n);
            toneHigh_.process(x, n);
            break;
        case PreModel::neve1073:
            eqLow_.process(x, n);
            eqMid_.process(x, n);
            eqHigh_.process(x, n);
            break;
        default:
            break;
    }
}

} // namespace vocalprep
