#include "selfsynth/engine/engine.hpp"
#include "selfsynth/generator/functional_model.hpp"
#include "selfsynth/generator/generator.hpp"
#include "selfsynth/harness/harness.hpp"
#include "selfsynth/music/serialization.hpp"
#include "selfsynth/taste/mapper.hpp"
#include "selfsynth/taste/profile.hpp"

#include "support/render.hpp"
#include "support/wav.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

using namespace selfsynth;
using Approx = Catch::Approx;

// ── helpers ──────────────────────────────────────────────────────────────────

namespace {

auto make_generator(int bars = 4) -> generator::Generator {
    static generator::FunctionalHarmonyModel model;
    generator::Preset preset;
    preset.bars = bars;
    preset.phrase_bars = bars;
    return generator::Generator{model, harness::Harness::universal(), preset};
}

/// Run `count` generate calls with the given bias and collect serialised
/// progressions into a set-like vector (unique only, preserving first
/// occurrence order).
auto collect_progressions(const taste::TasteBias &bias,
                          int count = 20) -> std::vector<std::string> {
    auto gen = make_generator(4);
    std::vector<std::string> out;
    for (int i = 0; i < count; ++i) {
        generator::GenerateRequest req;
        req.seed = static_cast<std::uint64_t>(i);
        req.key = music::Key{music::PitchClass::c, music::Mode::major};
        req.taste = bias;
        const auto result = gen.generate(req);
        out.push_back(music::serialize(result.progression));
    }
    return out;
}

} // namespace

// ── Profile tests ─────────────────────────────────────────────────────────────

TEST_CASE("Empty profile returns neutral prior", "[taste][profile]") {
    taste::Profile profile;
    const auto prior = profile.profile_prior();
    const taste::TasteBias neutral{};
    REQUIRE(prior == neutral);
}

TEST_CASE("Profile weighted mean is correct", "[taste][profile]") {
    taste::Profile profile;
    taste::TasteBias high;
    high.harmonic_colour = 1.0;
    high.temperature = 1.0;

    taste::TasteBias low;
    low.harmonic_colour = 0.0;
    low.temperature = 0.0;

    // weight 3 : weight 1 → expected mean = 0.75
    profile.promote(high, 3);
    profile.promote(low, 1);

    const auto prior = profile.profile_prior();
    REQUIRE(prior.harmonic_colour == Approx(0.75));
    REQUIRE(prior.temperature == Approx(0.75));
}

TEST_CASE("Profile remove subtracts the correct entry", "[taste][profile]") {
    taste::Profile profile;
    taste::TasteBias a;
    a.harmonic_colour = 1.0;
    taste::TasteBias b;
    b.harmonic_colour = 0.0;

    profile.promote(a, 1);
    profile.promote(b, 1);
    REQUIRE(profile.entry_count() == 2);
    REQUIRE(profile.profile_prior().harmonic_colour == Approx(0.5));

    profile.remove(0); // remove entry `a`
    REQUIRE(profile.entry_count() == 1);
    REQUIRE(profile.profile_prior().harmonic_colour == Approx(0.0));
}

TEST_CASE("Profile out-of-range remove is a no-op", "[taste][profile]") {
    taste::Profile profile;
    profile.promote(taste::TasteBias{}, 1);
    profile.remove(99);
    REQUIRE(profile.entry_count() == 1);
}

TEST_CASE("Profile clear resets to neutral", "[taste][profile]") {
    taste::Profile profile;
    taste::TasteBias bias;
    bias.harmonic_colour = 0.9;
    profile.promote(bias, 5);
    profile.clear();
    REQUIRE(profile.empty());
    REQUIRE(profile.profile_prior() == taste::TasteBias{});
}

TEST_CASE("Profile set_entries and equality", "[taste][profile]") {
    taste::Profile profile_a;
    taste::Profile profile_b;

    taste::TasteBias bias;
    bias.swing = 0.8;
    profile_a.promote(bias, 2);

    profile_b.set_entries(profile_a.entries());
    REQUIRE(profile_a == profile_b);
}

// ── FeedbackMapper tests ──────────────────────────────────────────────────────

