// Core tests: parameter registry and the versioned state chunk.

#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>

#include <catch2/catch_test_macros.hpp>

#include "opk/meters.h"
#include "opk/params.h"
#include "opk/response.h"
#include "opk/scope.h"
#include "opk/state.h"

namespace {

opk::ParamInfo makeParam(std::string_view id, float min, float max, float defaultValue) {
    opk::ParamInfo info;
    info.id = id;
    info.name = id;
    info.unit = "";
    info.min = min;
    info.max = max;
    info.defaultValue = defaultValue;
    return info;
}

} // namespace

TEST_CASE("stable parameter ids are deterministic and distinct", "[params]") {
    CHECK(opk::stableParamId("cutoff") == opk::stableParamId("cutoff"));
    CHECK(opk::stableParamId("cutoff") != opk::stableParamId("Cutoff"));
    CHECK(opk::stableParamId("") != opk::stableParamId("a"));
}

TEST_CASE("parameter registry", "[params]") {
    opk::ParamRegistry registry;
    CHECK(registry.empty());

    const opk::ParamIndex gain = registry.add(makeParam("gain", -60.0f, 6.0f, 0.0f));
    const opk::ParamIndex mix = registry.add(makeParam("mix", 0.0f, 1.0f, 1.0f));

    CHECK(gain == 0);
    CHECK(mix == 1);
    CHECK(registry.size() == 2);

    // Duplicate and empty IDs are rejected.
    CHECK(registry.add(makeParam("gain", 0.0f, 1.0f, 0.0f)) == opk::kInvalidParam);
    CHECK(registry.add(makeParam("", 0.0f, 1.0f, 0.0f)) == opk::kInvalidParam);

    CHECK(registry.find("gain") == gain);
    CHECK(registry.find(opk::stableParamId("mix")) == mix);
    CHECK(registry.find("missing") == opk::kInvalidParam);
    CHECK(registry.stableId(gain) == opk::stableParamId("gain"));

    CHECK(registry.normalise(gain, -60.0f) == 0.0f);
    CHECK(registry.normalise(gain, 6.0f) == 1.0f);
    CHECK(std::fabs(registry.denormalise(gain, 0.5f) - (-27.0f)) < 1e-5f);

    // Out-of-range access is safe and returns an empty descriptor.
    CHECK(registry.info(-1).id.empty());
    CHECK(registry.info(99).id.empty());

    registry.clear();
    CHECK(registry.empty());
}

TEST_CASE("state chunk round trip", "[state]") {
    std::array<std::byte, 256> buffer{};

    opk::StateWriter writer(buffer);
    CHECK(writer.ok());
    CHECK(writer.writeU8(0xAB));
    CHECK(writer.writeU16(0xBEEF));
    CHECK(writer.writeU32(0xDEADBEEF));
    CHECK(writer.writeU64(0x0123456789ABCDEFull));
    CHECK(writer.writeF32(-12.5f));
    CHECK(writer.writeF64(3.25));
    CHECK(writer.writeString("hello opk"));
    CHECK(writer.finalize());
    CHECK(writer.finalized());
    CHECK(!writer.finalize());  // only once
    CHECK(!writer.writeU32(1)); // no writes after finalize

    const std::size_t size = writer.bytesWritten();
    CHECK(size > opk::kStateHeaderSize);

    opk::StateReader reader(std::span<const std::byte>(buffer.data(), size));
    CHECK(reader.ok());
    CHECK(reader.version() == opk::kStateVersion);

    std::uint8_t u8 = 0;
    std::uint16_t u16 = 0;
    std::uint32_t u32 = 0;
    std::uint64_t u64 = 0;
    float f32 = 0.0f;
    double f64 = 0.0;
    std::string_view text;

    CHECK((reader.readU8(u8) && u8 == 0xAB));
    CHECK((reader.readU16(u16) && u16 == 0xBEEF));
    CHECK((reader.readU32(u32) && u32 == 0xDEADBEEF));
    CHECK((reader.readU64(u64) && u64 == 0x0123456789ABCDEFull));
    CHECK((reader.readF32(f32) && f32 == -12.5f));
    CHECK((reader.readF64(f64) && f64 == 3.25));
    CHECK((reader.readString(text) && text == "hello opk"));
    CHECK(reader.remaining() == 0);
}

