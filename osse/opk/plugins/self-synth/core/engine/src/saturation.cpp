#include "selfsynth/engine/character.hpp"

#include <algorithm>
#include <cmath>

namespace selfsynth::engine {
namespace {

constexpr double pi = 3.14159265358979323846;
constexpr double two_pi = 6.28318530717958647692;

/// Modified Bessel function of the first kind, order 0 — the Kaiser window's
/// shape factor. Series form converges in a handful of terms for beta <= 10.
auto bessel_i0(double x) noexcept -> double {
    double sum = 1.0;
    double term = 1.0;
    for (int order = 1; order < 64; ++order) {
        const auto ratio = x / (2.0 * static_cast<double>(order));
        term *= ratio * ratio;
        sum += term;
        if (term < sum * 1.0e-17) {
            break;
        }
    }
    return sum;
}

} // namespace

void TapeSaturation::prepare(double sample_rate) noexcept {
    sample_rate_ = std::max(1.0, sample_rate);
    update_halfband();
    reset();
}

void TapeSaturation::reset() noexcept {
    buffer_.fill(0.0F);
    write_index_ = 0;
    phase_wow_ = 0.0;
    phase_flutter_ = 0.0;
    interpolate_history_.fill(0.0);
    decimate_even_history_.fill(0.0);
    decimate_odd_history_.fill(0.0);
}

void TapeSaturation::set_drive(double drive) noexcept {
    drive_ = std::clamp(drive, 0.1, 20.0);
    oversampling_ = oversampling_forced_ || drive_ > hot_drive_;
}

void TapeSaturation::set_mix(double mix) noexcept {
    mix_ = std::clamp(mix, 0.0, 1.0);
}

void TapeSaturation::set_wow_flutter(double milliseconds) noexcept {
    wow_depth_ = std::clamp(milliseconds, 0.0, 8.0) * sample_rate_ * 0.001;
}

void TapeSaturation::force_oversampling(bool enabled) noexcept {
    oversampling_forced_ = enabled;
    oversampling_ = enabled || drive_ > hot_drive_;
}

void TapeSaturation::update_halfband() noexcept {
    // Windowed-sinc half-band: cutoff at a quarter of the 2x rate, Kaiser beta 9
    // (~90 dB stopband), 33 taps. Every even tap is zero except the centre, so
    // only the odd phase is stored and the even phase is a plain delay.
    constexpr double beta = 9.0;
    const auto centre = (halfband_taps - 1) * 0.5;
    const auto window_norm = bessel_i0(beta);
    odd_taps_.fill(0.0);

    double odd_sum = 0.0;
    for (int tap = 1; tap < halfband_taps; tap += 2) {
        const auto offset = 0.5 * (static_cast<double>(tap) - centre);
        const auto sinc = std::sin(pi * offset) / (pi * offset);
        const auto ratio = (static_cast<double>(tap) - centre) / centre;
        const auto window =
            bessel_i0(beta * std::sqrt(std::max(0.0, 1.0 - ratio * ratio))) / window_norm;
        const auto value = 0.5 * sinc * window;
        odd_taps_[static_cast<std::size_t>(tap / 2)] = value;
        odd_sum += value;
    }

    // Normalise the odd phase to exactly one half: 0.5 (centre) + 0.5 (odd) is
    // then exactly unity at DC, which is what makes the linear path gain-exact
    // and keeps the interpolate/decimate pair from tilting the low end.
    const auto scale = 0.5 / odd_sum;
    for (auto &tap : odd_taps_) {
        tap *= scale;
    }
}

auto TapeSaturation::read(double offset) const noexcept -> Sample {
    auto position = static_cast<double>(write_index_) - offset;
    const auto span = static_cast<double>(delay_samples);
    while (position < 0.0) {
        position += span;
    }
    const auto index = static_cast<int>(position);
    const auto fraction = static_cast<Sample>(position - index);
    const auto a = buffer_[static_cast<std::size_t>(index) % delay_samples];
    const auto b = buffer_[static_cast<std::size_t>(index + 1) % delay_samples];
    return a + (b - a) * fraction;
}

auto TapeSaturation::process(Sample input) noexcept -> Sample {
    const auto wow = std::sin(phase_wow_ * two_pi);
    const auto flutter = std::sin(phase_flutter_ * two_pi);
    // The oversampled path reads `oversample_latency` samples further back (and
    // delays its dry reference to match), so the maximum modulation has to leave
    // room for both.
    const auto ceiling = static_cast<double>(delay_samples - 2 - oversample_latency);
    const auto modulation = std::clamp(wow_depth_ * (0.7 * wow + 0.3 * flutter), 0.0, ceiling);
    const auto latency = oversampling_ ? static_cast<double>(oversample_latency) : 0.0;

    buffer_[static_cast<std::size_t>(write_index_)] = input;
    const auto delayed = read(modulation);
    // The oversampler pair is 16 samples late, so its output tracks the input
    // from 16 samples ago. The dry side of the blend is read from exactly that
    // moment, which is what keeps a hot stage from comb-filtering its own mix.
    const auto dry = oversampling_ ? read(modulation + latency) : input;

    write_index_ = (write_index_ + 1) % delay_samples;
    phase_wow_ += 0.55 / sample_rate_;
    if (phase_wow_ >= 1.0) {
        phase_wow_ -= 1.0;
    }
    phase_flutter_ += 6.1 / sample_rate_;
    if (phase_flutter_ >= 1.0) {
        phase_flutter_ -= 1.0;
    }

    double saturated = 0.0;
    if (!oversampling_) {
        saturated = std::tanh(static_cast<double>(delayed) * drive_);
    } else {
        // Interpolation: the even phase of the half-band is the centre tap, the
        // odd phase is the stored FIR. The x2 restores the gain lost to
        // zero-stuffing.
        for (int slot = odd_taps - 1; slot > 0; --slot) {
            interpolate_history_[static_cast<std::size_t>(slot)] =
                interpolate_history_[static_cast<std::size_t>(slot - 1)];
        }
        interpolate_history_[0] = static_cast<double>(delayed);
        const auto even_in = interpolate_history_[odd_taps / 2];
        double odd_in = 0.0;
        for (int tap = 0; tap < odd_taps; ++tap) {
            odd_in += odd_taps_[static_cast<std::size_t>(tap)] *
                      interpolate_history_[static_cast<std::size_t>(tap)];
        }
        odd_in *= 2.0;

        const auto saturated_even = std::tanh(even_in * drive_);
        const auto saturated_odd = std::tanh(odd_in * drive_);

        // Decimation: the same pair again, now filtering the 2x-rate harmonics
        // above the base Nyquist before they can fold back down.
        for (int slot = static_cast<int>(decimate_even_history_.size()) - 1; slot > 0; --slot) {
            decimate_even_history_[static_cast<std::size_t>(slot)] =
                decimate_even_history_[static_cast<std::size_t>(slot - 1)];
        }
        decimate_even_history_[0] = saturated_even;
        for (int slot = odd_taps - 1; slot > 0; --slot) {
            decimate_odd_history_[static_cast<std::size_t>(slot)] =
                decimate_odd_history_[static_cast<std::size_t>(slot - 1)];
        }
        decimate_odd_history_[0] = saturated_odd;

        saturated = 0.5 * decimate_even_history_[odd_taps / 2];
        for (int tap = 0; tap < odd_taps; ++tap) {
            // One step of extra history: the decimator's odd taps land on the
            // 2x-rate sample one index earlier than the even ones.
            saturated += odd_taps_[static_cast<std::size_t>(tap)] *
                         decimate_odd_history_[static_cast<std::size_t>(tap) + 1];
        }
    }

    return sanitise(
        static_cast<Sample>(static_cast<double>(dry) * (1.0 - mix_) + saturated * mix_));
}

void BitCrusher::prepare(double sample_rate) noexcept {
    sample_rate_ = std::max(1.0, sample_rate);
    reset();
}

void BitCrusher::reset() noexcept {
    counter_ = 0;
    held_ = 0.0F;
}

void BitCrusher::set_bits(int bits) noexcept {
    bits_ = std::clamp(bits, 2, 16);
}

void BitCrusher::set_hold(int samples) noexcept {
    hold_ = std::clamp(samples, 1, 512);
}

auto BitCrusher::process(Sample input) noexcept -> Sample {
    if (counter_ <= 0) {
        const auto levels = static_cast<double>((1 << bits_) - 1);
        const auto clamped = std::clamp(static_cast<double>(input), -1.0, 1.0);
        const auto quantised = std::round(clamped * levels * 0.5) / (levels * 0.5);
        held_ = static_cast<Sample>(quantised);
        counter_ = hold_;
    }
    --counter_;
    return sanitise(held_);
}

void NoiseFloor::prepare(double sample_rate, std::uint64_t seed) noexcept {
    sample_rate_ = std::max(1.0, sample_rate);
    rng_.reseed(seed);
    reset();
}

void NoiseFloor::reset() noexcept {
    phase_ = 0.0;
}

void NoiseFloor::set_hiss(double level) noexcept {
    hiss_ = std::clamp(level, 0.0, 0.1);
}

void NoiseFloor::set_hum(double level) noexcept {
    hum_ = std::clamp(level, 0.0, 0.1);
}

void NoiseFloor::set_hum_hz(double hz) noexcept {
    hum_hz_ = std::clamp(hz, 20.0, 200.0);
}

auto NoiseFloor::process() noexcept -> Sample {
    const auto white = (static_cast<double>(rng_.uniform(65536)) / 32767.5) - 1.0;
    const auto hum = std::sin(phase_ * two_pi) * hum_;
    phase_ += hum_hz_ / sample_rate_;
    if (phase_ >= 1.0) {
        phase_ -= 1.0;
    }
    return sanitise(static_cast<Sample>(white * hiss_ + hum));
}

} // namespace selfsynth::engine
