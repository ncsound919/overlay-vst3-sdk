// ChipString.hpp - header-only engine: chiptune oscillators + noise feeding a
// digital-waveguide string, with automation slots, randomizer, presets, 4 FX.
// C++17, no dependencies. Not thread-safe: call every method from the audio
// thread (or serialize externally); a plugin wrapper should queue UI edits.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace cs {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 6.28318530717958647692f;
constexpr int kMaxVoices = 8;
constexpr int kCtrlBlock = 16;  // control-rate tick, in samples

enum Group : int { G_NONE = 0, G_OSC = 1, G_NOISE = 2, G_CHIP = 4, G_PITCH = 8,
                   G_STRING = 16, G_ENV = 32, G_FX = 64, G_ALL = 127 };
enum Kind : int { K_CONT = 0, K_STEP = 1, K_INTERVAL = 2 };

// X(id, key, label, group, lo, hi, default, kind, randomLo, randomHi)
// randomLo/Hi are normalized (0..1) bounds the randomizer draws from.
#define CS_PARAMS(X) \
X(O1_WAVE,"o1_wave","Osc1 Wave",G_OSC,0,4,0,K_STEP,0,1) \
X(O1_DUTY,"o1_duty","Osc1 Duty",G_OSC,0.05f,0.95f,0.5f,K_CONT,0,1) \
X(O1_OCT,"o1_oct","Osc1 Octave",G_OSC,-2,2,0,K_STEP,0.25f,0.75f) \
X(O1_SEMI,"o1_semi","Osc1 Semi",G_OSC,-12,12,0,K_STEP,0.5f,0.5f) \
X(O1_FINE,"o1_fine","Osc1 Fine",G_OSC,-100,100,0,K_CONT,0.45f,0.55f) \
X(O1_LVL,"o1_lvl","Osc1 Level",G_OSC,0,1,0.8f,K_CONT,0.5f,1) \
X(O2_WAVE,"o2_wave","Osc2 Wave",G_OSC,0,4,0,K_STEP,0,1) \
X(O2_DUTY,"o2_duty","Osc2 Duty",G_OSC,0.05f,0.95f,0.5f,K_CONT,0,1) \
X(O2_OCT,"o2_oct","Osc2 Octave",G_OSC,-2,2,0,K_STEP,0.25f,0.75f) \
X(O2_SEMI,"o2_semi","Osc2 Semi",G_OSC,-12,12,0,K_INTERVAL,0,1) \
X(O2_FINE,"o2_fine","Osc2 Fine",G_OSC,-100,100,0,K_CONT,0.4f,0.6f) \
X(O2_LVL,"o2_lvl","Osc2 Level",G_OSC,0,1,0,K_CONT,0.2f,0.9f) \
X(N_MODE,"n_mode","Noise Mode",G_NOISE,0,1,0,K_STEP,0,1) \
X(N_RATE,"n_rate","Noise Rate",G_NOISE,0,1,0.5f,K_CONT,0,1) \
X(N_TRACK,"n_track","Noise Key Track",G_NOISE,0,1,0,K_CONT,0,1) \
X(N_LVL,"n_lvl","Noise Level",G_NOISE,0,1,0,K_CONT,0,0.6f) \
X(C_BITS,"c_bits","Bit Depth",G_CHIP,2,16,16,K_STEP,0.4f,1) \
X(C_DOWN,"c_down","Rate Reduce",G_CHIP,1,32,1,K_STEP,0,0.12f) \
X(C_CLEAN,"c_clean","Band-limited",G_CHIP,0,1,0,K_STEP,0,1) \
X(GLIDE,"glide","Glide",G_PITCH,0,0.5f,0,K_CONT,0,0.3f) \
X(VIB_RATE,"vib_rate","Vibrato Rate",G_PITCH,0.5f,14,6,K_CONT,0.25f,0.6f) \
X(VIB_DEPTH,"vib_depth","Vibrato Depth",G_PITCH,0,100,0,K_CONT,0,0.3f) \
X(VIB_DELAY,"vib_delay","Vibrato Delay",G_PITCH,0,1,0,K_CONT,0,0.5f) \
X(VOICES,"voices","Voices",G_NONE,1,8,8,K_STEP,0,1) \
X(S_MIX,"s_mix","String Mix",G_STRING,0,1,0,K_CONT,0.4f,1) \
X(S_MODE,"s_mode","String Mode",G_STRING,0,1,0,K_STEP,0,1) \
X(S_DECAY,"s_decay","String Decay",G_STRING,0,1,0.5f,K_CONT,0,1) \
X(S_BRIGHT,"s_bright","String Bright",G_STRING,0,1,0.6f,K_CONT,0,1) \
X(S_POS,"s_pos","Pick Position",G_STRING,0,1,0.3f,K_CONT,0,1) \
X(S_STIFF,"s_stiff","String Stiffness",G_STRING,0,1,0,K_CONT,0,0.6f) \
X(S_EXC,"s_exc","Excitation",G_STRING,0,1,0.5f,K_CONT,0.05f,0.8f) \
X(S_OCT,"s_oct","String Octave",G_STRING,-2,1,0,K_STEP,0.33f,0.67f) \
X(S_DRIVE,"s_drive","String Drive",G_STRING,0,1,0,K_CONT,0,0.6f) \
X(A_ATT,"a_att","Attack",G_ENV,0.001f,2,0.002f,K_CONT,0,0.05f) \
X(A_DEC,"a_dec","Decay",G_ENV,0.005f,3,0.2f,K_CONT,0.03f,0.5f) \
X(A_SUS,"a_sus","Sustain",G_ENV,0,1,0.7f,K_CONT,0,1) \
X(A_REL,"a_rel","Release",G_ENV,0.005f,4,0.15f,K_CONT,0.01f,0.2f) \
X(M_MODE,"m_mode","Mod FX Mode",G_FX,0,1,0,K_STEP,0,1) \
X(M_RATE,"m_rate","Mod FX Rate",G_FX,0.05f,10,0.5f,K_CONT,0.02f,0.5f) \
X(M_DEPTH,"m_depth","Mod FX Depth",G_FX,0,1,0.5f,K_CONT,0,1) \
X(M_FB,"m_fb","Mod FX Feedback",G_FX,-0.9f,0.9f,0.3f,K_CONT,0.5f,0.9f) \
X(M_MIX,"m_mix","Mod FX Mix",G_FX,0,1,0,K_CONT,0,0.7f) \
X(D_TIME,"d_time","Delay Time",G_FX,0.02f,1,0.3f,K_CONT,0.1f,0.6f) \
X(D_FB,"d_fb","Delay Feedback",G_FX,0,0.9f,0.35f,K_CONT,0.1f,0.7f) \
X(D_TONE,"d_tone","Delay Tone",G_FX,0,1,0.6f,K_CONT,0,1) \
X(D_MIX,"d_mix","Delay Mix",G_FX,0,1,0,K_CONT,0,0.6f) \
X(R_SIZE,"r_size","Reverb Size",G_FX,0,1,0.5f,K_CONT,0,1) \
X(R_DAMP,"r_damp","Reverb Damp",G_FX,0,1,0.5f,K_CONT,0,1) \
X(R_MIX,"r_mix","Reverb Mix",G_FX,0,1,0,K_CONT,0,0.5f) \
X(V_LEN,"v_len","Reverse Length",G_FX,0.05f,1,0.35f,K_CONT,0.1f,0.8f) \
X(V_MIX,"v_mix","Reverse Mix",G_FX,0,1,0,K_CONT,0,0.6f) \
X(VOL,"vol","Master",G_NONE,0,1,0.7f,K_CONT,0,1)

#define CS_ENUM(id, ...) id,
enum Param : int { CS_PARAMS(CS_ENUM) P_COUNT };
#undef CS_ENUM

struct ParamInfo {
  const char* key; const char* label; int group;
  float lo, hi, def; int kind; float rlo, rhi;
};

inline const ParamInfo* paramTable() {
  static const ParamInfo t[] = {
#define CS_ROW(id, key, label, grp, lo, hi, def, kind, rlo, rhi) {key, label, grp, lo, hi, def, kind, rlo, rhi},
      CS_PARAMS(CS_ROW)
#undef CS_ROW
  };
  return t;
}
inline const ParamInfo& paramInfo(int i) { return paramTable()[i]; }
inline int findParam(const std::string& key) {
  for (int i = 0; i < P_COUNT; i++) if (key == paramTable()[i].key) return i;
  return -1;
}

// ---------------------------------------------------------------- utilities
inline float clampf(float x, float lo, float hi) {
  // NaN compares false against every bound and would pass straight through the
  // old ternary. Map non-finite input to 0 when it is in range, else to the
  // nearest bound, so no NaN can reach the DSP from an unguarded call site.
  if (!std::isfinite(x)) return (lo <= 0.f && hi >= 0.f) ? 0.f : lo;
  return x < lo ? lo : (x > hi ? hi : x);
}
inline float fastTanh(float x) {
  if (x > 3.f) return 1.f;
  if (x < -3.f) return -1.f;
  float x2 = x * x;
  return x * (27.f + x2) / (27.f + 9.f * x2);
}
inline float flush(float x) { return std::fabs(x) < 1e-20f ? 0.f : x; }

