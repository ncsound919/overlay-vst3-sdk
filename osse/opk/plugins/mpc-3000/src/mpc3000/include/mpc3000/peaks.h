#pragma once

#include "mpc3000/wav_reader.h"

#include <cstdint>
#include <vector>

namespace mpc3000 {

// Builds the MPKP binary payload consumed by ui/src/lib/peaks.ts:
//   0   'M','P','K','P'
//   4   u16 version (1)
//   6   u16 level
//   8   u32 bucketCount
//   12  u8  channels
//   13  u8  flags (0)
//   14  u16 reserved (0)
//   16  Int16[bucketCount * channels * 3] (min, max, rms interleaved)
//
// `targetBuckets` is the level-0 bucket count (UI asks for 8192). Higher
// levels halve it, so the renderer can pick roughly one bucket per pixel.
std::vector<uint8_t> buildPeakPayload(const DecodedAudio& audio, int level,
                                      uint32_t targetBuckets = 8192);

} // namespace mpc3000
