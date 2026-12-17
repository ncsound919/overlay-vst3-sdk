// Host-free tests for the Overlay 80 OPK port.
//
// The DSP cases are re-expressed from the source plugin's JUCE UnitTest suites
// (Cs80Voice, Wavetable, WavetableVoice, StringModel, Granular, Arp,
// Modulation, Combinator, FxRack) in Catch2; the plugin-level cases add the
// OPK contract: parameter surface, determinism, extremes, state round-trip,
// MIDI handling and latency.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "Overlay80Plugin.h"

namespace {

using opk::plugins::Overlay80Plugin;

constexpr double kSampleRate = 48000.0;
constexpr int kBlockSize = 512;

// The plugin holds every voice and FX chain: ~1.8 MB, too big for the stack.
std::unique_ptr<Overlay80Plugin> makePlugin() {
    return std::make_unique<Overlay80Plugin>();
}

std::uint64_t hashFloat(std::uint64_t hash, float value) {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    for (int i = 0; i < 4; ++i) {
        hash ^= (bits >> (8 * i)) & 0xFFu;
        hash *= 1099511628211ull;
    }
    return hash;
}

struct Render {
    std::uint64_t hash = 1469598103934665603ull;
    bool finite = true;
    float peak = 0.0f;
};

struct Harness {
    std::unique_ptr<Overlay80Plugin> plugin = makePlugin();

    void prepare(double sampleRate = kSampleRate, int blockSize = kBlockSize) {
        plugin->prepare(opk::PrepareContext{sampleRate, blockSize});
    }

    Render render(int blocks = 8, std::vector<opk::Event> events = {}, int blockSize = kBlockSize) {
        std::vector<float> left(static_cast<std::size_t>(blockSize), 0.0f);
        std::vector<float> right(static_cast<std::size_t>(blockSize), 0.0f);
        Render result;

        for (int block = 0; block < blocks; ++block) {
            float* channels[2] = {left.data(), right.data()};
            opk::ProcessContext context;
            context.sampleRate = kSampleRate;
            context.maxBlockSize = blockSize;
            context.transport.playing = true;
            context.transport.bpm = 120.0;

            const std::span<const opk::Event> span(events.data(), events.size());
            plugin->process(context, opk::AudioBlock{channels, 2, blockSize}, span);
            events.clear();

            for (int i = 0; i < blockSize; ++i) {
                for (const float sample : {left[static_cast<std::size_t>(i)],
                                           right[static_cast<std::size_t>(i)]}) {
                    result.finite = result.finite && std::isfinite(sample);
                    result.peak = std::max(result.peak, std::fabs(sample));
                    result.hash = hashFloat(result.hash, sample);
                }
            }
        }
        return result;
    }
};

opk::Event noteOn(int note, float velocity = 0.8f) {
    opk::Event event;
    event.type = opk::EventType::NoteOn;
    event.note = static_cast<std::int16_t>(note);
    event.value = velocity;
    return event;
}

opk::Event noteOff(int note) {
    opk::Event event;
    event.type = opk::EventType::NoteOff;
    event.note = static_cast<std::int16_t>(note);
    return event;
}

opk::Event cc(int number, int value) {
    opk::Event event;
    event.type = opk::EventType::Midi;
    event.midi = {static_cast<std::uint8_t>(0xB0), static_cast<std::uint8_t>(number),
                  static_cast<std::uint8_t>(value)};
    return event;
}

void setParam(Overlay80Plugin& plugin, const char* id, float value) {
    const opk::ParamIndex index = plugin.params().find(id);
    REQUIRE(index != opk::kInvalidParam);
    plugin.paramChanged(index, value);
}

float getParam(Overlay80Plugin& plugin, const char* id) {
    const opk::ParamIndex index = plugin.params().find(id);
    REQUIRE(index != opk::kInvalidParam);
    return plugin.paramValue(index);
}

// Normalised autocorrelation pitch estimate on the steady part of the signal.
double estimateFrequency(const std::vector<float>& data, double sampleRate, double minHz = 50.0,
                         double maxHz = 1000.0) {
    const int minLag = static_cast<int>(sampleRate / maxHz);
    const int maxLag = static_cast<int>(sampleRate / minHz);
    const int start = static_cast<int>(data.size() / 4);
    const int n = static_cast<int>(data.size()) - start - maxLag;
    if (n <= 0) return 0.0;

    double best = 0.0;
    int bestLag = 0;
    for (int lag = minLag; lag <= maxLag; ++lag) {
        double sum = 0.0, e1 = 0.0, e2 = 0.0;
        for (int i = 0; i < n; ++i) {
            const double a = data[static_cast<std::size_t>(start + i)];
            const double b = data[static_cast<std::size_t>(start + i + lag)];
            sum += a * b;
            e1 += a * a;
            e2 += b * b;
        }
        const double norm = sum / std::sqrt(e1 * e2 + 1.0e-12);
        if (norm > best) {
            best = norm;
            bestLag = lag;
        }
    }
    return bestLag > 0 ? sampleRate / bestLag : 0.0;
}

} // namespace

// ---------------------------------------------------------------------------
// Plugin contract
// ---------------------------------------------------------------------------

TEST_CASE("overlay-80 identity and instrument flag", "[overlay-80]") {
    const auto plugin = makePlugin();
    CHECK(plugin->info().name == "Overlay 80");
    CHECK(plugin->info().vendor == "Overlay");
    CHECK(plugin->info().isInstrument);
    CHECK(plugin->info().uniqueId == opk::generated::kPluginUniqueId);
}

