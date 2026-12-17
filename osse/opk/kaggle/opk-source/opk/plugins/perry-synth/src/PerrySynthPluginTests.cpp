// Host-free tests for the Perry Synth OPK port. Ports the original DSP smoke
// suite (Tests/DspSmokeTest.cpp) and adds OPK-specific coverage: parameter
// table fidelity, determinism, extremes, MIDI events, state round-trip, the
// WAV sample slots and factory programs.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "PerrySynthPlugin.h"

namespace {

constexpr double kSampleRate = 48000.0;
constexpr int kBlockSize = 512;

struct RenderResult {
    std::uint64_t hash = 1469598103934665603ull;
    bool finite = true;
    float peak = 0.0f;
};

void hashFloat(std::uint64_t& hash, float value) {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    for (int i = 0; i < 4; ++i) {
        hash ^= (bits >> (8 * i)) & 0xFFu;
        hash *= 1099511628211ull;
    }
}

void accumulate(RenderResult& result, const std::vector<float>& left,
                const std::vector<float>& right) {
    for (std::size_t i = 0; i < left.size(); ++i) {
        for (const float sample : {left[i], right[i]}) {
            result.finite = result.finite && std::isfinite(sample);
            result.peak = std::max(result.peak, std::fabs(sample));
            hashFloat(result.hash, sample);
        }
    }
}

// Renders `blocks` blocks through the OPK plugin. A note-on is fired in block
// 0 and a note-off in block 1 unless `sendNote` is false.
RenderResult renderPlugin(opk::plugins::PerrySynthPlugin& plugin, int blocks = 4,
                          int note = 60, bool sendNote = true, int blockSize = kBlockSize) {
    plugin.prepare(opk::PrepareContext{kSampleRate, blockSize});
    std::vector<float> left(static_cast<std::size_t>(blockSize));
    std::vector<float> right(static_cast<std::size_t>(blockSize));
    RenderResult result;

    for (int block = 0; block < blocks; ++block) {
        std::fill(left.begin(), left.end(), 0.0f);
        std::fill(right.begin(), right.end(), 0.0f);
        float* channels[2] = {left.data(), right.data()};

        opk::EventList events;
        if (sendNote && block == 0) {
            opk::Event event;
            event.type = opk::EventType::NoteOn;
            event.note = static_cast<std::int16_t>(note);
            event.value = 0.9f;
            events.add(event);
        } else if (sendNote && block == 1) {
            opk::Event event;
            event.type = opk::EventType::NoteOff;
            event.note = static_cast<std::int16_t>(note);
            events.add(event);
        }

        opk::ProcessContext context;
        context.sampleRate = kSampleRate;
        context.maxBlockSize = blockSize;
        plugin.process(context, opk::AudioBlock{channels, 2, blockSize}, events.view());
        accumulate(result, left, right);
    }
    return result;
}

// Renders `blocks` blocks through the bare DSP (the original smoke-test path).
RenderResult renderDsp(perry::PerryDSP& dsp, int blocks = 4, int blockSize = kBlockSize) {
    std::vector<float> left(static_cast<std::size_t>(blockSize));
    std::vector<float> right(static_cast<std::size_t>(blockSize));
    RenderResult result;
    for (int block = 0; block < blocks; ++block) {
        std::fill(left.begin(), left.end(), 0.0f);
        std::fill(right.begin(), right.end(), 0.0f);
        float* channels[2] = {left.data(), right.data()};
        dsp.render(channels, 2, blockSize);
        accumulate(result, left, right);
    }
    return result;
}

struct TestDsp : perry::PerryDSP {
    TestDsp() {
        prepare(kSampleRate);
        for (int i = 0; i < perry::pNumParams; ++i) setParam(i, perry::kParamMeta[i].def);
    }
};

void writeLittleEndian(std::vector<std::uint8_t>& bytes, std::uint32_t value, int count) {
    for (int i = 0; i < count; ++i) {
        bytes.push_back(static_cast<std::uint8_t>((value >> (8 * i)) & 0xFFu));
    }
}

std::filesystem::path writeTestWav(const std::string& name, int frames = 4800) {
    std::vector<std::uint8_t> bytes;
    const char riff[] = "RIFF";
    bytes.insert(bytes.end(), riff, riff + 4);
    const std::uint32_t dataBytes = static_cast<std::uint32_t>(frames * 2);
    writeLittleEndian(bytes, 36u + dataBytes, 4);
    const char wave[] = "WAVE";
    bytes.insert(bytes.end(), wave, wave + 4);
    const char fmt[] = "fmt ";
    bytes.insert(bytes.end(), fmt, fmt + 4);
    writeLittleEndian(bytes, 16u, 4);    // fmt chunk size
    writeLittleEndian(bytes, 1u, 2);     // PCM
    writeLittleEndian(bytes, 1u, 2);     // mono
    writeLittleEndian(bytes, 48000u, 4); // sample rate
    writeLittleEndian(bytes, 96000u, 4); // byte rate
    writeLittleEndian(bytes, 2u, 2);     // block align
    writeLittleEndian(bytes, 16u, 2);    // bits
    const char data[] = "data";
    bytes.insert(bytes.end(), data, data + 4);
    writeLittleEndian(bytes, dataBytes, 4);
    for (int i = 0; i < frames; ++i) {
        const auto value = static_cast<std::int16_t>(
            14000.0 * std::sin(2.0 * 3.141592653589793 * 220.0 * i / 48000.0));
        writeLittleEndian(bytes, static_cast<std::uint16_t>(value), 2);
    }
    const auto path = std::filesystem::temp_directory_path() / name;
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()),
              static_cast<std::streamsize>(bytes.size()));
    return path;
}

} // namespace

