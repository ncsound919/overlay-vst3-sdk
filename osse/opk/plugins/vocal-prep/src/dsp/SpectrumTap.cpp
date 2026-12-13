#include "SpectrumTap.h"

#include <algorithm>

namespace vocalprep
{

SpectrumTap::SpectrumTap ()
{
    bitRev_.resize ((size_t) kFftSize);
    for (int i = 0; i < kFftSize; ++i)
    {
        int x = i, r = 0;
        for (int b = 0; b < kFftOrder; ++b)
        {
            r = (r << 1) | (x & 1);
            x >>= 1;
        }
        bitRev_[(size_t) i] = r;
    }

    prepare (48000.0);
}

void SpectrumTap::prepare (double sampleRate) noexcept
{
    sr_ = sampleRate > 0.0 ? sampleRate : 48000.0;

    for (int i = 0; i < kFftSize; ++i)
        window_[(size_t) i] = 0.5f * (1.0f - std::cos (2.0f * kPi * (float) i / (float) kFftSize));

    // Twiddle factors, computed once: exp(-2*pi*i*k / N). The FFT stages
    // index this table with a stride instead of calling sin/cos per butterfly.
    for (int k = 0; k < kFftSize / 2; ++k)
    {
        const float angle    = -2.0f * kPi * (float) k / (float) kFftSize;
        twiddle_[(size_t) k] = std::complex<float> (std::cos (angle), std::sin (angle));
    }

    const double hi = std::min (18000.0, sr_ * 0.45);
    for (int b = 0; b < kNumBands; ++b)
    {
        const double f0 = 30.0 * std::pow (hi / 30.0, (double) b / (double) kNumBands);
        const double f1 = 30.0 * std::pow (hi / 30.0, (double) (b + 1) / (double) kNumBands);

        int s = (int) std::floor (f0 * (double) kFftSize / sr_);
        int e = (int) std::ceil (f1 * (double) kFftSize / sr_);

        s = std::max (1, std::min (kFftSize / 2 - 1, s));
        e = std::max (s + 1, std::min (kFftSize / 2, e));

        bandStart_[b] = s;
        bandEnd_[b]   = e;
    }

    fill_ = 0;
    std::fill (buffer_, buffer_ + kFftSize, 0.0f);
    for (auto& v : bands_)
        v.store (-90.0f);
    for (auto& v : floor_)
        v.store (-90.0f);
}

void SpectrumTap::process (const float* mono, int n) noexcept
{
    while (n > 0)
    {
        const int take = std::min (n, kFftSize - fill_);
        std::copy (mono, mono + take, buffer_ + fill_);
        fill_ += take;
        mono += take;
        n -= take;

        if (fill_ >= kFftSize)
        {
            analyse ();
            fill_ = 0;
        }
    }
}

void SpectrumTap::analyse () noexcept
{
    for (int i = 0; i < kFftSize; ++i)
        spectrum_[(size_t) i] = std::complex<float> (buffer_[(size_t) i] * window_[(size_t) i], 0.0f);

    for (int i = 0; i < kFftSize; ++i)
    {
        const int j = bitRev_[(size_t) i];
        if (j > i)
            std::swap (spectrum_[(size_t) i], spectrum_[(size_t) j]);
    }

    for (int size = 2, stride = kFftSize / 2; size <= kFftSize; size <<= 1, stride >>= 1)
    {
        const int half = size >> 1;

        for (int base = 0; base < kFftSize; base += size)
        {
            for (int k = 0; k < half; ++k)
            {
                const std::complex<float> tw = twiddle_[(size_t) (k * stride)];
                const std::complex<float> t  = tw * spectrum_[(size_t) (base + k + half)];

                spectrum_[(size_t) (base + k + half)] = spectrum_[(size_t) (base + k)] - t;
                spectrum_[(size_t) (base + k)] += t;
            }
        }
    }

    // Hann coherent gain is 0.5, so 2/N / 0.5 = 4/N normalises a full-scale
    // sine to 0 dBFS.
    const float scale = 4.0f / (float) kFftSize;

    for (int b = 0; b < kNumBands; ++b)
    {
        const int s = bandStart_[b];
        const int e = bandEnd_[b];

        float power = 0.0f;
        for (int k = s; k < e; ++k)
        {
            const auto v = spectrum_[(size_t) k];
            power += v.real () * v.real () + v.imag () * v.imag ();
        }
        power /= (float) std::max (1, e - s);

        const float mag = std::sqrt (power) * scale;
        const float db  = 20.0f * std::log10 (mag + 1e-9f);
        bands_[(size_t) b].store (db);

        // Minimum tracker: snaps down instantly, rises very slowly.
        float floorDb = floor_[(size_t) b].load ();
        if (floorDb < -80.0f)
            floorDb = db;
        floorDb = db < floorDb ? db : std::min (db, floorDb + 0.05f);
        floor_[(size_t) b].store (floorDb);
    }
}

} // namespace vocalprep