TEST_CASE("overlay-80 registers the full parameter surface", "[overlay-80][params]") {
    const auto plugin = makePlugin();
    CHECK(plugin->params().size() == 374);

    std::vector<std::string_view> ids;
    for (int i = 0; i < plugin->params().size(); ++i) {
        const auto& info = plugin->params().info(i);
        CHECK(!info.id.empty());
        CHECK(info.min < info.max);
        CHECK(info.defaultValue >= info.min);
        CHECK(info.defaultValue <= info.max);
        CHECK(info.id.find_first_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ") == std::string_view::npos);
        ids.push_back(info.id);
    }
    std::sort(ids.begin(), ids.end());
    CHECK(std::adjacent_find(ids.begin(), ids.end()) == ids.end());

    // Documented defaults and ranges from the source layout.
    CHECK(getParam(*plugin, "master.volume") == Catch::Approx(78.0f));
    CHECK(getParam(*plugin, "morph.x") == Catch::Approx(50.0f));
    CHECK(getParam(*plugin, "macro.macro1") == Catch::Approx(0.0f));
    CHECK(getParam(*plugin, "synth.a.octave") == Catch::Approx(0.0f));
    CHECK(getParam(*plugin, "synth.d.keylow") == Catch::Approx(24.0f));
    CHECK(getParam(*plugin, "synth.d.keyhigh") == Catch::Approx(108.0f));
    CHECK(getParam(*plugin, "synth.b.keytrack") == Catch::Approx(50.0f));
    CHECK(getParam(*plugin, "synth.b.veltocutoff") == Catch::Approx(30.0f));
    CHECK(getParam(*plugin, "synth.b.enabled") == Catch::Approx(1.0f));
    CHECK(getParam(*plugin, "fx.compressor.mix") == Catch::Approx(100.0f));

    const auto& octave = plugin->params().info(plugin->params().find("synth.a.octave"));
    CHECK(octave.min == -2.0f);
    CHECK(octave.max == 2.0f);

    const auto& reverbMode = plugin->params().info(plugin->params().find("fx.reverb.mode"));
    CHECK(reverbMode.max == 2.0f);
}

TEST_CASE("overlay-80 renders finite audible audio for a held note", "[overlay-80]") {
    Harness h;
    h.prepare();
    const auto result = h.render(8, {noteOn(60)});
    CHECK(result.finite);
    CHECK(result.peak > 1.0e-4f);
    CHECK(result.peak < 32.0f);
}

TEST_CASE("overlay-80 every layer renders on its own", "[overlay-80]") {
    const char* const letters[] = {"a", "b", "c", "d"};

    for (const char* letter : letters) {
        Harness h;
        h.prepare();
        for (const char* other : letters)
            setParam(*h.plugin, (std::string("synth.") + other + ".enabled").c_str(),
                     std::strcmp(other, letter) == 0 ? 1.0f : 0.0f);
        // Keep every layer's morph weight at its corner so the soloed layer is
        // not attenuated by the bilinear morph.
        setParam(*h.plugin, "morph.x", letter[0] == 'b' || letter[0] == 'd' ? 100.0f : 0.0f);
        setParam(*h.plugin, "morph.y", letter[0] == 'c' || letter[0] == 'd' ? 100.0f : 0.0f);
        // The granular layer is sparse at its default density; open it up so a
        // short render contains grains.
        if (letter[0] == 'd') setParam(*h.plugin, "synth.d.suborindex", 100.0f);

        const auto result = h.render(6, {noteOn(60)});
        INFO("layer " << letter << " active " << h.plugin->getActiveVoiceCount()
                      << " peak " << result.peak);
        CHECK(result.finite);
        CHECK(result.peak > 1.0e-5f);
    }
}

TEST_CASE("overlay-80 render is deterministic", "[overlay-80][determinism]") {
    Harness a;
    Harness b;
    a.prepare();
    b.prepare();
    CHECK(a.render(8, {noteOn(60)}).hash == b.render(8, {noteOn(60)}).hash);
}


TEST_CASE("overlay-80 extreme parameter values stay finite", "[overlay-80][extremes]") {
    Harness h;
    h.prepare();

    for (int i = 0; i < Overlay80Plugin::kNumParams; ++i)
        h.plugin->paramChanged(i, h.plugin->params().info(i).max);

    auto high = h.render(4, {noteOn(60), noteOn(64), noteOn(67)});
    CHECK(high.finite);
    CHECK(high.peak < 1.0e5f); // the full parameter set at maximum is an extreme gain-stacked case

    for (int i = 0; i < Overlay80Plugin::kNumParams; ++i)
        h.plugin->paramChanged(i, h.plugin->params().info(i).min);

    auto low = h.render(4);
    CHECK(low.finite);
    CHECK(low.peak < 1.0e5f);
}

TEST_CASE("overlay-80 state round-trips parameters", "[overlay-80][state]") {
    auto source = makePlugin();
    source->paramChanged(source->params().find("synth.a.cutoff"), 55.0f);
    source->paramChanged(source->params().find("fx.delay.mix"), 33.0f);
    source->paramChanged(source->params().find("master.volume"), 40.0f);

    std::vector<std::byte> buffer(1 << 18);
    opk::StateWriter writer(buffer);
    source->saveState(writer);
    REQUIRE(writer.finalize());

    opk::StateReader reader(std::span<const std::byte>(buffer.data(), writer.bytesWritten()));
    REQUIRE(reader.ok());

    auto destination = makePlugin();
    REQUIRE(destination->loadState(reader));

    for (int i = 0; i < Overlay80Plugin::kNumParams; ++i) {
        INFO("parameter " << i);
        CHECK(destination->paramValue(i) == Catch::Approx(source->paramValue(i)).margin(1.0e-3f));
    }
}

TEST_CASE("overlay-80 state refuses a newer schema version", "[overlay-80][state]") {
    std::vector<std::byte> buffer(1024);
    opk::StateWriter writer(buffer);
    writer.writeU32(99); // future schema
    REQUIRE(writer.finalize());

    opk::StateReader reader(std::span<const std::byte>(buffer.data(), writer.bytesWritten()));
    REQUIRE(reader.ok());

    auto plugin = makePlugin();
    CHECK_FALSE(plugin->loadState(reader));
}

TEST_CASE("overlay-80 non-parameter state round-trips", "[overlay-80][state]") {
    auto source = makePlugin();
    source->prepare(opk::PrepareContext{kSampleRate, kBlockSize});

    // CUSTOM arp pattern + modulation routing + automation lane through the
    // UI actions the surface uses.
    source->uiAction("setArpStep", "A,3,1,5,0");
    source->uiAction("setArpStep", "A,4,0,-2,1");
    source->uiAction("upsertRouting", "mod-1|LFO1|synth.a.cutoff|42|1");
    source->uiAction("upsertLane", "lane-1|fx.delay.mix|1|2|10,20,30,40,50,60,70,80,90,100,5,15,25,35,45,55");

    std::vector<std::byte> buffer(1 << 18);
    opk::StateWriter writer(buffer);
    source->saveState(writer);
    REQUIRE(writer.finalize());

    opk::StateReader reader(std::span<const std::byte>(buffer.data(), writer.bytesWritten()));
    REQUIRE(reader.ok());

    auto destination = makePlugin();
    REQUIRE(destination->loadState(reader));

    CHECK(destination->getModulationEngine().getRoutingsCopy().size() == 1);
    CHECK(destination->getModulationEngine().getLanesCopy().size() == 1);
    CHECK(destination->getModulationEngine().getRoutingsCopy()[0].targetParamKey == "synth.a.cutoff");
    CHECK(destination->getModulationEngine().getLanesCopy()[0].steps[10] == Catch::Approx(5.0f));

    const std::string json = destination->uiStateJson();
    CHECK(json.find("\"semitone\":5") != std::string::npos);
    CHECK(json.find("\"semitone\":-2") != std::string::npos);
}

TEST_CASE("overlay-80 MIDI pitch bend and aftertouch are handled", "[overlay-80][midi]") {
    Harness a;
    Harness b;
    a.prepare();
    b.prepare();

    const auto bend = [](int wheel) {
        opk::Event event;
        event.type = opk::EventType::Midi;
        event.midi = {static_cast<std::uint8_t>(0xE0), static_cast<std::uint8_t>(wheel & 0x7f),
                      static_cast<std::uint8_t>((wheel >> 7) & 0x7f)};
        return event;
    };

    const auto plain = a.render(4, {noteOn(60)});
    const auto bent = b.render(4, {noteOn(60), bend(12000)});
    CHECK(bent.finite);
    CHECK(bent.hash != plain.hash);

    // Poly and channel pressure must not destabilise the CS-80 voices.
    Harness c;
    c.prepare();
    opk::Event polyPressure;
    polyPressure.type = opk::EventType::Midi;
    polyPressure.midi = {0xA0, 60, 100};
    opk::Event channelPressure;
    channelPressure.type = opk::EventType::Midi;
    channelPressure.midi = {0xD0, 90, 0};
    const auto pressed = c.render(4, {noteOn(60), polyPressure, channelPressure});
    CHECK(pressed.finite);
}

TEST_CASE("overlay-80 MIDI note, sustain pedal and all-notes-off", "[overlay-80][midi]") {
    Harness h;
    h.prepare();

    // Short releases so the voice count actually reaches zero in the test.
    for (const char* layer : {"a", "b", "c", "d"})
        setParam(*h.plugin, (std::string("synth.") + layer + ".release").c_str(), 0.0f);

    h.render(2, {noteOn(60)});
    CHECK(h.plugin->getActiveVoiceCount() > 0);

    // Pedal down, key up: the voice is held.
    h.render(2, {cc(64, 127), noteOff(60)});
    CHECK(h.plugin->getActiveVoiceCount() > 0);

    // Pedal up: the held voice releases (the default release is ~1.6 s).
    h.render(400, {cc(64, 0)});
    CHECK(h.plugin->getActiveVoiceCount() == 0);

    h.render(2, {noteOn(64)});
    CHECK(h.plugin->getActiveVoiceCount() > 0);
    h.render(400, {cc(123, 0)});
    CHECK(h.plugin->getActiveVoiceCount() == 0);
}


TEST_CASE("overlay-80 unison stacks three CS-80 voices", "[overlay-80]") {
    Harness poly;
    poly.prepare();
    poly.render(2, {noteOn(60)});
    const int polyVoices = poly.plugin->getActiveVoiceCount();

    Harness unison;
    unison.prepare();
    setParam(*unison.plugin, "master.voicemode", 2.0f);
    unison.render(2, {noteOn(60)});

    // One voice per layer, plus two extra CS-80 voices in the stack.
    CHECK(unison.plugin->getActiveVoiceCount() == polyVoices + 2);
}

TEST_CASE("overlay-80 mono host bus folds stereo", "[overlay-80][mono]") {
    auto plugin = makePlugin();
    plugin->prepare(opk::PrepareContext{kSampleRate, kBlockSize});

    std::vector<float> mono(kBlockSize, 0.0f);
    float* channels[1] = {mono.data()};
    opk::ProcessContext context;
    context.sampleRate = kSampleRate;
    context.maxBlockSize = kBlockSize;

    const opk::Event event = noteOn(60);
    plugin->process(context, opk::AudioBlock{channels, 1, kBlockSize},
                    std::span<const opk::Event>(&event, 1));

    bool finite = true;
    float peak = 0.0f;
    for (const float sample : mono) {
        finite = finite && std::isfinite(sample);
        peak = std::max(peak, std::fabs(sample));
    }
    CHECK(finite);
    CHECK(peak > 1.0e-5f);
}

TEST_CASE("overlay-80 reports a stable latency", "[overlay-80][latency]") {
    Harness h;
    h.prepare();
    const int latency = h.plugin->latencySamples();
    CHECK(latency >= 0);
    CHECK(latency < 256);
    CHECK(h.plugin->latencySamples() == latency);
}

// ---------------------------------------------------------------------------
// Arpeggiator (ported from Tests/ArpTests.cpp)
// ---------------------------------------------------------------------------

namespace {

struct ArpEvent {
    int note = 0;
    bool on = false;
};

std::vector<ArpEvent> runArp(const overlay80::arp::ArpConfig& cfg, int numSamples, double bpm,
                             const std::vector<int>& notes) {
    overlay80::arp::ArpEngine arp;
    arp.prepare(48000.0);
    arp.setConfig(cfg);
    for (const auto note : notes) arp.noteOn(note, 0.8f);

    std::vector<ArpEvent> events;
    arp.process(numSamples, bpm, [&](int note, float) { events.push_back({note, true}); },
                [&](int note) { events.push_back({note, false}); });
    return events;
}

std::vector<int> arpNoteOns(const std::vector<ArpEvent>& events) {
    std::vector<int> out;
    for (const auto& event : events)
        if (event.on) out.push_back(event.note);
    return out;
}

} // namespace

TEST_CASE("arp UP cycles through held notes", "[arp]") {
    overlay80::arp::ArpConfig cfg;
    cfg.enabled = true;
    cfg.mode = overlay80::arp::ArpMode::Up;
    cfg.rateDivIndex = 3;
    cfg.gate = 50.0f;

    const auto ons = arpNoteOns(runArp(cfg, 48000, 120.0, {60, 64, 67}));
    REQUIRE(ons.size() >= 6);
    const int expected[] = {60, 64, 67, 60, 64, 67};
    for (int i = 0; i < 6; ++i) CHECK(ons[static_cast<std::size_t>(i)] == expected[i]);
}

TEST_CASE("arp rate division changes the trigger rate", "[arp]") {
    overlay80::arp::ArpConfig cfg;
    cfg.enabled = true;
    cfg.gate = 50.0f;

    cfg.rateDivIndex = 0;
    const auto quarter = arpNoteOns(runArp(cfg, 48000, 120.0, {60})).size();
    cfg.rateDivIndex = 3;
    const auto sixteenth = arpNoteOns(runArp(cfg, 48000, 120.0, {60})).size();

    CHECK(quarter >= 1);
    CHECK(sixteenth >= quarter * 3);
}

TEST_CASE("arp octave range expands the pattern", "[arp]") {
    overlay80::arp::ArpConfig cfg;
    cfg.enabled = true;
    cfg.mode = overlay80::arp::ArpMode::Up;
    cfg.rateDivIndex = 3;
    cfg.octaves = 2;

    const auto ons = arpNoteOns(runArp(cfg, 48000, 120.0, {60, 64, 67}));
    REQUIRE(ons.size() >= 6);
    const int expected[] = {60, 64, 67, 72, 76, 79};
    for (int i = 0; i < 6; ++i) CHECK(ons[static_cast<std::size_t>(i)] == expected[i]);
}

TEST_CASE("arp chord mode fires every held note", "[arp]") {
    overlay80::arp::ArpConfig cfg;
    cfg.enabled = true;
    cfg.mode = overlay80::arp::ArpMode::Chord;
    cfg.rateDivIndex = 3;

    const auto ons = arpNoteOns(runArp(cfg, 12000, 120.0, {60, 64, 67}));
    REQUIRE(ons.size() >= 3);
    CHECK(ons[0] == 60);
    CHECK(ons[1] == 64);
    CHECK(ons[2] == 67);
}

TEST_CASE("arp custom pattern reads step activity and semitones", "[arp]") {
    overlay80::arp::ArpConfig cfg;
    cfg.enabled = true;
    cfg.mode = overlay80::arp::ArpMode::Custom;
    cfg.rateDivIndex = 3;
    cfg.gate = 50.0f;
    cfg.stepCount = 4;
    for (auto& step : cfg.steps) {
        step.active = true;
        step.semitone = 0;
        step.accent = false;
    }
    cfg.steps[1].active = false;
    cfg.steps[2].semitone = 7;

    const auto ons = arpNoteOns(runArp(cfg, 48000, 120.0, {60}));
    REQUIRE(ons.size() >= 3);
    CHECK(ons[0] == 60);
    CHECK(ons[1] == 67);
    CHECK(ons[2] == 60);
}

TEST_CASE("arp gate closes each step before the next", "[arp]") {
    overlay80::arp::ArpConfig cfg;
    cfg.enabled = true;
    cfg.rateDivIndex = 3;
    cfg.gate = 25.0f;

    const auto events = runArp(cfg, 24000, 120.0, {60});
    int ons = 0, offs = 0, firstOn = -1, firstOff = -1, secondOn = -1;
    for (int i = 0; i < static_cast<int>(events.size()); ++i) {
        if (events[static_cast<std::size_t>(i)].on) {
            ++ons;
            if (firstOn < 0) firstOn = i;
            else if (secondOn < 0) secondOn = i;
        } else {
            ++offs;
            if (firstOff < 0) firstOff = i;
        }
    }
    CHECK(ons >= 2);
    CHECK(offs >= 1);
    CHECK(firstOn >= 0);
    CHECK(firstOff > firstOn);
    CHECK(secondOn > firstOff);
}

TEST_CASE("arp note off removes a held note", "[arp]") {
    overlay80::arp::ArpEngine arp;
    arp.prepare(48000.0);
    overlay80::arp::ArpConfig cfg;
    cfg.enabled = true;
    cfg.mode = overlay80::arp::ArpMode::Up;
    cfg.rateDivIndex = 3;
    cfg.gate = 50.0f;
    arp.setConfig(cfg);
    arp.noteOn(60, 0.8f);
    arp.noteOn(64, 0.8f);
    arp.noteOff(60);

    std::vector<int> ons;
    arp.process(24000, 120.0, [&](int note, float) { ons.push_back(note); }, [](int) {});
    REQUIRE(!ons.empty());
    for (const auto note : ons) CHECK(note == 64);
}

TEST_CASE("arp disabled passes no events", "[arp]") {
    overlay80::arp::ArpConfig cfg;
    cfg.enabled = false;
    CHECK(arpNoteOns(runArp(cfg, 48000, 120.0, {60, 64})).empty());
}

TEST_CASE("arp DOWN plays held notes in reverse", "[arp]") {
    overlay80::arp::ArpConfig cfg;
    cfg.enabled = true;
    cfg.mode = overlay80::arp::ArpMode::Down;
    cfg.rateDivIndex = 3;

    const auto ons = arpNoteOns(runArp(cfg, 48000, 120.0, {60, 64, 67}));
    REQUIRE(ons.size() >= 3);
    CHECK(ons[0] == 67);
    CHECK(ons[1] == 64);
    CHECK(ons[2] == 60);
}

TEST_CASE("arp UP/DOWN ping-pongs without repeating endpoints", "[arp]") {
    overlay80::arp::ArpConfig cfg;
    cfg.enabled = true;
    cfg.mode = overlay80::arp::ArpMode::UpDown;
    cfg.rateDivIndex = 3;

    const auto ons = arpNoteOns(runArp(cfg, 48000, 120.0, {60, 64, 67}));
    REQUIRE(ons.size() >= 6);
    const int expected[] = {60, 64, 67, 64, 60, 64};
    for (int i = 0; i < 6; ++i) CHECK(ons[static_cast<std::size_t>(i)] == expected[i]);
}

TEST_CASE("arp RANDOM only plays held notes and is deterministic", "[arp]") {
    overlay80::arp::ArpConfig cfg;
    cfg.enabled = true;
    cfg.mode = overlay80::arp::ArpMode::Random;
    cfg.rateDivIndex = 3;

    const auto first = arpNoteOns(runArp(cfg, 48000, 120.0, {60, 64, 67}));
    const auto second = arpNoteOns(runArp(cfg, 48000, 120.0, {60, 64, 67}));
    REQUIRE(!first.empty());
    CHECK(first == second);
    for (const auto note : first) CHECK((note == 60 || note == 64 || note == 67));
}

TEST_CASE("arp held and active counts track the engine", "[arp]") {
    overlay80::arp::ArpEngine arp;
    arp.prepare(48000.0);
    overlay80::arp::ArpConfig cfg;
    cfg.enabled = true;
    cfg.mode = overlay80::arp::ArpMode::Chord;
    cfg.rateDivIndex = 3;
    arp.setConfig(cfg);

    arp.noteOn(60, 0.8f);
    arp.noteOn(64, 0.5f);
    arp.noteOn(60, 0.9f);
    CHECK(arp.getHeldNoteCount() == 2);
    arp.process(100, 120.0, [](int, float) {}, [](int) {});
    CHECK(arp.getActiveNoteCount() == 2);
    arp.noteOff(60);
    CHECK(arp.getHeldNoteCount() == 1);
    arp.allNotesOff();
    CHECK(arp.getHeldNoteCount() == 0);
}

// ---------------------------------------------------------------------------
// CS-80 voice (ported from Tests/Cs80VoiceTests.cpp)
// ---------------------------------------------------------------------------

namespace {

double inharmonicDb(const juce::AudioBuffer<float>& buffer, double sampleRate, double f0) {
    constexpr int order = 16;
    constexpr int fftSize = 1 << order;
    const int start = static_cast<int>(sampleRate * 0.5);

    std::vector<float> data(static_cast<std::size_t>(fftSize) * 2, 0.0f);
    for (int i = 0; i < fftSize; ++i) {
        const float window =
            0.5f - 0.5f * std::cos(juce::MathConstants<float>::twoPi * static_cast<float>(i) /
                                  static_cast<float>(fftSize - 1));
        data[static_cast<std::size_t>(i)] = buffer.getSample(0, start + i) * window;
    }

    juce::dsp::FFT fft(order);
    fft.performFrequencyOnlyForwardTransform(data.data());

    const double binHz = sampleRate / static_cast<double>(fftSize);
    double total = 0.0, harmonic = 0.0;
    for (int bin = 1; bin < fftSize / 2; ++bin) {
        const double hz = static_cast<double>(bin) * binHz;
        if (hz < 20.0 || hz > 20000.0) continue;
        const double power = static_cast<double>(data[static_cast<std::size_t>(bin)]) *
                             static_cast<double>(data[static_cast<std::size_t>(bin)]);
        total += power;
        const double width = juce::jmax(8.0 * binHz, 0.005 * hz);
        const double nearest = std::round(hz / f0) * f0;
        if (std::abs(hz - nearest) <= width) harmonic += power;
    }
    return 10.0 * std::log10(juce::jmax(1.0e-30, (total - harmonic)) / juce::jmax(1.0e-30, total));
}

} // namespace

TEST_CASE("cs80 voice renders finite audio and releases to idle", "[cs80]") {
    overlay80::dsp::Cs80Voice voice;
    voice.prepare(48000.0);
    voice.noteOn(60, 0.8f);

    overlay80::dsp::Cs80VoiceParams params;
    params.ampAttack = 0.001f;
    params.ampDecay = 0.01f;
    params.ampSustain = 0.5f;
    params.ampRelease = 0.001f;
    params.filterAttack = 0.001f;
    params.filterDecay = 0.01f;
    params.filterRelease = 0.001f;

    juce::AudioBuffer<float> buffer(2, 512);
    bool allFinite = true;
    for (int block = 0; block < 16; ++block) {
        buffer.clear();
        voice.render(buffer, 0, buffer.getNumSamples(), params);
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < buffer.getNumSamples(); ++i)
                allFinite = allFinite && std::isfinite(buffer.getSample(ch, i));
        CHECK(buffer.getMagnitude(0, buffer.getNumSamples()) < 10.0f);
    }
    CHECK(allFinite);
    CHECK(voice.isActive());

    voice.noteOff();
    for (int block = 0; block < 64 && voice.isActive(); ++block) {
        buffer.clear();
        voice.render(buffer, 0, buffer.getNumSamples(), params);
    }
    CHECK_FALSE(voice.isActive());
}

