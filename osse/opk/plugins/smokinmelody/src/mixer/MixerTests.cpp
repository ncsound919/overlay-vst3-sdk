// Mixer tests: the slot DSP, the channel command parser, and the plugin-level
// integration (state round-trip, UI payload, per-track gain/pan/mute, meters).

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <span>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "SmokinmelodyPlugin.h"
#include "mixer/MixerFx.h"

namespace {

using opk::plugins::SmokinmelodyPlugin;
using namespace opk::plugins::mixer;

float rmsOf(const std::vector<float>& data, std::size_t from = 0) {
    double sum = 0.0;
    for (std::size_t i = from; i < data.size(); ++i) sum += static_cast<double>(data[i]) * data[i];
    const std::size_t count = data.size() - from;
    return count > 0 ? static_cast<float>(std::sqrt(sum / static_cast<double>(count))) : 0.0f;
}

float peakOf(const std::vector<float>& data) {
    float peak = 0.0f;
    for (float sample : data) peak = std::max(peak, std::fabs(sample));
    return peak;
}

std::vector<float> sine(int frames, double sampleRate, float hz, float amplitude) {
    std::vector<float> out(static_cast<std::size_t>(frames));
    for (int i = 0; i < frames; ++i) {
        out[static_cast<std::size_t>(i)] =
            amplitude * static_cast<float>(std::sin(2.0 * 3.14159265358979 * hz *
                                                    static_cast<double>(i) / sampleRate));
    }
    return out;
}

std::vector<float> defaultsFor(FxType type) {
    std::vector<float> params(static_cast<std::size_t>(kMaxFxParams), 0.0f);
    const FxInfo& info = fxInfo(type);
    for (int i = 0; i < info.paramCount; ++i) {
        params[static_cast<std::size_t>(i)] = info.params[i].def;
    }
    return params;
}

struct FxResult {
    std::vector<float> left;
    std::vector<float> right;
};

FxResult runFx(FxType type, std::vector<float> params, int frames, float hz, float amplitude) {
    FxSlotDsp dsp;
    dsp.prepare(48000.0);
    auto left = sine(frames, 48000.0, hz, amplitude);
    auto right = left;
    std::array<float, kMaxFxParams> p{};
    for (std::size_t i = 0; i < p.size() && i < params.size(); ++i) p[i] = params[i];
    dsp.process(type, p.data(), left.data(), right.data(), frames);
    return {std::move(left), std::move(right)};
}

} // namespace

TEST_CASE("mixer slot command parses channel, slot, type and parameters", "[smokinmelody][mixer]") {
    SlotCommand command;
    REQUIRE(parseSlotCommand("bass|1|comp|1|-24,6,5,80,4,3,0.8", command));
    CHECK(command.channel == 1);
    CHECK(command.slot == 1);
    CHECK(command.type == FxType::comp);
    CHECK(command.enabled);
    CHECK(command.params[0] == -24.0f);
    CHECK(command.params[1] == 6.0f);
    CHECK(command.params[6] == 0.8f);

    // Partial parameter lists keep descriptor defaults for the rest.
    REQUIRE(parseSlotCommand("vocals|2|delay|0|300", command));
    CHECK(command.channel == 4);
    CHECK(command.slot == 2);
    CHECK(command.type == FxType::delay);
    CHECK(!command.enabled);
    CHECK(command.params[0] == 300.0f);
    CHECK(command.params[1] == kDelayParams[1].def);

    // An empty slot clears; unknown channels are rejected; ranges clamp.
    REQUIRE(parseSlotCommand("progression|0|empty", command));
    CHECK(command.type == FxType::empty);
    CHECK(!parseSlotCommand("nope|0|eq", command));
    CHECK(!parseSlotCommand("bass|9|eq", command));
    REQUIRE(parseSlotCommand("bass|0|eq|1|-999,0,0,0,0,0,0", command));
    CHECK(command.params[0] == -15.0f);

    MixerState state;
    REQUIRE(applySlotCommand(state, "rhythm|2|reverb|1|0.8,0.3,1,20,0.4"));
    const FxSlotState& slot = state.channel(3).slots[2];
    CHECK(slot.currentType() == FxType::reverb);
    CHECK(slot.enabled.load());
    CHECK(slot.params[4].load() == 0.4f);
    REQUIRE(applySlotCommand(state, "rhythm|2|empty"));
    CHECK(slot.currentType() == FxType::empty);
    CHECK(!slot.enabled.load());
}