TEST_CASE("Mapper starts at the given prior", "[taste][mapper]") {
    taste::TasteBias prior;
    prior.harmonic_colour = 0.3;
    taste::FeedbackMapper mapper{prior};
    REQUIRE(mapper.bias().harmonic_colour == Approx(0.3));
}

TEST_CASE("Each button press nudges its dimensions in the correct direction",
          "[taste][mapper][behavior]") {
    taste::Profile profile;
    {
        taste::FeedbackMapper mapper;
        const auto before = mapper.bias().brightness;
        mapper.apply(taste::Button::mix, profile);
        REQUIRE(mapper.bias().brightness > before);
        REQUIRE(mapper.bias().width > 0.5); // neutral start
    }
    {
        taste::FeedbackMapper mapper;
        const auto before = mapper.bias().harmonic_colour;
        mapper.apply(taste::Button::vibe, profile);
        REQUIRE(mapper.bias().harmonic_colour > before);
        REQUIRE(mapper.bias().temperature > 0.7); // default is 0.7
    }
    {
        taste::FeedbackMapper mapper;
        mapper.apply(taste::Button::chords, profile);
        REQUIRE(mapper.bias().harmonic_colour > 0.5);
        REQUIRE(mapper.bias().chord_density > 0.5);
    }
    {
        taste::FeedbackMapper mapper;
        mapper.apply(taste::Button::bop, profile);
        REQUIRE(mapper.bias().swing > 0.0);
        REQUIRE(mapper.bias().root_motion > 0.5);
    }
    {
        taste::FeedbackMapper mapper;
        mapper.apply(taste::Button::feel, profile);
        REQUIRE(mapper.bias().key_lift > 0.0);
        REQUIRE(mapper.bias().swing > 0.0);
    }
}

TEST_CASE("Steps decay geometrically with press count", "[taste][mapper]") {
    taste::Profile profile;
    taste::FeedbackMapper mapper;

    // First two 'chords' presses; each increments harmonic_colour.
    const auto before = mapper.bias().harmonic_colour;
    mapper.apply(taste::Button::chords, profile);
    const auto step1 = mapper.bias().harmonic_colour - before;

    const auto after1 = mapper.bias().harmonic_colour;
    mapper.apply(taste::Button::chords, profile);
    const auto step2 = mapper.bias().harmonic_colour - after1;

    // Second step must be strictly smaller (decay < 1).
    REQUIRE(step2 < step1);
    REQUIRE(mapper.press_count(taste::Button::chords) == 2);
}

TEST_CASE("Bias values are clamped to [0, 1]", "[taste][mapper]") {
    taste::Profile profile;
    taste::FeedbackMapper mapper;
    // Drive brightness to the ceiling with many presses.
    for (int i = 0; i < 50; ++i) {
        mapper.apply(taste::Button::mix, profile);
    }
    REQUIRE(mapper.bias().brightness <= 1.0);
    REQUIRE(mapper.bias().width <= 1.0);
}

TEST_CASE("Reset returns bias exactly to the new prior", "[taste][mapper]") {
    taste::Profile profile;
    taste::FeedbackMapper mapper;
    mapper.apply(taste::Button::chords, profile);
    mapper.apply(taste::Button::bop, profile);

    taste::TasteBias new_prior;
    new_prior.harmonic_colour = 0.8;
    mapper.reset(new_prior);

    REQUIRE(mapper.bias() == new_prior);
    REQUIRE(mapper.press_count(taste::Button::chords) == 0);
    REQUIRE(mapper.press_count(taste::Button::bop) == 0);
}

TEST_CASE("Keep promotes bias into the profile without changing it", "[taste][mapper][profile]") {
    taste::Profile profile;
    taste::TasteBias prior;
    prior.harmonic_colour = 0.7;
    taste::FeedbackMapper mapper{prior};

    mapper.apply(taste::Button::chords, profile); // shift bias first
    const auto bias_before_keep = mapper.bias();
    mapper.apply(taste::Button::keep, profile);

    // Bias unchanged by keep
    REQUIRE(mapper.bias() == bias_before_keep);
    // Profile now has one entry
    REQUIRE(profile.entry_count() == 1);
    REQUIRE(profile.entries().front().bias == bias_before_keep);
}

