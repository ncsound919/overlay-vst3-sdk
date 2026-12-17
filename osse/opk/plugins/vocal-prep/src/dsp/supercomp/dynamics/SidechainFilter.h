#pragma once

#include "CompressorTypes.h"

#include <array>
#include <cstdint>

namespace supercomp::dsp {

// Baseline sidechain filter: HPF/LPF/bell, selectable HPF slope, M/S balance,
// and listen tap. RT-safe after prepare(); no allocation/locks in process.
class SidechainFilter {
public:
    void prepare(double sampleRate, int maxBlockSize) noexcept;
    void reset() noexcept;

    // Updates coefficients from params. Cheap enough for per-block control rate.
    void update(const SidechainParams& params) noexcept;

    // Filters stereo sidechain in-place. When params.listen is true, caller may
    // route this filtered signal to output; the filter itself only transforms SC.
    void processBlock(float* left, float* right, int numSamples) noexcept;
    void processSample(float& left, float& right) noexcept;

    [[nodiscard]] bool listenEnabled() const noexcept { return params_.listen; }
    [[nodiscard]] bool enabled() const noexcept { return params_.enabled; }

private:
    struct Biquad {
        float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
        float z1L = 0, z2L = 0, z1R = 0, z2R = 0;
        void reset() noexcept { z1L = z2L = z1R = z2R = 0; }
        // Replace coefficients only: filter state must survive parameter changes
        // (assigning Biquad{} would also zero z1/z2 and restart the filter).
        void setCoefficients(const Biquad& c) noexcept {
            b0 = c.b0; b1 = c.b1; b2 = c.b2; a1 = c.a1; a2 = c.a2;
        }
        inline void processStereo(float& l, float& r) noexcept {
            const float yL = b0 * l + z1L;
            z1L = b1 * l - a1 * yL + z2L;
            z2L = b2 * l - a2 * yL;
            const float yR = b0 * r + z1R;
            z1R = b1 * r - a1 * yR + z2R;
            z2R = b2 * r - a2 * yR;
            l = yL; r = yR;
        }
    };

    void recalcCoeffs() noexcept;
    static Biquad makeHighPass(double sr, double hz) noexcept;
    static Biquad makeLowPass(double sr, double hz) noexcept;
    static Biquad makePeak(double sr, double hz, double db, double q) noexcept;

    double sampleRate_ = 44100.0;
    int maxBlockSize_ = 0;
    SidechainParams params_{};

    std::array<Biquad, 4> hpf_{}; // up to 24 dB (4 x 6dB biquad HP stages)
    int hpfStages_ = 0;
    Biquad lpf_{};
    Biquad bell_{};
    bool lpfActive_ = false;
    bool bellActive_ = false;
};

} // namespace supercomp::dsp