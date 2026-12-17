#include "MinPhase.h"

#include <cmath>

namespace supalevel::dsp
{
    void MinPhase::prepare (int fftSize)
    {
        n_ = fftSize;
        fft_ = Fft (static_cast<size_t> (fftSize));
        re_.assign (static_cast<size_t> (n_), 0.0);
        im_.assign (static_cast<size_t> (n_), 0.0);
        cep_.assign (static_cast<size_t> (n_), 0.0);
        win_.assign (static_cast<size_t> (n_), 0.0);

        // Bend window: [1, 2, ..., 2, 1, 0, ..., 0].
        win_[0] = 1.0;
        for (int i = 1; i < n_ / 2; ++i)
            win_[static_cast<size_t> (i)] = 2.0;
        win_[static_cast<size_t> (n_ / 2)] = 1.0;
        for (int i = n_ / 2 + 1; i < n_; ++i)
            win_[static_cast<size_t> (i)] = 0.0;
    }

    void MinPhase::reconstruct (const double* gainDbHalf, double* reOut, double* imOut) const
    {
        const double ln10Over20 = std::log (10.0) / 20.0;

        // Symmetric log-magnitude spectrum.
        for (int k = 0; k < n_; ++k)
        {
            const int m = k <= n_ / 2 ? k : n_ - k;
            re_[static_cast<size_t> (k)] = gainDbHalf[m] * ln10Over20;
            im_[static_cast<size_t> (k)] = 0.0;
        }

        // Real cepstrum.
        fft_.inverse (re_.data(), im_.data());
        for (int i = 0; i < n_; ++i)
            cep_[static_cast<size_t> (i)] = re_[static_cast<size_t> (i)];

        // Fold the cepstrum and transform back to the min-phase log spectrum.
        for (int i = 0; i < n_; ++i)
        {
            re_[static_cast<size_t> (i)] = cep_[static_cast<size_t> (i)] * win_[static_cast<size_t> (i)];
            im_[static_cast<size_t> (i)] = 0.0;
        }
        fft_.forward (re_.data(), im_.data());

        // Exponentiate to the complex response, clamped for safety.
        for (int k = 0; k < n_; ++k)
        {
            const double lr = re_[static_cast<size_t> (k)];
            const double li = im_[static_cast<size_t> (k)];
            double mag = std::exp (lr);
            if (mag > kGainMax) mag = kGainMax;
            else if (mag < kGainFloor) mag = kGainFloor;
            reOut[k] = mag * std::cos (li);
            imOut[k] = mag * std::sin (li);
        }
    }
}
