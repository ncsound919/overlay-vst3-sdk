// Host-free tests for DrumO: sample bank, voices, choke, sequencer, state, UI.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <new>
#include <span>
#include <string>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "DrumoPlugin.h"
#include "drumo/DrumEngine.h"
#include "drumo/preamp/Preamp.h"

namespace {

constexpr double kSampleRate = 48000.0;

float peakOf(const std::vector<float>& buffer) {
    float peak = 0.0f;
    for (const float value : buffer) peak = std::max(peak, std::fabs(value));
    return peak;
}

// Minimal RIFF/WAVE writer: format 1 = 16-bit PCM, 3 = 32-bit float.
void writeWavFile(const std::filesystem::path& path, int frames, int sampleRate, int channels,
                  int format, float hz, float amplitude) {
    const int bytesPerSample = format == 3 ? 4 : 2;
    const int blockAlign = bytesPerSample * channels;
    std::vector<unsigned char> data;
    data.reserve(static_cast<std::size_t>(frames * blockAlign));
    for (int i = 0; i < frames; ++i) {
        const float value =
            amplitude * std::sin(6.283185307179586f * hz * static_cast<float>(i) /
                                 static_cast<float>(sampleRate));
        for (int c = 0; c < channels; ++c) {
            if (format == 3) {
                std::uint32_t raw = 0;
                std::memcpy(&raw, &value, sizeof(raw));
                for (int b = 0; b < 4; ++b) data.push_back((raw >> (8 * b)) & 0xffu);
            } else {
                const auto pcm = static_cast<std::int16_t>(
                    std::lround(std::clamp(value, -1.0f, 1.0f) * 32767.0f));
                data.push_back(static_cast<unsigned char>(pcm & 0xff));
                data.push_back(static_cast<unsigned char>((pcm >> 8) & 0xff));
            }
        }
    }

    std::vector<unsigned char> bytes;
    const auto push = [&bytes](const char* text, std::size_t n) {
        bytes.insert(bytes.end(), text, text + n);
    };
    const auto u32 = [&bytes](std::uint32_t v) {
        for (int b = 0; b < 4; ++b) bytes.push_back((v >> (8 * b)) & 0xffu);
    };
    const auto u16 = [&bytes](std::uint16_t v) {
        bytes.push_back(v & 0xffu);
        bytes.push_back((v >> 8) & 0xffu);
    };
    push("RIFF", 4);
    u32(36u + static_cast<std::uint32_t>(data.size()));
    push("WAVE", 4);
    push("fmt ", 4);
    u32(16);
    u16(static_cast<std::uint16_t>(format));
    u16(static_cast<std::uint16_t>(channels));
    u32(static_cast<std::uint32_t>(sampleRate));
    u32(static_cast<std::uint32_t>(sampleRate * blockAlign));
    u16(static_cast<std::uint16_t>(blockAlign));
    u16(static_cast<std::uint16_t>(bytesPerSample * 8));
    push("data", 4);
    u32(static_cast<std::uint32_t>(data.size()));
    bytes.insert(bytes.end(), data.begin(), data.end());

    std::ofstream file(path, std::ios::binary);
    file.write(reinterpret_cast<const char*>(bytes.data()),
               static_cast<std::streamsize>(bytes.size()));
}

// Writes one mono 16-bit WAV and loads it into an FX slot of the plugin.
void loadFxSample(opk::plugins::DrumoPlugin& plugin, int slot, const std::string& name,
                  int frames = 2048, float hz = 180.0f) {
    const std::filesystem::path dir =
        std::filesystem::temp_directory_path() / "drumo-fx-test";
    std::filesystem::create_directories(dir);
    const std::filesystem::path file = dir / (name + ".wav");
    writeWavFile(file, frames, 48000, 1, 1, hz, 0.8f);
    plugin.uiAction("fx.pick." + std::to_string(slot), drumo::pathToUtf8(file));
}

struct Harness {
    opk::plugins::DrumoPlugin plugin;
    std::vector<float> left;
    std::vector<float> right;
    int capacity;

    explicit Harness(int frames = 4096) : left(frames, 0.0f), right(frames, 0.0f), capacity(frames) {
        plugin.prepare(opk::PrepareContext{kSampleRate, frames});
    }

    void setParam(const char* id, float value) {
        const opk::ParamIndex index = plugin.params().find(id);
        REQUIRE(index != opk::kInvalidParam);
        plugin.paramChanged(index, value);
    }

    float process(int frames,
                  const opk::Transport& transport = {},
                  std::span<const opk::Event> events = {}) {
        REQUIRE(frames <= capacity);
        std::fill(left.begin(), left.begin() + frames, 0.0f);
        std::fill(right.begin(), right.begin() + frames, 0.0f);
        float* channels[2] = {left.data(), right.data()};
        opk::ProcessContext context;
        context.sampleRate = kSampleRate;
        context.maxBlockSize = capacity;
        context.transport = transport;
        plugin.process(context, opk::AudioBlock{channels, 2, frames}, events);
        return peakOf(left);
    }

    opk::Event note(int note, float velocity = 1.0f) const {
        opk::Event event;
        event.type = opk::EventType::NoteOn;
        event.note = static_cast<std::int16_t>(note);
        event.value = velocity;
        return event;
    }
};

opk::Transport playing(double bpm = 120.0, double ppq = 0.0) {
    opk::Transport transport;
    transport.playing = true;
    transport.bpm = bpm;
    transport.ppqPosition = ppq;
    return transport;
}

} // namespace

// ------------------------------------------------------------ allocation probe
// Counts heap allocations so the realtime process path can be proven
// allocation-free (same probe other OPK plugin suites use).
std::atomic<bool> gCountAllocs{false};
std::atomic<long long> gAllocCount{0};

