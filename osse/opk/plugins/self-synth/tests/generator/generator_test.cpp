#include "selfsynth/engine/engine.hpp"
#include "selfsynth/generator/bias.hpp"
#include "selfsynth/generator/eighty.hpp"
#include "selfsynth/generator/functional_model.hpp"
#include "selfsynth/generator/generator.hpp"
#include "selfsynth/generator/sampler.hpp"
#include "selfsynth/generator/vocabulary.hpp"
#include "selfsynth/harness/harness.hpp"
#include "selfsynth/music/serialization.hpp"
#include "selfsynth/music/theory.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

using namespace selfsynth;
using namespace selfsynth::generator;

namespace {

auto key_c_major() -> music::Key {
    return music::Key{music::PitchClass::c, music::Mode::major};
}

auto request_for(std::uint64_t seed) -> GenerateRequest {
    GenerateRequest request;
    request.seed = seed;
    request.key = key_c_major();
    return request;
}

/// Terminates before emitting any chord, forcing the fallback path.
class EndOnlyModel final : public IModel {
  public:
    [[nodiscard]] auto id() const noexcept -> std::string_view override { return "end-only"; }
    [[nodiscard]] auto vocabulary_size() const noexcept -> std::size_t override {
        return token_count;
    }

    void logits(const ModelInput & /*input*/, std::span<float> out) const override {
        std::fill(out.begin(), out.end(), 0.0F);
        out[end_token] = 20.0F;
    }
};

/// Always proposes the dominant, so a harness that requires a tonic first has
/// real work to do.
class DominantModel final : public IModel {
  public:
    [[nodiscard]] auto id() const noexcept -> std::string_view override { return "dominant"; }
    [[nodiscard]] auto vocabulary_size() const noexcept -> std::size_t override {
        return token_count;
    }

    void logits(const ModelInput &input, std::span<float> out) const override {
        std::fill(out.begin(), out.end(), 0.0F);
        out[end_token] = -20.0F;
        const auto dominant = music::transpose_pitch_class(input.key.tonic(), 7);
        for (std::size_t token = 0; token < chord_token_count; ++token) {
            if (token_root(static_cast<TokenId>(token)) == dominant) {
                out[token] = 8.0F;
            }
        }
    }
};

/// A rule the generator's mask cannot know about: the first chord must be the
/// tonic. Repair rewrites it, proving harness corrections flow through.
class RequireTonicRule final : public harness::IRule {
  public:
    [[nodiscard]] auto id() const noexcept -> std::string_view override { return "tonic-first"; }

    void validate(const music::Progression &progression, const harness::Context & /*context*/,
                  std::vector<harness::Violation> &violations) const override {
        if (progression.events()[0].chord.root() != progression.key().tonic()) {
            violations.push_back(
                harness::Violation{harness::ViolationCode::key_membership, 0, "needs tonic"});
        }
    }

    auto repair(music::Key &key, std::vector<music::ChordEvent> &events,
                const harness::Context & /*context*/) const -> bool override {
        if (events[0].chord.root() == key.tonic()) {
            return false;
        }
        events[0].chord = music::Chord{key.tonic(), events[0].chord.quality()};
        events[0].voicing.reset();
        return true;
    }
};

class AlwaysViolatedRule final : public harness::IRule {
  public:
    [[nodiscard]] auto id() const noexcept -> std::string_view override { return "always"; }

    void validate(const music::Progression & /*progression*/, const harness::Context & /*context*/,
                  std::vector<harness::Violation> &violations) const override {
        violations.push_back(
            harness::Violation{harness::ViolationCode::key_membership, 0, "always violated"});
    }

    auto repair(music::Key & /*key*/, std::vector<music::ChordEvent> & /*events*/,
                const harness::Context & /*context*/) const -> bool override {
        return false;
    }
};

auto model_logits(const IModel &model, const ModelInput &input) -> std::array<float, token_count> {
    std::array<float, token_count> logits{};
    model.logits(input, logits);
    return logits;
}

} // namespace

