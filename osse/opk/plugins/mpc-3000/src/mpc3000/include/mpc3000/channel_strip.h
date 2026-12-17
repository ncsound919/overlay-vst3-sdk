#pragma once

#include "mpc3000/neve_stage.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace mpc3000 {

// Console channel strip. Linear biquad HPF/EQ and a simple peak compressor around
// the NeveStage preamp (BA283-style gain stage + iron, fitted - see
// docs/research/neve-console-provenance.md). Not a circuit-level simulation.

struct Biquad {
  float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
  float z1 = 0, z2 = 0;
  void reset() { z1 = z2 = 0; }
  inline float process(float x) {
    if (!std::isfinite(x)) x = 0.0f;
    if (!std::isfinite(z1) || !std::isfinite(z2)) reset();
    const float y = b0 * x + z1;
    const float nextZ1 = b1 * x - a1 * y + z2;
    const float nextZ2 = b2 * x - a2 * y;
    if (!std::isfinite(y) || !std::isfinite(nextZ1) || !std::isfinite(nextZ2)) { reset(); return 0.0f; }
    z1 = nextZ1; z2 = nextZ2;
    return y;
  }
  static double safeSr(double sr) { return (std::isfinite(sr) && sr > 0.0) ? sr : 44100.0; }
  static double safeFreq(double sr, double freq) {
    const double srSafe = safeSr(sr);
    const double freqSafe = std::isfinite(freq) ? freq : 20.0;
    return std::clamp(freqSafe, 20.0, std::max(20.0, srSafe * 0.49));
  }
  static double safeQ(double q) { return std::max(0.05, std::isfinite(q) ? q : 0.70710678); }
  static double safeGainDb(double gainDb) { return std::isfinite(gainDb) ? std::clamp(gainDb, -120.0, 120.0) : 0.0; }
  void setLowPass(double sr, double freq, double q = 0.70710678) {
    sr = safeSr(sr); freq = safeFreq(sr, freq); q = safeQ(q);
    const double w0 = 2.0 * 3.141592653589793 * freq / sr;
    const double c = std::cos(w0), s = std::sin(w0), a = s / (2.0 * q);
    const double inv = 1.0 / (1.0 + a);
    b0 = float(((1.0 - c) * 0.5) * inv); b1 = float((1.0 - c) * inv); b2 = b0;
    a1 = float((-2.0 * c) * inv); a2 = float((1.0 - a) * inv);
  }
  void setHighPass(double sr, double freq, double q = 0.70710678) {
    sr = safeSr(sr); freq = safeFreq(sr, freq); q = safeQ(q);
    const double w0 = 2.0 * 3.141592653589793 * freq / sr;
    const double c = std::cos(w0), s = std::sin(w0), a = s / (2.0 * q);
    const double inv = 1.0 / (1.0 + a);
    b0 = float(((1.0 + c) * 0.5) * inv); b1 = float((-(1.0 + c)) * inv); b2 = b0;
    a1 = float((-2.0 * c) * inv); a2 = float((1.0 - a) * inv);
  }
  void setPeaking(double sr, double freq, double gainDb, double q = 0.70710678) {
    sr = safeSr(sr); freq = safeFreq(sr, freq); q = safeQ(q); gainDb = safeGainDb(gainDb);
    const double A = std::pow(10.0, gainDb / 40.0);
    const double w0 = 2.0 * 3.141592653589793 * freq / sr;
    const double c = std::cos(w0), s = std::sin(w0), a = s / (2.0 * q);
    const double inv = 1.0 / (1.0 + a / A);
    b0 = float((1.0 + a * A) * inv); b1 = float((-2.0 * c) * inv); b2 = float((1.0 - a * A) * inv);
    a1 = b1; a2 = float((1.0 - a / A) * inv);
  }
  void setLowShelf(double sr, double freq, double gainDb, double q = 0.70710678) {
    sr = safeSr(sr); freq = safeFreq(sr, freq); q = safeQ(q); gainDb = safeGainDb(gainDb);
    const double A = std::pow(10.0, gainDb / 40.0);
    const double w0 = 2.0 * 3.141592653589793 * freq / sr;
    const double c = std::cos(w0), s = std::sin(w0), a = s / (2.0 * q);
    const double sqrt2Aq = 2.0 * std::sqrt(A) * a;
    const double inv = 1.0 / ((A + 1) + (A - 1) * c + sqrt2Aq);
    b0 = float(A * ((A + 1) - (A - 1) * c + sqrt2Aq) * inv);
    b1 = float(2.0 * A * ((A - 1) - (A + 1) * c) * inv);
    b2 = float(A * ((A + 1) - (A - 1) * c - sqrt2Aq) * inv);
    a1 = float(-2.0 * ((A - 1) + (A + 1) * c) * inv);
    a2 = float(((A + 1) + (A - 1) * c - sqrt2Aq) * inv);
  }
  void setHighShelf(double sr, double freq, double gainDb, double q = 0.70710678) {
    sr = safeSr(sr); freq = safeFreq(sr, freq); q = safeQ(q); gainDb = safeGainDb(gainDb);
    const double A = std::pow(10.0, gainDb / 40.0);
    const double w0 = 2.0 * 3.141592653589793 * freq / sr;
    const double c = std::cos(w0), s = std::sin(w0), a = s / (2.0 * q);
    const double sqrt2Aq = 2.0 * std::sqrt(A) * a;
    const double inv = 1.0 / ((A + 1) - (A - 1) * c + sqrt2Aq);
    b0 = float(A * ((A + 1) + (A - 1) * c + sqrt2Aq) * inv);
    b1 = float(-2.0 * A * ((A - 1) + (A + 1) * c) * inv);
    b2 = float(A * ((A + 1) + (A - 1) * c - sqrt2Aq) * inv);
    a1 = float(2.0 * ((A - 1) - (A + 1) * c) * inv);
    a2 = float(((A + 1) - (A - 1) * c - sqrt2Aq) * inv);
  }
};

