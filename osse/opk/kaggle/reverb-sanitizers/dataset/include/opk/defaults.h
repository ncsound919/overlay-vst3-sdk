#pragma once

namespace opk {

// Fallbacks used when a host has not supplied a value yet. Real processing
// always uses the values from PrepareContext / ProcessContext.
inline constexpr double kDefaultSampleRate = 44100.0;
inline constexpr int kDefaultBlockSize = 512;

} // namespace opk