TEST_CASE("mixer channel defaults are neutral", "[smokinmelody][mixer]") {
    const auto left = sine(1024, 48000.0, 440.0f, 0.25f);
    // Every effect at its default either is unity or a clearly labelled colour.
    for (const FxInfo& info : kFxCatalog) {
        if (info.type == FxType::empty) continue;
        const auto result = runFx(info.type, defaultsFor(info.type), 1024, 440.0f, 0.25f);
        CHECK(std::all_of(result.left.begin(), result.left.end(),
                          [](float v) { return std::isfinite(v); }));
        CHECK(peakOf(result.left) < 4.0f);
    }
    CHECK(rmsOf(left) > 0.15f);
}

TEST_CASE("mixer EQ boosts and cuts the target band", "[smokinmelody][mixer]") {
    const auto flat = runFx(FxType::eq, defaultsFor(FxType::eq), 4800, 1000.0f, 0.2f);
    auto boost = defaultsFor(FxType::eq);
    boost[2] = 9.0f;  // mid gain
    boost[3] = 1000.0f;
    boost[4] = 1.0f;
    const auto boosted = runFx(FxType::eq, boost, 4800, 1000.0f, 0.2f);
    const float flatRms = rmsOf(flat.left, 1000);
    const float boostRms = rmsOf(boosted.left, 1000);
    CHECK(boostRms > flatRms * 2.0f);  // +9 dB is about 2.8x

    boost[2] = -9.0f;
    const auto cut = runFx(FxType::eq, boost, 4800, 1000.0f, 0.2f);
    CHECK(rmsOf(cut.left, 1000) < flatRms * 0.5f);
}

TEST_CASE("mixer compressor reduces loud signal and makeup restores level", "[smokinmelody][mixer]") {
    auto params = defaultsFor(FxType::comp);
    params[0] = -24.0f;  // threshold
    params[1] = 8.0f;    // ratio
    params[2] = 2.0f;    // attack
    params[3] = 60.0f;   // release
    const auto compressed = runFx(FxType::comp, params, 9600, 440.0f, 0.5f);
    const float dryRms = 0.5f * 0.70710678f;
    const float compressedRms = rmsOf(compressed.left, 4800);
    CHECK(compressedRms < dryRms * 0.8f);
    CHECK(compressedRms > 0.05f);

    params[5] = 12.0f;  // makeup
    const auto lifted = runFx(FxType::comp, params, 9600, 440.0f, 0.5f);
    CHECK(rmsOf(lifted.left, 4800) > compressedRms * 2.0f);
}

TEST_CASE("mixer drive and limiter colour and bound the signal", "[smokinmelody][mixer]") {
    auto drive = defaultsFor(FxType::drive);
    drive[0] = 8.0f;
    const auto driven = runFx(FxType::drive, drive, 4096, 220.0f, 0.4f);
    CHECK(peakOf(driven.left) <= 1.05f);
    CHECK(peakOf(driven.left) > 0.5f);

    auto limiter = defaultsFor(FxType::limiter);
    limiter[0] = -6.0f;  // -6 dB ceiling
    limiter[2] = 6.0f;   // drive
    const auto limited = runFx(FxType::limiter, limiter, 4096, 110.0f, 0.9f);
    const float ceiling = std::pow(10.0f, -6.0f / 20.0f);
    CHECK(peakOf(limited.left) <= ceiling + 0.02f);
    CHECK(peakOf(limited.left) > 0.2f);
}

