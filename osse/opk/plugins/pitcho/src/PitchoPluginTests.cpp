// Host-free tests for the PitchO OPK port: parameter registry, versioned
// state, latency, pitch-shift accuracy, harmonizer note handling, hold, mono
// blocks, oversized blocks and non-finite input.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <span>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "PitchOPlugin.h"
#include "dsp/FFT.h"

namespace {

using opk::plugins::PitchoPlugin;

constexpr double kSampleRate = 48000.0;
constexpr int kBlock = 512;

opk::ProcessContext makeContext() {
    opk::ProcessContext context;
    context.sampleRate = kSampleRate;
    context.maxBlockSize = kBlock;
    context.transport.bpm = 120.0;
    context.transport.playing = true;
    return context;
}

void fillSine(std::vector<float>& left, std::vector<float>& right, long long startSample,
              float frequency = 440.0f, float amplitude = 0.3f) {
    const auto n = left.size();
    for (std::size_t i = 0; i < n; ++i) {
        const auto t = startSample + static_cast<long long>(i);
        const float s = amplitude * std::sin(static_cast<float>(pitcho::kTwoPi) * frequency *
                                            static_cast<float>(t) /
                                            static_cast<float>(kSampleRate));
        left[i] = s;
        right[i] = s;
    }
}

void processBlocks(PitchoPlugin& plugin, int blocks, std::vector<float>* collected = nullptr,
                   std::span<const opk::Event> events = {}, long long* sampleCounter = nullptr) {
    const auto context = makeContext();
    std::vector<float> left(kBlock), right(kBlock);
    float* channels[2] = {left.data(), right.data()};
    for (int b = 0; b < blocks; ++b) {
        fillSine(left, right, sampleCounter ? *sampleCounter : 0);
        if (sampleCounter) *sampleCounter += kBlock;
        // Events only matter for the first block in these tests.
        plugin.process(context, opk::AudioBlock{channels, 2, kBlock}, b == 0 ? events : std::span<const opk::Event>{});
        if (collected) collected->insert(collected->end(), left.begin(), left.end());
    }
}

// Dominant frequency of x (Hann-windowed FFT, n a power of two).
double dominantFrequency(const float* x, int n) {
    pitcho::FFT fft(n);
    std::vector<float> re(static_cast<std::size_t>(n)), im(static_cast<std::size_t>(n), 0.0f);
    for (int i = 0; i < n; ++i) {
        re[static_cast<std::size_t>(i)] =
            x[i] * (0.5f - 0.5f * static_cast<float>(std::cos(pitcho::kTwoPi * i / n)));
    }
    fft.forward(re.data(), im.data());
    int best = 1;
    double bestMag = 0.0;
    for (int k = 1; k < n / 2; ++k) {
        const double mag = std::hypot(re[static_cast<std::size_t>(k)], im[static_cast<std::size_t>(k)]);
        if (mag > bestMag) {
            bestMag = mag;
            best = k;
        }
    }
    return best * kSampleRate / n;
}

double rms(const std::vector<float>& x, std::size_t from = 0) {
    double sum = 0.0;
    std::size_t count = 0;
    for (std::size_t i = from; i < x.size(); ++i) {
        sum += static_cast<double>(x[i]) * x[i];
        ++count;
    }
    return count ? std::sqrt(sum / static_cast<double>(count)) : 0.0;
}

} // namespace

TEST_CASE("pitcho registers the full parameter set", "[pitcho]") {
    PitchoPlugin plugin;
    CHECK(plugin.params().size() == PitchoPlugin::kNumParams);
    CHECK(plugin.params().size() == 78);
    CHECK(plugin.info().uniqueId == opk::generated::kPluginUniqueId);

    for (const char* id : {"pitch", "formant", "engine", "output_gain", "mode", "harm_mode",
                           "scale_type", "v0on", "v7pan", "prime_cap"}) {
        const opk::ParamIndex index = plugin.params().find(id);
        REQUIRE(index != opk::kInvalidParam);
        CHECK(plugin.params().info(index).id == id);
    }
    // Stable IDs are unique by construction; the registry refuses duplicates.
    CHECK(plugin.params().find("v0on") != plugin.params().find("v0degree"));
}

