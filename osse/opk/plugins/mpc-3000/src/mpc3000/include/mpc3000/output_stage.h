#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace mpc3000 {

struct OutputStageConfig {
  int mode = 0;            // 0=Clean, 1=MPC3000, 2=Driven
  double drivePct = 20.0;  // 0..100
  double reconFcHz = 26000.0;
  bool deemphasis = false;
  double noisePct = 0.0;
  double crosstalkPct = 0.0;
  int osFactor = 0;        // 0=auto
};

// Calibration hooks for matching measured MPC3000 hardware captures.
// Defaults reproduce the uncalibrated hardware-model scaffold. Only values
// measured against real hardware should be treated as validated; see
// docs/hardware-emulation/mpc3000-output-stage-research.md.
struct OutputStageCalibration {
  // DAC transfer character (PCM69A-inspired behavioral model).
  double dacLevels = 131072.0;   // 18-bit-scale ladder resolution
  double carryBump = 3.5e-5;     // bit-4 carry/nonlinearity character amplitude
  double noiseShape = 0.95;      // first-order shaper feedback for the LSB path
  double dacNoiseScale = 0.35;    // shaped LSB noise scale
  // Reconstruction filter (service-manual two-stage active LPF).
  double reconQ1 = 0.5412;        // 4th-order Butterworth stage 1
  double reconQ2 = 1.3066;        // 4th-order Butterworth stage 2
  double reconFcScale = 1.0;      // multiplier on the configured cutoff
  double ivPoleHz = 0.0;          // I-V stage pole (0 = bypass; candidate ~80 kHz)
  // Output-stage trims.
  double outputGain = 1.0;        // linear output trim
  double noiseScale = 1.0;        // multiplier on outstage.noise
  double crosstalkScale = 1.0;    // multiplier on outstage.crosstalk
  double dcBlockR = 0.995;        // DC-blocker coefficient
};

// Master-bus output-stage hardware model (MPC3000-informed, NOT hardware-validated).
// Signal chain modeled from public service-manual component facts: SM5841 8x
// oversampling FIR, PCM69A 18-bit hybrid DAC, and a 4-pole reconstruction filter
// (two cascaded active stages) plus output drive. Digital/inspired scaffold, not a
// component-level circuit simulation. Validation status is pending until compared
// against real MPC3000 captures - see docs/hardware-emulation/mpc3000-output-stage-research.md.
// Clean mode is a bit-identical passthrough (null-test anchor).
class OutputStage {
public:
  static constexpr const char* kModelId = "mpc3000-output-stage-hw-model-v1";
  static constexpr const char* kValidationStatus = "pending_hardware_capture";

  void prepare(double sampleRate, int maxBlockFrames);
  void reset();
  void setConfig(const OutputStageConfig& c);
  const OutputStageConfig& config() const { return m_cfg; }

  /** Apply measured/calibration constants. Coefficients are updated on the next process call. */
  void setCalibration(const OutputStageCalibration& c);
  const OutputStageCalibration& calibration() const { return m_cal; }

  // In-place interleaved stereo. Allocation-free after prepare().
  void process(float* interleavedStereo, int frames);

  // Exposed for spec/verification tests.
  static const float* stageCoeffs(int stage, size_t& n);

  /** Latency of the active colour/oversampling chain in base-rate samples (0 in clean mode). */
  int latencySamples() const;

private:
  struct Biquad {
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    double z1L = 0, z2L = 0, z1R = 0, z2R = 0;
    inline void process(double& l, double& r) {
      const double yL = b0 * l + z1L;
      z1L = b1 * l - a1 * yL + z2L;
      z2L = b2 * l - a2 * yL;
      const double yR = b0 * r + z1R;
      z1R = b1 * r - a1 * yR + z2R;
      z2R = b2 * r - a2 * yR;
      l = yL; r = yR;
    }
    void reset() { z1L = z2L = z1R = z2R = 0; }
  };

  // Fixed-size 2x FIR stage (symmetric taps). Used for both up and down.
  struct Fir2x {
    static constexpr size_t kMaxTaps = 80;
    std::array<float, kMaxTaps> taps{};
    size_t n = 0; // actual tap count
    // Ring history for upsample input (stores input samples).
    std::array<float, kMaxTaps> hL{};
    std::array<float, kMaxTaps> hR{};
    size_t pos = 0;
    void configure(const float* coeffs, size_t count);
    void reset();
    // Push one input sample and produce 2 output samples (upsample by 2, zero-stuffed).
    void up2(float inL, float inR, float& o0L, float& o0R, float& o1L, float& o1R);
    // Consume 2 input samples and produce 1 output sample (downsample by 2, with anti-alias).
    void down2(float in0L, float in0R, float in1L, float in1R, float& outL, float& outR);
  };

  void updateFilters();
  static Biquad makeLowpass(double fs, double fc, double q);
  static Biquad makeDeemphasis(double fs);

  OutputStageConfig m_cfg;
  OutputStageCalibration m_cal;
  double m_sampleRate = 44100.0;
  int m_maxBlock = 0;
  int m_os = 1;

  std::vector<float> m_osBuf; // interleaved stereo at OS rate

  Fir2x m_up1, m_up2, m_up3;
  Fir2x m_dn1, m_dn2, m_dn3;

  struct OnePole {
    double a = 0.0;
    double zL = 0.0, zR = 0.0;
    void setCutoff(double fs, double fc) {
      if (!std::isfinite(fs) || fs <= 0.0) fs = 44100.0;
      if (!std::isfinite(fc)) fc = 0.0;
      a = std::exp(-2.0 * 3.14159265358979323846 * std::max(1.0, fc) / std::max(1.0, fs));
    }
    inline void process(double& l, double& r) {
      zL = a * zL + (1.0 - a) * l;
      zR = a * zR + (1.0 - a) * r;
      l = zL; r = zR;
    }
    void reset() { zL = zR = 0.0; }
  };

  // MPC3000 service-manual block diagrams show the reconstruction filter as two
  // cascaded active low-pass stages per channel (M5220L dual op-amp). Model it as
  // a 4th-order Butterworth cascade rather than a single 2-pole biquad.
  Biquad m_reconLpf;
  Biquad m_reconLpf2;
  // I-V converter (NJM5532D) feedback-network pole. Optional; bypassed by default.
  OnePole m_ivLpf;
  Biquad m_deemph;

  // DAC/transfer character scaffold: quantized ladder + shaped residual + soft
  // nonlinearity. Inspired by vintage sampler output stages, not a hardware-
  // validated chip emulation. State per channel.
  double m_dacNsErrL = 0.0;
  double m_dacNsErrR = 0.0;
  uint32_t m_dacRng = 0x9e3779b9u;
  inline double dacNoise() {
    m_dacRng = m_dacRng * 1664525u + 1013904223u;
    return double(int32_t(m_dacRng >> 8)) / double(0x800000); // [-1,1)
  }
  double applyDacCharacter(double x, double& nsErr);

  uint32_t m_noise = 0x12345678u;
  inline float noiseSample() {
    m_noise = m_noise * 1664525u + 1013904223u;
    return float(int32_t(m_noise >> 9)) / float(0x400000);
  }

  double m_dcXL = 0, m_dcYL = 0, m_dcXR = 0, m_dcYR = 0;
  bool m_filtersDirty = true;
};

} // namespace mpc3000