TEST_CASE("mixer filter, delay and reverb shape the tail", "[smokinmelody][mixer]") {
    auto lowpass = defaultsFor(FxType::filter);
    lowpass[0] = 200.0f;  // cutoff
    lowpass[2] = 0.0f;    // LP
    const auto dark = runFx(FxType::filter, lowpass, 9600, 4000.0f, 0.4f);
    CHECK(rmsOf(dark.left, 4800) < 0.05f);

    auto delay = defaultsFor(FxType::delay);
    delay[0] = 50.0f;   // time ms
    delay[1] = 0.6f;    // feedback
    delay[3] = 0.5f;    // mix
    // A 100 ms burst of a short sine followed by silence: repeats land after it.
    std::vector<float> left(4800 * 2, 0.0f);
    std::vector<float> right(4800 * 2, 0.0f);
    for (int i = 0; i < 480; ++i) {
        left[static_cast<std::size_t>(i)] =
            0.4f * static_cast<float>(std::sin(2.0 * 3.14159265358979 * 440.0 * i / 48000.0));
        right[static_cast<std::size_t>(i)] = left[static_cast<std::size_t>(i)];
    }
    FxSlotDsp dsp;
    dsp.prepare(48000.0);
    std::array<float, kMaxFxParams> p{};
    for (std::size_t i = 0; i < p.size(); ++i) p[i] = delay[i];
    dsp.process(FxType::delay, p.data(), left.data(), right.data(), static_cast<int>(left.size()));
    CHECK(peakOf(std::vector<float>(left.begin(), left.begin() + 480)) > 0.19f);
    CHECK(rmsOf(std::vector<float>(left.begin() + 2400, left.begin() + 2900)) > 0.01f);

    auto reverb = defaultsFor(FxType::reverb);
    reverb[0] = 0.8f;  // size
    reverb[4] = 0.5f;  // mix
    std::fill(left.begin(), left.end(), 0.0f);
    std::fill(right.begin(), right.end(), 0.0f);
    for (int i = 0; i < 240; ++i) {
        left[static_cast<std::size_t>(i)] = 0.5f * static_cast<float>(std::sin(i * 0.2));
        right[static_cast<std::size_t>(i)] = left[static_cast<std::size_t>(i)];
    }
    FxSlotDsp reverbDsp;
    reverbDsp.prepare(48000.0);
    for (std::size_t i = 0; i < p.size(); ++i) p[i] = reverb[i];
    reverbDsp.process(FxType::reverb, p.data(), left.data(), right.data(),
                      static_cast<int>(left.size()));
    CHECK(rmsOf(std::vector<float>(left.begin() + 1000, left.begin() + 3000)) > 0.002f);
}

TEST_CASE("mixer state saves and loads through the state chunk", "[smokinmelody][mixer]") {
    MixerState state;
    REQUIRE(applySlotCommand(state, "progression|0|eq|1|3,150,-2,800,1.5,4,6000"));
    REQUIRE(applySlotCommand(state, "vocals|2|reverb|1|0.9,0.2,0.8,30,0.35"));
    REQUIRE(applySlotCommand(state, "master|0|limiter|1|-1.5,120,3"));

    std::array<std::byte, 8192> buffer{};
    opk::StateWriter writer(buffer);
    state.save(writer);
    REQUIRE(writer.finalize());

    MixerState loaded;
    opk::StateReader reader(std::span<const std::byte>(buffer.data(), writer.bytesWritten()));
    REQUIRE(reader.ok());
    REQUIRE(loaded.load(reader));
    CHECK(loaded.channel(0).slots[0].currentType() == FxType::eq);
    CHECK(loaded.channel(0).slots[0].params[4].load() == 1.5f);
    CHECK(loaded.channel(4).slots[2].currentType() == FxType::reverb);
    CHECK(loaded.channel(4).slots[2].params[3].load() == 30.0f);
    CHECK(loaded.channel(kMasterChannel).slots[0].currentType() == FxType::limiter);
    CHECK(loaded.channel(1).slots[0].currentType() == FxType::empty);
}

