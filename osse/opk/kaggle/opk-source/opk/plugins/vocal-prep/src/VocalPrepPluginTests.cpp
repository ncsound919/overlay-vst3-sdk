// Host-free tests for the Vocal Prep OPK port.
//
// The original JUCE headless suite (VocalPrep/Source/Dsp/Tests/VocalPrepTest.cpp)
// is re-expressed here in Catch2 against opk::Plugin: biquad and shelf response,
// rider ballistics/options/silence hold, preamp saturation/models/bandwidth/
// oversampling/harmonics/transformer/hysteresis/auto gain, the HPF/LPF
// cascades, chain latency, neutral identity, spectrum/scope, noise reduction,
// preset coverage and stability, pad under auto gain, stereo-linked riding,
// sample-rate robustness, spectral purity, rider onset and meter timing.
// Added for OPK: parameter-surface invariants, determinism, extreme values,
// mono processing, latency stability and state round-trip.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "VocalPrepPlugin.h"
#include "dsp/Analyzer.h"
#include "dsp/Biquad.h"
#include "dsp/Preamp.h"
#include "dsp/ResonanceSuppressor.h"
#include "dsp/Rider.h"
#include "dsp/SpectrumTap.h"

using opk::plugins::VocalPrepPlugin;
using namespace vocalprep;

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kSampleRate = 48000.0;
constexpr int kBlockSize = 512;

opk::ProcessContext makeContext(double sampleRate = kSampleRate, int blockSize = kBlockSize) {
    opk::ProcessContext context;
    context.sampleRate = sampleRate;
    context.maxBlockSize = blockSize;
    return context;
}

void preparePlugin(VocalPrepPlugin& plugin, int blockSize = kBlockSize,
                   double sampleRate = kSampleRate) {
    plugin.prepare(opk::PrepareContext{sampleRate, blockSize});
}

void setParam(VocalPrepPlugin& plugin, const char* id, float value) {
    const opk::ParamIndex index = plugin.params().find(id);
    REQUIRE(index != opk::kInvalidParam);
    plugin.paramChanged(index, value);
}

float getParam(VocalPrepPlugin& plugin, const char* id) {
    const opk::ParamIndex index = plugin.params().find(id);
    REQUIRE(index != opk::kInvalidParam);
    return plugin.paramValue(index);
}

float peakOf(const float* x, int n) {
    float p = 0.0f;
    for (int i = 0; i < n; ++i) p = std::max(p, std::fabsf(x[i]));
    return p;
}

float rmsOf(const float* x, int n) {
    double s = 0.0;
    for (int i = 0; i < n; ++i) s += static_cast<double>(x[i]) * x[i];
    return n > 0 ? static_cast<float>(std::sqrt(s / static_cast<double>(n))) : 0.0f;
}

// Runs `left`/`right` through the plugin in host-sized blocks.
void processInBlocks(VocalPrepPlugin& plugin, std::vector<float>& left,
                     std::vector<float>& right, int blockSize = kBlockSize,
                     double sampleRate = kSampleRate) {
    const int n = static_cast<int>(left.size());
    for (int offset = 0; offset < n; offset += blockSize) {
        const int frames = std::min(blockSize, n - offset);
        float* channels[2] = {left.data() + offset, right.data() + offset};
        plugin.process(makeContext(sampleRate, blockSize),
                       opk::AudioBlock{channels, 2, frames}, {});
    }
}

// Prepares, runs a mono signal on both channels and returns the left output.
void runProcessor(VocalPrepPlugin& plugin, const float* in, float* out, int n,
                  int blockSize = kBlockSize) {
    preparePlugin(plugin, blockSize);
    plugin.reset();
    std::vector<float> left(in, in + n);
    std::vector<float> right(in, in + n);
    processInBlocks(plugin, left, right, blockSize);
    for (int i = 0; i < n; ++i) out[i] = left[static_cast<std::size_t>(i)];
}

void makeNeutral(VocalPrepPlugin& plugin) {
    setParam(plugin, "gain", 0.0f);
    setParam(plugin, "pad", 0.0f);
    setParam(plugin, "in_auto", 0.0f);
    setParam(plugin, "stage_target", -18.0f);
    setParam(plugin, "out_trim", 0.0f);
    setParam(plugin, "hpf_on", 0.0f);
    setParam(plugin, "hpf_freq", 80.0f);
    setParam(plugin, "hpf_slope", 0.0f);
    setParam(plugin, "lpf_on", 0.0f);
    setParam(plugin, "lpf_freq", 20000.0f);
    setParam(plugin, "lpf_slope", 0.0f);
    setParam(plugin, "ride", 0.0f);
    setParam(plugin, "nr", 0.0f);
    setParam(plugin, "lo_gain", 0.0f);
    setParam(plugin, "mid_gain", 0.0f);
    setParam(plugin, "hi_gain", 0.0f);
    setParam(plugin, "pre_pad", 0.0f);
    setParam(plugin, "pre_phase", 0.0f);
    setParam(plugin, "pre_gain", 0.0f);
    setParam(plugin, "pre_char", 0.0f);
    setParam(plugin, "pre_low_gain", 0.0f);
}

float magnitudeAt(const std::vector<float>& x, double freq, double sampleRate = kSampleRate) {
    double re = 0.0, im = 0.0;
    for (std::size_t i = 0; i < x.size(); ++i) {
        const double w = 2.0 * kPi * freq * static_cast<double>(i) / sampleRate;
        re += static_cast<double>(x[i]) * std::cos(w);
        im += static_cast<double>(x[i]) * std::sin(w);
    }
    return static_cast<float>(2.0 * std::hypot(re, im) / static_cast<double>(x.size()));
}

double goertzel(const std::vector<float>& x, double freq, double sampleRate = kSampleRate) {
    const double w = 2.0 * kPi * freq / sampleRate;
    const double c = 2.0 * std::cos(w);
    double s1 = 0.0, s2 = 0.0;
    for (float sample : x) {
        const double s1n = static_cast<double>(sample) + c * s1 - s2;
        s2 = s1;
        s1 = s1n;
    }
    const double re = s1 - std::cos(w) * s2;
    const double im = std::sin(w) * s2;
    return 2.0 * std::hypot(re, im) / static_cast<double>(x.size());
}

} // namespace

// ---------------------------------------------------------------- Biquad EQ

TEST_CASE("Biquad peaking EQ", "[dsp]") {
    Biquad bq;
    bq.setSampleRate(48000.0);
    bq.setPeaking(1000.0, 1.0, 6.0);

    const int n = 4096;
    std::vector<float> out(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        out[static_cast<std::size_t>(i)] = 0.3f * static_cast<float>(std::sin(2.0 * kPi * 1000.0 * i / 48000.0));
    }

    bq.process(out.data(), n);

    const float expected = 0.3f * std::pow(10.0f, 6.0f / 20.0f);
    CHECK(std::fabsf(peakOf(out.data(), n) - expected) < 0.03f);
}

