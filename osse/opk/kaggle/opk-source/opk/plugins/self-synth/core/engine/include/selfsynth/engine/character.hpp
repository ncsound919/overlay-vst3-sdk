#pragma once

#include "selfsynth/common/rng.hpp"
#include "selfsynth/engine/types.hpp"

#include <array>
#include <cstdint>

namespace selfsynth::engine {

/// Soft tape saturation with optional wow/flutter delay modulation.
///
/// The drive nonlinearity is the hottest stage in the mix, so it is the one that
/// aliases: `tanh` folds every harmonic above Nyquist straight back into the
/// audible band. Above `hot_drive` the stage therefore runs the nonlinearity at
/// twice the sample rate through a 33-tap polyphase half-band pair — interpolate,
/// saturate, decimate — which keeps the folded energy out of the mix. At or below
/// that drive the stage renders the original single-rate path sample for sample,
/// so the factory rack, the style tilt's nominal drive and every golden fixture
/// stay bit-identical.
class TapeSaturation {
  public:
    void prepare(double sample_rate) noexcept;
    void reset() noexcept;

    void set_drive(double drive) noexcept;
    void set_mix(double mix) noexcept;
    void set_wow_flutter(double milliseconds) noexcept;

    /// Pins the oversampler on. The engine leaves the stage on automatic (which
    /// is what the drive threshold decides); tests use this to measure the
    /// oversampled path directly.
    void force_oversampling(bool enabled) noexcept;
    [[nodiscard]] auto oversampling() const noexcept -> bool { return oversampling_; }
    /// Drive above which the oversampler engages on its own.
    [[nodiscard]] static constexpr auto hot_drive() noexcept -> double { return hot_drive_; }

    [[nodiscard]] auto process(Sample input) noexcept -> Sample;

  private:
    static constexpr int delay_samples = 1024;
    static constexpr int halfband_taps = 33;
    /// Latency of the interpolate/decimate pair, in base-rate samples: each
    /// 33-tap half-band delays by 16 at twice the rate, and two of them in
    /// series are 16 base samples late. The stage delays its dry path by the
    /// same amount so the dry/wet blend never combs.
    static constexpr int oversample_latency = 16;
    static constexpr int odd_taps = halfband_taps / 2;
    /// The style tilt's nominal drive is 1.75, which is still the warming end of
    /// the stage; the oversampler is for the racks that push past 2 and clip.
    static constexpr double hot_drive_ = 2.0;

    void update_halfband() noexcept;
    [[nodiscard]] auto read(double offset) const noexcept -> Sample;

    std::array<Sample, delay_samples> buffer_{};
    int write_index_{0};
    double sample_rate_{default_sample_rate};
    double drive_{1.5};
    double mix_{0.25};
    double wow_depth_{0.0};
    double phase_wow_{0.0};
    double phase_flutter_{0.0};

    /// Polyphase half-band coefficients. The even phase of a half-band is the
    /// single centre tap (0.5), so only the odd phase needs storage.
    std::array<double, odd_taps> odd_taps_{};
    /// Interpolation input history, newest first; tap k reads entry k, and the
    /// even phase reads entry 8 (the centre tap).
    std::array<double, odd_taps> interpolate_history_{};
    /// Saturated 2x-rate outputs, newest first, for the decimator's two phases.
    /// The odd phase reads one step further back: its 2x-rate sample at index
    /// 2m-2k-1 is the odd output of base step m-k-1.
    std::array<double, 9> decimate_even_history_{};
    std::array<double, odd_taps + 1> decimate_odd_history_{};
    bool oversampling_{false};
    bool oversampling_forced_{false};
};

/// Bit-depth and sample-rate reduction. `hold` is the number of samples held.
class BitCrusher {
  public:
    void prepare(double sample_rate) noexcept;
    void reset() noexcept;

    void set_bits(int bits) noexcept;
    void set_hold(int samples) noexcept;

    [[nodiscard]] auto process(Sample input) noexcept -> Sample;

  private:
    double sample_rate_{default_sample_rate};
    int bits_{16};
    int hold_{1};
    int counter_{0};
    Sample held_{0.0F};
};

/// Low-level hiss plus optional mains hum. Seeded for reproducible renders.
class NoiseFloor {
  public:
    void prepare(double sample_rate, std::uint64_t seed = 0) noexcept;
    void reset() noexcept;

    void set_hiss(double level) noexcept;
    void set_hum(double level) noexcept;
    void set_hum_hz(double hz) noexcept;

    [[nodiscard]] auto process() noexcept -> Sample;

  private:
    double sample_rate_{default_sample_rate};
    double hiss_{0.0005};
    double hum_{0.0};
    double hum_hz_{50.0};
    double phase_{0.0};
    common::Rng rng_{0};
};

} // namespace selfsynth::engine
