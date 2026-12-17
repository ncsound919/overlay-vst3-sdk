#include "drum/voices.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <utility>
#include <vector>

#include "drum/dmath.h"
#include "drum/dsp.h"
#include "drum/samples.h"

namespace drum {
namespace {

double safeVelocity(double v) { return clampd(v, 0.0, 1.0); }

void normalizePeak(std::vector<double>& buffer) {
  double peak = 0.0;
  for (const double x : buffer) peak = std::max(peak, std::fabs(x));
  if (peak > 1e-12) {
    const double g = 1.0 / peak;
    for (double& x : buffer) x *= g;
  }
}

// Linear 0.4 ms attack; drums that start at a hard edge click.
inline double attackGain(std::size_t i, double attackSamples) {
  if (attackSamples <= 0.0) return 1.0;
  return std::min(1.0, static_cast<double>(i) / attackSamples);
}

struct Allpass {
  std::vector<double> buffer;
  std::size_t index = 0;
  double feedback = 0.5;

  void init(std::size_t length, double g) {
    buffer.assign(std::max<std::size_t>(length, 1), 0.0);
    index = 0;
    feedback = g;
  }
  void reset() {
    std::fill(buffer.begin(), buffer.end(), 0.0);
    index = 0;
  }
  double process(double x) {
    const double delayed = buffer[index];
    const double y = -feedback * x + delayed;
    buffer[index] = flush(x + feedback * y);
    if (++index >= buffer.size()) index = 0;
    return y;
  }
};

}  // namespace

std::vector<double> renderKick(const KickParams& params, double sample_rate, double velocity,
                               Rng& rng) {
  const double v = safeVelocity(velocity);
  const double tune = fmax(params.tune, 20.0);
  const double decay = fmax(params.decay, 0.03);
  const std::size_t n = static_cast<std::size_t>((decay * 2.1 + 0.05) * sample_rate);
  std::vector<double> out(n, 0.0);
  if (n == 0) return out;

  const double ampMul = Decay::multiplierFor(decay * (0.7 + 0.3 * v), sample_rate);
  const double pitchMul = dmath::exp(-1.0 / (std::max(params.pitch_time, 0.002) * sample_rate));
  const double knockMul = Decay::multiplierFor(0.07 * (0.7 + 0.3 * v), sample_rate);
  const double subMul = Decay::multiplierFor(decay * 1.25, sample_rate);
  const double clickMul = Decay::multiplierFor(0.0045, sample_rate);
  const double clickAmp = params.click * (0.45 + 0.55 * v);
  const std::size_t clickLen = static_cast<std::size_t>(0.025 * sample_rate);
  const double attackSamples = 0.0004 * sample_rate;

  Biquad clickBp;
  clickBp.setBandpass(params.click_tone, 0.9, sample_rate);
  DCBlocker dc;
  dc.set(sample_rate, 14.0);
  TransientShaper shaper;
  shaper.set(sample_rate, params.punch);

  double phase = 0.0;
  double knockPhase = 0.0;
  double subPhase = 0.0;
  double pitchEnv = 1.0;
  double ampEnv = 1.0;
  double knockEnv = 1.0;
  double subEnv = 1.0;
  double clickEnv = 1.0;

  for (std::size_t i = 0; i < n; ++i) {
    const double freq = tune * (1.0 + params.pitch_amount * pitchEnv);

    phase += freq / sample_rate;
    if (phase >= 1.0) phase -= 1.0;
    double body = dmath::sin_turn(phase);

    if (params.knock > 0.0) {
      knockPhase += (tune * 2.02) / sample_rate;
      if (knockPhase >= 1.0) knockPhase -= 1.0;
      body += params.knock * 0.5 * knockEnv * dmath::sin_turn(knockPhase);
    }

    if (params.sub > 0.0) {
      subPhase += (tune * 0.5) / sample_rate;
      if (subPhase >= 1.0) subPhase -= 1.0;
      body += params.sub * 0.85 * subEnv * dmath::sin_turn(subPhase);
    }

    // Saturate the oscillator before the amplitude envelope so the harmonic
    // profile stays constant through the decay, like a saturated 808.
    double value = saturate(body, params.drive) * ampEnv * attackGain(i, attackSamples);

    if (i < clickLen && clickAmp > 0.0) {
      value += clickBp.process(rng.sym()) * clickEnv * clickAmp * 0.8;
    }

    value = shaper.process(value);
    value = dc.process(value);
    out[i] = flush(value);

    ampEnv *= ampMul;
    knockEnv *= knockMul;
    subEnv *= subMul;
    pitchEnv *= pitchMul;
    clickEnv *= clickMul;
    if (ampEnv < 1e-8) ampEnv = 0.0;
  }

  normalizePeak(out);
  return out;
}

std::vector<double> renderSnare(const SnareParams& params, double sample_rate, double velocity,
                                Rng& rng) {
  const double v = safeVelocity(velocity);
  const double tune = fmax(params.tone, 60.0);
  const double bodyDecay = fmax(params.tone_decay, 0.03);
  const double noiseDecay = fmax(params.noise_decay, 0.03);
  const double tail = std::max(bodyDecay, noiseDecay) * 2.1 + 0.05;
  const std::size_t n = static_cast<std::size_t>(tail * sample_rate);
  std::vector<double> out(n, 0.0);
  if (n == 0) return out;

  const double decayScale = 0.7 + 0.3 * v;
  const double bodyMul = Decay::multiplierFor(bodyDecay * decayScale, sample_rate);
  const double body2Mul = Decay::multiplierFor(bodyDecay * 0.62 * decayScale, sample_rate);
  const double noiseMul = Decay::multiplierFor(noiseDecay * decayScale, sample_rate);
  const double wireMul = Decay::multiplierFor(noiseDecay * 1.1 * decayScale, sample_rate);
  const double snapMul = Decay::multiplierFor(0.008, sample_rate);
  const double pitchMul = dmath::exp(-1.0 / (0.022 * sample_rate));
  const double attackSamples = 0.0004 * sample_rate;

  Biquad noiseBp;
  noiseBp.setBandpass(params.noise_tone, params.noise_q, sample_rate);
  Biquad snapHp;
  snapHp.setHighpass(5500.0, 0.7, sample_rate);
  Biquad wireHp;
  wireHp.setHighpass(7600.0, 0.7, sample_rate);
  DCBlocker dc;
  dc.set(sample_rate, 18.0);

  double bodyPhase = 0.0;
  double body2Phase = 0.0;
  double pitchEnv = 1.0;
  double bodyEnv = 1.0;
  double body2Env = 1.0;
  double noiseEnv = 1.0;
  double wireEnv = 1.0;
  double snapEnv = 1.0;

  for (std::size_t i = 0; i < n; ++i) {
    const double freq = tune * (1.0 + 0.12 * pitchEnv);

    bodyPhase += freq / sample_rate;
    if (bodyPhase >= 1.0) bodyPhase -= 1.0;
    body2Phase += (freq * 1.63) / sample_rate;
    if (body2Phase >= 1.0) body2Phase -= 1.0;

    double value =
        (dmath::sin_turn(bodyPhase) * bodyEnv * 0.62 +
         dmath::sin_turn(body2Phase) * body2Env * 0.3);

    const double noise = rng.sym();
    value += noiseBp.process(noise) * noiseEnv * params.noise * 1.6;
    value += wireHp.process(noise) * wireEnv * params.noise * 0.22;
    value += snapHp.process(rng.sym()) * snapEnv * params.snap * 0.6;

    value = saturate(value, params.drive) * attackGain(i, attackSamples);
    out[i] = flush(dc.process(value));

    bodyEnv *= bodyMul;
    body2Env *= body2Mul;
    noiseEnv *= noiseMul;
    wireEnv *= wireMul;
    snapEnv *= snapMul;
    pitchEnv *= pitchMul;
  }

  normalizePeak(out);
  return out;
}

std::vector<double> renderClap(const ClapParams& params, double sample_rate, double velocity,
                               Rng& rng) {
  const double v = safeVelocity(velocity);
  const int bursts = std::clamp(params.bursts, 1, 6);
  const double spread = std::max(params.spread_ms, 2.0) / 1000.0;
  const double decay = fmax(params.decay, 0.03);
  const double total = spread * static_cast<double>(bursts) + decay * 2.1 + 0.05;
  const std::size_t n = static_cast<std::size_t>(total * sample_rate);
  std::vector<double> out(n, 0.0);
  if (n == 0) return out;

  const double burstMul = Decay::multiplierFor(0.011, sample_rate);
  const double tailDecay = decay * (0.75 + 0.25 * v);
  const double tailMul = Decay::multiplierFor(tailDecay, sample_rate);
  const double attackSamples = 0.0012 * sample_rate;
  DCBlocker dc;
  dc.set(sample_rate, 22.0);

  // Hand claps: several short noise bursts, then a longer diffused tail. The
  // bursts are jittered a little so the flam never sounds like a machine.
  const double lastBurstStart = spread * static_cast<double>(bursts - 1);
  for (int b = 0; b < bursts; ++b) {
    const double jitter = rng.range(-0.0007, 0.0007);
    const double start = std::max(0.0, spread * static_cast<double>(b) + jitter);
    const std::size_t startSample = static_cast<std::size_t>(start * sample_rate);
    const double amp = (0.55 + 0.45 * static_cast<double>(b) /
                                   static_cast<double>(std::max(bursts - 1, 1))) *
                       (0.7 + 0.3 * v);
    Biquad band;
    band.setBandpass(params.tone * (0.92 + 0.04 * static_cast<double>(b)), params.q, sample_rate);

    double env = 1.0;
    const std::size_t length = static_cast<std::size_t>(0.045 * sample_rate);
    for (std::size_t i = 0; i < length && startSample + i < n; ++i) {
      const double burstAttack = std::min(1.0, static_cast<double>(i) / attackSamples);
      out[startSample + i] += band.process(rng.sym()) * env * amp * burstAttack;
      env *= burstMul;
    }
  }

  // Diffused tail, starting at the last burst.
  {
    const std::size_t startSample = static_cast<std::size_t>(lastBurstStart * sample_rate);
    Biquad band;
    band.setBandpass(params.tone * 0.97, params.q * 0.85, sample_rate);
    const double amp = 0.4 * (0.7 + 0.3 * v);
    double env = 1.0;
    const std::size_t length = static_cast<std::size_t>(decay * 2.1 * sample_rate);
    for (std::size_t i = 0; i < length && startSample + i < n; ++i) {
      const double tailAttack = std::min(1.0, static_cast<double>(i) / (0.004 * sample_rate));
      out[startSample + i] += band.process(rng.sym()) * env * amp * tailAttack;
      env *= tailMul;
    }
  }

  Allpass ap1, ap2, ap3;
  ap1.init(static_cast<std::size_t>(0.0017 * sample_rate), 0.62);
  ap2.init(static_cast<std::size_t>(0.0029 * sample_rate), 0.58);
  ap3.init(static_cast<std::size_t>(0.0037 * sample_rate), 0.54);

  for (std::size_t i = 0; i < n; ++i) {
    double value = out[i];
    value = ap1.process(value);
    value = ap2.process(value);
    value = ap3.process(value);
    out[i] = flush(dc.process(saturate(value, params.drive)));
  }

  normalizePeak(out);
  return out;
}

std::vector<double> renderHat(const HatParams& params, double sample_rate, double velocity,
                              Rng& rng) {
  const double v = safeVelocity(velocity);
  const double decay = fmax(params.decay, 0.008);
  const std::size_t n = static_cast<std::size_t>((decay * 2.1 + 0.02) * sample_rate);
  std::vector<double> out(n, 0.0);
  if (n == 0) return out;

  const double ampMul = Decay::multiplierFor(decay * (0.6 + 0.4 * v), sample_rate);
  const double attackSamples = 0.00025 * sample_rate;

  Biquad hp1;
  hp1.setHighpass(params.hpf, 0.7, sample_rate);
  Biquad hp2;
  hp2.setHighpass(params.hpf * 1.15, 0.6, sample_rate);
  DCBlocker dc;
  dc.set(sample_rate, 20.0);

  double env = 1.0;
  double clickEnv = 1.0;
  const double clickMul = Decay::multiplierFor(0.0015, sample_rate);
  const std::size_t clickLen = static_cast<std::size_t>(0.004 * sample_rate);

  // Metallic bank: six square waves at the inharmonic ratios used by classic
  // analog hats, then a steep high-pass. polyBLEP keeps the edges clean.
  static const double kMetalFreqs[6] = {205.3, 304.4, 369.6, 522.7, 540.0, 800.0};
  static const double kMetalGains[6] = {1.0, 0.9, 0.85, 0.8, 0.75, 0.7};
  double metalPhase[6] = {0.0, 0.13, 0.37, 0.51, 0.68, 0.82};

  // FM pair for the alternate variant.
  double carrierPhase = 0.0;
  double modPhase = 0.0;
  double modEnv = 1.0;
  const double modMul = dmath::exp(-1.0 / (0.018 * sample_rate));

  for (std::size_t i = 0; i < n; ++i) {
    double value = 0.0;
    if (!params.fm) {
      for (int k = 0; k < 6; ++k) {
        const double dt = kMetalFreqs[k] / sample_rate;
        const double t = metalPhase[k];
        double square = t < 0.5 ? 1.0 : -1.0;
        square += polyBlep(t, dt) - polyBlep(t + 0.5 >= 1.0 ? t - 0.5 : t + 0.5, dt);
        value += square * kMetalGains[k];
        metalPhase[k] += dt;
        if (metalPhase[k] >= 1.0) metalPhase[k] -= 1.0;
      }
      value *= 0.17;
    } else {
      const double carrier = 317.0 / sample_rate;
      const double modulator = 317.0 * 3.51 / sample_rate;
      carrierPhase += carrier;
      if (carrierPhase >= 1.0) carrierPhase -= 1.0;
      modPhase += modulator;
      if (modPhase >= 1.0) modPhase -= 1.0;
      const double index = 8.0 * modEnv;
      value = dmath::sin_turn(carrierPhase + dmath::sin_turn(modPhase) * index * 0.159154943);
      modEnv *= modMul;
    }

    value = hp1.process(value);
    value = hp2.process(value);

    if (i < clickLen) {
      value += hp2.process(rng.sym()) * clickEnv * 0.12 * v;
    }

    value = saturate(value, params.drive) * env * attackGain(i, attackSamples);
    out[i] = flush(dc.process(value));

    env *= ampMul;
    clickEnv *= clickMul;
  }

  normalizePeak(out);
  return out;
}

std::vector<double> renderTom(const TomParams& params, double sample_rate, double velocity,
                              Rng& rng) {
  const double v = safeVelocity(velocity);
  const double decay = fmax(params.decay, 0.03);
  const std::size_t n = static_cast<std::size_t>((decay * 2.1 + 0.05) * sample_rate);
  std::vector<double> out(n, 0.0);
  if (n == 0) return out;

  const double pitchMul = dmath::exp(-1.0 / (std::max(params.pitch_time, 0.004) * sample_rate));
  const double attackSamples = 0.0005 * sample_rate;

  static const double kRatios[3] = {1.0, 1.63, 2.41};
  static const double kAmps[3] = {1.0, 0.42, 0.2};
  static const double kDecayScale[3] = {1.0, 0.6, 0.38};

  double phase[3] = {0.0, 0.0, 0.0};
  double env[3] = {1.0, 1.0, 1.0};
  double mul[3];
  for (int k = 0; k < 3; ++k) {
    mul[k] = Decay::multiplierFor(decay * kDecayScale[k] * (0.7 + 0.3 * v), sample_rate);
  }

  double pitchEnv = 1.0;
  DCBlocker dc;
  dc.set(sample_rate, 20.0);
  Biquad noiseHp;
  noiseHp.setHighpass(1800.0, 0.7, sample_rate);
  double noiseEnv = 1.0;
  const double noiseMul = Decay::multiplierFor(0.012, sample_rate);

  for (std::size_t i = 0; i < n; ++i) {
    const double freq = params.tune * (1.0 + params.pitch_amount * pitchEnv);
    double value = 0.0;
    for (int k = 0; k < 3; ++k) {
      phase[k] += (freq * kRatios[k]) / sample_rate;
      if (phase[k] >= 1.0) phase[k] -= 1.0;
      value += dmath::sin_turn(phase[k]) * env[k] * kAmps[k];
      env[k] *= mul[k];
    }
    value += noiseHp.process(rng.sym()) * noiseEnv * params.noise * 0.6;
    value = saturate(value, params.drive) * attackGain(i, attackSamples);
    out[i] = flush(dc.process(value));
    pitchEnv *= pitchMul;
    noiseEnv *= noiseMul;
  }

  normalizePeak(out);
  return out;
}

std::vector<double> renderVoice(VoiceId voice, const Patch& patch, double sample_rate,
                                double velocity, uint64_t salt, const SampleCache* samples) {
  const int voiceIndex = static_cast<int>(voice);
  if (voiceIndex < 0 || voiceIndex >= kNumVoices) throw std::invalid_argument("invalid voice");
  if (!std::isfinite(sample_rate) || sample_rate <= 0.0)
    throw std::invalid_argument("invalid sample rate");

  Patch safePatch = patch;
  safePatch.sanitize();

  Rng rng = Rng(safePatch.seed, 0x9e3779b97f4a7c15ULL)
                .derive(static_cast<uint64_t>(voice) * 131ULL + salt * 7919ULL);
  std::vector<double> synth;
  switch (voice) {
    case VoiceId::Kick: synth = renderKick(safePatch.kick, sample_rate, velocity, rng); break;
    case VoiceId::Snare: synth = renderSnare(safePatch.snare, sample_rate, velocity, rng); break;
    case VoiceId::Clap: synth = renderClap(safePatch.clap, sample_rate, velocity, rng); break;
    case VoiceId::Hat: synth = renderHat(safePatch.hat, sample_rate, velocity, rng); break;
    case VoiceId::HatOpen:
      synth = renderHat(safePatch.hat_open, sample_rate, velocity, rng);
      break;
    case VoiceId::Tom: synth = renderTom(safePatch.tom, sample_rate, velocity, rng); break;
  }

  const VoiceMix& mix = safePatch.layers[static_cast<std::size_t>(voice)];
  bool has_samples = false;
  for (const SampleLayer& layer : mix.samples) {
    if (layer.enabled && !layer.path.empty()) has_samples = true;
  }
  // Important for compatibility: a patch without sample layers returns the
  // synth render exactly as before, so its hash does not change.
  if (!has_samples) return synth;
  if (samples == nullptr) {
    throw std::runtime_error("voice has sample layers but no SampleCache was supplied");
  }

  const double synth_gain = gain_db(mix.synth_db);
  for (double& x : synth) x *= synth_gain;

  std::vector<double> out = std::move(synth);
  for (const SampleLayer& layer : mix.samples) {
    if (!layer.enabled || layer.path.empty()) continue;
    const SampleCache::Asset& asset = samples->load(layer.path);
    const std::vector<double> part = renderSampleLayer(asset, layer, sample_rate);

    const std::size_t delay =
        static_cast<std::size_t>(clampd(layer.delay_ms, 0.0, 500.0) * 0.001 * sample_rate);
    const std::size_t needed = delay + part.size();
    if (out.size() < needed) out.resize(needed, 0.0);

    const double layer_gain = gain_db(layer.gain_db);
    for (std::size_t i = 0; i < part.size(); ++i) {
      out[delay + i] += part[i] * layer_gain;
    }
  }

  // A blend of two normalized sources can peak well above 1.0; normalize the
  // mix, not the individual layers, so the balance survives.
  normalizePeak(out);
  return out;
}

double voiceGainDb(const Patch& patch, VoiceId voice) {
  switch (voice) {
    case VoiceId::Kick: return patch.kick.gain_db;
    case VoiceId::Snare: return patch.snare.gain_db;
    case VoiceId::Clap: return patch.clap.gain_db;
    case VoiceId::Hat: return patch.hat.gain_db;
    case VoiceId::HatOpen: return patch.hat_open.gain_db;
    case VoiceId::Tom: return patch.tom.gain_db;
  }
  return 0.0;
}

double voicePan(const Patch& patch, VoiceId voice) {
  switch (voice) {
    case VoiceId::Kick: return patch.kick.pan;
    case VoiceId::Snare: return patch.snare.pan;
    case VoiceId::Clap: return patch.clap.pan;
    case VoiceId::Hat: return patch.hat.pan;
    case VoiceId::HatOpen: return patch.hat_open.pan;
    case VoiceId::Tom: return patch.tom.pan;
  }
  return 0.0;
}

}  // namespace drum