TEST_CASE("pitcho state round-trips through the versioned chunk", "[pitcho]") {
    PitchoPlugin source;
    source.paramChanged(PitchoPlugin::kPitch, 7.5f);
    source.paramChanged(PitchoPlugin::kQuality, 2.0f);
    source.paramChanged(PitchoPlugin::kMode, 1.0f);
    source.paramChanged(PitchoPlugin::voiceParam(3, PitchoPlugin::kVoicePan), -0.4f);

    std::array<std::byte, 8192> bytes{};
    opk::StateWriter writer(bytes);
    source.saveState(writer);
    REQUIRE(writer.finalize());
    REQUIRE(writer.bytesWritten() > opk::kStateHeaderSize);

    opk::StateReader reader(std::span<const std::byte>(bytes.data(), writer.bytesWritten()));
    REQUIRE(reader.ok());

    PitchoPlugin restored;
    REQUIRE(restored.loadState(reader));
    for (int i = 0; i < PitchoPlugin::kNumParams; ++i) {
        CHECK(std::abs(restored.paramValue(i) - source.paramValue(i)) < 1e-4f);
    }
    CHECK(std::abs(restored.paramValue(PitchoPlugin::kPitch) - 7.5f) < 1e-4f);

    // A flipped payload byte must fail the CRC check, not load garbage.
    bytes[opk::kStateHeaderSize + 1] ^= std::byte{0xFF};
    opk::StateReader corrupted(std::span<const std::byte>(bytes.data(), writer.bytesWritten()));
    CHECK_FALSE(corrupted.ok());
}

TEST_CASE("pitcho reports the engine latency", "[pitcho]") {
    PitchoPlugin plugin;
    plugin.prepare(opk::PrepareContext{kSampleRate, kBlock});
    CHECK(plugin.latencySamples() > 0);
    CHECK(plugin.latencySamples() == 2048); // 2048-point FFT at 48 kHz, Normal quality
}

TEST_CASE("pitcho shifts a sine up an octave", "[pitcho]") {
    PitchoPlugin plugin;
    plugin.prepare(opk::PrepareContext{kSampleRate, kBlock});
    plugin.paramChanged(PitchoPlugin::kPitch, 12.0f);
    plugin.paramChanged(PitchoPlugin::kGesture, 0.0f);
    plugin.paramChanged(PitchoPlugin::kMix, 1.0f);

    std::vector<float> output;
    long long sample = 0;
    processBlocks(plugin, 40, &output, {}, &sample); // 20480 samples, past the latency

    constexpr int kFft = 8192;
    REQUIRE(output.size() >= static_cast<std::size_t>(kFft));
    const double peak = dominantFrequency(output.data() + output.size() - kFft, kFft);
    CHECK(std::abs(peak - 880.0) < 20.0);
}

TEST_CASE("pitcho mix zero keeps the delayed dry", "[pitcho]") {
    PitchoPlugin plugin;
    plugin.prepare(opk::PrepareContext{kSampleRate, kBlock});
    plugin.paramChanged(PitchoPlugin::kMix, 0.0f);

    std::vector<float> output;
    long long sample = 0;
    processBlocks(plugin, 16, &output, {}, &sample);

    // After the latency the output is the delayed input: same energy.
    const auto from = static_cast<std::size_t>(plugin.latencySamples() + kBlock);
    REQUIRE(output.size() > from);
    const double in = rms(output, from);
    CHECK(in > 0.15); // 0.3 amplitude sine -> ~0.21 rms
    CHECK(in < 0.25);
}

TEST_CASE("pitcho harmonizer sounds on note on", "[pitcho]") {
    PitchoPlugin plugin;
    plugin.prepare(opk::PrepareContext{kSampleRate, kBlock});
    plugin.paramChanged(PitchoPlugin::kMode, 1.0f); // Harmonizer
    plugin.paramChanged(PitchoPlugin::kHarmMode, 0.0f);
    plugin.paramChanged(PitchoPlugin::kMix, 1.0f);

    opk::Event noteOn;
    noteOn.type = opk::EventType::NoteOn;
    noteOn.sampleOffset = 0;
    noteOn.note = 64;
    noteOn.value = 1.0f;
    const std::array<opk::Event, 1> events{noteOn};

    std::vector<float> output;
    long long sample = 0;
    processBlocks(plugin, 24, &output, events, &sample);

    const auto from = static_cast<std::size_t>(plugin.latencySamples() + kBlock);
    REQUIRE(output.size() > from);
    CHECK(rms(output, from) > 0.01);
    CHECK(std::all_of(output.begin(), output.end(), [](float x) { return std::isfinite(x); }));
}