TEST_CASE("Low shelf reaches its stated gain at DC", "[dsp]") {
    Biquad shelf;
    shelf.setSampleRate(48000.0);
    shelf.setShelfLow(120.0, 0.7, 6.0, 2.2);

    const int n = 48000;
    std::vector<float> dc(static_cast<std::size_t>(n), 1.0f);
    shelf.process(dc.data(), n);

    const float gain = dc[static_cast<std::size_t>(n) - 1];
    const float expected = std::pow(10.0f, 6.0f / 20.0f);
    CHECK(std::fabsf(gain - expected) < expected * 0.01f);
}

// -------------------------------------------------------------------- Rider

TEST_CASE("Rider holds and reduces", "[dsp]") {
    Rider rider;
    rider.prepare(48000.0);
    rider.setTarget(-12.0);
    rider.setAttack(10.0);
    rider.setRelease(400.0);
    rider.setRange(18.0); // the +2.5 burst needs more than the 12 dB default

    const int quiet = 8000, burst = 4000;
    const int n = quiet + burst;
    std::vector<float> in(static_cast<std::size_t>(n)), out(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) in[static_cast<std::size_t>(i)] = i < quiet ? 0.8f : 2.5f;
    for (int i = 0; i < n; ++i) out[static_cast<std::size_t>(i)] = rider.process(in[static_cast<std::size_t>(i)]);

    const float quietPeak = peakOf(out.data() + quiet - 1000, 1000);
    const float burstPeak = peakOf(out.data() + quiet + 2500, 1500);
    CHECK(quietPeak > 0.15f);
    CHECK(quietPeak < 0.45f);
    CHECK(burstPeak < 0.5f);
    CHECK(std::isfinite(burstPeak));
}

TEST_CASE("Rider options", "[dsp]") {
    auto settle = [](Rider& rider, float input, int n = 8000) {
        float last = 0.0f;
        for (int i = 0; i < n; ++i) last = rider.process(input);
        return last;
    };

    Rider both;
    both.prepare(48000.0);
    both.setTarget(-12.0);
    both.setAttack(10.0);
    both.setRelease(400.0);
    both.setMode(RideMode::both);
    both.setRange(6.0);
    both.setAmount(100.0);
    const float lifted = settle(both, 0.1f, 60000); // -20 dB, lift capped at 6 dB
    CHECK(lifted > 0.15f);
    CHECK(lifted < 0.22f);

    Rider half;
    half.prepare(48000.0);
    half.setTarget(-12.0);
    half.setAttack(10.0);
    half.setRelease(400.0);
    half.setRange(18.0);
    half.setAmount(50.0);
    const float blended = settle(half, 0.8f);
    CHECK(blended > 0.45f);
    CHECK(blended < 0.60f);

    Rider rms;
    rms.prepare(48000.0);
    rms.setTarget(-12.0);
    rms.setAttack(10.0);
    rms.setRelease(400.0);
    rms.setRange(18.0);
    rms.setDetector(RideDetector::rms);
    const float rmsLevel = settle(rms, 0.8f);
    CHECK(rmsLevel > 0.15f);
    CHECK(rmsLevel < 0.4f);
}

TEST_CASE("Rider holds its gain in silence", "[dsp]") {
    Rider rider;
    rider.prepare(48000.0);
    rider.setTarget(-12.0);
    rider.setMode(RideMode::up);
    rider.setRange(18.0);
    rider.setAttack(10.0);
    rider.setRelease(100.0);

    for (int i = 0; i < 48000; ++i) rider.process(0.001f);
    const float liftedGain = rider.currentGain();

    for (int i = 0; i < 48000; ++i) rider.process(0.0f);
    const float silenceGain = rider.currentGain();

    CHECK(liftedGain > 1.5f);
    CHECK(std::fabs(silenceGain - liftedGain) < 1.0e-4f);
}

// ------------------------------------------------------------------- Preamp

TEST_CASE("Preamp saturation", "[dsp]") {
    const int n = 8192;
    std::vector<float> clean(static_cast<std::size_t>(n)), warm(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        const float s = 0.3f * static_cast<float>(std::sin(2.0 * kPi * 500.0 * i / 48000.0));
        clean[static_cast<std::size_t>(i)] = s;
        warm[static_cast<std::size_t>(i)] = s;
    }

    Preamp preClean;
    preClean.prepare(48000.0, 512);
    preClean.setPreGainDb(0.0);
    preClean.setChar(0.0);
    preClean.setAutoGain(false);
    preClean.setLowShelf(120.0, 0.0);
    preClean.process(clean.data(), n);

    Preamp preWarm;
    preWarm.prepare(48000.0, 512);
    preWarm.setPreGainDb(0.0);
    preWarm.setChar(1.0);
    preWarm.setAutoGain(false);
    preWarm.setLowShelf(120.0, 0.0);
    preWarm.process(warm.data(), n);

    const float warmPeak = peakOf(warm.data() + n / 2, n / 2);

    CHECK(std::fabsf(peakOf(clean.data(), n) - 0.3f) < 0.02f);
    CHECK(warmPeak < 0.28f);
    CHECK(warmPeak > 0.02f);
}

TEST_CASE("Preamp models", "[dsp]") {
    const int n = 65536;
    std::vector<float> sine(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        sine[static_cast<std::size_t>(i)] = 0.3f * static_cast<float>(std::sin(2.0 * kPi * 500.0 * i / 48000.0));
    }

    auto render = [](PreModel model, double charPercent, const std::vector<float>& in) {
        std::vector<float> out = in;
        Preamp pre;
        pre.prepare(48000.0, 512);
        pre.setPreGainDb(0.0);
        pre.setChar(charPercent / 100.0);
        pre.setLowShelf(120.0, 0.0);
        pre.setModel(model);
        pre.setAutoGain(false);
        pre.process(out.data(), static_cast<int>(out.size()));
        return out;
    };

    const auto clean = render(PreModel::clean, 100.0, sine);
    const auto warm = render(PreModel::warm, 100.0, sine);
    const auto iron = render(PreModel::iron, 100.0, sine);
    const auto tube = render(PreModel::tube, 100.0, sine);

    // Measure after the DC blocker has settled (second half of the render).
    double warmDc = 0.0, tubeDc = 0.0, diff = 0.0;
    const int start = n / 2;
    for (int i = start; i < n; ++i) {
        warmDc += warm[static_cast<std::size_t>(i)];
        tubeDc += tube[static_cast<std::size_t>(i)];
        diff += std::fabs(warm[static_cast<std::size_t>(i)] - clean[static_cast<std::size_t>(i)]);
    }
    const double count = static_cast<double>(n - start);
    warmDc /= count;
    tubeDc /= count;
    diff /= count;

    CHECK(std::fabs(warmDc) < 0.002);
    CHECK(std::fabs(tubeDc) < 0.002);
    CHECK(diff > 0.0005);
    CHECK(peakOf(iron.data(), n) > 0.01f);
    CHECK(peakOf(tube.data(), n) > 0.01f);

    const auto bypassed = render(PreModel::tube, 0.0, sine);
    CHECK(std::fabsf(peakOf(bypassed.data(), n) - 0.3f) < 0.02f);

    Preamp lat;
    lat.prepare(48000.0, 512);
    CHECK(lat.latencyInSamples() > 0);
}

