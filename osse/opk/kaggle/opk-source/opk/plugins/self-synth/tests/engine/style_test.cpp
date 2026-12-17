#include "selfsynth/engine/engine.hpp"

#include "support/wav.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <utility>
#include <vector>

using namespace selfsynth;
using namespace selfsynth::engine;
using selfsynth::test_support::goertzel_power;

namespace {

constexpr int sample_rate = 48000;
constexpr int block_size = 128;

struct StereoRender {
    std::vector<float> left;
    std::vector<float> right;
};

/// Renders a sustained C-major triad through the engine with a given style tilt.
auto render_tilt(StyleTilt tilt) -> StereoRender {
    Engine engine{EngineConfig{sample_rate, 8, 909}};
    engine.set_master_gain(0.6F);
    engine.set_style_tilt(tilt);
    engine.note_on(60, 0.8F);
    engine.note_on(64, 0.8F);
    engine.note_on(67, 0.8F);

    constexpr int total_frames = sample_rate;
    StereoRender render;
    render.left.resize(total_frames);
    render.right.resize(total_frames);
    for (int offset = 0; offset < total_frames; offset += block_size) {
        const auto frames = std::min(block_size, total_frames - offset);
        engine.render(render.left.data() + offset, render.right.data() + offset, frames);
    }
    return render;
}

auto side_energy(const StereoRender &render) -> double {
    double energy = 0.0;
    for (std::size_t index = 0; index < render.left.size(); ++index) {
        const auto side = static_cast<double>(render.left[index] - render.right[index]);
        energy += side * side;
    }
    return std::sqrt(energy / static_cast<double>(render.left.size()));
}

} // namespace

TEST_CASE("Style tilt darkens the voice filter", "[engine][style]") {
    const auto dark = render_tilt(StyleTilt{0.0, 0.5, 0.5});
    const auto bright = render_tilt(StyleTilt{1.0, 0.5, 0.5});

    const auto dark_high = goertzel_power(dark.left, 5000.0, sample_rate);
    const auto bright_high = goertzel_power(bright.left, 5000.0, sample_rate);

    REQUIRE(bright_high > dark_high * 1.5);
    REQUIRE(goertzel_power(bright.left, 261.63, sample_rate) > 0.0);
}

TEST_CASE("Style tilt widens the stereo field", "[engine][style]") {
    const auto narrow = render_tilt(StyleTilt{0.5, 0.0, 0.5});
    const auto wide = render_tilt(StyleTilt{0.5, 1.0, 0.5});

    const auto narrow_side = side_energy(narrow);
    const auto wide_side = side_energy(wide);

    REQUIRE(wide_side > narrow_side * 1.2);
}

TEST_CASE("Style tilt is reproducible and clamped", "[engine][style][determinism]") {
    const auto first = render_tilt(StyleTilt{0.25, 0.75, 0.5});
    const auto second = render_tilt(StyleTilt{0.25, 0.75, 0.5});
    REQUIRE(first.left == second.left);
    REQUIRE(first.right == second.right);

    Engine engine{EngineConfig{sample_rate, 4, 1}};
    engine.set_style_tilt(StyleTilt{-5.0, 42.0, 0.5});
    const auto tilt = engine.style_tilt();
    REQUIRE(tilt.brightness == 0.0);
    REQUIRE(tilt.width == 1.0);
}
