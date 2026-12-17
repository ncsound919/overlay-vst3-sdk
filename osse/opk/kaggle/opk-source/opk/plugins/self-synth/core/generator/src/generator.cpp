#include "selfsynth/generator/generator.hpp"

#include "selfsynth/common/rng.hpp"
#include "selfsynth/generator/bias.hpp"
#include "selfsynth/generator/eighty.hpp"
#include "selfsynth/generator/functional_model.hpp"
#include "selfsynth/generator/sampler.hpp"
#include "selfsynth/music/theory.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace selfsynth::generator {
namespace {

constexpr std::uint64_t attempt_salt = 0x9E3779B97F4A7C15ULL;
constexpr std::uint64_t duration_salt = 0xD1B54A32D192ED03ULL;
constexpr std::uint64_t fallback_salt = 0xFA11BAC4A5A5A5A5ULL;

/// SplitMix64 finaliser: derived seeds stay inside the caller's seed's orbit,
/// so retries are deterministic without reusing the same random stream.
[[nodiscard]] auto mix_seed(std::uint64_t seed, std::uint64_t salt) noexcept -> std::uint64_t {
    common::Rng rng{seed ^ salt};
    return rng.next();
}

/// Chord count follows the session's density preference: sparse progressions
/// use long chords, dense ones approach one chord per bar.
[[nodiscard]] auto chord_count_for(int bars, const taste::TasteBias &taste,
                                   common::Rng &rng) noexcept -> int {
    const auto minimum = std::max(1, bars / 2);
    const auto maximum = std::max(minimum, bars);
    const auto density = std::clamp(taste.chord_density, 0.0, 1.0);
    auto count = minimum + static_cast<int>(std::lround(density * (maximum - minimum)));

    if (maximum > minimum && rng.uniform(2) == 0) {
        count += rng.uniform(2) == 0 ? -1 : 1;
    }
    return std::clamp(count, minimum, maximum);
}

/// Final safety net: a tonic pedal the harness can always materialise, used only
/// if the deterministic fallback model is rejected too.
[[nodiscard]] auto safety_progression(const music::Key &key, const Preset &preset,
                                      int bars) -> music::Progression {
    auto quality = preset.qualities.empty() ? music::ChordQuality::major : preset.qualities.front();
    if (std::find(preset.qualities.begin(), preset.qualities.end(), music::ChordQuality::major) !=
        preset.qualities.end()) {
        quality = music::ChordQuality::major;
    }

    std::vector<music::ChordEvent> events;
    events.reserve(static_cast<std::size_t>(bars));
    for (int index = 0; index < bars; ++index) {
        const music::Chord chord{key.tonic(), quality};
        events.push_back(music::ChordEvent{chord, 1, music::chord_to_notes(chord, 48)});
    }
    return music::Progression{key, std::move(events)};
}

} // namespace

Generator::Generator(const IModel &model, harness::Harness harness, Preset preset,
                     bool eighty_style)
    : model_(model), harness_(std::move(harness)), preset_(sanitised(preset)),
      eighty_style_(eighty_style) {}

auto Generator::attempt(const IModel &model, const GenerateRequest &request, int bars,
                        std::uint64_t seed,
                        bool greedy) const -> std::optional<music::Progression> {
    if (model.vocabulary_size() != token_count) {
        return std::nullopt;
    }

    common::Rng diversity{seed ^ duration_salt};
    const auto count = chord_count_for(bars, request.taste, diversity);

    std::vector<TokenId> stream{request.history.begin(), request.history.end()};
    std::vector<TokenId> produced;
    produced.reserve(static_cast<std::size_t>(count));

    TokenMask mask{};
    allowed_tokens(request.key, preset_, mask);

    SamplingConfig config{};
    config.temperature = request.taste.temperature;
    config.top_k = greedy ? 1U : 8U;
    ConstrainedSampler sampler{seed, config};

    std::array<float, token_count> logits{};
    for (int index = 0; index < count; ++index) {
        ModelInput input{};
        input.key = request.key;
        input.history = stream;
        input.bars_remaining = std::max(1, bars - index);
        input.chord_index = index;
        input.cadence = index + 1 == count;

        model.logits(input, logits);
        apply_taste_bias(logits, input, request.taste);

        const auto token = sampler.sample(logits, mask);
        if (!token.has_value()) {
            return std::nullopt;
        }
        if (*token == end_token) {
            break;
        }
        produced.push_back(*token);
        stream.push_back(*token);
    }

    if (produced.empty()) {
        return std::nullopt;
    }

    const auto chord_count = static_cast<int>(produced.size());
    std::vector<music::ChordEvent> events;
    events.reserve(produced.size());
    std::optional<music::Voicing> previous_voicing;
    for (int index = 0; index < chord_count; ++index) {
        const auto chord = token_chord(produced[static_cast<std::size_t>(index)]);
        if (!chord.has_value()) {
            return std::nullopt;
        }
        const auto extra = index < bars % chord_count ? 1 : 0;
        const auto duration = bars / chord_count + extra;
        auto voicing = music::voice_chord(
            *chord, harness_.context().lowest_midi, harness_.context().highest_midi,
            previous_voicing.has_value() ? &*previous_voicing : nullptr);
        if (!voicing.has_value()) {
            voicing = music::chord_to_notes(*chord, harness_.context().lowest_midi);
        }
        if (voicing.has_value()) {
            previous_voicing = *voicing;
        }
        events.push_back(music::ChordEvent{*chord, duration, voicing});
    }
    if (events.empty()) {
        return std::nullopt;
    }
    return music::Progression{request.key, std::move(events)};
}

