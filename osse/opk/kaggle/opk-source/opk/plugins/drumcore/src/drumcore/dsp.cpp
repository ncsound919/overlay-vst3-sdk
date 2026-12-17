#include "drum/dsp.h"

#include <utility>

namespace drum {

void fft(std::vector<double>& re, std::vector<double>& im) {
  const int n = static_cast<int>(re.size());
  if (n < 2 || static_cast<int>(im.size()) != n) return;

  for (int i = 1, j = 0; i < n; ++i) {
    int bit = n >> 1;
    for (; j & bit; bit >>= 1) j ^= bit;
    j ^= bit;
    if (i < j) {
      std::swap(re[static_cast<std::size_t>(i)], re[static_cast<std::size_t>(j)]);
      std::swap(im[static_cast<std::size_t>(i)], im[static_cast<std::size_t>(j)]);
    }
  }

  std::vector<double> wr(static_cast<std::size_t>(n / 2));
  std::vector<double> wi(static_cast<std::size_t>(n / 2));
  for (int k = 0; k < n / 2; ++k) {
    const double turns = -static_cast<double>(k) / static_cast<double>(n);
    wr[static_cast<std::size_t>(k)] = dmath::cos_turn(turns);
    wi[static_cast<std::size_t>(k)] = dmath::sin_turn(turns);
  }

  for (int len = 2; len <= n; len <<= 1) {
    const int half = len / 2;
    const int step = n / len;
    for (int i = 0; i < n; i += len) {
      for (int j = 0; j < half; ++j) {
        const std::size_t tw = static_cast<std::size_t>(j * step);
        const double cr = wr[tw];
        const double ci = wi[tw];
        const std::size_t a = static_cast<std::size_t>(i + j);
        const std::size_t b = a + static_cast<std::size_t>(half);
        const double xr = re[b] * cr - im[b] * ci;
        const double xi = re[b] * ci + im[b] * cr;
        re[b] = re[a] - xr;
        im[b] = im[a] - xi;
        re[a] += xr;
        im[a] += xi;
      }
    }
  }
}

}  // namespace drum