struct Rng {
  uint64_t s = 0x9E3779B97F4A7C15ull;
  void seed(uint64_t v) { s = v * 0x9E3779B97F4A7C15ull + 0x1234567ull; if (!s) s = 1; next(); next(); }
  uint32_t next() {
    s ^= s >> 12; s ^= s << 25; s ^= s >> 27;
    return (uint32_t)((s * 0x2545F4914F6CDD1Dull) >> 32);
  }
  float uni() { return (next() >> 8) * (1.0f / 16777216.0f); }  // [0,1)
};

// NES-style 15-bit LFSR. Long mode taps bits 0,1 (period 32767); short taps 0,6.
struct Lfsr {
  uint16_t r = 1; bool shortMode = false;
  int step() {
    int fb = (r & 1) ^ ((r >> (shortMode ? 6 : 1)) & 1);
    r = (uint16_t)((r >> 1) | (fb << 14));
    return r & 1;
  }
};

inline float readLin(const float* b, int mask, int w, float d) {
  int i = (int)d; float u = d - (float)i;
  return b[(w - i) & mask] * (1.f - u) + b[(w - i - 1) & mask] * u;
}
// 4-point Lagrange; needs d >= 2 (reads delays i-1 .. i+2, all >= 1)
inline float readCubic(const float* b, int mask, int w, float d) {
  int i = (int)d; float u = d - (float)i;
  float y0 = b[(w - (i - 1)) & mask], y1 = b[(w - i) & mask];
  float y2 = b[(w - (i + 1)) & mask], y3 = b[(w - (i + 2)) & mask];
  float c0 = -u * (u - 1.f) * (u - 2.f) * (1.f / 6.f);
  float c1 = (u + 1.f) * (u - 1.f) * (u - 2.f) * 0.5f;
  float c2 = -(u + 1.f) * u * (u - 2.f) * 0.5f;
  float c3 = (u + 1.f) * u * (u - 1.f) * (1.f / 6.f);
  return c0 * y0 + c1 * y1 + c2 * y2 + c3 * y3;
}
inline int pow2AtLeast(int n) { int p = 1; while (p < n) p <<= 1; return p; }

inline float polyBlep(float t, float dt) {
  if (t < dt) { t /= dt; return t + t - t * t - 1.f; }
  if (t > 1.f - dt) { t = (t - 1.f) / dt; return t * t + t + t + 1.f; }
  return 0.f;
}
inline const float* waveTable32() {  // 4-bit-style 32-step wave (Namco-ish)
  static float tbl[32];
  static bool init = false;
  if (!init) {
    float mx = 0;
    for (int i = 0; i < 32; i++) {
      float x = kTwoPi * i / 32.f;
      tbl[i] = std::sin(x) + 0.5f * std::sin(2 * x + 1.f) + 0.25f * std::sin(3 * x + 2.f);
      mx = std::max(mx, std::fabs(tbl[i]));
    }
    for (int i = 0; i < 32; i++) tbl[i] = std::round(tbl[i] / mx * 7.5f) / 7.5f;
    init = true;
  }
  return tbl;
}
// waves: 0 pulse, 1 triangle, 2 saw, 3 sine, 4 32-step wavetable
inline float oscWave(int wave, float ph, float inc, float duty, bool clean) {
  switch (wave) {
    case 0: {
      float v = ph < duty ? 1.f : -1.f;
      if (clean) {
        v += polyBlep(ph, inc);
        float p2 = ph - duty; if (p2 < 0.f) p2 += 1.f;
        v -= polyBlep(p2, inc);
      }
      return v;
    }
    case 1: return 1.f - 4.f * std::fabs(ph - 0.5f);
    case 2: { float v = 2.f * ph - 1.f; if (clean) v -= polyBlep(ph, inc); return v; }
    case 3: return std::sin(kTwoPi * ph);
    default: return waveTable32()[(int)(ph * 32.f) & 31];
  }
}

// ---------------------------------------------------------------- effects
struct StereoDelay {
  std::vector<float> bl, br; int mask = 0, w = 0; float sr = 48000, lpL = 0, lpR = 0;
  void prepare(float s) {
    sr = s; int n = pow2AtLeast((int)(1.6f * s) + 8);
    bl.assign(n, 0.f); br.assign(n, 0.f); mask = n - 1; w = 0; lpL = lpR = 0;
  }
  void process(float inL, float inR, float time, float fb, float tone, float& wl, float& wr) {
    float tL = std::max(1.f, time * sr), tR = std::max(1.f, std::min(time * 1.5f, 1.5f) * sr);
    float yl = readLin(bl.data(), mask, w, tL), yr = readLin(br.data(), mask, w, tR);
    float fc = 500.f * std::pow(24.f, tone);
    float a = std::exp(-kTwoPi * fc / sr);
    lpL = flush((1.f - a) * yl + a * lpL); lpR = flush((1.f - a) * yr + a * lpR);
    bl[w] = inL + fb * lpL; br[w] = inR + fb * lpR;
    w = (w + 1) & mask; wl = yl; wr = yr;
  }
};

struct Reverb {  // Freeverb topology
  struct Comb { std::vector<float> b; int i = 0; float store = 0; };
  struct AP { std::vector<float> b; int i = 0; };
  Comb cl[8], cr[8]; AP al[4], ar[4];
  void prepare(float sr) {
    static const int ct[8] = {1116, 1188, 1277, 1356, 1422, 1491, 1557, 1617};
    static const int at[4] = {556, 441, 341, 225};
    float s = sr / 44100.f;
    for (int i = 0; i < 8; i++) {
      cl[i].b.assign(std::max(1, (int)(ct[i] * s)), 0.f); cl[i].i = 0; cl[i].store = 0;
      cr[i].b.assign(std::max(1, (int)((ct[i] + 23) * s)), 0.f); cr[i].i = 0; cr[i].store = 0;
    }
    for (int i = 0; i < 4; i++) {
      al[i].b.assign(std::max(1, (int)(at[i] * s)), 0.f); al[i].i = 0;
      ar[i].b.assign(std::max(1, (int)((at[i] + 23) * s)), 0.f); ar[i].i = 0;
    }
  }
  void process(float inL, float inR, float size, float damp, float& wl, float& wr) {
    float in = (inL + inR) * 0.015f, fb = 0.7f + 0.28f * size, d1 = 0.4f * damp, d2 = 1.f - d1;
    float oL = 0, oR = 0;
    for (int i = 0; i < 8; i++) {
      Comb& a = cl[i]; float o = a.b[a.i];
      a.store = flush(o * d2 + a.store * d1); a.b[a.i] = in + a.store * fb;
      if (++a.i >= (int)a.b.size()) a.i = 0;
      oL += o;
      Comb& c = cr[i]; o = c.b[c.i];
      c.store = flush(o * d2 + c.store * d1); c.b[c.i] = in + c.store * fb;
      if (++c.i >= (int)c.b.size()) c.i = 0;
      oR += o;
    }
    for (int i = 0; i < 4; i++) {
      AP& a = al[i]; float bo = a.b[a.i]; float x = oL; oL = -x + bo; a.b[a.i] = flush(x + bo * 0.5f);
      if (++a.i >= (int)a.b.size()) a.i = 0;
      AP& c = ar[i]; bo = c.b[c.i]; x = oR; oR = -x + bo; c.b[c.i] = flush(x + bo * 0.5f);
      if (++c.i >= (int)c.b.size()) c.i = 0;
    }
    wl = oL * 1.5f; wr = oR * 1.5f;
  }
};

struct ModFx {  // mode 0 flanger, 1 four-stage phaser
  std::vector<float> bl, br; int mask = 0, w = 0; float sr = 48000, ph = 0;
  float zl[4] = {0, 0, 0, 0}, zr[4] = {0, 0, 0, 0}, lastL = 0, lastR = 0;
  void prepare(float s) {
    sr = s; int n = pow2AtLeast((int)(s * 0.02f) + 8);
    bl.assign(n, 0.f); br.assign(n, 0.f); mask = n - 1; w = 0; ph = 0; lastL = lastR = 0;
    for (int i = 0; i < 4; i++) zl[i] = zr[i] = 0;
  }
  void process(float inL, float inR, int mode, float rate, float depth, float fb, float& wl, float& wr) {
    ph += rate / sr; if (ph >= 1.f) ph -= 1.f;
    float lL = 0.5f + 0.5f * std::sin(kTwoPi * ph), lR = 0.5f + 0.5f * std::sin(kTwoPi * (ph + 0.25f));
    if (mode == 0) {
      float dl = (0.0004f + 0.006f * depth * lL) * sr, dr = (0.0004f + 0.006f * depth * lR) * sr;
      float yl = readLin(bl.data(), mask, w, dl), yr = readLin(br.data(), mask, w, dr);
      bl[w] = flush(inL + fb * yl); br[w] = flush(inR + fb * yr);
      w = (w + 1) & mask; wl = yl; wr = yr;
    } else {
      auto coef = [&](float l) {
        float f = std::min(250.f * std::pow(16.f, depth * l), 0.45f * sr);
        float t = std::tan(kPi * f / sr); return (t - 1.f) / (t + 1.f);
      };
      float aL = coef(lL), aR = coef(lR);
      float x = inL + fb * lastL, y;
      for (int s = 0; s < 4; s++) { y = aL * x + zl[s]; zl[s] = flush(x - aL * y); x = y; }
      lastL = x; wl = x;
      x = inR + fb * lastR;
      for (int s = 0; s < 4; s++) { y = aR * x + zr[s]; zr[s] = flush(x - aR * y); x = y; }
      lastR = x; wr = x;
    }
  }
};

