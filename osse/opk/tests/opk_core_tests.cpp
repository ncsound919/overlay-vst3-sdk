// Core tests: parameters, the versioned state chunk, meters, scope, response
// and the instrument voice manager.

#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>

#include <catch2/catch_test_macros.hpp>

#include "opk/meters.h"
#include "opk/modulation.h"
#include "opk/params.h"
#include "opk/response.h"
#include "opk/scope.h"
#include "opk/state.h"
#include "opk/voice.h"

namespace {

opk::Event voiceNoteOn(int note, float velocity = 1.0f) {
    opk::Event event;
    event.type = opk::EventType::NoteOn;
    event.note = static_cast<std::int16_t>(note);
    event.value = velocity;
    return event;
}

opk::Event voiceNoteOff(int note) {
    opk::Event event;
    event.type = opk::EventType::NoteOff;
    event.note = static_cast<std::int16_t>(note);
    return event;
}

opk::Event voiceCc(int number, int value) {
    opk::Event event;
    event.type = opk::EventType::Midi;
    event.midi = {0xB0, static_cast<std::uint8_t>(number), static_cast<std::uint8_t>(value)};
    return event;
}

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

TEST_CASE("parameter display text round-trips", "[params]") {
    char text[64] = {};

    SECTION("continuous values carry their unit") {
        opk::ParamInfo hz = makeParam("cutoff", 20.0f, 20000.0f, 1800.0f);
        hz.unit = "Hz";
        CHECK(hz.formatValue(440.0f, text, sizeof(text)) == std::strlen("440.00 Hz"));
        CHECK(std::string_view(text) == "440.00 Hz");
        float value = 0.0f;
        CHECK(hz.parseValue("440 Hz", value));
        CHECK(value == 440.0f);
        // Out-of-range input clamps to the parameter range.
        CHECK(hz.parseValue("99999 Hz", value));
        CHECK(value == 20000.0f);
        CHECK_FALSE(hz.parseValue("not a number", value));
    }

    SECTION("bool parameters speak On/Off") {
        opk::ParamInfo toggle = makeParam("bypass", 0.0f, 1.0f, 0.0f);
        toggle.kind = synth_foundation::ParamKind::Bool;
        CHECK(toggle.formatValue(1.0f, text, sizeof(text)) == 2);
        CHECK(std::string_view(text) == "On");
        CHECK(toggle.formatValue(0.0f, text, sizeof(text)) == 3);
        CHECK(std::string_view(text) == "Off");
        float value = -1.0f;
        CHECK(toggle.parseValue("off", value));
        CHECK(value == 0.0f);
        CHECK(toggle.parseValue("ON", value));
        CHECK(value == 1.0f);
    }

    SECTION("choice parameters use their labels") {
        opk::ParamInfo wave = makeParam("wave", 0.0f, 2.0f, 0.0f);
        wave.kind = synth_foundation::ParamKind::Choice;
        wave.choices = "Sine|Square|Saw";
        CHECK(wave.formatValue(1.0f, text, sizeof(text)) == 6);
        CHECK(std::string_view(text) == "Square");
        // Out-of-range values clamp to the last label.
        CHECK(wave.formatValue(9.0f, text, sizeof(text)) == 3);
        CHECK(std::string_view(text) == "Saw");
        float value = -1.0f;
        CHECK(wave.parseValue("saw", value));
        CHECK(value == 2.0f);
        CHECK(wave.parseValue("Square", value));
        CHECK(value == 1.0f);
        // Unknown labels fall through to the numeric parser.
        CHECK_FALSE(wave.parseValue("Triangle", value));
    }

    SECTION("int parameters round and format without decimals") {
        opk::ParamInfo count = makeParam("voices", 1.0f, 16.0f, 8.0f);
        count.kind = synth_foundation::ParamKind::Int;
        CHECK(count.formatValue(3.4f, text, sizeof(text)) == 1);
        CHECK(std::string_view(text) == "3");
        float value = 0.0f;
        CHECK(count.parseValue("3.6", value));
        CHECK(value == 4.0f);
    }

    SECTION("truncation never overruns the buffer") {
        opk::ParamInfo hz = makeParam("cutoff", 20.0f, 20000.0f, 1800.0f);
        hz.unit = "Hz";
        char small[6] = {};
        CHECK(hz.formatValue(440.0f, small, sizeof(small)) == 5);
        CHECK(std::string_view(small) == "440.0");
        CHECK(hz.formatValue(440.0f, nullptr, 0) == 0);
    }
}


TEST_CASE("parameter registry hash index survives a full table", "[params]") {
    opk::ParamRegistry registry;
    // Fill every slot: open addressing must still find every id exactly once,
    // and a cleared registry must not answer stale lookups.
    for (int i = 0; i < opk::kMaxParams; ++i) {
        const std::string id = "param." + std::to_string(i);
        CHECK(registry.add(makeParam(id.c_str(), 0.0f, 1.0f, 0.0f)) == i);
    }
    CHECK(registry.size() == opk::kMaxParams);
    for (int i = 0; i < opk::kMaxParams; ++i) {
        const std::string id = "param." + std::to_string(i);
        CHECK(registry.find(id) == i);
    }
    CHECK(registry.find("param.missing") == opk::kInvalidParam);

    registry.clear();
    CHECK(registry.find("param.0") == opk::kInvalidParam);
    CHECK(registry.add(makeParam("param.0", 0.0f, 1.0f, 0.0f)) == 0);
    CHECK(registry.find("param.0") == 0);
}

TEST_CASE("modulation matrix sums routes in normalised space", "[modulation]") {
    opk::ModMatrix matrix;
    const int lfo = matrix.addSource({"lfo", "LFO", opk::ModSourceKind::Lfo, true});
    const int macro = matrix.addSource({"macro1", "Macro 1", opk::ModSourceKind::Macro, false});
    CHECK(lfo == 0);
    CHECK(macro == 1);
    // Duplicate ids and an empty id are rejected.
    CHECK(matrix.addSource({"lfo", "dup", opk::ModSourceKind::Lfo, true}) == -1);
    CHECK(matrix.addSource({"", "empty", opk::ModSourceKind::Macro, false}) == -1);

    CHECK(matrix.addRoute({lfo, 0, 0.5f}) == 0);
    CHECK(matrix.addRoute({macro, 1, -0.25f}) == 1);
    // A route to an unknown source is rejected.
    CHECK(matrix.addRoute({9, 0, 0.5f}) == -1);

    matrix.setSourceValue(lfo, 2.0f); // bipolar clamps to 1
    CHECK(matrix.sourceValue(lfo) == 1.0f);
    matrix.setSourceValue(macro, 0.5f); // unipolar

    float offsets[2] = {};
    matrix.process(offsets, 2);
    CHECK(offsets[0] == 0.5f);
    CHECK(offsets[1] == -0.125f);

    matrix.clearRoutes();
    matrix.process(offsets, 2);
    CHECK(offsets[0] == 0.0f);
    CHECK(offsets[1] == 0.0f);
}

TEST_CASE("lfo sources advance with the block clock", "[modulation]") {
    opk::ModMatrix matrix;
    const int index = matrix.addSource({"lfo", "LFO", opk::ModSourceKind::Lfo, true});
    auto* oscillator = matrix.lfo(index);
    REQUIRE(oscillator != nullptr);
    CHECK(matrix.lfo(0) == oscillator);
    oscillator->setRateHz(1.0f); // one cycle per second

    matrix.tick(12000, 48000.0); // quarter cycle: sine peaks
    CHECK(matrix.sourceValue(index) > 0.99f);
    matrix.tick(12000, 48000.0); // half cycle: sine crosses zero
    CHECK(std::fabs(matrix.sourceValue(index)) < 0.01f);

    // A macro source has no LFO.
    const int macro = matrix.addSource({"macro", "Macro", opk::ModSourceKind::Macro, false});
    CHECK(matrix.lfo(macro) == nullptr);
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

TEST_CASE("voice manager starts and releases notes", "[voice]") {
    opk::VoiceManager<4> manager;
    CHECK(manager.activeVoices() == 0);

    auto commands = manager.handle(voiceNoteOn(60, 0.8f));
    REQUIRE(commands.size() == 1);
    CHECK(commands[0].type == opk::VoiceCommandType::Start);
    CHECK(commands[0].voice == 0);
    CHECK(commands[0].note == 60);
    CHECK(commands[0].velocity == 0.8f);
    CHECK_FALSE(commands[0].stolen);
    CHECK(manager.activeVoices() == 1);
    CHECK(manager.heldVoices() == 1);

    commands = manager.handle(voiceNoteOn(64));
    REQUIRE(commands.size() == 1);
    CHECK(commands[0].voice == 1);

    commands = manager.handle(voiceNoteOff(60));
    REQUIRE(commands.size() == 1);
    CHECK(commands[0].type == opk::VoiceCommandType::Release);
    CHECK(commands[0].voice == 0);
    CHECK(manager.activeVoices() == 2); // the release tail still sounds
    CHECK(manager.heldVoices() == 1);
    CHECK(manager.isReleasing(0));

    manager.voiceFinished(0);
    CHECK(manager.activeVoices() == 1);
    CHECK_FALSE(manager.isReleasing(0));

    // A finished slot is reused before anything else is touched.
    commands = manager.handle(voiceNoteOn(67));
    REQUIRE(commands.size() == 1);
    CHECK(commands[0].voice == 0);
}

TEST_CASE("voice manager reclaims release tails before held voices", "[voice]") {
    opk::VoiceManager<2> manager;
    manager.handle(voiceNoteOn(60));
    manager.handle(voiceNoteOn(62));
    manager.handle(voiceNoteOff(60)); // slot 0 is now a release tail

    const auto commands = manager.handle(voiceNoteOn(64));
    REQUIRE(commands.size() == 1);
    CHECK(commands[0].type == opk::VoiceCommandType::Start);
    CHECK(commands[0].voice == 0);
    CHECK(commands[0].note == 64);
    CHECK(commands[0].stolen);

    // With no tail left, the oldest held voice is stolen.
    const auto stolen = manager.handle(voiceNoteOn(65));
    REQUIRE(stolen.size() == 1);
    CHECK(stolen[0].voice == 1); // 62 was older than 64
    CHECK(stolen[0].stolen);
}

TEST_CASE("voice manager retriggers a repeated note", "[voice]") {
    opk::VoiceManager<4> manager;
    manager.handle(voiceNoteOn(60));
    const auto commands = manager.handle(voiceNoteOn(60, 0.5f));
    REQUIRE(commands.size() == 1);
    CHECK(commands[0].voice == 0);
    CHECK(commands[0].velocity == 0.5f);
    CHECK(commands[0].stolen);
    CHECK(manager.activeVoices() == 1);
}

TEST_CASE("voice manager holds released notes under sustain", "[voice]") {
    opk::VoiceManager<4> manager;
    manager.handle(voiceNoteOn(60));
    manager.handle(voiceCc(64, 127));
    CHECK(manager.sustainPedal());

    auto commands = manager.handle(voiceNoteOff(60));
    CHECK(commands.empty()); // pedal keeps it sounding
    CHECK(manager.activeVoices() == 1);
    CHECK(manager.heldVoices() == 1);

    commands = manager.handle(voiceCc(64, 0));
    REQUIRE(commands.size() == 1);
    CHECK(commands[0].type == opk::VoiceCommandType::Release);
    CHECK(commands[0].voice == 0);
}

TEST_CASE("voice manager keeps sostenuto notes", "[voice]") {
    opk::VoiceManager<4> manager;
    manager.handle(voiceNoteOn(60));
    manager.handle(voiceCc(66, 127));
    CHECK(manager.sostenutoPedal());
    CHECK(manager.handle(voiceNoteOff(60)).empty());

    manager.handle(voiceNoteOn(64));
    auto commands = manager.handle(voiceNoteOff(64));
    REQUIRE(commands.size() == 1);
    CHECK(commands[0].note == 64);

    commands = manager.handle(voiceCc(66, 0));
    REQUIRE(commands.size() == 1);
    CHECK(commands[0].note == 60);
}

TEST_CASE("voice manager reads MIDI note bytes", "[voice]") {
    opk::VoiceManager<4> manager;
    opk::Event event;
    event.type = opk::EventType::Midi;
    event.midi = {0x90, 60, 100};

    auto commands = manager.handle(event);
    REQUIRE(commands.size() == 1);
    CHECK(commands[0].type == opk::VoiceCommandType::Start);
    CHECK(commands[0].note == 60);

    event.midi[2] = 0; // velocity zero is a note-off
    commands = manager.handle(event);
    REQUIRE(commands.size() == 1);
    CHECK(commands[0].type == opk::VoiceCommandType::Release);
}

TEST_CASE("voice manager all-sound-off stops every voice", "[voice]") {
    opk::VoiceManager<4> manager;
    manager.handle(voiceNoteOn(60));
    manager.handle(voiceNoteOn(64));
    CHECK(manager.activeVoices() == 2);

    const auto commands = manager.handle(voiceCc(120, 0));
    REQUIRE(commands.size() == 2);
    CHECK(commands[0].type == opk::VoiceCommandType::Stop);
    CHECK(commands[1].type == opk::VoiceCommandType::Stop);
    CHECK(manager.activeVoices() == 0);
}

TEST_CASE("voice manager all-notes-off releases a full voice pool", "[voice]") {
    opk::VoiceManager<8> manager;
    for (int i = 0; i < 8; ++i)
        manager.handle(voiceNoteOn(40 + i));
    CHECK(manager.activeVoices() == 8);

    const auto commands = manager.handle(voiceCc(123, 0));
    CHECK(commands.size() == 8);
    for (const auto& command : commands) {
        CHECK(command.type == opk::VoiceCommandType::Release);
    }
}

TEST_CASE("voice manager honours a reduced polyphony", "[voice]") {
    opk::VoiceManager<4> manager;
    manager.setVoiceCount(2);
    CHECK(manager.voiceCount() == 2);

    manager.handle(voiceNoteOn(60));
    manager.handle(voiceNoteOn(62));
    manager.handle(voiceNoteOn(64)); // steals one of the two
    CHECK(manager.activeVoices() <= 2);
}

TEST_CASE("voice manager stops voices above a reduced polyphony", "[voice]") {
    opk::VoiceManager<4> manager;
    manager.handle(voiceNoteOn(60));
    manager.handle(voiceNoteOn(62));
    manager.handle(voiceNoteOn(64));

    const auto commands = manager.setVoiceCount(1);
    REQUIRE(commands.size() == 2);
    CHECK(commands[0].type == opk::VoiceCommandType::Stop);
    CHECK(commands[0].voice == 1);
    CHECK(commands[1].type == opk::VoiceCommandType::Stop);
    CHECK(commands[1].voice == 2);
    CHECK(manager.activeVoices() == 1);
}