TEST_CASE("state reader rejects corruption", "[state]") {
    std::array<std::byte, 128> buffer{};

    opk::StateWriter writer(buffer);
    CHECK(writer.writeU32(0x11223344));
    CHECK(writer.writeString("payload"));
    CHECK(writer.finalize());
    const std::size_t size = writer.bytesWritten();

    // Good baseline.
    CHECK(opk::StateReader(std::span<const std::byte>(buffer.data(), size)).ok());

    // Truncated.
    CHECK(!opk::StateReader(std::span<const std::byte>(buffer.data(), size - 1)).ok());

    // Corrupted payload fails CRC.
    std::array<std::byte, 128> corrupted = buffer;
    corrupted[opk::kStateHeaderSize + 1] ^= std::byte{0x01};
    CHECK(!opk::StateReader(std::span<const std::byte>(corrupted.data(), size)).ok());

    // Corrupted magic.
    std::array<std::byte, 128> badMagic = buffer;
    badMagic[0] = std::byte{0x00};
    CHECK(!opk::StateReader(std::span<const std::byte>(badMagic.data(), size)).ok());

    // Too small for a header.
    CHECK(!opk::StateReader(std::span<const std::byte>(buffer.data(), 8)).ok());
}

TEST_CASE("state writer overflow latches failure", "[state]") {
    std::array<std::byte, opk::kStateHeaderSize + 2> buffer{};
    opk::StateWriter writer(buffer);
    CHECK(writer.ok());
    CHECK(writer.writeU16(1));
    CHECK(!writer.writeU32(2)); // would overflow
    CHECK(!writer.ok());
    CHECK(!writer.finalize());
}

TEST_CASE("crc32 matches IEEE reference", "[state]") {
    // IEEE CRC-32 of "123456789" is 0xCBF43926.
    const char* text = "123456789";
    CHECK(opk::crc32(text, 9) == 0xCBF43926u);
}

// Deterministic smoke fuzz: random buffers and bit-flipped valid chunks must
// never crash, over-read or trip an assertion in StateReader. The libFuzzer
// target in fuzz/state_fuzz.cpp explores the same surface with coverage.
TEST_CASE("state reader survives random and mutated input", "[state][fuzz]") {
    std::uint32_t seed = 0x12345678u;
    auto next = [&seed]() {
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        return seed;
    };

    std::array<std::byte, 256> buffer{};
    for (int iteration = 0; iteration < 5000; ++iteration) {
        const std::size_t size = next() % buffer.size();
        for (std::size_t i = 0; i < size; ++i) {
            buffer[i] = static_cast<std::byte>(next() & 0xFFu);
        }
        opk::StateReader reader(std::span<const std::byte>(buffer.data(), size));
        std::uint32_t value = 0;
        while (reader.readU32(value)) {
        }
    }

    std::array<std::byte, 128> valid{};
    opk::StateWriter writer(valid);
    writer.writeU32(7);
    writer.writeString("fuzz");
    writer.finalize();
    const std::size_t validSize = writer.bytesWritten();

    for (int iteration = 0; iteration < 5000; ++iteration) {
        std::array<std::byte, 128> mutated = valid;
        const int flips = 1 + static_cast<int>(next() % 4u);
        for (int f = 0; f < flips; ++f) {
            mutated[next() % validSize] ^= static_cast<std::byte>(1u << (next() % 8u));
        }
        opk::StateReader reader(std::span<const std::byte>(mutated.data(), validSize));
        std::uint32_t value = 0;
        std::string_view text;
        while (reader.readU32(value)) {
        }
        reader.readString(text);
    }
    SUCCEED("no crash, over-read or assertion");
}