TEST_CASE("cs80 voice clamps pressure and stays stable", "[cs80]") {
    overlay80::dsp::Cs80Voice voice;
    voice.prepare(44100.0);
    voice.noteOn(72, 1.0f);
    voice.setPressure(2.0f);

    overlay80::dsp::Cs80VoiceParams params;
    params.pressureToFilter = 1.0f;

    juce::AudioBuffer<float> buffer(2, 256);
    buffer.clear();
    voice.render(buffer, 0, buffer.getNumSamples(), params);
    CHECK(buffer.getMagnitude(0, buffer.getNumSamples()) < 10.0f);
}

TEST_CASE("cs80 max drive at C6 keeps aliasing low", "[cs80]") {
    const auto renderDrive = [](float drive, int shape = 0) {
        overlay80::dsp::Cs80Voice voice;
        voice.prepare(48000.0);
        voice.noteOn(84, 1.0f);

        overlay80::dsp::Cs80VoiceParams params;
        params.sawLevel = shape == 0 ? 0.7f : 0.0f;
        params.pulseLevel = shape == 0 ? 0.3f : 0.0f;
        params.sineLevel = shape == 1 ? 1.0f : 0.0f;
        params.pulseWidth = 0.5f;
        params.pwmDepth = 0.0f;
        params.ringModAmount = 0.0f;
        params.drive = drive;
        params.hpCutoffHz = 20.0f;
        params.lpCutoffHz = 18000.0f;
        params.resonance = 0.0f;
        params.filterEnvOctaves = 0.0f;
        params.keyTrack = 0.0f;
        params.ampAttack = 0.001f;
        params.ampDecay = 0.001f;
        params.ampSustain = 1.0f;
        params.filterAttack = 0.001f;
        params.filterDecay = 0.001f;
        params.velocityToAmp = 0.0f;
        params.velocityToFilter = 0.0f;
        params.level = 1.0f;

        constexpr int total = 96000;
        juce::AudioBuffer<float> out(1, total);
        out.clear();
        juce::AudioBuffer<float> block(1, 512);

        for (int done = 0; done < total; done += block.getNumSamples()) {
            const int n = juce::jmin(block.getNumSamples(), total - done);
            block.clear();
            voice.render(block, 0, n, params);
            out.copyFrom(0, done, block, 0, 0, n);
        }
        return inharmonicDb(out, 48000.0, 1046.502);
    };

    const double clean = renderDrive(1.0f);
    const double driven = renderDrive(9.0f);
    const double sine = renderDrive(1.0f, 1);
    INFO("inharmonic energy clean " << clean << " dB, driven " << driven << " dB, sine " << sine << " dB");
    CHECK(sine < -20.0);
    CHECK(clean < -20.0);
    CHECK(driven < -20.0);
}