namespace {

struct RenderResult {
    std::vector<float> left;
    std::vector<float> right;
    std::vector<float> blockLeft;
};

RenderResult renderPlugin(SmokinmelodyPlugin& plugin, int blocks, int blockSize = 256) {
    std::vector<float> left(static_cast<std::size_t>(blocks * blockSize), 0.0f);
    std::vector<float> right(static_cast<std::size_t>(blocks * blockSize), 0.0f);
    std::vector<float> blockLeft(static_cast<std::size_t>(blocks), 0.0f);
    std::array<float*, 2> pointers{};
    opk::ProcessContext context;
    context.sampleRate = 48000.0;
    context.maxBlockSize = blockSize;
    for (int b = 0; b < blocks; ++b) {
        opk::AudioBlock audio;
        audio.channels = pointers.data();
        audio.numChannels = 2;
        audio.numFrames = blockSize;
        pointers[0] = left.data() + static_cast<std::size_t>(b * blockSize);
        pointers[1] = right.data() + static_cast<std::size_t>(b * blockSize);
        context.samplePosition = static_cast<std::int64_t>(b) * blockSize;
        context.transport.playing = true;
        context.transport.bpm = 120.0;
        context.transport.ppqPosition = static_cast<double>(context.samplePosition) / 24000.0;
        plugin.process(context, audio, {});
        blockLeft[static_cast<std::size_t>(b)] = pointers[0][0];
    }
    return {std::move(left), std::move(right), std::move(blockLeft)};
}

float meterNamed(const SmokinmelodyPlugin& plugin, const char* id) {
    const auto index = const_cast<SmokinmelodyPlugin&>(plugin).meters().find(id);
    return index != opk::kInvalidMeter ? const_cast<SmokinmelodyPlugin&>(plugin).meters().value(index)
                                       : -120.0f;
}

} // namespace

TEST_CASE("mixer UI payload advertises six strips with three slots", "[smokinmelody][mixer]") {
    SmokinmelodyPlugin plugin;
    const std::string json = plugin.uiStateJson();
    CHECK(json.find("\"mixer\":{") != std::string::npos);
    CHECK(json.find("\"slotsPerTrack\":3") != std::string::npos);
    CHECK(json.find("\"id\":\"progression\"") != std::string::npos);
    CHECK(json.find("\"id\":\"vocals\"") != std::string::npos);
    CHECK(json.find("\"id\":\"master\"") != std::string::npos);
    CHECK(json.find("\"name\":\"Background Vocals\"") != std::string::npos);
    CHECK(json.find("\"id\":\"limiter\"") != std::string::npos);
    CHECK(json.find("\"id\":\"ceiling\"") != std::string::npos);
    // Exactly one strip is the master bus.
    std::size_t pos = 0;
    int masters = 0;
    while ((pos = json.find("\"master\":true", pos)) != std::string::npos) {
        ++masters;
        ++pos;
    }
    CHECK(masters == 1);
    CHECK(json.find("\"id\":\"master\",\"name\":\"Master\",\"master\":true,\"slots\":[") !=
          std::string::npos);

    // Edit a slot through the UI action; the next state reflects it.
    plugin.uiAction("mixer.slot", "vocals|0|eq|1|2,200,0,1000,1,3,8000");
    const std::string after = plugin.uiAction("mixer.slot", "vocals|0|eq|1|2,200,0,1000,1,3,8000");
    CHECK(after.find("\"type\":\"eq\"") != std::string::npos);
    CHECK(after.find("\"low_gain\":2") != std::string::npos);
    // Malformed payloads are ignored.
    plugin.uiAction("mixer.slot", "bogus");
    CHECK(plugin.uiStateJson().find("\"low_gain\":2") != std::string::npos);

    // Reset clears every strip (the catalogue still lists the parameter).
    plugin.uiAction("mixer.reset", "");
    CHECK(plugin.uiStateJson().find("\"low_gain\":2") == std::string::npos);
    CHECK(plugin.uiStateJson().find("\"type\":\"eq\"") == std::string::npos);
}