struct ChannelStrip {
  double sr = 44100.0;
  bool srInitialized = false;
  bool enabled = true;
  // params
  float hpfHz = 20.0f;
  float loGainDb = 0.0f, loFreq = 60.0f;
  float lmGainDb = 0.0f, lmFreq = 360.0f;
  float hmGainDb = 0.0f, hmFreq = 3600.0f;
  float hiGainDb = 0.0f, hiFreq = 10000.0f;
  float drivePct = 0.0f;
  float compThrDb = -18.0f, compRatio = 2.0f;
  // Console preamp colour stage; driven by drivePct, bit-exact bypass at 0.
  NeveStage neve;
  // state
  Biquad hpfL, hpfR, loL, loR, lmL, lmR, hmL, hmR, hiL, hiR;
  float compEnv = 0.0f;
  float dcXL = 0.0f, dcYL = 0.0f, dcXR = 0.0f, dcYR = 0.0f;
  // cached param fingerprint to avoid re-coeffing every sample
  uint64_t coeffKey = 0;

  void reset() {
    hpfL.reset(); hpfR.reset(); loL.reset(); loR.reset(); lmL.reset(); lmR.reset();
    hmL.reset(); hmR.reset(); hiL.reset(); hiR.reset();
    compEnv = 0.0f; dcXL = dcYL = dcXR = dcYR = 0.0f; coeffKey = 0;
    neve.reset();
  }
  void setSampleRate(double sampleRate) {
    const double safe = Biquad::safeSr(sampleRate);
    // Engine::syncChannelStrips() re-applies the rate every render block.
    // Re-preparing an unchanged rate would reset the NeveStage (ADAA history,
    // DC blocker, gain smoothing) at block rate and invalidate the biquad
    // coefficient cache for nothing.
    if (srInitialized && safe == sr) return;
    sr = safe;
    srInitialized = true;
    coeffKey = 0;
    neve.prepare(sr);
  }
  void updateCoeffs();
  void process(float* interleavedStereo, int frames);
};

} // namespace mpc3000