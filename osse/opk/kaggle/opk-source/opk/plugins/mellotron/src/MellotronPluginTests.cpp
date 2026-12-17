// Host-free tests for the Mellotron OPK port.
//
// Ported from the original UI logic suite (`ui/test/logic.test.mjs`:
// midiFromName cases -> noteFromFileName; clamp/fmtMs are UI-only and have no
// C++ counterpart) plus OPK coverage: parameter surface, rack decoding,
// sample playback/pitch/half-speed/velocity, determinism, extremes, mono,
// events, voice handling, reverb tail, programs, track actions, UI state and
// state round-trip.

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "MellotronPlugin.h"
#include "mellotron/WavFile.h"

namespace {

using Plugin = opk::plugins::MellotronPlugin;
using mellotron::LoadedAudio;
using mellotron::loadWavBytes;

constexpr double kSampleRate = 48000.0;
constexpr int kBlockSize = 512;
constexpr int kTestSampleFrames = 96000; // 2 s at 48 kHz
constexpr float kPi = 3.14159265358979323846f;

// ---------------------------------------------------------------- events ----

struct TimedEvent {
    int frame = 0;
    opk::Event event;
};

opk::Event noteOn(int note, float velocity) {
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

opk::Event paramValue(int index, float normalised) {
    opk::Event event;
    event.type = opk::EventType::ParamValue;
    event.param = index;
    event.value = normalised;
    return event;
}

// --------------------------------------------------------------- rendering --

struct StereoRender {
    std::vector<float> l;
    std::vector<float> r;
};

void prepare(Plugin& plugin, double sampleRate = kSampleRate) {
    plugin.prepare(opk::PrepareContext{sampleRate, kBlockSize});
}

StereoRender render(Plugin& plugin, int frames, std::vector<TimedEvent> events = {},
                    int blockSize = kBlockSize) {
    StereoRender out;
    out.l.assign(static_cast<std::size_t>(frames), 0.0f);
    out.r.assign(static_cast<std::size_t>(frames), 0.0f);

    std::stable_sort(events.begin(), events.end(),
                     [](const TimedEvent& a, const TimedEvent& b) { return a.frame < b.frame; });

    std::size_t next = 0;
    int done = 0;
    while (done < frames) {
        const int n = std::min(blockSize, frames - done);

        opk::EventList list;
        while (next < events.size() && events[next].frame < done + n) {
            opk::Event event = events[next].event;
            event.sampleOffset = events[next].frame - done;
            list.add(event);
            ++next;
        }
        list.sortBySampleOffset();

        float* channels[2] = {out.l.data() + done, out.r.data() + done};
        opk::ProcessContext context;
        context.sampleRate = kSampleRate;
        context.maxBlockSize = blockSize;
        plugin.process(context, opk::AudioBlock{channels, 2, n}, list.view());
        done += n;
    }
    return out;
}

float peak(const std::vector<float>& samples, int from = 0, int to = -1) {
    if (to < 0) to = static_cast<int>(samples.size());
    float result = 0.0f;
    for (int i = from; i < to; ++i) result = std::max(result, std::fabs(samples[static_cast<std::size_t>(i)]));
    return result;
}

double energy(const std::vector<float>& samples, int from, int to) {
    double sum = 0.0;
    for (int i = from; i < to; ++i) {
        const double value = samples[static_cast<std::size_t>(i)];
        sum += value * value;
    }
    return sum;
}

int positiveCrossings(const std::vector<float>& samples, int from, int to) {
    int count = 0;
    for (int i = from + 1; i < to; ++i) {
        if (samples[static_cast<std::size_t>(i - 1)] <= 0.0f &&
            samples[static_cast<std::size_t>(i)] > 0.0f) {
            ++count;
        }
    }
    return count;
}

double measuredHz(const std::vector<float>& samples, int from, int to) {
    const double seconds = static_cast<double>(to - from) / kSampleRate;
    return seconds > 0.0 ? static_cast<double>(positiveCrossings(samples, from, to)) / seconds : 0.0;
}

// ------------------------------------------------------------ sample files --

struct TempDir {
    std::filesystem::path path;

    TempDir() {
        static int counter = 0;
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = std::filesystem::temp_directory_path() /
               ("opk-mellotron-" + std::to_string(stamp) + "-" + std::to_string(counter++));
        std::filesystem::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
};

void appendU16(std::vector<std::uint8_t>& bytes, std::uint16_t value) {
    bytes.push_back(static_cast<std::uint8_t>(value & 0xFF));
    bytes.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFF));
}

void appendU32(std::vector<std::uint8_t>& bytes, std::uint32_t value) {
    for (int shift = 0; shift < 32; shift += 8) {
        bytes.push_back(static_cast<std::uint8_t>((value >> shift) & 0xFF));
    }
}

void appendTag(std::vector<std::uint8_t>& bytes, const char* tag) {
    for (int i = 0; i < 4; ++i) bytes.push_back(static_cast<std::uint8_t>(tag[i]));
}

// 16-bit PCM WAV from interleaved float frames.
void writeWav(const std::filesystem::path& path, int sampleRate, int channels,
              const std::vector<float>& interleaved) {
    const int frames = static_cast<int>(interleaved.size()) / channels;
    const int dataBytes = frames * channels * 2;

    std::vector<std::uint8_t> bytes;
    appendTag(bytes, "RIFF");
    appendU32(bytes, static_cast<std::uint32_t>(36 + dataBytes));
    appendTag(bytes, "WAVE");
    appendTag(bytes, "fmt ");
    appendU32(bytes, 16);
    appendU16(bytes, 1); // PCM
    appendU16(bytes, static_cast<std::uint16_t>(channels));
    appendU32(bytes, static_cast<std::uint32_t>(sampleRate));
    appendU32(bytes, static_cast<std::uint32_t>(sampleRate * channels * 2));
    appendU16(bytes, static_cast<std::uint16_t>(channels * 2));
    appendU16(bytes, 16);
    appendTag(bytes, "data");
    appendU32(bytes, static_cast<std::uint32_t>(dataBytes));
    for (const float value : interleaved) {
        const float clamped = std::clamp(value, -1.0f, 1.0f);
        const auto pcm = static_cast<std::int16_t>(std::lround(clamped * 32767.0f));
        appendU16(bytes, static_cast<std::uint16_t>(pcm));
    }

    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()),
              static_cast<std::streamsize>(bytes.size()));
}

