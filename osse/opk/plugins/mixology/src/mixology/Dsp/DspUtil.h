#pragma once

// Ported verbatim from Mixology `Source/Dsp/DspUtil.h` (JUCE-free).

#include <cmath>

namespace mixology
{
    inline constexpr double kDenormalThreshold = 1e-30;

    /// Last-resort rate used only when a DSP helper is asked to prepare() with a
    /// non-positive sample rate. Every real host call overwrites it with the
    /// negotiated rate, so this is never a coefficient basis.
    inline constexpr double kFallbackSampleRate = 48000.0; // only a pre-prepare fallback; never a coefficient basis

    /// Exact dB -> linear amplitude conversion (matches the TS reference).
    inline double dbToLinear (double db) noexcept
    {
        if (db <= -140.0)
            return 0.0;
        return std::exp (db * (std::log (10.0) / 20.0));
    }

    /// Exact linear amplitude -> dBFS conversion.
    inline double linearToDb (double linear) noexcept
    {
        const double mag = std::abs (linear);
        if (mag <= 1e-7)
            return -140.0;
        return std::log (mag) * (20.0 / std::log (10.0));
    }

    /// Software Flush-To-Zero + NaN/Inf guard. A non-finite value becomes silence.
    inline double sanitizeSample (double x) noexcept
    {
        if (! std::isfinite (x))
            return 0.0;
        if (std::abs (x) < kDenormalThreshold)
            return 0.0;
        return x;
    }

    /// Constant-power pan gains. pan in [-1, +1]; guarantees L^2 + R^2 == 1.
    inline void constantPowerPan (double pan, double& gainL, double& gainR) noexcept
    {
        const double clamped = pan < -1.0 ? -1.0 : (pan > 1.0 ? 1.0 : pan);
        const double angle = (clamped + 1.0) * 3.14159265358979323846 * 0.25;
        gainL = std::cos (angle);
        gainR = std::sin (angle);
    }

    /// Stereo balance gains for an already-stereo bus. Unlike constant-power
    /// panning (correct for a MONO source), a balance control must be unity on
    /// BOTH channels at centre: constant-power returns cos/sin(pi/4)=0.707 and
    /// attenuated the master bus by -3.01 dB at the default pan, which the
    /// bench contract measures as a non-unity channel strip. Panning right
    /// attenuates only the left channel and vice versa.
    inline void stereoBalance (double pan, double& gainL, double& gainR) noexcept
    {
        const double clamped = pan < -1.0 ? -1.0 : (pan > 1.0 ? 1.0 : pan);
        const double halfPi = 3.14159265358979323846 * 0.5;
        gainL = clamped > 0.0 ? std::cos (clamped * halfPi) : 1.0;
        gainR = clamped < 0.0 ? std::cos (-clamped * halfPi) : 1.0;
    }
}
