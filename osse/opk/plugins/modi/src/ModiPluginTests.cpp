// Host-free tests for the Modi OPK port (core DSP regression net + the
// performance surface: programs, CC automation, state sections, scope).
//
// Covers the pure-DSP cases from Modi's tests/dsp_test.cpp blocks 1, 2, 4, 5,
// 8, 10-14, 16-18, and the whole analog-character suite from
// tests/analog_test.cpp, adapted to drive the plugin through opk::Plugin
// (PrepareContext{48000,512}) instead of the bare engine. Engine-internal
// probes (activeVoices()) become output probes. Blocks 4, 5, 10 and 11
// exercise the vendored oscillator, ladder, FX filter and saturator directly
// because the plugin does not expose those classes as isolated units.
//
// Plus OPK-specific checks: parameter count/order, state round-trip,
// determinism, mono fold-down, sustain, all-notes-off and pitch bend.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "ModiPlugin.h"

namespace {

using Plugin = opk::plugins::ModiPlugin;

constexpr double kSampleRate = 48000.0;
constexpr int kBlockSize = 512;
constexpr float kPi = 3.14159265358979323846f;

// ---------------------------------------------------------------- events ----

struct TimedEvent {
    int frame = 0;
    opk::Event event;
};

opk::Event noteOn(int offset, int note, float velocity) {
    opk::Event e;
    e.type = opk::EventType::NoteOn;
    e.sampleOffset = offset;
    e.note = static_cast<std::int16_t>(note);
    e.value = velocity;
    return e;
}

opk::Event noteOff(int offset, int note) {
    opk::Event e;
    e.type = opk::EventType::NoteOff;
    e.sampleOffset = offset;
    e.note = static_cast<std::int16_t>(note);
    return e;
}

opk::Event cc(int offset, int number, int value) {
    opk::Event e;
    e.type = opk::EventType::Midi;
    e.sampleOffset = offset;
    e.midi = {static_cast<std::uint8_t>(0xB0), static_cast<std::uint8_t>(number),
              static_cast<std::uint8_t>(value)};
    return e;
}

opk::Event pitchWheel(int offset, int value14) {
    opk::Event e;
    e.type = opk::EventType::Midi;
    e.sampleOffset = offset;
    e.midi = {static_cast<std::uint8_t>(0xE0), static_cast<std::uint8_t>(value14 & 0x7F),
              static_cast<std::uint8_t>((value14 >> 7) & 0x7F)};
    return e;
}

// --------------------------------------------------------------- render -----

struct StereoRender {
    std::vector<float> l;
    std::vector<float> r;
};

void prepare(Plugin& plugin, double sampleRate = kSampleRate, int blockSize = kBlockSize) {
    plugin.prepare(opk::PrepareContext{sampleRate, blockSize});
}

// Renders `frames` samples through the plugin in blocks of `blockSize`, placing
// each timed event at its sample offset inside the right block.
StereoRender render(Plugin& plugin, int frames, std::vector<TimedEvent> events = {},
                    int blockSize = kBlockSize, double sampleRate = kSampleRate) {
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
        context.sampleRate = sampleRate;
        context.maxBlockSize = blockSize;
        plugin.process(context, opk::AudioBlock{channels, 2, n}, list.view());
        done += n;
    }
    return out;
}

// Mono host path: one output channel.
std::vector<float> renderMono(Plugin& plugin, int frames,
                              std::vector<TimedEvent> events = {}) {
    std::vector<float> mono(static_cast<std::size_t>(frames), 0.0f);
    std::stable_sort(events.begin(), events.end(),
                     [](const TimedEvent& a, const TimedEvent& b) { return a.frame < b.frame; });
    std::size_t next = 0;
    int done = 0;
    while (done < frames) {
        const int n = std::min(kBlockSize, frames - done);
        opk::EventList list;
        while (next < events.size() && events[next].frame < done + n) {
            opk::Event event = events[next].event;
            event.sampleOffset = events[next].frame - done;
            list.add(event);
            ++next;
        }
        list.sortBySampleOffset();
        float* channels[1] = {mono.data() + done};
        opk::ProcessContext context;
        context.sampleRate = kSampleRate;
        context.maxBlockSize = kBlockSize;
        plugin.process(context, opk::AudioBlock{channels, 1, n}, list.view());
        done += n;
    }
    return mono;
}

// ---------------------------------------------------------------- probes ----

float peakOf(const std::vector<float>& v) {
    float p = 0.0f;
    for (float x : v) p = std::max(p, std::fabs(x));
    return p;
}

double meanOf(const std::vector<float>& v) {
    double s = 0.0;
    for (float x : v) s += x;
    return s / static_cast<double>(std::max<std::size_t>(1, v.size()));
}

double rmsOf(const std::vector<float>& v) {
    double s = 0.0;
    for (float x : v) s += static_cast<double>(x) * x;
    return std::sqrt(s / static_cast<double>(std::max<std::size_t>(1, v.size())));
}

double rmsDiff(const std::vector<float>& a, const std::vector<float>& b) {
    double acc = 0.0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        const double d = static_cast<double>(a[i]) - b[i];
        acc += d * d;
    }
    return std::sqrt(acc / static_cast<double>(a.size()));
}

bool finiteBounded(const std::vector<float>& v, float lim, float& peak) {
    peak = 0.0f;
    for (float x : v) {
        if (!std::isfinite(x)) return false;
        peak = std::max(peak, std::fabs(x));
    }
    return peak <= lim;
}

void set(Plugin& plugin, int param, float value) { plugin.paramChanged(param, value); }

// The analog suite's "base patch", expressed through the plugin parameters.
void basePatch(Plugin& plugin) {
    set(plugin, Plugin::kOsc1Wave, 1);   // Saw
    set(plugin, Plugin::kOsc2Wave, 1);   // Saw
    set(plugin, Plugin::kOsc3Wave, 2);   // Square
    set(plugin, Plugin::kFilterCutoff, 6000);
    set(plugin, Plugin::kFilterRes, 0.3f);
    set(plugin, Plugin::kFilterDrive, 0.2f);
    set(plugin, Plugin::kFilterEnv, 0.4f);
    set(plugin, Plugin::kAenvAttack, 0.004f);
    set(plugin, Plugin::kAenvDecay, 0.2f);
    set(plugin, Plugin::kAenvSustain, 0.8f);
    set(plugin, Plugin::kAenvRelease, 0.35f);
    set(plugin, Plugin::kFenvAttack, 0.004f);
    set(plugin, Plugin::kFenvDecay, 0.3f);
    set(plugin, Plugin::kFenvSustain, 0.4f);
    set(plugin, Plugin::kFenvRelease, 0.3f);
    set(plugin, Plugin::kMasterVolume, 0.8f);
}

} // namespace