TEST_CASE("Preamp model topology", "[dsp]") {
    const int n = 32768;

    auto renderModel = [n](PreModel model, double freq) {
        std::vector<float> s(static_cast<std::size_t>(n));
        for (int i = 0; i < n; ++i) {
            s[static_cast<std::size_t>(i)] = 0.3f * static_cast<float>(std::sin(2.0 * kPi * freq * static_cast<double>(i) / 48000.0));
        }

        Preamp pre;
        pre.prepare(48000.0, 512);
        pre.setPreGainDb(0.0);
        pre.setChar(0.0);
        pre.setModel(model);
        pre.setAutoGain(false);
        pre.setHysteresis(0.0);
        pre.setLowShelf(120.0, 0.0);
        pre.process(s.data(), n);

        double acc = 0.0;
        for (int i = n / 2; i < n; ++i) acc += static_cast<double>(s[static_cast<std::size_t>(i)]) * s[static_cast<std::size_t>(i)];
        return static_cast<float>(std::sqrt(acc / static_cast<double>(n - n / 2)));
    };

    const float cleanHi = renderModel(PreModel::clean, 12000.0);
    const float ironHi = renderModel(PreModel::iron, 12000.0);
    const float cleanLo = renderModel(PreModel::clean, 40.0);
    const float tubeLo = renderModel(PreModel::tube, 40.0);

    CHECK(ironHi < cleanHi * 0.94f);
    CHECK(tubeLo < cleanLo * 0.98f);
}

TEST_CASE("Preamp oversampling keeps foldback low", "[dsp]") {
    const int n = 65536;
    std::vector<float> in(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        in[static_cast<std::size_t>(i)] = 0.5f * static_cast<float>(std::sin(2.0 * kPi * 11000.0 * i / 48000.0));
    }

    Preamp pre;
    pre.prepare(48000.0, 512);
    pre.setPreGainDb(6.0);
    pre.setChar(1.0);
    pre.setModel(PreModel::iron);
    pre.setHarmonics(0.0, 100.0);
    pre.setLowShelf(120.0, 0.0);
    pre.process(in.data(), n);

    const float fund = magnitudeAt(in, 11000.0);
    const float alias4 = magnitudeAt(in, 4000.0);  // 4f0 alias
    const float alias15 = magnitudeAt(in, 15000.0); // 3f0 alias
    CHECK(fund > 0.1f);
    CHECK(alias4 < fund * 0.02f);
    CHECK(alias15 < fund * 0.02f);
}

TEST_CASE("Preamp harmonics and transformer", "[dsp]") {
    const int n = 32768;
    std::vector<float> sine(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        sine[static_cast<std::size_t>(i)] = 0.3f * static_cast<float>(std::sin(2.0 * kPi * 500.0 * i / 48000.0));
    }

    auto render = [](double h2, double h3, double trafo, const std::vector<float>& in) {
        std::vector<float> out = in;
        Preamp pre;
        pre.prepare(48000.0, 512);
        pre.setPreGainDb(0.0);
        pre.setChar(0.0); // clean model path
        pre.setLowShelf(120.0, 0.0);
        pre.setModel(PreModel::clean);
        pre.setHarmonics(h2, h3);
        pre.setTransformer(trafo);
        pre.setHysteresis(0.0); // isolate the flux core here
        pre.setAutoGain(false);
        pre.process(out.data(), static_cast<int>(out.size()));
        return out;
    };

    const auto flat = render(0.0, 0.0, 0.0, sine);
    const auto withH2 = render(100.0, 0.0, 0.0, sine);
    const auto withH3 = render(0.0, 100.0, 0.0, sine);
    const auto withTrafo = render(0.0, 0.0, 100.0, sine);

    const float flat2 = magnitudeAt(flat, 1000.0);
    const float flat3 = magnitudeAt(flat, 1500.0);
    const float h2Level = magnitudeAt(withH2, 1000.0);
    const float h3Level = magnitudeAt(withH3, 1500.0);

    CHECK(h2Level > flat2 * 5.0f + 0.002f);
    CHECK(h3Level > flat3 * 5.0f + 0.001f);

    // Transformer core: low frequencies charge the flux more and distort
    // more; highs pass nearly clean. Measure the steady-state difference.
    auto steadyDiff = [&](double freq) {
        std::vector<float> s(static_cast<std::size_t>(n));
        for (int i = 0; i < n; ++i) {
            s[static_cast<std::size_t>(i)] = 0.3f * static_cast<float>(std::sin(2.0 * kPi * freq * static_cast<double>(i) / 48000.0));
        }

        const auto dry = render(0.0, 0.0, 0.0, s);
        const auto wet = render(0.0, 0.0, 100.0, s);

        double d = 0.0;
        for (int i = n / 2; i < n; ++i) d += std::fabs(wet[static_cast<std::size_t>(i)] - dry[static_cast<std::size_t>(i)]);
        return d / static_cast<double>(n - n / 2);
    };

    const double d100 = steadyDiff(100.0);
    const double d500 = steadyDiff(500.0);

    double dc = 0.0;
    for (int i = n / 2; i < n; ++i) dc += withTrafo[static_cast<std::size_t>(i)];
    dc /= static_cast<double>(n - n / 2);

    CHECK(d100 > 0.002);
    CHECK(d100 > d500 * 2.0);
    CHECK(std::fabs(dc) < 0.002);
}

