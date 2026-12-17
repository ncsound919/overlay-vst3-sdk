#include "selfsynth/generator/jazz.hpp"

#include "selfsynth/harness/harness.hpp"
#include "selfsynth/music/serialization.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

using namespace selfsynth;
using namespace selfsynth::music;

namespace {

auto request_for(std::uint64_t seed, Key key) -> generator::GenerateRequest {
    generator::GenerateRequest request;
    request.seed = seed;
    request.key = key;
    return request;
}

auto context_for(const generator::JazzArrangement &arrangement) -> harness::Context {
    harness::Context context;
    context.max_bars = 64;
    context.allowed_chromatic_roots = std::span<const PitchClass>{arrangement.chromatic_roots};
    return context;
}

} // namespace

TEST_CASE("Jazz composer is deterministic from the seed", "[generator][jazz]") {
    const auto request = request_for(4242, Key{PitchClass::c, Mode::major});

    const auto first = generator::compose_jazz(request, 16);
    const auto second = generator::compose_jazz(request, 16);

    REQUIRE(serialize(first.progression) == serialize(second.progression));
    REQUIRE(first.chromatic_roots == second.chromatic_roots);
}

TEST_CASE("Jazz composer fills the requested bars and voices every chord", "[generator][jazz]") {
    for (std::uint64_t seed = 0; seed < 8; ++seed) {
        const auto arrangement =
            generator::compose_jazz(request_for(seed, Key{PitchClass::c, Mode::major}), 16);

        REQUIRE(arrangement.progression.bars() == 16);
        REQUIRE_FALSE(arrangement.progression.events().empty());
        for (const auto &event : arrangement.progression.events()) {
            REQUIRE(event.bars >= 1);
            REQUIRE(event.voicing.has_value());
            REQUIRE(event.voicing->lowest().midi() >= 48);
            REQUIRE(event.voicing->highest().midi() <= 84);
        }
    }
}

TEST_CASE("Jazz composer output passes the harness with its chromatic roots",
          "[generator][jazz][harness]") {
    constexpr std::array<Key, 3> keys{
        Key{PitchClass::c, Mode::major},
        Key{PitchClass::f, Mode::major},
        Key{PitchClass::a, Mode::naturalMinor},
    };

    for (const auto key : keys) {
        for (std::uint64_t seed = 0; seed < 40; ++seed) {
            const auto arrangement = generator::compose_jazz(request_for(seed, key), 32);
            const auto context = context_for(arrangement);
            const auto harness = harness::Harness::universal(context);

            INFO("seed " << seed);
            const auto report = harness.validate(arrangement.progression);
            std::string detail;
            for (const auto &violation : report.violations) {
                detail += "[" + std::to_string(static_cast<int>(violation.code)) + " @ " +
                          std::to_string(violation.event_index) + "] " + violation.detail + "; ";
            }
            INFO(detail);
            REQUIRE(report.ok());
        }
    }
}

TEST_CASE("Different jazz seeds explore different cells", "[generator][jazz]") {
    std::vector<std::string> distinct;
    for (std::uint64_t seed = 0; seed < 8; ++seed) {
        const auto arrangement =
            generator::compose_jazz(request_for(seed, Key{PitchClass::c, Mode::major}), 16);
        const auto serialized = serialize(arrangement.progression);
        if (std::find(distinct.begin(), distinct.end(), serialized) == distinct.end()) {
            distinct.push_back(serialized);
        }
    }
    REQUIRE(distinct.size() >= 6);
}

TEST_CASE("Jazz cells expose tritone, backdoor and blues vocabulary", "[generator][jazz]") {
    const auto c_major = Key{PitchClass::c, Mode::major};

    const auto tritone = generator::compose_jazz(request_for(1, c_major), 4);
    REQUIRE(std::find(tritone.chromatic_roots.begin(), tritone.chromatic_roots.end(),
                      PitchClass::cSharp) != tritone.chromatic_roots.end());

    const auto backdoor = generator::compose_jazz(request_for(2, c_major), 4);
    REQUIRE(std::find(backdoor.chromatic_roots.begin(), backdoor.chromatic_roots.end(),
                      PitchClass::aSharp) != backdoor.chromatic_roots.end());

    const auto blues = generator::compose_jazz(request_for(3, c_major), 12);
    REQUIRE(blues.progression.events().size() == 12);
    REQUIRE(blues.progression.events()[0].chord.root() == PitchClass::c);
    REQUIRE(blues.progression.events()[1].chord.root() == PitchClass::f);
    REQUIRE(blues.progression.events()[8].chord.root() == PitchClass::d);
    REQUIRE(blues.progression.events()[9].chord.root() == PitchClass::g);
}

TEST_CASE("Jazz rhythm changes cell is AABA", "[generator][jazz]") {
    const auto arrangement =
        generator::compose_jazz(request_for(5, Key{PitchClass::c, Mode::major}), 32);

    REQUIRE(arrangement.progression.bars() == 32);
    REQUIRE(arrangement.progression.events().size() == 32);
    REQUIRE(arrangement.progression.events()[0].chord.root() == PitchClass::c);
    REQUIRE(arrangement.progression.events()[16].chord.root() == PitchClass::e);
    REQUIRE(arrangement.progression.events()[24].chord.root() == PitchClass::c);
}