// ------------------------------------------------------------ param table ----
TEST_CASE("perry-synth parameter table mirrors the DSP meta table", "[perry-synth][params]") {
    opk::plugins::PerrySynthPlugin plugin;
    REQUIRE(plugin.params().size() == perry::pNumParams);
    CHECK(perry::pNumParams == 68);

    for (int i = 0; i < perry::pNumParams; ++i) {
        const auto& meta = perry::kParamMeta[i];
        const auto& info = plugin.params().info(i);
        CAPTURE(i, meta.id);
        CHECK(info.id == std::string_view(meta.id));
        CHECK(info.name == std::string_view(meta.name));
        CHECK(info.min == Catch::Approx(meta.min));
        CHECK(info.max == Catch::Approx(meta.max));
        CHECK(info.defaultValue == Catch::Approx(meta.def));
        CHECK(info.max >= info.min);
        CHECK(info.defaultValue >= info.min);
        CHECK(info.defaultValue <= info.max);
    }
}

TEST_CASE("perry-synth parameter ids are unique and lowercase", "[perry-synth][params]") {
    opk::plugins::PerrySynthPlugin plugin;
    for (int i = 0; i < plugin.params().size(); ++i) {
        const std::string id(plugin.params().info(i).id);
        for (const char c : id) CHECK(!(c >= 'A' && c <= 'Z'));
        for (int j = 0; j < i; ++j) CHECK(plugin.params().info(j).id != plugin.params().info(i).id);
    }
}

// -------------------------------------------------------------- smoke port ---
TEST_CASE("perry-synth silence render is near silent with crackle off", "[perry-synth][dsp]") {
    TestDsp dsp;
    dsp.setParam(perry::pCrackleEnabled, 0);
    dsp.setParam(perry::pVinylBypass, 1);
    const auto result = renderDsp(dsp, 4);
    CHECK(result.finite);
    CHECK(result.peak < 0.01f);
}

TEST_CASE("perry-synth note-on produces audible finite output", "[perry-synth][dsp]") {
    TestDsp dsp;
    dsp.noteOn(60, 0.9f);
    const auto result = renderDsp(dsp, 40);
    CHECK(result.finite);
    CHECK(result.peak > 0.001f);
}

TEST_CASE("perry-synth release tail stays bounded", "[perry-synth][dsp]") {
    TestDsp dsp;
    dsp.noteOn(60, 0.9f);
    (void)renderDsp(dsp, 10);
    dsp.noteOff(60);
    (void)renderDsp(dsp, 119);
    const auto last = renderDsp(dsp, 1);
    CHECK(last.finite);
    CHECK(last.peak < 0.5f);
}

