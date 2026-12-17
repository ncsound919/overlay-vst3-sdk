// Host-free tests for the NC-Sound-Hub port (808 Designer / eightoheight).
//
// The original EightOHeightTests.cpp suite re-expressed on opk::Plugin, plus
// OPK determinism, extremes, block, mono, meters/scope, programs and state
// cases.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <set>
#include <span>
#include <string>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "NcSoundHubPlugin.h"

using Catch::Approx;
using opk::plugins::NcSoundHubPlugin;
using nc::eightoheight::numSubPartials;

namespace {

constexpr double kRate = 48000.0;
constexpr int kBlock = 512;

int indexOf(NcSoundHubPlugin& plugin, const char* id) {
    const auto index = plugin.params().find(id);
    REQUIRE(index != opk::kInvalidParam);
    return index;
}

void setParam(NcSoundHubPlugin& plugin, const char* id, float value) {
    plugin.paramChanged(indexOf(plugin, id), value);
}

float getParam(NcSoundHubPlugin& plugin, const char* id) {
    return plugin.paramValue(indexOf(plugin, id));
}

opk::Event noteEvent(opk::EventType type, int note, float velocity = 0.0f) {
    opk::Event event;
    event.type = type;
    event.note = static_cast<std::int16_t>(note);
    event.value = velocity;
    return event;
}

opk::Event ccEvent(int controller, int value) {
    opk::Event event;
    event.type = opk::EventType::Midi;
    event.midi = {0xB0, static_cast<std::uint8_t>(controller),
                  static_cast<std::uint8_t>(value)};
    return event;
}

struct Harness {
    NcSoundHubPlugin plugin;
    std::vector<float> left;
    std::vector<float> right;
    double rate = kRate;

    explicit Harness(int block = kBlock, double sampleRate = kRate)
        : left(static_cast<std::size_t>(block), 0.0f),
          right(static_cast<std::size_t>(block), 0.0f),
          rate(sampleRate) {
        plugin.prepare(opk::PrepareContext{rate, block});
    }

    void process(std::vector<opk::Event> events = {}) {
        float* channels[2] = {left.data(), right.data()};
        opk::ProcessContext context;
        context.sampleRate = rate;
        context.maxBlockSize = static_cast<int>(left.size());
        plugin.process(context,
                       opk::AudioBlock{channels, 2, static_cast<int>(left.size())}, events);
    }

    void processEvent(const opk::Event& event) { process({event}); }

    void noteOn(int note, float velocity = 0.9f) {
        processEvent(noteEvent(opk::EventType::NoteOn, note, velocity));
    }

    void noteOff(int note) { processEvent(noteEvent(opk::EventType::NoteOff, note)); }
};

float peakOf(const Harness& harness) {
    float peak = 0.0f;
    for (std::size_t i = 0; i < harness.left.size(); ++i) {
        peak = std::max(peak, std::fabs(harness.left[i]));
        peak = std::max(peak, std::fabs(harness.right[i]));
    }
    return peak;
}

double energyOf(const Harness& harness) {
    double sum = 0.0;
    for (std::size_t i = 0; i < harness.left.size(); ++i) {
        sum += static_cast<double>(harness.left[i]) * harness.left[i];
        sum += static_cast<double>(harness.right[i]) * harness.right[i];
    }
    return sum;
}

bool allFinite(const Harness& harness) {
    for (std::size_t i = 0; i < harness.left.size(); ++i) {
        if (!std::isfinite(harness.left[i]) || !std::isfinite(harness.right[i])) return false;
    }
    return true;
}

} // namespace

TEST_CASE("The plugin exposes the complete 808 parameter set", "[nc-sound-hub]") {
    NcSoundHubPlugin plugin;

    REQUIRE(plugin.params().size() == 25);

    std::set<std::string> ids;
    for (int i = 0; i < plugin.params().size(); ++i) {
        const auto& info = plugin.params().info(i);
        ids.insert(std::string(info.id));

        // Every parameter the host enumerates must be reachable through the
        // registry, or an editor binding would silently fail.
        REQUIRE(plugin.params().find(info.id) == i);
        REQUIRE(plugin.params().stableId(i) == opk::stableParamId(info.id));
        REQUIRE(info.min <= info.defaultValue);
        REQUIRE(info.defaultValue <= info.max);
    }

    for (const char* id : {"a_wave", "a_pitch_atk", "a_decay", "c_level", "g_glide_time",
                           "m_lock_on", "out_clip", "pc_on", "pc_circuit"}) {
        REQUIRE(ids.count(id) == 1);
    }

    REQUIRE(plugin.meters().size() == 2);
    REQUIRE(plugin.meters().find("out.l") != opk::kInvalidMeter);
    REQUIRE(plugin.meters().find("out.r") != opk::kInvalidMeter);
}

