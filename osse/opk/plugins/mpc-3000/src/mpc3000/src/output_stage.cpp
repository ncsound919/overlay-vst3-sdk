#include "mpc3000/output_stage.h"

#include <algorithm>
#include <cmath>

namespace mpc3000 {
namespace {

constexpr double kPi = 3.14159265358979323846;

inline double finiteOr(double value, double fallback) { return std::isfinite(value) ? value : fallback; }
inline double finiteClamped(double value, double lo, double hi, double fallback) {
  return std::isfinite(value) ? std::clamp(value, lo, hi) : fallback;
}

// Inspired 3-stage halfband FIR scaffold (Parks-McClellan / remez), DC-normalized to 1.
// Stage 1: 69 taps, stage 2: 13 taps, stage 3: 9 taps. 8x total.
// Design targets: passband 0-0.4535 fs with low ripple, stopband >= 53 dB
// (0.5465-3.4535 fs). Digital scaffold, not a hardware-validated chip model.
// See golden_outputstage_fir_stopband_spec.
static const float kS1[] = {
    9.83144986e-09f, 1.12774456e-03f, 2.00828388e-08f, -1.18633449e-03f, -1.30021942e-07f, 1.78789881e-03f,
    1.59934866e-07f, -2.57239094e-03f, -1.71284359e-07f, 3.57539080e-03f, 3.17862897e-07f, -4.84003183e-03f,
    -3.95757381e-07f, 6.42056214e-03f, 4.87739219e-07f, -8.38906675e-03f, -5.34489232e-07f, 1.08455730e-02f,
    6.55092676e-07f, -1.39401038e-02f, -6.21198101e-07f, 1.79094231e-02f, 7.51273148e-07f, -2.31677737e-02f,
    -7.67103052e-07f, 3.04937399e-02f, 6.61231834e-07f, -4.15703494e-02f, -8.16139170e-07f, 6.07853982e-02f,
    8.26928699e-07f, -1.04266993e-01f, -8.58817027e-07f, 3.17318925e-01f, 4.99337587e-01f, 3.17318925e-01f,
    -8.58817027e-07f, -1.04266993e-01f, 8.26928699e-07f, 6.07853982e-02f, -8.16139170e-07f, -4.15703494e-02f,
    6.61231834e-07f, 3.04937399e-02f, -7.67103052e-07f, -2.31677737e-02f, 7.51273148e-07f, 1.79094231e-02f,
    -6.21198101e-07f, -1.39401038e-02f, 6.55092676e-07f, 1.08455730e-02f, -5.34489232e-07f, -8.38906675e-03f,
    4.87739219e-07f, 6.42056214e-03f, -3.95757381e-07f, -4.84003183e-03f, 3.17862897e-07f, 3.57539080e-03f,
    -1.71284359e-07f, -2.57239094e-03f, 1.59934866e-07f, 1.78789881e-03f, -1.30021942e-07f, -1.18633449e-03f,
    2.00828388e-08f, 1.12774456e-03f, 9.83144986e-09f};
static const float kS2[] = {
    3.03357079e-06f, 1.12592374e-02f, -1.23570896e-05f, -6.09406438e-02f, 2.32546858e-05f, 2.99888954e-01f,
    4.99557042e-01f, 2.99888954e-01f, 2.32546858e-05f, -6.09406438e-02f, -1.23570896e-05f, 1.12592374e-02f,
    3.03357079e-06f};
static const float kS3hb[] = {
    -2.87632492e-05f, -3.44095544e-02f, 1.01063931e-04f, 2.84312155e-01f, 5.00050198e-01f, 2.84312155e-01f,
    1.01063931e-04f, -3.44095544e-02f, -2.87632492e-05f};

} // namespace

void OutputStage::Fir2x::configure(const float* coeffs, size_t count) {
  n = std::min(count, kMaxTaps);
  taps.fill(0.0f);
  for (size_t i = 0; i < n; ++i) taps[i] = coeffs[i];
  reset();
}

void OutputStage::Fir2x::reset() {
  hL.fill(0.0f);
  hR.fill(0.0f);
  pos = 0;
}

void OutputStage::Fir2x::up2(float inL, float inR, float& o0L, float& o0R, float& o1L, float& o1R) {
  // Push input sample x[n] into history.
  hL[pos] = inL;
  hR[pos] = inR;
  // Produce y[2n] (phase 0) and y[2n+1] (phase 1).
  // y[2n+p] = 2 * sum_j h[2j+p] * x[n-j]  (gain 2 compensates zero-stuffing)
  double s0L = 0, s0R = 0, s1L = 0, s1R = 0;
  for (size_t k = 0; k < n; ++k) {
    const size_t j = (k / 2);
    const size_t idx = (pos + kMaxTaps - j) % kMaxTaps;
    const float xl = hL[idx];
    const float xr = hR[idx];
    const float c = taps[k];
    if ((k & 1u) == 0u) { s0L += c * xl; s0R += c * xr; }
    else                 { s1L += c * xl; s1R += c * xr; }
  }
  pos = (pos + 1) % kMaxTaps;
  o0L = float(s0L * 2.0);
  o0R = float(s0R * 2.0);
  o1L = float(s1L * 2.0);
  o1R = float(s1R * 2.0);
}

void OutputStage::Fir2x::down2(float in0L, float in0R, float in1L, float in1R, float& outL, float& outR) {
  // Push two high-rate samples: in0 = y[2n], in1 = y[2n+1]
  // Store them in history as most recent two entries.
  hL[pos] = in1L; hR[pos] = in1R;
  const size_t pos0 = (pos + kMaxTaps - 1) % kMaxTaps;
  hL[pos0] = in0L; hR[pos0] = in0R;
  // Decimation: out = sum_k h[k] * y[2n - k'] - easier: convolve over last n samples with newest at pos.
  // Our history holds y[2n+1] at pos, y[2n] at pos-1, y[2n-1] at pos-2 etc.
  double sL = 0, sR = 0;
  for (size_t k = 0; k < n; ++k) {
    const size_t idx = (pos + kMaxTaps - k) % kMaxTaps;
    sL += taps[k] * hL[idx];
    sR += taps[k] * hR[idx];
  }
  pos = (pos + 2) % kMaxTaps;
  outL = float(sL);
  outR = float(sR);
}

OutputStage::Biquad OutputStage::makeLowpass(double fs, double fc, double q) {
  Biquad b{};
  if (!std::isfinite(fs) || fs <= 0.0) fs = 44100.0;
  if (!std::isfinite(fc)) fc = 1000.0;
  if (!std::isfinite(q)) q = 0.7071;
  fc = std::clamp(fc, 20.0, std::max(20.0, fs * 0.49));
  const double w0 = 2.0 * kPi * fc / fs;
  const double cw = std::cos(w0);
  const double sw = std::sin(w0);
  const double alpha = sw / (2.0 * std::max(0.1, q));
  const double b1n = 1.0 - cw;
  const double b0n = b1n * 0.5;
  const double b2n = b0n;
  const double a0 = 1.0 + alpha;
  const double a1c = -2.0 * cw;
  const double a2c = 1.0 - alpha;
  b.b0 = b0n / a0; b.b1 = b1n / a0; b.b2 = b2n / a0;
  b.a1 = a1c / a0; b.a2 = a2c / a0;
  return b;
}

OutputStage::Biquad OutputStage::makeDeemphasis(double fs) {
  // CD de-emphasis: H(s)=(1+s*t2)/(1+s*t1), t1=50us, t2=15us.
  // Bilinear transform: s = 2*fs*(1-z^-1)/(1+z^-1)
  if (!std::isfinite(fs) || fs <= 0.0) fs = 44100.0;
  const double t1 = 50e-6;
  const double t2 = 15e-6;
  const double K = 2.0 * fs;
  const double a0a = K * t1 + 1.0;
  const double a1a = 1.0 - K * t1;
  const double b0a = K * t2 + 1.0;
  const double b1a = 1.0 - K * t2;
  OutputStage::Biquad b{};
  b.b0 = b0a / a0a;
  b.b1 = b1a / a0a;
  b.b2 = 0.0;
  b.a1 = a1a / a0a;
  b.a2 = 0.0;
  return b;
}

double OutputStage::applyDacCharacter(double x, double& nsErr) {
  // Digital DAC/transfer character scaffold (inspired, not hardware-validated):
  // - quantize to a finite ladder for vintage-style stepped transfer
  // - 1st-order shaped residual to keep low-level behavior musical
  // - small deterministic carry/nonlinearity bump for character at low levels
  // - tiny shaped noise floor
  // Constants are intentionally tunable character parameters, not measured chip data.
  // SECURITY/RT: NaN/Inf inputs or calibration must never reach a float->int
  // conversion (UB) or poison output; sanitize everything to finite values.
  if (!std::isfinite(x)) x = 0.0;
  if (!std::isfinite(nsErr)) nsErr = 0.0;
  const double noiseShape = std::isfinite(m_cal.noiseShape) ? std::clamp(m_cal.noiseShape, 0.0, 0.999) : 0.0;
  double levels = std::isfinite(m_cal.dacLevels) ? std::max(1024.0, m_cal.dacLevels) : 1024.0;
  levels = std::min(levels, 16777216.0);  // avoid int overflow + absurd quantization
  const double shapedRaw = x + nsErr * noiseShape;
  const double shaped = std::isfinite(shapedRaw) ? shapedRaw : 0.0;
  const double clamped = std::clamp(shaped, -1.0, 1.0);
  double q = std::round(clamped * levels) / levels;
  if (!std::isfinite(q)) q = 0.0;
  double err = shaped - q;
  if (!std::isfinite(err)) err = 0.0;
  nsErr = err;

  // Character bump near periodic carry boundaries (digital scaffold, not measured INL).
  const double code = q * levels;
  const int icode = (std::isfinite(code) && std::fabs(code) < 2.0e9) ? int(std::floor(code + 0.5)) : 0;
  const int low5 = icode & 0x1F;
  const double dist = double(low5 - 16);
  const double carryScale = std::isfinite(m_cal.carryBump) ? std::max(0.0, m_cal.carryBump) : 0.0;
  const double carryBump = std::exp(-(dist * dist) / 18.0) * carryScale;
  q += (icode >= 0 ? carryBump : -carryBump);

  // Tiny shaped noise floor for analog-like texture at very low levels.
  const double noiseScale = std::isfinite(m_cal.dacNoiseScale) ? std::max(0.0, m_cal.dacNoiseScale) : 0.0;
  q += dacNoise() * (1.0 / levels) * noiseScale;
  if (!std::isfinite(q)) q = 0.0;
  return std::clamp(q, -1.2, 1.2);
}

void OutputStage::prepare(double sampleRate, int maxBlockFrames) {
  m_sampleRate = (std::isfinite(sampleRate) && sampleRate > 0.0) ? sampleRate : 44100.0;
  m_maxBlock = std::max(1, maxBlockFrames);
  const int autoOs = (m_sampleRate <= 48000.0) ? 8 : 4;
  m_os = (m_cfg.osFactor == 4 || m_cfg.osFactor == 8) ? m_cfg.osFactor : autoOs;
  // Reserve for the highest oversampling factor: osFactor is automatable and
  // setConfig() re-prepares on change, which must not allocate on the audio
  // thread. process() only writes frames * m_os * 2 samples, so extra
  // capacity is harmless.
  const size_t osCapacity = size_t(m_maxBlock) * 8u * 2u;
  if (m_osBuf.size() < osCapacity) m_osBuf.resize(osCapacity, 0.0f);

  m_up1.configure(kS1, sizeof(kS1) / sizeof(kS1[0]));
  m_up2.configure(kS2, sizeof(kS2) / sizeof(kS2[0]));
  m_up3.configure(kS3hb, sizeof(kS3hb) / sizeof(kS3hb[0]));
  m_dn1.configure(kS1, sizeof(kS1) / sizeof(kS1[0]));
  m_dn2.configure(kS2, sizeof(kS2) / sizeof(kS2[0]));
  m_dn3.configure(kS3hb, sizeof(kS3hb) / sizeof(kS3hb[0]));

  m_filtersDirty = true;
  updateFilters();
  reset();
}

void OutputStage::reset() {
  m_up1.reset(); m_up2.reset(); m_up3.reset();
  m_dn1.reset(); m_dn2.reset(); m_dn3.reset();
  m_reconLpf.reset();
  m_reconLpf2.reset();
  m_ivLpf.reset();
  m_deemph.reset();
  m_dcXL = m_dcYL = m_dcXR = m_dcYR = 0.0;
  m_noise = 0x12345678u;
  m_dacNsErrL = 0.0;
  m_dacNsErrR = 0.0;
  m_dacRng = 0x9e3779b9u;
}

void OutputStage::setConfig(const OutputStageConfig& cIn) {
  OutputStageConfig c = cIn;
  c.mode = std::clamp(c.mode, 0, 2);
  c.drivePct = finiteClamped(c.drivePct, 0.0, 100.0, 20.0);
  c.reconFcHz = finiteClamped(c.reconFcHz, 1000.0, 40000.0, 26000.0);
  c.noisePct = finiteClamped(c.noisePct, 0.0, 100.0, 0.0);
  c.crosstalkPct = finiteClamped(c.crosstalkPct, 0.0, 100.0, 0.0);

  const bool same =
      m_cfg.mode == c.mode &&
      m_cfg.drivePct == c.drivePct &&
      m_cfg.reconFcHz == c.reconFcHz &&
      m_cfg.deemphasis == c.deemphasis &&
      m_cfg.noisePct == c.noisePct &&
      m_cfg.crosstalkPct == c.crosstalkPct &&
      m_cfg.osFactor == c.osFactor;
  if (same) return;

  const bool osChanged = (m_cfg.osFactor != c.osFactor);
  const bool filtersChanged =
      (m_cfg.reconFcHz != c.reconFcHz) || (m_cfg.deemphasis != c.deemphasis);
  m_cfg = c;

  if (osChanged) {
    // Structural change: oversampling factor affects buffer size, FIR stages, and filter rates.
    // Re-prepare (resets DSP state) - acceptable because OS factor is not a per-block automation target.
    prepare(m_sampleRate, m_maxBlock);
    return;
  }
  if (filtersChanged) {
    // Coefficient-only change: update the filters in place so filter state, the
    // DC blockers and the dither RNG keep running. Flagging the stage dirty
    // here made process() re-prepare, which resets all of that mid-audio and
    // leaves a discontinuity the length of the signal.
    updateFilters();
  }
}

void OutputStage::setCalibration(const OutputStageCalibration& cIn) {
  OutputStageCalibration c = cIn;
  c.dacLevels = finiteClamped(c.dacLevels, 1024.0, 16777216.0, 131072.0);
  c.carryBump = finiteClamped(c.carryBump, 0.0, 1.0, 3.5e-5);
  c.noiseShape = finiteClamped(c.noiseShape, 0.0, 0.999, 0.95);
  c.dacNoiseScale = finiteClamped(c.dacNoiseScale, 0.0, 10.0, 0.35);
  c.reconQ1 = finiteClamped(c.reconQ1, 0.1, 4.0, 0.5412);
  c.reconQ2 = finiteClamped(c.reconQ2, 0.1, 4.0, 1.3066);
  c.reconFcScale = finiteClamped(c.reconFcScale, 0.05, 8.0, 1.0);
  c.ivPoleHz = std::isfinite(c.ivPoleHz) ? std::max(0.0, c.ivPoleHz) : 0.0;
  c.outputGain = std::isfinite(c.outputGain) ? c.outputGain : 1.0;
  c.noiseScale = std::isfinite(c.noiseScale) ? std::max(0.0, c.noiseScale) : 1.0;
  c.crosstalkScale = std::isfinite(c.crosstalkScale) ? std::max(0.0, c.crosstalkScale) : 1.0;
  c.dcBlockR = finiteClamped(c.dcBlockR, 0.0, 0.9999, 0.995);

  const bool filterChanged =
      (m_cal.reconQ1 != c.reconQ1) ||
      (m_cal.reconQ2 != c.reconQ2) ||
      (m_cal.reconFcScale != c.reconFcScale) ||
      (m_cal.ivPoleHz != c.ivPoleHz);
  m_cal = c;
  if (filterChanged) m_filtersDirty = true;
}

void OutputStage::updateFilters() {
  const double osFs = m_sampleRate * double(std::max(1, m_os));
  const double fc = finiteClamped(m_cfg.reconFcHz, 1000.0, 40000.0, 26000.0);
  const double reconFcScale = finiteClamped(m_cal.reconFcScale, 0.05, 8.0, 1.0);
  double fcClamped = fc * reconFcScale;
  if (!std::isfinite(fcClamped)) fcClamped = fc;
  fcClamped = std::clamp(fcClamped, 20.0, std::max(20.0, osFs * 0.45));
  // 4th-order Butterworth as two cascaded biquads (service-manual topology:
  // two active low-pass stages per channel). Q values are the standard
  // 4th-order Butterworth pole Qs; no resonant peak, matching the documented
  // "no resonance" reconstruction filter character. Calibration can adjust Q
  // and cutoff once measured hardware captures are available.
  m_reconLpf = makeLowpass(osFs, fcClamped, finiteClamped(m_cal.reconQ1, 0.1, 4.0, 0.5412));
  m_reconLpf2 = makeLowpass(osFs, fcClamped, finiteClamped(m_cal.reconQ2, 0.1, 4.0, 1.3066));
  if (std::isfinite(m_cal.ivPoleHz) && m_cal.ivPoleHz > 0.0) m_ivLpf.setCutoff(osFs, m_cal.ivPoleHz);
  else m_ivLpf.a = 0.0; // exact bypass
  m_deemph = makeDeemphasis(osFs);
  m_filtersDirty = false;
}

void OutputStage::process(float* interleavedStereo, int frames) {
  if (!interleavedStereo || frames <= 0) return;
  if (m_cfg.mode <= 0) {
    // Clean: passthrough, but enforce final safety bound for host/plugin contract.
    for (int i = 0; i < frames * 2; ++i) {
      float v = interleavedStereo[i];
      if (!std::isfinite(v)) v = 0.0f;  // NaN passes through std::clamp; scrub it
      interleavedStereo[i] = std::clamp(v, -1.0f, 1.0f);
    }
    return;
  }

  if (m_filtersDirty || int(m_osBuf.size()) < frames * std::max(1, m_os) * 2) {
    prepare(m_sampleRate, std::max(m_maxBlock, frames));
  }

  const int os = std::max(1, m_os);
  const double drive = 1.0 + (finiteClamped(m_cfg.drivePct, 0.0, 100.0, 0.0) / 100.0) * 3.0;
  const float noiseAmp = float(finiteClamped(m_cfg.noisePct, 0.0, 100.0, 0.0) / 100.0) * 1e-5f *
                         float(std::max(0.0, finiteOr(m_cal.noiseScale, 1.0)));
  const float xtalk = float(finiteClamped(m_cfg.crosstalkPct, 0.0, 100.0, 0.0) / 100.0) * 0.003f *
                      float(std::max(0.0, finiteOr(m_cal.crosstalkScale, 1.0)));
  const bool driven = (m_cfg.mode >= 2);
  const double dcR = std::isfinite(m_cal.dcBlockR) ? std::clamp(m_cal.dcBlockR, 0.0, 0.9999) : 0.0;
  const double outTrim = std::isfinite(m_cal.outputGain) ? m_cal.outputGain : 1.0;

  // Per-frame: upsample -> process at OS rate -> downsample.
  for (int i = 0; i < frames; ++i) {
    float inL = interleavedStereo[i * 2];
    float inR = interleavedStereo[i * 2 + 1];
    if (!std::isfinite(inL)) inL = 0.0f;  // never poison filter state with NaN/Inf
    if (!std::isfinite(inR)) inR = 0.0f;

    // Upsample chain into m_osBuf (size os*2)
    // Stage 1: 1->2
    float a0L, a0R, a1L, a1R;
    m_up1.up2(inL, inR, a0L, a0R, a1L, a1R);
    float bL[4], bR[4];
    if (os >= 4) {
      float t0L, t0R, t1L, t1R;
      m_up2.up2(a0L, a0R, t0L, t0R, t1L, t1R); bL[0]=t0L; bR[0]=t0R; bL[1]=t1L; bR[1]=t1R;
      m_up2.up2(a1L, a1R, t0L, t0R, t1L, t1R); bL[2]=t0L; bR[2]=t0R; bL[3]=t1L; bR[3]=t1R;
    } else {
      bL[0]=a0L; bR[0]=a0R; bL[1]=a1L; bR[1]=a1R;
    }
    if (os >= 8) {
      for (int k = 0; k < 4; ++k) {
        float t0L, t0R, t1L, t1R;
        m_up3.up2(bL[k], bR[k], t0L, t0R, t1L, t1R);
        m_osBuf[size_t(k * 2) * 2] = t0L;     m_osBuf[size_t(k * 2) * 2 + 1] = t0R;
        m_osBuf[size_t(k * 2 + 1) * 2] = t1L; m_osBuf[size_t(k * 2 + 1) * 2 + 1] = t1R;
      }
    } else {
      for (int k = 0; k < os; ++k) { m_osBuf[size_t(k) * 2] = bL[k]; m_osBuf[size_t(k) * 2 + 1] = bR[k]; }
    }

    // Process at OS rate
    for (int k = 0; k < os; ++k) {
      double l = m_osBuf[size_t(k) * 2];
      double r = m_osBuf[size_t(k) * 2 + 1];

      // DAC/transfer character scaffold followed by soft overload drive stage.
      // Inspired by vintage sampler output chains; not hardware-validated.
      l = applyDacCharacter(l, m_dacNsErrL);
      r = applyDacCharacter(r, m_dacNsErrR);
      if (drive > 1.0001) {
        const double inv = 1.0 / std::tanh(drive);
        l = std::tanh(l * drive) * inv;
        r = std::tanh(r * drive) * inv;
      }

      if (std::isfinite(m_cal.ivPoleHz) && m_cal.ivPoleHz > 0.0) m_ivLpf.process(l, r);
      m_reconLpf.process(l, r);
      m_reconLpf2.process(l, r);
      if (m_cfg.deemphasis) m_deemph.process(l, r);

      if (driven && xtalk > 0.0f) {
        const double nl = l + double(xtalk) * r;
        const double nr = r + double(xtalk) * l;
        l = nl; r = nr;
      }
      if (noiseAmp > 0.0f) { l += noiseSample() * noiseAmp; r += noiseSample() * noiseAmp; }
      if (m_cfg.mode >= 1) {
        // DC blocking policy: any nonlinear/color mode removes DC offset.
        const double yl = l - m_dcXL + dcR * m_dcYL;
        const double yr = r - m_dcXR + dcR * m_dcYR;
        m_dcXL = l; m_dcYL = yl; m_dcXR = r; m_dcYR = yr;
        l = yl; r = yr;
      }
      if (!std::isfinite(l)) l = 0.0;  // scrub before clamp: NaN passes through std::clamp
      if (!std::isfinite(r)) r = 0.0;
      m_osBuf[size_t(k) * 2] = float(std::clamp(l, -4.0, 4.0));
      m_osBuf[size_t(k) * 2 + 1] = float(std::clamp(r, -4.0, 4.0));
    }

    // Downsample chain
    float dL[4], dR[4];
    if (os >= 8) {
      for (int k = 0; k < 4; ++k) {
        m_dn3.down2(m_osBuf[size_t(k*2)*2], m_osBuf[size_t(k*2)*2+1],
                    m_osBuf[size_t(k*2+1)*2], m_osBuf[size_t(k*2+1)*2+1], dL[k], dR[k]);
      }
    } else {
      for (int k = 0; k < os; ++k) { dL[k]=m_osBuf[size_t(k)*2]; dR[k]=m_osBuf[size_t(k)*2+1]; }
    }
    float o0L, o0R, o1L, o1R, outL, outR;
    if (os >= 4) {
      m_dn2.down2(dL[0], dR[0], dL[1], dR[1], o0L, o0R);
      m_dn2.down2(dL[2], dR[2], dL[3], dR[3], o1L, o1R);
    } else {
      o0L=dL[0]; o0R=dR[0]; o1L=dL[1]; o1R=dR[1];
    }
    m_dn1.down2(o0L, o0R, o1L, o1R, outL, outR);

    double outLd = double(outL) * outTrim;
    double outRd = double(outR) * outTrim;
    const bool poisoned = !std::isfinite(outL) || !std::isfinite(outR) ||
                           !std::isfinite(outLd) || !std::isfinite(outRd);
    if (poisoned) { reset(); outLd = 0.0; outRd = 0.0; }
    interleavedStereo[i * 2] = float(std::clamp(outLd, -1.0, 1.0));
    interleavedStereo[i * 2 + 1] = float(std::clamp(outRd, -1.0, 1.0));
  }
}

const float* OutputStage::stageCoeffs(int stage, size_t& n) {
  switch (stage) {
    case 1: n = sizeof(kS1) / sizeof(kS1[0]); return kS1;
    case 2: n = sizeof(kS2) / sizeof(kS2[0]); return kS2;
    case 3: n = sizeof(kS3hb) / sizeof(kS3hb[0]); return kS3hb;
    default: n = 0; return nullptr;
  }
}

int OutputStage::latencySamples() const {
  if (m_cfg.mode <= 0) return 0;
  const int os = std::max(1, m_os > 0 ? m_os : (m_cfg.osFactor == 0 ? 8 : m_cfg.osFactor));
  // Impulse-peak latency of the halfband cascade + reconstruction biquad at the
  // base rate (44.1 kHz measurements: 8x = 38, 4x = 37). Keep this in sync with
  // golden_outputstage_latency_matches_accounting.
  return os >= 8 ? 38 : 37;
}

} // namespace mpc3000
