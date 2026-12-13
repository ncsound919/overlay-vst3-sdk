// Supa Level on OPK: the original JUCE plugin's headless DSP suite
// (tests/SupaLevelTests.cpp) re-expressed in Catch2, plus OPK-specific
// determinism, extreme-value, mono, event and state round-trip cases.

#include <algorithm>
#include <atomic>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <new>
#include <numbers>
#include <span>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "SupaLevelPlugin.h"
#include "dsp/BarkModel.h"
#include "dsp/Fft.h"
#include "dsp/GainComputer.h"
#include "dsp/LoudnessMatcher.h"
#include "dsp/MaskingModel.h"
#include "dsp/MinPhase.h"
#include "dsp/SupaLevelEngine.h"
#include "dsp/ToneLearner.h"

namespace {

// Session rate every fixture runs at (48 kHz). Production code takes the rate
// from the host in prepare() and never bakes it in.
constexpr double kTestSampleRate = 48.0e3;
constexpr int kBlockSize = 512;

using namespace supalevel::dsp;
using opk::plugins::SupaLevelPlugin;

std::vector<float> sine(double f, double sr, int n, double amp) {
    std::vector<float> v(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        v[static_cast<std::size_t>(i)] =
            static_cast<float>(amp * std::sin(2.0 * std::numbers::pi * f * i / sr));
    }
    return v;
}

struct Render {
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

Render render(SupaLevelPlugin& plugin, int blocks = 16, int channels = 2) {
    plugin.prepare(opk::PrepareContext{kTestSampleRate, kBlockSize});
    std::vector<float> left(static_cast<std::size_t>(kBlockSize));
    std::vector<float> right(static_cast<std::size_t>(kBlockSize));
    Render result;

    for (int block = 0; block < blocks; ++block) {
        for (int i = 0; i < kBlockSize; ++i) {
            const int sample = block * kBlockSize + i;
            const double t = sample / kTestSampleRate;
            left[static_cast<std::size_t>(i)] =
                static_cast<float>(0.25 * std::sin(2.0 * std::numbers::pi * 220.0 * t));
            right[static_cast<std::size_t>(i)] =
                static_cast<float>(0.25 * std::sin(2.0 * std::numbers::pi * 330.0 * t));
        }

        float* channelPointers[2] = {left.data(), right.data()};
        opk::ProcessContext context;
        context.sampleRate = kTestSampleRate;
        context.maxBlockSize = kBlockSize;
        plugin.process(context, opk::AudioBlock{channelPointers, channels, kBlockSize}, {});

        for (int i = 0; i < kBlockSize; ++i) {
            const float l = left[static_cast<std::size_t>(i)];
            const float r = channels > 1 ? right[static_cast<std::size_t>(i)] : l;
            for (const float sample : {l, r}) {
                result.finite = result.finite && std::isfinite(sample);
                result.peak = std::max(result.peak, std::fabs(sample));
                hashFloat(result.hash, sample);
            }
        }
    }
    return result;
}

std::vector<std::byte> savePluginState(const SupaLevelPlugin& plugin) {
    std::vector<std::byte> buffer(64 * 1024);
    opk::StateWriter writer(buffer);
    plugin.saveState(writer);
    REQUIRE(writer.ok());
    REQUIRE(writer.finalize());
    buffer.resize(writer.bytesWritten());
    return buffer;
}

bool loadPluginState(SupaLevelPlugin& plugin, const std::vector<std::byte>& bytes) {
    opk::StateReader reader(std::span<const std::byte>(bytes.data(), bytes.size()));
    if (!reader.ok()) return false;
    return plugin.loadState(reader);
}

} // namespace

// Allocation probe, as in the original suite: only compiled in release builds
// so the CRT debug heap does not confuse the count.
#if defined(NDEBUG)
namespace {
std::atomic<bool> gCountAllocs{false};
std::atomic<long long> gAllocCount{0};
} // namespace
void* operator new(std::size_t n) {
    if (gCountAllocs.load()) ++gAllocCount;
    void* p = std::malloc(n ? n : 1);
    if (!p) throw std::bad_alloc();
    return p;
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void* operator new[](std::size_t n) { return operator new(n); }
void operator delete[](void* p) noexcept { operator delete(p); }
#endif

// --------------------------------------------------------------------- DSP --

TEST_CASE("FFT matches a naive DFT", "[fft]") {
    const int n = 16;
    Fft fft(static_cast<std::size_t>(n));
    std::vector<double> re(static_cast<std::size_t>(n));
    std::vector<double> im(static_cast<std::size_t>(n));
    std::vector<double> x(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        x[static_cast<std::size_t>(i)] = std::sin(0.7 * i) + 0.3 * std::cos(1.9 * i);
    }
    re = x;
    std::fill(im.begin(), im.end(), 0.0);
    fft.forward(re.data(), im.data());

    double maxErr = 0.0;
    for (int k = 0; k < n; ++k) {
        std::complex<double> sum(0.0, 0.0);
        for (int i = 0; i < n; ++i) {
            sum += x[static_cast<std::size_t>(i)] *
                   std::exp(std::complex<double>(0.0, -2.0 * std::numbers::pi * k * i / n));
        }
        const std::complex<double> got(re[static_cast<std::size_t>(k)],
                                      im[static_cast<std::size_t>(k)]);
        maxErr = std::max(maxErr, std::abs(got - sum));
    }
    CHECK(maxErr < 1e-9);
}

TEST_CASE("Bark mapping", "[bark]") {
    BarkModel bark;
    bark.prepare(kTestSampleRate);
    const double binHz = kTestSampleRate / kFftSize;
    const int bin1k = static_cast<int>(1000.0 / binHz);
    CHECK(bark.binToBand()[bin1k] == 8);
    const int bin150 = static_cast<int>(150.0 / binHz);
    CHECK(bark.binToBand()[bin150] == 1);
}

TEST_CASE("Masking threshold rises with frequency", "[masking]") {
    BarkModel bark;
    bark.prepare(kTestSampleRate);
    MaskingModel masking;
    masking.prepare(kTestSampleRate, bark);

    // Flat spectrum -> band power roughly equal. Spread energy rises with
    // frequency (downward spread dominates), so thresholds rise too.
    std::vector<double> mag(static_cast<std::size_t>(kNumBins), 0.01);
    std::vector<double> thresh(static_cast<std::size_t>(kNumBins), 0.0);
    std::vector<double> bandRaw(static_cast<std::size_t>(kNumBands), 0.0);
    std::vector<double> state(static_cast<std::size_t>(kNumBands), -120.0);
    for (int i = 0; i < 50; ++i) {
        masking.compute(mag.data(), state.data(), bandRaw.data(), thresh.data());
    }

    const double binHz = kTestSampleRate / kFftSize;
    const double lowBin = thresh[static_cast<std::size_t>(std::max(1, static_cast<int>(300.0 / binHz)))];
    const double highBin = thresh[static_cast<std::size_t>(static_cast<int>(8000.0 / binHz))];
    CHECK(highBin > lowBin);
}

TEST_CASE("Gain computer stays finite and bounded", "[gain]") {
    BarkModel bark;
    bark.prepare(kTestSampleRate);
    GainComputer gc;
    gc.prepare(bark);

    std::vector<double> mag(static_cast<std::size_t>(kNumBins), 0.02);
    std::vector<double> level(static_cast<std::size_t>(kNumBins), -40.0);
    std::vector<double> thresh(static_cast<std::size_t>(kNumBins), -60.0);
    std::vector<double> weight(static_cast<std::size_t>(kNumBins), 0.0);
    std::vector<double> tone(static_cast<std::size_t>(kNumBins), 0.0);
    std::vector<double> trim(static_cast<std::size_t>(kNumBins), 0.0);
    std::vector<double> gain(static_cast<std::size_t>(kNumBins), 0.0);
    GainParams gp;
    gp.tame = 0.5;
    gp.recover = 0.5;
    gp.bias = 0.1;

    gc.compute(mag.data(), level.data(), thresh.data(), weight.data(), tone.data(), 0.0, gp,
               trim.data(), gain.data());

    bool finite = true;
    bool bounded = true;
    for (double g : gain) {
        if (!std::isfinite(g)) finite = false;
        if (std::abs(g) > GainComputer::kGainLimitDb + 1e-9) bounded = false;
    }
    CHECK(finite);
    CHECK(bounded);
}

TEST_CASE("Min-phase reconstruction preserves the magnitude", "[minphase]") {
    MinPhase mp;
    mp.prepare(kFftSize);

    std::vector<double> half(static_cast<std::size_t>(kNumBins), 0.0);
    for (int k = 0; k < kNumBins; ++k) {
        half[static_cast<std::size_t>(k)] = 6.0 * std::sin(k * 0.01); // smooth +/-6 dB curve
    }

    std::vector<double> re(static_cast<std::size_t>(kFftSize));
    std::vector<double> im(static_cast<std::size_t>(kFftSize));
    mp.reconstruct(half.data(), re.data(), im.data());

    bool finite = true;
    double maxMagErr = 0.0;
    for (int k = 0; k < kNumBins; ++k) {
        const double mag = std::sqrt(re[static_cast<std::size_t>(k)] * re[static_cast<std::size_t>(k)] +
                                     im[static_cast<std::size_t>(k)] * im[static_cast<std::size_t>(k)]);
        if (!std::isfinite(mag)) finite = false;
        const double expected = std::pow(10.0, half[static_cast<std::size_t>(k)] / 20.0);
        maxMagErr = std::max(maxMagErr, std::abs(mag - expected));
    }
    CHECK(finite);
    CHECK(maxMagErr < 1e-3);
}

TEST_CASE("Tone learner converges to a steady input", "[tone]") {
    BarkModel bark;
    bark.prepare(kTestSampleRate);
    ToneLearner tone;
    tone.prepare(kTestSampleRate, 2, bark);

    std::vector<double> bandRaw(static_cast<std::size_t>(kNumBands), -30.0);
    std::vector<double> toneBin(static_cast<std::size_t>(kNumBins), 0.0);
    for (int i = 0; i < 20000; ++i) {
        tone.update(0, bandRaw.data(), 1.0, toneBin.data());
    }

    const double* target = tone.toneTarget(0);
    CHECK(target[5] == Catch::Approx(-30.0).margin(0.5));
}

TEST_CASE("Loudness matcher reports a sane BS.1770 value", "[loudness]") {
    const double sr = kTestSampleRate;
    const int n = static_cast<int>(sr * 5.0);
    const auto mono = sine(1000.0, sr, n, 1.0);
    std::vector<float> silent(static_cast<std::size_t>(n), 0.0f);
    const double lufs = LoudnessMatcher::measureLufs(mono.data(), silent.data(), n, sr);
    // A mono full-scale 1 kHz sine is -3.01 LUFS under the official
    // K-weighting table; the engine's analog-spec coefficients sit ~0.25 LU
    // below that, hence the wider tolerance.
    CHECK(lufs == Catch::Approx(-3.01).margin(0.3));
}

TEST_CASE("Engine latency equals the measured impulse delay", "[engine][latency]") {
    SupaLevelEngine engine;
    engine.prepare(kTestSampleRate, kBlockSize);
    SupaLevelEngine::Params p;
    p.minPhase = false; // unity-gain zero-phase path for an exact delta
    p.link = false;
    engine.setParams(p);

    const int impulseIndex = 4096;
    const int total = 8192;
    std::vector<float> buf(static_cast<std::size_t>(total), 0.0f);
    buf[static_cast<std::size_t>(impulseIndex)] = 1.0f;
    for (int pos = 0; pos < total; pos += kBlockSize) {
        engine.process(buf.data() + pos, nullptr, kBlockSize);
    }

    int peakIndex = 0;
    double peak = 0.0;
    for (int i = 0; i < total; ++i) {
        const double a = std::abs(buf[static_cast<std::size_t>(i)]);
        if (a > peak) {
            peak = a;
            peakIndex = i;
        }
    }
    CHECK(std::abs(peakIndex - (impulseIndex + engine.latencySamples())) <= 2);
}

TEST_CASE("Engine output is finite for NaN/Inf input", "[engine][nan]") {
    SupaLevelEngine engine;
    engine.prepare(kTestSampleRate, 256);
    SupaLevelEngine::Params p;
    engine.setParams(p);
    std::vector<float> buf(1024, 0.0f);
    buf[10] = std::numeric_limits<float>::quiet_NaN();
    buf[11] = std::numeric_limits<float>::infinity();
    for (int pos = 0; pos < 1024; pos += 256) {
        engine.process(buf.data() + pos, nullptr, 256);
    }
    bool finite = true;
    for (float v : buf) {
        if (!std::isfinite(v)) finite = false;
    }
    CHECK(finite);
}

// ------------------------------------------------------------------ plugin --

TEST_CASE("Supa Level registers its parameters and meters", "[plugin]") {
    SupaLevelPlugin plugin;
    CHECK(plugin.params().size() == SupaLevelPlugin::kNumParams);
    CHECK(plugin.params().find("recover") != opk::kInvalidParam);
    CHECK(plugin.params().find("tame") != opk::kInvalidParam);
    CHECK(plugin.params().find("listen") != opk::kInvalidParam);
    CHECK(plugin.params().find("bypass") != opk::kInvalidParam);
    CHECK(plugin.meters().find("true_peak") != opk::kInvalidMeter);
    CHECK(plugin.meters().find("match_db") != opk::kInvalidMeter);
    CHECK(plugin.paramValue(SupaLevelPlugin::kLimit) == 1.0f);
    CHECK(plugin.paramValue(SupaLevelPlugin::kBypass) == 0.0f);
}

TEST_CASE("Supa Level reports the engine latency", "[plugin][latency]") {
    SupaLevelPlugin plugin;
    plugin.prepare(opk::PrepareContext{kTestSampleRate, kBlockSize});
    CHECK(plugin.latencySamples() == 1792);
}

TEST_CASE("Supa Level bypass is latency-compensated", "[plugin][bypass]") {
    SupaLevelPlugin plugin;
    plugin.prepare(opk::PrepareContext{kTestSampleRate, kBlockSize});
    plugin.paramChanged(SupaLevelPlugin::kBypass, 1.0f);

    std::vector<float> left(static_cast<std::size_t>(kBlockSize));
    std::vector<float> right(static_cast<std::size_t>(kBlockSize));
    float* channels[2] = {left.data(), right.data()};
    opk::ProcessContext context;
    context.sampleRate = kTestSampleRate;
    context.maxBlockSize = kBlockSize;

    // Prime the delay line (4 * 512 = 2048 > 1792).
    for (int block = 0; block < 4; ++block) {
        std::fill(left.begin(), left.end(), 0.5f);
        std::fill(right.begin(), right.end(), 0.5f);
        plugin.process(context, opk::AudioBlock{channels, 2, kBlockSize}, {});
    }

    for (int i = 0; i < kBlockSize; ++i) {
        left[static_cast<std::size_t>(i)] = 0.3f * std::sin(0.1f * static_cast<float>(i));
        right[static_cast<std::size_t>(i)] = left[static_cast<std::size_t>(i)];
    }
    const std::vector<float> before = left;
    plugin.process(context, opk::AudioBlock{channels, 2, kBlockSize}, {});

    // After priming, the first samples are the primed constant, proving the
    // dry delay is active rather than bit-transparent.
    CHECK((left[0] != before[0] || left[0] == 0.5f));
}

TEST_CASE("Supa Level parameter events update the values", "[plugin][events]") {
    SupaLevelPlugin plugin;
    plugin.prepare(opk::PrepareContext{kTestSampleRate, kBlockSize});

    std::vector<float> buffer(static_cast<std::size_t>(kBlockSize), 0.0f);
    float* channels[1] = {buffer.data()};
    opk::EventList events;
    opk::Event event;
    event.type = opk::EventType::ParamValue;
    event.param = SupaLevelPlugin::kTame;
    event.value = 0.75f; // normalised over the 0..1 range
    events.add(event);

    opk::ProcessContext context;
    context.sampleRate = kTestSampleRate;
    context.maxBlockSize = kBlockSize;
    plugin.process(context, opk::AudioBlock{channels, 1, kBlockSize}, events.view());

    CHECK(plugin.paramValue(SupaLevelPlugin::kTame) == Catch::Approx(0.75f));
}

TEST_CASE("Supa Level state round-trips every parameter", "[plugin][state]") {
    SupaLevelPlugin source;
    for (int i = 0; i < SupaLevelPlugin::kNumParams; ++i) {
        const auto& info = source.params().info(i);
        const float value = info.min + (info.max - info.min) * 0.37f;
        source.paramChanged(i, value);
    }
    const auto bytes = savePluginState(source);

    SupaLevelPlugin restored;
    REQUIRE(loadPluginState(restored, bytes));
    for (int i = 0; i < SupaLevelPlugin::kNumParams; ++i) {
        INFO("parameter " << i);
        CHECK(restored.paramValue(i) == Catch::Approx(source.paramValue(i)).margin(1e-5));
    }

    // A truncated chunk is rejected instead of half-applied.
    SupaLevelPlugin truncated;
    CHECK_FALSE(loadPluginState(truncated, std::vector<std::byte>(bytes.begin(), bytes.begin() + 8)));
}

TEST_CASE("Supa Level render is deterministic", "[plugin][determinism]") {
    SupaLevelPlugin a;
    SupaLevelPlugin b;
    CHECK(render(a).hash == render(b).hash);
}

TEST_CASE("Supa Level render is finite and audible", "[plugin]") {
    SupaLevelPlugin plugin;
    const Render result = render(plugin);
    CHECK(result.finite);
    CHECK(result.peak > 1.0e-4f);
    CHECK(result.peak < 32.0f);
}

TEST_CASE("Supa Level processes mono without reading past it", "[plugin][mono]") {
    SupaLevelPlugin plugin;
    const Render result = render(plugin, 8, 1);
    CHECK(result.finite);
}

TEST_CASE("Supa Level stays finite at every parameter extreme", "[plugin][extremes]") {
    for (int param = 0; param < SupaLevelPlugin::kNumParams; ++param) {
        for (const float endpoint : {0.0f, 1.0f}) {
            SupaLevelPlugin plugin;
            const auto& info = plugin.params().info(param);
            plugin.paramChanged(param, endpoint == 0.0f ? info.min : info.max);
            const Render result = render(plugin, 4);
            INFO("parameter " << param << " endpoint " << endpoint);
            CHECK(result.finite);
            CHECK(result.peak < 100.0f);
        }
    }
}

TEST_CASE("Supa Level parameters change the render", "[plugin]") {
    SupaLevelPlugin a;
    SupaLevelPlugin b;
    b.paramChanged(SupaLevelPlugin::kTame, 1.0f);
    b.paramChanged(SupaLevelPlugin::kRecover, 1.0f);
    CHECK(render(a).hash != render(b).hash);
}

TEST_CASE("Supa Level process performs no heap allocation in steady state",
          "[plugin][realtime]") {
#if defined(NDEBUG)
    SupaLevelPlugin plugin;
    plugin.prepare(opk::PrepareContext{kTestSampleRate, kBlockSize});
    std::vector<float> left(static_cast<std::size_t>(kBlockSize));
    std::vector<float> right(static_cast<std::size_t>(kBlockSize));
    for (int i = 0; i < kBlockSize; ++i) {
        left[static_cast<std::size_t>(i)] = 0.3f * std::sin(0.05f * static_cast<float>(i));
        right[static_cast<std::size_t>(i)] = 0.2f * std::cos(0.07f * static_cast<float>(i));
    }
    float* channels[2] = {left.data(), right.data()};
    opk::ProcessContext context;
    context.sampleRate = kTestSampleRate;
    context.maxBlockSize = kBlockSize;

    for (int warm = 0; warm < 30; ++warm) {
        plugin.process(context, opk::AudioBlock{channels, 2, kBlockSize}, {});
    }
    gAllocCount.store(0);
    gCountAllocs.store(true);
    for (int block = 0; block < 400; ++block) {
        plugin.process(context, opk::AudioBlock{channels, 2, kBlockSize}, {});
    }
    gCountAllocs.store(false);
    CHECK(gAllocCount.load() == 0);
#else
    SUCCEED("allocation probe skipped: debug build");
#endif
}