TEST_CASE("Preamp hysteresis, auto gain and output trim", "[dsp]") {
    const int n = 65536;
    std::vector<float> in(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        in[static_cast<std::size_t>(i)] = 0.4f * static_cast<float>(std::sin(2.0 * kPi * 100.0 * i / 48000.0));
    }

    auto renderPre = [](const std::vector<float>& src, bool autoGain, double outDb, double hyst) {
        std::vector<float> out = src;
        Preamp pre;
        pre.prepare(48000.0, 512);
        pre.setPreGainDb(12.0);
        pre.setChar(1.0);
        pre.setModel(PreModel::iron);
        pre.setTransformer(100.0);
        pre.setHysteresis(hyst);
        pre.setOutputDb(outDb);
        pre.setAutoGain(autoGain);
        pre.setLowShelf(120.0, 0.0);
        pre.process(out.data(), static_cast<int>(out.size()));
        return out;
    };

    auto rmsTail = [](const std::vector<float>& x) {
        const int start = static_cast<int>(x.size()) / 2;
        double s = 0.0;
        for (int i = start; i < static_cast<int>(x.size()); ++i) s += static_cast<double>(x[i]) * x[i];
        return static_cast<float>(std::sqrt(s / static_cast<double>(static_cast<int>(x.size()) - start)));
    };

    const auto noHyst = renderPre(in, false, 0.0, 0.0);
    const auto withHyst = renderPre(in, false, 0.0, 100.0);
    double diff = 0.0;
    for (int i = n / 2; i < n; ++i) diff += std::fabs(withHyst[static_cast<std::size_t>(i)] - noHyst[static_cast<std::size_t>(i)]);
    diff /= static_cast<double>(n - n / 2);

    const auto autoOn = renderPre(in, true, 0.0, 100.0);
    const auto autoOff = renderPre(in, false, 0.0, 100.0);
    const auto trimmed = renderPre(in, false, -6.0, 0.0);

    const float inRms = rmsTail(in);
    const float onRms = rmsTail(autoOn);
    const float offRms = rmsTail(autoOff);
    const float trimRms = rmsTail(trimmed);

    CHECK(diff > 0.001);
    CHECK(std::fabs(onRms - inRms) < inRms * 0.3f);
    CHECK(onRms > offRms * 1.2f);

    // Compare the -6 dB trim against the same settings with no trim.
    const float plainRms = rmsTail(noHyst);
    CHECK(trimRms < plainRms * 0.65f);
    CHECK(trimRms > plainRms * 0.4f);
}

TEST_CASE("Preamp pad attenuates with auto gain on", "[dsp]") {
    const int n = 65536;
    std::vector<float> in(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        in[static_cast<std::size_t>(i)] = 0.2f * static_cast<float>(std::sin(2.0 * kPi * 1000.0 * i / 48000.0));
    }

    Preamp pre;
    pre.prepare(48000.0, 512);
    pre.setModel(PreModel::clean);
    pre.setPreGainDb(0.0);
    pre.setChar(0.0);
    pre.setAutoGain(true);
    pre.setPad(true);
    pre.setLowShelf(120.0, 0.0);
    pre.process(in.data(), n);

    const float tailRms = rmsOf(in.data() + n / 2, n / 2);
    const float expected = 0.2f / std::sqrt(2.0f) * 0.1f;
    CHECK(tailRms > expected * 0.7f);
    CHECK(tailRms < expected * 1.4f);
}

// ------------------------------------------------------------ Plugin: EQ

TEST_CASE("HPF and LPF cascades through the plugin", "[plugin]") {
    const int n = 32768;
    std::vector<float> low(static_cast<std::size_t>(n)), lowOut(static_cast<std::size_t>(n));
    std::vector<float> high(static_cast<std::size_t>(n)), highOut(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        low[static_cast<std::size_t>(i)] = 0.5f * static_cast<float>(std::sin(2.0 * kPi * 100.0 * i / 48000.0));
        high[static_cast<std::size_t>(i)] = 0.5f * static_cast<float>(std::sin(2.0 * kPi * 5000.0 * i / 48000.0));
    }

    VocalPrepPlugin hp;
    makeNeutral(hp);
    setParam(hp, "hpf_on", 1.0f);
    setParam(hp, "hpf_freq", 1000.0f);
    setParam(hp, "hpf_slope", 1.0f); // 24 dB/oct

    runProcessor(hp, low.data(), lowOut.data(), n);
    runProcessor(hp, high.data(), highOut.data(), n);

    CHECK(rmsOf(lowOut.data(), n) < 0.05f);
    CHECK(rmsOf(highOut.data(), n) > 0.25f);

    VocalPrepPlugin lp;
    makeNeutral(lp);
    setParam(lp, "lpf_on", 1.0f);
    setParam(lp, "lpf_freq", 2000.0f);
    setParam(lp, "lpf_slope", 1.0f); // 24 dB/oct

    runProcessor(lp, high.data(), highOut.data(), n);
    runProcessor(lp, low.data(), lowOut.data(), n);

    CHECK(rmsOf(highOut.data(), n) < 0.05f);
    CHECK(rmsOf(lowOut.data(), n) > 0.25f);
}

// ------------------------------------------------------------ Plugin: chain

TEST_CASE("Chain latency is reported and bounded", "[plugin]") {
    VocalPrepPlugin plugin;
    preparePlugin(plugin);
    const int latency = plugin.latencySamples();
    CHECK(latency > 0);
    CHECK(latency < 2000);

    // The rider lookahead is fixed topology: toggling Ride must not move it.
    setParam(plugin, "ride", 0.0f);
    CHECK(plugin.latencySamples() == latency);
    setParam(plugin, "ride", 1.0f);
    CHECK(plugin.latencySamples() == latency);
}

TEST_CASE("Neutral chain preserves RMS", "[plugin]") {
    VocalPrepPlugin plugin;
    makeNeutral(plugin);

    const int n = 65536;
    std::vector<float> in(static_cast<std::size_t>(n)), out(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        in[static_cast<std::size_t>(i)] = 0.5f * static_cast<float>(std::sin(2.0 * kPi * 1000.0 * i / 48000.0));
    }

    runProcessor(plugin, in.data(), out.data(), n);

    const float r = rmsOf(out.data(), n);
    CHECK(std::fabsf(r - 0.3536f) < 0.03f);
    CHECK(peakOf(out.data(), n) < 1.0f);
}

TEST_CASE("Neutral chain adds no harmonics", "[plugin]") {
    // Guards against a stray nonlinearity that RMS tests cannot see.
    const int n = 65536;
    std::vector<float> in(static_cast<std::size_t>(n)), out(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        in[static_cast<std::size_t>(i)] = 0.25f * static_cast<float>(std::sin(2.0 * kPi * 1000.0 * static_cast<double>(i) / 48000.0));
    }

    VocalPrepPlugin plugin;
    makeNeutral(plugin);
    runProcessor(plugin, in.data(), out.data(), n);

    const double fund = goertzel(out, 1000.0);
    const double h2 = goertzel(out, 2000.0);
    const double h3 = goertzel(out, 3000.0);

    CHECK(h2 < fund * 0.004);
    CHECK(h3 < fund * 0.004);
}