// ---------------------------------------------------------------------------
// Wavetable engine (ported from Tests/WavetableTests.cpp)
// ---------------------------------------------------------------------------

TEST_CASE("wavetable mips are band-limited and level-matched", "[wavetable]") {
    overlay80::wt::Wavetable table;
    std::vector<overlay80::wt::FrameHarmonics> frames(1);
    for (int n = 1; n <= 400; ++n)
        frames[0].push_back({n, 1.0f / static_cast<float>(n), 0.0f});

    table.fromHarmonics(frames, 2048, 11);
    REQUIRE(table.getNumMips() == 11);
    for (int m = 1; m < table.getNumMips(); ++m)
        CHECK(table.getHarmonicLimit(m) <= table.getHarmonicLimit(m - 1));
    CHECK(table.getHarmonicLimit(0) > table.getHarmonicLimit(10));

    // The fundamental keeps the same amplitude in every mip.
    const float base = table.getSample(0, 0, 0.25f);
    const float mip8 = table.getSample(0, 8, 0.25f);
    CHECK(std::abs(std::abs(mip8) - std::abs(base)) < 0.35f * std::abs(base) + 0.02f);
}

TEST_CASE("wavetable phase wraps across the table boundary", "[wavetable]") {
    overlay80::wt::Wavetable table;
    std::vector<overlay80::wt::FrameHarmonics> frames(1);
    frames[0].push_back({1, 1.0f, 0.0f});
    table.fromHarmonics(frames, 2048, 4);

    const float nearEnd = table.getSample(0, 0, 0.999f);
    const float wrapped = table.getSample(0, 0, -0.001f);
    CHECK(std::isfinite(nearEnd));
    CHECK(std::isfinite(wrapped));
    CHECK(std::abs(nearEnd - wrapped) < 0.05f);
}