TEST_CASE("pitcho hold keeps the note through note off", "[pitcho]") {
    PitchoPlugin plugin;
    plugin.prepare(opk::PrepareContext{kSampleRate, kBlock});
    plugin.paramChanged(PitchoPlugin::kMode, 1.0f);
    plugin.paramChanged(PitchoPlugin::kHold, 1.0f);

    opk::Event noteOn;
    noteOn.type = opk::EventType::NoteOn;
    noteOn.note = 60;
    noteOn.value = 1.0f;
    const std::array<opk::Event, 1> on{noteOn};
    processBlocks(plugin, 16, nullptr, on);

    opk::Event noteOff;
    noteOff.type = opk::EventType::NoteOff;
    noteOff.note = 60;
    const std::array<opk::Event, 1> off{noteOff};
    std::vector<float> output;
    processBlocks(plugin, 16, &output, off);

    // The note-off was swallowed: the voice still sounds well past the release.
    CHECK(rms(output, output.size() / 2) > 0.005);
}

TEST_CASE("pitcho survives a mono block after a stereo prepare", "[pitcho]") {
    PitchoPlugin plugin;
    plugin.prepare(opk::PrepareContext{kSampleRate, kBlock});

    const auto context = makeContext();
    std::vector<float> mono(kBlock);
    float* channels[1] = {mono.data()};
    for (int b = 0; b < 4; ++b) {
        std::fill(mono.begin(), mono.end(), 0.25f);
        plugin.process(context, opk::AudioBlock{channels, 1, kBlock}, {});
        CHECK(std::all_of(mono.begin(), mono.end(), [](float x) { return std::isfinite(x); }));
    }
}

TEST_CASE("pitcho slices blocks larger than the prepared size", "[pitcho]") {
    PitchoPlugin plugin;
    plugin.prepare(opk::PrepareContext{kSampleRate, 64});

    const auto context = makeContext();
    std::vector<float> left(1024), right(1024);
    float* channels[2] = {left.data(), right.data()};
    fillSine(left, right, 0);
    plugin.process(context, opk::AudioBlock{channels, 2, 1024}, {});
    CHECK(std::all_of(left.begin(), left.end(), [](float x) { return std::isfinite(x); }));
}

TEST_CASE("pitcho sanitises non-finite input", "[pitcho]") {
    PitchoPlugin plugin;
    plugin.prepare(opk::PrepareContext{kSampleRate, kBlock});

    const auto context = makeContext();
    std::vector<float> left(kBlock), right(kBlock);
    float* channels[2] = {left.data(), right.data()};
    for (int i = 0; i < kBlock; ++i) {
        left[static_cast<std::size_t>(i)] = (i & 1) ? std::nanf("") : std::numeric_limits<float>::infinity();
        right[static_cast<std::size_t>(i)] = -std::numeric_limits<float>::infinity();
    }
    plugin.process(context, opk::AudioBlock{channels, 2, kBlock}, {});
    CHECK(std::all_of(left.begin(), left.end(), [](float x) { return std::isfinite(x); }));
    CHECK(std::all_of(right.begin(), right.end(), [](float x) { return std::isfinite(x); }));
}

TEST_CASE("pitcho factory programs apply their preset", "[pitcho]") {
    PitchoPlugin plugin;
    REQUIRE(plugin.numPrograms() == 6);
    REQUIRE(std::string(plugin.programName(0)) == "Whammy Octave");
    CHECK(plugin.programName(6) == nullptr);

    plugin.setProgram(0);
    CHECK(plugin.currentProgram() == 0);
    CHECK(plugin.paramValue(PitchoPlugin::kPitch) == 12.0f);

    // Each program starts from the defaults, not from the previous program.
    plugin.setProgram(2);
    CHECK(plugin.paramValue(PitchoPlugin::kPitch) == 5.0f);
    CHECK(plugin.paramValue(PitchoPlugin::kPreserve) == 1.0f);
    CHECK(plugin.paramValue(PitchoPlugin::kFormant) == -4.0f);
}

TEST_CASE("pitcho A/B compare swaps full parameter snapshots", "[pitcho]") {
    PitchoPlugin plugin;
    plugin.paramChanged(PitchoPlugin::kPitch, 3.0f);
    plugin.uiAction("switchAB", "");
    // First use: both slots start identical.
    CHECK(plugin.paramValue(PitchoPlugin::kPitch) == 3.0f);

    plugin.paramChanged(PitchoPlugin::kPitch, -5.0f);
    plugin.uiAction("switchAB", "");
    CHECK(plugin.paramValue(PitchoPlugin::kPitch) == 3.0f);
    plugin.uiAction("switchAB", "");
    CHECK(plugin.paramValue(PitchoPlugin::kPitch) == -5.0f);

    // The slot is visible to the UI.
    CHECK(plugin.uiStateJson().find("\"ab\":") != std::string::npos);
}

