// drum/dsp.h - small, deterministic DSP building blocks.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

#include "drum/dmath.h"

namespace drum {

inline double clampd(double v, double lo, double hi) {
  if (v != v) return lo;  // NaN: choose the safe lower bound instead of propagating it.
  return v < lo ? lo : (v > hi ? hi : v);
}

inline double lerp(double a, double b, double t) { return a + (b - a) * t; }

// Denormals are slow and platform-dependent; flush tiny values explicitly.
inline double flush(double x) { return (x < 1e-21 && x > -1e-21) ? 0.0 : x; }

inline double gain_db(double db) { return dmath::db_to_gain(db); }

inline double level_db(double g) { return dmath::gain_to_db(g); }

// One-pole lowpass. setTau() takes seconds.
struct OnePole {
  double a = 0.0;
  double z = 0.0;

  void setTau(double seconds, double sr) {
    a = dmath::exp(-1.0 / (std::max(seconds, 1e-6) * sr));
  }
  void setCutoff(double hz, double sr) { setTau(1.0 / (dmath::kTwoPi * std::max(hz, 0.01)), sr); }
  void reset() { z = 0.0; }
  double lowpass(double x) {
    z = (1.0 - a) * x + a * z;
    return z;
  }
  double highpass(double x) { return x - lowpass(x); }
};

// RBJ biquad in transposed direct form II (12 dB/octave).
struct Biquad {
  double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
  double z1 = 0.0, z2 = 0.0;

  void reset() { z1 = z2 = 0.0; }

  void setLowpass(double f, double q, double sr) {
    const Norm n = norm(f, q, sr);
    b0 = (1.0 - n.cw) * 0.5 / n.a0;
    b1 = (1.0 - n.cw) / n.a0;
    b2 = b0;
    a1 = -2.0 * n.cw / n.a0;
    a2 = (1.0 - n.alpha) / n.a0;
  }

  void setHighpass(double f, double q, double sr) {
    const Norm n = norm(f, q, sr);
    b0 = (1.0 + n.cw) * 0.5 / n.a0;
    b1 = -(1.0 + n.cw) / n.a0;
    b2 = b0;
    a1 = -2.0 * n.cw / n.a0;
    a2 = (1.0 - n.alpha) / n.a0;
  }

  void setBandpass(double f, double q, double sr) {
    const Norm n = norm(f, q, sr);
    b0 = n.alpha / n.a0;
    b1 = 0.0;
    b2 = -n.alpha / n.a0;
    a1 = -2.0 * n.cw / n.a0;
    a2 = (1.0 - n.alpha) / n.a0;
  }

  // For coefficients designed outside this class (K-weighting).
  void setCoefficients(double nb0, double nb1, double nb2, double na1, double na2) {
    b0 = nb0;
    b1 = nb1;
    b2 = nb2;
    a1 = na1;
    a2 = na2;
    z1 = z2 = 0.0;
  }

  double process(double x) {
    const double y = b0 * x + z1;
    z1 = flush(b1 * x - a1 * y + z2);
    z2 = flush(b2 * x - a2 * y);
    return y;
  }

 private:
  struct Norm {
    double cw, alpha, a0;
  };

  static Norm norm(double f, double q, double sr) {
    f = clampd(f, 10.0, sr * 0.49);
    q = std::max(q, 0.05);
    const double w = dmath::kTwoPi * f / sr;
    Norm n;
    n.cw = dmath::cos(w);
    n.alpha = dmath::sin(w) / (2.0 * q);
    n.a0 = 1.0 + n.alpha;
    return n;
  }
};

struct DCBlocker {
  double r = 0.999;
  double x1 = 0.0, y1 = 0.0;

  void set(double sr, double cutoff_hz = 16.0) {
    r = dmath::exp(-dmath::kTwoPi * cutoff_hz / sr);
  }
  void reset() { x1 = y1 = 0.0; }
  double process(double x) {
    const double y = x - x1 + r * y1;
    x1 = x;
    y1 = flush(y);
    return y;
  }
};

// Multiplier-based exponential decay. set() takes the time to fall 60 dB.
struct Decay {
  double mul = 0.0;

  void set(double seconds, double sr) {
    mul = dmath::exp(-6.907755278982137 / (std::max(seconds, 1e-4) * sr));
  }
  static double multiplierFor(double seconds, double sr) {
    return dmath::exp(-6.907755278982137 / (std::max(seconds, 1e-4) * sr));
  }
};

struct TransientShaper {
  double fast = 0.0, slow = 0.0;
  double af = 0.0, as = 0.0;
  double amount = 0.0;

  void set(double sr, double amount_) {
    amount = clampd(amount_, 0.0, 1.0);
    af = dmath::exp(-1.0 / (0.0008 * sr));
    as = dmath::exp(-1.0 / (0.030 * sr));
  }
  void reset() { fast = slow = 0.0; }
  double process(double x) {
    const double a = std::fabs(x);
    fast = a + af * (fast - a);
    slow = a + as * (slow - a);
    const double d = fast - slow;
    double g = 1.0;
    if (d > 0.0 && fast > 1e-9) g = 1.0 + amount * 1.8 * clampd(d / fast, 0.0, 1.0);
    return x * g;
  }
};

// Symmetric drive. drive=0 is nearly clean, drive=1 is heavily squashed.
inline double saturate(double x, double drive) {
  const double d = clampd(drive, 0.0, 1.0);
  const double g = 1.0 + 4.0 * d;
  const double shaped = dmath::tanh(g * x) / dmath::tanh(g);
  return lerp(x, shaped, 0.45 + 0.55 * d);
}

// Soft-knee limiter at the ceiling: linear below 70% of the ceiling, then an
// asymptotic knee that never exceeds it. Shared by the offline engine and the
// realtime plugin so both buses match.
inline double softClip(double x, double ceiling) {
  const double c = std::max(ceiling, 1e-4);
  const double knee = 0.7 * c;
  const double a = std::fabs(x);
  if (a <= knee) return x;
  const double over = (a - knee) / (c - knee);
  const double y = knee + (c - knee) * dmath::tanh(over);
  return x < 0.0 ? -y : y;
}

// Equal-power pan. -1 = left, 0 = centre, +1 = right.
inline void panGains(double pan, double* left, double* right) {
  const double p = clampd(pan, -1.0, 1.0);
  const double angle = (p + 1.0) * 0.25 * dmath::kPi;
  *left = dmath::cos(angle);
  *right = dmath::sin(angle);
}

// In-place iterative radix-2 FFT. n must be a power of two.
void fft(std::vector<double>& re, std::vector<double>& im);

// polyBLEP residual for band-limited square/saw oscillators.
inline double polyBlep(double t, double dt) {
  if (t < dt) {
    t /= dt;
    return t + t - t * t - 1.0;
  }
  if (t > 1.0 - dt) {
    t = (t - 1.0) / dt;
    return t * t + t + t + 1.0;
  }
  return 0.0;
}

}  // namespace drum
