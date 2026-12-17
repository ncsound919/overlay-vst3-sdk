#include "selfsynth/engine/ladder.hpp"

#include <algorithm>
#include <cmath>

namespace selfsynth::engine {

void LadderFilter::prepare(double sample_rate) noexcept {
    sample_rate_ = std::max(1.0, sample_rate);
    cutoff_.prepare(sample_rate_, 0.005);
    cutoff_.reset(cutoff_hz_);
    update_coefficients(cutoff_hz_);
    reset();
}

void LadderFilter::reset() noexcept {
    s1_ = 0.0;
    s2_ = 0.0;
    s3_ = 0.0;
    s4_ = 0.0;
}

void LadderFilter::set_cutoff(double hz) noexcept {
    cutoff_hz_ = std::clamp(hz, 20.0, sample_rate_ * 0.45);
    cutoff_.reset(cutoff_hz_);
    update_coefficients(cutoff_hz_);
}

void LadderFilter::set_resonance(double resonance) noexcept {
    resonance_ = std::clamp(resonance, 0.0, 0.95);
    // The SVF maps resonance to damping k = 2 - 2*res (less resonance = more
    // damping). A ladder is the opposite sign: feedback gain rises with
    // resonance, self-oscillating just past k = 4 for a four-stage cascade with
    // unity gains. 4x keeps the catalogue's resonance values sounding in the
    // same ballpark on both models; 3.8 leaves a margin under self-oscillation.
    feedback_k_ = std::min(3.8, 4.0 * resonance_);
}

void LadderFilter::set_drive(double drive) noexcept {
    drive_ = std::clamp(drive, 0.0, 8.0);
}

void LadderFilter::update_coefficients(double cutoff_hz) noexcept {
    const auto clamped = std::clamp(cutoff_hz, 20.0, sample_rate_ * 0.45);
    g_ = std::tan(3.14159265358979323846 * clamped / sample_rate_);
    big_g_ = g_ / (1.0 + g_);
}

auto LadderFilter::process(Sample input) noexcept -> Sample {
    const auto cutoff_hz = cutoff_.next();
    if (std::abs(cutoff_hz - cutoff_hz_) > 0.5) {
        cutoff_hz_ = cutoff_hz;
        update_coefficients(cutoff_hz_);
    }

    auto x = static_cast<double>(input) * drive_;
    if (drive_ > 1.0) {
        // Drive saturates the loop input so pushing it adds harmonics through
        // the ladder rather than just gain. At drive <= 1 the path is linear.
        x = std::tanh(x);
    }

    // Algebraic solve of the feedback loop. Each TPT one-pole with gain G has
    // output y = G*x + (1-G)*s for its own state s. Cascading four of them and
    // substituting x = x_in - k*y4 collects the state terms into one constant,
    // leaving y4 as a direct division — the loop is solved inside the sample.
    const auto g = big_g_;
    const auto one_minus_g = 1.0 - g;
    const auto g2 = g * g;
    const auto g3 = g2 * g;
    const auto g4 = g3 * g;
    const auto state_term =
        g3 * one_minus_g * s1_ + g2 * one_minus_g * s2_ + g * one_minus_g * s3_ + one_minus_g * s4_;
    const auto denominator = 1.0 + feedback_k_ * g4;
    const auto y4 = (g4 * x + state_term) / (denominator + 1e-12);

    // Now push the actual loop input through the cascade, updating every state.
    const auto x_eff = x - feedback_k_ * y4;
    const auto v1 = (x_eff - s1_) * g;
    const auto y1 = s1_ + v1;
    s1_ = y1 + v1;
    const auto v2 = (y1 - s2_) * g;
    const auto y2 = s2_ + v2;
    s2_ = y2 + v2;
    const auto v3 = (y2 - s3_) * g;
    const auto y3 = s3_ + v3;
    s3_ = y3 + v3;
    const auto v4 = (y3 - s4_) * g;
    s4_ = y4 + v4;

    const auto output = mode_ == LadderMode::twenty_four_db ? y4 : y2;
    return sanitise(static_cast<Sample>(output));
}

} // namespace selfsynth::engine