// ── Behavioral / audio-level tests ───────────────────────────────────────────

TEST_CASE("Scripted 'chords' feedback stream shifts harmonic output", "[taste][behavior][audio]") {
    // Apply many 'chords' presses so harmonic_colour and chord_density are
    // pushed high. The output distribution should differ from the neutral prior.
    taste::Profile profile;
    taste::FeedbackMapper mapper;

    // 8 presses: harmonic_colour should be clearly above 0.5.
    for (int i = 0; i < 8; ++i) {
        mapper.apply(taste::Button::chords, profile);
    }
    const auto biased = mapper.bias();
    REQUIRE(biased.harmonic_colour > 0.6);
    REQUIRE(biased.chord_density > 0.6);

    // Generate with neutral vs biased and count differences.
    const auto neutral_results = collect_progressions(taste::TasteBias{});
    const auto biased_results = collect_progressions(biased);

    int differences = 0;
    for (std::size_t i = 0; i < neutral_results.size(); ++i) {
        if (neutral_results[i] != biased_results[i]) {
            ++differences;
        }
    }
    // At least half the progressions must differ for the shift to be meaningful.
    REQUIRE(differences >= static_cast<int>(neutral_results.size()) / 2);
}

TEST_CASE("Scripted 'bop' feedback stream shifts groove output", "[taste][behavior][audio]") {
    taste::Profile profile;
    taste::FeedbackMapper mapper;

    for (int i = 0; i < 8; ++i) {
        mapper.apply(taste::Button::bop, profile);
    }
    const auto biased = mapper.bias();
    REQUIRE(biased.swing > 0.0);
    REQUIRE(biased.root_motion > 0.6);

    const auto neutral_results = collect_progressions(taste::TasteBias{});
    const auto biased_results = collect_progressions(biased);

    int differences = 0;
    for (std::size_t i = 0; i < neutral_results.size(); ++i) {
        if (neutral_results[i] != biased_results[i]) {
            ++differences;
        }
    }
    REQUIRE(differences >= static_cast<int>(neutral_results.size()) / 2);
}

TEST_CASE("Full reset produces identical output to a fresh session", "[taste][behavior][reset]") {
    taste::Profile profile;
    taste::FeedbackMapper mapper;

    // Apply mixed feedback.
    mapper.apply(taste::Button::chords, profile);
    mapper.apply(taste::Button::bop, profile);
    mapper.apply(taste::Button::vibe, profile);
    mapper.apply(taste::Button::mix, profile);

    // Reset to the neutral prior.
    mapper.reset(taste::TasteBias{});
    REQUIRE(mapper.bias() == taste::TasteBias{});

    // Output with the reset bias must match a never-touched neutral bias.
    const auto after_reset = collect_progressions(mapper.bias());
    const auto fresh = collect_progressions(taste::TasteBias{});
    REQUIRE(after_reset == fresh);
}

TEST_CASE("No-input leaves bias at the prior (never negative)", "[taste][behavior][no-input]") {
    // If nothing is pressed, the bias must equal the prior exactly.
    taste::FeedbackMapper mapper;
    const taste::TasteBias neutral{};
    REQUIRE(mapper.bias() == neutral);

    // All dimensions must remain >= 0 (the neutral value for each dim).
    REQUIRE(mapper.bias().harmonic_colour >= 0.0);
    REQUIRE(mapper.bias().root_motion >= 0.0);
    REQUIRE(mapper.bias().chord_density >= 0.0);
    REQUIRE(mapper.bias().key_lift >= 0.0);
    REQUIRE(mapper.bias().swing >= 0.0);
    REQUIRE(mapper.bias().brightness >= 0.0);
    REQUIRE(mapper.bias().width >= 0.0);
    REQUIRE(mapper.bias().temperature >= 0.0);
}