auto Generator::generate(const GenerateRequest &request) const -> GenerationResult {
    // A corrupt taste (a log field, a bridge frame) must not reach the sampler:
    // one NaN logit would drop every token and silently force the fallback path.
    GenerateRequest clean = request;
    clean.taste = taste::sanitise(request.taste);

    const auto maximum_bars = std::max(1, harness_.context().max_bars);
    const auto bars = std::clamp(clean.bars > 0 ? clean.bars : preset_.bars, 1, maximum_bars);

    GenerationStats stats{};

    // The plugin's stock session uses an authored 80s phrase composer instead
    // of sampling a neutral transition prior. The harness still validates it;
    // an invalid plan falls through to the model/fallback path below.
    if (eighty_style_) {
        auto planned = compose_eighty(clean, bars);
        const auto report = harness_.validate(planned);
        if (report.ok()) {
            stats.attempts = 1;
            stats.harness_validated = true;
            return GenerationResult{std::move(planned), stats};
        }
        auto repaired = harness_.repair(planned);
        if (repaired.has_value()) {
            stats.attempts = 1;
            stats.harness_validated = true;
            stats.repaired_violations = static_cast<int>(report.violations.size());
            return GenerationResult{std::move(*repaired), stats};
        }
    }

    for (int index = 0; index < static_cast<int>(preset_.max_attempts); ++index) {
        ++stats.attempts;
        const auto seed = mix_seed(request.seed, attempt_salt + static_cast<std::uint64_t>(index));
        auto candidate = attempt(model_, clean, bars, seed, false);
        if (!candidate.has_value()) {
            continue;
        }

        const auto report = harness_.validate(*candidate);
        if (report.ok()) {
            stats.harness_validated = true;
            return GenerationResult{std::move(*candidate), stats};
        }

        auto repaired = harness_.repair(*candidate);
        if (repaired.has_value()) {
            stats.harness_validated = true;
            stats.repaired_violations = static_cast<int>(report.violations.size());
            return GenerationResult{std::move(*repaired), stats};
        }
    }

    // The model could not produce repairable harmony. Fall back to the
    // deterministic functional model so the session continues; this path is
    // part of the contract, not an error path.
    stats.used_fallback = true;
    const FunctionalHarmonyModel fallback;
    ++stats.attempts;
    auto candidate = attempt(fallback, request, bars, mix_seed(request.seed, fallback_salt), true);
    if (candidate.has_value()) {
        const auto report = harness_.validate(*candidate);
        if (report.ok()) {
            stats.harness_validated = true;
            return GenerationResult{std::move(*candidate), stats};
        }
        auto repaired = harness_.repair(*candidate);
        if (repaired.has_value()) {
            stats.harness_validated = true;
            stats.repaired_violations = static_cast<int>(report.violations.size());
            return GenerationResult{std::move(*repaired), stats};
        }
    }

    ++stats.attempts;
    auto safety = safety_progression(request.key, preset_, bars);
    auto repaired = harness_.repair(safety);
    if (repaired.has_value()) {
        stats.harness_validated = true;
        return GenerationResult{std::move(*repaired), stats};
    }
    return GenerationResult{std::move(safety), stats};
}

} // namespace selfsynth::generator