TEST_CASE("perry-synth max parameter extremes stay finite", "[perry-synth][extremes]") {
    TestDsp dsp;
    for (int i = 0; i < perry::pNumParams; ++i) dsp.setParam(i, perry::kParamMeta[i].max);
    dsp.noteOn(36, 1.0f);
    dsp.noteOn(48, 1.0f);
    dsp.noteOn(60, 1.0f);
    const auto result = renderDsp(dsp, 60);
    CHECK(result.finite);
    dsp.allNotesOff();
}

TEST_CASE("perry-synth min parameter extremes stay finite", "[perry-synth][extremes]") {
    TestDsp dsp;
    for (int i = 0; i < perry::pNumParams; ++i) dsp.setParam(i, perry::kParamMeta[i].min);
    dsp.noteOn(72, 0.8f);
    const auto result = renderDsp(dsp, 40);
    CHECK(result.finite);
}

TEST_CASE("perry-synth 4x oversampling stays finite", "[perry-synth][dsp]") {
    TestDsp dsp;
    dsp.setParam(perry::pOversample, 2);
    dsp.noteOn(64, 0.8f);
    const auto result = renderDsp(dsp, 20);
    CHECK(result.finite);
    dsp.allNotesOff();
}

TEST_CASE("perry-synth voice stealing under polyphony pressure stays finite",
          "[perry-synth][dsp]") {
    TestDsp dsp;
    dsp.setParam(perry::pPolyphony, 4);
    RenderResult result;
    std::vector<float> left(kBlockSize);
    std::vector<float> right(kBlockSize);
    for (int n = 0; n < 24; ++n) {
        dsp.noteOn(40 + n, 0.8f);
        std::fill(left.begin(), left.end(), 0.0f);
        std::fill(right.begin(), right.end(), 0.0f);
        float* channels[2] = {left.data(), right.data()};
        dsp.render(channels, 2, kBlockSize);
        accumulate(result, left, right);
    }
    result.finite = result.finite && renderDsp(dsp, 40).finite;
    dsp.allNotesOff();
    result.finite = result.finite && renderDsp(dsp, 40).finite;
    CHECK(result.finite);
}

TEST_CASE("perry-synth wow/flutter idle to active transitions stay finite",
          "[perry-synth][dsp]") {
    TestDsp dsp;
    dsp.setParam(perry::pVinylBypass, 0);
    dsp.setParam(perry::pWowEnabled, 1);
    dsp.setParam(perry::pWowDepth, 80.0f);
    dsp.setParam(perry::pFlutterDepth, 40.0f);
    dsp.setParam(perry::pCrackleEnabled, 0);
    CHECK(renderDsp(dsp, 30).finite);
    dsp.noteOn(60, 0.9f);
    CHECK(renderDsp(dsp, 30).finite);
    dsp.noteOff(60);
    CHECK(renderDsp(dsp, 60).finite);
}

TEST_CASE("perry-synth retriggering the same note stays finite", "[perry-synth][dsp]") {
    TestDsp dsp;
    for (int n = 0; n < 20; ++n) {
        dsp.noteOn(60, 0.9f);
        CHECK(renderDsp(dsp, 4).finite);
        dsp.noteOff(60);
        CHECK(renderDsp(dsp, 2).finite);
    }
}

TEST_CASE("perry-synth one-shot sample renders audio", "[perry-synth][dsp]") {
    TestDsp dsp;
    std::vector<float> sample(4800);
    for (std::size_t i = 0; i < sample.size(); ++i) {
        sample[i] = std::sin(6.2831853f * 220.0f * static_cast<float>(i) / 48000.0f) * 0.5f;
    }
    dsp.setOneShotSample(sample, 48000.0);
    dsp.setParam(perry::pOsEnabled, 1);
    dsp.setParam(perry::pOsLevel, 100.0f);
    dsp.noteOn(60, 1.0f);
    const auto result = renderDsp(dsp, 20);
    CHECK(result.finite);
    CHECK(result.peak > 0.001f);
}

