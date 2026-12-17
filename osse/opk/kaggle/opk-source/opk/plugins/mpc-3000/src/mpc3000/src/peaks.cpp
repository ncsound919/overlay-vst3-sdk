#include "mpc3000/peaks.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace mpc3000 {
namespace {

void put16(std::vector<uint8_t>& out, size_t at, uint16_t v) {
  out[at] = uint8_t(v & 0xFFu);
  out[at + 1] = uint8_t((v >> 8) & 0xFFu);
}

void put32(std::vector<uint8_t>& out, size_t at, uint32_t v) {
  out[at] = uint8_t(v & 0xFFu);
  out[at + 1] = uint8_t((v >> 8) & 0xFFu);
  out[at + 2] = uint8_t((v >> 16) & 0xFFu);
  out[at + 3] = uint8_t((v >> 24) & 0xFFu);
}

int16_t toI16(float v) {
  if (!std::isfinite(v)) return 0;
  const long s = std::lrint(double(std::clamp(v, -1.0f, 1.0f)) * 32767.0);
  return int16_t(std::clamp<long>(s, -32768, 32767));
}

} // namespace

std::vector<uint8_t> buildPeakPayload(const DecodedAudio& audio, int level,
                                      uint32_t targetBuckets) {
  const uint32_t channels = audio.channels;
  const uint64_t frames = audio.frames;
  if (channels == 0 || frames == 0 || audio.samples.empty()) return {};

  if (targetBuckets == 0) targetBuckets = 8192;
  uint64_t buckets = std::min<uint64_t>(uint64_t(targetBuckets), frames);
  if (level > 0) buckets = std::max<uint64_t>(1, buckets >> std::min(level, 31));
  if (buckets == 0) buckets = 1;

  const uint32_t bucketCount = uint32_t(buckets);
  const size_t values = size_t(bucketCount) * channels;
  std::vector<uint8_t> out(16 + values * 3 * 2, 0);

  out[0] = 'M'; out[1] = 'P'; out[2] = 'K'; out[3] = 'P';
  put16(out, 4, 1);                             // version
  put16(out, 6, uint16_t(std::clamp(level, 0, 0xFFFF)));
  put32(out, 8, bucketCount);
  out[12] = uint8_t(channels);
  out[13] = 0;
  put16(out, 14, 0);

  size_t w = 16;
  for (uint32_t b = 0; b < bucketCount; ++b) {
    const uint64_t start = (uint64_t(b) * frames) / bucketCount;
    uint64_t end = (uint64_t(b + 1) * frames) / bucketCount;
    if (end <= start) end = start + 1;
    if (end > frames) end = frames;

    for (uint32_t ch = 0; ch < channels; ++ch) {
      float lo = 0.0f, hi = 0.0f;
      double sumSq = 0.0;
      uint64_t n = 0;
      bool first = true;
      for (uint64_t f = start; f < end; ++f) {
        const size_t idx = size_t(f) * channels + ch;
        if (idx >= audio.samples.size()) break;
        const float v = std::clamp(audio.samples[idx], -1.0f, 1.0f);
        if (first) { lo = hi = v; first = false; }
        else { lo = std::min(lo, v); hi = std::max(hi, v); }
        sumSq += double(v) * double(v);
        ++n;
      }
      const float rms = n ? float(std::sqrt(sumSq / double(n))) : 0.0f;
      put16(out, w, uint16_t(toI16(lo))); w += 2;
      put16(out, w, uint16_t(toI16(hi))); w += 2;
      put16(out, w, uint16_t(toI16(rms))); w += 2;
    }
  }
  return out;
}

} // namespace mpc3000