std::vector<float> sine(int frames, double frequency, int sampleRate, float amplitude = 0.5f) {
    std::vector<float> samples(static_cast<std::size_t>(frames));
    for (int i = 0; i < frames; ++i) {
        samples[static_cast<std::size_t>(i)] = amplitude * static_cast<float>(
            std::sin(2.0 * 3.14159265358979323846 * frequency * static_cast<double>(i) /
                     static_cast<double>(sampleRate)));
    }
    return samples;
}

// A rack folder with one mono sine WAV per note name.
std::filesystem::path makeRackFolder(const TempDir& temp, const std::string& rackName,
                                    std::initializer_list<std::pair<const char*, int>> notes,
                                    int sampleRate = 48000, double frequency = 220.0,
                                    int frames = kTestSampleFrames) {
    const std::filesystem::path dir = temp.path / rackName;
    std::filesystem::create_directories(dir);
    for (const auto& [name, midi] : notes) {
        (void)midi;
        writeWav(dir / (std::string(name) + ".wav"), sampleRate, 1, sine(frames, frequency, sampleRate));
    }
    return dir;
}

// Makes the engine neutral so pitch/level measurements are clean.
void setCleanTape(Plugin& plugin) {
    plugin.paramChanged(Plugin::kWow, 0.0f);
    plugin.paramChanged(Plugin::kFlutter, 0.0f);
    plugin.paramChanged(Plugin::kTapeWear, 0.0f);
    plugin.paramChanged(Plugin::kMechanics, 0.0f);
    plugin.paramChanged(Plugin::kDrive, 0.0f);
    plugin.paramChanged(Plugin::kReverbMix, 0.0f);
    plugin.paramChanged(Plugin::kTone, 1.0f);
    plugin.paramChanged(Plugin::kAttack, 0.0f);
    plugin.paramChanged(Plugin::kRelease, 5000.0f);
}

// ------------------------------------------------------------- state bytes --

struct StateBytes {
    std::vector<std::byte> bytes;
    std::size_t size = 0;

    explicit StateBytes(const Plugin& plugin) : bytes(8192) {
        opk::StateWriter writer(std::span<std::byte>(bytes.data(), bytes.size()));
        plugin.saveState(writer);
        REQUIRE(writer.ok());
        REQUIRE(writer.finalize());
        size = writer.bytesWritten();
    }

    std::span<const std::byte> view() const { return {bytes.data(), size}; }
};

} // namespace

// ------------------------------------------------------------ parameters ----