// ---------------------------------------------------------------- arp / fx ---
TEST_CASE("perry-synth arp config round-trips", "[perry-synth][arp]") {
    TestDsp dsp;
    perry::ArpConfig cfg;
    cfg.enabled = true;
    cfg.pattern = 5;
    cfg.rateIndex = 4;
    cfg.octaves = 3;
    cfg.latch = true;
    cfg.swing = 33.0f;
    cfg.gate = 55.0f;
    cfg.chordEnabled = true;
    cfg.chordVoicing = 2;
    cfg.chordInversion = -1;
    cfg.steps[3].active = false;
    cfg.steps[3].velocity = 0.42f;
    cfg.steps[3].pitchOffset = -5;
    cfg.steps[3].ratchet = 3;
    cfg.steps[3].probability = 0.25f;
    dsp.setArpConfig(cfg);
    const auto got = dsp.getArpConfigCopy();
    CHECK(got.enabled);
    CHECK(got.pattern == 5);
    CHECK(got.rateIndex == 4);
    CHECK(got.octaves == 3);
    CHECK(got.latch);
    CHECK(got.swing == Catch::Approx(33.0f));
    CHECK(got.gate == Catch::Approx(55.0f));
    CHECK(got.chordEnabled);
    CHECK(got.chordVoicing == 2);
    CHECK(got.chordInversion == -1);
    CHECK_FALSE(got.steps[3].active);
    CHECK(got.steps[3].velocity == Catch::Approx(0.42f));
    CHECK(got.steps[3].pitchOffset == -5);
    CHECK(got.steps[3].ratchet == 3);
    CHECK(got.steps[3].probability == Catch::Approx(0.25f));
}

TEST_CASE("perry-synth fx config round-trips", "[perry-synth][fx]") {
    TestDsp dsp;
    perry::FxConfig fx;
    fx.enabled = true;
    fx.macro = 0.6f;
    fx.seqEnabled = true;
    fx.seqRateIndex = 2;
    fx.seqAmount = 0.7f;
    fx.distOn = true;
    fx.distDrive = 0.4f;
    fx.distTone = 0.3f;
    fx.distMix = 0.5f;
    fx.filterOn = true;
    fx.filterMode = 2;
    fx.filterCutoff = 1234.0f;
    fx.filterRes = 0.33f;
    fx.filterMix = 0.44f;
    fx.chorusOn = true;
    fx.chorusRate = 1.2f;
    fx.chorusDepth = 0.5f;
    fx.chorusMix = 0.3f;
    fx.delayOn = true;
    fx.delaySync = false;
    fx.delayMs = 420.0f;
    fx.delayDiv = 5;
    fx.delayFeedback = 0.4f;
    fx.delayMix = 0.25f;
    fx.reverbOn = true;
    fx.reverbSize = 0.7f;
    fx.reverbDamp = 0.2f;
    fx.reverbMix = 0.22f;
    fx.steps[1].value = 0.9f;
    fx.steps[1].enabled = false;
    dsp.setFxConfig(fx);
    const auto got = dsp.getFxConfigCopy();
    CHECK(got.enabled);
    CHECK(got.macro == Catch::Approx(0.6f));
    CHECK(got.seqRateIndex == 2);
    CHECK(got.distOn);
    CHECK(got.distDrive == Catch::Approx(0.4f));
    CHECK(got.filterMode == 2);
    CHECK(got.filterCutoff == Catch::Approx(1234.0f));
    CHECK(got.chorusOn);
    CHECK(got.chorusDepth == Catch::Approx(0.5f));
    CHECK(got.delayOn);
    CHECK(got.delayMs == Catch::Approx(420.0f));
    CHECK(got.delayDiv == 5);
    CHECK(got.reverbOn);
    CHECK(got.reverbSize == Catch::Approx(0.7f));
    CHECK(got.steps[1].value == Catch::Approx(0.9f));
    CHECK_FALSE(got.steps[1].enabled);
}

TEST_CASE("perry-synth arp free-running clock produces audio", "[perry-synth][arp]") {
    TestDsp dsp;
    perry::ArpConfig cfg;
    cfg.enabled = true;
    cfg.rateIndex = 3;
    cfg.gate = 80.0f;
    cfg.octaves = 1;
    for (auto& step : cfg.steps) {
        step.active = true;
        step.velocity = 0.9f;
        step.probability = 1.0f;
        step.ratchet = 1;
    }
    dsp.setArpConfig(cfg);
    dsp.handleInputNoteOn(60, 0.9f);
    dsp.handleInputNoteOn(64, 0.9f);
    dsp.handleInputNoteOn(67, 0.9f);
    const auto result = renderDsp(dsp, 120);
    CHECK(result.finite);
    CHECK(result.peak > 0.001f);
    dsp.handleInputNoteOff(60);
    dsp.handleInputNoteOff(64);
    dsp.handleInputNoteOff(67);
    CHECK(renderDsp(dsp, 30).finite);
}