// ===========================================================================
// dsp_test.cpp block 1: stress - all extremes, 8-voice chord + stolen voices,
// odd block sizes. (Engine probe "activeVoices()==8" is covered by the voice
// cap inside the engine; here the audible contract is finite, bounded output.)
// ===========================================================================
TEST_CASE("modi stress: extreme params and a 12-note chord stay finite and bounded",
          "[modi][stress]") {
    Plugin plugin;
    set(plugin, Plugin::kFilterRes, 1);
    set(plugin, Plugin::kFilterCutoff, 20000);
    set(plugin, Plugin::kFilterDrive, 1);
    set(plugin, Plugin::kMasterVolume, 1);
    set(plugin, Plugin::kMixNoise, 1);
    set(plugin, Plugin::kAnalogDrift, 1);
    set(plugin, Plugin::kFilterEnv, 1);
    set(plugin, Plugin::kFilterKeytrack, 1);
    set(plugin, Plugin::kMixOsc1, 1);
    set(plugin, Plugin::kMixOsc2, 1);
    set(plugin, Plugin::kMixOsc3, 1);
    for (int i = 0; i < 3; ++i) {
        // p.octave[i] = i - 1, p.wave[i] = i % 4 (fine cents 1/2 via the params;
        // osc 1 fine is fixed at 0 by syncParams, as in the original engine).
        set(plugin, Plugin::kOsc1Range + i, static_cast<float>(i + 1));
        set(plugin, Plugin::kOsc1Wave + i, static_cast<float>(i % 4));
    }
    set(plugin, Plugin::kOsc2Freq, 100);
    set(plugin, Plugin::kOsc3Freq, 100);
    set(plugin, Plugin::kAenvAttack, 0.001f);
    set(plugin, Plugin::kAenvSustain, 1);
    set(plugin, Plugin::kFenvSustain, 1);
    prepare(plugin);

    std::vector<TimedEvent> notes;
    for (int n = 0; n < 12; ++n) notes.push_back({0, noteOn(0, 24 + n * 8, 1.0f)});

    std::vector<float> allL, allR;
    const int blocks[] = {1, 7, 33, 64, 511};
    int pos = 0;
    int blockIndex = 0;
    bool first = true;
    while (pos < 48000) {
        const int n = std::min(blocks[blockIndex % 5], 48000 - pos);
        const auto chunk = render(plugin, n, first ? notes : std::vector<TimedEvent>{}, n);
        allL.insert(allL.end(), chunk.l.begin(), chunk.l.end());
        allR.insert(allR.end(), chunk.r.begin(), chunk.r.end());
        pos += n;
        ++blockIndex;
        first = false;
    }

    float pkL = 0.0f;
    float pkR = 0.0f;
    CHECK(finiteBounded(allL, 1.0f, pkL));
    CHECK(finiteBounded(allR, 1.0f, pkR));
    INFO("peak L " << pkL << " R " << pkR);
}

// ===========================================================================
// dsp_test.cpp block 2: release returns all voices to idle; sustain holds and
// frees notes. The engine probe becomes a silence/audibility probe.
// ===========================================================================
TEST_CASE("modi voices free themselves after release and obey sustain", "[modi][voices]") {
    Plugin plugin;
    set(plugin, Plugin::kAenvRelease, 0.05f);
    prepare(plugin);

    render(plugin, 4800, {{0, noteOn(0, 60, 1)}, {0, noteOn(0, 64, 1)}});
    render(plugin, 4800, {{0, noteOff(0, 60)}, {0, noteOff(0, 64)}});
    StereoRender tail;
    for (int i = 0; i < 20; ++i) tail = render(plugin, 4800);
    CHECK(peakOf(tail.l) < 1.0e-3f); // output floor only: voices are idle

    render(plugin, 4800, {{0, noteOn(0, 60, 1)}});
    render(plugin, 4800, {{0, cc(0, 64, 127)}});
    render(plugin, 4800, {{0, noteOff(0, 60)}});
    const StereoRender held = render(plugin, 4800);
    CHECK(peakOf(held.l) > 0.01f); // sustain pedal holds the note

    render(plugin, 4800, {{0, cc(0, 64, 0)}});
    StereoRender quiet;
    for (int i = 0; i < 20; ++i) quiet = render(plugin, 4800);
    CHECK(peakOf(quiet.l) < 1.0e-3f); // pedal release frees the note
}

// ===========================================================================
// dsp_test.cpp block 4: waveform sanity (peak / DC) at low frequency.
// Pure DSP: the plugin does not expose ms::Osc, so the vendored class is used.
// ===========================================================================
TEST_CASE("modi oscillator waveforms are bounded, DC-free and full amplitude",
          "[modi][dsp]") {
    const double fs = 48000;
    for (int w = 0; w < 4; ++w) {
        ms::Osc o;
        o.reset(0.0f);
        const float dt = 110.0f / static_cast<float>(fs);
        double sum = 0;
        float mn = 9, mx = -9;
        for (int i = 0; i < 48000 * 2; ++i) {
            const float x = o.next(dt, w);
            if (i > 48000) {
                sum += x;
                mn = std::min(mn, x);
                mx = std::max(mx, x);
            }
        }
        INFO("wave " << w << " min " << mn << " max " << mx << " mean " << sum / 48000);
        CHECK(std::fabs(sum / 48000) < 0.02);
        CHECK(mx <= 1.01f);
        CHECK(mn >= -1.01f);
        CHECK(mx - mn > 1.2f);
    }
}

// ===========================================================================
// dsp_test.cpp block 5: filter gain sweep and -24 dB/oct slope; bounded
// self-oscillation at max resonance. Pure DSP on the vendored ms::Ladder.
// ===========================================================================
TEST_CASE("modi ladder filter is stable and self-oscillates at max resonance",
          "[modi][dsp]") {
    const double fs = 48000;
    for (float res : {0.0f, 0.5f, 0.9f}) {
        ms::Ladder l;
        l.set(5000.0f, res, 0.0f, static_cast<float>(fs));
        double e2 = 0, ei = 0;
        for (int i = 0; i < 48000; ++i) {
            const float x = 0.1f * std::sin(2 * kPi * 200.0f * static_cast<float>(i) /
                                           static_cast<float>(fs));
            const float y = l.process(x);
            if (i > 24000) {
                e2 += y * y;
                ei += x * x;
            }
        }
        INFO("res " << res << " passband gain " << 10 * std::log10(e2 / ei) << " dB");
        CHECK(std::isfinite(e2));
    }

    ms::Ladder l;
    l.set(1000.0f, 1.0f, 0.0f, static_cast<float>(fs));
    float mx = 0;
    bool ok = true;
    for (int i = 0; i < 96000; ++i) {
        const float y = l.process(i == 0 ? 0.01f : 0.0f);
        if (!std::isfinite(y)) ok = false;
        mx = std::max(mx, std::fabs(y));
    }
    INFO("self-osc peak " << mx);
    CHECK(ok);
    CHECK(mx < 2.0f);
    CHECK(mx > 0.05f);
}

// ===========================================================================
// dsp_test.cpp block 18: sample-rate soak - 10 s per supported rate, finite
// and audible. Through the plugin, prepared at each rate.
// ===========================================================================
TEST_CASE("modi 10 s soak at every supported sample rate is finite and audible",
          "[modi][soak]") {
    const double rates[] = {44100.0, 48000.0, 88200.0, 96000.0};
    for (double r : rates) {
        Plugin plugin;
        set(plugin, Plugin::kFilterCutoff, 5000);
        set(plugin, Plugin::kFilterRes, 0.4f);
        set(plugin, Plugin::kFilterEnv, 0.5f);
        prepare(plugin, r, 1024);

        const int total = static_cast<int>(r * 10.0);
        const auto out = render(plugin, total,
                                {{0, noteOn(0, 57, 0.9f)}, {0, noteOn(0, 64, 0.9f)}}, 1024, r);
        bool bad = false;
        float pk = 0.0f;
        for (int i = 0; i < total; ++i) {
            if (!std::isfinite(out.l[static_cast<std::size_t>(i)]) ||
                !std::isfinite(out.r[static_cast<std::size_t>(i)])) {
                bad = true;
            }
            pk = std::max(pk, std::fabs(out.l[static_cast<std::size_t>(i)]));
        }
        INFO("rate " << r << " peak " << pk);
        CHECK(!bad);
        CHECK(pk > 0.005f);
        CHECK(pk <= 1.01f);
    }
}