TEST_CASE("scope ring keeps the newest frames", "[scope]") {
    opk::Scope scope;
    scope.clear();

    std::array<float, 16> out{};
    for (int i = 0; i < 6; ++i) scope.write(static_cast<float>(i), static_cast<float>(i) * 0.5f);

    CHECK(scope.read(out.data(), 4) == 4);
    CHECK(out[0] == 2.0f); // newest four frames: 2,3,4,5
    CHECK(out[1] == 1.0f);
    CHECK(out[6] == 5.0f);
    CHECK(out[7] == 2.5f);

    CHECK(scope.read(out.data(), 0) == 0);
    CHECK(scope.read(nullptr, 4) == 0);

    // Wrap-around: capacity writes plus three, newest frame is the last one.
    for (int i = 0; i < opk::Scope::kCapacity + 3; ++i) scope.write(1.0f, 2.0f);
    CHECK(scope.read(out.data(), 4) == 4);
    CHECK(out[0] == 1.0f);
    CHECK(out[1] == 2.0f);
}

TEST_CASE("response curve publishes a frequency grid", "[response]") {
    opk::ResponseCurve curve;
    CHECK(curve.pointCount() == 0);

    const float grid[] = {20.0f, 200.0f, 2000.0f};
    CHECK(curve.setFrequencyGrid(grid, 3));
    CHECK(curve.pointCount() == 3);
    CHECK(curve.frequency(1) == 200.0f);

    curve.setGainDb(1, -6.0f);
    CHECK(curve.gainDb(1) == -6.0f);

    // Out-of-range access is safe.
    curve.setGainDb(9, 1.0f);
    CHECK(curve.gainDb(9) == 0.0f);
    CHECK(curve.frequency(9) == 0.0f);

    // Bad grids are rejected and keep the previous one.
    const float descending[] = {200.0f, 20.0f};
    const float negative[] = {-1.0f};
    CHECK(!curve.setFrequencyGrid(descending, 2));
    CHECK(!curve.setFrequencyGrid(negative, 1));
    CHECK(!curve.setFrequencyGrid(nullptr, 2));
    CHECK(curve.pointCount() == 3);

    curve.clear();
    CHECK(curve.pointCount() == 0);
}

TEST_CASE("meter registry", "[meters]") {
    opk::MeterRegistry meters;
    CHECK(meters.empty());

    const opk::MeterIndex left = meters.add({"out.l", "Output L", "dB", -60.0f, 6.0f});
    const opk::MeterIndex right = meters.add({"out.r", "Output R", "dB", -60.0f, 6.0f});
    CHECK(left == 0);
    CHECK(right == 1);
    CHECK(meters.size() == 2);

    // Duplicate and empty ids are rejected.
    CHECK(meters.add({"out.l", "duplicate", "dB", -60.0f, 6.0f}) == opk::kInvalidMeter);
    CHECK(meters.add({"", "empty", "dB", -60.0f, 6.0f}) == opk::kInvalidMeter);

    CHECK(meters.find("out.r") == right);
    CHECK(meters.find("nope") == opk::kInvalidMeter);
    CHECK(meters.info(left).max == 6.0f);

    meters.setValue(left, -12.0f);
    CHECK(meters.value(left) == -12.0f);
    CHECK(std::fabs(meters.normalised(left) - ((-12.0f + 60.0f) / 66.0f)) < 1e-6f);

    // Clamped to the descriptor range.
    meters.setValue(left, 100.0f);
    CHECK(meters.normalised(left) == 1.0f);
    meters.setValue(left, -100.0f);
    CHECK(meters.normalised(left) == 0.0f);

    // Out-of-range access is safe.
    meters.setValue(-1, 1.0f);
    CHECK(meters.value(99) == 0.0f);
    CHECK(meters.normalised(99) == 0.0f);
}
