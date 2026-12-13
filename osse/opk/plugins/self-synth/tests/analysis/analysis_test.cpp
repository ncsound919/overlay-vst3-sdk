#include "selfsynth/engine/types.hpp"
#include "selfsynth/analysis/analyzer.hpp"
#include "selfsynth/analysis/profile.hpp"
#include "selfsynth/analysis/similarity.hpp"
#include "selfsynth/generator/functional_model.hpp"
#include "selfsynth/generator/generator.hpp"
#include "selfsynth/harness/harness.hpp"
#include "selfsynth/music/progression.hpp"
#include "selfsynth/taste/taste.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <utility>
#include <vector>

using namespace selfsynth;
using namespace selfsynth::analysis;

namespace {

constexpr int sample_rate = static_cast<int>(selfsynth::engine::default_sample_rate);
constexpr double pi = std::numbers::pi;

struct Stereo {
    std::vector<float> left;
    std::vector<float> right;
};

auto frames_for(double seconds) -> std::size_t {
    return static_cast<std::size_t>(seconds * static_cast<double>(sample_rate));
}

auto tone(double frequency, double seconds, double amplitude = 0.4) -> std::vector<float> {
    std::vector<float> samples(frames_for(seconds), 0.0F);
    for (std::size_t index = 0; index < samples.size(); ++index) {
        const auto phase =
            2.0 * pi * frequency * static_cast<double>(index) / static_cast<double>(sample_rate);
        samples[index] = static_cast<float>(amplitude * std::sin(phase));
    }
    return samples;
}

auto add_into(std::vector<float> &target, const std::vector<float> &source) {
    const auto count = std::min(target.size(), source.size());
    for (std::size_t index = 0; index < count; ++index) {
        target[index] += source[index];
    }
}

auto sum_of(const std::vector<std::pair<double, double>> &partials,
            double seconds) -> std::vector<float> {
    std::vector<float> total(frames_for(seconds), 0.0F);
    for (const auto &[frequency, amplitude] : partials) {
        add_into(total, tone(frequency, seconds, amplitude));
    }
    return total;
}

/// A percussive click: short decaying sine burst.
void place_click(std::vector<float> &samples, double at_seconds) {
    const auto start = static_cast<std::size_t>(at_seconds * sample_rate);
    const auto length = static_cast<std::size_t>(0.03 * sample_rate);
    for (std::size_t index = 0; index < length && start + index < samples.size(); ++index) {
        const auto envelope = std::exp(-static_cast<double>(index) / (0.008 * sample_rate));
        samples[start + index] += static_cast<float>(
            0.8 * envelope *
            std::sin(2.0 * pi * 1200.0 * static_cast<double>(index) / sample_rate));
    }
}

auto click_track(double bpm, double seconds, bool swung) -> std::vector<float> {
    std::vector<float> samples(frames_for(seconds), 0.0F);
    const auto beat = 60.0 / bpm;
    double position = 0.0;
    bool long_first = true;
    while (position < seconds - 0.05) {
        place_click(samples, position);
        if (swung) {
            // Long-short pairs: two thirds / one third of a beat.
            position += beat * (long_first ? 0.667 : 0.333);
            long_first = !long_first;
        } else {
            position += beat;
        }
    }
    return samples;
}

auto analyse(const std::vector<float> &left, const std::vector<float> &right) -> AnalysisFeatures {
    const ReferenceAnalyzer analyzer;
    return analyzer.analyse(
        StereoAudio{sample_rate, std::span<const float>{left}, std::span<const float>{right}});
}

auto analyse_mono(const std::vector<float> &mono) -> AnalysisFeatures {
    return analyse(mono, mono);
}

auto synthetic(double extension, double density, double modulation, double centroid_hz,
               double swing, int tonic) -> AnalysisFeatures {
    AnalysisFeatures features;
    features.valid = true;
    features.frames = static_cast<decltype(features.frames)>(2 * selfsynth::engine::default_sample_rate);
    features.harmony.mean_extension = extension;
    features.harmony.chords_per_bar = density;
    features.harmony.modulation_rate = modulation;
    features.harmony.mean_root_motion = 2.5;
    features.spectral.centroid_hz = centroid_hz;
    features.spectral.low = 0.30;
    features.spectral.mid = 0.40;
    features.spectral.high = 0.30;
    features.spectral.flatness = 0.2;
    features.tempo.bpm = 100.0;
    features.tempo.swing = swing;
    features.tempo.confidence = 0.5;
    features.tempo.onset_density = 2.0;
    features.dynamics.rms_db = -18.0;
    features.dynamics.peak_db = -3.0;
    features.dynamics.crest_db = 15.0;
    features.dynamics.dynamic_range_db = 6.0;
    features.stereo.width = 0.4;
    features.stereo.correlation = 0.6;
    features.stereo.balance = 0.0;
    features.effects.reverb_amount = 0.2;
    features.effects.modulation_amount = modulation;
    features.effects.saturation_amount = 0.1;
    features.key.tonic = tonic;
    features.key.minor = false;
    features.key.confidence = 0.6;
    features.chord.root = tonic;
    features.chord.quality = 4;
    features.chord.confidence = 0.7;
    features.chroma[static_cast<std::size_t>(tonic)] = 1.0;
    return features;
}

auto generate(std::uint64_t seed, const taste::TasteBias &bias) -> music::Progression {
    const generator::FunctionalHarmonyModel model;
    const generator::Generator generator{model, harness::Harness::universal(), generator::Preset{}};
    generator::GenerateRequest request;
    request.seed = seed;
    request.key = music::Key{music::PitchClass::c, music::Mode::major};
    request.taste = bias;
    return generator.generate(request).progression;
}

} // namespace