// ===========================================================================
// analog_test.cpp 1: exponential VCA - the release is a straight line in dB.
// ===========================================================================
TEST_CASE("modi release is dB-linear (exponential VCA)", "[modi][analog]") {
    Plugin plugin;
    basePatch(plugin);
    set(plugin, Plugin::kAenvSustain, 1);
    set(plugin, Plugin::kAenvRelease, 0.4f);
    prepare(plugin);

    render(plugin, 48000, {{0, noteOn(0, 57, 1)}}); // settle at sustain
    const auto rel = render(plugin, 48000 * 2, {{0, noteOff(0, 57)}});

    std::vector<double> db;
    for (int w = 0; w < 8; ++w) {
        double acc = 0.0;
        for (int i = 0; i < 2400; ++i) {
            const double x = rel.l[static_cast<std::size_t>(w * 2400 + i)];
            acc += x * x;
        }
        db.push_back(10.0 * std::log10(std::max(1e-12, acc / 2400.0)));
    }

    double sx = 0, sy = 0, sxx = 0, sxy = 0;
    const double n = static_cast<double>(db.size());
    for (int i = 0; i < static_cast<int>(db.size()); ++i) {
        sx += i;
        sy += db[static_cast<std::size_t>(i)];
        sxx += static_cast<double>(i) * i;
        sxy += static_cast<double>(i) * db[static_cast<std::size_t>(i)];
    }
    const double slope = (n * sxy - sx * sy) / (n * sxx - sx * sx);
    const double icpt = (sy - slope * sx) / n;
    double resid = 0.0;
    for (int i = 0; i < static_cast<int>(db.size()); ++i) {
        const double fit = icpt + slope * i;
        resid += (db[static_cast<std::size_t>(i)] - fit) * (db[static_cast<std::size_t>(i)] - fit);
    }
    const double rmsResid = std::sqrt(resid / n);

    INFO("slope " << slope << " dB/window, residual " << rmsResid << " dB");
    CHECK(slope < -2.0);
    CHECK(rmsResid < 3.0);
}

// ===========================================================================
// analog_test.cpp 2: supply sag - a chord is compressed, not 8x one voice.
// ===========================================================================
TEST_CASE("modi eight-voice chord is compressed by the supply and output stage",
          "[modi][analog]") {
    auto measure = [](int notes) {
        Plugin plugin;
        basePatch(plugin);
        set(plugin, Plugin::kFilterCutoff, 12000);
        set(plugin, Plugin::kFilterRes, 0.1f);
        prepare(plugin);
        std::vector<TimedEvent> events;
        for (int i = 0; i < notes; ++i) events.push_back({0, noteOn(0, 48 + i * 4, 1)});
        const auto out = render(plugin, 48000, events);
        return peakOf(out.l);
    };
    const float one = measure(1);
    const float eight = measure(8);
    const float ratio = eight / std::max(1e-6f, one);
    INFO("single " << one << ", eight-voice chord " << eight << ", ratio " << ratio);
    CHECK(eight <= 1.0001f);
    CHECK(ratio < 4.0f);
    CHECK(ratio > 1.3f);
}

// ===========================================================================
// analog_test.cpp 3: DC blocking + rails at extreme settings.
// ===========================================================================
TEST_CASE("modi extreme patch holds the rails and stays DC free", "[modi][analog]") {
    Plugin plugin;
    basePatch(plugin);
    set(plugin, Plugin::kFilterDrive, 1);
    set(plugin, Plugin::kFilterRes, 1);
    set(plugin, Plugin::kFilterCutoff, 20000);
    set(plugin, Plugin::kMixNoise, 1);
    set(plugin, Plugin::kAnalogDrift, 1);
    set(plugin, Plugin::kMasterVolume, 1);
    set(plugin, Plugin::kMixOsc1, 1);
    set(plugin, Plugin::kMixOsc2, 1);
    set(plugin, Plugin::kMixOsc3, 1);
    prepare(plugin);

    const auto out = render(plugin, 48000 * 2,
                            {{0, noteOn(0, 36, 1)}, {0, noteOn(0, 48, 1)}, {0, noteOn(0, 60, 1)}});
    const std::vector<float> tail(out.l.begin() + 48000, out.l.end());
    INFO("peak " << peakOf(out.l) << ", mean " << meanOf(tail));
    CHECK(peakOf(out.l) <= 1.0001f);
    CHECK(std::fabs(meanOf(tail)) < 0.01);
}

// ===========================================================================
// analog_test.cpp 4: component tolerance - two voices on the same note differ.
// ===========================================================================
TEST_CASE("modi voices differ because component tolerance is live", "[modi][analog]") {
    auto renderOne = [](int seedBias) {
        Plugin plugin;
        basePatch(plugin);
        set(plugin, Plugin::kAnalogDrift, 1);
        set(plugin, Plugin::kAenvSustain, 1);
        set(plugin, Plugin::kAenvRelease, 5);
        prepare(plugin);
        std::vector<TimedEvent> events;
        for (int i = 0; i < seedBias; ++i) events.push_back({0, noteOn(0, i, 0.01f)});
        for (int i = 0; i < seedBias; ++i) events.push_back({0, noteOff(0, i)});
        events.push_back({0, noteOn(0, 60, 1)});
        return render(plugin, 24000, events).l;
    };
    const auto a = renderOne(0);
    const auto b = renderOne(1);
    double diff = 0.0;
    for (std::size_t i = 0; i < a.size(); ++i) diff += std::fabs(a[i] - b[i]);
    diff /= static_cast<double>(a.size());
    INFO("mean |voiceA - voiceB| = " << diff);
    CHECK(diff > 1.0e-4);
}

// ===========================================================================
// analog_test.cpp 5: determinism - the same event sequence renders identically.
// ===========================================================================
TEST_CASE("modi identical event sequences render bit-identically", "[modi][determinism]") {
    auto run = [] {
        Plugin plugin;
        basePatch(plugin);
        set(plugin, Plugin::kAnalogDrift, 0.7f);
        prepare(plugin);
        auto out = render(plugin, 12000, {{0, noteOn(0, 60, 0.9f)}, {0, noteOn(0, 64, 0.7f)}});
        const auto tail = render(plugin, 12000, {{0, noteOff(0, 60)}});
        out.l.insert(out.l.end(), tail.l.begin(), tail.l.end());
        out.r.insert(out.r.end(), tail.r.begin(), tail.r.end());
        return out.l;
    };
    const auto a = run();
    const auto b = run();
    CHECK(a == b);
    INFO("rms " << rmsOf(a));
    CHECK(rmsOf(a) > 0.005);
}

// ===========================================================================
// OPK: the parameter table keeps the engine's all[] order and count.
// ===========================================================================
TEST_CASE("modi registers all 169 parameters in all[] order", "[modi][params]") {
    Plugin plugin;
    CHECK(Plugin::kNumParams == 169);
    CHECK(plugin.params().size() == 169);
    // Spot-check the order at both ends of ParameterIDs::all[].
    CHECK(plugin.params().info(Plugin::kOsc1Range).id == "osc1_range");
    CHECK(plugin.params().info(Plugin::kHpfCutoff).id == "hpf_cutoff");
    CHECK(plugin.params().info(Plugin::kNumParams - 1).id == "hpf_cutoff");
    // Choice parameters are index ranges.
    CHECK(plugin.params().info(Plugin::kOsc1Range).kind ==
          synth_foundation::ParamKind::Choice);
    CHECK(plugin.params().info(Plugin::kOsc1Range).max == 4.0f);
    CHECK(plugin.params().info(Plugin::kSynthMode).max == 4.0f);
    CHECK(plugin.params().info(Plugin::kArpRate).max == 7.0f);
}

// ===========================================================================
// OPK: state round-trip. Every parameter is saved as stableId + plain value.
// ===========================================================================
TEST_CASE("modi state round-trips every parameter", "[modi][state]") {
    Plugin source;
    std::array<float, Plugin::kNumParams> expected{};
    for (int i = 0; i < Plugin::kNumParams; ++i) {
        const auto& info = source.params().info(i);
        const float value =
            info.min + (info.max - info.min) * (0.25f + 0.5f * static_cast<float>(i % 7) / 6.0f);
        expected[static_cast<std::size_t>(i)] = value;
        source.paramChanged(i, value);
    }

    std::array<std::byte, 16384> buffer{};
    opk::StateWriter writer(buffer);
    source.saveState(writer);
    REQUIRE(writer.finalize());

    opk::StateReader reader(std::span<const std::byte>(buffer.data(), writer.bytesWritten()));
    REQUIRE(reader.ok());

    Plugin destination;
    REQUIRE(destination.loadState(reader));
    for (int i = 0; i < Plugin::kNumParams; ++i) {
        INFO("parameter " << i << " (" << destination.params().info(i).id << ")");
        CHECK(destination.paramValue(i) ==
              Catch::Approx(expected[static_cast<std::size_t>(i)]).margin(1.0e-6));
    }
}