TEST_CASE("Spectrum tap and scope are populated", "[plugin]") {
    SpectrumTap tap;
    tap.prepare(48000.0);

    const int n = 32768;
    std::vector<float> in(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        in[static_cast<std::size_t>(i)] = 0.5f * static_cast<float>(std::sin(2.0 * kPi * 1000.0 * i / 48000.0));
    }
    tap.process(in.data(), n);

    int peakBand = 0;
    float best = -200.0f;
    for (int band = 0; band < SpectrumTap::kNumBands; ++band) {
        const float db = tap.bandDb(band);
        if (db > best) {
            best = db;
            peakBand = band;
        }
    }
    CHECK(peakBand >= 15);
    CHECK(peakBand <= 20);

    VocalPrepPlugin plugin;
    makeNeutral(plugin);
    preparePlugin(plugin);
    plugin.reset();

    std::vector<float> left(in), right(in);
    processInBlocks(plugin, left, right);

    std::array<float, 256 * 2> frames{};
    const int count = plugin.scope()->read(frames.data(), 256);
    CHECK(count > 0);
    bool nonZero = false;
    for (int i = 0; i < count * 2; ++i) nonZero = nonZero || frames[static_cast<std::size_t>(i)] != 0.0f;
    CHECK(nonZero);
}

TEST_CASE("Noise reduction removes a stationary floor", "[plugin]") {
    VocalPrepPlugin plugin;
    makeNeutral(plugin);
    setParam(plugin, "nr", 1.0f);
    setParam(plugin, "amount", 100.0f);
    setParam(plugin, "floor", 0.0f);
    // The preamp's auto gain adds ~1.4%, which swamps the residual measure:
    // isolate the denoiser (the JUCE test left it on because its tonal
    // reducer had already collapsed the sine).
    setParam(plugin, "pre_auto", 0.0f);

    const int n = 65536;
    std::vector<float> in(static_cast<std::size_t>(n)), out(static_cast<std::size_t>(n));
    std::uint32_t seed = 12345u;
    for (int i = 0; i < n; ++i) {
        seed = seed * 1664525u + 1013904223u;
        const float noise = (static_cast<float>((seed >> 8) & 0xFFFFu) / 32768.0f - 1.0f) * 0.09f;
        const float sine = 0.5f * static_cast<float>(std::sin(2.0 * kPi * 500.0 * i / 48000.0));
        in[static_cast<std::size_t>(i)] = sine + noise;
    }

    runProcessor(plugin, in.data(), out.data(), n);

    const float sineRms = 0.5f / std::sqrt(2.0f);
    const float outRms = rmsOf(out.data(), n);
    const float residual = std::sqrt(std::max(0.0f, outRms * outRms - sineRms * sineRms));
    // Steady-state peak (the oversampler's FIR rings briefly at start-up).
    const float outPeak = peakOf(out.data() + n / 2, n / 2);

    CHECK(outPeak > 0.42f);
    CHECK(outPeak < 0.62f);
    CHECK(residual < 0.03f);
}

TEST_CASE("Stereo-linked rider applies one gain", "[plugin]") {
    VocalPrepPlugin plugin;
    makeNeutral(plugin);
    setParam(plugin, "ride", 1.0f);
    setParam(plugin, "target", -18.0f);
    setParam(plugin, "ride_range", 18.0f);
    setParam(plugin, "ride_detector", 1.0f);
    setParam(plugin, "pre_auto", 0.0f);

    const int n = 48000;
    std::vector<float> left(static_cast<std::size_t>(n)), right(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        left[static_cast<std::size_t>(i)] = 0.5f * static_cast<float>(std::sin(2.0 * kPi * 500.0 * i / 48000.0));
        right[static_cast<std::size_t>(i)] = 0.05f * static_cast<float>(std::sin(2.0 * kPi * 500.0 * i / 48000.0));
    }

    preparePlugin(plugin);
    plugin.reset();
    processInBlocks(plugin, left, right);

    const float l = rmsOf(left.data() + n / 2, n / 2);
    const float r = rmsOf(right.data() + n / 2, n / 2);
    const float ratio = l > 0.0f ? r / l : 0.0f;
    CHECK(std::fabs(ratio - 0.1f) < 0.01f);
}

TEST_CASE("Rider onset is caught by the lookahead", "[plugin]") {
    const double sr = 48000.0;
    const int n = 96000; // 2 s
    std::vector<float> in(static_cast<std::size_t>(n)), out(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        in[static_cast<std::size_t>(i)] = 2.0f * static_cast<float>(std::sin(2.0 * kPi * 1000.0 * static_cast<double>(i) / sr));
    }

    VocalPrepPlugin plugin;
    makeNeutral(plugin);
    setParam(plugin, "ride", 1.0f);
    setParam(plugin, "target", -12.0f);
    setParam(plugin, "ride_range", 24.0f);
    setParam(plugin, "ride_detector", 1.0f);
    runProcessor(plugin, in.data(), out.data(), n);

    const int steady = n / 2;
    float steadyPeak = 0.0f;
    float settlePeak = 0.0f;
    for (int i = 0; i < n; ++i) {
        const float a = std::fabsf(out[static_cast<std::size_t>(i)]);
        if (i >= steady)
            steadyPeak = std::max(steadyPeak, a);
        else
            settlePeak = std::max(settlePeak, a);
    }

    CHECK(steadyPeak > 0.15f);
    CHECK(steadyPeak < 0.45f);
    CHECK(settlePeak < 0.8f);
    CHECK(std::isfinite(settlePeak));
}

TEST_CASE("Meter decay does not depend on the host block size", "[plugin]") {
    auto meterAfter = [](int blockSize) {
        VocalPrepPlugin plugin;
        makeNeutral(plugin);
        preparePlugin(plugin, blockSize);
        plugin.reset();

        std::vector<float> left(static_cast<std::size_t>(blockSize)), right(static_cast<std::size_t>(blockSize));
        int written = 0;
        while (written < 4096) {
            for (int i = 0; i < blockSize; ++i) {
                const bool impulse = (written + i) == 0;
                left[static_cast<std::size_t>(i)] = impulse ? 0.8f : 0.0f;
                right[static_cast<std::size_t>(i)] = left[static_cast<std::size_t>(i)];
            }
            float* channels[2] = {left.data(), right.data()};
            plugin.process(makeContext(kSampleRate, blockSize),
                           opk::AudioBlock{channels, 2, blockSize}, {});
            written += blockSize;
        }
        return plugin.meters().value(plugin.meters().find("in.l"));
    };

    const float small = meterAfter(64);
    const float large = meterAfter(512);
    CHECK(std::fabsf(small - large) < 0.002f);
}