TEST_CASE("pitcho midi learn binds a cc and applies it", "[pitcho]") {
    PitchoPlugin plugin;
    plugin.prepare(opk::PrepareContext{kSampleRate, kBlock});
    plugin.uiAction("startMidiLearn", "pitch");

    const auto context = makeContext();
    std::vector<float> left(kBlock), right(kBlock);
    float* channels[2] = {left.data(), right.data()};
    const auto cc = [](int number, int value) {
        opk::Event event;
        event.type = opk::EventType::Midi;
        event.midi = {0xB0, static_cast<std::uint8_t>(number),
                      static_cast<std::uint8_t>(value)};
        return event;
    };

    const std::array<opk::Event, 1> bind{cc(7, 0)};
    plugin.process(context, opk::AudioBlock{channels, 2, kBlock}, bind);
    CHECK(plugin.uiStateJson().find("\"pitch\":7") != std::string::npos);
    CHECK(plugin.uiStateJson().find("\"learning\":null") != std::string::npos);

    const std::array<opk::Event, 1> move{cc(7, 127)};
    plugin.process(context, opk::AudioBlock{channels, 2, kBlock}, move);
    CHECK(std::abs(plugin.paramValue(PitchoPlugin::kPitch) - 24.0f) < 0.01f);

    // The change is reported to the adapter so the host and editor follow.
    REQUIRE(plugin.paramChanges() != nullptr);
    opk::ParamChange change;
    REQUIRE(plugin.paramChanges()->pop(change));
    CHECK(change.index == PitchoPlugin::kPitch);
    CHECK(std::abs(change.normalised - 1.0f) < 0.01f);

    // The map travels in the state chunk.
    std::array<std::byte, 8192> bytes{};
    opk::StateWriter writer(bytes);
    plugin.saveState(writer);
    REQUIRE(writer.finalize());
    opk::StateReader reader(std::span<const std::byte>(bytes.data(), writer.bytesWritten()));
    REQUIRE(reader.ok());
    PitchoPlugin restored;
    REQUIRE(restored.loadState(reader));
    CHECK(restored.uiStateJson().find("\"pitch\":7") != std::string::npos);
}

TEST_CASE("pitcho honours the MIDI channel filter", "[pitcho]") {
    PitchoPlugin plugin;
    plugin.prepare(opk::PrepareContext{kSampleRate, kBlock});
    plugin.paramChanged(PitchoPlugin::kMode, 1.0f);       // harmonizer
    plugin.paramChanged(PitchoPlugin::kMidiChannel, 1.0f); // "1"

    const auto context = makeContext();
    std::vector<float> left(kBlock), right(kBlock);
    float* channels[2] = {left.data(), right.data()};
    const auto noteOn = [](std::uint8_t channel) {
        opk::Event event;
        event.type = opk::EventType::NoteOn;
        event.note = 60;
        event.value = 1.0f;
        event.channel = channel;
        return event;
    };

    const opk::MeterIndex voices = plugin.meters().find("voices.active");
    REQUIRE(voices != opk::kInvalidMeter);

    // Channel 2 is filtered out: no voice starts.
    const std::array<opk::Event, 1> wrong{noteOn(1)};
    plugin.process(context, opk::AudioBlock{channels, 2, kBlock}, wrong);
    plugin.process(context, opk::AudioBlock{channels, 2, kBlock}, {});
    CHECK(plugin.meters().value(voices) == 0.0f);

    // Channel 1 is accepted.
    const std::array<opk::Event, 1> accepted{noteOn(0)};
    plugin.process(context, opk::AudioBlock{channels, 2, kBlock}, accepted);
    plugin.process(context, opk::AudioBlock{channels, 2, kBlock}, {});
    CHECK(plugin.meters().value(voices) > 0.0f);
}

TEST_CASE("pitcho undo and redo coalesce a burst of changes", "[pitcho]") {
    PitchoPlugin plugin;
    plugin.paramChanged(PitchoPlugin::kPitch, 3.0f); // undo point holds the pre-burst state
    plugin.paramChanged(PitchoPlugin::kPitch, 5.0f); // same burst: coalesced
    CHECK(plugin.paramValue(PitchoPlugin::kPitch) == 5.0f);

    plugin.uiAction("undo", "");
    CHECK(plugin.paramValue(PitchoPlugin::kPitch) == 0.0f);
    plugin.uiAction("redo", "");
    CHECK(plugin.paramValue(PitchoPlugin::kPitch) == 5.0f);
}

