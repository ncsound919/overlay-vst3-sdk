#include "selfsynth/music/syncopation.hpp"

#include <algorithm>
#include <array>
#include <cstddef>

namespace selfsynth::music {
namespace {

constexpr int steps_per_bar = 16;
constexpr std::array<int, steps_per_bar> weights{
    5, 1, 2, 1, 3, 1, 2, 1, 4, 1, 2, 1, 3, 1, 2, 1,
};

} // namespace

auto metric_weight(int step) noexcept -> int {
    const auto wrapped = ((step % steps_per_bar) + steps_per_bar) % steps_per_bar;
    return weights[static_cast<std::size_t>(wrapped)];
}

auto syncopation_index(std::span<const int> onset_steps) noexcept -> SyncopationScore {
    std::array<bool, steps_per_bar> present{};
    for (const auto step : onset_steps) {
        if (step >= 0 && step < steps_per_bar) {
            present[static_cast<std::size_t>(step)] = true;
        }
    }

    SyncopationScore score;
    for (int step = 0; step < steps_per_bar; ++step) {
        if (!present[static_cast<std::size_t>(step)]) {
            continue;
        }
        score.onsets += 1;
        if (metric_weight(step) <= 2) {
            score.offbeat_onsets += 1;
        }
    }
    score.anticipations = present[15] ? 1 : 0;

    for (int step = 0; step < steps_per_bar; ++step) {
        if (!present[static_cast<std::size_t>(step)] || metric_weight(step) > 2) {
            continue;
        }

        auto next = step + 1;
        while (next <= steps_per_bar && metric_weight(next) <= metric_weight(step)) {
            next += 1;
        }
        if (next > steps_per_bar) {
            continue;
        }
        if (present[static_cast<std::size_t>(next % steps_per_bar)]) {
            continue;
        }

        score.index += metric_weight(next) - metric_weight(step);
        score.suspensions += 1;
    }

    if (score.onsets > 0) {
        const auto denominator = score.onsets * 4;
        score.normalised = score.index * 100 / std::max(1, denominator);
        if (score.normalised > 100) {
            score.normalised = 100;
        }
    }
    return score;
}

auto bar_syncopation(const BarArrangement &bar) noexcept -> SyncopationScore {
    std::array<int, BarArrangement::max_notes + BarArrangement::max_drums> steps{};
    auto count = std::size_t{0};

    for (const auto &hit : bar.notes()) {
        steps[count] = hit.step;
        count += 1;
    }
    for (const auto &hit : bar.drums()) {
        steps[count] = hit.step;
        count += 1;
    }

    return syncopation_index(std::span<const int>{steps.data(), count});
}

} // namespace selfsynth::music
