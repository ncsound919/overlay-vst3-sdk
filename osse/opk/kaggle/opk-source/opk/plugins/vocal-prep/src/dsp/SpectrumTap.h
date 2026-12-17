#pragma once

#include <atomic>
#include <cmath>
#include <complex>
#include <utility>
#include <vector>

namespace vocalprep
{

// Lightweight input analyser for the editor: 1024-point FFT reduced to 32
// log-spaced bands in dBFS, plus a slowly rising minimum tracker used to draw
// the noise floor for the denoiser card. The audio thread writes atomics; the
// message thread reads them.
class SpectrumTap
{
public:
    static constexpr int kFftOrder = 10;
    static constexpr int kFftSize  = 1 << kFftOrder;
    static constexpr int kNumBands = 32;

    SpectrumTap ();

    void prepare (double sampleRate) noexcept;
    void process (const float* mono, int n) noexcept;

    float bandDb (int i) const noexcept { return bands_[(size_t) (i & (kNumBands - 1))].load (); }
    float floorDb (int i) const noexcept { return floor_[(size_t) (i & (kNumBands - 1))].load (); }

private:
    void analyse () noexcept;

    static constexpr float kPi = 3.14159265358979323846f;

    double              sr_ = 48000.0;
    float               window_[kFftSize]{};
    float               buffer_[kFftSize]{};
    int                 fill_ = 0;
    std::complex<float> spectrum_[kFftSize];
    std::complex<float> twiddle_[kFftSize / 2];
    std::vector<int>    bitRev_;
    int                 bandStart_[kNumBands]{};
    int                 bandEnd_[kNumBands]{};
    std::atomic<float>  bands_[kNumBands]{};
    std::atomic<float>  floor_[kNumBands]{};
};

} // namespace vocalprep