void* operator new(std::size_t n) {
    if (gCountAllocs.load(std::memory_order_relaxed)) gAllocCount.fetch_add(1);
    void* p = std::malloc(n ? n : 1);
    if (!p) throw std::bad_alloc();
    return p;
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void* operator new[](std::size_t n) { return operator new(n); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

TEST_CASE("DrumO sample bank embeds 24 kits with 16 playable pads", "[drumo][bank]") {
    drumo::SampleBank bank;
    REQUIRE(bank.numKits() == drumo::bank::kNumKits);
    REQUIRE(drumo::bank::kNumSamples > 0);
    REQUIRE(drumo::bank::sampleData().size() * sizeof(std::int16_t) == drumo::bank::kBlobBytes);

    for (int kit = 0; kit < bank.numKits(); ++kit) {
        const auto& info = bank.kit(kit);
        CHECK(info.label != nullptr);
        for (int pad = 0; pad < drumo::kNumPads; ++pad) {
            CHECK(info.pads[pad].label != nullptr);
            CHECK(info.pads[pad].role != nullptr);
            if (info.pads[pad].sample < 0) {
                // Machines with fewer than 16 sounds keep silent pads.
                CHECK(std::string_view(info.pads[pad].role) == "empty");
                continue;
            }
            const auto sample = bank.sample(info.pads[pad].sample);
            CHECK(sample.valid());
            CHECK(sample.sampleRate > 0.0f);
        }
    }

    REQUIRE(drumo::bank::kNumFxPads == drumo::kNumFxPads);
    for (int pad = 0; pad < drumo::kNumFxPads; ++pad) {
        CHECK(drumo::bank::kFxPads[pad].label != nullptr);
        // The shipped build keeps the FX bank empty (users load their own).
        if (drumo::bank::kFxPads[pad].sample < 0) continue;
        CHECK(bank.sample(drumo::bank::kFxPads[pad].sample).valid());
    }
}

TEST_CASE("DrumO registers 272 parameters and 6 meters", "[drumo][params]") {
    opk::plugins::DrumoPlugin plugin;
    CHECK(plugin.params().size() == 272);
    CHECK(plugin.meters().size() == 6);
    CHECK(plugin.info().isInstrument);
    CHECK(plugin.params().find("pad.16.mute") != opk::kInvalidParam);
    CHECK(plugin.params().find("fxpad.08.mute") != opk::kInvalidParam);
    CHECK(plugin.params().find("fx.drive") != opk::kInvalidParam);
    CHECK(plugin.params().find("fx.drive.mode") != opk::kInvalidParam);
    CHECK(plugin.params().find("fx.wobble") != opk::kInvalidParam);
    CHECK(plugin.params().find("fx.noise") != opk::kInvalidParam);
    CHECK(plugin.params().find("fx.lowcut") != opk::kInvalidParam);
    CHECK(plugin.params().find("fx.bypass") != opk::kInvalidParam);
    CHECK(plugin.params().find("pre.on") != opk::kInvalidParam);
    CHECK(plugin.params().find("pre.model") != opk::kInvalidParam);
    CHECK(plugin.params().find("sum.on") != opk::kInvalidParam);
}

TEST_CASE("DrumO pad hit renders audio", "[drumo][voice]") {
    Harness harness;
    const auto event = harness.note(36);
    const float peak = harness.process(2048, {}, std::span<const opk::Event>(&event, 1));
    CHECK(peak > 0.001f);
    for (const float value : harness.left) CHECK(std::isfinite(value));
    for (const float value : harness.right) CHECK(std::isfinite(value));
}

TEST_CASE("DrumO muted pad and minimum level go quiet", "[drumo][voice]") {
    Harness harness;
    const auto event = harness.note(36);

    harness.setParam("pad.01.mute", 1.0f);
    CHECK(harness.process(2048, {}, std::span<const opk::Event>(&event, 1)) < 1.0e-4f);

    harness.setParam("pad.01.mute", 0.0f);
    harness.setParam("pad.01.level", -60.0f);
    CHECK(harness.process(2048, {}, std::span<const opk::Event>(&event, 1)) < 2.0e-3f);
}

TEST_CASE("DrumO voice pool stays bounded", "[drumo][voice]") {
    Harness harness;
    std::vector<opk::Event> events;
    for (int i = 0; i < 100; ++i) events.push_back(harness.note(36 + (i % 16)));
    harness.process(512, {}, events);
    CHECK(harness.plugin.meters().value(harness.plugin.meters().find("voices")) <= 32.0f);
}

TEST_CASE("DrumO closed hat chokes the open hat", "[drumo][voice][choke]") {
    // TR-808 kit: pad 5 = closed hat (note 42), pad 6 = open hat (note 46).
    Harness alone(16384);
    const auto openHat = alone.note(46);
    alone.process(16384, {}, std::span<const opk::Event>(&openHat, 1));

    Harness choked(16384);
    const auto openEvent = choked.note(46);
    const auto closedEvent = choked.note(42);
    std::vector<opk::Event> both = {openEvent, closedEvent};
    both[1].sampleOffset = 2000;
    choked.process(16384, {}, both);

    // The open hat alone still rings loudly at 0.2 s; after a closed hat it is
    // faded out by the 4 ms choke.
    float aloneLate = 0.0f;
    float chokedLate = 0.0f;
    for (int i = 9600; i < 14400; ++i) {
        aloneLate = std::max(aloneLate, std::fabs(alone.left[static_cast<std::size_t>(i)]));
        chokedLate = std::max(chokedLate, std::fabs(choked.left[static_cast<std::size_t>(i)]));
    }
    CHECK(aloneLate > 0.001f);
    CHECK(chokedLate < aloneLate * 0.5f);
}

TEST_CASE("DrumO sequencer follows the host transport", "[drumo][sequencer]") {
    Harness harness(6000);
    harness.plugin.pattern().setStep(0, 1u);
    harness.plugin.pattern().setStep(1, 1u);

    CHECK(harness.process(6000, playing(120.0, 0.0)) > 0.0f);
    CHECK(harness.plugin.meters().value(harness.plugin.meters().find("seq.step")) == 1.0f);
    CHECK(harness.plugin.meters().value(harness.plugin.meters().find("seq.clock")) == 1.0f);
}

TEST_CASE("DrumO sequencer is silent when stopped", "[drumo][sequencer]") {
    Harness harness;
    harness.plugin.pattern().setStep(0, 0xFFFFu);
    CHECK(harness.process(2048) < 1.0e-4f); // the analog stage keeps a tiny noise floor
    CHECK(harness.plugin.meters().value(harness.plugin.meters().find("seq.step")) == -1.0f);
}

TEST_CASE("DrumO internal transport runs and swing delays the off-beat", "[drumo][sequencer]") {
    Harness straight(6000);
    straight.plugin.setTransport(true);
    straight.process(6000);
    CHECK(straight.plugin.meters().value(straight.plugin.meters().find("seq.step")) == 1.0f);

    Harness swung(6000);
    swung.setParam("swing", 1.0f);
    swung.plugin.setTransport(true);
    swung.process(6000);
    CHECK(swung.plugin.meters().value(swung.plugin.meters().find("seq.step")) == 0.0f);
}

TEST_CASE("DrumO kit switch changes the sound", "[drumo][kit]") {
    Harness first;
    const auto event = first.note(36);
    first.process(2048, {}, std::span<const opk::Event>(&event, 1));
    const auto firstBuffer = first.left;

    Harness second;
    second.setParam("kit", 12.0f);
    second.process(2048, {}, std::span<const opk::Event>(&event, 1));
    CHECK(firstBuffer != second.left);
}

TEST_CASE("DrumO UI actions edit the pattern", "[drumo][ui]") {
    opk::plugins::DrumoPlugin plugin;

    const std::string initial = plugin.uiStateJson();
    CHECK(initial.find("\"pads\":[") != std::string::npos);
    CHECK(initial.find("\"pattern\":[") != std::string::npos);

    const std::string toggled = plugin.uiAction("pattern.toggle", "0,0");
    CHECK(toggled.find("\"pattern\":[[12,") != std::string::npos);
    CHECK(plugin.pattern().padOn(0, 0));

    const std::string toggledOff = plugin.uiAction("pattern.toggle", "0,0");
    CHECK(toggledOff.find("\"pattern\":[[0,") != std::string::npos);

    plugin.uiAction("pattern.toggle", "3,7");
    CHECK(plugin.pattern().padOn(3, 7));
    plugin.uiAction("pattern.clear", "");
    CHECK(!plugin.pattern().any());

    const std::string transport = plugin.uiAction("transport.toggle", "");
    CHECK(transport.find("\"playing\":true") != std::string::npos);
    CHECK(plugin.uiAction("transport.toggle", "").find("\"playing\":false") != std::string::npos);
}

TEST_CASE("DrumO state round-trips parameters and pattern", "[drumo][state]") {
    Harness original;
    original.setParam("kit", 3.0f);
    original.setParam("pad.04.tune", -5.0f);
    original.setParam("pad.04.mute", 1.0f);
    original.plugin.pattern().setStep(2, 0x00F0u);
    original.plugin.setTransport(true);

    std::vector<std::byte> buffer(64 * 1024);
    opk::StateWriter writer(buffer);
    original.plugin.saveState(writer);
    REQUIRE(writer.finalize());

    opk::StateReader reader(buffer);
    REQUIRE(reader.ok());
    Harness restored;
    REQUIRE(restored.plugin.loadState(reader));

    CHECK(restored.plugin.paramValue(restored.plugin.params().find("kit")) == 3.0f);
    CHECK(restored.plugin.paramValue(restored.plugin.params().find("pad.04.tune")) == -5.0f);
    CHECK(restored.plugin.pattern().stepMask(2) == 0x00F0u);
    CHECK(restored.plugin.transport());

    std::vector<std::byte> bad = buffer;
    bad[0] = std::byte{0};
    opk::StateReader badReader(bad);
    CHECK(!badReader.ok());
}

TEST_CASE("DrumO drum FX colours the bus and reports gain reduction", "[drumo][fx]") {
    Harness clean;
    clean.setParam("fx.bypass", 1.0f);
    const auto cleanEvent = clean.note(36);
    clean.process(4096, {}, std::span<const opk::Event>(&cleanEvent, 1));

    Harness driven;
    driven.setParam("fx.drive", 1.0f);
    driven.setParam("fx.crush", 0.6f);
    driven.setParam("fx.downsample", 0.4f);
    driven.setParam("fx.tone", 0.3f);
    const auto drivenEvent = driven.note(36);
    driven.process(4096, {}, std::span<const opk::Event>(&drivenEvent, 1));
    CHECK(clean.left != driven.left);

    Harness bypassed;
    bypassed.setParam("fx.drive", 1.0f);
    bypassed.setParam("fx.crush", 0.6f);
    bypassed.setParam("fx.downsample", 0.4f);
    bypassed.setParam("fx.tone", 0.3f);
    bypassed.setParam("fx.bypass", 1.0f);
    const auto bypassEvent = bypassed.note(36);
    bypassed.process(4096, {}, std::span<const opk::Event>(&bypassEvent, 1));
    CHECK(bypassed.left == clean.left);

    Harness compressed;
    compressed.setParam("pad.01.level", 12.0f);
    compressed.setParam("master", 12.0f);
    compressed.setParam("fx.comp", 1.0f);
    const auto loudEvent = compressed.note(36);
    compressed.process(4096, {}, std::span<const opk::Event>(&loudEvent, 1));
    CHECK(compressed.plugin.meters().value(compressed.plugin.meters().find("fx.gr")) > 0.0f);
}

TEST_CASE("DrumO Lo-Fi modules: vinyl, wobble, drive models, low cut", "[drumo][fx][lofi]") {
    // Vinyl noise is audible with no pad hit at all.
    Harness vinyl;
    vinyl.setParam("fx.noise", 1.0f);
    CHECK(vinyl.process(4096) > 0.0f);

    // The noise generator is deterministic across instances.
    Harness vinylAgain;
    vinylAgain.setParam("fx.noise", 1.0f);
    vinylAgain.process(4096);
    CHECK(vinyl.left == vinylAgain.left);

    // Wobble re-times the hit through its modulated delay.
    Harness dry;
    const auto dryEvent = dry.note(36);
    dry.process(4096, {}, std::span<const opk::Event>(&dryEvent, 1));
    Harness wobbled;
    wobbled.setParam("fx.wobble", 1.0f);
    wobbled.setParam("fx.wobble.rate", 4.0f);
    const auto wobbleEvent = wobbled.note(36);
    wobbled.process(4096, {}, std::span<const opk::Event>(&wobbleEvent, 1));
    CHECK(dry.left != wobbled.left);

    // Each drive model has its own transfer curve.
    Harness tape;
    tape.setParam("fx.drive", 1.0f);
    const auto tapeEvent = tape.note(36);
    tape.process(4096, {}, std::span<const opk::Event>(&tapeEvent, 1));
    Harness fuzz;
    fuzz.setParam("fx.drive", 1.0f);
    fuzz.setParam("fx.drive.mode", 4.0f);
    const auto fuzzEvent = fuzz.note(36);
    fuzz.process(4096, {}, std::span<const opk::Event>(&fuzzEvent, 1));
    CHECK(tape.left != fuzz.left);

    // Low cut removes the kick's body but stays finite.
    Harness cut;
    cut.setParam("fx.lowcut", 400.0f);
    const auto cutEvent = cut.note(36);
    cut.process(4096, {}, std::span<const opk::Event>(&cutEvent, 1));
    const auto rms = [](const std::vector<float>& buffer) {
        double sum = 0.0;
        for (const float value : buffer) sum += static_cast<double>(value) * value;
        return std::sqrt(sum / static_cast<double>(std::max<std::size_t>(1, buffer.size())));
    };
    CHECK(rms(cut.left) < rms(dry.left));
    for (const float value : cut.left) CHECK(std::isfinite(value));
}

TEST_CASE("DrumO step accents play louder and round-trip", "[drumo][accent]") {
    Harness plain;
    plain.setParam("master", -6.0f);
    plain.plugin.pattern().setStep(0, 1u);
    plain.process(2048, playing(120.0, 0.0));

    Harness accent;
    accent.setParam("master", -6.0f);
    accent.plugin.pattern().setStep(0, 1u);
    accent.plugin.pattern().toggleAccent(0);
    accent.process(2048, playing(120.0, 0.0));

    CHECK(peakOf(accent.left) > peakOf(plain.left));

    const std::string state = accent.plugin.uiAction("pattern.accent", "0");
    CHECK(accent.plugin.pattern().accent(0) == false);
    CHECK(state.find("\"accents\":0") != std::string::npos);

    accent.plugin.uiAction("pattern.accent", "0");
    CHECK(accent.plugin.pattern().accent(0));

    std::vector<std::byte> buffer(64 * 1024);
    opk::StateWriter writer(buffer);
    accent.plugin.saveState(writer);
    REQUIRE(writer.finalize());
    opk::StateReader reader(buffer);
    REQUIRE(reader.ok());
    Harness restored;
    REQUIRE(restored.plugin.loadState(reader));
    CHECK(restored.plugin.pattern().accents() == accent.plugin.pattern().accents());
}

TEST_CASE("DrumO empty kit pads stay silent", "[drumo][bank][voice]") {
    // Doepfer MS-404 is a 6-sound machine: pad 7 has no sample.
    Harness harness;
    harness.setParam("kit", 22.0f);
    const auto emptyPad = harness.note(drumo::kPadNotes[6]);
    CHECK(harness.process(2048, {}, std::span<const opk::Event>(&emptyPad, 1)) < 1.0e-4f);

    const auto realPad = harness.note(drumo::kPadNotes[0]);
    CHECK(harness.process(2048, {}, std::span<const opk::Event>(&realPad, 1)) > 0.0f);
}

TEST_CASE("DrumO FX bank pads play and mute", "[drumo][fxbank]") {
    Harness harness;
    loadFxSample(harness.plugin, 0, "riser"); // the shipped FX bank is empty
    const auto riser = harness.note(71); // FX pad 1
    CHECK(harness.process(4096, {}, std::span<const opk::Event>(&riser, 1)) > 0.001f);

    harness.plugin.reset(); // long sample: drop its tail before the mute check
    harness.setParam("fxpad.01.mute", 1.0f);
    CHECK(harness.process(4096, {}, std::span<const opk::Event>(&riser, 1)) < 1.0e-4f);
    harness.setParam("fxpad.01.mute", 0.0f);

    // The FX bank is independent of the drum kit: switching kits keeps it playing.
    harness.setParam("kit", 12.0f);
    CHECK(harness.process(4096, {}, std::span<const opk::Event>(&riser, 1)) > 0.001f);
}

TEST_CASE("DrumO analog preamp and summing stage", "[drumo][analog]") {
    Harness harness;
    CHECK(harness.plugin.latencySamples() > 0); // preamp oversampler, constant PDC

    Harness dry;
    const auto dryEvent = dry.note(36);
    dry.process(4096, {}, std::span<const opk::Event>(&dryEvent, 1));

    // The mic preamp colours the bus when enabled.
    Harness pre;
    pre.setParam("pre.on", 1.0f);
    pre.setParam("pre.model", 3.0f);
    pre.setParam("pre.drive", 0.9f);
    const auto preEvent = pre.note(36);
    pre.process(4096, {}, std::span<const opk::Event>(&preEvent, 1));
    CHECK(pre.left != dry.left);
    for (const float value : pre.left) CHECK(std::isfinite(value));

    // The analog summing transformer changes the voice sum.
    Harness noSum;
    noSum.setParam("sum.on", 0.0f);
    const auto noSumEvent = noSum.note(36);
    noSum.process(4096, {}, std::span<const opk::Event>(&noSumEvent, 1));
    Harness sum;
    sum.setParam("sum.drive", 1.0f);
    const auto sumEvent = sum.note(36);
    sum.process(4096, {}, std::span<const opk::Event>(&sumEvent, 1));
    CHECK(sum.left != noSum.left);
}

TEST_CASE("DrumO is deterministic and survives extremes", "[drumo][robustness]") {
    const auto run = [](Harness& harness) {
        std::vector<opk::Event> events;
        for (int i = 0; i < 8; ++i) events.push_back(harness.note(36 + i * 3));
        harness.process(4096, {}, events);
        return harness.left;
    };

    Harness a;
    Harness b;
    CHECK(run(a) == run(b));

    Harness extreme;
    for (const auto& info : opk::generated::kDrumoParams) {
        extreme.setParam(std::string(info.id).c_str(), info.max);
    }
    const auto loud = extreme.process(4096, playing(240.0), std::span<const opk::Event>());
    CHECK(std::isfinite(loud));
    CHECK(loud <= 1.0f);

    Harness quiet;
    for (const auto& info : opk::generated::kDrumoParams) {
        quiet.setParam(std::string(info.id).c_str(), info.min);
    }
    const auto silent = quiet.process(4096, playing(40.0), std::span<const opk::Event>());
    CHECK(std::isfinite(silent));
}

TEST_CASE("DrumO handles mono, sample rates and oversized blocks", "[drumo][robustness]") {
    for (const double rate : {44100.0, 48000.0, 96000.0}) {
        opk::plugins::DrumoPlugin plugin;
        plugin.prepare(opk::PrepareContext{rate, 8192});
        opk::Event event;
        event.type = opk::EventType::NoteOn;
        event.note = 38;
        event.value = 0.8f;
        std::vector<float> mono(8192, 0.0f);
        float* channels[1] = {mono.data()};
        opk::ProcessContext context;
        context.sampleRate = rate;
        context.maxBlockSize = 8192;
        plugin.process(context, opk::AudioBlock{channels, 1, 8192}, std::span<const opk::Event>(&event, 1));
        CHECK(peakOf(mono) > 0.0f);
        for (const float value : mono) CHECK(std::isfinite(value));
    }
}

TEST_CASE("DrumO parameter surface is complete and clamped", "[drumo][params]") {
    opk::plugins::DrumoPlugin plugin;
    REQUIRE(plugin.params().size() == static_cast<int>(opk::generated::kDrumoParams.size()));
    for (const auto& info : opk::generated::kDrumoParams) {
        const opk::ParamIndex index = plugin.params().find(info.id);
        REQUIRE(index != opk::kInvalidParam);
        CHECK(plugin.paramValue(index) == info.defaultValue);
        plugin.paramChanged(index, info.max);
        CHECK(plugin.paramValue(index) == info.max);
        plugin.paramChanged(index, info.min);
        CHECK(plugin.paramValue(index) == info.min);
        plugin.paramChanged(index, info.defaultValue);
    }
}

TEST_CASE("DrumO processes every block size", "[drumo][robustness]") {
    for (const int frames : {1, 16, 64, 512, 4096, 8192}) {
        Harness harness(8192);
        const auto event = harness.note(36);
        CHECK(harness.process(frames, {}, std::span<const opk::Event>(&event, 1)) >= 0.0f);
        for (int i = 0; i < frames; ++i) {
            CHECK(std::isfinite(harness.left[static_cast<std::size_t>(i)]));
            CHECK(std::isfinite(harness.right[static_cast<std::size_t>(i)]));
        }
    }
}

TEST_CASE("DrumO pad pan and decay shape a voice", "[drumo][voice]") {
    const auto rms = [](const std::vector<float>& buffer, int from, int to) {
        double sum = 0.0;
        for (int i = from; i < to; ++i) sum += static_cast<double>(buffer[static_cast<std::size_t>(i)]) *
                                             buffer[static_cast<std::size_t>(i)];
        return std::sqrt(sum / static_cast<double>(std::max(1, to - from)));
    };

    Harness left;
    left.setParam("pad.01.pan", -1.0f);
    const auto leftEvent = left.note(36);
    left.process(4096, {}, std::span<const opk::Event>(&leftEvent, 1));
    CHECK(rms(left.left, 0, 4096) > rms(left.right, 0, 4096) * 2.0);

    Harness right;
    right.setParam("pad.01.pan", 1.0f);
    const auto rightEvent = right.note(36);
    right.process(4096, {}, std::span<const opk::Event>(&rightEvent, 1));
    CHECK(rms(right.right, 0, 4096) > rms(right.left, 0, 4096) * 2.0);

    // A short decay silences the open hat's tail.
    Harness full;
    const auto fullEvent = full.note(46);
    full.process(4096, {}, std::span<const opk::Event>(&fullEvent, 1));
    Harness shortDecay;
    shortDecay.setParam("pad.06.decay", 0.05f);
    const auto shortEvent = shortDecay.note(46);
    shortDecay.process(4096, {}, std::span<const opk::Event>(&shortEvent, 1));
    CHECK(rms(shortDecay.left, 2048, 4096) < rms(full.left, 2048, 4096) * 0.5);
}

TEST_CASE("DrumO FX pads self-choke but not each other", "[drumo][fxbank]") {
    Harness repeated;
    loadFxSample(repeated.plugin, 0, "choke");
    std::vector<opk::Event> samePad;
    for (int i = 0; i < 8; ++i) samePad.push_back(repeated.note(71));
    repeated.process(4096, {}, samePad);
    CHECK(repeated.plugin.meters().value(repeated.plugin.meters().find("voices")) <= 2.0f);

    Harness mixed;
    for (int i = 0; i < 4; ++i) {
        loadFxSample(mixed.plugin, i, "pad" + std::to_string(i));
        mixed.process(64); // let the audio thread install the pending bank
    }
    std::vector<opk::Event> differentPads;
    for (int i = 0; i < 4; ++i) differentPads.push_back(mixed.note(71 + i));
    mixed.process(1024, {}, differentPads);
    CHECK(mixed.plugin.meters().value(mixed.plugin.meters().find("voices")) >= 4.0f);
}

TEST_CASE("DrumO sequencer resyncs on a host seek", "[drumo][sequencer]") {
    Harness harness(6000);
    harness.process(6000, playing(120.0, 0.0));
    // Seek to PPQ 13 (16th step 52 -> step 4 of the 16-step pattern).
    harness.process(6000, playing(120.0, 13.0));
    CHECK(harness.plugin.meters().value(harness.plugin.meters().find("seq.step")) >= 4.0f);

    // Host stop clears the playhead.
    harness.process(512, {});
    CHECK(harness.plugin.meters().value(harness.plugin.meters().find("seq.step")) == -1.0f);
}

TEST_CASE("DrumO every preamp model runs", "[drumo][analog]") {
    for (int model = 0; model < 10; ++model) {
        INFO("preamp model " << model);
        Harness harness;
        harness.setParam("pre.on", 1.0f);
        harness.setParam("pre.model", static_cast<float>(model));
        harness.setParam("pre.drive", 0.6f);
        harness.setParam("master", 12.0f);
        harness.setParam("pad.01.level", 12.0f);
        const auto event = harness.note(36);
        const float peak = harness.process(4096, {}, std::span<const opk::Event>(&event, 1));
        CHECK(peak > 0.0f);
        for (int i = 0; i < 4096; ++i) {
            CHECK(std::isfinite(harness.left[static_cast<std::size_t>(i)]));
        }
    }
}

TEST_CASE("DrumO summing noise floor follows its parameter", "[drumo][analog]") {
    Harness quiet(8192);
    quiet.setParam("sum.noise", -120.0f);
    const float quietPeak = quiet.process(8192);
    Harness noisy(8192);
    noisy.setParam("sum.noise", -60.0f);
    const float noisyPeak = noisy.process(8192);
    CHECK(noisyPeak > quietPeak);
}

TEST_CASE("DrumO state tolerates unknown params and old versions", "[drumo][state]") {
    // v2 payload with an unknown parameter id first: it is skipped, kit applies.
    {
        std::vector<std::byte> buffer(4096);
        opk::StateWriter writer(buffer);
        writer.writeU32(0x4F4D5244u);
        writer.writeU16(2);
        writer.writeU16(0);
        writer.writeU32(2);
        writer.writeU64(opk::stableParamId("does.not.exist"));
        writer.writeF32(0.5f);
        writer.writeU64(opk::stableParamId("kit"));
        writer.writeF32(0.5f);
        for (int step = 0; step < drumo::kNumSteps; ++step) writer.writeU16(0);
        writer.writeU8(0);
        writer.writeU32(0);
        REQUIRE(writer.finalize());

        opk::StateReader reader(buffer);
        REQUIRE(reader.ok());
        Harness harness;
        CHECK(harness.plugin.loadState(reader));
        CHECK(harness.plugin.paramValue(harness.plugin.params().find("kit")) ==
              Catch::Approx(11.5f));
    }

    // v1 payload (no accent mask) still loads, with no accents.
    {
        std::vector<std::byte> buffer(4096);
        opk::StateWriter writer(buffer);
        writer.writeU32(0x4F4D5244u);
        writer.writeU16(1);
        writer.writeU16(0);
        writer.writeU32(1);
        writer.writeU64(opk::stableParamId("pad.01.level"));
        writer.writeF32(0.5f);
        for (int step = 0; step < drumo::kNumSteps; ++step) writer.writeU16(static_cast<std::uint16_t>(step == 3 ? 0x00F0 : 0));
        writer.writeU8(0);
        REQUIRE(writer.finalize());

        opk::StateReader reader(buffer);
        REQUIRE(reader.ok());
        Harness harness;
        CHECK(harness.plugin.loadState(reader));
        CHECK(harness.plugin.paramValue(harness.plugin.params().find("pad.01.level")) ==
              Catch::Approx(-6.0f));
        CHECK(harness.plugin.pattern().stepMask(3) == 0x00F0u);
        CHECK(harness.plugin.pattern().accents() == 0u);
    }

    // A truncated payload is rejected, not half-applied.
    {
        std::vector<std::byte> buffer(64);
        opk::StateWriter writer(buffer);
        writer.writeU32(0x4F4D5244u);
        writer.writeU16(2);
        writer.writeU16(0);
        REQUIRE(writer.finalize());
        opk::StateReader reader(buffer);
        REQUIRE(reader.ok());
        Harness harness;
        CHECK(!harness.plugin.loadState(reader));
    }
}

TEST_CASE("DrumO UI actions are defensive", "[drumo][ui]") {
    opk::plugins::DrumoPlugin plugin;
    CHECK(plugin.uiAction("nope", "").empty());
    plugin.uiAction("pattern.toggle", "junk");
    plugin.uiAction("pattern.toggle", "-1,99");
    plugin.uiAction("pattern.accent", "junk");
    CHECK(!plugin.pattern().any());
    CHECK(plugin.pattern().accents() == 0u);

    plugin.uiAction("pattern.demo", "");
    CHECK(plugin.pattern().any());
    CHECK(plugin.pattern().accents() != 0u);
    CHECK(!plugin.uiAction("ui.refresh", "").empty());

    plugin.uiAction("transport.toggle", "");
    CHECK(plugin.transport());
    plugin.uiAction("transport.stop", "");
    CHECK(!plugin.transport());
}

TEST_CASE("DrumO preamp models pass a sine", "[drumo][analog][preamp]") {
    constexpr int kFrames = 512;
    std::vector<float> sine(kFrames);
    for (int i = 0; i < kFrames; ++i) {
        sine[static_cast<std::size_t>(i)] = 0.5f * std::sin(2.0f * 3.14159265f * 220.0f *
                                                            static_cast<float>(i) /
                                                            static_cast<float>(kSampleRate));
    }
    for (int model = 0; model < 10; ++model) {
        INFO("preamp model " << model);
        vocalprep::Preamp pre;
        pre.prepare(kSampleRate, kFrames);
        pre.setModel(static_cast<vocalprep::PreModel>(model));
        pre.setPreGainDb(0.0);
        pre.setHarmonics(0.0, 0.0);
        pre.setTransformer(0.0);
        pre.setHysteresis(50.0);
        pre.setChar(0.6);
        pre.setOutputDb(0.0);
        pre.setAutoGain(true);
        std::vector<float> buffer = sine;
        pre.process(buffer.data(), kFrames);
        const float peak = peakOf(buffer);
        CHECK(peak > 0.0f);
    }
}

TEST_CASE("DrumO preamp reported latency matches the measured delay", "[drumo][analog][preamp]") {
    // Cross-correlate low-level noise through each model: the average delay
    // must match latencyInSamples() within the halfband rounding (measured
    // delta is +1..+2 samples at 48 kHz for every model).
    constexpr int kFrames = 8192;
    constexpr int kMaxLag = 256;
    constexpr int kStart = 1024;
    std::vector<float> input(kFrames);
    std::uint32_t rng = 0x12345678u;
    for (float& v : input) {
        rng ^= rng << 13;
        rng ^= rng >> 17;
        rng ^= rng << 5;
        v = (static_cast<float>(rng & 0xffffu) / 32768.0f - 1.0f) * 0.01f; // stay linear
    }
    for (int model = 0; model < 10; ++model) {
        INFO("preamp model " << model);
        vocalprep::Preamp pre;
        pre.prepare(kSampleRate, kFrames);
        pre.setModel(static_cast<vocalprep::PreModel>(model));
        pre.setPreGainDb(0.0);
        pre.setHarmonics(0.0, 0.0);
        pre.setTransformer(0.0);
        pre.setHysteresis(0.0);
        pre.setChar(0.0);
        pre.setOutputDb(0.0);
        pre.setAutoGain(false);
        std::vector<float> output = input;
        pre.process(output.data(), kFrames);
        double best = -1.0;
        int lag = 0;
        for (int candidate = 0; candidate <= kMaxLag; ++candidate) {
            double sum = 0.0;
            for (int n = kStart; n < kFrames - kMaxLag; ++n) {
                sum += static_cast<double>(input[static_cast<std::size_t>(n)]) *
                       static_cast<double>(output[static_cast<std::size_t>(n + candidate)]);
            }
            if (sum > best) {
                best = sum;
                lag = candidate;
            }
        }
        CHECK(std::abs(lag - pre.latencyInSamples()) <= 2);
    }
}

TEST_CASE("DrumO design engine synthesises a voice", "[drumo][design]") {
    // An empty kit pad still makes sound when its synth layer is on.
    Harness empty;
    empty.setParam("kit", 22.0f);
    const auto emptyEvent = empty.note(drumo::kPadNotes[6]);
    CHECK(empty.process(4096, {}, std::span<const opk::Event>(&emptyEvent, 1)) < 1.0e-4f);
    empty.plugin.reset();
    empty.setParam("pad.07.synth", 1.0f);
    CHECK(empty.process(4096, {}, std::span<const opk::Event>(&emptyEvent, 1)) > 0.001f);

    // Every design control changes the rendered voice.
    const auto render = [](const char* id, float value) {
        Harness harness;
        harness.setParam("pad.01.synth", 1.0f);
        harness.setParam("pad.01.decay", 0.6f);
        if (id != nullptr) harness.setParam(id, value);
        const auto event = harness.note(36);
        harness.process(4096, {}, std::span<const opk::Event>(&event, 1));
        return harness.left;
    };
    const auto base = render(nullptr, 0.0f);
    const std::array<std::pair<const char*, float>, 7> controls{{
        {"pad.01.body", 0.95f},
        {"pad.01.noise", 0.8f},
        {"pad.01.metal", 0.8f},
        {"pad.01.pitch", 12.0f},
        {"pad.01.penv", 0.9f},
        {"pad.01.filter", 0.2f},
        {"pad.01.drive", 0.9f},
    }};
    for (const auto& [id, value] : controls) {
        INFO(id);
        CHECK(render(id, value) != base);
    }
}

TEST_CASE("DrumO process does not allocate", "[drumo][rt]") {
    Harness harness;
    harness.setParam("pad.01.synth", 1.0f);
    std::vector<opk::Event> events;
    for (int i = 0; i < 16; ++i) events.push_back(harness.note(36 + i));

    opk::ProcessContext context;
    context.sampleRate = kSampleRate;
    context.maxBlockSize = 4096;
    context.transport = playing(120.0, 0.0);
    float* channels[2] = {harness.left.data(), harness.right.data()};
    const opk::AudioBlock audio{channels, 2, 4096};

    // Warm up (lazy init, first-touch) before counting.
    harness.plugin.process(context, audio, events);

    gAllocCount.store(0);
    gCountAllocs.store(true);
    harness.plugin.process(context, audio, events);
    gCountAllocs.store(false);
    CHECK(gAllocCount.load() == 0);
}

TEST_CASE("DrumO every factory kit pad triggers or is silent as mapped", "[drumo][bank]") {
    drumo::SampleBank bank;
    Harness harness;
    for (int kit = 0; kit < bank.numKits(); ++kit) {
        INFO("kit " << kit);
        harness.setParam("kit", static_cast<float>(kit));
        for (int pad = 0; pad < drumo::kNumPads; ++pad) {
            INFO("pad " << pad);
            harness.plugin.reset();
            const auto event = harness.note(drumo::kPadNotes[pad]);
            const float peak = harness.process(512, {}, std::span<const opk::Event>(&event, 1));
            if (bank.kit(kit).pads[pad].sample < 0) {
                CHECK(peak < 1.0e-4f);
            } else {
                CHECK(peak > 1.0e-4f);
            }
        }
    }
}

TEST_CASE("DrumO note map wraps and velocity scales", "[drumo][midi]") {
    Harness exact;
    const auto e36 = exact.note(36, 0.8f);
    exact.process(2048, {}, std::span<const opk::Event>(&e36, 1));

    Harness wrapped;
    const auto e100 = wrapped.note(100, 0.8f); // (100 - 36) % 16 == 0 -> pad 1
    wrapped.process(2048, {}, std::span<const opk::Event>(&e100, 1));
    CHECK(exact.left == wrapped.left);

    Harness soft;
    const auto eSoft = soft.note(36, 0.3f);
    soft.process(2048, {}, std::span<const opk::Event>(&eSoft, 1));
    CHECK(peakOf(soft.left) < peakOf(exact.left));

    Harness zero;
    const auto eZero = zero.note(36, 0.0f);
    CHECK(zero.process(2048, {}, std::span<const opk::Event>(&eZero, 1)) < 1.0e-4f);
}

TEST_CASE("DrumO note-off does not cut a one-shot", "[drumo][midi]") {
    Harness harness;
    opk::Event on = harness.note(46); // open hat, long
    opk::Event off;
    off.type = opk::EventType::NoteOff;
    off.note = 46;
    off.sampleOffset = 128;
    std::vector<opk::Event> events{on, off};
    harness.process(2048, {}, events);
    // The tail keeps ringing in the next block.
    CHECK(harness.process(2048) > 0.001f);
}

TEST_CASE("DrumO pattern length wraps the sequencer", "[drumo][sequencer]") {
    Harness harness(6000);
    harness.setParam("length", 4.0f);
    harness.plugin.setTransport(true);
    float maxStep = -1.0f;
    for (int block = 0; block < 8; ++block) {
        harness.process(6000);
        maxStep = std::max(maxStep,
                           harness.plugin.meters().value(harness.plugin.meters().find("seq.step")));
    }
    CHECK(maxStep >= 0.0f);
    CHECK(maxStep <= 3.0f);
}

TEST_CASE("DrumO internal transport restarts from step 1", "[drumo][sequencer]") {
    Harness harness(6000);
    harness.plugin.setTransport(true);
    harness.process(6000);
    harness.process(6000);
    harness.plugin.setTransport(false);
    harness.process(6000);
    harness.plugin.setTransport(true);
    harness.process(6000);
    CHECK(harness.plugin.meters().value(harness.plugin.meters().find("seq.step")) <= 1.0f);
}

TEST_CASE("DrumO latency is constant across the preamp switch", "[drumo][analog]") {
    Harness harness;
    const int off = harness.plugin.latencySamples();
    harness.setParam("pre.on", 1.0f);
    const int on = harness.plugin.latencySamples();
    CHECK(off > 0);
    CHECK(on == off);
}

TEST_CASE("DrumO design controls do not colour the sample-only voice", "[drumo][design]") {
    Harness base;
    const auto baseEvent = base.note(36);
    base.process(2048, {}, std::span<const opk::Event>(&baseEvent, 1));

    Harness tweaked;
    tweaked.setParam("pad.01.noise", 1.0f);
    tweaked.setParam("pad.01.metal", 1.0f);
    tweaked.setParam("pad.01.drive", 1.0f);
    tweaked.setParam("pad.01.filter", 0.1f);
    tweaked.setParam("pad.01.body", 0.9f);
    const auto tweakedEvent = tweaked.note(36);
    tweaked.process(2048, {}, std::span<const opk::Event>(&tweakedEvent, 1));
    CHECK(base.left == tweaked.left);
}

TEST_CASE("DrumO synth-only voices release", "[drumo][design]") {
    Harness harness(512);
    harness.setParam("pad.01.synth", 1.0f);
    harness.setParam("pad.01.decay", 0.2f);
    const auto event = harness.note(36);
    harness.process(512, {}, std::span<const opk::Event>(&event, 1));
    for (int block = 0; block < 60; ++block) harness.process(512);
    CHECK(harness.plugin.meters().value(harness.plugin.meters().find("voices")) == 0.0f);
}

TEST_CASE("DrumO mixed sample+synth voices release at the default decay", "[drumo][design]") {
    Harness harness(512);
    harness.setParam("pad.01.synth", 0.5f);
    // pad.01.decay stays at its default (1.0): the voice must still release.
    const auto event = harness.note(36);
    harness.process(512, {}, std::span<const opk::Event>(&event, 1));
    bool released = false;
    for (int block = 0; block < 400 && !released; ++block) {
        harness.process(512);
        released = harness.plugin.meters().value(harness.plugin.meters().find("voices")) == 0.0f;
    }
    CHECK(released);
}

TEST_CASE("DrumO ui state reflects the selected kit", "[drumo][ui]") {
    opk::plugins::DrumoPlugin plugin;
    plugin.paramChanged(plugin.params().find("kit"), 5.0f);
    const std::string json = plugin.uiStateJson();
    CHECK(json.find("Linn Drum LM1") != std::string::npos);
    CHECK(json.find("\"pads\":[") != std::string::npos);
    CHECK(json.find("\"fxPads\":[") != std::string::npos);
    CHECK(json.find("\"accents\":") != std::string::npos);
}

TEST_CASE("DrumO step velocity drives hit level", "[drumo][pattern]") {
    Harness soft;
    soft.plugin.pattern().setVelocity(0, 0, 4);
    const float softPeak = soft.process(2048, playing(120.0, 0.0));

    Harness hard;
    hard.plugin.pattern().setVelocity(0, 0, 15);
    const float hardPeak = hard.process(2048, playing(120.0, 0.0));

    CHECK(softPeak > 0.0f);
    CHECK(hardPeak > softPeak);
}

TEST_CASE("DrumO pattern edits: cycle, shift, reverse, euclid", "[drumo][pattern]") {
    opk::plugins::DrumoPlugin plugin;
    auto& pattern = plugin.pattern();

    pattern.cycleVelocity(0, 0);
    CHECK(pattern.velocity(0, 0) == 6);
    pattern.cycleVelocity(0, 0);
    CHECK(pattern.velocity(0, 0) == 10);
    pattern.cycleVelocity(0, 0);
    CHECK(pattern.velocity(0, 0) == 14);
    pattern.cycleVelocity(0, 0);
    CHECK(pattern.velocity(0, 0) == 0);

    pattern.setVelocity(0, 0, 12);
    pattern.shiftRight();
    CHECK(pattern.velocity(0, 0) == 0);
    CHECK(pattern.velocity(0, 1) == 12);
    pattern.shiftLeft();
    CHECK(pattern.velocity(0, 0) == 12);
    CHECK(pattern.velocity(0, 1) == 0);

    pattern.reverse();
    CHECK(pattern.velocity(0, 0) == 0);
    CHECK(pattern.velocity(0, 15) == 12);

    pattern.clear();
    pattern.euclid(3, 4);
    for (int step = 0; step < 16; ++step) {
        CHECK(pattern.velocity(3, step) == (step % 4 == 0 ? 12 : 0));
    }
}

TEST_CASE("DrumO humanize changes the groove deterministically", "[drumo][sequencer]") {
    const auto render = [](float humanize) {
        Harness harness(6000);
        harness.setParam("humanize", humanize);
        for (int step = 0; step < 4; ++step) harness.plugin.pattern().setVelocity(0, step, 15);
        harness.plugin.setTransport(true);
        for (int block = 0; block < 4; ++block) harness.process(6000);
        return harness.left;
    };
    const auto dry = render(0.0f);
    const auto humanized = render(1.0f);
    CHECK(dry != humanized);
    CHECK(render(1.0f) == humanized); // fixed seed: the humanized render repeats
}

TEST_CASE("DrumO state v2 pattern migrates to velocities", "[drumo][state]") {
    std::vector<std::byte> buffer(4096);
    opk::StateWriter writer(buffer);
    writer.writeU32(0x4F4D5244u);
    writer.writeU16(2);
    writer.writeU16(0);
    writer.writeU32(0);
    for (int step = 0; step < drumo::kNumSteps; ++step) {
        writer.writeU16(static_cast<std::uint16_t>(step == 0 ? 0x0003 : 0));
    }
    writer.writeU8(0);
    writer.writeU32(0);
    REQUIRE(writer.finalize());

    opk::StateReader reader(buffer);
    REQUIRE(reader.ok());
    Harness harness;
    CHECK(harness.plugin.loadState(reader));
    CHECK(harness.plugin.pattern().velocity(0, 0) == 12);
    CHECK(harness.plugin.pattern().velocity(1, 0) == 12);
    CHECK(harness.plugin.pattern().velocity(2, 0) == 0);
}

TEST_CASE("DrumO detects pad pitch and tunes it to a key", "[drumo][tuning]") {
    drumo::SampleBank bank;
    int pitched = 0;
    for (int kit = 0; kit < bank.numKits(); ++kit) {
        for (int pad = 0; pad < drumo::kNumPads; ++pad) {
            const auto info = bank.kit(kit).pads[pad];
            if (info.sample < 0) continue;
            const float hz = bank.sample(info.sample).detectedHz;
            CHECK(hz >= 0.0f);
            if (hz > 0.0f) pitched += 1;
        }
    }
    CHECK(pitched > 0);

    const auto padTuneId = [](int pad) {
        std::string id = "pad.";
        id += static_cast<char>('0' + (pad + 1) / 10);
        id += static_cast<char>('0' + (pad + 1) % 10);
        id += ".tune";
        return id;
    };
    const auto distanceToPitchClass = [](float midi, int pitchClass) {
        const float pc = std::fmod(std::fmod(midi, 12.0f) + 12.0f, 12.0f);
        const float target = static_cast<float>(pitchClass);
        const float raw = std::fabs(pc - target);
        return std::min(raw, 12.0f - raw);
    };

    Harness harness;
    for (const int root : {0, 7}) {
        const std::string json = harness.plugin.uiAction("tune.toKey", std::to_string(root));
        CHECK(json.find("\"hz\":") != std::string::npos);
        for (int pad = 0; pad < drumo::kNumPads; ++pad) {
            INFO("root " << root << " pad " << pad);
            const opk::ParamIndex index = harness.plugin.params().find(padTuneId(pad));
            REQUIRE(index != opk::kInvalidParam);
            const float tune = harness.plugin.paramValue(index);
            CHECK(tune >= -12.0f);
            CHECK(tune <= 12.0f);

            const auto info = bank.kit(0).pads[pad];
            const float hz = info.sample < 0 ? 0.0f : bank.sample(info.sample).detectedHz;
            if (!(hz > 0.0f)) {
                CHECK(tune == 0.0f);
                continue;
            }
            const float midi = 69.0f + 12.0f * std::log2(hz / 440.0f) + tune;
            CHECK(distanceToPitchClass(midi, root) < 0.51f);
        }
    }
}

TEST_CASE("DrumO rejects a future state version", "[drumo][state]") {
    std::vector<std::byte> buffer(256);
    opk::StateWriter writer(buffer);
    writer.writeU32(0x4F4D5244u);
    writer.writeU16(3);
    writer.writeU16(0);
    REQUIRE(writer.finalize());
    opk::StateReader reader(buffer);
    REQUIRE(reader.ok());
    Harness harness;
    CHECK(!harness.plugin.loadState(reader));
}

TEST_CASE("DrumO parameter and bank metadata are consistent", "[drumo][params]") {
    std::vector<std::uint64_t> stableIds;
    std::vector<std::uint32_t> wireIds;
    for (const auto& info : opk::generated::kDrumoParams) {
        CHECK(info.min <= info.defaultValue);
        CHECK(info.defaultValue <= info.max);
        CHECK(!info.id.empty());
        stableIds.push_back(opk::stableParamId(info.id));
        wireIds.push_back(opk::paramWireId(info.id));
    }
    std::sort(stableIds.begin(), stableIds.end());
    CHECK(std::adjacent_find(stableIds.begin(), stableIds.end()) == stableIds.end());
    std::sort(wireIds.begin(), wireIds.end());
    CHECK(std::adjacent_find(wireIds.begin(), wireIds.end()) == wireIds.end());

    const auto blobFrames = drumo::bank::sampleData().size();
    for (int i = 0; i < drumo::bank::kNumSamples; ++i) {
        INFO("sample " << i);
        const auto& sample = drumo::bank::kSamples[i];
        CHECK(sample.frames > 0);
        CHECK(static_cast<std::size_t>(sample.offset) + sample.frames <= blobFrames);
    }
}

TEST_CASE("DrumO non-finite and out-of-range automation is safe", "[drumo][robustness]") {
    Harness harness;
    harness.setParam("pad.01.level", std::numeric_limits<float>::quiet_NaN());
    harness.setParam("pad.01.tune", std::numeric_limits<float>::infinity());
    harness.setParam("pad.01.pan", -std::numeric_limits<float>::infinity());
    harness.setParam("kit", 1.0e9f);
    harness.setParam("length", -5.0f);
    harness.setParam("bpm", 0.0f);
    harness.setParam("fx.drive", std::numeric_limits<float>::quiet_NaN());

    opk::Event bad = harness.note(-20, 5.0f);
    bad.sampleOffset = 100000; // far past the block
    const float peak = harness.process(1024, {}, std::span<const opk::Event>(&bad, 1));
    CHECK(std::isfinite(peak));
    for (int i = 0; i < 1024; ++i) CHECK(std::isfinite(harness.left[static_cast<std::size_t>(i)]));

    // The engine still plays normally afterwards.
    harness.plugin.reset();
    const auto good = harness.note(36, 0.9f);
    CHECK(harness.process(1024, {}, std::span<const opk::Event>(&good, 1)) > 0.0f);
}

TEST_CASE("DrumO zero-length and invalid blocks are no-ops", "[drumo][robustness]") {
    Harness harness;
    CHECK(harness.process(0) == 0.0f);

    float* noChannels[2] = {nullptr, nullptr};
    opk::ProcessContext context;
    context.sampleRate = kSampleRate;
    context.maxBlockSize = 4096;
    harness.plugin.process(context, opk::AudioBlock{noChannels, 2, 512}, {});
    CHECK(true); // no crash, nothing written
}

TEST_CASE("DrumO ParamValue events reach the engine", "[drumo][params]") {
    Harness harness;
    opk::Event mute;
    mute.type = opk::EventType::ParamValue;
    mute.param = harness.plugin.params().find("pad.01.mute");
    mute.value = 1.0f; // normalised
    opk::Event hit = harness.note(36);
    std::vector<opk::Event> events{mute, hit};
    CHECK(harness.process(1024, {}, events) < 1.0e-4f);
}

TEST_CASE("DrumO resamples at the host rate", "[drumo][voice]") {
    const auto lastLoud = [](const std::vector<float>& buffer) {
        int last = -1;
        for (int i = 0; i < static_cast<int>(buffer.size()); ++i) {
            if (std::fabs(buffer[static_cast<std::size_t>(i)]) > 1.0e-4f) last = i;
        }
        return last;
    };

    Harness at48(24000);
    at48.setParam("kit", 3.0f); // CR-78: short kick
    const auto e48 = at48.note(36);
    at48.process(20000, {}, std::span<const opk::Event>(&e48, 1));
    const int end48 = lastLoud(at48.left);

    opk::plugins::DrumoPlugin plugin96;
    plugin96.prepare(opk::PrepareContext{96000.0, 40000});
    opk::Event e96;
    e96.type = opk::EventType::NoteOn;
    e96.note = 36;
    e96.value = 0.9f;
    std::vector<float> l96(40000, 0.0f);
    std::vector<float> r96(40000, 0.0f);
    float* channels96[2] = {l96.data(), r96.data()};
    opk::ProcessContext context;
    context.sampleRate = 96000.0;
    context.maxBlockSize = 40000;
    plugin96.process(context, opk::AudioBlock{channels96, 2, 40000},
                     std::span<const opk::Event>(&e96, 1));
    const int end96 = lastLoud(l96);

    CHECK(end48 > 0);
    CHECK(end48 < 19500);
    // A 44.1 kHz sample plays ~2.18x longer at 96 kHz than at 48 kHz; the exact
    // tail length depends on the source rate, so only the lower bound is fixed.
    CHECK(end96 > end48 * 18 / 10);
}

TEST_CASE("DrumO mono output is the stereo downmix", "[drumo][robustness]") {
    Harness stereo(4096);
    stereo.setParam("pad.01.level", -12.0f);
    stereo.setParam("fx.drive", 0.0f); // keep the chain linear for the comparison
    stereo.setParam("fx.comp", 0.0f);
    stereo.setParam("sum.on", 0.0f);
    const auto event = stereo.note(36);
    stereo.process(2048, {}, std::span<const opk::Event>(&event, 1));

    opk::plugins::DrumoPlugin mono;
    mono.prepare(opk::PrepareContext{kSampleRate, 4096});
    mono.paramChanged(mono.params().find("pad.01.level"), -12.0f);
    mono.paramChanged(mono.params().find("fx.drive"), 0.0f);
    mono.paramChanged(mono.params().find("fx.comp"), 0.0f);
    mono.paramChanged(mono.params().find("sum.on"), 0.0f);
    opk::Event monoEvent = event;
    std::vector<float> monoBuffer(2048, 0.0f);
    float* monoChannels[1] = {monoBuffer.data()};
    opk::ProcessContext context;
    context.sampleRate = kSampleRate;
    context.maxBlockSize = 4096;
    mono.process(context, opk::AudioBlock{monoChannels, 1, 2048},
                 std::span<const opk::Event>(&monoEvent, 1));

    for (int i = 0; i < 2048; ++i) {
        CHECK(monoBuffer[static_cast<std::size_t>(i)] ==
              Catch::Approx((stereo.left[static_cast<std::size_t>(i)] +
                             stereo.right[static_cast<std::size_t>(i)]) *
                            0.5f)
                  .margin(1.0e-6));
    }
}

TEST_CASE("DrumO kit switch keeps ringing voices valid", "[drumo][kit]") {
    Harness harness;
    const auto event = harness.note(36);
    harness.process(512, {}, std::span<const opk::Event>(&event, 1));
    harness.setParam("kit", 12.0f);
    CHECK(harness.process(2048) > 0.0f); // the old hit keeps its own sample
    for (int i = 0; i < 2048; ++i) CHECK(std::isfinite(harness.left[static_cast<std::size_t>(i)]));
}

TEST_CASE("DrumO single-step pattern stays on step 1", "[drumo][sequencer]") {
    Harness harness(6000);
    harness.setParam("length", 1.0f);
    harness.plugin.setTransport(true);
    for (int block = 0; block < 4; ++block) {
        harness.process(6000);
        CHECK(harness.plugin.meters().value(harness.plugin.meters().find("seq.step")) == 0.0f);
    }
}

TEST_CASE("DrumO state round-trips the whole parameter surface", "[drumo][state]") {
    Harness original;
    for (const auto& info : opk::generated::kDrumoParams) {
        original.setParam(std::string(info.id).c_str(), info.min + (info.max - info.min) * 0.5f);
    }

    std::vector<std::byte> buffer(64 * 1024);
    opk::StateWriter writer(buffer);
    original.plugin.saveState(writer);
    REQUIRE(writer.finalize());

    opk::StateReader reader(buffer);
    REQUIRE(reader.ok());
    Harness restored;
    REQUIRE(restored.plugin.loadState(reader));

    for (const auto& info : opk::generated::kDrumoParams) {
        INFO(info.id);
        const opk::ParamIndex index = restored.plugin.params().find(info.id);
        REQUIRE(index != opk::kInvalidParam);
        CHECK(restored.plugin.paramValue(index) ==
              Catch::Approx(info.min + (info.max - info.min) * 0.5f));
    }
}

// ---------------------------------------------------------------------------
// User sample folder
// ---------------------------------------------------------------------------

TEST_CASE("DrumO loads user one-shots from a folder", "[drumo][user]") {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "drumo-user-bank-test";
    fs::remove_all(dir);
    fs::create_directories(dir / "nested");
    // Sorted by name: 01 -> pad 1, 02 -> pad 2, 03 -> pad 3; the nested file is
    // not scanned (non-recursive).
    writeWavFile(dir / "02 snare.wav", 500, 44100, 1, 1, 220.0f, 0.5f);
    writeWavFile(dir / "01 kick.wav", 1000, 48000, 1, 1, 100.0f, 0.5f);
    writeWavFile(dir / "03 stereo fx.wav", 250, 48000, 2, 3, 440.0f, 0.25f);
    writeWavFile(dir / "nested" / "04 tom.wav", 300, 48000, 1, 1, 200.0f, 0.5f);

    std::string error;
    const auto bank = drumo::loadUserFolder(drumo::pathToUtf8(dir), &error);
    REQUIRE(bank != nullptr);
    CHECK(error.empty());
    CHECK(bank->loadedPads == 3);
    CHECK(bank->views[0].frames == 1000);
    CHECK(bank->views[0].sampleRate == 48000.0f);
    CHECK(bank->views[1].frames == 500);
    CHECK(bank->views[1].sampleRate == 44100.0f);
    CHECK(bank->views[2].frames == 250);  // stereo float file downmixed
    CHECK(!bank->views[3].valid());
    fs::remove_all(dir);
}

TEST_CASE("DrumO user folder overrides drum pads and round-trips through state",
          "[drumo][user]") {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "drumo-user-override-test";
    fs::remove_all(dir);
    fs::create_directories(dir);
    // Pad 7 of kit 23 is an empty slot; junk files occupy indices 0..5 so the
    // real WAV lands on pad 7 (index 6).
    for (int i = 1; i <= 6; ++i) {
        std::ofstream junk(dir / (std::string("0") + std::to_string(i) + " junk.wav"),
                           std::ios::binary);
        junk << "not a wav";
    }
    writeWavFile(dir / "07 user tom.wav", 2048, 48000, 1, 1, 90.0f, 0.8f);
    const std::string folder = drumo::pathToUtf8(dir);

    Harness factory;
    factory.setParam("kit", 22.0f);
    const auto factoryEvent = factory.note(drumo::kPadNotes[6]);
    CHECK(factory.process(4096, {}, std::span<const opk::Event>(&factoryEvent, 1)) < 1.0e-4f);

    Harness user;
    user.setParam("kit", 22.0f);
    user.plugin.uiAction("samples.folder", folder);
    const auto userEvent = user.note(drumo::kPadNotes[6]);
    CHECK(user.process(4096, {}, std::span<const opk::Event>(&userEvent, 1)) > 0.01f);

    // The folder path is part of the state and reloads the bank.
    std::vector<std::byte> buffer(64 * 1024);
    opk::StateWriter writer(buffer);
    user.plugin.saveState(writer);
    REQUIRE(writer.finalize());
    opk::StateReader reader(buffer);
    Harness restored;
    REQUIRE(restored.plugin.loadState(reader));
    restored.process(512);  // the audio thread installs the pending bank
    const std::string json = restored.plugin.uiStateJson();
    CHECK(json.find("drumo-user-override-test") != std::string::npos);
    CHECK(json.find("\"userPads\":1") != std::string::npos);

    // Clearing the folder returns the pads to the factory kit.
    restored.plugin.uiAction("samples.clear", "");
    restored.process(512);
    CHECK(restored.plugin.uiStateJson().find("\"userPads\":0") != std::string::npos);
    fs::remove_all(dir);
}

// ---------------------------------------------------------------------------
// Per-channel feel and the breakbeat generator
// ---------------------------------------------------------------------------

TEST_CASE("DrumO break generator ignores an invalid payload", "[drumo][break]") {
    Harness harness;
    harness.plugin.pattern().setVelocity(0, 0, 12);
    harness.plugin.uiAction("pattern.break", "not-a-break");
    CHECK(harness.plugin.pattern().velocity(0, 0) == 12);
    harness.plugin.uiAction("pattern.break", "");
    CHECK(harness.plugin.pattern().velocity(0, 0) == 12);

    harness.plugin.uiAction("pattern.break", "2,0.50,7");
    CHECK(harness.plugin.pattern().velocity(1, 4) > 0);
}

TEST_CASE("DrumO break generator maps hits to the selected kit's roles", "[drumo][break]") {
    int kitsChecked = 0;
    for (int kit = 0; kit < drumo::bank::kNumKits; ++kit) {
        const auto& info = drumo::bank::kKits[kit];
        const auto padForRole = [&info](std::string_view role) {
            for (int pad = 0; pad < drumo::kNumPads; ++pad) {
                if (std::string_view(info.pads[pad].role) == role) return pad;
            }
            return -1;
        };
        const int kick = padForRole("kick");
        const int snare = padForRole("snare");
        if (kick < 0 || snare < 0) continue;
        INFO("kit " << kit << " " << info.name);
        Harness harness;
        harness.setParam("kit", static_cast<float>(kit));
        harness.plugin.uiAction("pattern.break", "0,0.60,11");
        CHECK(harness.plugin.pattern().velocity(kick, 0) > 0);
        CHECK(harness.plugin.pattern().velocity(snare, 4) > 0);
        CHECK(harness.plugin.pattern().velocity(snare, 12) > 0);
        ++kitsChecked;
    }
    CHECK(kitsChecked >= 10);
}

TEST_CASE("DrumO state rejects an implausible string length", "[drumo][state]") {
    // Hand-craft a v6 payload with a huge folder length: loadState must fail
    // cleanly instead of trying to reserve gigabytes.
    std::vector<std::byte> buffer(4096);
    opk::StateWriter writer(buffer);
    writer.writeU32(0x4F4D5244u); // "DRMO"
    writer.writeU16(6);
    writer.writeU16(0);
    writer.writeU32(0); // no parameters
    for (int step = 0; step < drumo::kNumSteps; ++step) writer.writeU64(0);
    writer.writeU8(0);
    writer.writeU32(0);           // accents
    writer.writeU32(0xFFFFFFFFu); // absurd folder length
    REQUIRE(writer.finalize());

    opk::StateReader reader(buffer);
    opk::plugins::DrumoPlugin plugin;
    CHECK(!plugin.loadState(reader));
}

TEST_CASE("DrumO user folder names the drum pads in the UI state", "[drumo][user]") {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "drumo-user-names-test";
    fs::remove_all(dir);
    fs::create_directories(dir);
    writeWavFile(dir / "01 kick.wav", 800, 48000, 1, 1, 100.0f, 0.6f);
    const std::string folder = drumo::pathToUtf8(dir);

    Harness harness;
    harness.plugin.uiAction("samples.folder", folder);
    harness.plugin.uiAction("pattern.break", "2,0.50,7");
    harness.plugin.uiAction("tune.toKey", "0"); // must not touch the user pad
    harness.process(64); // install the pending bank
    const std::string json = harness.plugin.uiStateJson();
    CHECK(json.find("01 kick.wav") != std::string::npos);
    CHECK(json.find("\"user\":true") != std::string::npos);
    fs::remove_all(dir);
}

TEST_CASE("DrumO resampler suppresses aliasing of high-rate samples", "[drumo][user]") {
    constexpr int kSrcRate = 96000;
    constexpr double kTone = 30000.0; // above the 48 kHz Nyquist
    std::vector<std::int16_t> src(9600);
    for (int i = 0; i < static_cast<int>(src.size()); ++i) {
        src[static_cast<std::size_t>(i)] = static_cast<std::int16_t>(
            std::lround(0.8 * 32767.0 * std::sin(6.283185307179586 * kTone * i / kSrcRate)));
    }
    const auto out = drumo::resamplePcm(src, kSrcRate, 48000.0);
    REQUIRE(out.size() == 4800);
    double sumSq = 0.0;
    for (const auto v : out) sumSq += static_cast<double>(v) * static_cast<double>(v);
    const double rms = std::sqrt(sumSq / static_cast<double>(out.size())) / 32767.0;
    // Unfiltered decimation folds the 30 kHz tone to 18 kHz at RMS ~0.57.
    CHECK(rms < 0.03);
    // Matching rates are a copy.
    CHECK(drumo::resamplePcm(src, 48000.0, 48000.0) == src);
}

TEST_CASE("DrumO user samples travel embedded in the project state", "[drumo][user][state]") {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "drumo-embed-state-test";
    fs::remove_all(dir);
    fs::create_directories(dir);
    writeWavFile(dir / "01 kick.wav", 800, 48000, 1, 1, 100.0f, 0.6f);
    const std::string folder = drumo::pathToUtf8(dir);

    Harness source;
    source.setParam("kit", 22.0f);
    source.plugin.uiAction("samples.folder", folder);
    source.process(64);

    std::vector<std::byte> buffer(256 * 1024);
    opk::StateWriter writer(buffer);
    source.plugin.saveState(writer);
    REQUIRE(writer.finalize());

    // Delete the folder before restoring: the embedded PCM must be enough.
    fs::remove_all(dir);
    opk::StateReader reader(buffer);
    Harness restored;
    restored.setParam("kit", 22.0f);
    REQUIRE(restored.plugin.loadState(reader));
    restored.process(64);
    const std::string json = restored.plugin.uiStateJson();
    CHECK(json.find("01 kick.wav") != std::string::npos);
    CHECK(json.find("\"userPads\":1") != std::string::npos);
    const auto event = restored.note(drumo::kPadNotes[0]);
    CHECK(restored.process(2048, {}, std::span<const opk::Event>(&event, 1)) > 0.01f);
}

TEST_CASE("DrumO pattern edits undo and redo", "[drumo][undo]") {
    Harness harness;
    harness.plugin.uiAction("pattern.toggle", "0,0");
    CHECK(harness.plugin.pattern().velocity(0, 0) > 0);
    harness.plugin.uiAction("undo", "");
    CHECK(harness.plugin.pattern().velocity(0, 0) == 0);
    harness.plugin.uiAction("redo", "");
    CHECK(harness.plugin.pattern().velocity(0, 0) > 0);

    // A generated break is undone back to the previous pattern.
    const std::uint64_t before = harness.plugin.pattern().stepBits(0);
    harness.plugin.uiAction("pattern.break", "0,0.60,7");
    CHECK(harness.plugin.pattern().stepBits(0) != before);
    harness.plugin.uiAction("undo", "");
    CHECK(harness.plugin.pattern().stepBits(0) == before);
    CHECK(harness.plugin.uiStateJson().find("\"canRedo\":true") != std::string::npos);

    // Slider drags collapse into one undo entry.
    harness.plugin.uiAction("pad.nudge", "3,5");
    harness.plugin.uiAction("pad.nudge", "3,10");
    harness.plugin.uiAction("pad.nudge", "3,15");
    CHECK(harness.plugin.uiStateJson().find("\"nudge\":15.0") != std::string::npos);
    harness.plugin.uiAction("undo", "");
    CHECK(harness.plugin.uiStateJson().find("\"nudge\":0.0") != std::string::npos);
}

TEST_CASE("DrumO factory presets set kit and pattern", "[drumo][preset]") {
    Harness harness;
    harness.plugin.uiAction("preset.factory", "1"); // Amen 808
    const std::string json = harness.plugin.uiStateJson();
    CHECK(json.find("\"kit\":0") != std::string::npos);
    CHECK(json.find("\"preset\":1") != std::string::npos);
    CHECK(harness.plugin.pattern().velocity(0, 0) > 0);
    CHECK(harness.plugin.pattern().velocity(1, 4) > 0);

    harness.plugin.uiAction("preset.factory", "6"); // Jungle Break (TR-909, index 13)
    CHECK(harness.plugin.uiStateJson().find("\"kit\":13") != std::string::npos);
    // Invalid index is ignored.
    harness.plugin.uiAction("preset.factory", "99");
    CHECK(harness.plugin.uiStateJson().find("\"preset\":6") != std::string::npos);
}

TEST_CASE("DrumO per-pad nudge and swing shift a hit", "[drumo][feel]") {
    const auto firstLoud = [](const std::vector<float>& buffer) {
        for (int i = 0; i < static_cast<int>(buffer.size()); ++i) {
            if (std::fabs(buffer[static_cast<std::size_t>(i)]) > 1.0e-4f) return i;
        }
        return -1;
    };

    // Pad 1 on step 2 only (step 1 sets the interval, step 2 is the hit).
    const auto render = [&firstLoud](const char* actionId, const char* payload) {
        Harness harness(12000);
        harness.plugin.pattern().setVelocity(0, 1, 14);
        harness.plugin.setTransport(true);
        if (actionId != nullptr) harness.plugin.uiAction(actionId, payload);
        harness.process(12000);
        return firstLoud(harness.left);
    };

    const int plain = render(nullptr, nullptr);
    REQUIRE(plain > 0);
    // +20 ms at 48 kHz = 960 frames later.
    const int nudged = render("pad.nudge", "0,20");
    CHECK(nudged >= plain + 940);
    CHECK(nudged <= plain + 980);
    // Full per-pad swing delays the off-beat step by 33 % of a 16th
    // (6000 frames at 120 bpm -> ~1980).
    const int swung = render("pad.swing", "0,1");
    CHECK(swung >= plain + 1900);
}

TEST_CASE("DrumO breakbeat generator is deterministic per seed", "[drumo][break]") {
    drumo::PatternStore a;
    drumo::PatternStore b;
    drumo::generateBreak(a, drumo::BreakParams{0, 0.7f, 12345u});
    drumo::generateBreak(b, drumo::BreakParams{0, 0.7f, 12345u});
    for (int step = 0; step < drumo::kNumSteps; ++step) {
        CHECK(a.stepBits(step) == b.stepBits(step));
    }

    drumo::PatternStore c;
    drumo::generateBreak(c, drumo::BreakParams{0, 0.7f, 54321u});
    bool differs = false;
    for (int step = 0; step < drumo::kNumSteps; ++step) {
        differs = differs || c.stepBits(step) != a.stepBits(step);
    }
    CHECK(differs);
}

TEST_CASE("DrumO breakbeat generator keeps the break anchors", "[drumo][break]") {
    for (int style = 0; style < drumo::kNumBreakStyles; ++style) {
        INFO("style " << style);
        drumo::PatternStore pattern;
        drumo::generateBreak(
            pattern,
            drumo::BreakParams{style, 0.6f, 99u + static_cast<unsigned>(style)});
        CHECK(pattern.velocity(0, 0) > 0);   // kick on the 1
        CHECK(pattern.velocity(1, 4) > 0);   // snare on 2
        CHECK(pattern.velocity(1, 12) > 0);  // snare on 4
        CHECK(pattern.velocity(4, 0) > 0);   // hat continuity
        if (style != drumo::kBreakJungle) {
            CHECK(pattern.velocity(0, 4) == 0);  // no kick on the backbeat
            CHECK(pattern.velocity(0, 12) == 0);
        }
        for (int step = 0; step < drumo::kNumSteps; ++step) {
            for (int pad = 0; pad < drumo::kNumPads; ++pad) {
                CHECK(pattern.velocity(pad, step) <= drumo::kMaxVelocity);
            }
        }
    }
}

TEST_CASE("DrumO break templates follow classic break transcriptions", "[drumo][break]") {
    drumo::PatternStore amen;
    drumo::generateBreak(amen, drumo::BreakParams{drumo::kBreakAmen, 0.0f, 7u});
    // Amen bar 1: kick 1, 1&, 3&, 3a; ghost snare on the a of 4; ride eighths.
    for (const int step : {0, 2, 10, 11}) CHECK(amen.velocity(0, step) > 0);
    CHECK(amen.velocity(1, 15) > 0);
    CHECK(amen.velocity(1, 15) < 6);  // transcribed ghost note stays quiet
    for (const int step : {0, 2, 4, 6, 8, 10, 12, 14}) CHECK(amen.velocity(4, step) > 0);

    drumo::PatternStore funky;
    drumo::generateBreak(funky, drumo::BreakParams{drumo::kBreakFunkyDrummer, 0.0f, 7u});
    for (const int step : {0, 2, 6, 10, 13}) CHECK(funky.velocity(0, step) > 0);
    for (const int step : {7, 13}) CHECK(funky.velocity(5, step) > 0);  // open hats
    CHECK(funky.velocity(4, 0) > 0);
    CHECK(funky.velocity(4, 1) > 0);  // 16th-note hats
}

TEST_CASE("DrumO break generator adds ghost notes below the backbeat", "[drumo][break]") {
    // At full intensity a short seed sweep must produce quiet snare ghosts on
    // non-backbeat steps, always below the backbeat velocity.
    bool foundGhost = false;
    for (unsigned seed = 1; seed <= 24 && !foundGhost; ++seed) {
        drumo::PatternStore pattern;
        drumo::generateBreak(pattern, drumo::BreakParams{drumo::kBreakAmen, 1.0f, seed});
        for (int step = 0; step < drumo::kNumSteps; ++step) {
            if (step == 4 || step == 12) continue;
            const int velocity = pattern.velocity(1, step);
            if (velocity > 0 && velocity < 6) foundGhost = true;
        }
        // Ghosts never sit on the backbeat anchors themselves.
        CHECK(pattern.velocity(1, 4) >= 7);
        CHECK(pattern.velocity(1, 12) >= 7);
    }
    CHECK(foundGhost);

    // Low intensity keeps the pattern sparser than high intensity.
    int lowHits = 0;
    int highHits = 0;
    for (unsigned seed = 1; seed <= 16; ++seed) {
        drumo::PatternStore low;
        drumo::PatternStore high;
        drumo::generateBreak(low, drumo::BreakParams{drumo::kBreakBoomBap, 0.0f, seed});
        drumo::generateBreak(high, drumo::BreakParams{drumo::kBreakBoomBap, 1.0f, seed});
        for (int step = 0; step < drumo::kNumSteps; ++step) {
            for (int pad = 0; pad < drumo::kNumPads; ++pad) {
                lowHits += low.velocity(pad, step) > 0 ? 1 : 0;
                highHits += high.velocity(pad, step) > 0 ? 1 : 0;
            }
        }
    }
    CHECK(highHits > lowHits);
}

TEST_CASE("DrumO state round-trips the per-pad feel", "[drumo][state]") {
    Harness original;
    original.plugin.uiAction("pad.swing", "2,0.5");
    original.plugin.uiAction("pad.nudge", "2,-12.5");
    std::vector<std::byte> buffer(64 * 1024);
    opk::StateWriter writer(buffer);
    original.plugin.saveState(writer);
    REQUIRE(writer.finalize());

    opk::StateReader reader(buffer);
    Harness restored;
    REQUIRE(restored.plugin.loadState(reader));
    const std::string json = restored.plugin.uiStateJson();
    CHECK(json.find("\"swing\":0.500") != std::string::npos);
    CHECK(json.find("\"nudge\":-12.5") != std::string::npos);
}
