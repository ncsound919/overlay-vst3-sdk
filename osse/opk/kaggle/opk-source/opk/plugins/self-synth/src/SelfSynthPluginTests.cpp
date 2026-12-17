// Host-free tests for the Self-Synth OPK shell.
//
// The vendored core has its own upstream suite (opk_self_synth_tests); these
// cases drive the plugin through opk::Plugin: parameter order, generated
// session startup, note rendering, transport clock and state round-trip.

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "SelfSynthPlugin.h"

namespace {

// Keep the session log out of the real user profile.
[[maybe_unused]] const bool kDataDirSet = [] {
    const auto dir = std::filesystem::temp_directory_path() / "opk-self-synth-tests";
    std::error_code error;
    std::filesystem::create_directories(dir, error);
    _putenv_s("SELF_SYNTH_DATA_DIR", dir.string().c_str());
    return true;
}();

using Plugin = opk::plugins::SelfSynthPlugin;

opk::Event noteOn(int offset, int note, float velocity) {
    opk::Event event;
    event.type = opk::EventType::NoteOn;
    event.sampleOffset = offset;
    event.note = static_cast<std::int16_t>(note);
    event.value = velocity;
    return event;
}

struct StereoRender {
    std::vector<float> l;
    std::vector<float> r;
};

void prepare(Plugin& plugin) {
    plugin.prepare(opk::PrepareContext{48000.0, 512});
}

StereoRender render(Plugin& plugin, int frames, bool playing = false,
                    std::vector<opk::Event> events = {}) {
    StereoRender out;
    out.l.assign(static_cast<std::size_t>(frames), 0.0f);
    out.r.assign(static_cast<std::size_t>(frames), 0.0f);

    constexpr int kBlock = 512;
    int done = 0;
    while (done < frames) {
        const int n = std::min(kBlock, frames - done);
        opk::EventList list;
        for (opk::Event event : events) {
            if (event.sampleOffset >= done && event.sampleOffset < done + n) {
                event.sampleOffset -= done;
                list.add(event);
            }
        }
        list.sortBySampleOffset();

        float* channels[2] = {out.l.data() + done, out.r.data() + done};
        opk::ProcessContext context;
        context.sampleRate = 48000.0;
        context.maxBlockSize = kBlock;
        context.transport.playing = playing;
        context.transport.bpm = 120.0;
        plugin.process(context, opk::AudioBlock{channels, 2, n}, list.view());
        done += n;
    }
    return out;
}

float peakOf(const std::vector<float>& samples) {
    float peak = 0.0f;
    for (float sample : samples) peak = std::max(peak, std::fabs(sample));
    return peak;
}

double rmsOf(const std::vector<float>& samples) {
    double sum = 0.0;
    for (float sample : samples) sum += static_cast<double>(sample) * sample;
    return std::sqrt(sum / static_cast<double>(std::max<std::size_t>(1, samples.size())));
}

bool allFinite(const std::vector<float>& samples) {
    for (float sample : samples) {
        if (!std::isfinite(sample)) return false;
    }
    return true;
}

// Minimal 16-bit PCM mono WAV, matching what the shell's decoder accepts.
std::vector<std::uint8_t> makeWav(const std::vector<float>& samples, int rate) {
    std::vector<std::uint8_t> bytes;
    auto put16 = [&bytes](std::uint16_t value) {
        bytes.push_back(static_cast<std::uint8_t>(value & 0xFF));
        bytes.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFF));
    };
    auto put32 = [&bytes](std::uint32_t value) {
        for (int i = 0; i < 4; ++i) {
            bytes.push_back(static_cast<std::uint8_t>((value >> (8 * i)) & 0xFF));
        }
    };
    const auto dataSize = static_cast<std::uint32_t>(samples.size() * 2);
    bytes.insert(bytes.end(), {'R', 'I', 'F', 'F'});
    put32(36 + dataSize);
    bytes.insert(bytes.end(), {'W', 'A', 'V', 'E', 'f', 'm', 't', ' '});
    put32(16);
    put16(1);
    put16(1);
    put32(static_cast<std::uint32_t>(rate));
    put32(static_cast<std::uint32_t>(rate * 2));
    put16(2);
    put16(16);
    bytes.insert(bytes.end(), {'d', 'a', 't', 'a'});
    put32(dataSize);
    for (const float sample : samples) {
        const auto value = static_cast<std::int16_t>(std::clamp(sample, -1.0f, 1.0f) * 32767.0f);
        put16(static_cast<std::uint16_t>(value));
    }
    return bytes;
}

std::string base64(const std::vector<std::uint8_t>& bytes) {
    static constexpr char kAlphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    std::uint32_t accumulator = 0;
    int bits = 0;
    for (const auto byte : bytes) {
        accumulator = (accumulator << 8) | byte;
        bits += 8;
        while (bits >= 6) {
            bits -= 6;
            out += kAlphabet[(accumulator >> bits) & 0x3F];
        }
    }
    if (bits > 0) out += kAlphabet[(accumulator << (6 - bits)) & 0x3F];
    while (out.size() % 4 != 0) out += '=';
    return out;
}