TEST_CASE("mellotron registers the original parameter surface", "[mellotron]") {
    Plugin plugin;
    REQUIRE(plugin.params().size() == Plugin::kNumParams);
    CHECK(plugin.params().size() == 20);

    // Exact createLayout() order, ranges and defaults.
    struct Expected {
        const char* id;
        float min;
        float max;
        float def;
    };
    const Expected expected[] = {
        {"rack", 0.0f, 9.0f, 0.0f},          {"mixa", 0.0f, 1.0f, 1.0f},
        {"mixb", 0.0f, 1.0f, 0.0f},          {"mixc", 0.0f, 1.0f, 0.0f},
        {"tone", 0.0f, 1.0f, 0.62f},         {"volume", 0.0f, 1.5f, 0.82f},
        {"pitch", -1.0f, 1.0f, 0.0f},        {"wow", 0.0f, 1.0f, 0.12f},
        {"flutter", 0.0f, 1.0f, 0.08f},      {"attack", 0.0f, 2000.0f, 18.0f},
        {"release", 5.0f, 5000.0f, 260.0f},  {"tapewear", 0.0f, 1.0f, 0.18f},
        {"mechanics", 0.0f, 1.0f, 0.12f},    {"spread", 0.0f, 1.0f, 0.35f},
        {"detune", 0.0f, 1.0f, 0.08f},       {"drive", 0.0f, 1.0f, 0.15f},
        {"reverbmix", 0.0f, 1.0f, 0.18f},    {"reverbsize", 0.0f, 1.0f, 0.55f},
        {"velocityamt", 0.0f, 1.0f, 0.75f},  {"halfspeed", 0.0f, 1.0f, 0.0f},
    };
    for (int i = 0; i < Plugin::kNumParams; ++i) {
        INFO("parameter " << i << " (" << expected[i].id << ")");
        const opk::ParamInfo& info = plugin.params().info(i);
        CHECK(info.id == expected[i].id);
        CHECK(info.min == expected[i].min);
        CHECK(info.max == expected[i].max);
        CHECK(info.defaultValue == expected[i].def);
        CHECK(plugin.paramValue(i) == expected[i].def);
    }
    CHECK(plugin.params().info(Plugin::kRack).kind == synth_foundation::ParamKind::Choice);
    CHECK(plugin.params().info(Plugin::kHalfSpeed).kind == synth_foundation::ParamKind::Bool);

    CHECK(plugin.meters().size() == 2);
    CHECK(plugin.meters().find("out.l") != opk::kInvalidMeter);
    CHECK(plugin.meters().find("out.r") != opk::kInvalidMeter);
    CHECK(plugin.info().uniqueId == opk::generated::kPluginUniqueId);
    CHECK(plugin.info().isInstrument);
}

