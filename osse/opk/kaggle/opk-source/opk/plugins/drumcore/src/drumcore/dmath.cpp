#include "drum/dmath.h"

#include <cmath>
#include <cstring>

namespace drum::dmath {
namespace {

constexpr double kLn2Hi = 6.93147180369123816490e-01;
constexpr double kLn2Lo = 1.90821492927058770002e-10;
constexpr double kInvLn2 = 1.44269504088896338700e+00;
constexpr double kPio2 = 1.57079632679489661923132169163975144;
constexpr double kInvTwoPi = 0.15915494309189533576888376337251;
constexpr double kInf = std::numeric_limits<double>::infinity();
constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

// Exact 2^k for integer k, built from the IEEE exponent field.
double pow2i(int k) {
  if (k < -1074) return 0.0;
  if (k < -1022) return pow2i(k + 1000) * 9.33263618503218878990e-302;  // 2^-1000
  const uint64_t bits = static_cast<uint64_t>(k + 1023) << 52;
  double d = 0.0;
  std::memcpy(&d, &bits, sizeof d);
  return d;
}

inline double sin_small(double a) {
  const double a2 = a * a;
  return a * (1.0 +
              a2 * (-1.0 / 6.0 +
                    a2 * (1.0 / 120.0 +
                          a2 * (-1.0 / 5040.0 +
                                a2 * (1.0 / 362880.0 +
                                      a2 * (-1.0 / 39916800.0 +
                                            a2 * (1.0 / 6227020800.0 +
                                                  a2 * (-1.0 / 1307674368000.0 +
                                                        a2 * (1.0 / 355687428096000.0)))))))));
}

inline double cos_small(double a) {
  const double a2 = a * a;
  return 1.0 +
         a2 * (-0.5 +
               a2 * (1.0 / 24.0 +
                     a2 * (-1.0 / 720.0 +
                           a2 * (1.0 / 40320.0 +
                                 a2 * (-1.0 / 3628800.0 +
                                       a2 * (1.0 / 479001600.0 +
                                             a2 * (-1.0 / 87178291200.0 +
                                                   a2 * (1.0 / 20922789888000.0))))))));
}

}  // namespace

double exp(double x) {
  if (x != x) return x;
  if (x < -745.2) return 0.0;
  if (x > 709.78) return std::numeric_limits<double>::max();

  const double kd = std::floor(x * kInvLn2 + 0.5);
  const double r = (x - kd * kLn2Hi) - kd * kLn2Lo;

  // e^r = 1 + r*(1 + r/2*(1 + r/3*(...))) for |r| <= 0.347
  double p = 1.0;
  for (int n = 14; n >= 1; --n) p = 1.0 + (r / static_cast<double>(n)) * p;
  return p * pow2i(static_cast<int>(kd));
}

double log(double x) {
  if (x != x) return x;
  if (x <= 0.0) return x == 0.0 ? -kInf : kNaN;
  if (x == kInf) return x;

  uint64_t bits = 0;
  std::memcpy(&bits, &x, sizeof bits);
  int e = static_cast<int>((bits >> 52) & 0x7ffULL) - 1023;
  double m = 0.0;

  if (e == -1023) {  // subnormal
    const double scaled = x * 18014398509481984.0;  // 2^54
    std::memcpy(&bits, &scaled, sizeof bits);
    e = static_cast<int>((bits >> 52) & 0x7ffULL) - 1023 - 54;
    bits = (bits & 0x000fffffffffffffULL) | 0x3ff0000000000000ULL;
    std::memcpy(&m, &bits, sizeof m);
  } else {
    bits = (bits & 0x000fffffffffffffULL) | 0x3ff0000000000000ULL;
    std::memcpy(&m, &bits, sizeof m);  // [1,2)
  }

  if (m > 1.4142135623730951) {  // keep |s| <= 0.1716
    m *= 0.5;
    e += 1;
  }

  const double s = (m - 1.0) / (m + 1.0);
  const double s2 = s * s;
  const double sum =
      s * (1.0 +
           s2 * (1.0 / 3.0 +
                 s2 * (1.0 / 5.0 +
                       s2 * (1.0 / 7.0 +
                             s2 * (1.0 / 9.0 +
                                   s2 * (1.0 / 11.0 +
                                         s2 * (1.0 / 13.0 +
                                               s2 * (1.0 / 15.0 +
                                                     s2 * (1.0 / 17.0 + s2 * (1.0 / 19.0))))))))));
  return 2.0 * sum + static_cast<double>(e) * kLn2;
}

double log10(double x) { return log(x) * 0.434294481903251827651128918916605082; }

double pow(double a, double b) {
  if (a > 0.0) return exp(b * log(a));
  if (a == 0.0) {
    if (b > 0.0) return 0.0;
    if (b == 0.0) return 1.0;
    return kInf;
  }
  return kNaN;
}

double sin_turn(double turns) {
  if (turns != turns) return turns;
  const double t = turns - std::floor(turns);  // [0,1)
  const double u = t * 4.0;                    // [0,4)
  const double qd = std::floor(u + 0.5);       // nearest quadrant
  const double r = u - qd;                     // [-0.5,0.5]
  const int q = static_cast<int>(qd) & 3;
  const double a = r * kPio2;                  // [-pi/4,pi/4]
  const double s = sin_small(a);
  const double c = cos_small(a);
  switch (q) {
    case 0: return s;
    case 1: return c;
    case 2: return -s;
    default: return -c;
  }
}

double cos_turn(double turns) {
  if (turns != turns) return turns;
  const double t = turns - std::floor(turns);
  const double u = t * 4.0;
  const double qd = std::floor(u + 0.5);
  const double r = u - qd;
  const int q = static_cast<int>(qd) & 3;
  const double a = r * kPio2;
  const double s = sin_small(a);
  const double c = cos_small(a);
  switch (q) {
    case 0: return c;
    case 1: return -s;
    case 2: return -c;
    default: return s;
  }
}

double sin(double x) { return sin_turn(x * kInvTwoPi); }

double cos(double x) { return cos_turn(x * kInvTwoPi); }

double tan(double x) {
  const double c = cos(x);
  return sin(x) / c;
}

double tanh(double x) {
  if (x != x) return x;
  if (x > 20.0) return 1.0;
  if (x < -20.0) return -1.0;
  const double e = exp(2.0 * x);
  return (e - 1.0) / (e + 1.0);
}

}  // namespace drum::dmath
