#pragma once

#include "selfsynth/engine/types.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace selfsynth::engine {

inline constexpr std::size_t wavetable_size = 2048;

/// Fixed additive tables. They are generated once, off the audio thread, and
/// only read afterwards. 32 harmonics keeps the top of the keyboard from
/// folding the table's upper partials back down.
struct WavetableBank {
    std::array<double, wavetable_size> saw{};
    std::array<double, wavetable_size> square{};
    std::array<double, wavetable_size> organ{};
};

inline auto build_wavetables() noexcept -> WavetableBank {
    constexpr int harmonics = 32;
    constexpr double tau = 6.28318530717958647692;

    WavetableBank bank{};
    for (std::size_t index = 0; index < wavetable_size; ++index) {
        const auto phase = tau * static_cast<double>(index) / static_cast<double>(wavetable_size);
        double saw = 0.0;
        double square = 0.0;
        double organ = 0.0;
        for (int harmonic = 1; harmonic <= harmonics; ++harmonic) {
            const auto value = std::sin(phase * static_cast<double>(harmonic));
            saw += value / static_cast<double>(harmonic);
            if (harmonic % 2 == 1) {
                square += value / static_cast<double>(harmonic);
            }
            if (harmonic <= 6) {
                organ += value * std::exp(-0.35 * static_cast<double>(harmonic - 1));
            }
        }
        bank.saw[index] = saw * 0.55;
        bank.square[index] = square * 0.70;
        bank.organ[index] = organ * 0.50;
    }
    return bank;
}

/// Function-local static: initialised on first use (prepare), so the audio
/// thread never pays for construction and never touches a mutable global.
inline auto wavetables() noexcept -> const WavetableBank & {
    static const WavetableBank bank = build_wavetables();
    return bank;
}

/// One-cycle table reader with linear interpolation. No allocation, no table
/// ownership; the bank outlives every voice.
class WavetableOscillator {
  public:
    void prepare(double sample_rate) noexcept {
        sample_rate_ = std::max(1.0, sample_rate);
        set_frequency(frequency_);
    }

    void set_frequency(double hz) noexcept {
        frequency_ = std::clamp(hz, 0.01, sample_rate_ * 0.45);
        increment_ = frequency_ / sample_rate_;
    }

    void set_table(const double *table) noexcept { table_ = table; }
    void reset(double phase) noexcept { phase_ = phase - std::floor(phase); }

    [[nodiscard]] auto next() noexcept -> double {
        if (table_ == nullptr) {
            return 0.0;
        }
        const auto position = phase_ * static_cast<double>(wavetable_size);
        const auto index = static_cast<std::size_t>(position) % wavetable_size;
        const auto following = (index + 1) % wavetable_size;
        const auto fraction = position - std::floor(position);
        const auto value = table_[index] + (table_[following] - table_[index]) * fraction;

        phase_ += increment_;
        if (phase_ >= 1.0) {
            phase_ -= std::floor(phase_);
        }
        return value;
    }

  private:
    double sample_rate_{default_sample_rate};
    double frequency_{440.0};
    double increment_{0.0};
    double phase_{0.0};
    const double *table_{nullptr};
};

} // namespace selfsynth::engine
