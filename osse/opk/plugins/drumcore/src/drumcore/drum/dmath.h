// drum/dmath.h - deterministic math for the audio path.
//
// The engine promises "same seed on the same machine -> identical render",
// and aims for identical output across compilers. libm functions (sin, exp,
// tanh, ...) are not bit-identical between runtimes, so the DSP never calls
// them. Everything here is built from IEEE-754 add/sub/mul/div on doubles,
// which are exactly specified, plus bit-level exponent construction.
//
// Accuracy: exp/log/sin/cos are good to ~1e-16 relative, tanh to ~1e-15.
// That is far below the 24-bit noise floor of the renderer.
#pragma once

#include <cstdint>
#include <limits>

namespace drum::dmath {

inline constexpr double kPi = 3.14159265358979323846264338327950288;
inline constexpr double kTwoPi = 6.28318530717958647692528676655900577;
inline constexpr double kHalfPi = 1.57079632679489661923132169163975144;
inline constexpr double kLn2 = 0.693147180559945309417232121458176568;
inline constexpr double kLn10 = 2.30258509299404568401799145468436421;

double exp(double x);
double log(double x);
double log10(double x);
double pow(double a, double b);
double sin(double x);
double cos(double x);
double tan(double x);
double tanh(double x);

// Sine/cosine of a phase expressed in turns (1.0 == one full cycle).
// This is the oscillator primitive: no 2*pi constant is needed and phase
// reduction stays exact for the [0,1) phases the engine keeps.
double sin_turn(double turns);
double cos_turn(double turns);

inline double db_to_gain(double db) { return exp(db * 0.11512925464970228420089957273421821); }
inline double gain_to_db(double g) { return g > 0.0 ? 20.0 * log10(g) : -std::numeric_limits<double>::infinity(); }

}  // namespace drum::dmath
