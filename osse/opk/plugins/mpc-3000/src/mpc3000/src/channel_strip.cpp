#include "mpc3000/channel_strip.h"

#include <bit>
#include <cmath>
#include <cstring>

namespace mpc3000 {
namespace {
inline uint64_t fbits(float f) { uint32_t u; std::memcpy(&u, &f, 4); return u; }
} // namespace

void ChannelStrip::updateCoeffs() {
  const double safeSr = Biquad::safeSr(sr);
  auto safeFinite = [](float v, float fallback) { return std::isfinite(v) ? v : fallback; };
  uint64_t k = fbits(safeFinite(hpfHz, 20.0f)) ^ (fbits(safeFinite(loGainDb, 0.0f)) << 1)
             ^ (fbits(safeFinite(loFreq, 60.0f)) << 2) ^ (fbits(safeFinite(lmGainDb, 0.0f)) << 3)
             ^ (fbits(safeFinite(lmFreq, 360.0f)) << 4) ^ (fbits(safeFinite(hmGainDb, 0.0f)) << 5)
             ^ (fbits(safeFinite(hmFreq, 3600.0f)) << 6) ^ (fbits(safeFinite(hiGainDb, 0.0f)) << 7)
             ^ (fbits(safeFinite(hiFreq, 10000.0f)) << 8) ^ (uint64_t(std::bit_cast<uint32_t>((float)safeSr)) << 9);
  if (k == coeffKey) return;
  coeffKey = k;
  const double q = 0.70710678;
  hpfL.setHighPass(safeSr, safeFinite(std::max(20.0f, hpfHz), 20.0f), q); hpfR = hpfL;
  loL.setLowShelf(safeSr, safeFinite(loFreq, 60.0f), safeFinite(loGainDb, 0.0f), q); loR = loL;
  lmL.setPeaking(safeSr, safeFinite(lmFreq, 360.0f), safeFinite(lmGainDb, 0.0f), q); lmR = lmL;
  hmL.setPeaking(safeSr, safeFinite(hmFreq, 3600.0f), safeFinite(hmGainDb, 0.0f), q); hmR = hmL;
  hiL.setHighShelf(safeSr, safeFinite(hiFreq, 10000.0f), safeFinite(hiGainDb, 0.0f), q); hiR = hiL;
}

void ChannelStrip::process(float* interleavedStereo, int frames) {
  if (!enabled || !interleavedStereo || frames <= 0) return;

  auto resetLinearFilters = [&]() {
    hpfL.reset(); hpfR.reset(); loL.reset(); loR.reset(); lmL.reset(); lmR.reset();
    hmL.reset(); hmR.reset(); hiL.reset(); hiR.reset();
  };
  // One non-finite frame must not permanently poison filters, compressor, DC
  // blockers, or later output. Replace bad input and recover poisoned state.
  for (int i = 0; i < frames * 2; ++i)
    if (!std::isfinite(interleavedStereo[i])) interleavedStereo[i] = 0.0f;

  updateCoeffs();
  const bool doHpf = hpfHz > 25.0f;
  const bool doLo = std::abs(loGainDb) > 0.01f;
  const bool doLm = std::abs(lmGainDb) > 0.01f;
  const bool doHm = std::abs(hmGainDb) > 0.01f;
  const bool doHi = std::abs(hiGainDb) > 0.01f;
  const bool doComp = compRatio > 1.01f;
  const float thr = std::pow(10.0f, compThrDb / 20.0f);
  const float att = std::exp(-1.0f / (float(std::max(1.0, sr)) * 0.010f));
  const float rel = std::exp(-1.0f / (float(std::max(1.0, sr)) * 0.100f));

  // Linear section: HPF then the four EQ bands, in place.
  if (doHpf || doLo || doLm || doHm || doHi) {
    for (int i = 0; i < frames; ++i) {
      float l = interleavedStereo[i * 2];
      float r = interleavedStereo[i * 2 + 1];
      if (doHpf) { l = hpfL.process(l); r = hpfR.process(r); }
      if (doLo)  { l = loL.process(l);  r = loR.process(r); }
      if (doLm)  { l = lmL.process(l);  r = lmR.process(r); }
      if (doHm)  { l = hmL.process(l);  r = hmR.process(r); }
      if (doHi)  { l = hiL.process(l);  r = hiR.process(r); }
      if (!std::isfinite(l) || !std::isfinite(r)) {
        l = 0.0f; r = 0.0f;
        resetLinearFilters();
      }
      interleavedStereo[i * 2] = l;
      interleavedStereo[i * 2 + 1] = r;
    }
  }

  // Console preamp: BA283-style gain stage into iron, in place. Bypassed and
  // bit-exact at Drive 0.
  const double safeDrive = std::isfinite(drivePct) ? double(drivePct) : 0.0;
  neve.setConfig({safeDrive});
  neve.process(interleavedStereo, frames);
  bool recoverNeve = false;
  for (int i = 0; i < frames * 2; ++i) {
    if (!std::isfinite(interleavedStereo[i])) { interleavedStereo[i] = 0.0f; recoverNeve = true; }
  }
  if (recoverNeve) neve.reset();

  // Dynamics, DC policy and output clamp.
  const bool compRatioSafe = std::isfinite(compRatio) && compRatio > 1.0f;
  const float safeCompRatio = compRatioSafe ? compRatio : 1.0f;
  const float safeThr = std::isfinite(thr) ? thr : 1.0f;
  const bool effectiveComp = doComp && compRatioSafe && std::isfinite(compThrDb);
  for (int i = 0; i < frames; ++i) {
    float l = interleavedStereo[i * 2];
    float r = interleavedStereo[i * 2 + 1];
    if (!std::isfinite(l)) l = 0.0f;
    if (!std::isfinite(r)) r = 0.0f;
    if (effectiveComp) {
      const float peak = std::max(std::abs(l), std::abs(r));
      const float coef = peak > compEnv ? att : rel;
      compEnv = coef * compEnv + (1.0f - coef) * peak;
      if (!std::isfinite(compEnv)) compEnv = 0.0f;
      if (compEnv > safeThr && compEnv > 1e-6f) {
        const float gain = std::pow(safeThr / compEnv, 1.0f - 1.0f / safeCompRatio);
        if (std::isfinite(gain)) { l *= gain; r *= gain; }
      }
    }
    if (effectiveComp) {
      // DC blocking policy: nonlinear stages remove DC offset. The preamp stage
      // blocks its own DC, so this covers the compressor.
      constexpr float R = 0.995f;
      const float yl = l - dcXL + R * dcYL;
      const float yr = r - dcXR + R * dcYR;
      dcXL = l; dcYL = yl; dcXR = r; dcYR = yr;
      l = yl; r = yr;
    }
    if (!std::isfinite(l)) l = 0.0f;
    if (!std::isfinite(r)) r = 0.0f;
    if (!std::isfinite(dcXL)) dcXL = 0.0f;
    if (!std::isfinite(dcYL)) dcYL = 0.0f;
    if (!std::isfinite(dcXR)) dcXR = 0.0f;
    if (!std::isfinite(dcYR)) dcYR = 0.0f;
    interleavedStereo[i * 2] = std::clamp(l, -4.0f, 4.0f);
    interleavedStereo[i * 2 + 1] = std::clamp(r, -4.0f, 4.0f);
  }
}

} // namespace mpc3000