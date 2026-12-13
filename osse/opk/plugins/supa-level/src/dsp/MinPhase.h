#pragma once

#include <vector>

#include "Fft.h"

namespace supalevel::dsp
{
    /// Minimum-phase gain reconstruction (cepstral / Oppenheim method):
    /// IFFT(log|G|) -> cepstral fold -> FFT -> exp. Returns a
    /// conjugate-symmetric complex response that preserves Hermitian symmetry
    /// so the inverse transform yields a purely real signal.
    class MinPhase
    {
    public:
        void prepare (int fftSize);

        /// gainDbHalf: NUM_BINS real gains (dB). Writes the full N-point complex
        /// response into reOut/imOut.
        void reconstruct (const double* gainDbHalf, double* reOut, double* imOut) const;

        static constexpr double kGainMax = 40.0;
        static constexpr double kGainFloor = 1e-5;

    private:
        int n_ { 1024 };
        Fft fft_ { 1024 };
        mutable std::vector<double> re_, im_, cep_, win_;
    };
}