// ===========================================================================
// OPK: a mono output host gets the fold-down of the stereo render.
// ===========================================================================
TEST_CASE("modi mono output is the fold-down of the stereo render", "[modi][mono]") {
    Plugin stereo;
    prepare(stereo);
    const auto s = render(stereo, 4096, {{0, noteOn(0, 57, 1)}});

    Plugin mono;
    prepare(mono);
    const auto m = renderMono(mono, 4096, {{0, noteOn(0, 57, 1)}});

    REQUIRE(m.size() == s.l.size());
    float worst = 0.0f;
    for (std::size_t i = 0; i < m.size(); ++i) {
        worst = std::max(worst, std::fabs(m[i] - 0.5f * (s.l[i] + s.r[i])));
    }
    INFO("worst mono fold error " << worst);
    CHECK(worst < 1.0e-6f);
}

// ===========================================================================
// OPK: note handling - pitch bend, all-notes-off.
// ===========================================================================
TEST_CASE("modi pitch bend changes the render", "[modi][midi]") {
    Plugin a;
    prepare(a);
    const auto plain = render(a, 8192, {{0, noteOn(0, 57, 1)}});

    Plugin b;
    prepare(b);
    const auto bent = render(
        b, 8192, {{0, noteOn(0, 57, 1)}, {2048, pitchWheel(0, 16383)}});

    CHECK(rmsDiff(plain.l, bent.l) > 1.0e-4);
}

TEST_CASE("modi all-notes-off (CC123) releases every voice", "[modi][midi]") {
    Plugin plugin;
    set(plugin, Plugin::kAenvRelease, 0.05f);
    prepare(plugin);

    render(plugin, 4800, {{0, noteOn(0, 60, 1)}, {0, noteOn(0, 67, 1)}});
    render(plugin, 4800, {{0, cc(0, 123, 0)}});
    StereoRender tail;
    for (int i = 0; i < 20; ++i) tail = render(plugin, 4800);
    CHECK(peakOf(tail.l) < 1.0e-3f);
}

// ===========================================================================
// dsp_test.cpp block 8: the full FX rack - filter, saturation, phaser,
// flanger, delay and reverb all enabled at once - stays finite and bounded.
// Through the plugin, so the FX chain is the one the host actually hears.
// ===========================================================================
TEST_CASE("modi full FX rack stays finite and bounded", "[modi][fx]") {
    Plugin plugin;
    set(plugin, Plugin::kFxFilterOn, 1);
    set(plugin, Plugin::kFxFilterType, 0);
    set(plugin, Plugin::kFxFilterCutoff, 3200);
    set(plugin, Plugin::kFxFilterRes, 0.35f);
    set(plugin, Plugin::kFxFilterDrive, 0.3f);
    set(plugin, Plugin::kFxSatOn, 1);
    set(plugin, Plugin::kFxSatMode, 0);
    set(plugin, Plugin::kFxSatDrive, 0.4f);
    set(plugin, Plugin::kFxSatTone, 0.6f);
    set(plugin, Plugin::kFxPhaserOn, 1);
    set(plugin, Plugin::kFxPhaserRate, 0.75f);
    set(plugin, Plugin::kFxPhaserDepth, 0.65f);
    set(plugin, Plugin::kFxPhaserFb, 0.35f);
    set(plugin, Plugin::kFxFlangerOn, 1);
    set(plugin, Plugin::kFxFlangerRate, 0.35f);
    set(plugin, Plugin::kFxFlangerDepth, 0.5f);
    set(plugin, Plugin::kFxFlangerFb, 0.4f);
    set(plugin, Plugin::kFxDelayOn, 1);
    set(plugin, Plugin::kFxDelayTime, 0.28f);
    set(plugin, Plugin::kFxDelayFeedback, 0.42f);
    set(plugin, Plugin::kFxDelayTone, 0.65f);
    set(plugin, Plugin::kFxReverbOn, 1);
    set(plugin, Plugin::kFxReverbSize, 0.55f);
    set(plugin, Plugin::kFxReverbDamp, 0.5f);
    prepare(plugin);

    const auto out = render(plugin, 48000, {{0, noteOn(0, 60, 0.85f)}});
    float pkL = 0.0f;
    float pkR = 0.0f;
    CHECK(finiteBounded(out.l, 1.0f, pkL));
    CHECK(finiteBounded(out.r, 1.0f, pkR));
    INFO("FX rack render peak L: " << pkL << " R: " << pkR);
}

// ===========================================================================
// dsp_test.cpp block 10: the FX state-variable filter passes the band, rolls
// off like its label and is stable at max cutoff / resonance / drive.
// Pure DSP on the vendored ms::FxFilter: the plugin is an instrument with no
// input to probe the FX in isolation, so the unit under test is the class.
// ===========================================================================
TEST_CASE("modi FX filter models match their labels and stay stable at extremes",
          "[modi][dsp][fx]") {
    const double fs = kSampleRate;
    auto gainDb = [&](int type, float cutoff, float freq, float res, float drive) -> float {
        ms::FxFilter f;
        double ei = 0.0;
        double eo = 0.0;
        const int n = 48000;
        for (int i = 0; i < n; ++i) {
            const float x =
                0.05f * std::sin(2 * kPi * freq * static_cast<float>(i) / static_cast<float>(fs));
            float yl = 0.0f;
            float yr = 0.0f;
            f.process(x, x, type, cutoff, 18000.f, 20.f, res, drive, 1.f,
                      static_cast<float>(fs), yl, yr);
            if (i > n / 2) {
                ei += static_cast<double>(x) * x;
                eo += static_cast<double>(yl) * yl;
            }
        }
        return static_cast<float>(10.0 * std::log10(eo / ei));
    };

    const float pass = gainDb(0, 2000.f, 200.f, 0.f, 0.f);
    const float stop = gainDb(0, 2000.f, 8000.f, 0.f, 0.f);
    INFO("FX 'Beasty 24dB' @2 kHz: 200 Hz " << pass << " dB, 8 kHz " << stop << " dB");
    CHECK(pass > -3.f);
    CHECK(pass < 1.5f);
    CHECK(stop < -15.f);

    // Every named model must behave like its label:
    //   0 Beasty 24dB / 1 TB-303 / 2 SEM -> lowpass (cut highs)
    //   3 MS-20 -> highpass into lowpass (band-limited: cuts both ends)
    //   4 Juno HPF -> highpass (cut lows)
    for (int type = 0; type <= 4; ++type) {
        const float lowG = gainDb(type, 2000.f, 200.f, 0.3f, 0.f);
        const float midG = gainDb(type, 2000.f, 900.f, 0.3f, 0.f);
        const float highG = gainDb(type, 2000.f, 8000.f, 0.3f, 0.f);
        INFO("model " << type << ": 200 Hz " << lowG << " dB, 900 Hz " << midG
                      << " dB, 8 kHz " << highG << " dB");
        if (type <= 2) {
            CHECK(highG < lowG - 6.f);
        } else if (type == 3) {
            CHECK(lowG < midG - 6.f);
            CHECK(highG < midG - 6.f);
        } else {
            CHECK(lowG < highG - 6.f);
        }
    }

    // Max cutoff + max resonance + max drive must not ring up or go non-finite.
    for (int type = 0; type <= 4; ++type) {
        ms::FxFilter hot;
        bool ok = true;
        float mx = 0.0f;
        for (int i = 0; i < 96000; ++i) {
            const float x = (i == 0) ? 0.9f : 0.0f;
            float yl = 0.0f;
            float yr = 0.0f;
            hot.process(x, x, type, 0.45f * static_cast<float>(fs), 18000.f, 20.f, 1.f, 1.f,
                        1.f, static_cast<float>(fs), yl, yr);
            if (!std::isfinite(yl)) {
                ok = false;
                break;
            }
            mx = std::max(mx, std::fabs(yl));
        }
        INFO("model " << type << " extreme-resonance peak " << mx);
        CHECK(ok);
        CHECK(mx < 4.f);
    }
}