TEST_CASE("Parameter defaults match the original layout", "[nc-sound-hub]") {
    NcSoundHubPlugin plugin;

    CHECK(getParam(plugin, "a_wave") == 0.0f);
    CHECK(getParam(plugin, "a_pitch_atk") == 12.0f);
    CHECK(getParam(plugin, "a_pitch_dec") == -24.0f);
    CHECK(getParam(plugin, "a_pitch_curve") == Approx(0.7f));
    CHECK(getParam(plugin, "a_pitch_time") == 350.0f);
    CHECK(getParam(plugin, "a_decay") == 1200.0f);
    CHECK(getParam(plugin, "a_sustain") == 0.0f);
    CHECK(getParam(plugin, "a_level") == 0.0f);
    CHECK(getParam(plugin, "c_level") == 0.0f);
    CHECK(getParam(plugin, "c_damping") == Approx(0.4f));
    CHECK(getParam(plugin, "c_tilt") == 0.0f);
    CHECK(getParam(plugin, "g_glide_time") == 80.0f);
    CHECK(getParam(plugin, "g_glide_mode") == 0.0f);
    CHECK(getParam(plugin, "g_voices") == 8.0f);
    CHECK(getParam(plugin, "m_lock_on") == 1.0f);
    CHECK(getParam(plugin, "m_xover") == 120.0f);
    CHECK(getParam(plugin, "out_sub_filter") == 30.0f);
    CHECK(getParam(plugin, "out_clip") == -1.0f);
    CHECK(getParam(plugin, "out_level") == 0.0f);
    CHECK(getParam(plugin, "pc_on") == 0.0f);
    CHECK(getParam(plugin, "pc_circuit") == 0.0f);
    CHECK(getParam(plugin, "pc_drive") == 6.0f);
    CHECK(getParam(plugin, "pc_iron") == Approx(0.3f));
    CHECK(getParam(plugin, "pc_tone") == 0.0f);
    CHECK(getParam(plugin, "pc_out") == 0.0f);
}

TEST_CASE("A note on produces audio and silence before it", "[nc-sound-hub]") {
    Harness harness;

    harness.process();
    REQUIRE(peakOf(harness) < 1.0e-6f);

    harness.noteOn(36, 1.0f);

    REQUIRE(harness.plugin.engine().activeVoiceCount() == 1);
    REQUIRE(peakOf(harness) > 0.01f);
    REQUIRE(allFinite(harness));
}

TEST_CASE("The clipper never passes its ceiling", "[nc-sound-hub]") {
    Harness harness;

    setParam(harness.plugin, "a_level", 0.0f);
    setParam(harness.plugin, "out_clip", -6.0f);
    setParam(harness.plugin, "out_level", 12.0f);
    setParam(harness.plugin, "a_decay", 8000.0f);
    setParam(harness.plugin, "a_sustain", 1.0f);

    harness.noteOn(31, 1.0f);

    const auto ceiling = std::pow(10.0f, -6.0f / 20.0f);

    for (int i = 0; i < kBlock; ++i) {
        REQUIRE(std::abs(harness.left[static_cast<std::size_t>(i)]) <= ceiling + 1.0e-4f);
        REQUIRE(std::abs(harness.right[static_cast<std::size_t>(i)]) <= ceiling + 1.0e-4f);
    }
}

TEST_CASE("Mono lock collapses the sub band to one signal", "[nc-sound-hub]") {
    Harness harness;

    setParam(harness.plugin, "m_lock_on", 1.0f);
    setParam(harness.plugin, "m_xover", 300.0f);

    harness.noteOn(28, 1.0f);

    // With the crossover above the note, no width exists in the low band, so
    // both channels must carry the same samples.
    for (int i = 0; i < kBlock; ++i) {
        REQUIRE(harness.left[static_cast<std::size_t>(i)] ==
                Approx(harness.right[static_cast<std::size_t>(i)]).margin(1.0e-6));
    }
}