TEST_CASE("wavetable empty tables answer safely", "[wavetable]") {
    overlay80::wt::Wavetable table;
    CHECK(table.isEmpty());
    CHECK(table.getSample(0, 0, 0.5f) == 0.0f);
    CHECK(table.getSampleLinear(0, 1, 0.5f, 0, 0.5f) == 0.0f);
}

TEST_CASE("wavetable fromFrames resamples single-cycle data", "[wavetable]") {
    std::vector<float> square(128, 0.0f);
    for (int i = 0; i < 128; ++i) square[static_cast<std::size_t>(i)] = i < 64 ? 1.0f : -1.0f;

    overlay80::wt::Wavetable table;
    table.fromFrames({square}, 2048, 8);
    REQUIRE(table.getNumFrames() == 1);

    // Odd harmonics of a square: 1st dominates, 2nd is ~absent.
    const float f0 = std::abs(table.getSample(0, 0, 0.25f));
    const float f2 = std::abs(table.getSample(0, 0, 0.125f));
    CHECK(f0 > 0.0f);
    CHECK(f2 <= f0);
}



TEST_CASE("wavetable quantise guards degenerate bit depths", "[wavetable]") {
    std::vector<float> samples{0.1f, -0.37f, 0.9f, -1.0f};
    const auto copy = samples;

    overlay80::wt::quantizeToBits(samples, 1); // no usable signed grid
    CHECK(samples == copy);

    overlay80::wt::quantizeToBits(samples, 24);
    CHECK(samples == copy);

    overlay80::wt::quantizeToBits(samples, 8);
    for (const float sample : samples) {
        CHECK(sample >= -1.0f);
        CHECK(sample <= 1.0f);
    }
}

TEST_CASE("wavetable voice cutoff does not depend on the host block size", "[wavetable-voice]") {
    overlay80::wt::WavetableBank bank;
    bank.build();

    const auto render = [&bank](int blockSize) {
        overlay80::wt::WavetableVoice voice;
        voice.prepare(kSampleRate, 512);
        voice.setTable(&bank.get(overlay80::wt::WavetableBankId::Formant));
        voice.noteOn(60, 1.0f);

        overlay80::wt::WavetableVoiceParams params;
        params.cutoff = 45.0f;
        params.resonance = 60.0f;
        params.envAmount = 80.0f;
        params.attack = 30.0f;

        std::vector<float> all;
        juce::AudioBuffer<float> buffer(1, blockSize);
        for (int done = 0; done < 1024; done += blockSize) {
            buffer.clear();
            voice.render(buffer, 0, blockSize, params);
            for (int i = 0; i < blockSize; ++i) all.push_back(buffer.getSample(0, i));
        }
        return all;
    };

    const auto fine = render(64);
    const auto coarse = render(512);
    REQUIRE(fine.size() == coarse.size());
    double worst = 0.0;
    for (std::size_t i = 0; i < fine.size(); ++i)
        worst = std::max(worst, (double) std::abs(fine[i] - coarse[i]));
    CHECK(worst < 1.0e-4);
}

TEST_CASE("wavetable bank exposes four ROMs", "[wavetable]") {
    overlay80::wt::WavetableBank bank;
    CHECK_FALSE(bank.isBuilt());
    bank.build();
    CHECK(bank.isBuilt());
    for (const auto id : {overlay80::wt::WavetableBankId::Analog,
                          overlay80::wt::WavetableBankId::Formant,
                          overlay80::wt::WavetableBankId::Glass,
                          overlay80::wt::WavetableBankId::Digital}) {
        const auto& table = bank.get(id);
        CHECK(table.getNumFrames() == 64);
        CHECK_FALSE(table.isEmpty());
    }
}

TEST_CASE("wavetable oscillator mip selection follows the pitch", "[wavetable]") {
    overlay80::wt::WavetableBank bank;
    bank.build();

    overlay80::wt::WavetableOscillator osc;
    osc.prepare(48000.0);
    osc.setTable(&bank.get(overlay80::wt::WavetableBankId::Analog));

    osc.setFrequency(110.0f);
    const int lowMip = osc.getCurrentMip();
    osc.setFrequency(8000.0f);
    const int highMip = osc.getCurrentMip();
    CHECK(highMip >= lowMip);

    bool finite = true;
    for (int i = 0; i < 2048; ++i) finite = finite && std::isfinite(osc.getNextSample());
    CHECK(finite);
}

// ---------------------------------------------------------------------------
// Wavetable voice
// ---------------------------------------------------------------------------

TEST_CASE("wavetable voice produces audio and releases", "[wavetable-voice]") {
    overlay80::wt::WavetableBank bank;
    bank.build();

    overlay80::wt::WavetableVoice voice;
    voice.prepare(kSampleRate, kBlockSize);
    voice.setTable(&bank.get(overlay80::wt::WavetableBankId::Glass));
    voice.noteOn(60, 0.9f);
    CHECK(voice.isActive());

    overlay80::wt::WavetableVoiceParams params;
    params.attack = 1.0f;
    params.release = 1.0f;

    juce::AudioBuffer<float> buffer(2, kBlockSize);
    float peak = 0.0f;
    for (int block = 0; block < 8; ++block) {
        buffer.clear();
        voice.render(buffer, 0, kBlockSize, params);
        peak = std::max(peak, buffer.getMagnitude(0, kBlockSize));
        for (int i = 0; i < kBlockSize; ++i) CHECK(std::isfinite(buffer.getSample(0, i)));
    }
    CHECK(peak > 1.0e-5f);

    voice.noteOff();
    for (int block = 0; block < 200 && voice.isActive(); ++block) {
        buffer.clear();
        voice.render(buffer, 0, kBlockSize, params);
    }
    CHECK_FALSE(voice.isActive());
}

TEST_CASE("wavetable oscillator octave doubles the increment", "[wavetable]") {
    overlay80::wt::WavetableOscillator osc;
    osc.prepare(48000.0);
    osc.setFrequency(440.0f);
    const double base = osc.getPhaseIncrement();
    osc.setFrequency(880.0f);
    CHECK(osc.getPhaseIncrement() == Catch::Approx(base * 2.0));
}

TEST_CASE("wavetable voice octave changes the rendered output", "[wavetable-voice]") {
    overlay80::wt::WavetableBank bank;
    bank.build();

    const auto renderHash = [&bank](float octave) {
        overlay80::wt::WavetableVoice voice;
        voice.prepare(kSampleRate, kBlockSize);
        voice.setTable(&bank.get(overlay80::wt::WavetableBankId::Analog));
        voice.noteOn(60, 1.0f);

        overlay80::wt::WavetableVoiceParams params;
        params.octave = octave;
        params.filterType = 1;
        params.cutoff = 100.0f;
        params.attack = 1.0f;

        std::uint64_t hash = 1469598103934665603ull;
        juce::AudioBuffer<float> buffer(1, kBlockSize);
        for (int block = 0; block < 4; ++block) {
            buffer.clear();
            voice.render(buffer, 0, kBlockSize, params);
            for (int i = 0; i < kBlockSize; ++i) hash = hashFloat(hash, buffer.getSample(0, i));
        }
        return hash;
    };

    // The exact 2x frequency law is asserted on the oscillator increment; a
    // rich wavetable defeats naive pitch estimation, so the voice checks that
    // the octave parameter actually reaches the oscillator.
    CHECK(renderHash(0.0f) != renderHash(1.0f));
}