TEST_CASE("Chord tokens round-trip through the vocabulary", "[generator][vocabulary]") {
    for (int root = 0; root < static_cast<int>(music::pitch_class_count); ++root) {
        for (int quality = 0; quality < static_cast<int>(music::chord_quality_count); ++quality) {
            const auto pitch = static_cast<music::PitchClass>(root);
            const auto chord_quality = static_cast<music::ChordQuality>(quality);
            const auto token = chord_token(pitch, chord_quality);
            const auto chord = token_chord(token);
            REQUIRE(chord.has_value());
            REQUIRE(chord->root() == pitch);
            REQUIRE(chord->quality() == chord_quality);
            REQUIRE(chord_token_id(*chord) == token);
            REQUIRE(parse_token(token_symbol(token)) == token);
        }
    }

    REQUIRE_FALSE(token_chord(end_token).has_value());
    REQUIRE(parse_token("<end>") == end_token);
    REQUIRE_FALSE(chord_token_id(music::Chord{music::PitchClass::c, music::ChordQuality::major,
                                              music::PitchClass::e})
                      .has_value());
}

TEST_CASE("Presets clamp untrusted values", "[generator][preset]") {
    Preset raw;
    raw.bars = 0;
    raw.phrase_bars = 99;
    raw.max_attempts = 0;

    const auto preset = sanitised(raw);
    REQUIRE(preset.bars == 1);
    REQUIRE(preset.phrase_bars == 1);
    REQUIRE(preset.max_attempts == 1);
    REQUIRE_FALSE(preset.qualities.empty());

    Preset too_long;
    too_long.bars = 1000;
    too_long.phrase_bars = 1000;
    too_long.max_attempts = 1000;
    const auto bounded = sanitised(too_long);
    REQUIRE(bounded.bars == 64);
    REQUIRE(bounded.phrase_bars == 64);
    REQUIRE(bounded.max_attempts == 16);
}

TEST_CASE("The token mask admits only in-key, palette qualities", "[generator][sampler]") {
    const auto preset = sanitised({});
    TokenMask mask{};
    allowed_tokens(key_c_major(), preset, mask);

    REQUIRE(mask[end_token]);
    REQUIRE(mask[chord_token(music::PitchClass::c, music::ChordQuality::major)]);
    REQUIRE(mask[chord_token(music::PitchClass::b, music::ChordQuality::halfDiminished7)]);
    REQUIRE_FALSE(mask[chord_token(music::PitchClass::cSharp, music::ChordQuality::major)]);
    REQUIRE_FALSE(mask[chord_token(music::PitchClass::c, music::ChordQuality::augmented)]);
}

TEST_CASE("Sampling never emits a masked token", "[generator][sampler]") {
    const auto preset = sanitised({});
    TokenMask mask{};
    allowed_tokens(key_c_major(), preset, mask);

    std::array<float, token_count> logits{};
    ConstrainedSampler sampler{1234};
    for (int draw = 0; draw < 256; ++draw) {
        const auto token = sampler.sample(logits, mask);
        REQUIRE(token.has_value());
        REQUIRE(mask[*token]);
    }
}

TEST_CASE("Sampling is reproducible from the seed", "[generator][sampler][determinism]") {
    const auto preset = sanitised({});
    TokenMask mask{};
    allowed_tokens(key_c_major(), preset, mask);

    std::array<float, token_count> logits{};
    for (std::size_t token = 0; token < token_count; ++token) {
        logits[token] = static_cast<float>(token % 7U) * 0.25F;
    }

    ConstrainedSampler first{99};
    ConstrainedSampler second{99};
    for (int draw = 0; draw < 64; ++draw) {
        REQUIRE(first.sample(logits, mask) == second.sample(logits, mask));
    }

    ConstrainedSampler different{100};
    int differences = 0;
    ConstrainedSampler baseline{99};
    for (int draw = 0; draw < 64; ++draw) {
        if (baseline.sample(logits, mask) != different.sample(logits, mask)) {
            ++differences;
        }
    }
    REQUIRE(differences > 0);
}

TEST_CASE("An all-masked vocabulary yields no token", "[generator][sampler]") {
    TokenMask mask{};
    std::array<float, token_count> logits{};
    ConstrainedSampler sampler{7};
    REQUIRE_FALSE(sampler.sample(logits, mask).has_value());
}

TEST_CASE("Taste bias moves harmonic colour without touching the model", "[generator][bias]") {
    const std::vector<TokenId> history{
        chord_token(music::PitchClass::c, music::ChordQuality::major)};
    const ModelInput input{key_c_major(), history, 4, 1, false};

    const auto triad = chord_token(music::PitchClass::c, music::ChordQuality::major);
    const auto seventh = chord_token(music::PitchClass::c, music::ChordQuality::major7);
    const auto ninth = chord_token(music::PitchClass::c, music::ChordQuality::major9);

    std::array<float, token_count> coloured{};
    taste::TasteBias rich;
    rich.harmonic_colour = 1.0;
    apply_taste_bias(coloured, input, rich);
    REQUIRE(coloured[seventh] > coloured[triad]);
    REQUIRE(coloured[ninth] > coloured[seventh]);

    std::array<float, token_count> plain{};
    taste::TasteBias bare;
    bare.harmonic_colour = 0.0;
    apply_taste_bias(plain, input, bare);
    REQUIRE(plain[triad] > plain[seventh]);
}