TEST_CASE("perry-synth arp follows the host transport", "[perry-synth][arp]") {
    TestDsp dsp;
    perry::ArpConfig cfg;
    cfg.enabled = true;
    cfg.rateIndex = 3;
    cfg.gate = 70.0f;
    for (auto& step : cfg.steps) {
        step.active = true;
        step.velocity = 0.9f;
        step.probability = 1.0f;
    }
    dsp.setArpConfig(cfg);
    dsp.handleInputNoteOn(60, 0.9f);
    RenderResult result;
    double ppq = 0.0;
    for (int block = 0; block < 200; ++block) {
        dsp.setHostTransport(true, true, ppq, 120.0);
        const auto partial = renderDsp(dsp, 1);
        result.finite = result.finite && partial.finite;
        result.peak = std::max(result.peak, partial.peak);
        ppq += (120.0 / 60.0) * (static_cast<double>(kBlockSize) / 48000.0);
    }
    CHECK(result.finite);
    CHECK(result.peak > 0.001f);
}

TEST_CASE("perry-synth fx tail stays finite", "[perry-synth][fx]") {
    TestDsp dsp;
    perry::FxConfig fx;
    fx.enabled = true;
    fx.distOn = true;
    fx.distMix = 0.3f;
    fx.distDrive = 0.5f;
    fx.filterOn = true;
    fx.filterMix = 0.4f;
    fx.filterCutoff = 2000.0f;
    fx.filterRes = 0.4f;
    fx.chorusOn = true;
    fx.chorusMix = 0.3f;
    fx.delayOn = true;
    fx.delayMix = 0.35f;
    fx.delayFeedback = 0.6f;
    fx.delayMs = 250.0f;
    fx.delaySync = false;
    fx.reverbOn = true;
    fx.reverbMix = 0.35f;
    fx.reverbSize = 0.8f;
    fx.reverbDamp = 0.3f;
    dsp.setFxConfig(fx);
    dsp.noteOn(60, 0.9f);
    CHECK(renderDsp(dsp, 30).finite);
    dsp.noteOff(60);
    CHECK(renderDsp(dsp, 200).finite);
}

// ------------------------------------------------------------- determinism ---
TEST_CASE("perry-synth render is deterministic across instances", "[perry-synth][determinism]") {
    opk::plugins::PerrySynthPlugin a;
    opk::plugins::PerrySynthPlugin b;
    CHECK(renderPlugin(a, 8).hash == renderPlugin(b, 8).hash);

    // Same non-default patch on both instances.
    for (const char* id : {"cutoff", "resonance", "drive", "osc_mix", "amp_a", "wow_depth"}) {
        const auto index = a.params().find(id);
        REQUIRE(index != opk::kInvalidParam);
        a.paramChanged(index, a.params().info(index).defaultValue * 1.5f + 1.0f);
        b.paramChanged(index, a.params().info(index).defaultValue * 1.5f + 1.0f);
    }
    CHECK(renderPlugin(a, 8).hash == renderPlugin(b, 8).hash);
}

