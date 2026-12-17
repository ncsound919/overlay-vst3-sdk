#include "Wavetable.h"
#include "../Compat.h"
#include <cmath>
#include <cstddef>

namespace overlay80::wt {

namespace {

bool isPowerOfTwo (int v) noexcept
{
    return v > 0 && (v & (v - 1)) == 0;
}

int log2Int (int v) noexcept
{
    int l = 0;
    while ((1 << l) < v)
        ++l;
    return l;
}

// Interleaved complex spectrum for one frame, conjugate-symmetric so that the
// real-only inverse transform yields a real waveform.
std::vector<float> spectrumFromHarmonics (int tableSize, const FrameHarmonics& harmonics)
{
    std::vector<float> spec ((size_t) tableSize * 2, 0.0f);
    const int maxH = tableSize / 2 - 1;

    for (const auto& h : harmonics)
    {
        if (h.number < 1 || h.number > maxH)
            continue;

        const int k = h.number;
        const float re = h.amplitude * std::cos (h.phase);
        const float im = h.amplitude * std::sin (h.phase);

        // Sum, so duplicate harmonic entries behave like additive synthesis.
        spec[(size_t) (2 * k)]     += re;
        spec[(size_t) (2 * k) + 1] += im;
        spec[(size_t) (2 * (tableSize - k))]     += re;
        spec[(size_t) (2 * (tableSize - k)) + 1] -= im;
    }

    return spec;
}

} // namespace

void Wavetable::clear()
{
    frames.clear();
    mipMeta.clear();
}

void quantizeToBits (std::vector<float>& samples, int bits)
{
    // bits < 2 has no usable signed grid (1 bit would divide by zero).
    if (bits < 2 || bits >= 24)
        return;

    const float levels = (float) ((1 << (bits - 1)) - 1);
    for (auto& s : samples)
        s = std::round (juce::jlimit (-1.0f, 1.0f, s) * levels) / levels;
}

int Wavetable::getMipSize (int mip) const noexcept
{
    if (mipMeta.empty())
        return 0;
    return mipMeta[(size_t) juce::jlimit (0, (int) mipMeta.size() - 1, mip)].size;
}

int Wavetable::getHarmonicLimit (int mip) const noexcept
{
    if (mipMeta.empty())
        return 0;
    return mipMeta[(size_t) juce::jlimit (0, (int) mipMeta.size() - 1, mip)].harmonicLimit;
}

void Wavetable::fromHarmonics (const std::vector<FrameHarmonics>& framesIn,
                               int tableSize,
                               int numMips)
{
    if (! isPowerOfTwo (tableSize) || tableSize < 64)
    {
        jassertfalse; // tableSize must be a power of two >= 64
        return;
    }

    std::vector<std::vector<float>> spectra;
    spectra.reserve (framesIn.size());
    for (const auto& f : framesIn)
        spectra.push_back (spectrumFromHarmonics (tableSize, f));

    buildFromFullSpectra (spectra, tableSize, numMips);
}

void Wavetable::fromFrames (const std::vector<std::vector<float>>& framesIn,
                            int tableSize,
                            int numMips)
{
    if (! isPowerOfTwo (tableSize) || tableSize < 64)
    {
        jassertfalse; // tableSize must be a power of two >= 64
        return;
    }

    std::vector<std::vector<float>> spectra;
    spectra.reserve (framesIn.size());

    for (const auto& f : framesIn)
    {
        const int n = (int) f.size();
        std::vector<float> spec ((size_t) tableSize * 2, 0.0f);

        if (n >= 8 && isPowerOfTwo (n))
        {
            // Single-cycle data: remap the frame's own DFT bins onto the
            // table's harmonic grid (ideal band-limited resampling). This is
            // what makes e.g. a 128-sample PPG wave play as a 2048-sample
            // table instead of as a short burst followed by silence.
            std::vector<float> src ((size_t) n * 2, 0.0f);
            for (int i = 0; i < n; ++i)
                src[(size_t) i] = f[(size_t) i];

            juce::dsp::FFT srcFft (log2Int (n));
            srcFft.performRealOnlyForwardTransform (src.data(), false);

            const int maxKeep = juce::jmin (n / 2 - 1, tableSize / 2 - 1);
            for (int k = 1; k <= maxKeep; ++k)
            {
                const float re = src[(size_t) (2 * k)];
                const float im = src[(size_t) (2 * k) + 1];

                spec[(size_t) (2 * k)]     = re;
                spec[(size_t) (2 * k) + 1] = im;

                const int neg = tableSize - k;
                spec[(size_t) (2 * neg)]     = re;
                spec[(size_t) (2 * neg) + 1] = -im;
            }
        }
        else
        {
            // Fallback for odd sizes: zero-pad and analyse as-is.
            const int copyN = juce::jmin (n, tableSize);
            for (int i = 0; i < copyN; ++i)
                spec[(size_t) i] = f[(size_t) i];

            juce::dsp::FFT fft (log2Int (tableSize));
            fft.performRealOnlyForwardTransform (spec.data(), false);
        }

        spectra.push_back (std::move (spec));
    }

    buildFromFullSpectra (spectra, tableSize, numMips);
}

void Wavetable::buildFromFullSpectra (const std::vector<std::vector<float>>& fullSpectra,
                                      int tableSize,
                                      int numMips)
{
    clear();

    if (fullSpectra.empty() || ! isPowerOfTwo (tableSize) || tableSize < 64)
        return;

    numMips = juce::jlimit (1, 12, numMips);

    const int baseLimit = juce::jmax (1, tableSize / 2 - 1);

    mipMeta.resize ((size_t) numMips);
    for (int m = 0; m < numMips; ++m)
    {
        mipMeta[(size_t) m].harmonicLimit = juce::jmax (1, baseLimit >> m);
        // Halving the size per mip keeps memory ~2x the base table and keeps
        // every mip's harmonic limit below its own Nyquist.
        mipMeta[(size_t) m].size = juce::jmax (64, tableSize >> m);
    }

    frames.resize (fullSpectra.size());

    for (size_t f = 0; f < fullSpectra.size(); ++f)
    {
        const auto& full = fullSpectra[f];
        jassert ((int) full.size() == tableSize * 2);

        auto& frame = frames[f];
        frame.mips.resize ((size_t) numMips);

        for (int m = 0; m < numMips; ++m)
        {
            const int size = mipMeta[(size_t) m].size;
            const int hLimit = juce::jmin (mipMeta[(size_t) m].harmonicLimit, size / 2 - 1);

            std::vector<float> spec ((size_t) size * 2, 0.0f);

            // DC is intentionally dropped: oscillators should stay centred.
            for (int k = 1; k <= hLimit; ++k)
            {
                const float re = full[(size_t) (2 * k)];
                const float im = full[(size_t) (2 * k) + 1];

                spec[(size_t) (2 * k)]     = re;
                spec[(size_t) (2 * k) + 1] = im;

                const int neg = size - k;
                spec[(size_t) (2 * neg)]     = re;
                spec[(size_t) (2 * neg) + 1] = -im;
            }

            juce::dsp::FFT fft (log2Int (size));
            fft.performRealOnlyInverseTransform (spec.data());

            auto& mip = frame.mips[(size_t) m];
            mip.samples.assign (spec.begin(), spec.begin() + (std::ptrdiff_t) size);

            // juce::dsp::FFT scales the real inverse transform by 1 / size, so
            // a mip with half the samples comes out 6 dB louder. Rescale to the
            // base table size so a harmonic keeps the same amplitude in every
            // mip (otherwise high notes are up to 30 dB too loud).
            const float mipGain = (float) size / (float) tableSize;
            for (auto& s : mip.samples)
                s *= mipGain;
        }
        // Normalise the whole frame from mip 0 so level does not jump when the
        // oscillator crosses a mip boundary.
        float peak = 0.0f;
        for (const float s : frame.mips[0].samples)
            peak = juce::jmax (peak, std::abs (s));

        if (peak > 1.0e-6f)
        {
            const float scale = 1.0f / peak;
            for (auto& mip : frame.mips)
                for (auto& s : mip.samples)
                    s *= scale;
        }
    }
}

float Wavetable::sampleMip (int frame, int mip, float phase01) const noexcept
{
    const auto& mipData = frames[(size_t) frame].mips[(size_t) mip];
    const int size = mipMeta[(size_t) mip].size;
    const int mask = size - 1;

    // Wrap defensively: negative or >= 1 phases must interpolate across the
    // table boundary, not clamp to sample 0.
    const float wrapped = phase01 - std::floor (phase01);
    const float pos = wrapped * (float) size;
    const int i0 = ((int) pos) & mask;
    const float frac = pos - std::floor (pos);
    const int i1 = (i0 + 1) & mask;

    const float* d = mipData.samples.data();
    return d[i0] + frac * (d[i1] - d[i0]);
}

float Wavetable::getSample (int frame, int mip, float phase01) const noexcept
{
    if (frames.empty() || mipMeta.empty())
        return 0.0f;

    frame = juce::jlimit (0, (int) frames.size() - 1, frame);
    mip = juce::jlimit (0, (int) mipMeta.size() - 1, mip);
    return sampleMip (frame, mip, phase01);
}

float Wavetable::getSampleLinear (int frameA, int frameB, float frameFrac,
                                  int mip, float phase01) const noexcept
{
    if (frames.empty() || mipMeta.empty())
        return 0.0f;

    frameA = juce::jlimit (0, (int) frames.size() - 1, frameA);
    frameB = juce::jlimit (0, (int) frames.size() - 1, frameB);
    mip = juce::jlimit (0, (int) mipMeta.size() - 1, mip);

    const float a = sampleMip (frameA, mip, phase01);
    if (frameA == frameB || frameFrac <= 0.0f)
        return a;

    const float b = sampleMip (frameB, mip, phase01);
    return a + juce::jlimit (0.0f, 1.0f, frameFrac) * (b - a);
}

} // namespace overlay80::wt