// ===========================================================================
// dsp_test.cpp block 11: saturation modes are transparent at zero drive,
// bounded / level-matched / distinct at full drive. Pure DSP on FxSaturation,
// for the same reason as block 10.
// ===========================================================================
TEST_CASE("modi saturation modes are level-matched, bounded and distinct",
          "[modi][dsp][fx]") {
    const float fs = static_cast<float>(kSampleRate);
    enum Mode { Tape = 0, Tube = 1, Fuzz = 2, Overdrive = 3 };
    auto runMode = [&](int mode, float drive, std::vector<float>& out) -> float {
        ms::FxSaturation s;
        out.assign(4800, 0.0f);
        float peak = 0.0f;
        for (int i = 0; i < 4800; ++i) {
            const float x = 0.7f * std::sin(2.f * kPi * 220.f * static_cast<float>(i) / fs);
            float l = 0.0f;
            float r = 0.0f;
            s.process(x, x, drive, 0.65f, 1.f, mode, fs, l, r);
            out[static_cast<std::size_t>(i)] = l;
            peak = std::max(peak, std::fabs(l));
        }
        return peak;
    };

    // At drive 0 every mode is still near the input level (no mode jumps in volume).
    const int modes[] = {Tape, Tube, Fuzz, Overdrive};
    for (int m : modes) {
        std::vector<float> o;
        const float pk = runMode(m, 0.f, o);
        INFO("sat mode " << m << " @drive 0: peak " << pk << " (in 0.700)");
        CHECK(pk > 0.55f);
        CHECK(pk < 1.02f);
    }

    // At full drive the four modes must sound different and stay bounded.
    std::vector<float> t, u, f, d;
    const float pt = runMode(Tape, 0.95f, t);
    const float pu = runMode(Tube, 0.95f, u);
    const float pf = runMode(Fuzz, 0.95f, f);
    const float po = runMode(Overdrive, 0.95f, d);
    const double spread = std::max(std::max(rmsDiff(t, u), rmsDiff(t, f)),
                                  std::max(rmsDiff(t, d), rmsDiff(u, d)));
    INFO("sat mode peaks tape " << pt << " tube " << pu << " fuzz " << pf << " od " << po
                                << ", max rms spread " << spread);
    CHECK(pt < 1.15f);
    CHECK(pu < 1.15f);
    CHECK(pf < 1.15f);
    CHECK(po < 1.15f);
    const float loudest = std::max(std::max(pt, pu), std::max(pf, po));
    const float quietest = std::min(std::min(pt, pu), std::min(pf, po));
    CHECK(loudest / std::max(1e-3f, quietest) < 1.8f);
    CHECK(spread > 0.02);
}

// ===========================================================================
// dsp_test.cpp block 12: five synthesis modes - finite, bounded and audibly
// distinct. Through the plugin.
// ===========================================================================
TEST_CASE("modi synthesis modes render finite, bounded and distinct audio",
          "[modi][synth]") {
    auto runMode = [](int mode, std::vector<float>& l) -> float {
        Plugin plugin;
        set(plugin, Plugin::kSynthMode, static_cast<float>(mode));
        set(plugin, Plugin::kAenvAttack, 0.005f);
        set(plugin, Plugin::kAenvDecay, 0.2f);
        set(plugin, Plugin::kAenvSustain, 0.8f);
        set(plugin, Plugin::kAenvRelease, 0.2f);
        set(plugin, Plugin::kFilterEnv, 0.6f);
        set(plugin, Plugin::kFilterCutoff, 6000);
        set(plugin, Plugin::kMixOsc1, 1);
        set(plugin, Plugin::kOsc1Wave, 0);
        set(plugin, Plugin::kFmRatio, 2);
        set(plugin, Plugin::kFmIndex, 0.5f);
        set(plugin, Plugin::kHarmCount, 6);
        set(plugin, Plugin::kHarmTilt, 0.5f);
        set(plugin, Plugin::kFoldAmount, 0.6f);
        set(plugin, Plugin::kUniVoices, 5);
        set(plugin, Plugin::kUniDetune, 0.4f);
        prepare(plugin, kSampleRate, 256);
        const auto out = render(plugin, 24576, {{0, noteOn(0, 57, 1)}}, 256);
        l = out.l;
        float pk = 0.0f;
        for (float x : l) {
            if (!std::isfinite(x)) return -1.0f;
            pk = std::max(pk, std::fabs(x));
        }
        return pk;
    };

    std::vector<std::vector<float>> outs(5);
    for (int m = 0; m < 5; ++m) {
        const float pk = runMode(m, outs[static_cast<std::size_t>(m)]);
        INFO("synth mode " << m << ": peak " << pk);
        CHECK(pk > 0.0f);
        CHECK(pk <= 1.01f);
    }
    double minSpread = 1e9;
    for (int i = 0; i < 5; ++i)
        for (int j = i + 1; j < 5; ++j)
            minSpread = std::min(minSpread,
                                 rmsDiff(outs[static_cast<std::size_t>(i)],
                                         outs[static_cast<std::size_t>(j)]));
    INFO("min pairwise rms difference " << minSpread);
    CHECK(minSpread > 0.002);
}

// ===========================================================================
// dsp_test.cpp block 13: combinator modes - Layer / Ring / Fold / Split all
// render, stay bounded and differ from plain layering. Through the plugin.
// ===========================================================================
TEST_CASE("modi combinator modes render bounded and differ from layering",
          "[modi][synth]") {
    auto runComb = [](bool on, int mode, std::vector<float>& l) -> float {
        Plugin plugin;
        set(plugin, Plugin::kCombOn, on ? 1.0f : 0.0f);
        set(plugin, Plugin::kCombMode, static_cast<float>(mode));
        set(plugin, Plugin::kCombBalance, 0.5f);
        set(plugin, Plugin::kCombDetune, 0.3f);
        set(plugin, Plugin::kCombSpread, 0.5f);
        set(plugin, Plugin::kMixOsc1, 1);
        set(plugin, Plugin::kOsc1Wave, 0);
        set(plugin, Plugin::kAenvAttack, 0.005f);
        set(plugin, Plugin::kAenvSustain, 0.9f);
        set(plugin, Plugin::kFilterCutoff, 8000);
        prepare(plugin, kSampleRate, 256);
        const auto out = render(plugin, 24576, {{0, noteOn(0, 45, 1)}}, 256);
        l = out.l;
        float pk = 0.0f;
        for (float x : l) {
            if (!std::isfinite(x)) return -1.0f;
            pk = std::max(pk, std::fabs(x));
        }
        return pk;
    };

    std::vector<std::vector<float>> outs(4);
    for (int m = 0; m < 4; ++m) {
        const float pk = runComb(true, m, outs[static_cast<std::size_t>(m)]);
        INFO("combinator mode " << m << ": peak " << pk);
        CHECK(pk > 0.0f);
        CHECK(pk <= 1.01f);
    }
    for (int m = 1; m < 4; ++m) {
        const double diff = rmsDiff(outs[0], outs[static_cast<std::size_t>(m)]);
        INFO("mode " << m << " vs Layer rms difference " << diff);
        CHECK(diff > 0.002);
    }
}

