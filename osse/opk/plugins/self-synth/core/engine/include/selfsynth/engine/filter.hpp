#pragma once

#include "selfsynth/engine/types.hpp"

namespace selfsynth::engine {

enum class FilterMode : std::uint8_t {
    lowpass = 0,
    highpass,
    bandpass,
};

/// Which resonant filter model a voice renders through. `state_variable` is the
/// TPT SVF the engine has always used; `ladder` is the zero-delay-feedback
/// four-pole ladder with drive. A tone selects one; both models live in the
/// voice so a tone swap mid-note retunes rather than clicks.
enum class FilterModel : std::uint8_t {
    state_variable = 0,
    ladder,
};

/// Topology-preserving state-variable filter. Stable under fast cutoff sweeps
/// and safe at audio rate.
class StateVariableFilter {
  public:
    void prepare(double sample_rate) noexcept;
    void reset() noexcept;

    void set_cutoff(double hz) noexcept;
    void set_resonance(double resonance) noexcept;
    void set_mode(FilterMode mode) noexcept { mode_ = mode; }
    void set_cutoff_target(double hz) noexcept { cutoff_.set_target(hz); }
    void set_cutoff_smoothing(double seconds) noexcept;

    [[nodiscard]] auto process(Sample input) noexcept -> Sample;

  private:
    void update_coefficients(double cutoff_hz) noexcept;

    double sample_rate_{default_sample_rate};
    double cutoff_hz_{1000.0};
    double resonance_{0.2};
    double g_{0.1};
    double k_{1.6};
    double a1_{0.9};
    double a2_{0.4};
    double a3_{0.6};
    double ic1eq_{0.0};
    double ic2eq_{0.0};
    FilterMode mode_{FilterMode::lowpass};
    SmoothedValue cutoff_;
};

} // namespace selfsynth::engine