TEST_CASE("wavetable voice filter type changes the output", "[wavetable-voice]") {
    overlay80::wt::WavetableBank bank;
    bank.build();

    const auto renderType = [&bank](int type) {
        overlay80::wt::WavetableVoice voice;
        voice.prepare(kSampleRate, kBlockSize);
        voice.setTable(&bank.get(overlay80::wt::WavetableBankId::Glass));
        voice.noteOn(48, 1.0f);

        overlay80::wt::WavetableVoiceParams params;
        params.filterType = type;
        params.cutoff = 35.0f;
        params.resonance = 70.0f;
        params.attack = 1.0f;

        juce::AudioBuffer<float> buffer(1, kBlockSize);
        buffer.clear();
        voice.render(buffer, 0, kBlockSize, params);
        double energy = 0.0;
        for (int i = 0; i < kBlockSize; ++i) energy += std::abs(buffer.getSample(0, i));
        return energy;
    };

    const double lowPass = renderType(0);
    const double highPass = renderType(3);
    CHECK(lowPass > 0.0);
    CHECK(highPass > 0.0);
    CHECK(std::abs(lowPass - highPass) > 1.0e-3);
}

// ---------------------------------------------------------------------------
// String model / ensemble
// ---------------------------------------------------------------------------

TEST_CASE("string model tunes to the requested pitch", "[string]") {
    overlay80::stringmodel::StringModel model;
    model.prepare(kSampleRate);
    model.setFrequency(220.0f);
    model.pluck(0.9f);

    std::vector<float> out(48000);
    model.render(out.data(), static_cast<int>(out.size()));

    const double hz = estimateFrequency(out, kSampleRate);
    INFO("estimated " << hz << " Hz");
    CHECK(hz == Catch::Approx(220.0).epsilon(0.08));
}

TEST_CASE("string model higher decay keeps more energy", "[string]") {
    const auto energyAfter = [](float decay) {
        overlay80::stringmodel::StringModel model;
        model.prepare(kSampleRate);
        model.setFrequency(220.0f);
        model.setDecay(decay);
        model.pluck(0.9f);

        std::vector<float> out(96000);
        model.render(out.data(), static_cast<int>(out.size()));

        double tail = 0.0;
        for (std::size_t i = out.size() - 24000; i < out.size(); ++i)
            tail += static_cast<double>(out[i]) * out[i];
        return tail;
    };

    CHECK(energyAfter(1.0f) > energyAfter(0.0f));
}

TEST_CASE("string model stays bounded at extreme settings", "[string]") {
    overlay80::stringmodel::StringModel model;
    model.prepare(kSampleRate);
    model.setFrequency(20.0f);
    model.setDamping(1.0f);
    model.setBrightness(1.0f);
    model.setBody(1.0f);
    model.setExcite(1.0f);
    model.setDecay(1.0f);
    model.setDetune(50.0f);
    model.setBowPressure(1.0f);
    model.setBowing(true);
    model.pluck(1.0f);

    std::vector<float> out(48000);
    model.render(out.data(), static_cast<int>(out.size()));

    float peak = 0.0f;
    bool finite = true;
    for (const float sample : out) {
        finite = finite && std::isfinite(sample);
        peak = std::max(peak, std::fabs(sample));
    }
    CHECK(finite);
    CHECK(peak < 50.0f);
}

TEST_CASE("ensemble chorus is transparent at zero depth and modulates at full", "[string]") {
    const auto render = [](float depth) {
        overlay80::stringmodel::EnsembleChorus chorus;
        chorus.prepare(kSampleRate);
        chorus.setDepth(depth);
        chorus.setMix(1.0f);

        std::vector<float> left(4800);
        for (int i = 0; i < 4800; ++i)
            left[static_cast<std::size_t>(i)] =
                0.5f * std::sin(2.0f * 3.14159265f * 220.0f * static_cast<float>(i) / 48000.0f);
        const auto dry = left;
        chorus.process(left.data(), 4800);

        double diff = 0.0;
        for (std::size_t i = 0; i < left.size(); ++i)
            diff += std::abs(left[i] - dry[i]);
        return diff;
    };

    CHECK(render(0.0f) == Catch::Approx(0.0));
    CHECK(render(1.0f) > 1.0);
}


TEST_CASE("string layer renders all three modes", "[string]") {
    for (const auto mode : {overlay80::stringmodel::StringMode::Pluck,
                            overlay80::stringmodel::StringMode::Bowed,
                            overlay80::stringmodel::StringMode::Ensemble}) {
        overlay80::stringmodel::StringLayerProcessor layer;
        layer.prepare(kSampleRate, kBlockSize);
        layer.setFrequency(220.0f);

        overlay80::stringmodel::StringLayerParams params;
        params.mode = mode;
        layer.setParams(params);
        layer.noteOn(0.9f);

        juce::AudioBuffer<float> buffer(2, kBlockSize);
        float peak = 0.0f;
        bool finite = true;
        for (int block = 0; block < 8; ++block) {
            buffer.clear();
            layer.process(buffer);
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < kBlockSize; ++i) {
                    finite = finite && std::isfinite(buffer.getSample(ch, i));
                    peak = std::max(peak, std::fabs(buffer.getSample(ch, i)));
                }
        }
        INFO("mode " << static_cast<int>(mode));
        CHECK(finite);
        CHECK(peak > 1.0e-6f);
        CHECK(peak < 20.0f);
    }
}

// ---------------------------------------------------------------------------
// Granular engine
// ---------------------------------------------------------------------------

namespace {

overlay80::granular::GranularLayerParams defaultGrainParams() {
    overlay80::granular::GranularLayerParams params;
    params.waveformIndex = 6;
    params.sourceMode = overlay80::granular::SourceMode::Grain;
    params.attack = 1.0f;
    params.decay = 50.0f;
    params.sustain = 80.0f;
    params.release = 20.0f;
    return params;
}

} // namespace

TEST_CASE("granular voice produces audio and releases", "[granular]") {
    overlay80::granular::GranularLayerProcessor voice;
    voice.prepare(kSampleRate, kBlockSize);
    voice.noteOn(60, 0.9f);

    juce::AudioBuffer<float> buffer(2, kBlockSize);
    auto params = defaultGrainParams();

    float peak = 0.0f;
    for (int block = 0; block < 8; ++block) {
        buffer.clear();
        voice.render(buffer, 0, kBlockSize, params);
        for (int i = 0; i < kBlockSize; ++i) {
            CHECK(std::isfinite(buffer.getSample(0, i)));
            peak = std::max(peak, std::fabs(buffer.getSample(0, i)));
        }
    }
    CHECK(peak > 1.0e-5f);

    voice.noteOff();
    for (int block = 0; block < 400 && voice.isActive(); ++block) {
        buffer.clear();
        voice.render(buffer, 0, kBlockSize, params);
    }
    CHECK_FALSE(voice.isActive());
}

TEST_CASE("granular voice is deterministic for the same note and parameters", "[granular]") {
    const auto render = [] {
        overlay80::granular::GranularLayerProcessor voice;
        voice.prepare(kSampleRate, kBlockSize);
        voice.noteOn(60, 0.9f);

        juce::AudioBuffer<float> buffer(2, kBlockSize);
        auto params = defaultGrainParams();

        std::vector<float> all;
        for (int block = 0; block < 4; ++block) {
            buffer.clear();
            voice.render(buffer, 0, kBlockSize, params);
            for (int i = 0; i < kBlockSize; ++i) all.push_back(buffer.getSample(0, i));
        }
        return all;
    };

    CHECK(render() == render());
}

TEST_CASE("granular density raises grain activity", "[granular]") {
    const auto activeGrains = [](float density) {
        overlay80::granular::GranularLayerProcessor voice;
        voice.prepare(kSampleRate, kBlockSize);
        voice.noteOn(60, 0.9f);

        juce::AudioBuffer<float> buffer(2, kBlockSize);
        auto params = defaultGrainParams();
        params.density = density;

        int maxGrains = 0;
        for (int block = 0; block < 8; ++block) {
            buffer.clear();
            voice.render(buffer, 0, kBlockSize, params);
            maxGrains = std::max(maxGrains, voice.getActiveGrainCount());
        }
        return maxGrains;
    };

    CHECK(activeGrains(90.0f) > activeGrains(10.0f));
}

TEST_CASE("granular zero probability produces no grains", "[granular]") {
    overlay80::granular::GranularLayerProcessor voice;
    voice.prepare(kSampleRate, kBlockSize);
    voice.noteOn(60, 0.9f);

    juce::AudioBuffer<float> buffer(2, kBlockSize);
    auto params = defaultGrainParams();
    params.probability = 0.0f;

    for (int block = 0; block < 4; ++block) {
        buffer.clear();
        voice.render(buffer, 0, kBlockSize, params);
    }
    CHECK(voice.getActiveGrainCount() == 0);
}

