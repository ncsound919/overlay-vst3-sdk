#pragma once

// Immutable decoded sample, key-zone map and band-limited reader. Ported from
// the JUCE plugin's SampleSource.h with juce::AudioBuffer replaced by the
// framework-free rompler::AudioBuffer; the mipmap reader is unchanged.
//
// Owned by shared_ptr and published to the audio thread by the processor.
// Decoded and mipmapped on the message thread only.
//
// enable_shared_from_this lets a voice grab its own owning reference from a
// bare atomic pointer the processor publishes, without the audio thread ever
// touching std::atomic_load(&shared_ptr) (a global spinlock on MSVC).

#include <memory>
#include <string>
#include <vector>

#include "AudioBuffer.h"

namespace romp {

struct SampleSource : public std::enable_shared_from_this<SampleSource> {
    AudioBuffer buffer;
    double sampleRate = 44100.0;
    std::string name;
    std::string sourcePath;
    int rootNote = 60;
    bool rootExplicit = false; // true when the filename carried the note

    // Band-limited decimations of `buffer`: mipLevels[k-1] is decimated by
    // 2^k and lowpassed to half the bandwidth of the previous level. Level 0
    // is `buffer` itself. Used to avoid aliasing when transposing upward.
    std::vector<AudioBuffer> mipLevels;

    int numSamples() const noexcept { return buffer.getNumSamples(); }
    int numChannels() const noexcept { return buffer.getNumChannels(); }
    int numLevels() const noexcept { return 1 + static_cast<int>(mipLevels.size()); }

    const AudioBuffer& levelBuffer(int level) const noexcept {
        if (level <= 0 || level > static_cast<int>(mipLevels.size())) return buffer;
        return mipLevels[static_cast<std::size_t>(level - 1)];
    }
};

using SampleSourcePtr = std::shared_ptr<const SampleSource>;

// Immutable snapshot of the decoded sample folder, used for generative
// per-note variation. Published to voices the same way as an individual
// SampleSource (atomic raw pointer, pinned on the message thread).
struct KeyZone {
    SampleSourcePtr source;
    int low = 0;
    int high = 127;
    int root = 60;
};

struct SamplePoolView : public std::enable_shared_from_this<SamplePoolView> {
    std::vector<SampleSourcePtr> sources;
    // Non-empty when the folder was auto-analysed into a multisample map.
    std::vector<KeyZone> zones;
    bool autoMapped = false;
};

using SamplePoolPtr = std::shared_ptr<const SamplePoolView>;

// Builds band-limited mip levels for `source` in place, up to maxExtraLevels
// beyond the original. Cheap levels are skipped for very long files.
void buildMipmaps(SampleSource& source, int maxExtraLevels = 5);

// Random-access, band-limited sample reader over a SampleSource. `position`
// is always in original-sample coordinates. `readRate` is the ACTUAL number
// of source frames consumed per output frame
// (noteRatio * sourceSampleRate / hostSampleRate), which is what determines
// the required band limit -- using only the note ratio aliases whenever the
// sample rate differs from the host's.
struct SampleReader {
    static float read(const SampleSource& source, int channel, double position,
                      double readRate) noexcept;

    // Level index needed to keep content below the output Nyquist for an
    // actual read rate. Alias-free by construction (ceils).
    static int levelForRate(double readRate) noexcept;
};

} // namespace romp