TEST_CASE("Profile prior propagates into a new session's output", "[taste][profile][behavior]") {
    // Keep two progressions under a strongly biased mapper.
    // The profile prior should shift a fresh session's output vs neutral.
    taste::Profile profile;
    taste::FeedbackMapper mapper;

    taste::TasteBias biased_start;
    biased_start.harmonic_colour = 0.95;
    biased_start.chord_density = 0.9;
    mapper.reset(biased_start);

    // Simulate two keeps → two entries in the profile.
    mapper.apply(taste::Button::keep, profile);
    mapper.apply(taste::Button::keep, profile);
    // Two keeps of the same bias are one observation with weight 2.
    REQUIRE(profile.entry_count() == 1);
    REQUIRE(profile.total_weight() == 2);

    const auto prior = profile.profile_prior();
    REQUIRE(prior.harmonic_colour == Approx(biased_start.harmonic_colour));
    REQUIRE(prior.chord_density == Approx(biased_start.chord_density));

    // A new session seeded from the profile prior vs neutral produces different
    // output (distribution shift, not exact equality required).
    const auto profile_results = collect_progressions(prior);
    const auto neutral_results = collect_progressions(taste::TasteBias{});

    int differences = 0;
    for (std::size_t i = 0; i < profile_results.size(); ++i) {
        if (profile_results[i] != neutral_results[i]) {
            ++differences;
        }
    }
    REQUIRE(differences >= static_cast<int>(profile_results.size()) / 2);
}

// ── Learning-loop audit regressions ─────────────────────────────────────────
// Each case below pins a defect found in the feedback unit before it was
// prepared for real use; see docs/TASTE-AUDIT.md for the finding it covers.

TEST_CASE("Taste sanitation replaces hostile values with neutral ones",
          "[taste][sanitise][bounds]") {
    taste::TasteBias hostile;
    hostile.harmonic_colour = std::numeric_limits<double>::quiet_NaN();
    hostile.root_motion = std::numeric_limits<double>::infinity();
    hostile.chord_density = -2.0;
    hostile.key_lift = 7.0;
    hostile.temperature = -std::numeric_limits<double>::infinity();

    const auto clean = taste::sanitise(hostile);
    REQUIRE(std::isfinite(clean.harmonic_colour));
    REQUIRE(std::isfinite(clean.root_motion));
    REQUIRE(std::isfinite(clean.temperature));
    // Non-finite is an absent opinion, not an extreme one.
    REQUIRE(clean.harmonic_colour == Approx(0.5));
    REQUIRE(clean.root_motion == Approx(0.5));
    REQUIRE(clean.temperature == Approx(0.7));
    // Finite out-of-range values clamp to the legal edge.
    REQUIRE(clean.chord_density == Approx(0.0));
    REQUIRE(clean.key_lift == Approx(1.0));
}

TEST_CASE("Repeated keeps merge into one weighted observation", "[taste][profile][bounds]") {
    taste::Profile profile;
    taste::TasteBias bias;
    bias.harmonic_colour = 0.9;

    profile.promote(bias, 1);
    profile.promote(bias, 1);

    REQUIRE(profile.entry_count() == 1);
    REQUIRE(profile.total_weight() == 2);
    REQUIRE(profile.profile_prior().harmonic_colour == Approx(0.9));
}

TEST_CASE("The profile pool is bounded and evicts the oldest observation",
          "[taste][profile][bounds]") {
    taste::Profile profile{8};
    for (int index = 0; index < 20; ++index) {
        taste::TasteBias bias;
        bias.swing = static_cast<double>(index) / 19.0;
        profile.promote(bias, 1);
    }

    REQUIRE(profile.capacity() == 8);
    REQUIRE(profile.entry_count() == 8);
    REQUIRE(profile.entries().back().bias.swing == Approx(1.0));
    REQUIRE(profile.entries().front().bias.swing > 0.5); // only recent keeps remain
    REQUIRE(profile.total_weight() == 8);
}