TEST_CASE("granular freeze holds the scan position", "[granular]") {
    overlay80::granular::GranularLayerProcessor voice;
    voice.prepare(kSampleRate, kBlockSize);
    voice.noteOn(60, 0.9f);

    juce::AudioBuffer<float> buffer(2, kBlockSize);
    auto params = defaultGrainParams();
    params.freeze = true;
    params.scan = 100.0f;

    for (int block = 0; block < 4; ++block) {
        buffer.clear();
        voice.render(buffer, 0, kBlockSize, params);
    }
    CHECK(voice.getScanPosition() == Catch::Approx(0.0f));
}

TEST_CASE("granular every source character renders finite audio", "[granular]") {
    for (int waveform = 0; waveform <= 6; ++waveform) {
        overlay80::granular::GranularLayerProcessor voice;
        voice.prepare(kSampleRate, kBlockSize);
        voice.noteOn(60, 0.9f);

        juce::AudioBuffer<float> buffer(2, kBlockSize);
        auto params = defaultGrainParams();
        params.waveformIndex = waveform;

        for (int block = 0; block < 4; ++block) {
            buffer.clear();
            voice.render(buffer, 0, kBlockSize, params);
            for (int i = 0; i < kBlockSize; ++i) CHECK(std::isfinite(buffer.getSample(0, i)));
        }
    }
}

// ---------------------------------------------------------------------------
// Modulation engine
// ---------------------------------------------------------------------------

namespace {

overlay80::mod::ModContext modContext(double ppq = 0.0, bool transport = false) {
    overlay80::mod::ModContext context;
    context.sampleRate = kSampleRate;
    context.blockSize = kBlockSize;
    context.bpm = 120.0;
    context.isPlaying = transport;
    context.hasTransport = transport;
    context.ppqPosition = ppq;
    return context;
}

} // namespace

TEST_CASE("modulation LFO shapes stay in range", "[modulation]") {
    for (int shape = 0; shape <= 4; ++shape) {
        for (int i = 0; i <= 64; ++i) {
            const float value = overlay80::mod::Lfo::sample(
                static_cast<overlay80::LfoShape>(shape), static_cast<double>(i) / 64.0);
            CHECK(value >= -1.0f);
            CHECK(value <= 1.0f);
        }
    }
}

TEST_CASE("modulation matrix applies bipolar depth and skips disabled routes", "[modulation]") {
    overlay80::mod::ModulationEngine engine;
    engine.prepare(kSampleRate, kBlockSize);

    overlay80::ModulationRouting routing;
    routing.id = "r1";
    routing.source = overlay80::ModSourceId::MACRO1;
    routing.targetParamKey = "synth.a.cutoff";
    routing.depth = 50.0f;
    routing.enabled = true;
    engine.upsertRouting(routing);
    engine.setMacro(0, 100.0f);
    engine.processBlock(modContext());

    const float modulated = engine.getModulated0to100("synth.a.cutoff", 50.0f);
    CHECK(modulated == Catch::Approx(100.0f));

    engine.toggleRoutingEnabled(routing.id);
    engine.processBlock(modContext());
    CHECK(engine.getModulated0to100("synth.a.cutoff", 50.0f) == Catch::Approx(50.0f));
}

TEST_CASE("modulation routing upsert, toggle and remove", "[modulation]") {
    overlay80::mod::ModulationEngine engine;
    engine.prepare(kSampleRate, kBlockSize);

    auto routing = overlay80::mod::ModulationEngine::makeRouting(
        overlay80::ModSourceId::LFO1, "fx.delay.mix", "Delay Mix", 25.0f);
    CHECK(routing.enabled);
    engine.upsertRouting(routing);
    CHECK(engine.getRoutingsCopy().size() == 1);

    engine.toggleRoutingEnabled(routing.id);
    CHECK_FALSE(engine.getRoutingsCopy()[0].enabled);

    engine.removeRouting(routing.id);
    CHECK(engine.getRoutingsCopy().empty());
}

TEST_CASE("modulation LFO phase locks to the transport when synced", "[modulation]") {
    overlay80::mod::Lfo lfo;
    lfo.setSampleRate(kSampleRate);
    lfo.setNumbers(50.0f, 0.0f, true, 0);

    auto context = modContext(0.0, true);
    const float atZero = lfo.processBlock(context);
    lfo.reset();

    context.ppqPosition = 0.5;
    const float atFour = lfo.processBlock(context);
    CHECK(atZero != atFour);

    // Same transport position gives the same phase regardless of history.
    lfo.reset();
    CHECK(lfo.processBlock(context) == Catch::Approx(atFour));
}

TEST_CASE("modulation lane playback advances and reports steps", "[modulation]") {
    overlay80::mod::ModulationEngine engine;
    engine.prepare(kSampleRate, kBlockSize);

    overlay80::AutomationLane lane;
    lane.id = "lane1";
    lane.paramKey = "synth.b.cutoff";
    lane.enabled = true;
    lane.rateDiv = overlay80::RateDiv::Div1_16;
    for (std::size_t i = 0; i < lane.steps.size(); ++i)
        lane.steps[i] = static_cast<float>(i) * 6.0f;
    engine.upsertAutomationLane(lane);

    engine.processBlock(modContext(0.0, true));
    const int first = engine.getLaneCurrentStep("lane1");
    engine.processBlock(modContext(1.0, true));
    const int later = engine.getLaneCurrentStep("lane1");
    CHECK(first >= 0);
    CHECK(later != first);
}


// ---------------------------------------------------------------------------
// Combinator
// ---------------------------------------------------------------------------

namespace {

overlay80::combinator::CombinatorRuntime makeCombinatorRuntime() {
    overlay80::combinator::CombinatorRuntime runtime;
    for (std::size_t i = 0; i < runtime.layers.size(); ++i) {
        auto& layer = runtime.layers[i];
        layer.id = overlay80::kSynthIds[i];
        layer.enabled = true;
        layer.level = 80.0f;
        layer.pan = 50.0f;
        layer.fxSend = 50.0f;
        layer.keyLow = 24;
        layer.keyHigh = 96;
    }
    runtime.params.masterVolume = 78.0f;
    runtime.params.masterTranspose = 50.0f;
    runtime.params.masterPitch = 50.0f;
    runtime.params.morphX = 50.0f;
    runtime.params.morphY = 50.0f;
    overlay80::combinator::CombinatorEngine::computeDerived(runtime);
    return runtime;
}

} // namespace

TEST_CASE("combinator morph weights are bilinear at the corners", "[combinator]") {
    using overlay80::combinator::computeMorphWeightsBilinear;

    auto w = computeMorphWeightsBilinear(0.0f, 0.0f);
    CHECK(w.a == Catch::Approx(1.0f));
    CHECK(w.b == Catch::Approx(0.0f));
    CHECK(w.c == Catch::Approx(0.0f));
    CHECK(w.d == Catch::Approx(0.0f));

    w = computeMorphWeightsBilinear(100.0f, 0.0f);
    CHECK(w.b == Catch::Approx(1.0f));

    w = computeMorphWeightsBilinear(100.0f, 100.0f);
    CHECK(w.d == Catch::Approx(1.0f));

    w = computeMorphWeightsBilinear(0.0f, 100.0f);
    CHECK(w.c == Catch::Approx(1.0f));

    w = computeMorphWeightsBilinear(50.0f, 50.0f);
    CHECK(w.a == Catch::Approx(0.25f));
    CHECK(w.d == Catch::Approx(0.25f));
}

TEST_CASE("combinator solo overrides mute and audibility", "[combinator]") {
    auto runtime = makeCombinatorRuntime();
    runtime.layers[0].solo = true;
    runtime.layers[0].enabled = false;
    overlay80::combinator::CombinatorEngine::computeDerived(runtime);

    // A soloed but disabled layer stays inaudible; other layers are muted by
    // the solo.
    CHECK(runtime.layers[0].appliedGainLinear == Catch::Approx(0.0f));
    CHECK(runtime.layers[1].appliedGainLinear == Catch::Approx(0.0f));

    runtime.layers[0].enabled = true;
    overlay80::combinator::CombinatorEngine::computeDerived(runtime);
    CHECK(runtime.layers[0].appliedGainLinear > 0.0f);
    CHECK(runtime.layers[1].appliedGainLinear == Catch::Approx(0.0f));
}

