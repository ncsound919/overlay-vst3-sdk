#pragma once

// Mic preamp stage for Vocal Prep: smoothed pre-gain, a selectable soft
// saturation model, explicit 2nd/3rd harmonic injection, a transformer core
// with Jiles-Atherton-style hysteresis, and a low shelf, all followed by an
// auto-gain makeup and an output trim. The non-linear section runs at 4x
// oversampling (see Halfband.h).
//
// Re-expressed without JUCE from E:\VST PLUGINS\VocalPrep\Source\Dsp\Preamp.*:
// juce::dsp::Oversampling is replaced by the fleet's JUCE-free halfband
// oversampler; every coefficient, envelope and transfer function is kept.

#include <array>
#include <cmath>
#include <memory>
#include <vector>

#include "Biquad.h"
#include "Halfband.h"
#include "MpmModel.h"
#include "Smoother.h"

namespace vocalprep {

enum class PreModel {
    clean = 0,       // symmetric tanh - odd harmonics
    warm = 1,        // asymmetric bias - even harmonics
    iron = 2,        // summed odd harmonics - transformer colour
    tube = 3,        // stronger asymmetric bias - valve colour (basic)
    tube2 = 4,       // triode gain stage + transformer + DC servo (AnalogCore)
    tape = 5,        // tape saturator + hysteresis + HF loss + DC block
    transformer = 6, // transformer core saturation + leakage inductance
    console = 7,     // input iron -> character stage -> DC servo -> tilt -> output
    ua610 = 8,       // UA 610-style: two tube stages into input/output iron
    neve1073 = 9     // Neve 1073-style: Class-A stage, 80 Hz 18 dB/oct HPF, iron
};

class Preamp {
  public:
    Preamp() = default;

    // `maxBlockSize` is kept for API parity with the original; the halfband
    // oversampler is per-sample and needs no block bound.
    void prepare(double sr, int maxBlockSize);
    int latencyInSamples() const noexcept { return os_.latencySamples() + gearbaseLatencyBase_; }

    void setPreGainDb(double db) noexcept { gainSmoother_.setTarget(dbToLinear(db)); }
    void setChar(double c) noexcept; // 0..1, non-linearity drive
    void setHarmonics(double percent2, double percent3) noexcept;
    void setTransformer(double percent) noexcept;
    void setHysteresis(double percent) noexcept; // core loop width
    void setOutputDb(double db) noexcept { outSmoother_.setTarget(dbToLinear(db)); }
    void setAutoGain(bool on) noexcept { autoGain_ = on; }

    // Stereo link: copy the auto-gain envelopes and smoother from another
    // instance so both channels apply the same makeup gain.
    void copyDynamicsFrom(const Preamp& other) noexcept {
        autoPreEnv_ = other.autoPreEnv_;
        autoPostEnv_ = other.autoPostEnv_;
        autoSmoother_ = other.autoSmoother_;
    }

    void setLowShelf(double freqHz, double gainDb) noexcept;

    // 610 feedback-style tone shelves and the 1073 3-band EQ (base rate,
    // after the makeup gain so a tone boost is not cancelled by auto gain).
    void setTone610(double freqLo, double gainLo, double freqHi, double gainHi) noexcept;
    void setEq1073(double midFreq, double gainLo, double gainMid, double gainHi) noexcept;

    void setPad(bool on) noexcept
    {
        if (on == pad_) return;
        pad_ = on; // -20 dB input pad: changes the source impedance too
        trimSmoother_.setTarget(trimTarget());
        updateTrafoCoeffs();
    }
    void setPhase(bool invert) noexcept
    {
        phase_ = invert;
        trimSmoother_.setTarget(trimTarget());
    }
    void setModel(PreModel model) noexcept;

    void process(float* x, int n) noexcept;

    // Clears the running state without reallocating (OPK reset()).
    void reset() noexcept;

