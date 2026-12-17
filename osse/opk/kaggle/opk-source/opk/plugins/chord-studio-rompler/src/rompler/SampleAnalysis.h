#pragma once

// Recorded-pitch estimation for one-shots. Ported from the JUCE plugin's
// SampleAnalysis.h; juce::AudioBuffer/juce::File/juce::AudioFormatManager are
// replaced by the framework-free buffer and the in-tree file decoder.

#include <string>

#include "AudioBuffer.h"

namespace romp {

/** Estimates the sounding MIDI note of a one-shot.

    Uses a harmonic-product spectrum over a steady window. Returns -1 when the
    material has no clear periodicity (percussion, noise), so callers can fall
    back to a filename root or C4. The result is the *recorded* pitch, which a
    sampler needs in order to repitch from the right root.
*/
int detectRootNote(const AudioBuffer& buffer, double sampleRate);

/** Reads a short window from a file and detects its root. Message thread. */
int detectRootNoteFromFile(const std::string& path, int maxSamples = 262144);

} // namespace romp
