#include "selfsynth/common/ids.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <functional>
#include <type_traits>

using selfsynth::common::ProgressionId;
using selfsynth::common::SessionId;

TEST_CASE("Id defaults to null and falsy", "[common][ids]") {
    SessionId id;
    REQUIRE(id.value() == 0);
    REQUIRE_FALSE(static_cast<bool>(id));
    REQUIRE(id == SessionId{0});
}

TEST_CASE("Id stores its value and compares by it", "[common][ids]") {
    REQUIRE(SessionId{7}.value() == 7);
    REQUIRE(static_cast<bool>(SessionId{1}));
    REQUIRE(SessionId{3} == SessionId{3});
    REQUIRE(SessionId{3} != SessionId{4});
    REQUIRE(SessionId{3} < SessionId{4});
    REQUIRE_FALSE(SessionId{4} < SessionId{3});
    REQUIRE_FALSE(SessionId{3} < SessionId{3});
}

TEST_CASE("Session and progression ids are distinct types", "[common][ids]") {
    static_assert(!std::is_same_v<SessionId, ProgressionId>);
    static_assert(SessionId{3}.value() == 3);
    static_assert(ProgressionId{3}.value() == 3);

    // Same numeric value, different tags: not interchangeable at compile time,
    // so a session id can never be passed where a progression id is expected.
    REQUIRE(SessionId{9}.value() == ProgressionId{9}.value());
}

TEST_CASE("Id hashes exactly like its underlying value", "[common][ids]") {
    constexpr std::uint64_t raw = 0x12345678ABCDEF00ULL;
    REQUIRE(std::hash<SessionId>{}(SessionId{raw}) == std::hash<std::uint64_t>{}(raw));
    REQUIRE(std::hash<SessionId>{}(SessionId{1}) != std::hash<SessionId>{}(SessionId{2}));
    REQUIRE(std::hash<ProgressionId>{}(ProgressionId{raw}) == std::hash<std::uint64_t>{}(raw));
}
