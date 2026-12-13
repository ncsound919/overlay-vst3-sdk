#include "mpc3000/neve_stage.h"

namespace mpc3000 {
namespace {
constexpr double kPi = 3.14159265358979323846;

// FITTED (IER-derived): the iron is modeled by driving a saturator with a
// low-frequency emphasis instead of solving hysteresis in real time. The core
// saturates hardest at LF, which is the audible "iron" trait; the emphasis
// weight and corner are the fitted part, not measured from a Marinair unit.
constexpr double kLfEmphasisHz = 120.0;
constexpr double kLfWeight = 0.6;
constexpr double kOutputIronDrive = 1.15;

// DERIVED: a single-ended Class-A stage has asymmetric headroom, which is where
// the even-order content comes from. Bias grows with drive; the DC it leaves is
// removed by the blocker below.
constexpr double kAsymBias = 0.12;
constexpr double kMaxDriveDb = 18.0;

// MEASURED (published LO1166 data): 1.9 H and 14.2 ohm DC resistance put the
// primary high-pass corner at ~1.2 Hz, i.e. below the audio band. Model it as a
// DC blocker just above zero rather than as an audible high-pass.
constexpr double kDcBlockHz = 2.0;

// Level the stage is calibrated around: a nominal 0.25 FS signal keeps roughly
// unity gain as Drive rises, so the knob adds harmonics instead of dropping the
// channel.
constexpr double kNominal = 0.25;
constexpr double kSmoothMs = 20.0;
} // namespace

void NeveStage::prepare(double sampleRate) {
  m_sampleRate = (std::isfinite(sampleRate) && sampleRate > 0.0) ? sampleRate : 44100.0;
  m_lfCoeff = std::exp(-2.0 * kPi * kLfEmphasisHz / m_sampleRate);
  m_dcCoeff = std::exp(-2.0 * kPi * kDcBlockHz / m_sampleRate);
  m_smoothCoeff = std::exp(-1.0 / (kSmoothMs * 0.001 * m_sampleRate));
  reset();
}

void NeveStage::reset() {
  for (auto& c : m_ch) c = Channel{};
  m_gain = 1.0;
  m_makeup = 1.0;
  m_bias = 0.0;
}

// First-order ADAA for tanh: y = (F(x) - F(x-1)) / (x - x-1) with
// F(x) = log(cosh x). This is the antiderivative antialiasing option, and it
// costs one log per sample at the audio rate instead of an oversampled cascade.
double NeveStage::adaaTanh(double x, double& xPrev, double& fPrev) {
  if (!std::isfinite(x)) x = 0.0;
  const double xc = std::clamp(x, -30.0, 30.0);
  const double f = std::log(std::cosh(xc));
  const double d = xc - xPrev;
  const double y = std::abs(d) > 1e-4 ? (f - fPrev) / d : std::tanh(0.5 * (xc + xPrev));
  xPrev = xc;
  fPrev = f;
  return y;
}

double NeveStage::shape(double x, Channel& c) const {
  // 1) Input iron: LF-weighted drive.
  c.lf += (1.0 - m_lfCoeff) * (x - c.lf);
  const double pre = (x + kLfWeight * c.lf) * m_gain;

  // 2) BA283/AV Class-A stage: asymmetric soft compression, made up to the
  //    nominal level so Drive changes timbre more than loudness.
  double y = adaaTanh(pre + m_bias, c.adaaIn, c.adaaInF) * m_makeup;

  // 3) Output iron: symmetric saturation at a fixed mild drive.
  // Output iron keeps its antiderivative memory too: measured on the alias gate
  // (engine/tests/suite_console.cpp), a plain tanh here doubled the folded-back
  // energy at hard drive (4.5% -> 9.8% of the fundamental), for 3.5% of one core
  // across eight strips. The ADAA is worth the log.
  y = adaaTanh(y * kOutputIronDrive, c.adaaOut, c.adaaOutF) / kOutputIronDrive;

  // 4) DC blocker: the asymmetric stage leaves an offset; the real path blocks
  //    it before the fader.
  const double dc = y - c.dcX + m_dcCoeff * c.dcY;
  c.dcX = y;
  c.dcY = dc;
  return dc;
}

void NeveStage::process(float* interleavedStereo, int frames) {
  if (interleavedStereo == nullptr || frames <= 0) return;
  if (bypassed()) {
    // Keep the fitted stage idle so re-enabling it does not replay a stale state.
    reset();
    return;
  }

  // Config normally arrives already clamped by the parameter store, but the class
  // is public: a non-finite Drive must not reach pow()/tanh() and poison state.
  const double drive = std::isfinite(m_cfg.drivePct) ? std::clamp(m_cfg.drivePct, 0.0, 100.0) / 100.0 : 0.0;
  const double targetGain = std::pow(10.0, drive * kMaxDriveDb / 20.0);
  const double targetMakeup = kNominal / std::tanh(kNominal * targetGain);
  const double targetBias = kAsymBias * drive * targetGain;

  for (int i = 0; i < frames; ++i) {
    m_gain = m_smoothCoeff * m_gain + (1.0 - m_smoothCoeff) * targetGain;
    m_makeup = m_smoothCoeff * m_makeup + (1.0 - m_smoothCoeff) * targetMakeup;
    m_bias = m_smoothCoeff * m_bias + (1.0 - m_smoothCoeff) * targetBias;

    const double l = double(interleavedStereo[i * 2]);
    const double r = double(interleavedStereo[i * 2 + 1]);
    const double ol = shape(l, m_ch[0]);
    const double orv = shape(r, m_ch[1]);
    interleavedStereo[i * 2] = std::isfinite(ol) ? float(ol) : 0.0f;
    interleavedStereo[i * 2 + 1] = std::isfinite(orv) ? float(orv) : 0.0f;
  }
}

} // namespace mpc3000