// ------------------------------------------------------------------ state ----
TEST_CASE("perry-synth state round-trips parameters and rack configs",
          "[perry-synth][state]") {
    opk::plugins::PerrySynthPlugin source;
    source.paramChanged(perry::pCutoff, 1234.0f);
    source.paramChanged(perry::pResonance, 42.0f);
    source.paramChanged(perry::pOsc1Wave, 2.0f);
    source.paramChanged(perry::pMasterVolume, 66.0f);

    perry::ArpConfig arp;
    arp.enabled = true;
    arp.pattern = 4;
    arp.rateIndex = 2;
    arp.octaves = 2;
    arp.swing = 25.0f;
    arp.steps[5].active = false;
    arp.steps[5].pitchOffset = -7;
    arp.steps[5].velocity = 0.33f;
    source.dsp().setArpConfig(arp);

    perry::FxConfig fx;
    fx.enabled = true;
    fx.macro = 0.5f;
    fx.delayOn = false;
    fx.reverbSize = 0.9f;
    fx.steps[4].enabled = false;
    fx.steps[4].value = 0.77f;
    source.dsp().setFxConfig(fx);

    std::array<std::byte, 1 << 16> buffer{};
    opk::StateWriter writer(buffer);
    source.saveState(writer);
    REQUIRE(writer.finalize());

    opk::StateReader reader(std::span<const std::byte>(buffer.data(), writer.bytesWritten()));
    REQUIRE(reader.ok());

    opk::plugins::PerrySynthPlugin destination;
    REQUIRE(destination.loadState(reader));
    CHECK(destination.paramValue(perry::pCutoff) == Catch::Approx(1234.0f));
    CHECK(destination.paramValue(perry::pResonance) == Catch::Approx(42.0f));
    CHECK(destination.paramValue(perry::pOsc1Wave) == Catch::Approx(2.0f));
    CHECK(destination.paramValue(perry::pMasterVolume) == Catch::Approx(66.0f));

    const auto loadedArp = destination.dsp().getArpConfigCopy();
    CHECK(loadedArp.enabled);
    CHECK(loadedArp.pattern == 4);
    CHECK(loadedArp.rateIndex == 2);
    CHECK(loadedArp.octaves == 2);
    CHECK(loadedArp.swing == Catch::Approx(25.0f));
    CHECK_FALSE(loadedArp.steps[5].active);
    CHECK(loadedArp.steps[5].pitchOffset == -7);
    CHECK(loadedArp.steps[5].velocity == Catch::Approx(0.33f));

    const auto loadedFx = destination.dsp().getFxConfigCopy();
    CHECK(loadedFx.enabled);
    CHECK(loadedFx.macro == Catch::Approx(0.5f));
    CHECK_FALSE(loadedFx.delayOn);
    CHECK(loadedFx.reverbSize == Catch::Approx(0.9f));
    CHECK_FALSE(loadedFx.steps[4].enabled);
    CHECK(loadedFx.steps[4].value == Catch::Approx(0.77f));

    // A truncated / corrupted chunk is rejected instead of misread.
    std::array<std::byte, 1 << 16> corrupt{};
    std::memcpy(corrupt.data(), buffer.data(), 8);
    opk::StateReader bad(std::span<const std::byte>(corrupt.data(), 8));
    CHECK_FALSE(bad.ok());
}

TEST_CASE("perry-synth state round-trip renders identically", "[perry-synth][state]") {
    opk::plugins::PerrySynthPlugin source;
    source.paramChanged(perry::pCutoff, 900.0f);
    source.paramChanged(perry::pFilterEnvAmt, 80.0f);
    source.paramChanged(perry::pOsc2Detune, 12.0f);

    std::array<std::byte, 1 << 16> buffer{};
    opk::StateWriter writer(buffer);
    source.saveState(writer);
    REQUIRE(writer.finalize());
    opk::StateReader reader(std::span<const std::byte>(buffer.data(), writer.bytesWritten()));
    REQUIRE(reader.ok());

    opk::plugins::PerrySynthPlugin destination;
    REQUIRE(destination.loadState(reader));
    CHECK(renderPlugin(source, 6).hash == renderPlugin(destination, 6).hash);
}