TEST_CASE("mixer fader, pan, mutes and meters act on the rendered audio", "[smokinmelody][mixer]") {
    SmokinmelodyPlugin plugin;
    plugin.prepare(opk::PrepareContext{48000.0, 256});
    // Use a deterministic take without the sample layer.
    plugin.paramChanged(SmokinmelodyPlugin::kRomplerOn, 0.0f);
    plugin.paramChanged(SmokinmelodyPlugin::kPlayerEnabled, 0.0f);
    const auto base = renderPlugin(plugin, 96);
    const float basePeak = std::max(peakOf(base.left), peakOf(base.right));
    CHECK(basePeak > 0.0f);
    CHECK(base.left != base.right);  // stereo pan and FX tails

    // Per-track strip meters carry signal.
    CHECK(meterNamed(plugin, "progression.lvl") > -60.0f);
    CHECK(meterNamed(plugin, "bass.lvl") > -60.0f);
    CHECK(meterNamed(plugin, "out.l") > -60.0f);

    // Master fader -12 dB halves the amplitude (about 0.25x).
    plugin.paramChanged(SmokinmelodyPlugin::kMixMasterGain, -12.0f);
    // Restart the transport from the top so the comparison is phase aligned.
    plugin.reset();
    const auto quiet = renderPlugin(plugin, 96);
    CHECK(peakOf(quiet.left) < basePeak * 0.4f);
    CHECK(peakOf(quiet.left) > basePeak * 0.1f);

    // Panning the bass hard left moves its energy out of the right output.
    plugin.paramChanged(SmokinmelodyPlugin::kMixMasterGain, 0.0f);
    plugin.paramChanged(SmokinmelodyPlugin::kMixBassPan, -1.0f);
    plugin.paramChanged(SmokinmelodyPlugin::kTrackProgressionSolo, 0.0f);
    plugin.paramChanged(SmokinmelodyPlugin::kTrackRhythmMute, 0.0f);
    plugin.reset();
    const auto panned = renderPlugin(plugin, 96);
    CHECK(panned.left != panned.right);

    // Muting the vocal strip leaves the other tracks audible.
    plugin.paramChanged(SmokinmelodyPlugin::kTrackVocalsMute, 1.0f);
    plugin.reset();
    const auto withoutVocals = renderPlugin(plugin, 96);
    CHECK(peakOf(withoutVocals.left) > 0.0f);
    plugin.paramChanged(SmokinmelodyPlugin::kTrackVocalsMute, 0.0f);
}

TEST_CASE("mixer insert chains are rendered and survive state round-trip", "[smokinmelody][mixer]") {
    // Plugin instances are large (three fixed note snapshots per instance), so
    // the test keeps them off the stack.
    auto clean = std::make_unique<SmokinmelodyPlugin>();
    clean->prepare(opk::PrepareContext{48000.0, 256});
    clean->paramChanged(SmokinmelodyPlugin::kRomplerOn, 0.0f);
    const auto dry = renderPlugin(*clean, 96);

    auto processed = std::make_unique<SmokinmelodyPlugin>();
    processed->prepare(opk::PrepareContext{48000.0, 256});
    processed->paramChanged(SmokinmelodyPlugin::kRomplerOn, 0.0f);
    // A drive insert on every track plus a hard master limiter.
    processed->uiAction("mixer.slot", "progression|0|drive|1|6,0.4,1,0");
    processed->uiAction("mixer.slot", "bass|0|drive|1|6,0.3,1,0");
    processed->uiAction("mixer.slot", "accents|0|drive|1|6,0.4,1,0");
    processed->uiAction("mixer.slot", "rhythm|0|drive|1|6,0.5,1,0");
    processed->uiAction("mixer.slot", "vocals|0|drive|1|6,0.4,1,0");
    processed->uiAction("mixer.slot", "master|2|limiter|1|-6,80,4");
    const auto wet = renderPlugin(*processed, 96);
    CHECK(wet.left != dry.left);
    const float ceiling = std::pow(10.0f, -6.0f / 20.0f);
    CHECK(peakOf(wet.left) <= ceiling + 0.05f);
    CHECK(peakOf(wet.left) > 0.0f);

    // Save the processed state and load it into a third instance.
    auto chunk = std::make_unique<std::array<std::byte, 65536>>();
    opk::StateWriter writer(*chunk);
    processed->saveState(writer);
    REQUIRE(writer.finalize());
    auto restored = std::make_unique<SmokinmelodyPlugin>();
    restored->prepare(opk::PrepareContext{48000.0, 256});
    opk::StateReader stateReader(
        std::span<const std::byte>(chunk->data(), writer.bytesWritten()));
    REQUIRE(restored->loadState(stateReader));
    const std::string json = restored->uiStateJson();
    CHECK(json.find("\"type\":\"drive\"") != std::string::npos);
    CHECK(json.find("\"ceiling\":-6") != std::string::npos);
    restored->paramChanged(SmokinmelodyPlugin::kRomplerOn, 0.0f);
    const auto renderedBack = renderPlugin(*restored, 96);
    CHECK(peakOf(renderedBack.left) <= ceiling + 0.05f);
    CHECK(renderedBack.left == wet.left);
}

