// drum/voices.h - offline one-shot renderers.
//
// Every renderer returns a mono buffer, peak-normalized to 1.0, with the
// velocity baked into the timbre (shorter decays, quieter clicks) rather than
// the level. The Engine applies velocity level and gain. Rendering the same
// patch + seed + velocity always produces the same samples.
#pragma once

#include <cstdint>
#include <vector>

#include "drum/rng.h"
#include "drum/spec.h"

namespace drum {

class SampleCache;

std::vector<double> renderKick(const KickParams& params, double sample_rate, double velocity, Rng& rng);
std::vector<double> renderSnare(const SnareParams& params, double sample_rate, double velocity, Rng& rng);
std::vector<double> renderClap(const ClapParams& params, double sample_rate, double velocity, Rng& rng);
std::vector<double> renderHat(const HatParams& params, double sample_rate, double velocity, Rng& rng);
std::vector<double> renderTom(const TomParams& params, double sample_rate, double velocity, Rng& rng);

// Dispatches to the right synth renderer with a stream derived from
// patch.seed, the voice id and the hit salt. When the patch has sample layers
// for the voice, they are rendered through `samples`, mixed with the synth
// layer and the blend is peak-normalized. With no sample layers the synth
// buffer is returned untouched (existing renders stay bit-identical).
std::vector<double> renderVoice(VoiceId voice, const Patch& patch, double sample_rate,
                                double velocity = 1.0, uint64_t salt = 0,
                                const SampleCache* samples = nullptr);

// Parameter gain and pan for a voice.
double voiceGainDb(const Patch& patch, VoiceId voice);
double voicePan(const Patch& patch, VoiceId voice);

}  // namespace drum
