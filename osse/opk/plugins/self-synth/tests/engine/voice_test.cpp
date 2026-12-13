#include "selfsynth/engine/voice.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

using namespace selfsynth::engine;
using Approx = Catch::Approx;

namespace {

constexpr double sample_rate = selfsynth::engine::default_sample_rate;
constexpr int block_size = 128;

struct Stereo {
    std::vector<float> left;
    std::vector<float> right;
};

auto render_for(SynthVoice &voice, double seconds) -> Stereo {
    const auto total = static_cast<std::size_t>(sample_rate * seconds);
    Stereo out;
    out.left.assign(total, 0.0F);
    out.right.assign(total, 0.0F);
    for (std::size_t offset = 0; offset < total; offset += block_size) {
        const auto frames = static_cast<int>(std::min<std::size_t>(block_size, total - offset));
        voice.render(out.left.data() + offset, out.right.data() + offset, frames);
    }
    return out;
}

auto rms_of(const std::vector<float> &samples) -> double {
    double energy = 0.0;
    for (const auto value : samples) {
        energy += static_cast<double>(value) * value;
    }
    return std::sqrt(energy / static_cast<double>(samples.size()));
}

auto all_finite(const Stereo &stereo) -> bool {
    for (const auto value : stereo.left) {
        if (!std::isfinite(value)) {
            return false;
        }
    }
    for (const auto value : stereo.right) {
        if (!std::isfinite(value)) {
            return false;
        }
    }
    return true;
}

} // namespace

TEST_CASE("SynthVoice is silent before its first note", "[engine][voice]") {
    SynthVoice voice;
    voice.prepare(sample_rate, 7);
    voice.set_tone(PartTone{});

    const auto out = render_for(voice, 0.1);
    REQUIRE_FALSE(voice.active());
    REQUIRE(rms_of(out.left) == 0.0);
    REQUIRE(rms_of(out.right) == 0.0);
}

TEST_CASE("SynthVoice plays through note off into silence", "[engine][voice]") {
    SynthVoice voice;
    voice.prepare(sample_rate, 7);
    voice.set_tone(PartTone{});
    voice.set_part(PartId::lead);

    voice.note_on(69.0, 0.8F);
    REQUIRE(voice.active());
    REQUIRE(voice.midi_note() == Approx(69.0));
    REQUIRE(voice.part() == PartId::lead);

    const auto sounded = render_for(voice, 0.5);
    REQUIRE(all_finite(sounded));
    REQUIRE(rms_of(sounded.left) > 0.01);
    REQUIRE(rms_of(sounded.right) > 0.01);
    REQUIRE(voice.active());

    voice.note_off();
    const auto tail = render_for(voice, 3.0);
    REQUIRE(all_finite(tail));
    REQUIRE_FALSE(voice.active());
    // The envelope snaps to idle below its floor, so the tail ends exactly.
    const auto tail_end = std::vector<float>(tail.left.end() - 4800, tail.left.end());
    REQUIRE(rms_of(tail_end) == 0.0);
}

TEST_CASE("SynthVoice kill stops the note immediately", "[engine][voice]") {
    SynthVoice voice;
    voice.prepare(sample_rate, 11);
    voice.set_tone(PartTone{});
    voice.note_on(60.0, 1.0F);
    (void)render_for(voice, 0.1);
    REQUIRE(voice.active());

    voice.kill();
    REQUIRE_FALSE(voice.active());

    const auto out = render_for(voice, 0.1);
    REQUIRE(rms_of(out.left) == 0.0);
    REQUIRE(rms_of(out.right) == 0.0);
}

TEST_CASE("SynthVoice renders the same seed bit-identically", "[engine][voice]") {
    auto play = []() {
        SynthVoice voice;
        voice.prepare(sample_rate, 4242);
        voice.set_tone(PartTone{});
        voice.note_on(64.0, 0.9F);
        return render_for(voice, 0.5);
    };

    const auto first = play();
    const auto second = play();
    REQUIRE(first.left == second.left);
    REQUIRE(first.right == second.right);
}

TEST_CASE("SynthVoice layer trim defaults to a neutral single layer", "[engine][voice]") {
    auto play = [](bool touch_layer) {
        SynthVoice voice;
        voice.prepare(sample_rate, 99);
        voice.set_tone(PartTone{});
        if (touch_layer) {
            voice.set_layer(0, 1.0, 0.0, 0.0);
        }
        voice.note_on(67.0, 0.7F);
        return render_for(voice, 0.25);
    };

    REQUIRE(play(false).left == play(true).left);
    REQUIRE(play(false).right == play(true).right);

    SynthVoice voice;
    voice.prepare(sample_rate, 99);
    REQUIRE(voice.layer_gain() == Approx(1.0));
    REQUIRE(voice.layer_index() == 0);
    voice.set_source_note(62);
    REQUIRE(voice.source_note() == 62);
}