// Two read heads sweep backwards through the last chunk (read delay grows by 2
// samples per sample => playback at 1x speed, reversed), crossfaded with sin^2.
struct ReverseFx {
  std::vector<float> bl, br; int mask = 0, w = 0; float sr = 48000; double ph = 0;
  float lastRead[2] = {0, 0}, lastWin[2] = {0, 0};  // exposed for tests
  void prepare(float s) {
    sr = s; int n = pow2AtLeast((int)(2.2f * s) + 8);
    bl.assign(n, 0.f); br.assign(n, 0.f); mask = n - 1; w = 0; ph = 0;
  }
  void process(float inL, float inR, float lenSec, float& wl, float& wr) {
    float N = std::max(64.f, lenSec * sr);
    bl[w] = inL; br[w] = inR;
    ph += 1.0 / N; if (ph >= 1.0) ph -= 1.0;
    wl = wr = 0.f;
    for (int h = 0; h < 2; h++) {
      double p = ph + 0.5 * h; if (p >= 1.0) p -= 1.0;
      float d = 1.f + 2.f * N * (float)p;
      float s = std::sin(kPi * (float)p), win = s * s;
      float a = readLin(bl.data(), mask, w, d), b = readLin(br.data(), mask, w, d);
      wl += a * win; wr += b * win; lastRead[h] = a; lastWin[h] = win;
    }
    w = (w + 1) & mask;
  }
};

// ---------------------------------------------------------------- automation
// Modulation = base + m * depth * (hi - lo), clamped. m is bipolar (-1..1) for
// LFO/Random and unipolar (0..1) for Steps/Env. Depth may be negative.
struct AutoSlot {
  enum Mode { Off = 0, LFO, Steps, Env, Random };
  int mode = Off; float depth = 0.25f;
  int shape = 0;            // LFO: 0 sine 1 tri 2 saw up 3 saw down 4 square
  float rate = 1.f;         // LFO/Random Hz (when not synced)
  bool sync = false; int div = 2;  // beats per cycle = {.25,.5,1,2,4,8,16}[div]
  bool retrig = false;      // restart on note-on (LFO phase / step origin)
  int nSteps = 8; float stepBeats = 0.25f; float steps[16] = {0}; float glide = 0.f;
  float attack = 0.01f, decay = 0.4f;   // Env, seconds (decay = time to -40 dB)
  float smooth = 0.5f;                  // Random: 0 = sample&hold, 1 = glide a full cycle
  double phase = 0, origin = 0; float cur = 0, tgt = 0, envT = 1e9f;  // runtime
};
inline float beatsPerCycle(int div) {
  static const float t[7] = {0.25f, 0.5f, 1.f, 2.f, 4.f, 8.f, 16.f};
  return t[div < 0 ? 0 : (div > 6 ? 6 : div)];
}
enum AutoMenu { AM_CLEAR, AM_LFO, AM_STEPS, AM_ENV, AM_RANDOM_WALK, AM_RANDOMIZE_VALUE, AM_RANDOMIZE_AUTOMATION };

// ---------------------------------------------------------------- presets
struct Preset { const char* name; const char* category; const char* patch; };
inline const Preset* presetTable(int* count);  // defined below

// ---------------------------------------------------------------- synth
class Synth {
 public:
  struct Event { int offset; int type; int note; float vel; };  // type: 0 on, 1 off, 2 all-off
  struct RandomizeOptions { float amount = 1.f; unsigned groups = G_ALL; bool automation = false; uint64_t seed = 0; };

  Synth() { resetPatch(); rng_.seed(1); prepare(48000.0); }

  void prepare(double sampleRate) {
    sr_ = (float)sampleRate;
    int n = pow2AtLeast((int)(sr_ / 20.f) + 16);
    for (auto& v : voices_) { v.buf.assign(n, 0.f); v.cbuf.assign(n, 0.f); v.mask = n - 1; v.active = false; }
    smoothC_ = 1.f - std::exp(-(float)kCtrlBlock / (sr_ * 0.008f));
    reset();
  }
  void reset() {
    for (auto& v : voices_) v.active = false;
    mod_.prepare(sr_); dly_.prepare(sr_); rev_.prepare(sr_); room_.prepare(sr_);
    beat_ = 0; ctrlLeft_ = 0; updateParams(true);
  }
  float sampleRate() const { return sr_; }
  void setTempo(double bpm) { bpm_ = std::max(20.0, std::min(400.0, bpm)); }
  void reseed(uint64_t s) { rng_.seed(s); }

  // --- parameters
  float getParam(int i) const { return base_[i]; }
  void setParam(int i, float v) { base_[i] = quantize(i, v); }
  float effective(int i) const { return eff_[i]; }  // after automation + smoothing
  void setLocked(int i, bool l) { locked_[i] = l; }
  bool isLocked(int i) const { return locked_[i]; }
  AutoSlot& automation(int i) { return auto_[i]; }
  const AutoSlot& automation(int i) const { return auto_[i]; }
  const std::string& patchName() const { return name_; }

  // --- the "click a knob" menu
  void applyAutoMenu(int p, AutoMenu act) {
    AutoSlot& a = auto_[p];
    auto fresh = [&](int mode) { a.mode = mode; a.phase = 0; a.cur = 0; a.tgt = 0; a.envT = 1e9f; a.origin = beat_; };
    switch (act) {
      case AM_CLEAR: a.mode = AutoSlot::Off; break;
      case AM_LFO: fresh(AutoSlot::LFO); a.shape = 0; a.rate = 0.5f; a.sync = false; a.depth = 0.25f; break;
      case AM_STEPS:
        fresh(AutoSlot::Steps); a.nSteps = 8; a.stepBeats = 0.25f; a.depth = 0.25f; a.glide = 0.f;
        for (int i = 0; i < 16; i++) a.steps[i] = rng_.uni();
        break;
      case AM_ENV: fresh(AutoSlot::Env); a.attack = 0.01f; a.decay = 0.4f; a.depth = 0.3f; break;
      case AM_RANDOM_WALK: fresh(AutoSlot::Random); a.rate = 2.f; a.sync = false; a.depth = 0.25f; a.smooth = 0.6f; break;
      case AM_RANDOMIZE_VALUE: randomizeParam(p, 1.f); break;
      case AM_RANDOMIZE_AUTOMATION: randomizeAutomation(p); break;
    }
  }
  void randomizeAutomation(int p) {
    static const int modes[4] = {AutoSlot::LFO, AutoSlot::Steps, AutoSlot::Env, AutoSlot::Random};
    applyAutoMenu(p, AM_CLEAR);
    int m = modes[rng_.next() & 3];
    AutoMenu act = m == AutoSlot::LFO ? AM_LFO : m == AutoSlot::Steps ? AM_STEPS : m == AutoSlot::Env ? AM_ENV : AM_RANDOM_WALK;
    applyAutoMenu(p, act);
    AutoSlot& a = auto_[p];
    a.depth = (0.1f + 0.4f * rng_.uni()) * ((rng_.next() & 1) ? 1.f : -1.f);
    if (m == AutoSlot::LFO) { a.shape = (int)(rng_.next() % 5); a.rate = 0.2f + 6.f * rng_.uni(); a.sync = rng_.next() & 1; a.div = (int)(rng_.next() % 5) + 1; }
    if (m == AutoSlot::Steps) { a.nSteps = 4 + (int)(rng_.next() % 13); a.stepBeats = (rng_.next() & 1) ? 0.25f : 0.125f; }
    if (m == AutoSlot::Env) { a.attack = 0.001f + 0.3f * rng_.uni() * rng_.uni(); a.decay = 0.05f + 1.5f * rng_.uni(); }
    if (m == AutoSlot::Random) { a.rate = 0.5f + 8.f * rng_.uni(); a.smooth = rng_.uni(); }
  }

  // --- randomizer
  void randomizeParam(int i, float amount = 1.f) {
    float cand = randomValue(i);
    base_[i] = quantize(i, base_[i] + (cand - base_[i]) * clampf(amount, 0.f, 1.f));
  }
  void randomize(const RandomizeOptions& o) {
    if (o.seed) rng_.seed(o.seed);
    for (int i = 0; i < P_COUNT; i++) {
      const ParamInfo& p = paramInfo(i);
      if (!(p.group & (int)o.groups) || locked_[i]) continue;
      randomizeParam(i, o.amount);
    }
    if ((o.groups & G_OSC) || (o.groups & G_NOISE)) {  // never produce a silent patch
      if (!locked_[O1_LVL] && base_[O1_LVL] + base_[O2_LVL] + base_[N_LVL] < 0.2f) base_[O1_LVL] = 0.8f;
    }
    if (o.automation)
      for (int i = 0; i < P_COUNT; i++) {
        const ParamInfo& p = paramInfo(i);
        if (!(p.group & (int)o.groups) || locked_[i]) continue;
        if (rng_.uni() < 0.2f) randomizeAutomation(i);
      }
  }

