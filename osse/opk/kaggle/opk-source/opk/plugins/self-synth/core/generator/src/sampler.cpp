#include "selfsynth/generator/sampler.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>

namespace selfsynth::generator {

void allowed_tokens(const music::Key &key, const Preset &preset, TokenMask &mask) noexcept {
    mask.fill(false);
    // The model may always end early; the generator treats an empty result as a
    // failed attempt and retries from a derived seed.
    mask[end_token] = true;

    for (std::size_t token = 0; token < chord_token_count; ++token) {
        const auto id = static_cast<TokenId>(token);
        if (!key.contains(token_root(id))) {
            continue;
        }
        const auto quality = token_quality(id);
        const auto allowed = std::find(preset.qualities.begin(), preset.qualities.end(), quality);
        mask[token] = allowed != preset.qualities.end();
    }
}

ConstrainedSampler::ConstrainedSampler(std::uint64_t seed, SamplingConfig config)
    : rng_(seed), config_(config) {
    config_.temperature = std::clamp(config_.temperature, 0.05, 4.0);
    config_.top_k = std::clamp(config_.top_k, 1U, static_cast<std::uint32_t>(token_count));
}

auto ConstrainedSampler::sample(std::span<const float> logits,
                                const TokenMask &mask) noexcept -> std::optional<TokenId> {
    if (logits.size() != token_count) {
        return std::nullopt;
    }

    constexpr auto negative_infinity = -std::numeric_limits<float>::infinity();
    std::array<float, token_count> scores{};
    scores.fill(negative_infinity);

    const auto temperature = std::clamp(config_.temperature, 0.05, 4.0);
    const auto top_k = std::clamp(config_.top_k, 1U, static_cast<std::uint32_t>(token_count));

    std::array<float, token_count> ranked{};
    std::size_t valid_count = 0;
    for (std::size_t token = 0; token < token_count; ++token) {
        if (!mask[token]) {
            continue;
        }
        const auto value = logits[token];
        if (!std::isfinite(value)) {
            continue;
        }
        const auto scaled = static_cast<float>(static_cast<double>(value) / temperature);
        scores[token] = scaled;
        ranked[valid_count++] = scaled;
    }
    if (valid_count == 0) {
        return std::nullopt;
    }

    // k-th largest valid value defines the top-k cut. Clamping to `valid_count`
    // ensures narrow masks with fewer than `top_k` valid tokens still sample.
    const auto k = static_cast<std::ptrdiff_t>(std::min<std::size_t>(top_k, valid_count)) - 1;
    std::nth_element(ranked.begin(), ranked.begin() + k,
                     ranked.begin() + static_cast<std::ptrdiff_t>(valid_count), std::greater<>{});
    const auto threshold = ranked[static_cast<std::size_t>(k)];
    if (!std::isfinite(threshold)) {
        return std::nullopt;
    }

    auto maximum = negative_infinity;
    for (const auto score : scores) {
        if (score >= threshold) {
            maximum = std::max(maximum, score);
        }
    }

    double total = 0.0;
    for (auto &score : scores) {
        if (score >= threshold) {
            score = std::exp(score - maximum);
            total += static_cast<double>(score);
        } else {
            score = 0.0F;
        }
    }
    if (!(total > 0.0)) {
        return std::nullopt;
    }

    const auto draw = rng_.unit() * total;
    double cumulative = 0.0;
    std::optional<TokenId> last;
    for (std::size_t token = 0; token < token_count; ++token) {
        if (!(scores[token] > 0.0F)) {
            continue;
        }
        cumulative += static_cast<double>(scores[token]);
        last = static_cast<TokenId>(token);
        if (draw < cumulative) {
            return last;
        }
    }
    return last;
}

} // namespace selfsynth::generator