TEST_CASE("Loading a profile drops corrupt entries and sanitises values",
          "[taste][profile][bounds]") {
    taste::Profile profile;
    taste::TasteBias nan_bias;
    nan_bias.harmonic_colour = std::numeric_limits<double>::quiet_NaN();

    profile.set_entries({
        {nan_bias, 4},            // NaN becomes neutral; weight is valid
        {taste::TasteBias{}, 0},  // zero weight is corrupt storage
        {taste::TasteBias{}, -7}, // negative weight is corrupt storage
        {taste::TasteBias{}, 2},  // merges with the sanitised snapshot above
    });

    REQUIRE(profile.entry_count() == 1);
    REQUIRE(profile.total_weight() == 6);
    const auto prior = profile.profile_prior();
    REQUIRE(std::isfinite(prior.harmonic_colour));
    REQUIRE(prior.harmonic_colour == Approx(0.5));
}

TEST_CASE("An out-of-range button is ignored, not indexed", "[taste][mapper][bounds]") {
    taste::Profile profile;
    taste::FeedbackMapper mapper;
    const auto before = mapper.bias();
    const auto bogus = static_cast<taste::Button>(200);

    mapper.apply(bogus, profile);

    REQUIRE(mapper.bias() == before);
    REQUIRE(profile.empty());
    REQUIRE(mapper.press_count(bogus) == 0);
}

TEST_CASE("reset() without an argument returns to the session prior", "[taste][mapper][reset]") {
    taste::TasteBias prior;
    prior.harmonic_colour = 0.8;
    prior.width = 0.2;

    taste::Profile profile;
    taste::FeedbackMapper mapper{prior};
    mapper.apply(taste::Button::chords, profile);
    mapper.apply(taste::Button::mix, profile);
    REQUIRE_FALSE(mapper.bias() == prior);

    mapper.reset();

    REQUIRE(mapper.bias() == prior);
    REQUIRE(mapper.prior() == prior);
    REQUIRE(mapper.press_count(taste::Button::chords) == 0);
    REQUIRE(mapper.dimension_press_count(taste::Dimension::harmonic_colour) == 0);
}

TEST_CASE("Buttons that share a dimension share its diminishing returns",
          "[taste][mapper][decay]") {
    taste::Profile profile;
    taste::FeedbackMapper mapper;

    const auto advance = [&](taste::Button button) {
        const auto before = mapper.bias().harmonic_colour;
        mapper.apply(button, profile);
        return mapper.bias().harmonic_colour - before;
    };

    const auto first = advance(taste::Button::chords);
    for (int index = 0; index < 8; ++index) {
        (void)advance(index % 2 == 0 ? taste::Button::vibe : taste::Button::chords);
    }
    const auto later = advance(taste::Button::chords);

    REQUIRE(first > 0.0);
    REQUIRE(later < first);
    // One decay curve for harmonic_colour across both of its buttons.
    REQUIRE(mapper.dimension_press_count(taste::Dimension::harmonic_colour) == 10);
    REQUIRE(mapper.press_count(taste::Button::chords) == 6);
}

// ── Audio-level learning tests ───────────────────────────────────────────────
// These close the loop the audit was about: a learned bias must change
// rendered audio, and a reset must restore bit-identical neutral audio.

namespace {

/// Render a fixed C-major triad with the tilt the plugin worker derives from a
/// learned bias (brightness/width/character), so the test exercises the
/// production wiring rather than an arbitrary tilt.
auto render_triad_with_bias(const taste::TasteBias &bias) -> test_support::StereoClip {
    engine::Engine audio{engine::EngineConfig{48000.0, 8, 55}};
    audio.set_master_gain(0.6F);
    audio.set_style_tilt(engine::StyleTilt{bias.brightness, bias.width, bias.harmonic_colour});
    audio.note_on(60, 0.8F);
    audio.note_on(64, 0.8F);
    audio.note_on(67, 0.8F);

    test_support::StereoClip clip;
    constexpr int frames = static_cast<int>(selfsynth::engine::default_sample_rate);
    clip.left.resize(static_cast<std::size_t>(frames));
    clip.right.resize(static_cast<std::size_t>(frames));
    constexpr int block_size = 128;
    for (int offset = 0; offset < frames; offset += block_size) {
        audio.render(clip.left.data() + offset, clip.right.data() + offset, block_size);
    }
    return clip;
}

auto clip_side_energy(const test_support::StereoClip &clip) -> double {
    double energy = 0.0;
    for (std::size_t index = 0; index < clip.left.size(); ++index) {
        const auto side = static_cast<double>(clip.left[index] - clip.right[index]);
        energy += side * side;
    }
    return std::sqrt(energy / static_cast<double>(clip.left.size()));
}

/// Render the same seeds under two biases through the engine and count the
/// clips that differ at the sample level.
auto count_differing_clips(const taste::TasteBias &first, const taste::TasteBias &second,
                           int count = 8) -> int {
    auto gen = make_generator(4);
    int differences = 0;
    for (int index = 0; index < count; ++index) {
        generator::GenerateRequest request;
        request.seed = static_cast<std::uint64_t>(index);
        request.key = music::Key{music::PitchClass::c, music::Mode::major};

        request.taste = first;
        const auto first_clip = test_support::render_progression(gen.generate(request).progression);

        request.taste = second;
        const auto second_clip =
            test_support::render_progression(gen.generate(request).progression);

        if (first_clip != second_clip) {
            ++differences;
        }
    }
    return differences;
}

} // namespace