TEST_CASE("The 80s composer keeps an authored one-bar harmonic rhythm", "[generator][eighty]") {
    GenerateRequest request;
    request.key = key_c_major();
    // Density is the learned harmonic-rhythm control: full density asks for one
    // chord per bar, and that must hold for every seed, not one lucky template.
    request.taste.chord_density = 1.0;

    const auto universal = harness::Harness::universal();

    for (std::uint64_t seed = 0; seed < 8; ++seed) {
        request.seed = seed;
        const auto progression = compose_eighty(request, 8);
        REQUIRE(progression.bars() == 8);
        REQUIRE(progression.events().size() == 8);
        for (const auto &event : progression.events()) {
            REQUIRE(event.bars == 1);
            REQUIRE(event.voicing.has_value());
        }

        // Close voicings are the composer's aim; the harness is what guarantees
        // the contract, so accept a repair here and require a valid result.
        auto candidate = progression;
        if (!universal.validate(candidate).ok()) {
            const auto repaired = universal.repair(candidate);
            REQUIRE(repaired.has_value());
            candidate = *repaired;
        }
        REQUIRE(universal.validate(candidate).ok());
    }
}

namespace {

/// Coarse harmonic-colour rank used to prove the learned control has an effect.
[[nodiscard]] auto quality_richness(music::ChordQuality quality) noexcept -> int {
    switch (quality) {
    case music::ChordQuality::major:
    case music::ChordQuality::minor:
    case music::ChordQuality::diminished:
    case music::ChordQuality::augmented:
    case music::ChordQuality::sus2:
    case music::ChordQuality::sus4:
        return 0;
    case music::ChordQuality::major6:
    case music::ChordQuality::minor6:
    case music::ChordQuality::add9:
        return 1;
    case music::ChordQuality::major7:
    case music::ChordQuality::minor7:
    case music::ChordQuality::dominant7:
    case music::ChordQuality::minorMajor7:
    case music::ChordQuality::halfDiminished7:
    case music::ChordQuality::diminished7:
    case music::ChordQuality::dominant7sus4:
        return 2;
    default:
        return 3;
    }
}

[[nodiscard]] auto mean_richness(double colour) -> double {
    GenerateRequest request;
    request.key = key_c_major();
    request.taste.harmonic_colour = colour;

    auto total = 0.0;
    auto count = 0;
    for (std::uint64_t seed = 0; seed < 64; ++seed) {
        request.seed = seed;
        const auto progression = compose_eighty(request, 8);
        for (const auto &event : progression.events()) {
            total += static_cast<double>(quality_richness(event.chord.quality()));
            ++count;
        }
    }
    REQUIRE(count > 0);
    return total / static_cast<double>(count);
}

[[nodiscard]] auto mean_root_motion(double motion) -> double {
    GenerateRequest request;
    request.key = key_c_major();
    request.taste.root_motion = motion;

    auto total = 0.0;
    auto count = 0;
    for (std::uint64_t seed = 0; seed < 64; ++seed) {
        request.seed = seed;
        const auto progression = compose_eighty(request, 8);
        const auto events = progression.events();
        for (std::size_t index = 0; index < events.size(); ++index) {
            const auto current = static_cast<int>(events[index].chord.root());
            const auto next = static_cast<int>(events[(index + 1) % events.size()].chord.root());
            const auto difference = std::abs(current - next);
            total += static_cast<double>(std::min(difference, 12 - difference));
            ++count;
        }
    }
    REQUIRE(count > 0);
    return total / static_cast<double>(count);
}

[[nodiscard]] auto mean_chords_per_bar(double density) -> double {
    GenerateRequest request;
    request.key = key_c_major();
    request.taste.chord_density = density;

    auto total = 0.0;
    auto count = 0;
    for (std::uint64_t seed = 0; seed < 64; ++seed) {
        request.seed = seed;
        const auto progression = compose_eighty(request, 8);
        total += static_cast<double>(progression.events().size()) /
                 static_cast<double>(progression.bars());
        ++count;
    }
    REQUIRE(count > 0);
    return total / static_cast<double>(count);
}

} // namespace