  // --- patch text (also the preset format)
  std::string toText() const {
    std::string s; char b[256];
    for (int i = 0; i < P_COUNT; i++) { std::snprintf(b, sizeof b, "%s=%.6g;", paramInfo(i).key, base_[i]); s += b; }
    static const char* names[5] = {"", "lfo", "steps", "env", "rand"};
    for (int i = 0; i < P_COUNT; i++) {
      const AutoSlot& a = auto_[i]; if (a.mode == AutoSlot::Off) continue;
      std::string t = std::string("@") + paramInfo(i).key + "=" + names[a.mode];
      if (a.mode == AutoSlot::LFO) {
        std::snprintf(b, sizeof b, ":%.6g:%.6g:%d", a.rate, a.depth, a.shape); t += b;
        if (a.sync) { std::snprintf(b, sizeof b, ":%d", a.div); t += b; }
        if (a.retrig) t += ":r";
      } else if (a.mode == AutoSlot::Steps) {
        std::snprintf(b, sizeof b, ":%.6g:%.6g:", a.stepBeats, a.depth); t += b;
        for (int k = 0; k < a.nSteps; k++) { std::snprintf(b, sizeof b, k ? "/%.6g" : "%.6g", a.steps[k]); t += b; }
        if (a.glide > 0.f) { std::snprintf(b, sizeof b, ":%.6g", a.glide); t += b; }
        if (a.retrig) t += ":r";
      } else if (a.mode == AutoSlot::Env) {
        std::snprintf(b, sizeof b, ":%.6g:%.6g:%.6g", a.attack, a.decay, a.depth); t += b;
      } else {
        std::snprintf(b, sizeof b, ":%.6g:%.6g:%.6g", a.rate, a.depth, a.smooth); t += b;
        if (a.sync) { std::snprintf(b, sizeof b, ":%d", a.div); t += b; }
      }
      s += t + ";";
    }
    return s;
  }
  // Resets to defaults, then applies. Returns false (and fills err) on any bad token.
  bool fromText(const std::string& text, std::string* err = nullptr) {
    resetPatch();
    int bad = 0; std::string e; size_t pos = 0;
    while (pos <= text.size()) {
      size_t end = text.find_first_of(";\n", pos); if (end == std::string::npos) end = text.size();
      std::string tok = trim(text.substr(pos, end - pos)); pos = end + 1;
      if (tok.empty()) continue;
      size_t eq = tok.find('=');
      if (eq == std::string::npos) { bad++; e += "missing '=' in '" + tok + "'; "; continue; }
      std::string key = trim(tok.substr(0, eq)), val = trim(tok.substr(eq + 1));
      if (!key.empty() && key[0] == '@') { if (!parseAuto(key.substr(1), val, e)) bad++; }
      else {
        int i = findParam(key);
        if (i < 0) { bad++; e += "unknown param '" + key + "'; "; continue; }
        char* parseEnd = nullptr;
        const float parsed = std::strtof(val.c_str(), &parseEnd);
        // atof silently accepts "nan"/"inf", which then poisons the parameter
        // (clampf passes NaN straight through). Reject non-numeric/non-finite.
        if (parseEnd == val.c_str() || !std::isfinite(parsed)) {
          bad++; e += "bad value for '" + key + "'; "; continue;
        }
        base_[i] = quantize(i, parsed);
      }
    }
    updateParams(true);
    if (err) *err = e;
    return bad == 0;
  }
  static int presetCount() { int n; presetTable(&n); return n; }
  static const Preset& preset(int i) { int n; return presetTable(&n)[i]; }
  bool loadPreset(int i) {
    int n; const Preset* t = presetTable(&n);
    if (i < 0 || i >= n) return false;
    bool ok = fromText(t[i].patch); name_ = t[i].name; return ok;
  }

  // --- notes
  void noteOn(int note, float vel = 1.f) {
    int nv = std::max(1, std::min(kMaxVoices, (int)(base_[VOICES] + 0.5f)));
    int idx = -1;
    if (nv == 1) idx = 0;
    else {
      for (int i = 0; i < nv; i++) if (!voices_[i].active) { idx = i; break; }
      if (idx < 0) {
        float best = 1e9f;
        for (int i = 0; i < nv; i++) if (voices_[i].stage == 3 && voices_[i].lvl < best) { best = voices_[i].lvl; idx = i; }
        if (idx < 0) { uint64_t oldest = ~0ull; for (int i = 0; i < nv; i++) if (voices_[i].age < oldest) { oldest = voices_[i].age; idx = i; } }
      }
    }
    sustainHeld_.erase(std::remove(sustainHeld_.begin(), sustainHeld_.end(), note), sustainHeld_.end());
    Voice& v = voices_[idx];
    bool was = v.active;
    v.note = note; v.vel = clampf(vel, 0.f, 1.f); v.age = ++ageCounter_; v.gate = true; v.active = true; v.stage = 0;
    bool legato = was && nv == 1;
    if (!was) v.lvl = 0.f;
    if (!legato) { v.curNote = (float)note; v.vibAge = 0; v.vibPh = 0; }
    if (!was || !legato) {
      v.ph1 = v.ph2 = 0; v.nph = 0; v.lfsr.r = 1; v.nOut = 1.f; v.hold = 0; v.holdCnt = 0;
      std::fill(v.buf.begin(), v.buf.end(), 0.f); std::fill(v.cbuf.begin(), v.cbuf.end(), 0.f);
      v.w = v.cw = 0; v.lp = v.apX = v.apY = v.hpX = v.hpY = 0.f;
    }
    v.burstLen = std::max(1.f, (1.f + 29.f * eff_[S_EXC]) * 0.001f * sr_); v.burstLeft = v.burstLen;
    for (int i = 0; i < P_COUNT; i++) {
      AutoSlot& a = auto_[i];
      if (a.mode == AutoSlot::Env) a.envT = 0.f;
      if (a.retrig && a.mode == AutoSlot::LFO) a.phase = 0;
      if (a.retrig && a.mode == AutoSlot::Steps) a.origin = beat_;
    }
    voicePrep(v); v.D = v.Dt; v.dD = 0.f;
  }
  void noteOff(int note) {
    if (sustain_) {
      if (std::find(sustainHeld_.begin(), sustainHeld_.end(), note) == sustainHeld_.end())
        sustainHeld_.push_back(note);
      return;
    }
    Voice* t = nullptr;
    for (auto& v : voices_) if (v.active && v.gate && v.note == note && (!t || v.age > t->age)) t = &v;
    if (t) { t->gate = false; t->stage = 3; }
  }
  void allNotesOff() { sustainHeld_.clear(); for (auto& v : voices_) if (v.active) { v.gate = false; v.stage = 3; } }
  int activeVoices() const { int n = 0; for (auto& v : voices_) n += v.active; return n; }

  void setPitchBend(float semitones) { pitchBend_ = clampf(semitones, -pitchBendRange_, pitchBendRange_); }
  void setPitchBendRange(float semitones) { pitchBendRange_ = clampf(semitones, 0.f, 24.f); pitchBend_ = clampf(pitchBend_, -pitchBendRange_, pitchBendRange_); }
  void setModWheel(float v) { modWheel_ = clampf(v, 0.f, 1.f); }
  void setChannelPressure(float v) { channelPressure_ = clampf(v, 0.f, 1.f); }
  void setSustain(bool on) {
    if (sustain_ == on) return;
    sustain_ = on;
    if (!sustain_) {
      for (int n : sustainHeld_) noteOff(n);
      sustainHeld_.clear();
    }
  }
  void controlChange(int cc, int value) {
    const float v = clampf(value / 127.0f, 0.f, 1.f);
    if (cc == 1) setModWheel(v);
    else if (cc == 64) setSustain(value >= 64);
    else if (cc == 74) { // brightness -> string bright
      base_[S_BRIGHT] = quantize(S_BRIGHT, paramInfo(S_BRIGHT).lo + v * (paramInfo(S_BRIGHT).hi - paramInfo(S_BRIGHT).lo));
    }
    else if (cc == 123 || cc == 120) allNotesOff();
  }
  void pitchBend(int value14) {
    const float norm = (clampf(float(value14 - 8192) / 8192.0f, -1.f, 1.f));
    setPitchBend(norm * pitchBendRange_);
  }

  // --- audio
  void process(float* L, float* R, int n) {
    int pos = 0;
    while (pos < n) {
      if (ctrlLeft_ <= 0) { controlTick(); ctrlLeft_ = kCtrlBlock; }
      int len = std::min(n - pos, ctrlLeft_);
      renderChunk(L + pos, R + pos, len);
      ctrlLeft_ -= len; pos += len;
    }
  }
  // Events must be sorted by offset; events with offset >= n are ignored.
  void process(float* L, float* R, int n, const Event* ev, int nev) {
    int pos = 0, e = 0;
    while (pos < n) {
      while (e < nev && ev[e].offset <= pos) { apply(ev[e]); e++; }
      int next = (e < nev) ? std::min(n, ev[e].offset) : n;
      process(L + pos, R + pos, next - pos); pos = next;
    }
  }

 private:
  struct Voice {
    bool active = false, gate = false; int note = 60; float vel = 1.f; uint64_t age = 0;
    int stage = 3; float lvl = 0.f;
    float curNote = 60.f, vibPh = 0.f, vibAge = 0.f;
    double ph1 = 0, ph2 = 0, nph = 0; Lfsr lfsr; float nOut = 1.f;
    float hold = 0.f; int holdCnt = 0;
    std::vector<float> buf, cbuf; int mask = 0, w = 0, cw = 0;
    float lp = 0, apX = 0, apY = 0, hpX = 0, hpY = 0;
    float D = 100.f, Dt = 100.f, dD = 0.f, burstLeft = 0.f, burstLen = 1.f;
    float inc1 = 0, inc2 = 0, nInc = 0, attInc = 0, decC = 0, relC = 0;
    float lpA = 0, apG = 0, loopG = 0.99f, inGain = 0.5f, gDry = 1.f, gStr = 0.f; int P = 1;
  };