TEST_CASE("Learned MIX bias brightens and widens rendered audio", "[taste][behavior][audio][mix]") {
    taste::Profile profile;
    taste::FeedbackMapper mapper;
    for (int press = 0; press < 10; ++press) {
        mapper.apply(taste::Button::mix, profile);
    }
    const auto biased = mapper.bias();
    REQUIRE(biased.brightness > 0.6);
    REQUIRE(biased.width > 0.6);

    const auto neutral_clip = render_triad_with_bias(taste::TasteBias{});
    const auto biased_clip = render_triad_with_bias(biased);

    // The learned tilt reaches the voice filter and the stereo field.
    REQUIRE(test_support::goertzel_power(biased_clip.left, 5000.0, selfsynth::engine::default_sample_rate) >
            test_support::goertzel_power(neutral_clip.left, 5000.0, 48000.0));
    REQUIRE(clip_side_energy(biased_clip) > clip_side_energy(neutral_clip));
}

TEST_CASE("Learned CHORDS bias changes rendered harmony", "[taste][behavior][audio][chords]") {
    taste::Profile profile;
    taste::FeedbackMapper mapper;
    for (int press = 0; press < 8; ++press) {
        mapper.apply(taste::Button::chords, profile);
    }
    const auto biased = mapper.bias();
    REQUIRE(biased.harmonic_colour > 0.6);
    REQUIRE(biased.chord_density > 0.6);

    // The learned harmony must reach the speakers, not just the serializer.
    REQUIRE(count_differing_clips(taste::TasteBias{}, biased) >= 4);
}

TEST_CASE("Reset restores bit-identical neutral audio", "[taste][behavior][audio][reset]") {
    taste::Profile profile;
    taste::FeedbackMapper mapper;
    mapper.apply(taste::Button::chords, profile);
    mapper.apply(taste::Button::bop, profile);
    mapper.apply(taste::Button::mix, profile);
    mapper.reset(taste::TasteBias{});

    // Same seeds, reset bias vs never-touched neutral: identical samples.
    REQUIRE(count_differing_clips(mapper.bias(), taste::TasteBias{}) == 0);
    REQUIRE(render_triad_with_bias(mapper.bias()) == render_triad_with_bias(taste::TasteBias{}));
}

TEST_CASE("Feedback never produces a non-finite bias", "[taste][mapper][bounds]") {
    taste::Profile profile;
    taste::FeedbackMapper mapper;

    for (std::uint8_t index = 0; index < taste::button_count; ++index) {
        for (int press = 0; press < 40; ++press) {
            mapper.apply(static_cast<taste::Button>(index), profile);
        }
    }

    const auto bias = mapper.bias();
    REQUIRE(std::isfinite(bias.harmonic_colour));
    REQUIRE(std::isfinite(bias.root_motion));
    REQUIRE(std::isfinite(bias.chord_density));
    REQUIRE(std::isfinite(bias.key_lift));
    REQUIRE(std::isfinite(bias.swing));
    REQUIRE(std::isfinite(bias.brightness));
    REQUIRE(std::isfinite(bias.width));
    REQUIRE(std::isfinite(bias.temperature));
    REQUIRE(taste::sanitise(bias) == bias);
}