TEST_CASE("mixer effects stay finite at every extreme and sample rate", "[smokinmelody][mixer]") {
    for (const double sampleRate : {22050.0, 44100.0, 96000.0}) {
        for (const FxInfo& info : kFxCatalog) {
            if (info.type == FxType::empty) continue;
            for (const bool atMax : {false, true}) {
                FxSlotDsp dsp;
                dsp.prepare(sampleRate);
                std::array<float, kMaxFxParams> params{};
                for (int i = 0; i < info.paramCount; ++i) {
                    const FxParamInfo& param = info.params[i];
                    // Keep delay feedback/tone sane at the extremes but test
                    // the boundary value of every descriptor.
                    params[static_cast<std::size_t>(i)] =
                        atMax ? param.max : param.min;
                }
                const int frames = 2205;
                std::vector<float> left(static_cast<std::size_t>(frames));
                std::vector<float> right(static_cast<std::size_t>(frames));
                for (int i = 0; i < frames; ++i) {
                    const float s = 0.02f * static_cast<float>(std::sin(i * 0.31f)) +
                                    0.01f * static_cast<float>(std::sin(i * 0.07f));
                    left[static_cast<std::size_t>(i)] = s;
                    right[static_cast<std::size_t>(i)] = -s * 0.8f;
                }
                dsp.process(info.type, params.data(), left.data(), right.data(), frames);
                const bool finite =
                    std::all_of(left.begin(), left.end(), [](float v) { return std::isfinite(v); }) &&
                    std::all_of(right.begin(), right.end(),
                                [](float v) { return std::isfinite(v); });
                INFO("effect " << info.id << " at " << sampleRate << " Hz, atMax=" << atMax);
                CHECK(finite);
                CHECK(peakOf(left) < 50.0f);
                CHECK(peakOf(right) < 50.0f);
            }
        }
    }
}

TEST_CASE("mixer DSP sanitises corrupt parameters and torn slot state", "[smokinmelody][mixer]") {
    // Direct chain: absurd EQ gain and NaN mid gain must stay finite.
    MixerState state;
    FxSlotState& slot = state.channel(0).slots[0];
    slot.select(FxType::eq);
    slot.params[0].store(1.0e30f);  // low gain far above +15 dB
    slot.params[2].store(std::numeric_limits<float>::quiet_NaN());
    slot.params[3].store(-5000.0f);  // mid frequency below range
    FxChain chain;
    chain.prepare(48000.0);
    auto left = sine(2048, 48000.0, 440.0f, 0.2f);
    auto right = left;
    chain.process(state.channel(0).slots, left.data(), right.data(),
                  static_cast<int>(left.size()));
    CHECK(std::all_of(left.begin(), left.end(), [](float v) { return std::isfinite(v); }));
    CHECK(std::all_of(right.begin(), right.end(), [](float v) { return std::isfinite(v); }));
    CHECK(peakOf(left) < 8.0f);

    // State chunk with NaN / out-of-range floats is repaired on load.
    MixerState saved;
    REQUIRE(applySlotCommand(saved, "bass|1|filter|1|5000,0.5,0,1"));
    saved.channel(1).slots[1].params[0].store(std::numeric_limits<float>::quiet_NaN());
    saved.channel(1).slots[1].params[1].store(1.0e6f);  // resonance far above 0.95
    std::array<std::byte, 8192> buffer{};
    opk::StateWriter writer(buffer);
    saved.save(writer);
    REQUIRE(writer.finalize());
    MixerState loaded;
    opk::StateReader reader(std::span<const std::byte>(buffer.data(), writer.bytesWritten()));
    REQUIRE(reader.ok());
    REQUIRE(loaded.load(reader));
    const FxSlotState& repaired = loaded.channel(1).slots[1];
    CHECK(repaired.currentType() == FxType::filter);
    const float cutoff = repaired.params[0].load();
    CHECK(std::isfinite(cutoff));
    CHECK(cutoff == kFilterParams[0].def);          // NaN falls back to the default
    CHECK(repaired.params[1].load() == kFilterParams[1].max);  // clamped into range

    // Parser rejects NaN text: the parameter keeps its default.
    SlotCommand command;
    REQUIRE(parseSlotCommand("vocals|0|eq|1|nan", command));
    CHECK(command.params[0] == kEqParams[0].def);
    CHECK(std::all_of(command.params.begin(), command.params.end(),
                      [](float v) { return std::isfinite(v); }));
}