TEST_CASE("The 80s composer follows learned harmonic colour", "[generator][eighty][taste]") {
    const auto plain = mean_richness(0.0);
    const auto stock = mean_richness(0.5);
    const auto rich = mean_richness(1.0);

    REQUIRE(rich > stock);
    REQUIRE(stock > plain);
}

TEST_CASE("The 80s composer follows learned root motion", "[generator][eighty][taste]") {
    REQUIRE(mean_root_motion(1.0) > mean_root_motion(0.0));
}

TEST_CASE("The 80s composer follows learned chord density", "[generator][eighty][taste]") {
    REQUIRE(mean_chords_per_bar(1.0) > mean_chords_per_bar(0.0));
}

TEST_CASE("The 80s composer is deterministic and harness-valid for extreme taste",
          "[generator][eighty][taste][determinism]") {
    // Exactly the plugin's path: the authored composer, then the harness.
    const FunctionalHarmonyModel model;
    const Generator generator{model, harness::Harness::universal(), Preset{}, true};

    taste::TasteBias extreme;
    extreme.harmonic_colour = 1.0;
    extreme.root_motion = 1.0;
    extreme.chord_density = 1.0;

    for (std::uint64_t seed = 0; seed < 32; ++seed) {
        GenerateRequest request;
        request.seed = seed;
        request.key = key_c_major();
        request.taste = extreme;

        const auto first = generator.generate(request);
        const auto second = generator.generate(request);
        REQUIRE(first.stats.harness_validated);
        REQUIRE(first.progression == second.progression);
    }
}

TEST_CASE("The functional model is deterministic and key-aware", "[generator][model]") {
    FunctionalHarmonyModel model;
    REQUIRE(model.vocabulary_size() == token_count);

    ModelInput input{};
    input.key = key_c_major();

    const auto first = model_logits(model, input);
    const auto second = model_logits(model, input);
    REQUIRE(first == second);

    for (const auto value : first) {
        REQUIRE(std::isfinite(value));
    }
    REQUIRE(first[chord_token(music::PitchClass::c, music::ChordQuality::major7)] >
            first[chord_token(music::PitchClass::cSharp, music::ChordQuality::major)]);
}

TEST_CASE("Same seed and preset reproduce an identical progression", "[generator][determinism]") {
    const FunctionalHarmonyModel model;
    const Generator generator{model, harness::Harness::universal(), Preset{}};

    const auto first = generator.generate(request_for(4242));
    const auto second = generator.generate(request_for(4242));

    REQUIRE(first.stats.harness_validated);
    REQUIRE(first.progression == second.progression);
    REQUIRE(music::serialize(first.progression) == music::serialize(second.progression));
    REQUIRE(first.stats.attempts == second.stats.attempts);
    REQUIRE(first.stats.repaired_violations == second.stats.repaired_violations);
}

TEST_CASE("Different seeds explore different progressions", "[generator][determinism]") {
    const FunctionalHarmonyModel model;
    const Generator generator{model, harness::Harness::universal(), Preset{}};

    std::set<std::string> distinct;
    for (std::uint64_t seed = 0; seed < 16; ++seed) {
        distinct.insert(music::serialize(generator.generate(request_for(seed)).progression));
    }
    REQUIRE(distinct.size() > 1);
}

TEST_CASE("Every generated progression reaches the engine valid", "[generator][property]") {
    const FunctionalHarmonyModel model;
    Preset preset;
    preset.bars = 8;
    const Generator generator{model, harness::Harness::universal(), preset};
    const auto harness = harness::Harness::universal();

    for (std::uint64_t seed = 0; seed < 200; ++seed) {
        const auto result = generator.generate(request_for(seed));
        REQUIRE(result.stats.harness_validated);
        REQUIRE(harness.validate(result.progression).ok());
        REQUIRE(result.progression.bars() >= 1);
        REQUIRE(result.progression.bars() <= preset.bars);
        REQUIRE_FALSE(result.progression.events().empty());
        for (const auto &event : result.progression.events()) {
            REQUIRE(event.bars >= 1);
            REQUIRE(event.voicing.has_value());
        }
    }
}