// ---------------------------------------------------------------- Presets

TEST_CASE("Init preset covers every parameter", "[presets]") {
    VocalPrepPlugin plugin;

    // Move every parameter away from its default value.
    for (int i = 0; i < VocalPrepPlugin::kNumParams; ++i) {
        const opk::ParamInfo& info = plugin.params().info(i);
        const float span = info.max - info.min;
        const float away = info.defaultValue + (info.defaultValue < info.min + span * 0.5f
                                                   ? span * 0.9f
                                                   : -span * 0.9f);
        plugin.paramChanged(i, std::clamp(away, info.min, info.max));
    }

    plugin.setProgram(0); // Init Unity

    bool allDefaults = true;
    for (int i = 0; i < VocalPrepPlugin::kNumParams; ++i) {
        if (std::fabs(plugin.paramValue(i) - plugin.params().info(i).defaultValue) > 1.0e-5f) allDefaults = false;
    }
    CHECK(allDefaults);
}

TEST_CASE("Twenty-three factory presets are well formed", "[presets]") {
    VocalPrepPlugin plugin;
    CHECK(plugin.numPrograms() == 23);

    bool namesOk = true;
    for (int i = 0; i < plugin.numPrograms(); ++i) {
        const char* name = plugin.programName(i);
        if (name == nullptr || *name == '\0') namesOk = false;
        for (int j = 0; j < i; ++j) {
            if (std::strcmp(name, plugin.programName(j)) == 0) namesOk = false;
        }
    }
    CHECK(namesOk);

    // Every value in every preset must round-trip through its parameter range
    // (catches typos outside the min/max of a control).
    int count = 0;
    const auto* table = VocalPrepPlugin::presets(count);
    bool inRange = true;
    for (int preset = 0; preset < count; ++preset) {
        for (int e = 0; e < table[preset].numEntries; ++e) {
            const auto& entry = table[preset].entries[e];
            const opk::ParamIndex index = plugin.params().find(entry.id);
            if (index == opk::kInvalidParam) {
                inRange = false;
                continue;
            }
            const float back = plugin.params().denormalise(
                index, plugin.params().normalise(index, entry.value));
            if (std::fabs(back - entry.value) > 0.51f) inRange = false;
        }
    }
    CHECK(inRange);

    // Switching back and forth must land on exactly the same state.
    bool stable = true;
    for (int preset = 0; preset < count; ++preset) {
        plugin.setProgram(preset);
        std::array<float, VocalPrepPlugin::kNumParams> first{};
        for (int i = 0; i < VocalPrepPlugin::kNumParams; ++i) first[static_cast<std::size_t>(i)] = plugin.paramValue(i);

        plugin.setProgram(0);
        plugin.setProgram(19);
        plugin.setProgram(preset);

        for (int i = 0; i < VocalPrepPlugin::kNumParams; ++i) {
            if (std::fabs(plugin.paramValue(i) - first[static_cast<std::size_t>(i)]) > 1.0e-6f) stable = false;
        }
    }
    CHECK(stable);

    // A named preset applies its intended moves.
    int popLead = 0;
    for (int i = 0; i < plugin.numPrograms(); ++i) {
        if (std::strcmp(plugin.programName(i), "Modern Pop Lead") == 0) popLead = i;
    }

    plugin.setProgram(popLead);
    CHECK(std::fabsf(getParam(plugin, "lo_gain") - (-5.0f)) < 0.01f);
    CHECK(std::fabsf(getParam(plugin, "hpf_freq") - 100.0f) < 0.01f);
    CHECK(std::fabsf(getParam(plugin, "pre_model") - 1.0f) < 0.01f);

    plugin.setProgram(0);
    CHECK(std::fabsf(getParam(plugin, "lo_gain") - (-4.0f)) < 0.01f);
}

// ------------------------------------------------------------ OPK additions

TEST_CASE("Parameter surface is complete and consistent", "[opk]") {
    VocalPrepPlugin plugin;
    CHECK(plugin.params().size() == static_cast<int>(opk::generated::kVocalPrepParams.size()));
    CHECK(plugin.params().size() == VocalPrepPlugin::kNumParams);

    bool idsUnique = true;
    for (int i = 0; i < plugin.params().size(); ++i) {
        const opk::ParamInfo& info = plugin.params().info(i);
        if (info.id.empty()) idsUnique = false;
        for (int j = 0; j < i; ++j) {
            if (info.id == plugin.params().info(j).id) idsUnique = false;
        }
        CHECK(info.defaultValue >= info.min);
        CHECK(info.defaultValue <= info.max);
    }
    CHECK(idsUnique);

    // The generated manifest and the registry agree.
    CHECK(opk::generated::kVocalPrepParams.size() == static_cast<std::size_t>(VocalPrepPlugin::kNumParams));
    CHECK(plugin.meters().find("out.l") != opk::kInvalidMeter);
    CHECK(plugin.meters().find("noise_floor") != opk::kInvalidMeter);
    CHECK(plugin.meters().find("res_f1") != opk::kInvalidMeter);
    CHECK(plugin.meters().find("res_c12") != opk::kInvalidMeter);
}

TEST_CASE("Rendering is deterministic", "[opk]") {
    const int n = 16384;
    std::vector<float> in(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        in[static_cast<std::size_t>(i)] = 0.4f * static_cast<float>(std::sin(2.0 * kPi * 440.0 * i / 48000.0));
    }

    auto render = [&](std::vector<float>& out) {
        VocalPrepPlugin plugin;
        setParam(plugin, "pre_char", 60.0f);
        setParam(plugin, "pre_trafo", 40.0f);
        setParam(plugin, "amount", 70.0f);
        runProcessor(plugin, in.data(), out.data(), n);
    };

    std::vector<float> a(static_cast<std::size_t>(n)), b(static_cast<std::size_t>(n));
    render(a);
    render(b);

    bool identical = true;
    for (int i = 0; i < n; ++i) {
        std::uint32_t ba = 0, bb = 0;
        std::memcpy(&ba, &a[static_cast<std::size_t>(i)], sizeof(ba));
        std::memcpy(&bb, &b[static_cast<std::size_t>(i)], sizeof(bb));
        if (ba != bb) identical = false;
    }
    CHECK(identical);
}