std::vector<float> tone(double seconds, double frequency, int rate) {
    std::vector<float> samples(static_cast<std::size_t>(seconds * rate));
    for (std::size_t i = 0; i < samples.size(); ++i) {
        samples[i] = 0.5f * std::sin(2.0f * 3.14159265f * static_cast<float>(frequency) *
                                    static_cast<float>(i) / static_cast<float>(rate));
    }
    return samples;
}

} // namespace

TEST_CASE("self-synth registers seed and the eight macros in order",
          "[selfsynth][params]") {
    Plugin plugin;
    REQUIRE(Plugin::kNumParams == 9);
    CHECK(plugin.params().size() == 9);
    CHECK(plugin.params().info(Plugin::kSeed).id == "seed");
    CHECK(plugin.params().info(Plugin::kMacroBrightness).id == "macro_brightness");
    CHECK(plugin.params().info(Plugin::kMacroTone).id == "macro_tone");
    CHECK(plugin.params().info(Plugin::kNumParams - 1).id == "macro_tone");
    CHECK(plugin.info().isInstrument);
}

TEST_CASE("self-synth starts a generated session and publishes a snapshot",
          "[selfsynth][session]") {
    Plugin plugin;
    prepare(plugin);

    std::string snapshot;
    for (int attempt = 0; attempt < 400; ++attempt) {
        snapshot = plugin.uiStateJson();
        if (snapshot.find("\"progression\"") != std::string::npos) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    INFO(snapshot);
    CHECK(snapshot.find("\"type\":\"snapshot\"") != std::string::npos);
    CHECK(snapshot.find("\"progression\"") != std::string::npos);
    CHECK(snapshot.find("\"chords\"") != std::string::npos);
}

TEST_CASE("self-synth renders finite, audible notes", "[selfsynth][render]") {
    Plugin plugin;
    prepare(plugin);
    const auto out = render(plugin, 16384, false, {noteOn(0, 60, 0.9f)});
    INFO("peak " << peakOf(out.l) << " rms " << rmsOf(out.l));
    CHECK(allFinite(out.l));
    CHECK(allFinite(out.r));
    CHECK(peakOf(out.l) <= 1.5f);
    CHECK(rmsOf(out.l) > 0.001);
}

TEST_CASE("self-synth transport drives the arrangement clock", "[selfsynth][render]") {
    Plugin plugin;
    prepare(plugin);

    // Let the session generate its opening progression first.
    for (int attempt = 0; attempt < 400; ++attempt) {
        if (plugin.uiStateJson().find("\"progression\"") != std::string::npos) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    // Four seconds at 120 BPM with the transport running: the arrangement
    // should trigger notes on its own.
    const auto out = render(plugin, 48000 * 4, true);
    INFO("peak " << peakOf(out.l) << " rms " << rmsOf(out.l));
    CHECK(allFinite(out.l));
    CHECK(rmsOf(out.l) > 0.0005);
}

TEST_CASE("self-synth bridge commands reach the engine", "[selfsynth][bridge]") {
    Plugin plugin;
    prepare(plugin);

    plugin.uiAction("bridge",
                    R"({"type":"setPartGain","part":"pad","value":0.25})");
    const auto mixer = plugin.uiAction("bridge", R"({"type":"requestMixer"})");
    INFO(mixer);
    CHECK(mixer.find("\"type\":\"mixer\"") != std::string::npos);
    CHECK(mixer.find("\"tracks\"") != std::string::npos);
    CHECK(mixer.find("\"pad\"") != std::string::npos);

    plugin.uiAction("bridge", R"({"type":"setMacro","name":"brightness","value":0.9})");
    CHECK(plugin.paramValue(Plugin::kMacroBrightness) == Catch::Approx(0.9f));

    plugin.uiAction("bridge", R"({"type":"setParam","name":"seed","value":4242})");
    CHECK(plugin.paramValue(Plugin::kSeed) == Catch::Approx(4242.0f));
}

TEST_CASE("self-synth state round-trips parameters and the session",
          "[selfsynth][state]") {
    Plugin source;
    prepare(source);

    source.paramChanged(Plugin::kSeed, 424242.0f);
    source.paramChanged(Plugin::kMacroWidth, 0.75f);

    // The seed reaches the session through the worker command ring.
    for (int attempt = 0; attempt < 400; ++attempt) {
        if (source.uiStateJson().find("\"seed\":424242") != std::string::npos) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    REQUIRE(source.uiStateJson().find("\"seed\":424242") != std::string::npos);

    std::array<std::byte, 65536> buffer{};
    opk::StateWriter writer(buffer);
    source.saveState(writer);
    REQUIRE(writer.finalize());

    opk::StateReader reader(std::span<const std::byte>(buffer.data(), writer.bytesWritten()));
    REQUIRE(reader.ok());

    Plugin destination;
    REQUIRE(destination.loadState(reader));
    CHECK(destination.paramValue(Plugin::kSeed) == Catch::Approx(424242.0f));
    CHECK(destination.paramValue(Plugin::kMacroWidth) == Catch::Approx(0.75f));
}

TEST_CASE("self-synth visual and pack frames answer the bridge", "[selfsynth][frames]") {
    Plugin plugin;
    prepare(plugin);

    const auto visual = plugin.uiAction("bridge", R"({"type":"requestVisual"})");
    INFO(visual);
    CHECK(visual.find("\"type\":\"visual\"") != std::string::npos);
    CHECK(visual.find("\"bands\"") != std::string::npos);
    CHECK(visual.find("\"wave\"") != std::string::npos);
    CHECK(visual.find("\"partPeaks\"") != std::string::npos);

    const auto pack = plugin.uiAction("bridge", R"({"type":"requestPack"})");
    INFO(pack);
    CHECK(pack.find("\"type\":\"pack\"") != std::string::npos);
    CHECK(pack.find("\"patches\"") != std::string::npos);
    CHECK(pack.find("\"libraries\"") != std::string::npos);
    CHECK(pack.find("\"activePatchId\"") != std::string::npos);
}

TEST_CASE("self-synth loads a drum one-shot over the bridge", "[selfsynth][oneshot]") {
    Plugin plugin;
    prepare(plugin);

    const auto wav = makeWav(tone(0.25, 220.0, 48000), 48000);
    const std::string payload =
        std::string{R"({"type":"uploadOneShot","drum":"kick","name":"test-kick","data":")"} +
        base64(wav) + "\"}";
    const auto frame = plugin.uiAction("bridge", payload);
    INFO(frame);
    CHECK(frame.find("\"type\":\"notice\"") != std::string::npos);
    CHECK(frame.find("Loaded test-kick into kick") != std::string::npos);
}

TEST_CASE("self-synth analyses a reference ingest", "[selfsynth][ingest]") {
    Plugin plugin;
    prepare(plugin);

    const auto wav = makeWav(tone(0.2, 440.0, 48000), 48000);
    const std::string payload =
        std::string{R"({"type":"ingestSource","id":"ref-1","name":"short.wav","data":")"} +
        base64(wav) + "\"}";

    auto frame = plugin.uiAction("bridge", payload);
    INFO(frame);
    CHECK(frame.find("\"type\":\"ingest\"") != std::string::npos);
    CHECK(frame.find("\"status\":\"analysing\"") != std::string::npos);

    // The worker posts its verdict as the next queued frame.
    for (int attempt = 0; attempt < 600; ++attempt) {
        frame = plugin.uiStateJson();
        if (frame.find("\"type\":\"ingest\"") != std::string::npos &&
            frame.find("analysing") == std::string::npos) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    INFO(frame);
    CHECK(frame.find("\"id\":\"ref-1\"") != std::string::npos);
    CHECK(frame.find("\"status\":\"analysed\"") != std::string::npos);
    CHECK(frame.find("1 reference in the profile") != std::string::npos);
}

TEST_CASE("self-synth state restore converges after one load", "[selfsynth][state]") {
    // Heap-allocated: three plugin instances at once do not fit on the test
    // thread's stack.
    auto source = std::make_unique<Plugin>();
    prepare(*source);
    for (int attempt = 0; attempt < 400; ++attempt) {
        if (source->uiStateJson().find("\"progression\"") != std::string::npos) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    // One block: macros re-derive the engine rack exactly as in a host.
    render(*source, 512);

    auto save = [](Plugin& plugin) {
        std::vector<std::byte> buffer(262144);
        opk::StateWriter writer(buffer);
        plugin.saveState(writer);
        REQUIRE(writer.finalize());
        opk::StateReader reader(std::span<const std::byte>(buffer.data(), writer.bytesWritten()));
        REQUIRE(reader.ok());
        std::string_view text;
        REQUIRE(reader.readString(text));
        return std::string(text);
    };

    const std::string first = save(*source);

    auto destination = std::make_unique<Plugin>();
    prepare(*destination);
    std::vector<std::byte> buffer(262144);
    {
        opk::StateWriter writer(buffer);
        writer.writeString(first);
        REQUIRE(writer.finalize());
    }
    opk::StateReader reader(std::span<const std::byte>(buffer.data(), buffer.size()));
    REQUIRE(reader.ok());
    REQUIRE(destination->loadState(reader));

    // The first restore may extend the lookahead pool; from then on the state
    // is a fixed point, which is what a host save/restore cycle relies on.
    const std::string second = save(*destination);

    auto settled = std::make_unique<Plugin>();
    prepare(*settled);
    {
        opk::StateWriter writer(buffer);
        writer.writeString(second);
        REQUIRE(writer.finalize());
    }
    opk::StateReader settleReader(std::span<const std::byte>(buffer.data(), buffer.size()));
    REQUIRE(settleReader.ok());
    REQUIRE(settled->loadState(settleReader));

    const std::string third = save(*settled);
    CHECK(second == third);
}