TEST_CASE("Harness repair corrects model output before it is accepted", "[generator][harness]") {
    const DominantModel model;
    std::vector<std::unique_ptr<harness::IRule>> rules;
    rules.push_back(std::make_unique<RequireTonicRule>());

    Preset preset;
    preset.max_attempts = 2;
    const Generator generator{model, harness::Harness{harness::Context{}, std::move(rules)},
                              preset};
    const auto result = generator.generate(request_for(11));

    REQUIRE(result.stats.harness_validated);
    REQUIRE(result.stats.repaired_violations >= 1);
    REQUIRE(result.progression.events()[0].chord.root() == key_c_major().tonic());
}

TEST_CASE("An exhausted model falls back and still produces valid harmony",
          "[generator][fallback]") {
    const EndOnlyModel model;
    Preset preset;
    preset.max_attempts = 2;
    // Universal context max_bars must not be exceeded by the fallback.
    harness::Context context;
    context.max_bars = 8;
    const Generator generator{model, harness::Harness::universal(context), preset};

    const auto result = generator.generate(request_for(5));

    REQUIRE(result.stats.used_fallback);
    REQUIRE(result.stats.harness_validated);
    REQUIRE(result.stats.attempts <= 4);
    REQUIRE_FALSE(result.progression.events().empty());
    REQUIRE(result.stats.repaired_violations >= 0);
}

TEST_CASE("A rejecting harness is bounded and reported, never looped",
          "[generator][fallback][safety]") {
    std::vector<std::unique_ptr<harness::IRule>> rules;
    rules.push_back(std::make_unique<AlwaysViolatedRule>());

    const FunctionalHarmonyModel model;
    Preset preset;
    preset.max_attempts = 3;
    const Generator generator{model, harness::Harness{harness::Context{}, std::move(rules)},
                              preset};

    const auto first = generator.generate(request_for(1));
    const auto second = generator.generate(request_for(1));

    REQUIRE_FALSE(first.stats.harness_validated);
    REQUIRE(first.stats.attempts <= 3 + 2);
    REQUIRE_FALSE(first.progression.events().empty());
    REQUIRE(first.progression == second.progression);
    REQUIRE(first.stats.attempts == second.stats.attempts);
}

TEST_CASE("Voiced progressions hand off to the engine deterministically", "[generator][handoff]") {
    const FunctionalHarmonyModel model;
    Preset preset;
    preset.bars = 4;
    const Generator generator{model, harness::Harness::universal(), preset};
    const auto result = generator.generate(request_for(2024));
    REQUIRE(result.stats.harness_validated);

    const auto render = [&result]() {
        engine::Engine audio{engine::EngineConfig{48000.0, 8, 321}};
        audio.set_master_gain(0.7F);
        for (const auto &event : result.progression.events()) {
            const auto voicing =
                event.voicing.has_value() ? event.voicing : music::chord_to_notes(event.chord, 48);
            REQUIRE(voicing.has_value());
            for (const auto note : voicing->notes()) {
                audio.note_on(note.midi(), 0.7F);
            }
        }

        constexpr int frames = 24000;
        constexpr int block = 128;
        std::vector<float> left(frames, 0.0F);
        std::vector<float> right(frames, 0.0F);
        for (int offset = 0; offset < frames; offset += block) {
            const auto count = std::min(block, frames - offset);
            audio.render(left.data() + offset, right.data() + offset, count);
        }
        return std::pair{std::move(left), std::move(right)};
    };

    const auto first = render();
    const auto second = render();
    REQUIRE(first.first == second.first);
    REQUIRE(first.second == second.second);

    double energy = 0.0;
    for (const auto sample : first.first) {
        REQUIRE(std::isfinite(sample));
        energy += static_cast<double>(sample) * sample;
    }
    REQUIRE(std::sqrt(energy / static_cast<double>(first.first.size())) > 1.0e-4);
}

TEST_CASE("ConstrainedSampler samples when fewer than top_k tokens are valid",
          "[generator][sampler]") {
    TokenMask mask{};
    mask.fill(false);
    const auto c_maj = chord_token(music::PitchClass::c, music::ChordQuality::major);
    const auto g_maj = chord_token(music::PitchClass::g, music::ChordQuality::major);
    mask[c_maj] = true;
    mask[g_maj] = true;

    std::array<float, token_count> logits{};
    logits.fill(-100.0F);
    logits[c_maj] = 2.0F;
    logits[g_maj] = 1.5F;

    SamplingConfig config{};
    config.top_k = 8U;
    ConstrainedSampler sampler{12345, config};
    const auto sampled = sampler.sample(logits, mask);
    REQUIRE(sampled.has_value());
    REQUIRE((*sampled == c_maj || *sampled == g_maj));
}