  float sr_ = 48000.f, smoothC_ = 0.2f;
  double bpm_ = 120.0, beat_ = 0.0;
  int ctrlLeft_ = 0;
  uint64_t ageCounter_ = 0;
  float base_[P_COUNT], eff_[P_COUNT]; bool locked_[P_COUNT] = {false};
  AutoSlot auto_[P_COUNT];
  Voice voices_[kMaxVoices];
  StereoDelay dly_; Reverb room_; ModFx mod_; ReverseFx rev_;
  Rng rng_; std::string name_ = "Init";
  float pitchBend_ = 0.f;      // semitones, -pitchBendRange_..+pitchBendRange_
  float pitchBendRange_ = 2.f; // semitones
  float modWheel_ = 0.f;       // 0..1 (CC1)
  float channelPressure_ = 0.f; // 0..1
  bool sustain_ = false;       // CC64
  std::vector<int> sustainHeld_;

  static std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
  }
  static std::vector<std::string> split(const std::string& s, char c) {
    std::vector<std::string> out; size_t p = 0;
    while (true) { size_t q = s.find(c, p); out.push_back(s.substr(p, q == std::string::npos ? q : q - p)); if (q == std::string::npos) break; p = q + 1; }
    return out;
  }
  float quantize(int i, float v) const {
    const ParamInfo& p = paramInfo(i);
    // A NaN from a malformed patch/automation value would otherwise survive
    // clampf (all NaN comparisons are false) and poison the whole voice.
    if (!std::isfinite(v)) v = p.def;
    v = clampf(v, p.lo, p.hi);
    return p.kind == K_CONT ? v : std::round(v);
  }
 public:
  void resetPatch() {
    for (int i = 0; i < P_COUNT; i++) { base_[i] = paramInfo(i).def; eff_[i] = base_[i]; auto_[i] = AutoSlot(); }
    name_ = "Init";
    pitchBend_ = 0.f; modWheel_ = 0.f; channelPressure_ = 0.f; sustain_ = false; sustainHeld_.clear();
  }
 private:
  float randomValue(int i) {
    const ParamInfo& p = paramInfo(i);
    if (p.kind == K_INTERVAL) {
      static const int iv[12] = {0, 0, 0, 3, 4, 5, 7, 7, 12, -12, -5, 10};
      return quantize(i, (float)iv[rng_.next() % 12]);
    }
    float r = p.rlo + (p.rhi - p.rlo) * rng_.uni();
    return quantize(i, p.lo + r * (p.hi - p.lo));
  }
  bool parseAuto(const std::string& key, const std::string& val, std::string& e) {
    int i = findParam(key);
    if (i < 0) { e += "unknown automation target '" + key + "'; "; return false; }
    std::vector<std::string> t = split(val, ':');
    auto parseNum = [](const std::string& s, float d) {
      char* end = nullptr;
      const float v = std::strtof(s.c_str(), &end);
      return (end != s.c_str() && std::isfinite(v)) ? v : d;
    };
    AutoSlot a; auto num = [&](size_t k, float d) { return k < t.size() ? parseNum(t[k], d) : d; };
    const std::string& m = t[0];
    if (m == "lfo") {
      a.mode = AutoSlot::LFO; a.rate = num(1, 1.f); a.depth = num(2, 0.25f); a.shape = clampi((int)num(3, 0), 0, 4);
      for (size_t k = 4; k < t.size(); k++) { if (t[k] == "r") a.retrig = true; else { a.sync = true; a.div = clampi(std::atoi(t[k].c_str()), 0, 6); } }
    } else if (m == "steps") {
      a.mode = AutoSlot::Steps; a.stepBeats = std::max(0.015625f, num(1, 0.25f)); a.depth = num(2, 0.25f);
      std::vector<std::string> v = t.size() > 3 ? split(t[3], '/') : std::vector<std::string>();
      a.nSteps = std::max(1, std::min(16, (int)v.size()));
      for (int k = 0; k < a.nSteps && k < (int)v.size(); k++) a.steps[k] = clampf(parseNum(v[k], 0.f), 0.f, 1.f);
      for (size_t k = 4; k < t.size(); k++) { if (t[k] == "r") a.retrig = true; else a.glide = clampf(parseNum(t[k], 0.f), 0.f, 1.f); }
    } else if (m == "env") {
      a.mode = AutoSlot::Env; a.attack = std::max(0.0005f, num(1, 0.01f)); a.decay = std::max(0.005f, num(2, 0.4f)); a.depth = num(3, 0.3f);
    } else if (m == "rand") {
      a.mode = AutoSlot::Random; a.rate = num(1, 2.f); a.depth = num(2, 0.25f); a.smooth = clampf(num(3, 0.5f), 0.f, 1.f);
      if (t.size() > 4) { a.sync = true; a.div = clampi(std::atoi(t[4].c_str()), 0, 6); }
    } else { e += "bad automation mode '" + m + "'; "; return false; }
    auto_[i] = a; return true;
  }
  static int clampi(int x, int lo, int hi) { return x < lo ? lo : (x > hi ? hi : x); }

  void apply(const Event& e) {
    if (e.type == 0) noteOn(e.note, e.vel); else if (e.type == 1) noteOff(e.note); else allNotesOff();
  }

  float evalAuto(AutoSlot& a, float dt) {
    switch (a.mode) {
      case AutoSlot::LFO: {
        float ph;
        if (a.sync) ph = (float)std::fmod(beat_ / beatsPerCycle(a.div), 1.0);
        else { a.phase += (double)a.rate * dt; a.phase -= std::floor(a.phase); ph = (float)a.phase; }
        ph -= std::floor(ph);
        switch (a.shape) {
          case 0: return std::sin(kTwoPi * ph);
          case 1: return 1.f - 4.f * std::fabs(ph - 0.5f);
          case 2: return 2.f * ph - 1.f;
          case 3: return 1.f - 2.f * ph;
          default: return ph < 0.5f ? 1.f : -1.f;
        }
      }
      case AutoSlot::Steps: {
        double x = (beat_ - a.origin) / a.stepBeats;
        long idx = (long)std::floor(x) % a.nSteps; if (idx < 0) idx += a.nSteps;
        float target = a.steps[idx];
        float stepSec = (float)(a.stepBeats * 60.0 / bpm_);
        float coef = (a.glide <= 0.f || dt <= 0.f) ? 1.f : 1.f - std::exp(-dt / (a.glide * stepSec * 0.5f));
        a.cur += (target - a.cur) * coef; return a.cur;
      }
      case AutoSlot::Env: {
        a.envT += dt;
        if (a.envT < a.attack) return a.envT / a.attack;
        return std::exp(-(a.envT - a.attack) * 4.6f / std::max(a.decay, 1e-3f));
      }
      case AutoSlot::Random: {
        float hz = a.sync ? (float)(bpm_ / 60.0 / beatsPerCycle(a.div)) : a.rate;
        a.phase += (double)hz * dt;
        if (a.phase >= 1.0) { a.phase -= std::floor(a.phase); a.tgt = rng_.uni() * 2.f - 1.f; }
        float coef = (a.smooth < 0.001f || dt <= 0.f) ? 1.f : 1.f - std::exp(-dt * hz * 3.f / a.smooth);
        a.cur += (a.tgt - a.cur) * coef; return a.cur;
      }
      default: return 0.f;
    }
  }
  void updateParams(bool snap, float dt = 0.f) {
    for (int i = 0; i < P_COUNT; i++) {
      const ParamInfo& p = paramInfo(i);
      float tgt = base_[i]; AutoSlot& a = auto_[i];
      if (a.mode != AutoSlot::Off) {
        tgt += evalAuto(a, dt) * a.depth * (p.hi - p.lo);
        tgt = clampf(tgt, p.lo, p.hi);
        if (p.kind != K_CONT) tgt = std::round(tgt);
      }
      if (snap || p.kind != K_CONT) eff_[i] = tgt; else eff_[i] += (tgt - eff_[i]) * smoothC_;
    }
  }
  void controlTick() {
    float dt = (float)kCtrlBlock / sr_;
    beat_ += bpm_ / 60.0 * dt;
    updateParams(false, dt);
    for (auto& v : voices_) if (v.active) voicePrep(v);
  }
  float semisToHz(float s) const { return 440.f * std::exp2((s - 69.f) / 12.f); }

  void voicePrep(Voice& v) {
    const float dt = (float)kCtrlBlock / sr_;
    float gl = eff_[GLIDE];
    if (gl > 0.0005f) v.curNote += ((float)v.note - v.curNote) * (1.f - std::exp(-dt / (gl * 0.33f)));
    else v.curNote = (float)v.note;
    v.vibAge += dt; v.vibPh += eff_[VIB_RATE] * dt; v.vibPh -= std::floor(v.vibPh);
    float vd = eff_[VIB_DELAY], amt = vd <= 0.f ? 1.f : clampf((v.vibAge - vd) * 4.f, 0.f, 1.f);
    const float vibDepth = eff_[VIB_DEPTH] + modWheel_ * 0.5f + channelPressure_ * 0.25f;
    float c = v.curNote + pitchBend_ + std::sin(kTwoPi * v.vibPh) * vibDepth * amt * 0.01f;
    v.inc1 = std::min(0.45f, semisToHz(c + 12.f * eff_[O1_OCT] + eff_[O1_SEMI] + eff_[O1_FINE] * 0.01f) / sr_);
    v.inc2 = std::min(0.45f, semisToHz(c + 12.f * eff_[O2_OCT] + eff_[O2_SEMI] + eff_[O2_FINE] * 0.01f) / sr_);
    float fn = 100.f * std::pow(300.f, eff_[N_RATE]) * std::exp2((v.curNote - 60.f) / 12.f * eff_[N_TRACK]);
    v.nInc = std::min(4.f, fn / sr_); v.lfsr.shortMode = eff_[N_MODE] > 0.5f;
    v.attInc = 1.f / (std::max(eff_[A_ATT], 1e-4f) * sr_);
    v.decC = std::pow(0.001f, 1.f / (std::max(eff_[A_DEC], 1e-3f) * sr_));
    v.relC = std::pow(0.001f, 1.f / (std::max(eff_[A_REL], 1e-3f) * sr_));
    // ---- string
    float sm = eff_[S_MIX];
    v.gDry = std::cos(sm * kPi * 0.5f); v.gStr = std::sin(sm * kPi * 0.5f) * 1.4f;
    if (sm <= 0.0005f) return;
    float fs = clampf(semisToHz(c + 12.f * eff_[S_OCT]), 20.f, sr_ / 6.f);
    float w0 = kTwoPi * fs / sr_, sw = std::sin(w0), cw = std::cos(w0);
    float a = (1.f - eff_[S_BRIGHT]) * 0.9f, g = eff_[S_STIFF] * 0.5f, R = 0.998f;
    float pdLP = a > 0.f ? std::atan2(a * sw, 1.f - a * cw) / w0 : 0.f;
    float argAP = std::atan2(-sw, g + cw) - std::atan2(-g * sw, 1.f + g * cw);
    float pdAP = -argAP / w0;
    float argHP = (kPi * 0.5f - w0 * 0.5f) - std::atan2(R * sw, 1.f - R * cw);
    float pdHP = -argHP / w0;
    float magLP = (1.f - a) / std::sqrt(std::max(1e-6f, 1.f - 2.f * a * cw + a * a));
    float t60 = 0.05f * std::pow(160.f, eff_[S_DECAY]);
    v.loopG = std::min(0.99995f, std::pow(0.001f, (1.f / fs) / t60) / magLP);
    v.lpA = a; v.apG = g;
    float period = sr_ / fs;
    v.Dt = std::max(3.f, period - pdLP - pdAP - pdHP);
    v.dD = (v.Dt - v.D) / (float)kCtrlBlock;
    float frac = 0.02f + 0.48f * eff_[S_POS];
    v.P = std::max(1, std::min(v.mask - 2, (int)(frac * period)));
    v.inGain = eff_[S_MODE] < 0.5f ? 0.5f : std::min(1.f, eff_[S_EXC] * 2.f * (1.f - v.loopG) + 0.002f);
  }

  float renderVoice(Voice& v) {
    switch (v.stage) {
      case 0: v.lvl += v.attInc; if (v.lvl >= 1.f) { v.lvl = 1.f; v.stage = 1; } break;
      case 1: { float s = eff_[A_SUS]; v.lvl = s + (v.lvl - s) * v.decC; if (std::fabs(v.lvl - s) < 1e-4f) { v.lvl = s; v.stage = 2; } break; }
      case 2: v.lvl = eff_[A_SUS]; break;
      default: v.lvl *= v.relC; if (v.lvl < 1e-4f) { v.lvl = 0.f; v.active = false; return 0.f; }
    }
    bool clean = eff_[C_CLEAN] > 0.5f;
    v.ph1 += v.inc1; if (v.ph1 >= 1.0) v.ph1 -= 1.0;
    v.ph2 += v.inc2; if (v.ph2 >= 1.0) v.ph2 -= 1.0;
    v.nph += v.nInc;
    while (v.nph >= 1.0) { v.nph -= 1.0; v.nOut = v.lfsr.step() ? -1.f : 1.f; }
    float o1 = oscWave((int)eff_[O1_WAVE], (float)v.ph1, v.inc1, eff_[O1_DUTY], clean);
    float o2 = oscWave((int)eff_[O2_WAVE], (float)v.ph2, v.inc2, eff_[O2_DUTY], clean);
    float mix = (o1 * eff_[O1_LVL] + o2 * eff_[O2_LVL] + v.nOut * eff_[N_LVL]) * 0.6f;
    int down = (int)eff_[C_DOWN], bits = (int)eff_[C_BITS];
    if (down > 1 || bits < 16) {
      if (v.holdCnt <= 0) {
        v.holdCnt = down;
        if (bits < 16) { float lv = (float)(1 << (bits - 1)); mix = std::round(mix * lv) / lv; }
        v.hold = mix;
      }
      v.holdCnt--; mix = v.hold;
    }
    float out = mix;
    float sm = eff_[S_MIX];
    if (sm > 0.0005f) {
      float env = 1.f;
      if (eff_[S_MODE] < 0.5f) { if (v.burstLeft > 0.f) { env = v.burstLeft / v.burstLen; v.burstLeft -= 1.f; } else env = 0.f; }
      float x = mix * env * v.inGain * v.vel;
      int cm = v.mask;
      float xc = x - v.cbuf[(v.cw - v.P) & cm]; v.cbuf[v.cw] = x; v.cw = (v.cw + 1) & cm;
      v.D += v.dD;
      float d = readCubic(v.buf.data(), v.mask, v.w, v.D);
      float y = d - v.hpX + 0.998f * v.hpY; v.hpX = d; v.hpY = flush(y);
      v.lp = flush((1.f - v.lpA) * y + v.lpA * v.lp);
      float o = v.apG * v.lp + v.apX - v.apG * v.apY; v.apX = v.lp; v.apY = flush(o);
      float drv = 1.f + 6.f * eff_[S_DRIVE];
      float fb = fastTanh(o * v.loopG * drv) / drv;
      float inj = flush(fb + xc);
      v.buf[v.w] = inj; v.w = (v.w + 1) & v.mask;
      out = mix * v.gDry + inj * v.gStr;
    }
    return out * v.lvl * v.vel;
  }

  void renderChunk(float* L, float* R, int n) {
    for (int i = 0; i < n; i++) {
      float m = 0.f;
      for (auto& v : voices_) if (v.active) m += renderVoice(v);
      m *= 0.5f;
      float l = m, r = m, wl, wr;
      mod_.process(l, r, (int)eff_[M_MODE], eff_[M_RATE], eff_[M_DEPTH], eff_[M_FB], wl, wr);
      l += eff_[M_MIX] * wl; r += eff_[M_MIX] * wr;
      dly_.process(l, r, eff_[D_TIME], eff_[D_FB], eff_[D_TONE], wl, wr);
      l += eff_[D_MIX] * wl; r += eff_[D_MIX] * wr;
      rev_.process(l, r, eff_[V_LEN], wl, wr);
      l += eff_[V_MIX] * wl; r += eff_[V_MIX] * wr;
      room_.process(l, r, eff_[R_SIZE], eff_[R_DAMP], wl, wr);
      l += eff_[R_MIX] * wl; r += eff_[R_MIX] * wr;
      float g = eff_[VOL] * 1.6f;
      L[i] = clampf(fastTanh(l * g), -1.f, 1.f); R[i] = clampf(fastTanh(r * g), -1.f, 1.f);
    }
  }
};