TEST_CASE("Key estimation finds a C major reference", "[analysis][key]") {
    // C major triad with a C bass, repeated so the window is steady state.
    auto left = sum_of({{130.81, 0.30}, {261.63, 0.25}, {329.63, 0.20}, {392.00, 0.20}}, 2.0);
    const auto features = analyse_mono(left);

    REQUIRE(features.valid);
    REQUIRE(features.key.tonic == 0);
    REQUIRE_FALSE(features.key.minor);
    REQUIRE(features.key.confidence > 0.1);
    REQUIRE(features.key.label() == "C major");

    REQUIRE(features.chord.root == 0);
    REQUIRE(features.chord.quality == 0); // major triad
    REQUIRE(features.chord.label() == "C");
}

TEST_CASE("Chord estimation distinguishes minor from major", "[analysis][chord]") {
    const auto a_minor =
        sum_of({{110.00, 0.35}, {220.00, 0.25}, {261.63, 0.20}, {329.63, 0.20}}, 1.5);
    const auto features = analyse_mono(a_minor);

    REQUIRE(features.valid);
    REQUIRE(features.chord.root == 9);    // A
    REQUIRE(features.chord.quality == 1); // minor
}

TEST_CASE("Tempo and onset density track a click track", "[analysis][tempo]") {
    const auto straight = click_track(120.0, 6.0, false);
    const auto features = analyse_mono(straight);

    REQUIRE(features.valid);
    REQUIRE(features.tempo.bpm == Catch::Approx(120.0).margin(4.0));
    REQUIRE(features.tempo.onset_density == Catch::Approx(2.0).margin(0.6));
    REQUIRE(features.tempo.swing == Catch::Approx(0.5).margin(0.05));

    const auto swung = click_track(120.0, 6.0, true);
    const auto swung_features = analyse_mono(swung);
    REQUIRE(swung_features.tempo.swing > 0.58);
    REQUIRE(swung_features.tempo.swing <= 0.75);
}

TEST_CASE("Spectral balance follows the source register", "[analysis][spectrum]") {
    const auto low = analyse_mono(tone(80.0, 1.5, 0.5));
    REQUIRE(low.valid);
    REQUIRE(low.spectral.low > 0.6);
    REQUIRE(low.spectral.low > low.spectral.high);
    REQUIRE(low.spectral.centroid_hz < 400.0);

    const auto high = analyse_mono(tone(6000.0, 1.5, 0.5));
    REQUIRE(high.valid);
    REQUIRE(high.spectral.high > 0.5);
    REQUIRE(high.spectral.high > high.spectral.low);
    REQUIRE(high.spectral.centroid_hz > 4000.0);
}

TEST_CASE("Stereo image reports width, correlation and balance", "[analysis][stereo]") {
    const auto mono = tone(selfsynth::engine::concert_a_hz, 1.0, 0.4);
    const auto centred = analyse(mono, mono);
    REQUIRE(centred.stereo.width < 0.01);
    REQUIRE(centred.stereo.correlation > 0.99);

    std::vector<float> inverted(mono.size(), 0.0F);
    for (std::size_t index = 0; index < mono.size(); ++index) {
        inverted[index] = -mono[index];
    }
    const auto anti = analyse(mono, inverted);
    REQUIRE(anti.stereo.correlation < -0.9);

    const std::vector<float> silence(mono.size(), 0.0F);
    const auto left_only = analyse(mono, silence);
    REQUIRE(left_only.stereo.balance < -0.9);
}