TEST_CASE("The pitch envelope sweeps without stopping the note", "[nc-sound-hub]") {
    Harness harness;

    setParam(harness.plugin, "a_pitch_atk", 24.0f);
    setParam(harness.plugin, "a_pitch_dec", -24.0f);
    setParam(harness.plugin, "a_pitch_time", 50.0f);
    setParam(harness.plugin, "a_decay", 4000.0f);
    setParam(harness.plugin, "a_sustain", 1.0f);

    harness.noteOn(33, 1.0f);
    REQUIRE(peakOf(harness) > 0.0f);

    for (int block = 0; block < 8; ++block) {
        harness.process();
    }

    REQUIRE(harness.plugin.engine().activeVoiceCount() == 1);
    REQUIRE(peakOf(harness) > 0.0f);
}

TEST_CASE("The sub-harmonic layer adds energy", "[nc-sound-hub]") {
    Harness dry;
    Harness wet;

    setParam(wet.plugin, "c_level", 1.0f);

    dry.noteOn(36, 1.0f);
    wet.noteOn(36, 1.0f);

    REQUIRE(numSubPartials == 5);
    REQUIRE(peakOf(wet) > 0.0f);
    REQUIRE(energyOf(wet) > energyOf(dry));
}

TEST_CASE("State survives a save and reload", "[nc-sound-hub]") {
    NcSoundHubPlugin source;
    setParam(source, "a_decay", 4321.0f);
    setParam(source, "c_level", 0.66f);
    setParam(source, "pc_on", 1.0f);
    setParam(source, "pc_circuit", 4.0f);

    std::vector<std::byte> bytes(4096);
    opk::StateWriter writer(std::span<std::byte>(bytes.data(), bytes.size()));
    source.saveState(writer);
    REQUIRE(writer.finalize());
    REQUIRE(writer.bytesWritten() > 0);

    opk::StateReader reader(std::span<const std::byte>(bytes.data(), writer.bytesWritten()));
    REQUIRE(reader.ok());

    NcSoundHubPlugin destination;
    REQUIRE(destination.loadState(reader));

    REQUIRE(getParam(destination, "a_decay") == Approx(4321.0f).margin(0.5));
    REQUIRE(getParam(destination, "c_level") == Approx(0.66f).margin(0.001));
    REQUIRE(getParam(destination, "pc_circuit") == Approx(4.0f).margin(0.01));
}

TEST_CASE("State round-trips every parameter", "[nc-sound-hub]") {
    NcSoundHubPlugin source;

    for (int i = 0; i < source.params().size(); ++i) {
        const auto& info = source.params().info(i);
        source.paramChanged(i, info.min + (info.max - info.min) * 0.25f);
    }

    std::vector<std::byte> bytes(8192);
    opk::StateWriter writer(std::span<std::byte>(bytes.data(), bytes.size()));
    source.saveState(writer);
    REQUIRE(writer.finalize());

    opk::StateReader reader(std::span<const std::byte>(bytes.data(), writer.bytesWritten()));
    REQUIRE(reader.ok());

    NcSoundHubPlugin destination;
    REQUIRE(destination.loadState(reader));

    for (int i = 0; i < source.params().size(); ++i) {
        REQUIRE(destination.paramValue(i) == Approx(source.paramValue(i)).margin(1.0e-5));
    }
}

TEST_CASE("A corrupted state chunk is rejected", "[nc-sound-hub]") {
    NcSoundHubPlugin source;
    setParam(source, "a_decay", 1234.0f);

    std::vector<std::byte> bytes(4096);
    opk::StateWriter writer(std::span<std::byte>(bytes.data(), bytes.size()));
    source.saveState(writer);
    REQUIRE(writer.finalize());

    bytes[opk::kStateHeaderSize + 4] ^= std::byte{0x5A};

    opk::StateReader reader(std::span<const std::byte>(bytes.data(), writer.bytesWritten()));
    REQUIRE_FALSE(reader.ok());

    NcSoundHubPlugin destination;
    REQUIRE_FALSE(destination.loadState(reader));
}