// ---------------------------------------------------------------- presets
#define CS_PRESET(name, cat, patch) {name, cat, patch},
inline const Preset* presetTable(int* count) {
  static const Preset t[] = {
  // ---- Lead
  CS_PRESET("Square Hero","Lead","o1_wave=0;o1_duty=0.5;o1_lvl=0.8;o2_wave=0;o2_duty=0.25;o2_oct=1;o2_fine=7;o2_lvl=0.35;a_att=0.002;a_dec=0.2;a_sus=0.7;a_rel=0.12;vib_depth=15;vib_delay=0.3;d_mix=0.2;d_time=0.28;d_fb=0.3;r_mix=0.1")
  CS_PRESET("PWM Dream","Lead","o1_wave=0;o1_lvl=0.7;o2_wave=0;o2_fine=-9;o2_lvl=0.5;a_att=0.03;a_dec=0.4;a_sus=0.8;a_rel=0.3;m_mode=0;m_rate=0.3;m_depth=0.6;m_fb=0.4;m_mix=0.35;r_size=0.7;r_mix=0.25;@o1_duty=lfo:0.7:0.25:0;@o2_duty=lfo:0.5:0.25:1")
  CS_PRESET("Bell Tri","Lead","o1_wave=1;o1_lvl=0.6;o2_wave=3;o2_oct=2;o2_semi=7;o2_lvl=0.5;s_mix=0.55;s_decay=0.7;s_bright=0.8;s_pos=0.15;s_stiff=0.35;s_exc=0.15;a_att=0.001;a_dec=1.2;a_sus=0;a_rel=0.8;r_size=0.7;r_mix=0.3;d_mix=0.15;d_time=0.375")
  CS_PRESET("Saw Siren","Lead","o1_wave=2;o1_lvl=0.7;o2_wave=2;o2_fine=12;o2_lvl=0.5;voices=1;glide=0.12;a_att=0.01;a_dec=0.3;a_sus=0.8;a_rel=0.2;vib_depth=25;vib_rate=5.5;vib_delay=0.25;c_clean=1;d_mix=0.2;d_time=0.33")
  CS_PRESET("Mono Legato","Lead","o1_wave=0;o1_duty=0.25;o1_lvl=0.8;o2_wave=1;o2_oct=-1;o2_lvl=0.6;voices=1;glide=0.07;a_att=0.003;a_dec=0.15;a_sus=0.75;a_rel=0.1;vib_depth=12;vib_delay=0.4;r_mix=0.12")
  CS_PRESET("Arcade Zap","Lead","o1_wave=0;o1_duty=0.125;o1_lvl=0.8;c_bits=6;a_att=0.001;a_dec=0.15;a_sus=0;a_rel=0.05;@o1_semi=env:0.001:0.14:0.5")
  CS_PRESET("Chip Choir","Lead","o1_wave=0;o1_duty=0.125;o1_lvl=0.6;o2_wave=0;o2_duty=0.25;o2_fine=14;o2_lvl=0.5;n_lvl=0.04;n_rate=0.3;c_bits=7;a_att=0.08;a_dec=0.3;a_sus=0.8;a_rel=0.35;m_mode=1;m_rate=0.4;m_depth=0.7;m_fb=0.5;m_mix=0.5;r_size=0.8;r_mix=0.3")
  CS_PRESET("Wave Lead","Lead","o1_wave=4;o1_lvl=0.8;o2_wave=4;o2_oct=1;o2_fine=6;o2_lvl=0.3;a_att=0.004;a_dec=0.25;a_sus=0.7;a_rel=0.15;vib_depth=18;vib_delay=0.25;d_mix=0.22;d_time=0.31;d_fb=0.4;r_mix=0.15")
  CS_PRESET("Hyper Lead","Lead","o1_wave=2;o1_lvl=0.6;o2_wave=0;o2_duty=0.5;o2_oct=1;o2_lvl=0.4;c_bits=8;c_down=2;a_att=0.002;a_dec=0.2;a_sus=0.65;a_rel=0.1;d_mix=0.3;d_time=0.25;d_fb=0.5;m_mix=0.3;m_rate=0.8;m_depth=0.4")
  CS_PRESET("Flute Vib","Lead","o1_wave=3;o1_lvl=0.7;o2_wave=1;o2_oct=1;o2_lvl=0.25;n_lvl=0.04;n_rate=0.8;n_track=1;a_att=0.07;a_dec=0.2;a_sus=0.85;a_rel=0.2;vib_depth=35;vib_rate=5;vib_delay=0.3;r_size=0.6;r_mix=0.2")
  // ---- Bass
  CS_PRESET("NES Bass","Bass","o1_wave=1;o1_oct=-1;o1_lvl=0.9;c_bits=4;a_att=0.001;a_dec=0.1;a_sus=0.85;a_rel=0.05")
  CS_PRESET("Pulse Bass","Bass","o1_wave=0;o1_duty=0.25;o1_oct=-1;o1_lvl=0.8;o2_wave=3;o2_oct=-2;o2_lvl=0.6;a_att=0.001;a_dec=0.25;a_sus=0.5;a_rel=0.08;voices=2")
  CS_PRESET("String Bass","Bass","o1_wave=2;o1_oct=-1;o1_lvl=0.6;n_lvl=0.2;n_rate=0.35;s_mix=0.85;s_decay=0.6;s_bright=0.35;s_pos=0.25;s_exc=0.25;a_att=0.001;a_dec=0.6;a_sus=0.3;a_rel=0.12")
  CS_PRESET("Wobble Bass","Bass","o1_wave=0;o1_oct=-1;o1_lvl=0.8;o2_wave=2;o2_oct=-1;o2_fine=10;o2_lvl=0.5;s_mix=0.5;s_mode=1;s_exc=0.7;s_decay=0.5;s_bright=0.5;a_att=0.002;a_dec=0.2;a_sus=0.9;a_rel=0.1;voices=1;glide=0.05;@s_bright=lfo:1:0.4:0:2")
  CS_PRESET("Slap Bass","Bass","o1_wave=0;o1_duty=0.125;o1_oct=-1;o1_lvl=0.6;n_lvl=0.3;n_rate=0.5;s_mix=0.9;s_decay=0.55;s_bright=0.6;s_pos=0.12;s_drive=0.3;s_exc=0.1;a_att=0.001;a_dec=0.5;a_sus=0.2;a_rel=0.1")
  CS_PRESET("Acid Square","Bass","o1_wave=0;o1_duty=0.5;o1_oct=-1;o1_lvl=0.8;voices=1;glide=0.06;s_mix=0.45;s_mode=1;s_exc=0.8;s_decay=0.7;s_bright=0.4;s_drive=0.5;a_att=0.001;a_dec=0.18;a_sus=0.4;a_rel=0.08;d_mix=0.25;d_time=0.1875;d_fb=0.5;@s_bright=env:0.001:0.25:0.6")
  CS_PRESET("Kick Bass","Bass","o1_wave=3;o1_oct=-2;o1_lvl=0.95;a_att=0.001;a_dec=0.3;a_sus=0;a_rel=0.1;@o1_semi=env:0.001:0.07:0.5")
  // ---- String
  CS_PRESET("Karplus Harp","String","o1_lvl=0.25;n_lvl=0.8;n_rate=0.8;s_mix=1;s_decay=0.75;s_bright=0.7;s_pos=0.2;s_exc=0.12;a_att=0.001;a_dec=2;a_sus=0.9;a_rel=0.4;r_size=0.6;r_mix=0.25")
  CS_PRESET("Nylon Chip","String","o1_wave=1;o1_lvl=0.6;n_lvl=0.3;n_rate=0.45;s_mix=0.9;s_decay=0.7;s_bright=0.35;s_pos=0.3;s_exc=0.2;a_att=0.001;a_dec=1.5;a_sus=0.9;a_rel=0.3;r_size=0.5;r_mix=0.15")
  CS_PRESET("Steel Chip","String","o1_wave=0;o1_duty=0.2;o1_lvl=0.7;s_mix=1;s_decay=0.8;s_bright=0.95;s_pos=0.1;s_stiff=0.3;s_exc=0.08;a_att=0.001;a_dec=1.5;a_sus=0.9;a_rel=0.3;d_mix=0.15;d_time=0.25")
  CS_PRESET("Bowed Chip","String","o1_wave=2;o1_lvl=0.8;o2_wave=0;o2_oct=1;o2_lvl=0.3;s_mix=0.9;s_mode=1;s_exc=0.6;s_decay=0.85;s_bright=0.55;s_pos=0.2;a_att=0.18;a_dec=0.4;a_sus=0.9;a_rel=0.5;vib_depth=20;vib_delay=0.4;r_size=0.7;r_mix=0.3")
  CS_PRESET("Banjo Square","String","o1_wave=0;o1_duty=0.25;o1_lvl=0.8;s_mix=0.85;s_decay=0.4;s_bright=0.75;s_pos=0.08;s_exc=0.05;a_att=0.001;a_dec=0.8;a_sus=0.2;a_rel=0.15")
  CS_PRESET("Koto Zap","String","o1_wave=0;o1_duty=0.125;o1_lvl=0.7;o2_wave=0;o2_oct=1;o2_lvl=0.3;s_mix=0.95;s_decay=0.6;s_bright=0.8;s_pos=0.05;s_stiff=0.2;s_exc=0.04;a_att=0.001;a_dec=1.2;a_sus=0.3;a_rel=0.3;r_mix=0.2")
  CS_PRESET("Glass Harp","String","o1_wave=3;o1_lvl=0.8;s_mix=1;s_mode=1;s_exc=0.5;s_decay=0.9;s_bright=0.95;s_stiff=0.6;s_pos=0.3;a_att=0.25;a_dec=0.5;a_sus=0.9;a_rel=0.8;r_size=0.85;r_mix=0.4;d_mix=0.2;d_time=0.45")
  CS_PRESET("Detuned Strings","String","o1_wave=2;o1_lvl=0.6;o2_wave=2;o2_fine=-14;o2_lvl=0.6;c_clean=1;s_mix=0.7;s_mode=1;s_exc=0.45;s_decay=0.8;s_bright=0.5;a_att=0.1;a_dec=0.5;a_sus=0.85;a_rel=0.4;m_mix=0.3;m_rate=0.25;m_depth=0.5;r_size=0.7;r_mix=0.3")
  CS_PRESET("Sitar Buzz","String","o1_wave=2;o1_lvl=0.6;n_lvl=0.1;s_mix=0.9;s_decay=0.7;s_bright=0.8;s_pos=0.12;s_stiff=0.2;s_drive=0.7;s_exc=0.2;a_att=0.001;a_dec=1.4;a_sus=0.5;a_rel=0.3;r_mix=0.15")
  // ---- Arp (step automation on osc1 semitones, tempo-synced)
  CS_PRESET("Major Arp","Arp","o1_wave=0;o1_duty=0.25;o1_lvl=0.8;a_att=0.001;a_dec=0.08;a_sus=0.5;a_rel=0.08;d_mix=0.25;d_time=0.375;d_fb=0.4;@o1_semi=steps:0.25:1:0/0.1667/0.2917/0.5")
  CS_PRESET("Minor Arp","Arp","o1_wave=2;c_clean=1;o1_lvl=0.7;a_att=0.001;a_dec=0.1;a_sus=0.4;a_rel=0.1;d_mix=0.25;d_time=0.375;d_fb=0.4;r_mix=0.15;@o1_semi=steps:0.25:1:0/0.125/0.2917/0.5")
  CS_PRESET("Octave Jump","Arp","o1_wave=0;o1_duty=0.5;o1_oct=-1;o1_lvl=0.8;a_att=0.001;a_dec=0.1;a_sus=0.7;a_rel=0.05;@o1_semi=steps:0.125:1:0/0.5/0/0.5/0/0.5/0.2917/0.5")
  CS_PRESET("Rising Seven","Arp","o1_wave=1;o1_lvl=0.9;o2_wave=0;o2_duty=0.125;o2_oct=1;o2_lvl=0.25;a_att=0.001;a_dec=0.1;a_sus=0.6;a_rel=0.1;d_mix=0.2;d_time=0.25;@o1_semi=steps:0.125:1:0/0.0833/0.1667/0.2083/0.2917/0.375/0.4583/0.5")
  CS_PRESET("Random Walk Arp","Arp","o1_wave=0;o1_duty=0.25;o1_lvl=0.7;a_att=0.002;a_dec=0.1;a_sus=0.7;a_rel=0.1;d_mix=0.3;d_time=0.1875;d_fb=0.5;@o1_semi=rand:4:0.3:0")
  CS_PRESET("Gated Steps","Arp","o1_wave=2;o1_lvl=0;o2_wave=0;o2_oct=-1;o2_lvl=0.5;a_att=0.001;a_dec=0.1;a_sus=0.9;a_rel=0.05;@o1_lvl=steps:0.125:1:1/0/1/0/1/1/0/1")
  // ---- Pad
  CS_PRESET("Chip Pad","Pad","o1_wave=0;o1_lvl=0.5;o2_wave=0;o2_duty=0.25;o2_fine=-11;o2_lvl=0.5;a_att=0.5;a_dec=0.5;a_sus=0.85;a_rel=1;m_mode=1;m_rate=0.2;m_depth=0.8;m_fb=0.5;m_mix=0.5;r_size=0.85;r_mix=0.35;@o1_duty=lfo:0.15:0.3:0")
  CS_PRESET("Stringy Pad","Pad","o1_wave=2;o1_lvl=0.6;o2_wave=1;o2_fine=9;o2_lvl=0.5;c_clean=1;s_mix=0.8;s_mode=1;s_exc=0.5;s_decay=0.9;s_bright=0.5;a_att=0.6;a_dec=0.6;a_sus=0.9;a_rel=1.2;r_size=0.9;r_mix=0.4")
  CS_PRESET("Space Choir","Pad","o1_wave=1;o1_lvl=0.7;o2_wave=3;o2_semi=7;o2_lvl=0.4;a_att=0.4;a_dec=0.5;a_sus=0.8;a_rel=0.9;m_mode=0;m_rate=0.15;m_depth=0.8;m_fb=-0.6;m_mix=0.5;v_mix=0.3;v_len=0.5;r_size=0.9;r_mix=0.4")
  CS_PRESET("Glass Pad","Pad","o1_wave=3;o1_lvl=0.7;o2_wave=3;o2_oct=1;o2_fine=5;o2_lvl=0.4;s_mix=0.7;s_mode=1;s_exc=0.6;s_stiff=0.5;s_bright=0.9;s_decay=0.9;a_att=0.7;a_dec=0.5;a_sus=0.9;a_rel=1.5;r_size=0.95;r_mix=0.5")
  CS_PRESET("Dream Reverse","Pad","o1_wave=0;o1_duty=0.5;o1_lvl=0.6;a_att=0.02;a_dec=0.3;a_sus=0.5;a_rel=0.3;v_mix=0.8;v_len=0.6;d_mix=0.2;d_time=0.5;r_size=0.8;r_mix=0.35")
  CS_PRESET("Phaser Pad","Pad","o1_wave=2;c_clean=1;o1_lvl=0.6;o2_wave=2;o2_fine=-8;o2_lvl=0.5;a_att=0.4;a_dec=0.5;a_sus=0.85;a_rel=0.8;m_mode=1;m_rate=0.3;m_depth=1;m_fb=0.7;m_mix=0.7;r_size=0.7;r_mix=0.3")
  // ---- FX / percussion
  CS_PRESET("Noise Snare","FX","o1_wave=1;o1_oct=-1;o1_lvl=0.35;n_lvl=0.9;n_rate=0.75;a_att=0.001;a_dec=0.12;a_sus=0;a_rel=0.05;r_mix=0.12")
  CS_PRESET("Hat Closed","FX","o1_lvl=0;n_mode=1;n_lvl=0.7;n_rate=0.95;a_att=0.001;a_dec=0.03;a_sus=0;a_rel=0.02")
  CS_PRESET("Hat Open","FX","o1_lvl=0;n_mode=1;n_lvl=0.7;n_rate=0.95;a_att=0.001;a_dec=0.25;a_sus=0;a_rel=0.1;r_mix=0.1")
  CS_PRESET("Chip Kick","FX","o1_wave=3;o1_oct=-2;o1_lvl=0.95;n_lvl=0.1;n_rate=0.3;a_att=0.001;a_dec=0.25;a_sus=0;a_rel=0.05;@o1_semi=env:0.001:0.06:0.5")
  CS_PRESET("Laser Down","FX","o1_wave=0;o1_duty=0.25;o1_lvl=0.7;a_att=0.001;a_dec=0.3;a_sus=0;a_rel=0.05;c_bits=7;@o1_semi=env:0.001:0.2:0.5;@o1_duty=env:0.001:0.2:0.3")
  CS_PRESET("Coin Pickup","FX","o1_wave=0;o1_duty=0.5;o1_lvl=0.7;c_bits=8;a_att=0.001;a_dec=0.25;a_sus=0;a_rel=0.2;d_mix=0.15;d_time=0.1;@o1_semi=steps:0.0625:1:0.2917/0.5:r")
  CS_PRESET("Explosion","FX","o1_lvl=0;n_mode=0;n_lvl=1;n_rate=0.2;c_bits=6;a_att=0.002;a_dec=1.6;a_sus=0;a_rel=0.5;r_size=0.8;r_mix=0.35;@n_rate=env:0.002:1.2:0.7")
  CS_PRESET("Power Up","FX","o1_wave=0;o1_duty=0.25;o1_lvl=0.7;o2_wave=0;o2_oct=1;o2_lvl=0.3;a_att=0.01;a_dec=0.3;a_sus=0.8;a_rel=0.2;d_mix=0.2;d_time=0.15;@o1_semi=env:0.5:6:0.5")
  CS_PRESET("Siren","FX","o1_wave=0;o1_duty=0.5;o1_lvl=0.7;a_att=0.01;a_dec=0.1;a_sus=1;a_rel=0.1;@o1_semi=lfo:1.5:0.25:1")
  CS_PRESET("Alarm","FX","o1_wave=0;o1_duty=0.5;o1_lvl=0.7;a_att=0.005;a_dec=0.1;a_sus=1;a_rel=0.05;c_bits=8;@o1_semi=lfo:1:0.2:4:2")
  // ---- Keys
  CS_PRESET("Chip Piano","Keys","o1_wave=0;o1_duty=0.25;o1_lvl=0.6;o2_wave=3;o2_oct=1;o2_lvl=0.3;s_mix=0.6;s_decay=0.65;s_bright=0.55;s_pos=0.18;s_stiff=0.15;s_exc=0.12;a_att=0.001;a_dec=1.6;a_sus=0;a_rel=0.25;r_size=0.5;r_mix=0.18")
  CS_PRESET("Music Box","Keys","o1_wave=3;o1_oct=1;o1_lvl=0.7;o2_wave=1;o2_oct=2;o2_semi=7;o2_lvl=0.3;s_mix=0.5;s_decay=0.6;s_bright=0.9;s_stiff=0.4;s_pos=0.1;s_exc=0.04;a_att=0.001;a_dec=1.3;a_sus=0;a_rel=0.4;d_mix=0.25;d_time=0.3;d_fb=0.45;r_size=0.7;r_mix=0.3")
  CS_PRESET("Chip Organ","Keys","o1_wave=4;o1_lvl=0.7;o2_wave=4;o2_oct=1;o2_lvl=0.4;a_att=0.005;a_dec=0.05;a_sus=0.95;a_rel=0.06;vib_depth=14;vib_rate=6;m_mode=0;m_rate=0.5;m_depth=0.3;m_mix=0.2")
  CS_PRESET("Marimba","Keys","o1_wave=3;o1_lvl=0.7;o2_wave=3;o2_oct=2;o2_lvl=0.2;s_mix=0.6;s_decay=0.4;s_bright=0.3;s_pos=0.25;s_exc=0.05;a_att=0.001;a_dec=0.7;a_sus=0;a_rel=0.2;r_mix=0.2")
  CS_PRESET("Glockenspiel","Keys","o1_wave=3;o1_oct=1;o1_lvl=0.6;o2_wave=0;o2_duty=0.125;o2_oct=2;o2_lvl=0.2;s_mix=0.7;s_decay=0.75;s_bright=0.95;s_stiff=0.55;s_exc=0.03;a_att=0.001;a_dec=1.5;a_sus=0;a_rel=0.5;r_size=0.8;r_mix=0.35")
  };
  *count = (int)(sizeof(t) / sizeof(t[0]));
  return t;
}
#undef CS_PRESET

}  // namespace cs
