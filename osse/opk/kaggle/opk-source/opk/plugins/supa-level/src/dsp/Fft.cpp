#include "Fft.h"

namespace supalevel::dsp
{
    void fillPeriodicHannWindow (double* window, int size)
    {
        for (int i = 0; i < size; ++i)
            window[i] = 0.5 * (1.0 - std::cos ((2.0 * 3.14159265358979323846 * i) / size));
    }

    double hannOverlapAddScale (int size, int hop)
    {
        // Measure sum(w^2) over a full overlap set rather than assuming it.
        std::vector<double> window (static_cast<size_t> (size));
        fillPeriodicHannWindow (window.data(), size);

        double sum = 0.0;
        for (int offset = 0; offset < size; offset += hop)
            for (int i = 0; i < size; ++i)
            {
                const int shifted = i - offset;
                const int wrapped = ((shifted % size) + size) % size;
                sum += window[static_cast<size_t> (i)] * window[static_cast<size_t> (wrapped)];
            }

        // Average over the number of overlapping windows, then invert.
        const int overlaps = (size + hop - 1) / hop;
        const double meanSq = sum / overlaps;
        return meanSq > 0.0 ? 1.0 / meanSq : 1.0;
    }
}