TEST_CASE("All notes off tails out and all sound off silences at once", "[nc-sound-hub]") {
    // CC123 is a release: the 808 tail must ring out and then empty the pool.
    // CC120 is the panic and must go silent on the same block.
    Harness harness;

    for (int note = 30; note < 36; ++note) {
        harness.noteOn(note);
    }

    REQUIRE(harness.plugin.engine().activeVoiceCount() > 0);

    harness.processEvent(ccEvent(123, 0));
    REQUIRE(peakOf(harness) > 1.0e-4f);

    // Release is exponential, roughly 73 ms to -80 dB, so let it run out.
    for (int block = 0; block < 32; ++block) {
        harness.process();
    }

    REQUIRE(harness.plugin.engine().activeVoiceCount() == 0);

    harness.noteOn(40);
    REQUIRE(harness.plugin.engine().activeVoiceCount() > 0);

    harness.processEvent(ccEvent(120, 0));
    REQUIRE(harness.plugin.engine().activeVoiceCount() == 0);
    REQUIRE(peakOf(harness) < 1.0e-6f);
}

TEST_CASE("The same events render the same bytes twice", "[nc-sound-hub]") {
    const auto render = [] {
        Harness harness;

        setParam(harness.plugin, "a_wave", 2.0f);
        setParam(harness.plugin, "c_level", 0.5f);
        setParam(harness.plugin, "pc_on", 1.0f);
        setParam(harness.plugin, "pc_circuit", 3.0f);
        setParam(harness.plugin, "g_glide_time", 100.0f);

        harness.noteOn(36, 0.8f);
        std::vector<float> recorded(harness.left.begin(), harness.left.end());

        for (int block = 0; block < 8; ++block) {
            harness.process();
            recorded.insert(recorded.end(), harness.left.begin(), harness.left.end());
        }

        harness.noteOff(36);
        for (int block = 0; block < 8; ++block) {
            harness.process();
            recorded.insert(recorded.end(), harness.left.begin(), harness.left.end());
        }
        return recorded;
    };

    const auto first = render();
    const auto second = render();

    REQUIRE(first.size() == second.size());
    for (std::size_t i = 0; i < first.size(); ++i) {
        REQUIRE(first[i] == second[i]);
    }
}

TEST_CASE("Parameter extremes stay finite and inside the clipper", "[nc-sound-hub]") {
    Harness minimum;
    for (int i = 0; i < minimum.plugin.params().size(); ++i) {
        const auto& info = minimum.plugin.params().info(i);
        minimum.plugin.paramChanged(i, info.min);
    }
    minimum.noteOn(36, 1.0f);
    REQUIRE(allFinite(minimum));

    Harness maximum;
    for (int i = 0; i < maximum.plugin.params().size(); ++i) {
        const auto& info = maximum.plugin.params().info(i);
        maximum.plugin.paramChanged(i, info.max);
    }
    maximum.noteOn(36, 1.0f);
    REQUIRE(allFinite(maximum));

    // At maximum the clipper sits at 0 dBTP, so 1.0 is the hard bound.
    for (int i = 0; i < kBlock; ++i) {
        REQUIRE(std::abs(maximum.left[static_cast<std::size_t>(i)]) <= 1.0f + 1.0e-4f);
        REQUIRE(std::abs(maximum.right[static_cast<std::size_t>(i)]) <= 1.0f + 1.0e-4f);
    }
}

TEST_CASE("Every wave shape is audible and finite", "[nc-sound-hub]") {
    for (int wave = 0; wave < 5; ++wave) {
        Harness harness;
        setParam(harness.plugin, "a_wave", static_cast<float>(wave));
        harness.noteOn(36, 1.0f);

        INFO("wave " << wave);
        REQUIRE(allFinite(harness));
        REQUIRE(peakOf(harness) > 0.001f);
    }
}

TEST_CASE("The voice limit caps the pool", "[nc-sound-hub]") {
    Harness harness;
    setParam(harness.plugin, "g_voices", 1.0f);

    harness.noteOn(36);
    harness.noteOn(40);
    harness.noteOn(43);

    REQUIRE(harness.plugin.engine().activeVoiceCount() <= 1);
}