TEST_CASE("Dynamics separates loud from quiet material", "[analysis][dynamics]") {
    const auto steady = analyse_mono(tone(220.0, 2.0, 0.5));
    REQUIRE(steady.dynamics.rms_db < 0.0);
    REQUIRE(steady.dynamics.peak_db > steady.dynamics.rms_db);
    REQUIRE(steady.dynamics.crest_db > 0.0);
}

TEST_CASE("Effect signatures detect saturation and reverb", "[analysis][effects]") {
    const auto clean = analyse_mono(tone(selfsynth::engine::concert_a_hz, 1.5, 0.4));
    const auto driven = analyse_mono(sum_of({{440.0, 0.4}, {1320.0, 0.5}, {2200.0, 0.3}}, 1.5));
    REQUIRE(driven.effects.saturation_amount > clean.effects.saturation_amount + 0.1);

    auto dry = click_track(100.0, 4.0, false);
    std::vector<float> wet = dry;
    // Add a decaying noise tail after the last click.
    const auto tail_start = static_cast<std::size_t>(3.4 * sample_rate);
    for (std::size_t index = tail_start; index < wet.size(); ++index) {
        const auto decay =
            std::exp(-static_cast<double>(index - tail_start) / (0.25 * sample_rate));
        wet[index] += static_cast<float>(
            0.05 * decay * std::sin(2.0 * pi * 700.0 * static_cast<double>(index) / sample_rate));
    }
    const auto dry_features = analyse_mono(dry);
    const auto wet_features = analyse_mono(wet);
    REQUIRE(wet_features.effects.reverb_amount > dry_features.effects.reverb_amount);
}

TEST_CASE("Analysis is deterministic", "[analysis][determinism]") {
    const auto source = sum_of({{261.63, 0.25}, {329.63, 0.2}, {392.0, 0.2}}, 1.2);
    const auto first = analyse(source, source);
    const auto second = analyse(source, source);
    REQUIRE(first == second);
}

TEST_CASE("Analysis rejects audio that is too short or malformed", "[analysis][safety]") {
    const std::vector<float> tiny(64, 0.0F);
    REQUIRE_FALSE(analyse(tiny, tiny).valid);

    const ReferenceAnalyzer analyzer;
    const std::vector<float> longer(2048, 0.0F);
    REQUIRE_FALSE(
        analyzer
            .analyse(StereoAudio{0, std::span<const float>{longer}, std::span<const float>{longer}})
            .valid);
}

TEST_CASE("Profile aggregates inspirations by weight", "[analysis][profile]") {
    InspirationProfile profile;
    profile.add("bright", synthetic(2.0, 3.0, 0.8, 8000.0, 0.7, 0), 3.0);
    profile.add("dark", synthetic(0.0, 1.0, 0.0, 0.0, 0.5, 5), 1.0);

    const auto combined = profile.features();
    REQUIRE(combined.valid);
    REQUIRE(combined.harmony.mean_extension == Catch::Approx(1.5));
    REQUIRE(combined.spectral.centroid_hz == Catch::Approx(6000.0));
    REQUIRE(combined.harmony.chords_per_bar == Catch::Approx(2.5));

    const auto bias = profile.taste_bias();
    REQUIRE(bias.harmonic_colour == Catch::Approx(0.5));
    REQUIRE(bias.brightness == Catch::Approx(0.75));
    REQUIRE(bias.width == Catch::Approx(0.4));
    REQUIRE(bias.chord_density == Catch::Approx(2.5 / 4.0));

    REQUIRE(profile.remove("dark"));
    REQUIRE(profile.features().harmony.mean_extension == Catch::Approx(2.0));
    REQUIRE(profile.features().spectral.centroid_hz == Catch::Approx(8000.0));
    REQUIRE_FALSE(profile.remove("dark"));
}

TEST_CASE("Empty profile is neutral and reset removes influence", "[analysis][profile]") {
    InspirationProfile profile;
    REQUIRE(profile.empty());
    REQUIRE(profile.taste_bias() == taste::TasteBias{});

    profile.add("one", synthetic(2.0, 3.0, 0.8, 8000.0, 0.7, 0));
    REQUIRE_FALSE(profile.taste_bias() == taste::TasteBias{});
    REQUIRE(profile.total_weight() == Catch::Approx(1.0));

    profile.clear();
    REQUIRE(profile.empty());
    REQUIRE(profile.taste_bias() == taste::TasteBias{});
}