// ------------------------------------------------------------------- midi ----
TEST_CASE("perry-synth midi notes, pitch bend, mod wheel and all-notes-off",
          "[perry-synth][midi]") {
    opk::plugins::PerrySynthPlugin plugin;
    plugin.prepare(opk::PrepareContext{kSampleRate, kBlockSize});
    std::vector<float> left(kBlockSize);
    std::vector<float> right(kBlockSize);

    auto runBlock = [&](const std::vector<opk::Event>& input) {
        std::fill(left.begin(), left.end(), 0.0f);
        std::fill(right.begin(), right.end(), 0.0f);
        float* channels[2] = {left.data(), right.data()};
        opk::EventList events;
        for (const auto& event : input) events.add(event);
        opk::ProcessContext context;
        context.sampleRate = kSampleRate;
        context.maxBlockSize = kBlockSize;
        plugin.process(context, opk::AudioBlock{channels, 2, kBlockSize}, events.view());
        float peak = 0.0f;
        for (int i = 0; i < kBlockSize; ++i) {
            REQUIRE(std::isfinite(left[static_cast<std::size_t>(i)]));
            peak = std::max(peak, std::fabs(left[static_cast<std::size_t>(i)]));
        }
        return peak;
    };

    opk::Event noteOn;
    noteOn.type = opk::EventType::NoteOn;
    noteOn.note = 60;
    noteOn.value = 0.9f;
    float notePeak = 0.0f;
    for (int block = 0; block < 8; ++block) {
        notePeak = std::max(notePeak, runBlock(block == 0 ? std::vector<opk::Event>{noteOn}
                                                         : std::vector<opk::Event>{}));
    }
    CHECK(notePeak > 0.001f);

    opk::Event bend;
    bend.type = opk::EventType::Midi;
    bend.midi = {0xE0, 0, 100};
    (void)runBlock({bend});
    CHECK(plugin.dsp().p[perry::pPitchBend] == Catch::Approx(0.5625f).margin(0.01f));
    // The MIDI value persists across blocks that carry no MIDI.
    (void)runBlock({});
    CHECK(plugin.dsp().p[perry::pPitchBend] == Catch::Approx(0.5625f).margin(0.01f));
    // ...until the host parameter moves again.
    plugin.paramChanged(perry::pPitchBend, -0.5f);
    (void)runBlock({});
    CHECK(plugin.dsp().p[perry::pPitchBend] == Catch::Approx(-0.5f));

    opk::Event wheel;
    wheel.type = opk::EventType::Midi;
    wheel.midi = {0xB0, 1, 127};
    (void)runBlock({wheel});
    CHECK(plugin.dsp().p[perry::pModWheel] == Catch::Approx(1.0f));

    opk::Event panic;
    panic.type = opk::EventType::Midi;
    panic.midi = {0xB0, 123, 0};
    CHECK(runBlock({panic}) >= 0.0f);

    opk::Event noteOff;
    noteOff.type = opk::EventType::NoteOff;
    noteOff.note = 60;
    CHECK(runBlock({noteOff}) >= 0.0f);
}

TEST_CASE("perry-synth parameter events denormalise into the DSP", "[perry-synth][params]") {
    opk::plugins::PerrySynthPlugin plugin;
    plugin.prepare(opk::PrepareContext{kSampleRate, kBlockSize});
    std::vector<float> left(kBlockSize);
    std::vector<float> right(kBlockSize);
    float* channels[2] = {left.data(), right.data()};

    opk::EventList events;
    opk::Event event;
    event.type = opk::EventType::ParamValue;
    event.param = perry::pCutoff;
    const auto& info = plugin.params().info(perry::pCutoff);
    event.value = 0.25f;
    events.add(event);

    opk::ProcessContext context;
    context.sampleRate = kSampleRate;
    context.maxBlockSize = kBlockSize;
    plugin.process(context, opk::AudioBlock{channels, 2, kBlockSize}, events.view());
    CHECK(plugin.paramValue(perry::pCutoff) ==
          Catch::Approx(info.denormalise(0.25f)).margin(0.01f));
}

// --------------------------------------------------------------- programs ----
TEST_CASE("perry-synth factory programs apply their presets", "[perry-synth][programs]") {
    opk::plugins::PerrySynthPlugin plugin;
    REQUIRE(plugin.numPrograms() == 5);
    CHECK(std::string(plugin.programName(0)) == "Init (Default)");
    CHECK(std::string(plugin.programName(1)) == "Warm Vinyl Pad");

    plugin.setProgram(2); // Pluck Bass
    CHECK(plugin.currentProgram() == 2);
    CHECK(plugin.paramValue(perry::pCutoff) == Catch::Approx(520.0f));
    CHECK(plugin.paramValue(perry::pSubLevel) == Catch::Approx(35.0f));
    CHECK(plugin.paramValue(perry::pVinylBypass) == Catch::Approx(1.0f));

    plugin.setProgram(0); // back to defaults
    CHECK(plugin.paramValue(perry::pCutoff) ==
          Catch::Approx(plugin.params().info(perry::pCutoff).defaultValue));
}

