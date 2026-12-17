#include "WavetableBank.h"

#include <cmath>

namespace overlay80::wt {

namespace {

// Deterministic per-harmonic phase so the frames of a bank stay phase-coherent
// while morphing (avoids cancellation dips between frames).
float hashPhase (int n) noexcept
{
    const float x = std::sin ((float) n * 12.9898f) * 43758.5453f;
    return (x - std::floor (x)) * juce::MathConstants<float>::twoPi;
}

void pushHarmonic (FrameHarmonics& dst, int n, float amp)
{
    if (amp > 1.0e-5f)
        dst.push_back ({ n, amp, hashPhase (n) });
}

// ANLG: saw -> square -> triangle morph with an analog-style top roll-off.
void fillAnalog (std::vector<FrameHarmonics>& frames, int frameCount, int maxH)
{
    for (int f = 0; f < frameCount; ++f)
    {
        const float t = frameCount > 1 ? (float) f / (float) (frameCount - 1) : 0.0f;
        auto& dst = frames[(size_t) f];

        for (int n = 1; n <= maxH; ++n)
        {
            const float fn = (float) n;
            const float saw = 1.0f / fn;
            const float sq  = (n % 2 == 1) ? 1.0f / fn : 0.0f;
            const float tri = (n % 2 == 1) ? 1.0f / (fn * fn) : 0.0f;

            float amp;
            if (t < 0.5f)
            {
                const float a = t * 2.0f;
                amp = saw * (1.0f - a) + sq * a;
            }
            else
            {
                const float a = (t - 0.5f) * 2.0f;
                amp = sq * (1.0f - a) + tri * a;
            }

            amp /= 1.0f + 0.015f * fn * (1.0f - 0.7f * t);
            pushHarmonic (dst, n, amp);
        }
    }
}

// FORM: three moving formant peaks over a 1/n base - vocal/evolving.
void fillFormant (std::vector<FrameHarmonics>& frames, int frameCount, int maxH)
{
    const auto peak = [] (float x, float centre, float width)
    {
        const float d = (x - centre) / width;
        return std::exp (-d * d);
    };

    for (int f = 0; f < frameCount; ++f)
    {
        const float t = frameCount > 1 ? (float) f / (float) (frameCount - 1) : 0.0f;
        auto& dst = frames[(size_t) f];

        const float c1 = 2.0f + 14.0f * t;
        const float c2 = 7.0f + 26.0f * (1.0f - t);
        const float c3 = 15.0f + 42.0f * t;

        for (int n = 1; n <= maxH; ++n)
        {
            const float fn = (float) n;
            const float amp = (1.0f / fn) * (0.2f
                                             + 1.6f * peak (fn, c1, 2.2f)
                                             + 1.0f * peak (fn, c2, 3.5f)
                                             + 0.6f * peak (fn, c3, 6.0f));
            pushHarmonic (dst, n, amp);
        }
    }
}

// GLAS: bright bell-like partials; the spectral tilt opens as frames advance.
void fillGlass (std::vector<FrameHarmonics>& frames, int frameCount, int maxH)
{
    for (int f = 0; f < frameCount; ++f)
    {
        const float t = frameCount > 1 ? (float) f / (float) (frameCount - 1) : 0.0f;
        auto& dst = frames[(size_t) f];

        for (int n = 1; n <= maxH; ++n)
        {
            const float fn = (float) n;
            const float tilt = std::exp (-fn * (0.35f - 0.30f * t));
            const float odd = (n % 2 == 1) ? 1.0f : 0.25f;
            const float shimmer = 0.55f + 0.45f * std::cos (t * 11.0f + fn * 0.9f);
            const float amp = tilt * odd * shimmer / std::sqrt (fn);
            pushHarmonic (dst, n, amp);
        }
    }
}

// DIGI: comb-notched digital spectrum that sweeps from slow ripple to dense comb.
void fillDigital (std::vector<FrameHarmonics>& frames, int frameCount, int maxH)
{
    for (int f = 0; f < frameCount; ++f)
    {
        const float t = frameCount > 1 ? (float) f / (float) (frameCount - 1) : 0.0f;
        auto& dst = frames[(size_t) f];

        for (int n = 1; n <= maxH; ++n)
        {
            const float fn = (float) n;
            const float odd = (n % 2 == 1) ? 1.0f : 0.2f + 0.5f * t;
            const float comb = 0.5f + 0.5f * std::cos (fn * (0.15f + t * 0.85f));
            const float amp = odd * comb / std::sqrt (fn);
            pushHarmonic (dst, n, amp);
        }
    }
}

} // namespace

juce::String bankToString (WavetableBankId id)
{
    switch (id)
    {
        case WavetableBankId::Analog:  return "ANLG";
        case WavetableBankId::Formant: return "FORM";
        case WavetableBankId::Glass:   return "GLAS";
        case WavetableBankId::Digital: return "DIGI";
    }
    return "ANLG";
}

std::optional<WavetableBankId> bankFromString (const juce::String& s)
{
    if (s == "ANLG") return WavetableBankId::Analog;
    if (s == "FORM") return WavetableBankId::Formant;
    if (s == "GLAS") return WavetableBankId::Glass;
    if (s == "DIGI") return WavetableBankId::Digital;
    return std::nullopt;
}

void WavetableBank::build (const WavetableBankOptions& options)
{
    auto opt = options;
    opt.frameCount = juce::jmax (2, opt.frameCount);
    opt.tableSize = juce::jmax (64, opt.tableSize);
    opt.numMips = juce::jlimit (1, 12, opt.numMips);

    // Wave ROM lengths must be powers of two for the exact spectral
    // resampling path in Wavetable::fromFrames.
    const int srcSize = juce::jlimit (16, opt.tableSize,
                                     juce::nextPowerOfTwo (opt.ppgWaveSamples));
    const int maxH = opt.ppgRom
                       ? juce::jmin (opt.tableSize / 2 - 1, srcSize / 2 - 1)
                       : opt.tableSize / 2 - 1;

    // Renders the harmonic set either straight into the mipmapped table
    // (modern path) or through the PPG ROM stage: additively synthesised at
    // hardware wave length, peak-normalised, quantised to the hardware bit
    // depth, then band-limited into mips (hardware-accurate path).
    const auto buildOne = [&opt, srcSize] (Wavetable& target,
                                          void (*fill) (std::vector<FrameHarmonics>&, int, int),
                                          int maxHarmonic)
    {
        std::vector<FrameHarmonics> frames ((size_t) opt.frameCount);
        fill (frames, opt.frameCount, maxHarmonic);

        if (! opt.ppgRom)
        {
            target.fromHarmonics (frames, opt.tableSize, opt.numMips);
            return;
        }

        std::vector<std::vector<float>> rendered;
        rendered.reserve (frames.size());

        for (const auto& harmonics : frames)
        {
            std::vector<float> wave ((size_t) srcSize, 0.0f);

            for (const auto& h : harmonics)
            {
                if (h.number < 1 || h.number >= srcSize / 2)
                    continue;

                const float step = juce::MathConstants<float>::twoPi
                                   * (float) h.number / (float) srcSize;
                for (int i = 0; i < srcSize; ++i)
                    wave[(size_t) i] += h.amplitude * std::sin (step * (float) i + h.phase);
            }

            float peak = 0.0f;
            for (const float s : wave)
                peak = juce::jmax (peak, std::abs (s));

            if (peak > 1.0e-6f)
                for (auto& s : wave)
                    s /= peak;

            quantizeToBits (wave, opt.ppgWaveBits);
            rendered.push_back (std::move (wave));
        }

        target.fromFrames (rendered, opt.tableSize, opt.numMips);
    };

    buildOne (tables[0], fillAnalog, maxH);
    buildOne (tables[1], fillFormant, maxH);
    buildOne (tables[2], fillGlass, maxH);
    buildOne (tables[3], fillDigital, maxH);

    built = true;
}

const Wavetable& WavetableBank::get (WavetableBankId id) const noexcept
{
    switch (id)
    {
        case WavetableBankId::Analog:  return tables[0];
        case WavetableBankId::Formant: return tables[1];
        case WavetableBankId::Glass:   return tables[2];
        case WavetableBankId::Digital: return tables[3];
    }
    return tables[0];
}

} // namespace overlay80::wt