// ===========================================================================
// dsp_test.cpp block 14: the XY pad - the X axis changes each tested
// destination (0-3). Through the plugin.
// ===========================================================================
TEST_CASE("modi XY pad X axis changes every tested destination", "[modi][synth]") {
    auto runXY = [](float x, int dst, std::vector<float>& l) -> float {
        Plugin plugin;
        set(plugin, Plugin::kXyX, x);
        set(plugin, Plugin::kXyXAmt, 1.0f);
        set(plugin, Plugin::kXyXDst, static_cast<float>(dst));
        set(plugin, Plugin::kXyY, 0.5f);
        set(plugin, Plugin::kXyYAmt, 0.0f);
        set(plugin, Plugin::kMixOsc1, 1);
        set(plugin, Plugin::kOsc1Wave, 0);
        set(plugin, Plugin::kFilterCutoff, 3000);
        set(plugin, Plugin::kAenvAttack, 0.005f);
        set(plugin, Plugin::kAenvSustain, 0.9f);
        prepare(plugin, kSampleRate, 256);
        const auto out = render(plugin, 24576, {{0, noteOn(0, 48, 1)}}, 256);
        l = out.l;
        float pk = 0.0f;
        for (float v : l) {
            if (!std::isfinite(v)) return -1.0f;
            pk = std::max(pk, std::fabs(v));
        }
        return pk;
    };

    for (int dst : {0, 1, 2, 3}) {
        std::vector<float> lo, hi;
        const float pl = runXY(0.02f, dst, lo);
        const float ph = runXY(0.98f, dst, hi);
        const double diff = rmsDiff(lo, hi);
        INFO("XY dst " << dst << ": peaks " << pl << "/" << ph << " rms difference " << diff);
        CHECK(pl > 0.0f);
        CHECK(ph > 0.0f);
        CHECK(diff > 0.001);
    }
}

// ===========================================================================
// dsp_test.cpp block 16: one signature control per engine - each bounded and
// audibly changing its engine. Through the plugin.
// ===========================================================================
TEST_CASE("modi signature controls are bounded and change their engines",
          "[modi][synth]") {
    auto run = [](int mode, auto configure, std::vector<float>& l) -> float {
        Plugin plugin;
        set(plugin, Plugin::kSynthMode, static_cast<float>(mode));
        set(plugin, Plugin::kAenvAttack, 0.004f);
        set(plugin, Plugin::kAenvSustain, 0.9f);
        set(plugin, Plugin::kAenvDecay, 0.4f);
        set(plugin, Plugin::kAenvRelease, 0.2f);
        set(plugin, Plugin::kFilterEnv, 0.5f);
        set(plugin, Plugin::kFilterCutoff, 8000);
        set(plugin, Plugin::kMixOsc1, 1.0f);
        set(plugin, Plugin::kMixOsc2, 0.8f);
        set(plugin, Plugin::kMixOsc3, 0.6f);
        set(plugin, Plugin::kUniVoices, 5);
        set(plugin, Plugin::kHarmCount, 8);
        set(plugin, Plugin::kHarmTilt, 0.4f);
        configure(plugin);
        prepare(plugin, kSampleRate, 256);
        const auto out = render(plugin, 24576, {{0, noteOn(0, 52, 1)}}, 256);
        l = out.l;
        float pk = 0.0f;
        for (float x : l) {
            if (!std::isfinite(x)) return -1.0f;
            pk = std::max(pk, std::fabs(x));
        }
        return pk;
    };
    auto checkFeature = [&](int mode, const char* label, auto setA, auto setB) {
        std::vector<float> a, b;
        const float pa = run(mode, setA, a);
        const float pb = run(mode, setB, b);
        const double d = rmsDiff(a, b);
        INFO(label << ": peaks " << pa << "/" << pb << " rms diff " << d);
        CHECK(pa > 0.0f);
        CHECK(pa <= 1.01f);
        CHECK(pb > 0.0f);
        CHECK(pb <= 1.01f);
        CHECK(d > 0.001);
    };
    checkFeature(0, "analog spread",
                 [](Plugin& q) { set(q, Plugin::kAnaSpread, 0.0f); },
                 [](Plugin& q) { set(q, Plugin::kAnaSpread, 1.0f); });
    checkFeature(1, "fm feedback",
                 [](Plugin& q) { set(q, Plugin::kFmFeed, 0.0f); },
                 [](Plugin& q) { set(q, Plugin::kFmFeed, 0.85f); });
    checkFeature(2, "odd balance",
                 [](Plugin& q) { set(q, Plugin::kHarmOdd, 0.0f); },
                 [](Plugin& q) { set(q, Plugin::kHarmOdd, 1.0f); });
    checkFeature(3, "fold bias",
                 [](Plugin& q) { set(q, Plugin::kFoldBias, 0.0f); },
                 [](Plugin& q) { set(q, Plugin::kFoldBias, 0.8f); });
    checkFeature(4, "unison sub",
                 [](Plugin& q) { set(q, Plugin::kUniSub, 0.0f); },
                 [](Plugin& q) { set(q, Plugin::kUniSub, 0.9f); });
    auto squareWaves = [](Plugin& q) {
        set(q, Plugin::kOsc1Wave, 2);
        set(q, Plugin::kOsc2Wave, 2);
        set(q, Plugin::kOsc3Wave, 2);
    };
    checkFeature(0, "pulse width",
                 [squareWaves](Plugin& q) { squareWaves(q); set(q, Plugin::kAnaPwm, 0.0f); },
                 [squareWaves](Plugin& q) { squareWaves(q); set(q, Plugin::kAnaPwm, 0.85f); });
    checkFeature(1, "fm algorithm",
                 [](Plugin& q) { set(q, Plugin::kFmAlgo, 0); },
                 [](Plugin& q) { set(q, Plugin::kFmAlgo, 1); });
    checkFeature(2, "spectral stretch",
                 [](Plugin& q) { set(q, Plugin::kHarmStretch, 0.0f); },
                 [](Plugin& q) { set(q, Plugin::kHarmStretch, 0.9f); });
    checkFeature(3, "fold stages",
                 [](Plugin& q) { set(q, Plugin::kFoldStages, 3); },
                 [](Plugin& q) { set(q, Plugin::kFoldStages, 1); });
    checkFeature(4, "phase spread",
                 [](Plugin& q) { set(q, Plugin::kUniPhase, 0.0f); },
                 [](Plugin& q) { set(q, Plugin::kUniPhase, 0.9f); });
}

// ===========================================================================
// dsp_test.cpp block 17: every synth mode at its defaults is finite, audible
// and inside full scale. Through the plugin, so "defaults" are the plugin's.
// ===========================================================================
TEST_CASE("modi every synth mode is audible and inside full scale at its defaults",
          "[modi][synth]") {
    const char* names[] = {"analog", "fm", "additive", "wavefold", "unison"};
    for (int mode = 0; mode < 5; ++mode) {
        Plugin plugin;
        set(plugin, Plugin::kSynthMode, static_cast<float>(mode));
        prepare(plugin, kSampleRate, 256);
        const auto out = render(plugin, 24576, {{0, noteOn(0, 57, 1)}}, 256);
        double sum = 0.0;
        bool fin = true;
        float pk = 0.0f;
        for (float x : out.l) {
            fin = fin && std::isfinite(x);
            pk = std::max(pk, std::fabs(x));
            sum += static_cast<double>(x) * x;
        }
        const double rms = std::sqrt(sum / static_cast<double>(out.l.size()));
        INFO("mode " << mode << " " << names[mode] << " peak " << pk << " rms " << rms);
        CHECK(fin);
        CHECK(rms > 0.01);
        CHECK(pk <= 1.01f);
    }
}

// ===========================================================================
// Programs: the five factory presets are host-visible and recall parameters.
// ===========================================================================
TEST_CASE("modi factory programs recall presets and update the current program",
          "[modi][programs]") {
    Plugin plugin;
    REQUIRE(plugin.numPrograms() == 5);
    CHECK(std::string(plugin.programName(0)) == "Init (Default)");
    CHECK(std::string(plugin.programName(1)) == "Warm Pad");
    CHECK(std::string(plugin.programName(2)) == "Pluck Bass");
    CHECK(std::string(plugin.programName(3)) == "Bright Lead");
    CHECK(std::string(plugin.programName(4)) == "Ambient Drift");
    CHECK(plugin.programName(-1) == nullptr);
    CHECK(plugin.programName(5) == nullptr);
    CHECK(plugin.currentProgram() == 0);

    plugin.setProgram(1); // Warm Pad
    CHECK(plugin.currentProgram() == 1);
    CHECK(plugin.paramValue(Plugin::kFilterCutoff) == Catch::Approx(1200.0f));
    CHECK(plugin.paramValue(Plugin::kAenvAttack) == Catch::Approx(0.35f));
    CHECK(plugin.paramValue(Plugin::kFxReverbOn) == Catch::Approx(1.0f));

    plugin.setProgram(2); // Pluck Bass
    CHECK(plugin.currentProgram() == 2);
    CHECK(plugin.paramValue(Plugin::kFilterCutoff) == Catch::Approx(420.0f));
    CHECK(plugin.paramValue(Plugin::kOsc2Freq) == Catch::Approx(-12.0f));

    // Recall is deterministic: parameters the preset does not set return to
    // their defaults (the original resets every parameter first).
    const auto& cutoff = plugin.params().info(Plugin::kFilterCutoff);
    plugin.setProgram(0);
    CHECK(plugin.paramValue(Plugin::kFilterCutoff) == Catch::Approx(cutoff.defaultValue));

    // Out-of-range recalls are ignored.
    plugin.setProgram(99);
    CHECK(plugin.currentProgram() == 0);
}