TEST_CASE("Profile blend interpolates exactly", "[analysis][profile][port]") {
    InspirationProfile first;
    first.add("first", synthetic(2.0, 4.0, 0.5, 8000.0, 0.7, 0));
    InspirationProfile second;
    second.add("second", synthetic(0.0, 1.0, 0.0, 0.0, 0.5, 5));

    const auto keep_first = first.blend(second, 0.0);
    REQUIRE(keep_first.features().harmony.mean_extension == Catch::Approx(2.0));

    const auto keep_second = first.blend(second, 1.0);
    REQUIRE(keep_second.features().harmony.mean_extension == Catch::Approx(0.0));

    const auto half = first.blend(second, 0.5);
    REQUIRE(half.features().harmony.mean_extension == Catch::Approx(1.0));
    REQUIRE(half.features().spectral.centroid_hz == Catch::Approx(4000.0));
}

TEST_CASE("Two profiles produce different output from the same seed",
          "[analysis][profile][acceptance]") {
    InspirationProfile bright;
    bright.add("a", synthetic(3.0, 4.0, 0.9, 8000.0, 0.75, 0));
    InspirationProfile dark;
    dark.add("b", synthetic(0.0, 0.5, 0.0, 400.0, 0.5, 7));

    const auto bright_bias = bright.taste_bias();
    const auto dark_bias = dark.taste_bias();
    REQUIRE_FALSE(bright_bias == dark_bias);

    int different = 0;
    for (std::uint64_t seed = 1; seed <= 8; ++seed) {
        if (!(generate(seed, bright_bias) == generate(seed, dark_bias))) {
            ++different;
        }
    }
    REQUIRE(different >= 6);
}

TEST_CASE("Similarity check catches copies and clears originals", "[analysis][similarity]") {
    const auto source = generate(11, taste::TasteBias{});

    const auto copy = compare_progressions(source, source);
    REQUIRE(copy.longest_run == Catch::Approx(1.0));
    REQUIRE(copy.identifiable());

    const auto unrelated = compare_progressions(source, generate(99, taste::TasteBias{}));
    REQUIRE_FALSE(unrelated.identifiable());
    REQUIRE(unrelated.risk < SimilarityReport::identifiable_threshold);
}

TEST_CASE("Importing a reference moves taste towards the profile by strength",
          "[analysis][profile][import]") {
    const taste::TasteBias base{0.25, 0.25, 0.25, 0.0, 0.0, 0.25, 0.25, 0.5};

    // No references means no opinion: an empty profile never edits a session.
    const InspirationProfile empty;
    REQUIRE(blend_towards_profile(base, empty, 1.0) == base);

    InspirationProfile dark;
    dark.add("dark", synthetic(0.0, 0.5, 0.0, 400.0, 0.5, 7));
    const auto target = dark.taste_bias();
    REQUIRE_FALSE(target == base);

    // The two endpoints are exact, not approximate: strength 0 is the identity
    // and strength 1 is the profile's own bias.
    REQUIRE(blend_towards_profile(base, dark, 0.0) == base);
    REQUIRE(blend_towards_profile(base, dark, 1.0) == target);

    const auto half = blend_towards_profile(base, dark, 0.5);
    REQUIRE(half.brightness ==
            Catch::Approx(base.brightness + (target.brightness - base.brightness) * 0.5));
    REQUIRE(half.temperature ==
            Catch::Approx(base.temperature + (target.temperature - base.temperature) * 0.5));

    // Out-of-range strength is clamped, not extrapolated.
    REQUIRE(blend_towards_profile(base, dark, 4.0) == target);
    REQUIRE(blend_towards_profile(base, dark, -1.0) == base);
}

TEST_CASE("A reference import changes generated output from the same seed",
          "[analysis][profile][import][acceptance]") {
    const InspirationProfile source;
    InspirationProfile imported;
    imported.add("warm", synthetic(3.0, 5.0, 0.9, 9000.0, 0.9, 0));

    const taste::TasteBias plain{};
    const auto moved = blend_towards_profile(plain, imported, 0.75);
    REQUIRE_FALSE(moved == plain);

    auto different = 0;
    for (std::uint64_t seed = 1; seed <= 8; ++seed) {
        if (!(generate(seed, plain) == generate(seed, moved))) {
            ++different;
        }
    }
    REQUIRE(different >= 6);
    REQUIRE(blend_towards_profile(plain, source, 0.75) == plain);
}