  private:
    static float dbToLinear(double db) noexcept {
        return static_cast<float>(std::pow(10.0, db / 20.0));
    }
    float trimTarget() const noexcept
    {
        return (pad_ ? 0.1f : 1.0f) * (phase_ ? -1.0f : 1.0f);
    }
    float saturate(float x, float d) const noexcept;
    double hysteresis(double H) noexcept;
    void updateTrafoCoeffs() noexcept;
    void updateModelCoeffs() noexcept;
    void processGearbase(float* x, int n) noexcept;


    Oversampler4x os_;

    Smoother gainSmoother_;
    Smoother driveSmoother_, h2Smoother_, h3Smoother_;
    Smoother trimSmoother_;  // pad (x0.1) and phase (x-1) input trim
    Smoother trafoSmoother_; // transformer drive amount
    Biquad lowShelf_;
    Biquad trafoHf_;
    Biquad trafoRes_; // leakage inductance + winding capacitance resonance
    Biquad phantomBlock_; // 47 uF DC-blocking cap into the source impedance
    Biquad millerLp_;     // Miller/compensation capacitance
    Biquad bypassShelf_;  // emitter bypass capacitor
    Biquad feedbackHf_;   // feedback capacitor across the gain stage
    float  trafoRatio_ = 1.0f; // effective turns ratio into the core
    float  trafoLoad_ = 1.0f;  // source/load resistance scaling
    float  coreBias_ = 0.0f;   // class-A DC magnetization offset
    Biquad modelHp_, modelLp_; // per-model coupling caps / stage bandwidth
    Biquad modelShapeA_, modelShapeB_; // assembled tone signature of the circuit
    float modelH2_ = 0.0f;    // intrinsic 2nd/3rd harmonic of the circuit,
    float modelH3_ = 0.0f;    // scaled by drive so 0 % stays neutral

    // Core material of the selected circuit (J-A parameters), so each model
    // has its own loop shape rather than one generic transformer.
    double coreA_ = 0.35;
    double coreAlpha_ = 0.03;
    double coreK_ = 0.45;
    double coreC_ = 0.30;
    double eddyScale_ = 1.0;
    Biquad toneLow_, toneHigh_;    // 610 tone shelves (base rate)
    Biquad eqLow_, eqMid_, eqHigh_; // 1073 3-band EQ (base rate)
    int maxBlock_ = 512;
    double sr_ = 48000.0;
    double osSr_ = 192000.0;
    float drive_ = 1.0f;
    float h2_ = 0.0f;
    float h3_ = 0.0f;
    float trafo_ = 0.0f;
    float hyst_ = 0.5f;
    double lowShelfFreq_ = 0.0;
    double lowShelfGain_ = 0.0;
    bool lowShelfValid_ = false;
    bool pad_ = false;
    bool phase_ = false;
    PreModel model_ = PreModel::warm;

    // Gearbase-derived model bank (indices 4-9). Prepared once in prepare(),
    // selected by setModel(); process() runs them at the 4x rate.
    using GearbaseModel = MpmModel;
    std::array<std::unique_ptr<GearbaseModel>, 6> gearbaseModels_;
    int gearbaseLatencyBase_ = 0; // max base-rate latency across the bank
    bool usingGearbaseModel_ = false;
    std::vector<float> osScratch_;  // 4x block buffer for the model bank
    std::vector<float> compDelay_;  // base-rate latency compensation
    int compDelayPos_ = 0;

    // Transformer core: flux (leaky integrator) -> J-A hysteresis -> diff.
    double fluxA_ = 0.9998;
    double flux_ = 0.0;
    double hystM_ = 0.0;    // magnetization state
    double hystMirr_ = 0.0; // irreversible magnetization
    double hystH_ = 0.0;    // previous field
    double hystPrev_ = 0.0; // previous magnetization (differentiator)

    // Auto gain (RMS compensation of the non-linear stage).
    bool autoGain_ = true;
    double autoPreEnv_ = 0.0;
    double autoPostEnv_ = 0.0;
    double kEnvBase_ = 0.0001;
    double kEnvOs_ = 0.000025;
    Smoother autoSmoother_;
    Smoother outSmoother_;

    // One-pole DC blocker, running at the oversampled rate.
    double dcR_ = 0.9998;
    float dcX1_ = 0.0f;
    float dcY1_ = 0.0f;
};

} // namespace vocalprep