TEST_CASE("Extreme parameter values stay finite", "[opk]") {
    for (const bool useMax : {false, true}) {
        VocalPrepPlugin plugin;
        for (int i = 0; i < VocalPrepPlugin::kNumParams; ++i) {
            const opk::ParamInfo& info = plugin.params().info(i);
            plugin.paramChanged(i, useMax ? info.max : info.min);
        }

        preparePlugin(plugin, 256);
        plugin.reset();

        const int n = 4096;
        std::vector<float> left(static_cast<std::size_t>(n)), right(static_cast<std::size_t>(n));
        for (int i = 0; i < n; ++i) {
            const float s = 0.5f * static_cast<float>(std::sin(2.0 * kPi * 1000.0 * i / 48000.0));
            left[static_cast<std::size_t>(i)] = s;
            right[static_cast<std::size_t>(i)] = -s;
        }
        processInBlocks(plugin, left, right, 256);

        bool finite = true;
        float peak = 0.0f;
        for (int i = 0; i < n; ++i) {
            finite = finite && std::isfinite(left[static_cast<std::size_t>(i)]) &&
                     std::isfinite(right[static_cast<std::size_t>(i)]);
            peak = std::max(peak, std::fabsf(left[static_cast<std::size_t>(i)]));
        }
        CHECK(finite);
        CHECK(peak < 1.0e6f);
    }
}

TEST_CASE("Mono input processes", "[opk]") {
    VocalPrepPlugin plugin;
    preparePlugin(plugin, 128);
    plugin.reset();

    std::vector<float> mono(8192);
    for (int i = 0; i < 8192; ++i) {
        mono[static_cast<std::size_t>(i)] = 0.5f * static_cast<float>(std::sin(2.0 * kPi * 1000.0 * i / 48000.0));
    }

    for (int offset = 0; offset < 8192; offset += 128) {
        float* channels[1] = {mono.data() + offset};
        plugin.process(makeContext(kSampleRate, 128), opk::AudioBlock{channels, 1, 128}, {});
    }

    bool finite = true;
    for (float sample : mono) finite = finite && std::isfinite(sample);
    CHECK(finite);
    CHECK(rmsOf(mono.data() + 4096, 4096) > 0.0f);
}

TEST_CASE("Sample rates stay finite and inside the latency budget", "[opk]") {
    bool allFinite = true;
    bool latencyOk = true;

    for (const double sr : {44100.0, 48000.0, 96000.0}) {
        VocalPrepPlugin plugin;
        makeNeutral(plugin);
        preparePlugin(plugin, 256, sr);
        plugin.reset();

        const int n = 8192;
        std::vector<float> left(static_cast<std::size_t>(n)), right(static_cast<std::size_t>(n));
        for (int i = 0; i < n; ++i) {
            left[static_cast<std::size_t>(i)] = 0.5f * static_cast<float>(std::sin(2.0 * kPi * 997.0 * i / sr));
            right[static_cast<std::size_t>(i)] = left[static_cast<std::size_t>(i)];
        }
        processInBlocks(plugin, left, right, 256, sr);

        for (int i = 0; i < n; ++i) {
            if (!std::isfinite(left[static_cast<std::size_t>(i)])) allFinite = false;
            if (!std::isfinite(right[static_cast<std::size_t>(i)])) allFinite = false;
        }
        if (1000.0 * static_cast<double>(plugin.latencySamples()) / sr >= 40.0) latencyOk = false;
    }

    CHECK(allFinite);
    CHECK(latencyOk);
}

TEST_CASE("State round-trips through the OPK chunk", "[opk]") {
    VocalPrepPlugin a;
    a.setProgram(2);
    setParam(a, "gain", 3.0f);
    setParam(a, "target", -18.0f);

    std::array<std::byte, 8192> storage{};
    opk::StateWriter writer(storage);
    REQUIRE(writer.ok());
    a.saveState(writer);
    REQUIRE(writer.finalize());
    REQUIRE(writer.ok());

    VocalPrepPlugin b;
    opk::StateReader reader(std::span<const std::byte>(storage.data(), writer.bytesWritten()));
    REQUIRE(reader.ok());
    REQUIRE(b.loadState(reader));

    CHECK(std::fabsf(getParam(b, "gain") - 3.0f) < 0.001f);
    CHECK(std::fabsf(getParam(b, "target") - (-18.0f)) < 0.001f);
    CHECK(b.currentProgram() == 2);

    // Truncated payloads are rejected rather than half-applied.
    opk::StateReader shortReader(std::span<const std::byte>(storage.data(), writer.bytesWritten() - 2));
    VocalPrepPlugin c;
    CHECK_FALSE(c.loadState(shortReader));
}

TEST_CASE("Analyzer reports levels and detects a resonance", "[analyzer]")
{
    vocalprep::Analyzer analyzer;
    analyzer.prepare(48000.0);
    analyzer.setResonanceSettings(6.0f, 200.0f, 12000.0f);

    std::vector<float> block(512);
    int written = 0;
    for (int b = 0; b < 100; ++b)
    {
        for (int i = 0; i < 512; ++i)
            block[(size_t)i] = 0.3f * (float)std::sin(2.0 * kPi * 1000.0 * (written + i) / 48000.0);
        analyzer.analyze(block.data(), block.data(), 512);
        written += 512;
    }

    const auto snapshot = analyzer.snapshot();
    CHECK(snapshot.rmsDb > -30.0f);
    CHECK(snapshot.numResonances > 0);
}

TEST_CASE("Resonance suppressor cuts the targeted band", "[resonance]")
{
    const int n = 48000;
    std::vector<float> input((size_t)n), output((size_t)n);
    for (int i = 0; i < n; ++i)
        input[(size_t)i] = 0.3f * (float)std::sin(2.0 * kPi * 1000.0 * i / 48000.0);
    output = input;

    vocalprep::ResonanceSuppressor suppressor;
    suppressor.prepare(48000.0);
    const vocalprep::ResonanceBand band { 1000.0f, 12.0f, true };

    for (int pos = 0; pos < n; pos += 512)
    {
        // 48000 is not a multiple of 512: the last block is partial. Passing a
        // full 512 there would write past the end of the buffer.
        const int block = std::min(512, n - pos);
        suppressor.setBands(&band, 1, 12.0f, 6.0f, 6.0f, 50.0f, 100.0f);
        suppressor.process(output.data() + pos, output.data() + pos, block);
    }

    auto rmsTail = [](const std::vector<float>& x)
    {
        double sum = 0.0;
        int count = 0;
        for (size_t i = x.size() / 2; i < x.size(); ++i) { sum += (double)x[i] * x[i]; ++count; }
        return (float)std::sqrt(sum / count);
    };

    CHECK(suppressor.bandReductionDb(0) > 3.0f);
    CHECK(rmsTail(output) < rmsTail(input) * 0.8f);
}