TEST_CASE("combinator keyzone gates notes", "[combinator]") {
    auto runtime = makeCombinatorRuntime();
    runtime.layers[0].keyLow = 60;
    runtime.layers[0].keyHigh = 72;

    CHECK(overlay80::combinator::CombinatorEngine::layerReceivesNote(runtime, overlay80::SynthId::A, 64));
    CHECK_FALSE(
        overlay80::combinator::CombinatorEngine::layerReceivesNote(runtime, overlay80::SynthId::A, 48));

    runtime.layers[0].mute = true;
    CHECK_FALSE(
        overlay80::combinator::CombinatorEngine::layerReceivesNote(runtime, overlay80::SynthId::A, 64));
}

TEST_CASE("combinator master transpose and pitch", "[combinator]") {
    auto runtime = makeCombinatorRuntime();
    runtime.params.masterTranspose = 100.0f;
    runtime.params.masterPitch = 100.0f;
    overlay80::combinator::CombinatorEngine::computeDerived(runtime);

    CHECK(overlay80::combinator::CombinatorEngine::globalPitchOffset(runtime) ==
          Catch::Approx(24.0f + 1.0f));
}

TEST_CASE("combinator mixLayer applies gain, pan and fx send", "[combinator]") {
    auto runtime = makeCombinatorRuntime();
    runtime.layers[0].pan = 0.0f; // hard left
    overlay80::combinator::CombinatorEngine::computeDerived(runtime);

    juce::AudioBuffer<float> layer(2, 128), master(2, 128), fx(2, 128);
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < 128; ++i) layer.setSample(ch, i, 0.5f);
    master.clear();
    fx.clear();

    overlay80::combinator::CombinatorEngine::mixLayer(runtime, overlay80::SynthId::A, layer, master, fx);

    CHECK(master.getSample(0, 0) > 0.0f);
    CHECK(master.getSample(1, 0) == Catch::Approx(0.0f).margin(1.0e-6f));
    CHECK(fx.getSample(0, 0) > 0.0f);

    // Inaudible layers are skipped.
    master.clear();
    runtime.layers[0].enabled = false;
    overlay80::combinator::CombinatorEngine::computeDerived(runtime);
    overlay80::combinator::CombinatorEngine::mixLayer(runtime, overlay80::SynthId::A, layer, master, fx);
    CHECK(master.getSample(0, 0) == 0.0f);
}

// ---------------------------------------------------------------------------
// FX rack
// ---------------------------------------------------------------------------

namespace {

struct FxHarness {
    std::unique_ptr<overlay80::fxrack::FxRackEngine> engine =
        std::make_unique<overlay80::fxrack::FxRackEngine>();

    void prepare() {
        engine->prepare(kSampleRate, kBlockSize, 2);
        engine->setParams(overlay80::fxrack::FxParams{});
        engine->setTempo(120.0);
    }

    void enableAll() {
        for (int u = 0; u < static_cast<int>(overlay80::fxrack::FxUnit::Count); ++u)
            engine->setUnitEnabled(static_cast<overlay80::fxrack::FxUnit>(u), true);
    }
};

void fillNoise(juce::AudioBuffer<float>& buffer, std::uint32_t& rng) {
    for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
        for (int i = 0; i < buffer.getNumSamples(); ++i) {
            rng = rng * 1664525u + 1013904223u;
            buffer.setSample(ch, i, (static_cast<float>(rng >> 8) / static_cast<float>(1u << 24)) *
                                           2.0f - 1.0f);
        }
}

} // namespace

TEST_CASE("fx rack disabled units leave the signal untouched", "[fx]") {
    FxHarness h;
    h.prepare();

    juce::AudioBuffer<float> buffer(2, kBlockSize), copy(2, kBlockSize);
    std::uint32_t rng = 12345u;
    fillNoise(buffer, rng);
    copy = buffer;

    h.engine->process(buffer);

    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < kBlockSize; ++i)
            CHECK(buffer.getSample(ch, i) == copy.getSample(ch, i));
}

TEST_CASE("fx rack with every unit enabled stays finite", "[fx]") {
    FxHarness h;
    h.prepare();
    h.enableAll();

    juce::AudioBuffer<float> buffer(2, kBlockSize);
    std::uint32_t rng = 999u;
    fillNoise(buffer, rng);

    bool finite = true;
    float peak = 0.0f;
    for (int block = 0; block < 8; ++block) {
        h.engine->process(buffer);
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < kBlockSize; ++i) {
                finite = finite && std::isfinite(buffer.getSample(ch, i));
                peak = std::max(peak, std::fabs(buffer.getSample(ch, i)));
            }
    }
    CHECK(finite);
    CHECK(peak < 100.0f);
}

TEST_CASE("fx rack route masks gate per source", "[fx]") {
    FxHarness h;
    h.prepare();

    h.engine->setUnitRoute(overlay80::fxrack::FxUnit::Delay, overlay80::SynthId::A, false);
    CHECK_FALSE(h.engine->unitAllowsSource(overlay80::fxrack::FxUnit::Delay, overlay80::SynthId::A));
    CHECK(h.engine->unitAllowsSource(overlay80::fxrack::FxUnit::Delay, overlay80::SynthId::B));

    h.engine->setUnitEnabled(overlay80::fxrack::FxUnit::Delay, true);
    CHECK(h.engine->isUnitEnabled(overlay80::fxrack::FxUnit::Delay));
}

TEST_CASE("fx rack chorus changes the signal", "[fx]") {
    FxHarness h;
    h.prepare();

    overlay80::fxrack::FxParams params;
    params.chorus.mix = 100.0f;
    params.chorus.depth = 100.0f;
    h.engine->setParams(params);
    h.engine->setUnitEnabled(overlay80::fxrack::FxUnit::Chorus, true);

    juce::AudioBuffer<float> buffer(2, kBlockSize), copy(2, kBlockSize);
    std::uint32_t rng = 5u;
    fillNoise(buffer, rng);
    copy = buffer;

    h.engine->process(buffer);

    double diff = 0.0;
    for (int i = 0; i < kBlockSize; ++i)
        diff += std::abs(buffer.getSample(0, i) - copy.getSample(0, i));
    CHECK(diff > 1.0);
}

TEST_CASE("fx rack reverb tail decays after silence", "[fx]") {
    FxHarness h;
    h.prepare();

    overlay80::fxrack::FxParams params;
    params.reverb.mix = 100.0f;
    params.reverb.decay = 30.0f;
    h.engine->setParams(params);
    h.engine->setUnitEnabled(overlay80::fxrack::FxUnit::Reverb, true);

    juce::AudioBuffer<float> impulse(2, kBlockSize);
    impulse.clear();
    impulse.setSample(0, 0, 1.0f);
    h.engine->process(impulse);

    juce::AudioBuffer<float> block(2, kBlockSize);
    double early = 0.0;
    double late = 0.0;
    for (int b = 0; b < 160; ++b) {
        block.clear();
        h.engine->process(block);
        double energy = 0.0;
        for (int i = 0; i < kBlockSize; ++i) energy += std::abs(block.getSample(0, i));
        if (b >= 20 && b < 24) early += energy;
        if (b >= 150 && b < 154) late += energy;
    }

    CHECK(early > 0.0);
    CHECK(late < early);
}

// ---------------------------------------------------------------------------
// Whole-plugin stress
// ---------------------------------------------------------------------------

TEST_CASE("overlay-80 processes every block size", "[overlay-80]") {
    for (const int blockSize : {1, 15, 64, 128, 511, 512}) {
        Harness h;
        h.prepare(kSampleRate, kBlockSize);
        const auto result = h.render(3, {noteOn(60)}, blockSize);
        INFO("block size " << blockSize);
        CHECK(result.finite);
    }
}

TEST_CASE("overlay-80 processes at every supported sample rate", "[overlay-80]") {
    for (const double sampleRate : {44100.0, 48000.0, 88200.0, 96000.0, 192000.0}) {
        Harness h;
        h.prepare(sampleRate);
        const auto result = h.render(2, {noteOn(57)});
        INFO("sample rate " << sampleRate);
        CHECK(result.finite);
        CHECK(result.peak < 32.0f);
    }
}
