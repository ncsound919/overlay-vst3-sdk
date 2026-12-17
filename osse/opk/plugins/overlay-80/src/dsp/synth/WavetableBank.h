#pragma once

#include "Wavetable.h"
#include <array>
#include <optional>

namespace overlay80::wt {

// Mirrors the PPG wavetable ROM selector in the UI
// (src/components/pages/QuadSynthGrid.tsx: wtBank ANLG / FORM / GLAS / DIGI).
enum class WavetableBankId { Analog, Formant, Glass, Digital };

juce::String bankToString (WavetableBankId id);
std::optional<WavetableBankId> bankFromString (const juce::String& s);

// Hardware facts this defaults to (PPG Wave 2 / 2.2 / 2.3 and Waldorf Microwave):
//   - 64 waves per wavetable
//   - 128 samples per wave, 8-bit resolution, created by additive synthesis
//   - oscillator interpolates between adjacent waves while scanning
//   - no band-limiting on the original hardware (it aliases), 2 oscillators per voice
// See README_JUCE_SECTORS.md for sources.
struct WavetableBankOptions
{
    int frameCount = 64;
    int tableSize = 2048;
    int numMips = 11;

    // Render the ROM at hardware geometry/bit depth, then build mipmaps from it.
    bool ppgRom = true;
    int ppgWaveSamples = 128; // PPG Wave 2.x wave length
    int ppgWaveBits = 8;     // PPG Wave 2.x wave resolution
};

class WavetableBank
{
public:
    static constexpr int kFrameCount = 64;   // matches the UI frame counter #01..#64
    static constexpr int kTableSize  = 2048;
    static constexpr int kNumMips    = 11;

    WavetableBank() = default;

    // Heavy: builds four mipmapped tables. Call from the message thread or the
    // processor constructor - never from the audio callback.
    void build (const WavetableBankOptions& options = {});

    bool isBuilt() const noexcept { return built; }

    // Returns an empty table until build() has run; oscillators handle empty
    // tables by outputting silence.
    const Wavetable& get (WavetableBankId id) const noexcept;

private:
    std::array<Wavetable, 4> tables;
    bool built = false;
};

} // namespace overlay80::wt