TEST_CASE("mellotron parameter ids are permanent lowercase schema ids", "[mellotron]") {
    Plugin plugin;
    for (int i = 0; i < Plugin::kNumParams; ++i) {
        const std::string id(plugin.params().info(i).id);
        REQUIRE(!id.empty());
        CHECK(id.front() >= 'a');
        CHECK(id.front() <= 'z');
        for (const char c : id) {
            CHECK(((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '.' ||
                   c == '-'));
        }
        CHECK(opk::stableParamId(id) == plugin.params().stableId(i));
    }
}

// ---------------------------------------------- original UI logic tests ----

TEST_CASE("mellotron note names parse like the original UI", "[mellotron][original]") {
    const std::pair<const char*, int> cases[] = {
        {"A2-3.wav", 45}, {"Bb2.wav", 46}, {"B2-3.wav", 47}, {"C3-3.wav", 48},
        {"C#3-3.wav", 49}, {"G2.wav", 43}, {"F5.wav", 77}, {"A#4.wav", 70},
        {"D#3.wav", 51}, {"Eb3.wav", 51}, {"Gb4.wav", 66},
    };
    for (const auto& [name, expected] : cases) {
        INFO(name);
        CHECK(mellotron::noteFromFileName(name) == expected);
    }
}

TEST_CASE("mellotron note names reject bad names", "[mellotron][original]") {
    for (const char* name : {"kick.wav", "", "H2.wav", "C.wav", "README.txt", "FX.wav"}) {
        INFO(name);
        CHECK(mellotron::noteFromFileName(name) == -1);
    }
}

TEST_CASE("mellotron note names cover the full G2-F5 range", "[mellotron][original]") {
    const char* names[] = {"G2",  "G#2", "A2",  "A#2", "B2",  "C3",  "C#3", "D3",  "D#3",
                           "E3",  "F3",  "F#3", "G3",  "G#3", "A3",  "A#3", "B3",  "C4",
                           "C#4", "D4",  "D#4", "E4",  "F4",  "F#4", "G4",  "G#4", "A4",
                           "A#4", "B4",  "C5",  "C#5", "D5",  "D#5", "E5",  "F5"};
    int midi = 43;
    for (const char* name : names) {
        INFO(name);
        CHECK(mellotron::noteFromFileName(std::string(name) + ".wav") == midi);
        ++midi;
    }
    CHECK(midi - 1 == 77);
}

// ------------------------------------------------------------ sample racks --

TEST_CASE("mellotron decodes rack folders into sorted zones", "[mellotron]") {
    TempDir temp;
    const auto dir = makeRackFolder(temp, "MK2 Violins", {{"G3", 55}, {"C3", 48}, {"C4", 60}});

    Plugin plugin;
    CHECK(plugin.loadedRackCount() == 0);
    CHECK(plugin.loadRackFromDir(0, dir));
    CHECK(plugin.loadedRackCount() == 1);
    CHECK(plugin.sampleCount() == 3);
    CHECK(plugin.statusText().find("Loaded") == 0);
    CHECK(plugin.lastSamplePath() == dir.string());

    const auto* set = plugin.liveRackSet();
    REQUIRE(set != nullptr);
    REQUIRE(set->rack(0) != nullptr);
    REQUIRE(set->rack(0)->zones.size() == 3);
    CHECK(set->rack(0)->zones[0].rootNote == 48);
    CHECK(set->rack(0)->zones[1].rootNote == 55);
    CHECK(set->rack(0)->zones[2].rootNote == 60);
    CHECK(set->rack(0)->zones[0].data.size() == static_cast<std::size_t>(kTestSampleFrames));
    CHECK(set->rack(0)->zones[0].sourceRate == 48000.0);
    CHECK_FALSE(set->loaded(1));
}

TEST_CASE("mellotron loads a base folder of rack subfolders", "[mellotron]") {
    TempDir temp;
    makeRackFolder(temp, "MK2 Violins", {{"C3", 48}});
    makeRackFolder(temp, "Cello", {{"C3", 48}, {"G3", 55}});
    makeRackFolder(temp, "M300B", {{"C4", 60}});

    Plugin plugin;
    CHECK(plugin.loadRacksFromBase(temp.path) == 3);
    CHECK(plugin.loadedRackCount() == 3);
    CHECK(plugin.sampleCount() == 4);

    plugin.clearRacks();
    CHECK(plugin.loadedRackCount() == 0);
    CHECK(plugin.sampleCount() == 0);
}

TEST_CASE("mellotron missing rack folder reports and stays silent", "[mellotron]") {
    TempDir temp;
    Plugin plugin;
    CHECK_FALSE(plugin.loadRackFromDir(0, temp.path / "does not exist"));
    CHECK(plugin.statusText().find("missing") != std::string::npos);
    const StereoRender out = [&] {
        prepare(plugin);
        return render(plugin, 512, {{0, noteOn(60, 1.0f)}});
    }();
    CHECK(peak(out.l) == 0.0f);
}

TEST_CASE("mellotron wav decoder rejects garbage", "[mellotron]") {
    const std::uint8_t garbage[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
    const LoadedAudio audio = loadWavBytes(garbage, sizeof(garbage));
    CHECK_FALSE(audio.ok());
}

// ------------------------------------------------------------- playback ----

TEST_CASE("mellotron plays a loaded note", "[mellotron]") {
    TempDir temp;
    makeRackFolder(temp, "MK2 Violins", {{"C4", 60}});
    Plugin plugin;
    REQUIRE(plugin.loadRackFromDir(0, temp.path / "MK2 Violins"));
    prepare(plugin);

    const StereoRender out = render(plugin, 8192, {{0, noteOn(60, 0.9f)}});
    CHECK(peak(out.l) > 0.01f);
    CHECK(peak(out.r) > 0.01f);
    for (const float value : out.l) CHECK(std::isfinite(value));
}

TEST_CASE("mellotron falls back to a loaded rack", "[mellotron]") {
    TempDir temp;
    makeRackFolder(temp, "MK2 Violins", {{"C4", 60}});
    Plugin plugin;
    REQUIRE(plugin.loadRackFromDir(2, temp.path / "MK2 Violins"));
    plugin.paramChanged(Plugin::kRack, 5.0f); // no samples in rack 5
    prepare(plugin);
    const StereoRender out = render(plugin, 4096, {{0, noteOn(60, 1.0f)}});
    CHECK(peak(out.l) > 0.01f);
}

TEST_CASE("mellotron pitch tracks the played note", "[mellotron]") {
    TempDir temp;
    makeRackFolder(temp, "MK2 Violins", {{"C4", 60}}, 48000, 220.0);
    Plugin plugin;
    REQUIRE(plugin.loadRackFromDir(0, temp.path / "MK2 Violins"));
    setCleanTape(plugin);
    prepare(plugin);

    const StereoRender root = render(plugin, 16384, {{0, noteOn(60, 0.8f)}});
    const StereoRender octave = render(plugin, 16384, {{0, noteOn(72, 0.8f)}});
    const double hzRoot = measuredHz(root.l, 4096, 16000);
    const double hzOctave = measuredHz(octave.l, 4096, 16000);
    INFO("root " << hzRoot << " Hz, octave " << hzOctave << " Hz");
    CHECK(hzRoot == Catch::Approx(220.0).epsilon(0.02));
    CHECK(hzOctave / hzRoot == Catch::Approx(2.0).epsilon(0.02));
}

TEST_CASE("mellotron resamples by source rate", "[mellotron]") {
    TempDir temp;
    // A 220 Hz sine recorded at 24 kHz played at root inside a 48 kHz host must
    // stay at 220 Hz: the playback increment is sourceRate / sampleRate. If the
    // engine ignored the source rate it would play at 440 Hz.
    makeRackFolder(temp, "MK2 Violins", {{"C4", 60}}, 24000, 220.0);
    Plugin plugin;
    REQUIRE(plugin.loadRackFromDir(0, temp.path / "MK2 Violins"));
    setCleanTape(plugin);
    prepare(plugin);

    const StereoRender out = render(plugin, 16384, {{0, noteOn(60, 0.8f)}});
    const double hz = measuredHz(out.l, 4096, 16000);
    INFO("measured " << hz << " Hz");
    CHECK(hz == Catch::Approx(220.0).epsilon(0.03));
}

TEST_CASE("mellotron half speed drops one octave", "[mellotron]") {
    TempDir temp;
    makeRackFolder(temp, "MK2 Violins", {{"C4", 60}}, 48000, 220.0);
    Plugin plugin;
    REQUIRE(plugin.loadRackFromDir(0, temp.path / "MK2 Violins"));
    setCleanTape(plugin);
    plugin.paramChanged(Plugin::kHalfSpeed, 1.0f);
    prepare(plugin);

    const StereoRender out = render(plugin, 16384, {{0, noteOn(60, 0.8f)}});
    const double hz = measuredHz(out.l, 4096, 16000);
    INFO("measured " << hz << " Hz");
    CHECK(hz == Catch::Approx(110.0).epsilon(0.03));
}

TEST_CASE("mellotron pitch parameter bends two semitones", "[mellotron]") {
    TempDir temp;
    makeRackFolder(temp, "MK2 Violins", {{"C4", 60}}, 48000, 220.0);
    Plugin plugin;
    REQUIRE(plugin.loadRackFromDir(0, temp.path / "MK2 Violins"));
    setCleanTape(plugin);
    plugin.paramChanged(Plugin::kPitch, 1.0f);
    prepare(plugin);

    const StereoRender out = render(plugin, 16384, {{0, noteOn(60, 0.8f)}});
    const double hz = measuredHz(out.l, 4096, 16000);
    const double expected = 220.0 * std::pow(2.0, 2.0 / 12.0);
    INFO("measured " << hz << " Hz, expected " << expected);
    CHECK(hz == Catch::Approx(expected).epsilon(0.02));
}

TEST_CASE("mellotron velocity amount shapes the level", "[mellotron]") {
    TempDir temp;
    makeRackFolder(temp, "MK2 Violins", {{"C4", 60}}, 48000, 220.0);
    Plugin plugin;
    REQUIRE(plugin.loadRackFromDir(0, temp.path / "MK2 Violins"));
    setCleanTape(plugin);

    plugin.paramChanged(Plugin::kVelocityAmt, 1.0f);
    prepare(plugin);
    const StereoRender loud = render(plugin, 4096, {{0, noteOn(60, 1.0f)}});
    plugin.reset();
    const StereoRender soft = render(plugin, 4096, {{0, noteOn(60, 0.2f)}});
    CHECK(peak(soft.l) / peak(loud.l) == Catch::Approx(0.2f).margin(0.05f));

    plugin.paramChanged(Plugin::kVelocityAmt, 0.0f);
    plugin.reset();
    const StereoRender loudFlat = render(plugin, 4096, {{0, noteOn(60, 1.0f)}});
    plugin.reset();
    const StereoRender softFlat = render(plugin, 4096, {{0, noteOn(60, 0.2f)}});
    CHECK(peak(softFlat.l) == Catch::Approx(peak(loudFlat.l)));
}

TEST_CASE("mellotron release envelope fades the voice", "[mellotron]") {
    TempDir temp;
    makeRackFolder(temp, "MK2 Violins", {{"C4", 60}});
    Plugin plugin;
    REQUIRE(plugin.loadRackFromDir(0, temp.path / "MK2 Violins"));
    prepare(plugin);
    render(plugin, 2048, {{0, noteOn(60, 1.0f)}});
    CHECK(plugin.engine().activeVoiceCount() == 1);
    render(plugin, 48000, {{0, noteOff(60)}});
    CHECK(plugin.engine().activeVoiceCount() == 0);
}

TEST_CASE("mellotron all notes off clears the voices", "[mellotron]") {
    TempDir temp;
    makeRackFolder(temp, "MK2 Violins", {{"C4", 60}});
    Plugin plugin;
    REQUIRE(plugin.loadRackFromDir(0, temp.path / "MK2 Violins"));
    prepare(plugin);
    render(plugin, 1024, {{0, noteOn(60, 1.0f)}, {0, noteOn(64, 1.0f)}});
    CHECK(plugin.engine().activeVoiceCount() == 2);
    render(plugin, 512, {{0, cc(123, 0)}});
    CHECK(plugin.engine().activeVoiceCount() == 0);
}

TEST_CASE("mellotron steals voices beyond sixteen", "[mellotron]") {
    TempDir temp;
    makeRackFolder(temp, "MK2 Violins", {{"C4", 60}});
    Plugin plugin;
    REQUIRE(plugin.loadRackFromDir(0, temp.path / "MK2 Violins"));
    prepare(plugin);
    std::vector<TimedEvent> events;
    for (int i = 0; i < 24; ++i) events.push_back({0, noteOn(48 + i, 1.0f)});
    render(plugin, 1024, events);
    CHECK(plugin.engine().activeVoiceCount() <= 16);
    CHECK(plugin.engine().activeVoiceCount() > 0);
}

TEST_CASE("mellotron reverb leaves a tail after the note", "[mellotron]") {
    TempDir temp;
    makeRackFolder(temp, "MK2 Violins", {{"C4", 60}});
    Plugin plugin;
    REQUIRE(plugin.loadRackFromDir(0, temp.path / "MK2 Violins"));
    setCleanTape(plugin);
    plugin.paramChanged(Plugin::kReverbMix, 1.0f);
    plugin.paramChanged(Plugin::kReverbSize, 0.9f);
    plugin.paramChanged(Plugin::kRelease, 5.0f);
    prepare(plugin);

    render(plugin, 4096, {{0, noteOn(60, 1.0f)}});
    const StereoRender tail = render(plugin, 16384, {{0, noteOff(60)}});
    CHECK(energy(tail.l, 8192, 16384) > 1e-6);
}

TEST_CASE("mellotron mono host path folds L/R", "[mellotron]") {
    TempDir temp;
    makeRackFolder(temp, "MK2 Violins", {{"C4", 60}});

    Plugin stereo;
    REQUIRE(stereo.loadRackFromDir(0, temp.path / "MK2 Violins"));
    setCleanTape(stereo);
    prepare(stereo);
    const StereoRender out = render(stereo, 4096, {{0, noteOn(60, 1.0f)}});

    Plugin mono;
    REQUIRE(mono.loadRackFromDir(0, temp.path / "MK2 Violins"));
    setCleanTape(mono);
    prepare(mono);
    std::vector<float> folded(4096, 0.0f);
    opk::EventList list;
    list.add(noteOn(60, 1.0f));
    float* channels[1] = {folded.data()};
    opk::ProcessContext context;
    context.sampleRate = kSampleRate;
    context.maxBlockSize = kBlockSize;
    mono.process(context, opk::AudioBlock{channels, 1, 4096}, list.view());

    CHECK(peak(folded) > 0.01f);
    for (int i = 0; i < 4096; ++i) {
        CHECK(folded[static_cast<std::size_t>(i)] ==
              Catch::Approx(0.5f * (out.l[static_cast<std::size_t>(i)] +
                                    out.r[static_cast<std::size_t>(i)]))
                  .margin(1e-7f));
    }
}

// ----------------------------------------------------------- determinism ----

TEST_CASE("mellotron renders deterministically", "[mellotron]") {
    TempDir temp;
    makeRackFolder(temp, "MK2 Violins", {{"C3", 48}, {"G3", 55}, {"C4", 60}});

    auto run = [&](Plugin& plugin) {
        REQUIRE(plugin.loadRackFromDir(0, temp.path / "MK2 Violins"));
        prepare(plugin);
        return render(plugin, 8192,
                      {{0, noteOn(60, 0.9f)},
                       {700, noteOn(67, 0.6f)},
                       {1500, noteOff(60)},
                       {2500, noteOn(72, 0.7f)},
                       {6000, noteOff(67)}});
    };

    Plugin first;
    Plugin second;
    const StereoRender a = run(first);
    const StereoRender b = run(second);
    REQUIRE(a.l.size() == b.l.size());
    CHECK(std::memcmp(a.l.data(), b.l.data(), a.l.size() * sizeof(float)) == 0);
    CHECK(std::memcmp(a.r.data(), b.r.data(), a.r.size() * sizeof(float)) == 0);
}

TEST_CASE("mellotron reset replays the same render", "[mellotron]") {
    TempDir temp;
    makeRackFolder(temp, "MK2 Violins", {{"C4", 60}});
    Plugin plugin;
    REQUIRE(plugin.loadRackFromDir(0, temp.path / "MK2 Violins"));
    setCleanTape(plugin); // no reverb tail: reset() keeps the reverb buffers
    prepare(plugin);

    const auto events = std::vector<TimedEvent>{{0, noteOn(60, 0.8f)}, {2000, noteOff(60)}};
    const StereoRender a = render(plugin, 8192, events);
    plugin.reset();
    const StereoRender b = render(plugin, 8192, events);
    CHECK(std::memcmp(a.l.data(), b.l.data(), a.l.size() * sizeof(float)) == 0);
}

// -------------------------------------------------------------- extremes ----

TEST_CASE("mellotron survives parameter extremes", "[mellotron]") {
    TempDir temp;
    makeRackFolder(temp, "MK2 Violins", {{"C2", 36}, {"C4", 60}, {"C7", 96}});
    Plugin plugin;
    REQUIRE(plugin.loadRackFromDir(0, temp.path / "MK2 Violins"));
    prepare(plugin);

    auto setAll = [&](float fraction) {
        for (int i = 0; i < Plugin::kNumParams; ++i) {
            const opk::ParamInfo& info = plugin.params().info(i);
            plugin.paramChanged(i, info.min + fraction * (info.max - info.min));
        }
    };

    for (const float fraction : {0.0f, 1.0f, 0.5f}) {
        INFO("fraction " << fraction);
        setAll(fraction);
        plugin.reset();
        const StereoRender out =
            render(plugin, 24000, {{0, noteOn(36, 1.0f)}, {0, noteOn(60, 0.6f)}, {0, noteOn(96, 0.3f)}});
        bool finite = true;
        float maximum = 0.0f;
        for (const float value : out.l) {
            finite = finite && std::isfinite(value);
            maximum = std::max(maximum, std::fabs(value));
        }
        for (const float value : out.r) {
            finite = finite && std::isfinite(value);
            maximum = std::max(maximum, std::fabs(value));
        }
        CHECK(finite);
        CHECK(maximum < 200.0f);
    }
}

// ---------------------------------------------------------------- events ----

TEST_CASE("mellotron parameter events drive paramValue", "[mellotron]") {
    Plugin plugin;
    prepare(plugin);
    const float normalised = 0.25f;
    render(plugin, 64, {{0, paramValue(Plugin::kTone, normalised)}});
    CHECK(plugin.paramValue(Plugin::kTone) ==
          Catch::Approx(plugin.params().info(Plugin::kTone).denormalise(normalised)));
}

TEST_CASE("mellotron paramChanged clamps to the parameter range", "[mellotron]") {
    Plugin plugin;
    CHECK(plugin.paramValue(Plugin::kVolume) == 0.82f);
    plugin.paramChanged(Plugin::kVolume, 99.0f);
    CHECK(plugin.paramValue(Plugin::kVolume) == 1.5f);
    plugin.paramChanged(Plugin::kVolume, -99.0f);
    CHECK(plugin.paramValue(Plugin::kVolume) == 0.0f);
}

// -------------------------------------------------------------- programs ----

TEST_CASE("mellotron programs recall the factory presets", "[mellotron]") {
    Plugin plugin;
    REQUIRE(plugin.numPrograms() == 14);
    CHECK(std::string(plugin.programName(0)) == "3 Violins Classic");
    CHECK(std::string(plugin.programName(13)) == "Tape Cathedral Choir");

    // Volume is preserved across a program change, like applyPreset().
    plugin.paramChanged(Plugin::kVolume, 1.1f);
    plugin.setProgram(6); // Haunted Choir
    CHECK(plugin.currentProgram() == 6);
    CHECK(plugin.paramValue(Plugin::kRack) == 3.0f);
    CHECK(plugin.paramValue(Plugin::kMixA) == Catch::Approx(0.6f));
    CHECK(plugin.paramValue(Plugin::kMixB) == Catch::Approx(0.8f));
    CHECK(plugin.paramValue(Plugin::kMixC) == Catch::Approx(0.5f));
    CHECK(plugin.paramValue(Plugin::kPitch) == Catch::Approx(-0.04f));
    CHECK(plugin.paramValue(Plugin::kVolume) == Catch::Approx(1.1f));

    // Untouched parameters return to their defaults.
    plugin.setProgram(0);
    CHECK(plugin.paramValue(Plugin::kSpread) ==
          Catch::Approx(plugin.params().info(Plugin::kSpread).defaultValue));
}

// ------------------------------------------------------------ UI bridge ----

TEST_CASE("mellotron track actions set the A/B/C mix", "[mellotron]") {
    Plugin plugin;
    CHECK(plugin.uiAction("track.ab", "") != "");
    CHECK(plugin.paramValue(Plugin::kMixA) == 1.0f);
    CHECK(plugin.paramValue(Plugin::kMixB) == Catch::Approx(0.55f));
    CHECK(plugin.paramValue(Plugin::kMixC) == 0.0f);

    plugin.uiAction("track.bc", "");
    CHECK(plugin.paramValue(Plugin::kMixA) == 0.0f);
    CHECK(plugin.paramValue(Plugin::kMixB) == Catch::Approx(0.55f));
    CHECK(plugin.paramValue(Plugin::kMixC) == 1.0f);

    plugin.uiAction("track.c", "");
    CHECK(plugin.paramValue(Plugin::kMixC) == 1.0f);
}

TEST_CASE("mellotron UI state reports the sample library", "[mellotron]") {
    TempDir temp;
    makeRackFolder(temp, "MK2 Violins", {{"C3", 48}, {"C4", 60}});
    Plugin plugin;
    const std::string empty = plugin.uiStateJson();
    CHECK(empty.find("\"loadedRacks\":0") != std::string::npos);

    plugin.uiAction("samples.load", (temp.path / "MK2 Violins" / "C3.wav").string());
    const std::string loaded = plugin.uiStateJson();
    CHECK(loaded.find("\"loadedRacks\":1") != std::string::npos);
    CHECK(loaded.find("\"samples\":2") != std::string::npos);
    CHECK(loaded.find("Loaded MK2 Violins") != std::string::npos);

    plugin.uiAction("samples.clear", "");
    CHECK(plugin.uiStateJson().find("\"loadedRacks\":0") != std::string::npos);
}

// ----------------------------------------------------------------- state ----

TEST_CASE("mellotron state round-trips every parameter", "[mellotron]") {
    Plugin source;
    for (int i = 0; i < Plugin::kNumParams; ++i) {
        const opk::ParamInfo& info = source.params().info(i);
        source.paramChanged(i, info.min + 0.37f * (info.max - info.min));
    }

    const StateBytes state(source);
    Plugin restored;
    opk::StateReader reader(state.view());
    REQUIRE(reader.ok());
    REQUIRE(restored.loadState(reader));
    for (int i = 0; i < Plugin::kNumParams; ++i) {
        INFO(std::string(restored.params().info(i).id));
        CHECK(restored.paramValue(i) == source.paramValue(i));
    }
}

TEST_CASE("mellotron state keeps the sample library path", "[mellotron]") {
    TempDir temp;
    makeRackFolder(temp, "MK2 Violins", {{"C3", 48}});
    Plugin source;
    REQUIRE(source.loadRackFromDir(0, temp.path / "MK2 Violins"));

    const StateBytes state(source);
    Plugin restored;
    opk::StateReader reader(state.view());
    REQUIRE(reader.ok());
    REQUIRE(restored.loadState(reader));
    CHECK(restored.loadedRackCount() == 1);
    CHECK(restored.sampleCount() == 1);
}

TEST_CASE("mellotron state rejects corrupt chunks and unknown versions", "[mellotron]") {
    Plugin source;
    source.paramChanged(Plugin::kTone, 0.9f);
    StateBytes state(source);

    std::vector<std::byte> corrupt(state.bytes.begin(),
                                   state.bytes.begin() + static_cast<std::ptrdiff_t>(state.size));
    corrupt.back() ^= std::byte{0x5A};
    opk::StateReader corruptReader(corrupt);
    CHECK_FALSE(corruptReader.ok());

    // A valid OPK chunk whose Mellotron payload version is newer than this build.
    std::vector<std::byte> futureBytes(256);
    opk::StateWriter futureWriter(futureBytes);
    futureWriter.writeU32(0x314C454Du); // "MEL1"
    futureWriter.writeU32(2);           // unknown future version
    futureWriter.writeU32(0);
    REQUIRE(futureWriter.finalize());
    opk::StateReader futureReader(futureBytes);
    REQUIRE(futureReader.ok());
    Plugin target;
    CHECK_FALSE(target.loadState(futureReader));
}

TEST_CASE("mellotron state migrates a legacy count-first payload", "[mellotron]") {
    Plugin source;
    source.paramChanged(Plugin::kTone, 0.42f);

    std::vector<std::byte> legacyBytes(256);
    opk::StateWriter writer(legacyBytes);
    writer.writeU32(1); // count
    writer.writeU64(source.params().stableId(Plugin::kTone));
    writer.writeF32(0.42f);
    REQUIRE(writer.finalize());

    opk::StateReader reader(legacyBytes);
    REQUIRE(reader.ok());
    Plugin restored;
    REQUIRE(restored.loadState(reader));
    CHECK(restored.paramValue(Plugin::kTone) == 0.42f);
}
