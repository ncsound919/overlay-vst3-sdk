#include "selfsynth/common/rng.hpp"

#include <catch2/catch_test_macros.hpp>

#include <set>

using selfsynth::common::Rng;

TEST_CASE("Rng is deterministic for a seed", "[common][rng]") {
    Rng first{0xDEADBEEFULL};
    Rng second{0xDEADBEEFULL};

    for (int index = 0; index < 32; ++index) {
        REQUIRE(first.next() == second.next());
    }
}

TEST_CASE("Rng produces distinct streams for distinct seeds", "[common][rng]") {
    Rng first{1};
    Rng second{2};

    bool differs = false;
    for (int index = 0; index < 8; ++index) {
        if (first.next() != second.next()) {
            differs = true;
        }
    }
    REQUIRE(differs);
}

TEST_CASE("Rng uniform stays below the bound", "[common][rng]") {
    Rng rng{12345};
    for (int index = 0; index < 1000; ++index) {
        REQUIRE(rng.uniform(7) < 7);
    }
}

TEST_CASE("Rng unit stays in the half-open unit interval", "[common][rng]") {
    Rng rng{999};
    for (int index = 0; index < 1000; ++index) {
        const auto value = rng.unit();
        REQUIRE(value >= 0.0);
        REQUIRE(value < 1.0);
    }
}

TEST_CASE("Rng reseed reproduces the original stream", "[common][rng]") {
    Rng rng{7};
    const auto a = rng.next();
    const auto b = rng.next();
    rng.reseed(7);
    REQUIRE(rng.next() == a);
    REQUIRE(rng.next() == b);
}

TEST_CASE("Rng state reports the current seed", "[common][rng]") {
    Rng rng{42};
    REQUIRE(rng.state() == 42);
}