// -------------------------------------------------------------- wav slots ----
TEST_CASE("perry-synth wav loader decodes a PCM16 file", "[perry-synth][wav]") {
    const auto path = writeTestWav("opk_perry_test.wav", 480);
    std::vector<float> mono;
    double rate = 0.0;
    std::string error;
    REQUIRE(perry::loadWavMono(path.string(), mono, rate, error));
    CHECK(rate == Catch::Approx(48000.0));
    REQUIRE(mono.size() == 480);
    float peak = 0.0f;
    for (const float sample : mono) peak = std::max(peak, std::fabs(sample));
    CHECK(peak > 0.1f);

    std::string badError;
    std::vector<float> none;
    double badRate = 0.0;
    CHECK_FALSE(perry::loadWavMono(path.string() + ".missing", none, badRate, badError));
    CHECK_FALSE(badError.empty());
    std::filesystem::remove(path);
}

TEST_CASE("perry-synth ui file action loads a one-shot", "[perry-synth][wav][ui]") {
    const auto path = writeTestWav("opk_perry_ui.wav", 2400);
    opk::plugins::PerrySynthPlugin plugin;
    const std::string state = plugin.uiAction("load.oneshot", path.string());
    CHECK(state.find("opk_perry_ui") != std::string::npos);
    CHECK(state.find("\"error\":\"\"") != std::string::npos);
    plugin.paramChanged(perry::pOsEnabled, 1.0f);
    plugin.paramChanged(perry::pOsLevel, 100.0f);
    const auto result = renderPlugin(plugin, 10);
    CHECK(result.finite);
    CHECK(result.peak > 0.001f);
    std::filesystem::remove(path);
}

// --------------------------------------------------------- block handling ----
TEST_CASE("perry-synth handles mono, tiny and large blocks", "[perry-synth][blocks]") {
    opk::plugins::PerrySynthPlugin plugin;
    for (const int blockSize : {1, 32, 4096}) {
        plugin.prepare(opk::PrepareContext{kSampleRate, blockSize});
        std::vector<float> mono(static_cast<std::size_t>(blockSize));
        float* channels[1] = {mono.data()};
        opk::EventList events;
        opk::Event note;
        note.type = opk::EventType::NoteOn;
        note.note = 57;
        note.value = 0.7f;
        events.add(note);
        opk::ProcessContext context;
        context.sampleRate = kSampleRate;
        context.maxBlockSize = blockSize;
        plugin.process(context, opk::AudioBlock{channels, 1, blockSize}, events.view());
        for (const float sample : mono) CHECK(std::isfinite(sample));
        opk::ProcessContext none;
        plugin.process(none, opk::AudioBlock{}, {});
    }
}

TEST_CASE("perry-synth prepares at different sample rates", "[perry-synth][blocks]") {
    for (const double rate : {22050.0, 44100.0, 96000.0}) {
        opk::plugins::PerrySynthPlugin plugin;
        plugin.prepare(opk::PrepareContext{rate, 256});
        std::vector<float> left(256);
        std::vector<float> right(256);
        float* channels[2] = {left.data(), right.data()};
        opk::EventList events;
        opk::Event note;
        note.type = opk::EventType::NoteOn;
        note.note = 69;
        note.value = 0.8f;
        events.add(note);
        opk::ProcessContext context;
        context.sampleRate = rate;
        context.maxBlockSize = 256;
        for (int block = 0; block < 8; ++block) {
            plugin.process(context, opk::AudioBlock{channels, 2, 256}, block == 0 ? events.view() : std::span<const opk::Event>{});
            for (int i = 0; i < 256; ++i) {
                CHECK(std::isfinite(left[static_cast<std::size_t>(i)]));
                CHECK(std::isfinite(right[static_cast<std::size_t>(i)]));
            }
        }
    }
}

TEST_CASE("perry-synth meters and scope carry output", "[perry-synth][meters]") {
    opk::plugins::PerrySynthPlugin plugin;
    const auto result = renderPlugin(plugin, 4);
    CHECK(result.peak > 0.001f);
    const auto l = plugin.meters().find("out.l");
    const auto r = plugin.meters().find("out.r");
    REQUIRE(l != opk::kInvalidMeter);
    REQUIRE(r != opk::kInvalidMeter);
    CHECK(plugin.meters().value(l) > -60.0f);
    CHECK(plugin.meters().value(r) > -60.0f);

    std::array<float, opk::Scope::kCapacity * 2> frames{};
    CHECK(plugin.scope()->read(frames.data(), opk::Scope::kCapacity) > 0);
}