// ===========================================================================
// CC automation: learn captures the next controller, the mapping drives the
// parameter, and clearing it stops the drive.
// ===========================================================================
TEST_CASE("modi CC learn captures the next controller and drives the parameter",
          "[modi][automation]") {
    Plugin plugin;
    prepare(plugin);

    plugin.uiAction("automation.learn", "filter_cutoff");
    CHECK(plugin.uiStateJson().find("\"learning\":\"filter_cutoff\"") != std::string::npos);

    render(plugin, 512, {{0, cc(0, 74, 64)}});
    const std::string learned = plugin.uiStateJson();
    CHECK(learned.find("\"filter_cutoff\":{\"cc\":74") != std::string::npos);
    CHECK(learned.find("\"learning\":null") != std::string::npos);

    // Learn already drove the parameter to 64/127 of its range in that block.
    const auto& cutoff = plugin.params().info(Plugin::kFilterCutoff);
    const float expected = cutoff.denormalise(64.0f / 127.0f);
    CHECK(plugin.paramValue(Plugin::kFilterCutoff) ==
          Catch::Approx(expected).margin(cutoff.denormalise(1.0f / 127.0f)));

    // A full-range instant mapping follows the controller exactly.
    plugin.uiAction("automation.set", "id=filter_cutoff;cc=74;min=0;max=1;slew=0");
    render(plugin, 512, {{0, cc(0, 74, 127)}});
    CHECK(plugin.paramValue(Plugin::kFilterCutoff) ==
          Catch::Approx(cutoff.denormalise(1.0f)).margin(1.0e-3f));

    // Clear unmaps it: the same CC no longer moves the parameter.
    plugin.uiAction("automation.clear", "filter_cutoff");
    CHECK(plugin.uiStateJson().find("\"filter_cutoff\"") == std::string::npos);
    plugin.paramChanged(Plugin::kFilterCutoff, 1234.0f);
    render(plugin, 512, {{0, cc(0, 74, 0)}});
    CHECK(plugin.paramValue(Plugin::kFilterCutoff) == Catch::Approx(1234.0f));
}

// ===========================================================================
// CC automation: a slew starts where the knob is (not at the bottom of the
// range) and converges on the CC target.
// ===========================================================================
TEST_CASE("modi CC slew starts from the live value and reaches its target",
          "[modi][automation]") {
    Plugin plugin;
    prepare(plugin);
    plugin.uiAction("automation.set", "id=filter_cutoff;cc=74;min=0;max=1;slew=150");

    const auto& cutoff = plugin.params().info(Plugin::kFilterCutoff);
    plugin.paramChanged(Plugin::kFilterCutoff, 20000.0f);
    const float top = cutoff.normalise(plugin.paramValue(Plugin::kFilterCutoff));
    REQUIRE(top > 0.99f);

    render(plugin, 512, {{0, cc(0, 74, 0)}}); // one 512-sample block
    const float afterOne = cutoff.normalise(plugin.paramValue(Plugin::kFilterCutoff));
    INFO("top " << top << " after one block " << afterOne);
    CHECK(afterOne < top - 1.0e-6f); // it moved
    CHECK(afterOne > top - 0.2f);    // but started from the live value

    for (int block = 0; block < 60; ++block) render(plugin, 512);
    CHECK(cutoff.normalise(plugin.paramValue(Plugin::kFilterCutoff)) < 0.01f);
}

// ===========================================================================
// CC automation: a controller that is not mapped changes nothing.
// ===========================================================================
TEST_CASE("modi unmapped CC leaves every parameter untouched", "[modi][automation]") {
    Plugin plugin;
    prepare(plugin);

    std::array<float, Plugin::kNumParams> before{};
    for (int i = 0; i < Plugin::kNumParams; ++i) before[static_cast<std::size_t>(i)] =
        plugin.paramValue(i);

    render(plugin, 2048, {{0, cc(0, 74, 100)}, {512, cc(0, 7, 127)}, {1024, cc(0, 1, 0)}});

    for (int i = 0; i < Plugin::kNumParams; ++i) {
        INFO("parameter " << i << " (" << plugin.params().info(i).id << ")");
        CHECK(plugin.paramValue(i) == before[static_cast<std::size_t>(i)]);
    }
}

// ===========================================================================
// CC automation: the map survives state save/load and the restored instance
// still obeys it.
// ===========================================================================
TEST_CASE("modi automation map round-trips through state", "[modi][automation][state]") {
    Plugin source;
    prepare(source);
    source.uiAction("automation.set", "id=filter_cutoff;cc=74;min=0.25;max=0.75;slew=120");
    source.uiAction("automation.set", "id=master_volume;cc=7;min=0;max=1;slew=0");

    std::array<std::byte, 16384> buffer{};
    opk::StateWriter writer(buffer);
    source.saveState(writer);
    REQUIRE(writer.finalize());

    opk::StateReader reader(std::span<const std::byte>(buffer.data(), writer.bytesWritten()));
    REQUIRE(reader.ok());

    Plugin destination;
    REQUIRE(destination.loadState(reader));
    const std::string state = destination.uiStateJson();
    INFO(state);
    CHECK(state.find("\"filter_cutoff\":{\"cc\":74,\"min\":0.25,\"max\":0.75,\"slew\":120") !=
          std::string::npos);
    CHECK(state.find("\"master_volume\":{\"cc\":7,") != std::string::npos);

    // The restored mapping drives the restored instance.
    prepare(destination);
    destination.paramChanged(Plugin::kFilterCutoff, 20000.0f);
    render(destination, 512, {{0, cc(0, 74, 0)}});
    CHECK(destination.paramValue(Plugin::kFilterCutoff) < 20000.0f);
}

// ===========================================================================
// On-screen keyboard: UI note-on/note-off events reach the engine.
// ===========================================================================
TEST_CASE("modi keyboard note events play and release", "[modi][midi][keys]") {
    Plugin plugin;
    set(plugin, Plugin::kAenvRelease, 0.05f);
    prepare(plugin);

    const auto held = render(plugin, 4800, {{0, noteOn(0, 60, 0.8f)}});
    CHECK(peakOf(held.l) > 0.01f);

    render(plugin, 4800, {{0, noteOff(0, 60)}});
    StereoRender tail;
    for (int i = 0; i < 20; ++i) tail = render(plugin, 4800);
    CHECK(peakOf(tail.l) < 1.0e-3f);
}

