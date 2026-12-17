#pragma once

#include "selfsynth/engine/types.hpp"

namespace selfsynth::engine {

enum class EnvelopeStage : std::uint8_t {
    idle = 0,
    attack,
    decay,
    sustain,
    release,
};

/// Linear attack plus exponential decay/release. Sample-rate aware and
/// allocation-free; the same note sequence always produces the same envelope.
class AdsrEnvelope {
  public:
    void prepare(double sample_rate) noexcept;
    void reset() noexcept;

    void set_attack(double seconds) noexcept;
    void set_decay(double seconds) noexcept;
    void set_sustain(double level) noexcept;
    void set_release(double seconds) noexcept;

    void note_on() noexcept;
    void note_off() noexcept;

    [[nodiscard]] auto next() noexcept -> Sample;
    [[nodiscard]] auto level() const noexcept -> double { return level_; }
    [[nodiscard]] auto stage() const noexcept -> EnvelopeStage { return stage_; }
    [[nodiscard]] auto active() const noexcept -> bool { return stage_ != EnvelopeStage::idle; }

  private:
    [[nodiscard]] static auto coefficient(double sample_rate, double seconds) noexcept -> double;

    double sample_rate_{default_sample_rate};
    double attack_seconds_{0.01};
    double decay_seconds_{0.20};
    double release_seconds_{0.40};
    double sustain_{0.70};
    double level_{0.0};
    double attack_increment_{1.0};
    double decay_coefficient_{0.01};
    double release_coefficient_{0.01};
    EnvelopeStage stage_{EnvelopeStage::idle};
};

} // namespace selfsynth::engine
