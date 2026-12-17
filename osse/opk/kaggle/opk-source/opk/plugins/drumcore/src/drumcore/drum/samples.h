// drum/samples.h - imported one-shot WAVs, cached and shaped for layering.
//
// A SampleCache owns decoded mono audio. renderSampleLayer() turns one
// SampleLayer into a buffer at the engine rate: pitch (resampling), source
// offset, reverse, forced decay, tone tilt, drive and transient shaping. The
// file on disk is never touched.
#pragma once

#include <map>
#include <string>
#include <vector>

#include "drum/spec.h"

namespace drum {

class SampleCache {
 public:
  struct Asset {
    std::string path;
    std::vector<double> mono;
    double sample_rate = 48000.0;
  };

  // Relative layer paths resolve against root. root itself is not required to
  // exist until a sample is loaded, so synth-only patches stay usable. A cache
  // belongs to one render thread (each Engine owns one); it is not synchronized.
  explicit SampleCache(std::string root = ".");

  const Asset& load(const std::string& path) const;
  std::string resolve(const std::string& path) const;
  const std::string& root() const { return root_; }

 private:
  std::string root_;
  mutable std::map<std::string, Asset> assets_;

};

// Renders one layer at target_sample_rate, peak-normalized to 1.0 so layer
// gain is predictable across arbitrary source files. Throws std::runtime_error
// when the WAV cannot be read or the configured layer produces no audio
// (silent, one frame, offset past the end, fully filtered). A configured layer
// is never silently skipped.
std::vector<double> renderSampleLayer(const SampleCache::Asset& asset, const SampleLayer& layer,
                                      double target_sample_rate);

}  // namespace drum