// ===========================================================================
// Slice 3: factory presets as host programs.
// ===========================================================================
TEST_CASE("modi factory presets are host programs with deterministic recall",
          "[modi][programs]") {
    Plugin plugin;
    REQUIRE(plugin.numPrograms() == 5);
    CHECK(std::string(plugin.programName(0)) == "Init (Default)");
    CHECK(std::string(plugin.programName(1)) == "Warm Pad");
    CHECK(std::string(plugin.programName(2)) == "Pluck Bass");
    CHECK(std::string(plugin.programName(3)) == "Bright Lead");
    CHECK(std::string(plugin.programName(4)) == "Ambient Drift");
    CHECK(plugin.programName(-1) == nullptr);
    CHECK(plugin.programName(5) == nullptr);

    plugin.setProgram(1);
    CHECK(plugin.currentProgram() == 1);
    CHECK(plugin.paramValue(Plugin::kFilterCutoff) == Catch::Approx(1200.0f));
    CHECK(plugin.paramValue(Plugin::kFxReverbOn) == Catch::Approx(1.0f));
    // A parameter the preset does not touch returns to its default.
    CHECK(plugin.paramValue(Plugin::kOsc1Range) ==
          Catch::Approx(plugin.params().info(Plugin::kOsc1Range).defaultValue));

    plugin.setProgram(2);
    CHECK(plugin.currentProgram() == 2);
    CHECK(plugin.paramValue(Plugin::kFilterCutoff) == Catch::Approx(420.0f));
    CHECK(plugin.paramValue(Plugin::kAenvAttack) == Catch::Approx(0.001f));
    // Warm Pad's reverb is not part of Pluck Bass: back to the default.
    CHECK(plugin.paramValue(Plugin::kFxReverbOn) ==
          Catch::Approx(plugin.params().info(Plugin::kFxReverbOn).defaultValue));

    plugin.setProgram(99); // out of range is ignored
    CHECK(plugin.currentProgram() == 2);
}

// ===========================================================================
// Slice 3: CC automation - mapping, sub-range, slew and learn.
// ===========================================================================
TEST_CASE("modi CC automation drives mapped parameters with sub-range",
          "[modi][automation]") {
    Plugin plugin;
    prepare(plugin);

    const std::string state = plugin.uiAction(
        "automation.set", "id=master_volume;cc=74;min=0.2;max=0.4;slew=0");
    CHECK(state.find("\"master_volume\":{\"cc\":74,\"min\":0.2,\"max\":0.4,\"slew\":0}") !=
          std::string::npos);

    render(plugin, 512, {{0, cc(0, 74, 127)}});
    CHECK(plugin.paramValue(Plugin::kMasterVolume) == Catch::Approx(0.4f).margin(1.0e-5));

    render(plugin, 512, {{0, cc(0, 74, 0)}});
    CHECK(plugin.paramValue(Plugin::kMasterVolume) == Catch::Approx(0.2f).margin(1.0e-5));

    // Unmapped controllers change nothing.
    render(plugin, 512, {{0, cc(0, 75, 127)}});
    CHECK(plugin.paramValue(Plugin::kMasterVolume) == Catch::Approx(0.2f).margin(1.0e-5));

    plugin.uiAction("automation.clear", "master_volume");
    CHECK(plugin.uiStateJson() == "{\"automation\":{},\"learning\":null}");
}

TEST_CASE("modi CC automation slews at block rate", "[modi][automation]") {
    Plugin plugin;
    prepare(plugin);
    plugin.uiAction("automation.set", "id=filter_cutoff;cc=74;min=0;max=1;slew=1000");

    const float startNorm = plugin.params().normalise(
        Plugin::kFilterCutoff, plugin.params().info(Plugin::kFilterCutoff).defaultValue);

    // 512 frames at 48 kHz = 10.67 ms of a 1000 ms slew: one small step.
    render(plugin, 512, {{0, cc(0, 74, 127)}});
    const float afterOne = plugin
                               .params()
                               .normalise(Plugin::kFilterCutoff,
                                          plugin.paramValue(Plugin::kFilterCutoff));
    CHECK(afterOne > startNorm);
    CHECK(afterOne < 0.5f);

    // After ~1.1 s of blocks the slew has arrived at the top of the range.
    render(plugin, 512 * 100);
    CHECK(plugin.paramValue(Plugin::kFilterCutoff) ==
          Catch::Approx(plugin.params().info(Plugin::kFilterCutoff).max).margin(1.0e-3));
}

TEST_CASE("modi CC learn arms the next controller", "[modi][automation]") {
    Plugin plugin;
    prepare(plugin);

    plugin.uiAction("automation.learn", "filter_res");
    CHECK(plugin.uiStateJson().find("\"learning\":\"filter_res\"") != std::string::npos);

    render(plugin, 256, {{0, cc(0, 76, 64)}});
    const std::string state = plugin.uiStateJson();
    CHECK(state.find("\"filter_res\":{\"cc\":76") != std::string::npos);
    CHECK(state.find("\"learning\":null") != std::string::npos);
}

TEST_CASE("modi CC automation is audible", "[modi][automation]") {
    auto run = [](int controllerValue) {
        Plugin plugin;
        prepare(plugin);
        plugin.uiAction("automation.set", "id=master_volume;cc=74;min=0;max=1;slew=0");
        return render(plugin, 8192,
                      {{0, noteOn(0, 57, 1)}, {0, cc(0, 74, controllerValue)}});
    };
    const auto quiet = run(0);
    const auto loud = run(127);
    CHECK(rmsOf(loud.l) > rmsOf(quiet.l) * 1.5);
}

// ===========================================================================
// Slice 3: state sections - automation mappings round-trip and the v1 payload
// migrates to v2.
// ===========================================================================
TEST_CASE("modi state carries automation mappings", "[modi][state][automation]") {
    Plugin source;
    source.uiAction("automation.set", "id=filter_cutoff;cc=74;min=0.25;max=0.75;slew=120");
    source.uiAction("automation.set", "id=macro3;cc=20;min=0;max=1;slew=0");

    std::array<std::byte, 16384> buffer{};
    opk::StateWriter writer(buffer);
    source.saveState(writer);
    REQUIRE(writer.finalize());

    opk::StateReader reader(std::span<const std::byte>(buffer.data(), writer.bytesWritten()));
    REQUIRE(reader.ok());
    Plugin destination;
    REQUIRE(destination.loadState(reader));

    const std::string state = destination.uiStateJson();
    CHECK(state.find("\"filter_cutoff\":{\"cc\":74,\"min\":0.25,\"max\":0.75,\"slew\":120}") !=
          std::string::npos);
    CHECK(state.find("\"macro3\":{\"cc\":20") != std::string::npos);
}

TEST_CASE("modi v1 state payload migrates to v2", "[modi][state][migration]") {
    Plugin destination;
    std::array<std::byte, 1024> buffer{};
    opk::StateWriter writer(buffer);

    // v1: u32 count + (u64 stableId, f32 value), no magic and no sections.
    writer.writeU32(3);
    const std::pair<int, float> values[] = {{Plugin::kOsc1Wave, 3.0f},
                                           {Plugin::kFilterCutoff, 4321.0f},
                                           {Plugin::kMacro5, 0.25f}};
    for (const auto& [index, value] : values) {
        writer.writeU64(destination.params().stableId(index));
        writer.writeF32(value);
    }
    REQUIRE(writer.finalize());

    opk::StateReader reader(std::span<const std::byte>(buffer.data(), writer.bytesWritten()));
    REQUIRE(reader.ok());
    REQUIRE(destination.loadState(reader));

    CHECK(destination.paramValue(Plugin::kOsc1Wave) == Catch::Approx(3.0f));
    CHECK(destination.paramValue(Plugin::kFilterCutoff) == Catch::Approx(4321.0f));
    CHECK(destination.paramValue(Plugin::kMacro5) == Catch::Approx(0.25f));

    // Parameters added after v1 stay at their defaults and the automation map
    // starts empty (the APVTS replaceState semantics of the original).
    CHECK(destination.paramValue(Plugin::kFxChorusOn) ==
          Catch::Approx(destination.params().info(Plugin::kFxChorusOn).defaultValue));
    CHECK(destination.uiStateJson() == "{\"automation\":{},\"learning\":null}");
}

// ===========================================================================
// Slice 3: the UI scope receives the rendered waveform.
// ===========================================================================
TEST_CASE("modi publishes its output to the UI scope", "[modi][scope]") {
    Plugin plugin;
    prepare(plugin);
    REQUIRE(plugin.scope() != nullptr);

    render(plugin, 2048, {{0, noteOn(0, 60, 1)}});
    std::array<float, 512> frames{};
    const int count = plugin.scope()->read(frames.data(), 256);
    REQUIRE(count == 256);
    float peak = 0.0f;
    for (float x : frames) peak = std::max(peak, std::fabs(x));
    CHECK(peak > 0.0f);
}
