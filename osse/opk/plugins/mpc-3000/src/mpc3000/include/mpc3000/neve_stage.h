#pragma once

#include <algorithm>
#include <cmath>

namespace mpc3000 {

// Behavioral Neve-style console preamp: BA283/AV Class-A gain stage into
// Marinair/LO1166-style iron. Fitted to published data, NOT measured against
// hardware. Every constant is labelled in
// docs/research/neve-console-provenance.md, which is the gate for changing it.
//
// No oversampling: the saturators use first-order antiderivative antialiasing
// (ADAA), so the stage adds zero latency and needs no host PDC change. The
// console plan allows either 8x oversampling or antiderivative antialiasing for
// the nonlinear blocks; ADAA is the cheaper of the two and keeps the mixer's
// latency accounting untouched.
class NeveStage {
public:
  static constexpr const char* kModelId = "neve-console-preamp-behavioral-v1";
  static constexpr const char* kValidationStatus = "fitted_not_hardware_validated";

  struct Config {
    // 0 = bypass (bit-exact passthrough). 100 = +18 dB into the gain stage.
    double drivePct = 0.0;
  };

  void prepare(double sampleRate);
  void reset();
  void setConfig(const Config& c) { m_cfg = c; }
  const Config& config() const { return m_cfg; }
  bool bypassed() const { return !(m_cfg.drivePct > 0.05); }

  // In-place interleaved stereo. Allocation-free.
  void process(float* interleavedStereo, int frames);

private:
  struct Channel {
    double lf = 0.0;                    // 120 Hz iron LF-emphasis state
    double adaaIn = 0.0, adaaInF = 0.0; // gain-stage ADAA memory
    double adaaOut = 0.0, adaaOutF = 0.0; // output-iron ADAA memory
    double dcX = 0.0, dcY = 0.0;        // DC blocker (after the asymmetric stage)
  };

  static double adaaTanh(double x, double& xPrev, double& fPrev);
  double shape(double x, Channel& c) const;

  Config m_cfg{};
  double m_sampleRate = 44100.0;
  double m_lfCoeff = 0.0;
  double m_dcCoeff = 0.0;
  double m_smoothCoeff = 0.0;
  // Smoothed so turning Drive does not zipper the gain stage.
  double m_gain = 1.0;
  double m_makeup = 1.0;
  double m_bias = 0.0;
  Channel m_ch[2];
};

} // namespace mpc3000
