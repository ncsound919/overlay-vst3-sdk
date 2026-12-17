#pragma once

#include <cmath>

namespace vocalprep
{

// Second-order biquad section: peaking (bell), low shelf and high shelf
// coefficients from the RBJ Audio EQ Cookbook, implemented in direct form II
// transposed with one state per channel instance.
class Biquad
{
public:
    Biquad () = default;

    void setSampleRate (double sr) noexcept { sr_ = sr > 0.0 ? sr : 48000.0; }

    // RBJ cookbook forms (normalised by a0). `gainDb` is the band gain in dB,
    // `q` the Q factor, `slope` the shelf slope factor.
    void setPeaking (double f0Hz, double q, double gainDb) noexcept;
    void setShelfLow (double f0Hz, double q, double gainDb, double slope) noexcept;
    void setShelfHigh (double f0Hz, double q, double gainDb, double slope) noexcept;
    void setLowPass (double f0Hz, double q) noexcept;
    void setHighPass (double f0Hz, double q) noexcept;
    void setIdentity () noexcept { setCoeffs (1.0, 0.0, 0.0, 1.0, 0.0, 0.0); }
    void reset () noexcept
    {
        z1_ = 0.0f;
        z2_ = 0.0f;
    }

    void process (float* x, int n) noexcept;

    // One sample, same direct-form-II-transposed state.
    float processSample (float x) noexcept
    {
        const double in = (double) x;
        const double v  = b0_ * in + (double) z1_;
        z1_             = (float) (b1_ * in + (double) z2_ - a1_ * v);
        z2_             = (float) (b2_ * in - a2_ * v);
        return (float) v;
    }

    // Magnitude response at `freqHz` in dB (added for the OPK response-curve
    // visualiser; read-only).
    double magnitudeDb (double freqHz) const noexcept;

private:
    void setCoeffs (double b0, double b1, double b2,
                    double a0, double a1, double a2) noexcept;

    static constexpr double kPi = 3.14159265358979323846;

    double sr_ = 48000.0;
    double b0_ = 1.0, b1_ = 0.0, b2_ = 0.0;
    double a1_ = 0.0, a2_ = 0.0;
    float  z1_ = 0.0f, z2_ = 0.0f;
};

} // namespace vocalprep