TEST_CASE("pitcho pitch sync mirrors a master", "[pitcho]") {
    PitchoPlugin master;
    PitchoPlugin follower;
    master.prepare(opk::PrepareContext{kSampleRate, kBlock});
    follower.prepare(opk::PrepareContext{kSampleRate, kBlock});

    master.paramChanged(PitchoPlugin::kPitch, 5.5f);
    master.paramChanged(PitchoPlugin::kSyncRole, 1.0f);   // Master
    follower.paramChanged(PitchoPlugin::kSyncRole, 2.0f); // Follow

    const auto context = makeContext();
    std::vector<float> left(kBlock), right(kBlock);
    float* channels[2] = {left.data(), right.data()};
    for (int i = 0; i < 4; ++i) {
        master.process(context, opk::AudioBlock{channels, 2, kBlock}, {});
        follower.process(context, opk::AudioBlock{channels, 2, kBlock}, {});
    }

    const opk::MeterIndex meter = follower.meters().find("sync.pitch");
    REQUIRE(meter != opk::kInvalidMeter);
    CHECK(std::abs(follower.meters().value(meter) - 5.5f) < 1e-4f);
}

TEST_CASE("pitcho rounds choice events to the nearest index", "[pitcho]") {
    PitchoPlugin plugin;
    plugin.prepare(opk::PrepareContext{kSampleRate, kBlock});

    // Quality is 0..2: a host value just below the middle must land on 1.
    opk::Event event;
    event.type = opk::EventType::ParamValue;
    event.param = PitchoPlugin::kQuality;
    event.value = 0.4999f;
    const std::array<opk::Event, 1> events{event};

    std::vector<float> left(kBlock), right(kBlock);
    float* channels[2] = {left.data(), right.data()};
    plugin.process(makeContext(), opk::AudioBlock{channels, 2, kBlock}, events);
    CHECK(plugin.paramValue(PitchoPlugin::kQuality) == 1.0f);
}

TEST_CASE("pitcho loadState replaces the midi map", "[pitcho]") {
    const auto context = makeContext();
    std::vector<float> left(kBlock), right(kBlock);
    float* channels[2] = {left.data(), right.data()};
    const auto bindCc = [&](PitchoPlugin& plugin, const char* param, std::uint8_t number) {
        plugin.prepare(opk::PrepareContext{kSampleRate, kBlock});
        plugin.uiAction("startMidiLearn", param);
        opk::Event event;
        event.type = opk::EventType::Midi;
        event.midi = {0xB0, number, 64};
        const std::array<opk::Event, 1> events{event};
        plugin.process(context, opk::AudioBlock{channels, 2, kBlock}, events);
    };

    PitchoPlugin source;
    bindCc(source, "pitch", 7);
    std::array<std::byte, 8192> bytes{};
    opk::StateWriter writer(bytes);
    source.saveState(writer);
    REQUIRE(writer.finalize());

    PitchoPlugin target;
    bindCc(target, "formant", 1);
    REQUIRE(target.uiStateJson().find("\"formant\":1") != std::string::npos);

    opk::StateReader reader(std::span<const std::byte>(bytes.data(), writer.bytesWritten()));
    REQUIRE(reader.ok());
    REQUIRE(target.loadState(reader));
    const std::string json = target.uiStateJson();
    CHECK(json.find("\"pitch\":7") != std::string::npos);
    CHECK(json.find("formant") == std::string::npos);
}

TEST_CASE("pitcho loadState keeps defaults for parameters missing from a chunk", "[pitcho]") {
    PitchoPlugin plugin;
    plugin.paramChanged(PitchoPlugin::kPitch, -5.0f);
    plugin.paramChanged(PitchoPlugin::kFormant, 9.0f);

    // An older chunk that only carries the pitch parameter.
    std::array<std::byte, 8192> bytes{};
    opk::StateWriter writer(bytes);
    writer.writeU32(1);
    writer.writeU64(plugin.params().stableId(PitchoPlugin::kPitch));
    writer.writeF32(plugin.params().normalise(PitchoPlugin::kPitch, 3.0f));
    REQUIRE(writer.finalize());

    opk::StateReader reader(std::span<const std::byte>(bytes.data(), writer.bytesWritten()));
    REQUIRE(reader.ok());
    REQUIRE(plugin.loadState(reader));
    CHECK(std::abs(plugin.paramValue(PitchoPlugin::kPitch) - 3.0f) < 1e-4f);
    CHECK(plugin.paramValue(PitchoPlugin::kFormant) ==
          plugin.params().info(PitchoPlugin::kFormant).defaultValue);
}