TEST_CASE("Glide retargets a sounding voice instead of stacking", "[nc-sound-hub]") {
    Harness harness;
    setParam(harness.plugin, "g_glide_time", 200.0f);

    harness.noteOn(36);
    REQUIRE(harness.plugin.engine().activeVoiceCount() == 1);

    harness.noteOn(43);
    REQUIRE(harness.plugin.engine().activeVoiceCount() == 1);

    // Without glide the second note opens a second voice.
    Harness staccato;
    setParam(staccato.plugin, "g_glide_time", 0.0f);
    staccato.noteOn(36);
    staccato.noteOn(43);
    REQUIRE(staccato.plugin.engine().activeVoiceCount() == 2);
}

TEST_CASE("A mono layout renders through the mirrored character path", "[nc-sound-hub]") {
    NcSoundHubPlugin plugin;
    plugin.prepare(opk::PrepareContext{kRate, kBlock});

    std::vector<float> mono(kBlock, 0.0f);
    float* channels[1] = {mono.data()};

    opk::ProcessContext context;
    context.sampleRate = kRate;
    context.maxBlockSize = kBlock;

    const auto event = noteEvent(opk::EventType::NoteOn, 36, 1.0f);
    plugin.process(context, opk::AudioBlock{channels, 1, kBlock}, {&event, 1});

    float peak = 0.0f;
    for (const float sample : mono) {
        REQUIRE(std::isfinite(sample));
        peak = std::max(peak, std::fabs(sample));
    }
    REQUIRE(peak > 0.01f);
}

TEST_CASE("Meters and the scope publish the rendered output", "[nc-sound-hub]") {
    Harness harness;
    harness.noteOn(36, 1.0f);

    const auto meterL = harness.plugin.meters().find("out.l");
    REQUIRE(meterL != opk::kInvalidMeter);
    REQUIRE(harness.plugin.meters().value(meterL) > -60.0f);

    std::array<float, 128> interleaved{};
    const int frames = harness.plugin.scope()->read(interleaved.data(), 64);
    REQUIRE(frames > 0);
}

TEST_CASE("The factory programs recall the original presets", "[nc-sound-hub]") {
    NcSoundHubPlugin plugin;

    REQUIRE(plugin.numPrograms() == 4);
    REQUIRE(std::string(plugin.programName(0)) == "Sub 808");
    REQUIRE(std::string(plugin.programName(1)) == "Long Boom");
    REQUIRE(std::string(plugin.programName(2)) == "Punch 808");
    REQUIRE(std::string(plugin.programName(3)) == "Distorted Slide");
    REQUIRE(plugin.programName(4) == nullptr);

    plugin.setProgram(1);
    CHECK(plugin.currentProgram() == 1);
    CHECK(getParam(plugin, "a_pitch_time") == 200.0f);
    CHECK(getParam(plugin, "a_decay") == 3200.0f);
    CHECK(getParam(plugin, "a_sustain") == Approx(0.55f));
    CHECK(getParam(plugin, "c_level") == Approx(0.35f));
    CHECK(getParam(plugin, "c_damping") == Approx(0.55f));
    CHECK(getParam(plugin, "g_glide_time") == 0.0f);
    CHECK(getParam(plugin, "a_wave") == 0.0f);

    plugin.setProgram(3);
    CHECK(getParam(plugin, "a_wave") == 2.0f);
    CHECK(getParam(plugin, "g_glide_time") == 120.0f);
}

TEST_CASE("Parameter writes clamp to the schema range", "[nc-sound-hub]") {
    NcSoundHubPlugin plugin;

    setParam(plugin, "a_decay", 1.0e9f);
    CHECK(getParam(plugin, "a_decay") == 8000.0f);

    setParam(plugin, "a_decay", -1.0e9f);
    CHECK(getParam(plugin, "a_decay") == 10.0f);

    const float before = getParam(plugin, "a_level");
    plugin.paramChanged(indexOf(plugin, "a_level"), std::nanf(""));
    CHECK(getParam(plugin, "a_level") == before);
}

TEST_CASE("Velocity scales the voice output", "[nc-sound-hub]") {
    Harness loud;
    Harness soft;

    setParam(soft.plugin, "a_sustain", 1.0f);
    setParam(loud.plugin, "a_sustain", 1.0f);

    soft.noteOn(36, 0.2f);
    loud.noteOn(36, 1.0f);

    REQUIRE(peakOf(loud) > peakOf(soft));
}