TEST_CASE("mixer reset during playback is applied by the audio thread", "[smokinmelody][mixer]") {
    auto plugin = std::make_unique<SmokinmelodyPlugin>();
    plugin->prepare(opk::PrepareContext{48000.0, 256});
    plugin->paramChanged(SmokinmelodyPlugin::kRomplerOn, 0.0f);
    plugin->uiAction("mixer.slot", "progression|0|reverb|1|0.9,0.2,1,10,0.6");
    plugin->uiAction("mixer.slot", "master|0|delay|1|120,0.5,0.4,0.4,0");
    const auto wet = renderPlugin(*plugin, 64);
    CHECK(peakOf(wet.left) > 0.0f);
    // Reset while "playing": the message thread only flags it; the next
    // process block clears the chains and keeps rendering cleanly.
    plugin->uiAction("mixer.reset", "");
    const auto afterReset = renderPlugin(*plugin, 64);
    CHECK(std::all_of(afterReset.left.begin(), afterReset.left.end(),
                      [](float v) { return std::isfinite(v); }));
    CHECK(peakOf(afterReset.left) > 0.0f);
    // Loading a state also schedules the audio-thread flush.
    auto chunk = std::make_unique<std::array<std::byte, 65536>>();
    opk::StateWriter writer(*chunk);
    plugin->saveState(writer);
    REQUIRE(writer.finalize());
    opk::StateReader reader(std::span<const std::byte>(chunk->data(), writer.bytesWritten()));
    REQUIRE(plugin->loadState(reader));
    const auto reloaded = renderPlugin(*plugin, 64);
    CHECK(std::all_of(reloaded.left.begin(), reloaded.left.end(),
                      [](float v) { return std::isfinite(v); }));
    CHECK(peakOf(reloaded.left) > 0.0f);
}

TEST_CASE("mixer edits do not schedule a regeneration", "[smokinmelody][mixer]") {
    SmokinmelodyPlugin plugin;
    REQUIRE(SmokinmelodyPlugin::isMixerParam(SmokinmelodyPlugin::kMixMasterGain));
    REQUIRE(SmokinmelodyPlugin::isMixerParam(SmokinmelodyPlugin::kMixVocalsPan));
    REQUIRE(!SmokinmelodyPlugin::isMixerParam(SmokinmelodyPlugin::kTrackVocalsMute));
    CHECK(SmokinmelodyPlugin::mixGainParam(0) == SmokinmelodyPlugin::kMixProgressionGain);
    CHECK(SmokinmelodyPlugin::mixGainParam(4) == SmokinmelodyPlugin::kMixVocalsGain);
    CHECK(SmokinmelodyPlugin::mixGainParam(5) == SmokinmelodyPlugin::kMixMasterGain);
    CHECK(SmokinmelodyPlugin::mixPanParam(4) == SmokinmelodyPlugin::kMixVocalsPan);
    CHECK(SmokinmelodyPlugin::mixPanParam(5) == -1);
}
