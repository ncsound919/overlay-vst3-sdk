#pragma once
#include "../Compat.h"
#include <vector>

namespace overlay80::wt {

// Single-cycle wavetable family with per-octave band-limited mipmaps.
//
// UI contract (src/components/pages/QuadSynthGrid.tsx, SYNTH B "Athena"):
//   - 64 frames per table (PPG-style ROM; the UI shows frame #01..#64)
//   - subOrIndex 0..100 maps to the frame position
//   - shapeOrFold 0..100 maps to phase warp (< 50) and wave folding (> 50)
//
// Mip level m contains only harmonics up to getHarmonicLimit(m), so playback
// never aliases as long as harmonicLimit(m) * phaseIncrement <= 0.5.
//
// Every mip keeps the same harmonic amplitude: buildFromFullSpectra compensates
// the 1 / size scaling of JUCE's inverse FFT, so a note does not get louder
// when the oscillator moves to a smaller mip.
//
// Tables are immutable once built: build them on the message thread and hand
// a pointer to the audio thread.

struct Harmonic
{
    int number = 1;        // 1-based harmonic index
    float amplitude = 0.0f;
    float phase = 0.0f;     // radians
};

using FrameHarmonics = std::vector<Harmonic>;

struct MipMeta
{
    int size = 0;          // samples per cycle (power of two, includes mip 0)
    int harmonicLimit = 0; // highest harmonic present in this mip
};

// Rounds every sample onto the grid of a signed `bits`-bit converter.
// Used to model 8-bit wave ROMs (PPG Wave 2.x / Microwave).
void quantizeToBits (std::vector<float>& samples, int bits);

class Wavetable
{
public:
    Wavetable() = default;

    // Build from explicit harmonic content per frame (additive spectrum).
    void fromHarmonics (const std::vector<FrameHarmonics>& framesIn,
                        int tableSize = 2048,
                        int numMips = 11);

    // Build from single-cycle frames. Power-of-two frame lengths are resampled
    // onto the table's harmonic grid exactly (e.g. a 128-sample PPG wave into a
    // 2048-sample table); other lengths are zero-padded. Each frame is peak
    // normalised, so relative frame loudness is intentionally discarded.
    void fromFrames (const std::vector<std::vector<float>>& framesIn,
                     int tableSize = 2048,
                     int numMips = 11);

    void clear();

    bool isEmpty() const noexcept { return frames.empty(); }
    int getNumFrames() const noexcept { return (int) frames.size(); }
    int getNumMips() const noexcept { return (int) mipMeta.size(); }
    int getMipSize (int mip) const noexcept;
    int getHarmonicLimit (int mip) const noexcept;

    // phase01 is wrapped into [0, 1). frame/mip are clamped into range.
    float getSample (int frame, int mip, float phase01) const noexcept;

    // Linear crossfade between two frames (frameFrac 0 => frameA).
    float getSampleLinear (int frameA, int frameB, float frameFrac,
                           int mip, float phase01) const noexcept;

private:
    struct Mip { std::vector<float> samples; };
    struct Frame { std::vector<Mip> mips; };

    // fullSpectra: interleaved complex spectra (2 * tableSize floats each),
    // matching juce::dsp::FFT's real-only layout.
    void buildFromFullSpectra (const std::vector<std::vector<float>>& fullSpectra,
                               int tableSize, int numMips);

    float sampleMip (int frame, int mip, float phase01) const noexcept;

    std::vector<Frame> frames;
    std::vector<MipMeta> mipMeta;
};

} // namespace overlay80::wt