TEST_CASE("Mic model colors the chain without changing latency", "[mic]") {
    const int n = 24000;
    std::vector<float> input(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i)
        input[static_cast<std::size_t>(i)] =
            0.25f * static_cast<float>(std::sin(2.0 * kPi * 4000.0 * i / kSampleRate));

    auto render = [&](bool on, int profile) {
        VocalPrepPlugin plugin;
        makeNeutral(plugin);
        setParam(plugin, "mic_on", on ? 1.0f : 0.0f);
        setParam(plugin, "mic_profile", static_cast<float>(profile));
        preparePlugin(plugin);
        plugin.reset();
        std::vector<float> left = input, right = input;
        processInBlocks(plugin, left, right);
        return left;
    };

    const auto off = render(false, 0);
    const auto on = render(true, 17); // Shure SM58

    const float magOff = magnitudeAt(off, 4000.0);
    const float magOn = magnitudeAt(on, 4000.0);
    CHECK(magOn > magOff * 1.2f); // the measured profile boosts around 4 kHz

    // Latency is fixed topology: the FIR delay is always paid.
    VocalPrepPlugin a, b;
    preparePlugin(a);
    setParam(b, "mic_on", 1.0f);
    preparePlugin(b);
    CHECK(a.latencySamples() == b.latencySamples());
}

TEST_CASE("Resonance stage suppresses a tone in the chain", "[resonance]") {
    const int n = 96000; // 2 s
    std::vector<float> input(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i)
        input[static_cast<std::size_t>(i)] =
            0.3f * static_cast<float>(std::sin(2.0 * kPi * 1000.0 * i / kSampleRate));

    auto render = [&](bool on) {
        VocalPrepPlugin plugin;
        makeNeutral(plugin);
        setParam(plugin, "res_on", on ? 1.0f : 0.0f);
        setParam(plugin, "res_mode", 0.0f);
        setParam(plugin, "res_depth", 12.0f);
        setParam(plugin, "res_sens", 6.0f);
        setParam(plugin, "res_sharp", 6.0f);
        setParam(plugin, "res_speed", 50.0f);
        setParam(plugin, "res_mix", 100.0f);
        setParam(plugin, "res_lo", 200.0f);
        setParam(plugin, "res_hi", 12000.0f);
        preparePlugin(plugin);
        plugin.reset();
        std::vector<float> left = input, right = input;
        processInBlocks(plugin, left, right);
        return left;
    };

    const auto off = render(false);
    const auto on = render(true);

    auto tailRms = [](const std::vector<float>& x) {
        double sum = 0.0;
        int count = 0;
        for (std::size_t i = x.size() / 2; i < x.size(); ++i) {
            sum += static_cast<double>(x[i]) * x[i];
            ++count;
        }
        return static_cast<float>(std::sqrt(sum / count));
    };

    CHECK(tailRms(on) < tailRms(off) * 0.9f);

    // Zero-latency stage: PDC does not move with the toggle.
    VocalPrepPlugin a, b;
    preparePlugin(a);
    setParam(b, "res_on", 1.0f);
    preparePlugin(b);
    CHECK(a.latencySamples() == b.latencySamples());
}

TEST_CASE("Smart arms the autos, releases on writes and stops when off", "[smart]") {
    VocalPrepPlugin plugin;
    preparePlugin(plugin);
    makeNeutral(plugin);

    auto runBlock = [&]() {
        std::vector<float> left(512, 0.1f), right(512, 0.1f);
        processInBlocks(plugin, left, right);
    };

    setParam(plugin, "smart", 1.0f);
    runBlock();
    CHECK(getParam(plugin, "in_auto") == 1.0f);
    CHECK(getParam(plugin, "nr_auto") == 1.0f);
    CHECK(getParam(plugin, "ride_auto") == 1.0f);
    CHECK(getParam(plugin, "res_on") == 1.0f);

    // A user write to an owned parameter releases its auto; the value sticks.
    setParam(plugin, "amount", 33.0f);
    runBlock();
    CHECK(getParam(plugin, "nr_auto") == 0.0f);
    CHECK(std::fabsf(getParam(plugin, "amount") - 33.0f) < 0.001f);

    // Smart off stops the remaining autos but keeps the decided values.
    setParam(plugin, "smart", 0.0f);
    runBlock();
    CHECK(getParam(plugin, "in_auto") == 0.0f);
    CHECK(getParam(plugin, "ride_auto") == 0.0f);
}

TEST_CASE("Preamp output trim applies on the OPK parameter surface", "[plugin]") {
    auto render = [](float outputDb) {
        VocalPrepPlugin plugin;
        preparePlugin(plugin);
        makeNeutral(plugin);
        setParam(plugin, "pre_out", outputDb);
        setParam(plugin, "pre_auto", 0.0f);
        setParam(plugin, "ride", 0.0f);
        plugin.reset();

        const int n = 9600;
        std::vector<float> left(static_cast<std::size_t>(n)), right(static_cast<std::size_t>(n));
        for (int i = 0; i < n; ++i) {
            left[static_cast<std::size_t>(i)] =
                0.2f * static_cast<float>(std::sin(2.0 * kPi * 1000.0 * i / kSampleRate));
        }
        right = left;
        processInBlocks(plugin, left, right);
        return peakOf(left.data(), n);
    };

    const float base = render(0.0f);
    const float boosted = render(12.0f);
    REQUIRE(base > 1.0e-4f);
    const float ratio = boosted / base;
    CHECK(ratio > 3.0f);
    CHECK(ratio < 5.0f);
}

TEST_CASE("Preamp bank runs all ten models with constant latency", "[dsp]") {
    const int n = 9600;
    std::vector<float> input(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i)
        input[static_cast<std::size_t>(i)] =
            0.2f * static_cast<float>(std::sin(2.0 * kPi * 440.0 * i / kSampleRate));

    int latency = -1;
    for (int model = 0; model <= 9; ++model) {
        Preamp pre;
        pre.prepare(kSampleRate, kBlockSize);
        pre.setModel(static_cast<PreModel>(model));
        pre.setChar(0.5);
        pre.setPreGainDb(6.0);
        pre.setLowShelf(120.0, 0.0);

        std::vector<float> out = input;
        for (int pos = 0; pos < n; pos += kBlockSize) {
            const int block = std::min(kBlockSize, n - pos);
            pre.process(out.data() + pos, block);
        }

        const float peak = peakOf(out.data(), n);
        CHECK(std::isfinite(peak));
        CHECK(peak > 0.005f);
        CHECK(peak < 4.0f);

        if (latency < 0) latency = pre.latencyInSamples();
        CHECK(pre.latencyInSamples() == latency);
    }
}
