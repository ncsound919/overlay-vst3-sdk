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
#include <complex>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <span>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/benchmark/catch_benchmark.hpp>

#include "VocalPrepPlugin.h"
#include "dsp/Analyzer.h"
#include "dsp/BjtStage.h"
#include "dsp/Biquad.h"
#include "dsp/MaskingEstimator.h"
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
    for (int i = 0; i < n; ++i) p = std::max(p, std::fabs(x[i]));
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
    for (int band = 1; band <= 8; ++band) {
        const std::string prefix = "eq" + std::to_string(band) + "_";
        setParam(plugin, (prefix + "on").c_str(), 0.0f);
        setParam(plugin, (prefix + "gain").c_str(), 0.0f);
        setParam(plugin, (prefix + "type").c_str(), 0.0f);
        setParam(plugin, (prefix + "q").c_str(), 0.707f);
    }
    setParam(plugin, "ride", 0.0f);
    setParam(plugin, "nr", 0.0f);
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
    CHECK(std::fabs(peakOf(out.data(), n) - expected) < 0.03f);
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
    CHECK(std::fabs(gain - expected) < expected * 0.01f);
}

TEST_CASE("Biquad coefficient changes ramp when armed", "[dsp]") {
    const int n = 1024;
    const std::vector<float> dc(static_cast<std::size_t>(n), 0.5f);

    // Armed ramp: after the filter has run, a design change glides from the
    // applied coefficients instead of stepping the state.
    Biquad ramped;
    ramped.setSampleRate(48000.0);
    ramped.setRampSamples(480);
    ramped.setIdentity();
    std::vector<float> buf = dc;
    ramped.process(buf.data(), n);
    ramped.setShelfLow(200.0, 0.7, 12.0, 1.0); // DC gain ~4x
    ramped.process(buf.data(), n);
    CHECK(buf[0] < 0.55f);   // starts from the applied design
    CHECK(buf[479] < 1.0f);  // still between the two designs
    CHECK(buf[n - 1] > 1.9f); // and reaches the new steady state

    // Before anything has run there is no state to protect: the first design
    // applies immediately, exactly like a filter designed from the start.
    Biquad first;
    first.setSampleRate(48000.0);
    first.setRampSamples(480);
    first.setShelfLow(200.0, 0.7, 12.0, 1.0);

    Biquad reference;
    reference.setSampleRate(48000.0);
    reference.setShelfLow(200.0, 0.7, 12.0, 1.0);

    std::vector<float> a = dc, b = dc;
    first.process(a.data(), n);
    reference.process(b.data(), n);
    bool identical = true;
    for (int i = 0; i < n; ++i)
        identical = identical && a[static_cast<std::size_t>(i)] == b[static_cast<std::size_t>(i)];
    CHECK(identical);
}

// -------------------------------------------------------------------- Rider

TEST_CASE("BJT common-emitter stage is stable and calibrated", "[dsp]") {
    BjtStage bjt;
    bjt.prepare(48000.0);

    CHECK(std::isfinite(bjt.smallSignalGain()));
    CHECK(bjt.smallSignalGain() > 1.0);

    bjt.reset();
    const float small = bjt.process(0.001f);
    CHECK(std::fabs(small - 0.001f) < 0.001f);

    bjt.reset();
    float peak = 0.0f;
    bool finite = true;
    for (int i = 0; i < 48000; ++i) {
        const float x = 2.0f * static_cast<float>(std::sin(2.0 * kPi * 1000.0 * i / 48000.0));
        const float y = bjt.process(x);
        finite = finite && std::isfinite(y);
        peak = std::max(peak, std::fabs(y));
    }
    CHECK(finite);
    CHECK(peak <= 4.0f); // the stage clamps at its hard bound
    CHECK(peak > 0.1f);
}

TEST_CASE("Masking estimator follows level and masks around a tone", "[dsp]") {
    MaskingEstimator mask;
    mask.prepare(30.0, 18000.0);

    std::array<float, MaskingEstimator::kNumBands> quiet{};
    std::array<float, MaskingEstimator::kNumBands> loud{};
    std::array<float, MaskingEstimator::kNumBands> tone{};
    for (int band = 0; band < MaskingEstimator::kNumBands; ++band) {
        quiet[static_cast<std::size_t>(band)] = -80.0f;
        loud[static_cast<std::size_t>(band)] = -40.0f;
        tone[static_cast<std::size_t>(band)] = -80.0f;
    }
    tone[18] = -10.0f;

    mask.compute(quiet.data());
    const float quietFloor = mask.noiseFloorDb();
    mask.compute(loud.data());
    const float loudFloor = mask.noiseFloorDb();
    mask.compute(tone.data());
    const float toneFloor = mask.noiseFloorDb();

    CHECK(loudFloor > quietFloor + 20.0f);
    CHECK(mask.thresholdDb(18) > mask.thresholdDb(2) + 10.0f);
    CHECK(toneFloor > quietFloor);
}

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

    CHECK(std::fabs(peakOf(clean.data(), n) - 0.3f) < 0.02f);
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
    CHECK(std::fabs(peakOf(bypassed.data(), n) - 0.3f) < 0.02f);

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

TEST_CASE("Preamp pad and phase toggles are smoothed", "[dsp]") {
    const int n = 4096;
    auto render = [&](bool togglePad, bool togglePhase) {
        // One continuous tone split in two halves, so the only discontinuity
        // can come from the parameter toggle between them.
        std::vector<float> buf(static_cast<std::size_t>(2 * n));
        for (int i = 0; i < 2 * n; ++i)
            buf[static_cast<std::size_t>(i)] =
                0.25f * static_cast<float>(std::sin(2.0 * kPi * 1000.0 * i / kSampleRate));

        Preamp pre;
        pre.prepare(kSampleRate, kBlockSize);
        pre.setModel(PreModel::clean);
        pre.setPreGainDb(0.0);
        pre.setChar(0.0);
        pre.setAutoGain(false);
        pre.setLowShelf(120.0, 0.0);
        pre.process(buf.data(), n); // settle the filters on the first half

        if (togglePad) pre.setPad(true);
        if (togglePhase) pre.setPhase(true);
        pre.process(buf.data() + n, n);

        float maxStep = 0.0f;
        for (int i = n + 1; i < 2 * n; ++i)
            maxStep = std::max(maxStep, std::fabs(buf[static_cast<std::size_t>(i)] -
                                                 buf[static_cast<std::size_t>(i - 1)]));
        return maxStep;
    };

    const float steady = render(false, false);
    const float padded = render(true, false);
    const float inverted = render(false, true);

    // A hard 20 dB pad step or polarity flip would jump by ~0.2 in one
    // sample; smoothed moves stay near the tone's own slope.
    CHECK(steady > 0.01f);
    CHECK(padded < steady * 2.0f);
    CHECK(inverted < steady * 2.0f);
}

// ------------------------------------------------------------ Plugin: EQ

TEST_CASE("Eight-band EQ cuts and boosts through the plugin", "[plugin]") {
    const int n = 32768;
    std::vector<float> low(static_cast<std::size_t>(n)), lowOut(static_cast<std::size_t>(n));
    std::vector<float> high(static_cast<std::size_t>(n)), highOut(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        low[static_cast<std::size_t>(i)] = 0.5f * static_cast<float>(std::sin(2.0 * kPi * 100.0 * i / 48000.0));
        high[static_cast<std::size_t>(i)] = 0.5f * static_cast<float>(std::sin(2.0 * kPi * 5000.0 * i / 48000.0));
    }

    // One plugin instance is ~200 KB: heap-allocate instead of keeping five
    // of them alive on the test thread's stack.
    {
        auto plugin = std::make_unique<VocalPrepPlugin>();
        makeNeutral(*plugin);
        setParam(*plugin, "eq1_on", 1.0f);
        setParam(*plugin, "eq1_type", 3.0f); // Low Cut 12
        setParam(*plugin, "eq1_freq", 1000.0f);
        setParam(*plugin, "eq1_q", 0.707f);

        runProcessor(*plugin, low.data(), lowOut.data(), n);
        runProcessor(*plugin, high.data(), highOut.data(), n);

        CHECK(rmsOf(lowOut.data(), n) < 0.08f);
        CHECK(rmsOf(highOut.data(), n) > 0.25f);
    }

    {
        auto plugin = std::make_unique<VocalPrepPlugin>();
        makeNeutral(*plugin);
        setParam(*plugin, "eq8_on", 1.0f);
        setParam(*plugin, "eq8_type", 5.0f); // High Cut 12
        setParam(*plugin, "eq8_freq", 2000.0f);
        setParam(*plugin, "eq8_q", 0.707f);

        runProcessor(*plugin, high.data(), highOut.data(), n);
        runProcessor(*plugin, low.data(), lowOut.data(), n);

        CHECK(rmsOf(highOut.data(), n) < 0.08f);
        CHECK(rmsOf(lowOut.data(), n) > 0.25f);
    }

    std::vector<float> tone(static_cast<std::size_t>(n)), toneOut(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i)
        tone[static_cast<std::size_t>(i)] = 0.25f * static_cast<float>(std::sin(2.0 * kPi * 1000.0 * i / 48000.0));

    {
        auto plugin = std::make_unique<VocalPrepPlugin>();
        makeNeutral(*plugin);
        setParam(*plugin, "eq3_on", 1.0f);
        setParam(*plugin, "eq3_type", 0.0f); // Bell
        setParam(*plugin, "eq3_freq", 1000.0f);
        setParam(*plugin, "eq3_gain", 12.0f);
        setParam(*plugin, "eq3_q", 1.0f);

        runProcessor(*plugin, tone.data(), toneOut.data(), n);
        CHECK(rmsOf(toneOut.data(), n) > 2.5f * rmsOf(tone.data(), n));
    }

    {
        auto plugin = std::make_unique<VocalPrepPlugin>();
        makeNeutral(*plugin);
        setParam(*plugin, "eq4_on", 1.0f);
        setParam(*plugin, "eq4_type", 2.0f); // High Shelf
        setParam(*plugin, "eq4_freq", 2000.0f);
        setParam(*plugin, "eq4_gain", 12.0f);
        runProcessor(*plugin, high.data(), highOut.data(), n);
        runProcessor(*plugin, low.data(), lowOut.data(), n);
        CHECK(rmsOf(highOut.data(), n) > 1.5f * rmsOf(high.data(), n));
        CHECK(std::fabs(rmsOf(lowOut.data(), n) - rmsOf(low.data(), n)) < 0.02f);
    }

    {
        auto plugin = std::make_unique<VocalPrepPlugin>();
        makeNeutral(*plugin);
        setParam(*plugin, "eq5_on", 1.0f);
        setParam(*plugin, "eq5_type", 7.0f); // Notch
        setParam(*plugin, "eq5_freq", 1000.0f);
        setParam(*plugin, "eq5_q", 2.0f);
        runProcessor(*plugin, tone.data(), toneOut.data(), n);
        CHECK(rmsOf(toneOut.data(), n) < 0.2f * rmsOf(tone.data(), n));
    }
}

TEST_CASE("EQ band dynamics pull a hot band toward flat", "[plugin]") {
    const int n = 32768;
    std::vector<float> loud(static_cast<std::size_t>(n)), quiet(static_cast<std::size_t>(n));
    std::vector<float> loudOut(static_cast<std::size_t>(n)), quietOut(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        const float phase = 2.0f * static_cast<float>(kPi) * 1000.0f * static_cast<float>(i) / 48000.0f;
        loud[static_cast<std::size_t>(i)] = 0.7f * std::sin(phase);
        quiet[static_cast<std::size_t>(i)] = 0.01f * std::sin(phase);
    }

    const auto render = [&](const std::vector<float>& in, std::vector<float>& out) {
        VocalPrepPlugin plugin;
        makeNeutral(plugin);
        setParam(plugin, "eq3_on", 1.0f);
        setParam(plugin, "eq3_type", 0.0f); // Bell
        setParam(plugin, "eq3_freq", 1000.0f);
        setParam(plugin, "eq3_gain", 12.0f);
        setParam(plugin, "eq3_q", 1.0f);
        setParam(plugin, "eq3_dyn_on", 1.0f);
        setParam(plugin, "eq3_dyn_thresh", -30.0f);
        setParam(plugin, "eq3_dyn_ratio", 8.0f);
        setParam(plugin, "eq3_dyn_range", 18.0f);
        runProcessor(plugin, in.data(), out.data(), n);
    };

    render(loud, loudOut);
    render(quiet, quietOut);

    const float loudBoost = rmsOf(loudOut.data(), n) / rmsOf(loud.data(), n);
    const float quietBoost = rmsOf(quietOut.data(), n) / rmsOf(quiet.data(), n);
    CHECK(quietBoost > loudBoost * 1.4f);
}

// ------------------------------------------------------------ DSP: EQ

TEST_CASE("Matched EQ bell and shelf track the analog prototype", "[dsp]") {
    // RBJ cookbook magnitude of the analog prototype the bands model.
    const auto prototypeDb = [](EqBandType type, double hz, double f0, double gain,
                                double q) {
        const double A = std::pow(10.0, gain / 40.0);
        const double w0 = 2.0 * kPi * std::min(f0, 48000.0 * 0.49) / 48000.0;
        const double alpha = std::sin(w0) / (2.0 * q);
        const double c = std::cos(w0);
        double b0 = 0, b1 = 0, b2 = 0, a0 = 0, a1 = 0, a2 = 0;
        if (type == EqBandType::Bell) {
            b0 = 1 + alpha * A; b1 = -2 * c; b2 = 1 - alpha * A;
            a0 = 1 + alpha / A; a1 = -2 * c; a2 = 1 - alpha / A;
        } else if (type == EqBandType::LowShelf) {
            const double sA = std::sqrt(A);
            b0 = A * ((A + 1) - (A - 1) * c + 2 * sA * alpha);
            b1 = 2 * A * ((A - 1) - (A + 1) * c);
            b2 = A * ((A + 1) - (A - 1) * c - 2 * sA * alpha);
            a0 = (A + 1) + (A - 1) * c + 2 * sA * alpha;
            a1 = -2 * ((A - 1) + (A + 1) * c);
            a2 = (A + 1) + (A - 1) * c - 2 * sA * alpha;
        } else { // High shelf
            const double sA = std::sqrt(A);
            b0 = A * ((A + 1) + (A - 1) * c + 2 * sA * alpha);
            b1 = -2 * A * ((A - 1) + (A + 1) * c);
            b2 = A * ((A + 1) + (A - 1) * c - 2 * sA * alpha);
            a0 = (A + 1) - (A - 1) * c + 2 * sA * alpha;
            a1 = 2 * ((A - 1) - (A + 1) * c);
            a2 = (A + 1) - (A - 1) * c - 2 * sA * alpha;
        }
        const double w = 2.0 * kPi * std::min(hz, 48000.0 * 0.499) / 48000.0;
        const std::complex<double> z1 = std::polar(1.0, -w), z2 = z1 * z1;
        const double mag = std::abs((b0 + b1 * z1 + b2 * z2) / (a0 + a1 * z1 + a2 * z2));
        return 20.0 * std::log10(std::max(mag, 1e-12));
    };

    const auto errorOf = [&](EqBandType type, double f0, double gain, double q,
                             double& rms, double& worst) {
        EightBandEq eq;
        eq.prepare(48000.0);
        EqBandSettings s;
        s.on = true;
        s.type = type;
        s.freq = static_cast<float>(f0);
        s.gainDb = static_cast<float>(gain);
        s.q = static_cast<float>(q);
        eq.setBand(0, s);

        double sum = 0;
        int count = 0;
        worst = 0;
        for (double hz = 100.0; hz <= 16000.0; hz *= 1.05) {
            const double error = eq.magnitudeDb(hz) - prototypeDb(type, hz, f0, gain, q);
            sum += error * error;
            ++count;
            worst = std::max(worst, std::fabs(error));
        }
        rms = std::sqrt(sum / count);
    };

    double rms = 0, worst = 0;
    errorOf(EqBandType::Bell, 1000.0, 12.0, 1.0, rms, worst);
    CHECK(rms < 0.5);
    CHECK(worst < 1.0);

    // 8 kHz shelf: the region where a bilinear SVF cramps hardest.
    errorOf(EqBandType::HighShelf, 8000.0, 12.0, 0.707, rms, worst);
    CHECK(rms < 0.5);
    CHECK(worst < 1.0);

    errorOf(EqBandType::LowShelf, 200.0, -9.0, 1.2, rms, worst);
    CHECK(rms < 0.5);
    CHECK(worst < 1.0);
}

TEST_CASE("Matched EQ stays bounded under fast modulation", "[dsp]") {
    EightBandEq eq;
    eq.prepare(48000.0);

    std::vector<float> buf(256);
    uint32_t rng = 0x12345678u;
    float peak = 0.0f;
    bool finite = true;
    EqBandSettings s;
    s.on = true;
    s.type = EqBandType::Bell;

    for (int block = 0; block < 400; ++block) {
        s.freq = 100.0f + 15000.0f * static_cast<float>((block * 37) % 100) / 100.0f;
        s.gainDb = static_cast<float>((block * 53) % 37) - 18.0f;
        s.q = 0.2f + 20.0f * static_cast<float>((block * 17) % 100) / 100.0f;
        eq.setBand(0, s);

        for (auto& v : buf) {
            rng = rng * 1664525u + 1013904223u;
            v = static_cast<float>(rng >> 9) * (1.0f / 4194304.0f) - 1.0f;
        }
        eq.process(buf.data(), static_cast<int>(buf.size()));
        for (const float v : buf) {
            finite = finite && std::isfinite(v);
            peak = std::max(peak, std::fabs(v));
        }
    }
    CHECK(finite);
    CHECK(peak < 32.0f);
}

TEST_CASE("Zero-gain EQ bands are exact identities", "[dsp]") {
    EightBandEq eq;
    eq.prepare(48000.0);

    std::vector<float> in(512);
    for (int i = 0; i < 512; ++i)
        in[static_cast<std::size_t>(i)] =
            0.5f * static_cast<float>(std::sin(2.0 * kPi * 997.0 * i / 48000.0));

    EqBandSettings s;
    s.on = true;
    s.freq = 1000.0f;
    s.gainDb = 0.0f;
    s.q = 2.0f;
    for (EqBandType type : {EqBandType::Bell, EqBandType::LowShelf, EqBandType::HighShelf}) {
        s.type = type;
        eq.setBand(0, s);
        std::vector<float> out = in;
        eq.process(out.data(), static_cast<int>(out.size()));
        bool identical = true;
        for (std::size_t i = 0; i < in.size(); ++i) identical = identical && out[i] == in[i];
        CHECK(identical);
    }
}

TEST_CASE("EQ coefficient cache does not re-arm an in-flight ramp", "[dsp]") {
    EightBandEq cached, reference;
    cached.prepare(48000.0);
    reference.prepare(48000.0);

    EqBandSettings s;
    s.on = true;
    s.type = EqBandType::Bell;
    s.freq = 1000.0f;
    s.gainDb = 12.0f;
    s.q = 1.0f;
    cached.setBand(0, s);
    reference.setBand(0, s);

    std::vector<float> a(64), b(64);
    for (int i = 0; i < 64; ++i)
        a[static_cast<std::size_t>(i)] = b[static_cast<std::size_t>(i)] =
            0.25f * static_cast<float>(std::sin(2.0 * kPi * 1000.0 * i / 48000.0));
    cached.process(a.data(), 64);
    reference.process(b.data(), 64);

    // Mid-ramp redundant update: with the cache it is a no-op.
    cached.setBand(0, s);

    std::vector<float> a2(512), b2(512);
    for (int i = 0; i < 512; ++i)
        a2[static_cast<std::size_t>(i)] = b2[static_cast<std::size_t>(i)] =
            0.25f * static_cast<float>(std::sin(2.0 * kPi * 1000.0 * i / 48000.0));
    cached.process(a2.data(), 512);
    reference.process(b2.data(), 512);

    bool identical = true;
    for (int i = 0; i < 512; ++i) identical = identical && a2[static_cast<std::size_t>(i)] == b2[static_cast<std::size_t>(i)];
    CHECK(identical);
}

TEST_CASE("EQ band bypass fades instead of stepping", "[dsp]") {
    EightBandEq eq;
    eq.prepare(kSampleRate);

    EqBandSettings s;
    s.on = true;
    s.type = EqBandType::Bell;
    s.freq = 1000.0f;
    s.gainDb = 12.0f;
    s.q = 1.0f;
    eq.setBand(0, s);

    const int n = 2048;
    std::vector<float> buf(static_cast<std::size_t>(2 * n));
    for (int i = 0; i < 2 * n; ++i)
        buf[static_cast<std::size_t>(i)] =
            0.25f * static_cast<float>(std::sin(2.0 * kPi * 1000.0 * i / kSampleRate));

    eq.process(buf.data(), n); // settle the band and its fade-in
    s.on = false;
    eq.setBand(0, s);
    eq.process(buf.data() + n, n);

    float maxStep = 0.0f;
    for (int i = n + 1; i < 2 * n; ++i)
        maxStep = std::max(maxStep, std::fabs(buf[static_cast<std::size_t>(i)] -
                                             buf[static_cast<std::size_t>(i - 1)]));
    // 12 dB of boost on the tone: a hard bypass would step by ~0.6.
    CHECK(maxStep < 0.2f);

    // The band really is bypassed (dry) by the end of the block.
    const float tail = peakOf(buf.data() + 2 * n - 256, 256);
    CHECK(tail < 0.25f * 1.1f);
}

TEST_CASE("Hardware EQ modes apply their detents and laws", "[dsp]") {
    EqBandSettings s;
    s.on = true;
    s.type = EqBandType::Bell;
    s.freq = 1234.0f;
    s.gainDb = 7.3f;
    s.q = 0.707f;

    // Modern is the untouched parametric behaviour.
    const EqBandSettings modern = applyHardware(s, EqHwMode::Modern);
    CHECK(modern.freq == s.freq);
    CHECK(modern.gainDb == s.gainDb);
    CHECK(modern.q == s.q);

    // API 550A: switched points, 2/4/6/9/12 dB detents, proportional Q.
    const EqBandSettings api = applyHardware(s, EqHwMode::Api550);
    CHECK(api.freq == 1500.0f);
    CHECK(api.gainDb == 6.0f);
    CHECK(api.q > 0.35f);
    CHECK(api.q < 0.42f);

    s.gainDb = 40.0f;
    CHECK(applyHardware(s, EqHwMode::Api550).gainDb == 12.0f);
    s.gainDb = -5.0f;
    CHECK(applyHardware(s, EqHwMode::Api550).gainDb == -4.0f);

    // Neve 1073: switched frequencies, fixed mid Q, 16 dB shelf ceiling.
    s.freq = 1000.0f;
    s.gainDb = 12.0f;
    s.q = 3.0f;
    EqBandSettings neve = applyHardware(s, EqHwMode::Neve1073);
    CHECK(neve.freq == 700.0f);
    CHECK(neve.q == Catch::Approx(1.25f));

    s.type = EqBandType::HighShelf;
    s.freq = 9000.0f;
    s.gainDb = 20.0f;
    neve = applyHardware(s, EqHwMode::Neve1073);
    CHECK(neve.freq == 12000.0f);
    CHECK(neve.gainDb == 16.0f);

    // Pultec EQP-1A: low shelf shares the 20/30/60/100 Hz step and the
    // low-boost range tops out at 13.5 dB.
    s.type = EqBandType::LowShelf;
    s.freq = 80.0f;
    s.gainDb = 18.0f;
    const EqBandSettings pultec = applyHardware(s, EqHwMode::Pultec);
    CHECK(pultec.freq == 100.0f);
    CHECK(pultec.gainDb == 13.5f);
    CHECK(pultec.q == Catch::Approx(0.55f));

    // The low-cut network turns over half an octave above the boost network.
    s.gainDb = -6.0f;
    CHECK(applyHardware(s, EqHwMode::Pultec).freq == Catch::Approx(100.0f * 1.41421356f));

    // Pultec bandwidth trades shape for gain: broad tops out ~9 dB lower.
    s.type = EqBandType::Bell;
    s.freq = 5000.0f;
    s.gainDb = 18.0f;
    s.q = 0.4f;
    CHECK(applyHardware(s, EqHwMode::Pultec).gainDb == Catch::Approx(9.0f));
    s.q = 3.0f;
    CHECK(applyHardware(s, EqHwMode::Pultec).gainDb == Catch::Approx(18.0f));

    // SSL 4000 E: continuous pots, but Q tightens with gain and each band
    // stays inside its console range.
    s.type = EqBandType::Bell;
    s.freq = 1234.0f;
    s.gainDb = 10.0f;
    s.q = 0.707f;
    const EqBandSettings ssl = applyHardware(s, EqHwMode::Ssl4000);
    CHECK(ssl.freq == 1234.0f);
    CHECK(ssl.q > 2.0f);

    s.freq = 100.0f;
    CHECK(applyHardware(s, EqHwMode::Ssl4000).freq == 200.0f);
    s.type = EqBandType::LowCut12;
    s.freq = 1000.0f;
    CHECK(applyHardware(s, EqHwMode::Ssl4000).freq == 350.0f);
    s.type = EqBandType::HighShelf;
    s.freq = 1000.0f;
    CHECK(applyHardware(s, EqHwMode::Ssl4000).freq == 1500.0f);
}

TEST_CASE("Hardware EQ mode re-applies stored bands", "[dsp]") {
    EightBandEq eq;
    eq.prepare(48000.0);

    EqBandSettings s;
    s.on = true;
    s.type = EqBandType::Bell;
    s.freq = 1000.0f;
    s.gainDb = 6.0f;
    s.q = 0.707f;
    eq.setBand(0, s);

    const double modernDb = eq.magnitudeDb(1000.0);
    eq.setHwMode(EqHwMode::Api550);
    const double apiDb = eq.magnitudeDb(1000.0);
    CHECK(std::fabs(apiDb - modernDb) > 0.05);

    eq.setHwMode(EqHwMode::Modern);
    CHECK(eq.magnitudeDb(1000.0) == Catch::Approx(modernDb));
}

TEST_CASE("Automation sweep stays finite", "[.][nanprobe]") {
    const auto sweep = [](bool mic, bool eq) {
        auto plugin = std::make_unique<VocalPrepPlugin>();
        makeNeutral(*plugin);
        preparePlugin(*plugin, 1024, 44100.0);
        plugin->reset();

        std::vector<float> left(1024), right(1024);
        bool finite = true;
        float peak = 0.0f;
        for (int block = 0; block < 240 && finite; ++block) {
            for (int i = 0; i < 1024; ++i)
                left[i] = right[i] = 0.1f * static_cast<float>(std::sin(2.0 * kPi * 440.0 * i / 44100.0));
            if (mic) {
                setParam(*plugin, "mic_on", 1.0f);
                setParam(*plugin, "mic_profile", static_cast<float>(block % MicModel::numProfiles()));
                setParam(*plugin, "mic_pattern", -1.0f + 2.0f * static_cast<float>((block * 7) % 10) / 9.0f);
                setParam(*plugin, "mic_dist", 1.0f + 99.0f * static_cast<float>((block * 13) % 10) / 9.0f);
            } else {
                setParam(*plugin, "mic_on", 0.0f);
            }
            if (eq) {
                setParam(*plugin, "eq_hw_mode", static_cast<float>(block % 5));
                for (int band = 1; band <= 8; ++band) {
                    const std::string p = "eq" + std::to_string(band) + "_";
                    setParam(*plugin, (p + "on").c_str(), 1.0f);
                    setParam(*plugin, (p + "type").c_str(), static_cast<float>((block + band) % 8));
                    setParam(*plugin, (p + "freq").c_str(),
                             20.0f * std::pow(1000.0f, static_cast<float>((block * 3 + band * 11) % 100) / 100.0f));
                    setParam(*plugin, (p + "gain").c_str(),
                             -24.0f + 48.0f * static_cast<float>((block * 5 + band * 17) % 100) / 100.0f);
                    setParam(*plugin, (p + "q").c_str(),
                             0.1f + 17.9f * static_cast<float>((block * 19 + band * 23) % 100) / 100.0f);
                }
            }
            float* channels[2] = {left.data(), right.data()};
            plugin->process(makeContext(44100.0, 1024), opk::AudioBlock{channels, 2, 1024}, {});
            for (int i = 0; i < 1024; ++i) {
                finite = finite && std::isfinite(left[i]) && std::isfinite(right[i]);
                peak = std::max(peak, std::fabs(left[i]));
            }
        }
        return std::pair<bool, float>{finite, peak};
    };

    const auto mic = sweep(true, false);
    INFO("mic peak " << mic.second);
    CHECK(mic.first);
    const auto eq = sweep(false, true);
    INFO("eq peak " << eq.second);
    CHECK(eq.first);
}

TEST_CASE("Dual compressor reduces level and reports gain reduction", "[comp]") {
    const int n = 32768;
    std::vector<float> in(static_cast<std::size_t>(n)), out(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i)
        in[static_cast<std::size_t>(i)] = 0.5f * static_cast<float>(std::sin(2.0 * kPi * 1000.0 * i / 48000.0));

    VocalPrepPlugin plugin;
    makeNeutral(plugin);
    setParam(plugin, "comp1_on", 1.0f);
    setParam(plugin, "comp1_model", 0.0f); // 1176
    setParam(plugin, "comp1_threshold", -30.0f);
    setParam(plugin, "comp1_ratio", 8.0f);
    setParam(plugin, "comp1_attack", 1.0f);
    setParam(plugin, "comp1_release", 80.0f);

    runProcessor(plugin, in.data(), out.data(), n);
    CHECK(rmsOf(out.data(), n) < 0.9f * rmsOf(in.data(), n));

    const opk::MeterIndex grIndex = plugin.meters().find("comp1_gr");
    REQUIRE(grIndex != opk::kInvalidMeter);
    CHECK(plugin.meters().value(grIndex) > 0.1f);
}

TEST_CASE("Compressor stage bypass fades instead of stepping", "[comp]") {
    constexpr int kBlock = 256;
    constexpr int kSettle = 20;
    constexpr int kFadeBlocks = 60;

    DualCompressor comp;
    comp.prepare(kSampleRate, kBlock);

    CompStageSettings st;
    st.on = true;
    st.model = 0; // 1176
    st.thresholdDb = -40.0f;
    st.ratio = 8.0f;
    st.attackMs = 1.0f;
    st.releaseMs = 80.0f;
    comp.setStage(0, st);

    std::vector<float> left(kBlock), right(kBlock);
    auto renderBlock = [&](int index) {
        for (int i = 0; i < kBlock; ++i) {
            const int t = index * kBlock + i;
            left[static_cast<std::size_t>(i)] = right[static_cast<std::size_t>(i)] =
                0.5f * static_cast<float>(std::sin(2.0 * kPi * 1000.0 * t / kSampleRate));
        }
        comp.process(left.data(), right.data(), 2, kBlock);
    };

    for (int b = 0; b < kSettle; ++b) renderBlock(b);

    // The stage is really compressing before the bypass.
    CHECK(comp.gainReductionDb(0) > 3.0f);

    st.on = false;
    comp.setStage(0, st);

    float maxStep = 0.0f;
    float prev = left[static_cast<std::size_t>(kBlock) - 1];
    for (int b = kSettle; b < kSettle + kFadeBlocks; ++b) {
        renderBlock(b);
        for (int i = 0; i < kBlock; ++i) {
            maxStep = std::max(maxStep, std::fabs(left[static_cast<std::size_t>(i)] - prev));
            prev = left[static_cast<std::size_t>(i)];
        }
    }

    // Heavy reduction on a 1 kHz tone: a hard stage bypass would step by
    // several tenths. The tone's own slope is ~0.065.
    CHECK(maxStep < 0.1f);
    CHECK(comp.gainReductionDb(0) == 0.0f);
}

TEST_CASE("De-esser reduces the sibilance band only", "[plugin]") {
    const int n = 32768;
    std::vector<float> hiss(static_cast<std::size_t>(n)), tone(static_cast<std::size_t>(n));
    std::vector<float> out(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        const double phase = 2.0 * kPi * static_cast<double>(i) / 48000.0;
        hiss[static_cast<std::size_t>(i)] = 0.3f * static_cast<float>(std::sin(phase * 7000.0));
        tone[static_cast<std::size_t>(i)] = 0.3f * static_cast<float>(std::sin(phase * 1000.0));
    }

    VocalPrepPlugin plugin;
    makeNeutral(plugin);
    setParam(plugin, "mic_deess_freq", 7000.0f);
    setParam(plugin, "mic_deess_amt", 100.0f);
    setParam(plugin, "mic_deess_q", 1.2f);

    runProcessor(plugin, hiss.data(), out.data(), n);
    CHECK(rmsOf(out.data(), n) < 0.8f * rmsOf(hiss.data(), n));

    runProcessor(plugin, tone.data(), out.data(), n);
    CHECK(rmsOf(out.data(), n) > 0.9f * rmsOf(tone.data(), n));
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
    CHECK(std::fabs(r - 0.3536f) < 0.03f);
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
        const float a = std::fabs(out[static_cast<std::size_t>(i)]);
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
    CHECK(std::fabs(small - large) < 0.002f);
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

    plugin.setProgram(0); // Init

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
    CHECK(std::fabs(getParam(plugin, "eq2_gain") - (-5.0f)) < 0.01f);
    CHECK(std::fabs(getParam(plugin, "eq1_freq") - 100.0f) < 0.01f);
    CHECK(std::fabs(getParam(plugin, "pre_model") - 1.0f) < 0.01f);

    plugin.setProgram(0);
    CHECK(std::fabs(getParam(plugin, "eq2_gain") - (-4.0f)) < 0.01f);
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
            peak = std::max(peak, std::fabs(left[static_cast<std::size_t>(i)]));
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

    CHECK(std::fabs(getParam(b, "gain") - 3.0f) < 0.001f);
    CHECK(std::fabs(getParam(b, "target") - (-18.0f)) < 0.001f);
    CHECK(b.currentProgram() == 2);

    // Truncated payloads are rejected rather than half-applied.
    opk::StateReader shortReader(std::span<const std::byte>(storage.data(), writer.bytesWritten() - 2));
    VocalPrepPlugin c;
    CHECK_FALSE(c.loadState(shortReader));
}

TEST_CASE("Held resonance bands survive the state load", "[opk]") {
    // Regression: loadState used to pass the parameter count to
    // setHeldBands(), so every load published 12 bands (most of them read
    // from uninitialised stack) instead of the saved ones. A state with three
    // held bands must load and re-save as exactly those three bands.
    VocalPrepPlugin plugin;

    const opk::ParamIndex gain = plugin.params().find("gain");
    REQUIRE(gain != opk::kInvalidParam);

    std::array<std::byte, 8192> storage{};
    opk::StateWriter writer(storage);
    REQUIRE(writer.ok());
    // A real save carries every parameter, then the held-band tail.
    const int numParams = plugin.params().size();
    writer.writeU32(static_cast<std::uint32_t>(numParams));
    for (int i = 0; i < numParams; ++i) {
        writer.writeU64(plugin.params().stableId(i));
        writer.writeF32(plugin.params().normalise(i, plugin.paramValue(i)));
    }
    writer.writeU32(0); // program
    writer.writeU32(3); // held bands
    writer.writeF32(1000.0f);
    writer.writeF32(0.5f);
    writer.writeF32(2500.0f);
    writer.writeF32(0.25f);
    writer.writeF32(7000.0f);
    writer.writeF32(0.75f);
    writer.writeU32(0); // resonance auto
    REQUIRE(writer.finalize());
    REQUIRE(writer.ok());

    opk::StateReader reader(std::span<const std::byte>(storage.data(), writer.bytesWritten()));
    REQUIRE(reader.ok());
    REQUIRE(plugin.loadState(reader));

    // Re-save and inspect the tail: exactly the three bands, unchanged.
    std::array<std::byte, 8192> storage2{};
    opk::StateWriter writer2(storage2);
    plugin.saveState(writer2);
    REQUIRE(writer2.finalize());

    opk::StateReader tail(std::span<const std::byte>(storage2.data(), writer2.bytesWritten()));
    std::uint32_t count = 0;
    REQUIRE(tail.readU32(count));
    for (std::uint32_t i = 0; i < count; ++i) {
        std::uint64_t id = 0;
        float value = 0.0f;
        REQUIRE(tail.readU64(id));
        REQUIRE(tail.readF32(value));
    }
    std::uint32_t program = 0;
    REQUIRE(tail.readU32(program));
    std::uint32_t numHeld = 0;
    REQUIRE(tail.readU32(numHeld));
    CHECK(numHeld == 3);
    const float expected[3][2] = {{1000.0f, 0.5f}, {2500.0f, 0.25f}, {7000.0f, 0.75f}};
    for (std::uint32_t i = 0; i < numHeld && i < 3; ++i) {
        float freq = 0.0f;
        float strength = 0.0f;
        REQUIRE(tail.readF32(freq));
        REQUIRE(tail.readF32(strength));
        CHECK(freq == Catch::Approx(expected[i][0]).margin(0.01f));
        CHECK(strength == Catch::Approx(expected[i][1]).margin(0.001f));
    }
}

TEST_CASE("A program export matches the applied program without touching it", "[opk]") {
    VocalPrepPlugin plugin;
    const int before = plugin.currentProgram();

    std::array<std::byte, 8192> storage{};
    opk::StateWriter writer(storage);
    REQUIRE(plugin.saveProgramState(2, writer));
    REQUIRE(writer.finalize());

    // The export is not applied to the live instance.
    CHECK(plugin.currentProgram() == before);

    // Loading the export gives the same values as switching to program 2.
    VocalPrepPlugin applied;
    applied.setProgram(2);
    VocalPrepPlugin loaded;
    opk::StateReader reader(std::span<const std::byte>(storage.data(), writer.bytesWritten()));
    REQUIRE(reader.ok());
    REQUIRE(loaded.loadState(reader));

    bool same = true;
    for (int i = 0; i < loaded.params().size(); ++i) {
        // The chunk stores normalised values: the round trip is exact there,
        // while the plain frequency values differ by float rounding.
        const float loadedNorm = loaded.params().normalise(i, loaded.paramValue(i));
        const float appliedNorm = applied.params().normalise(i, applied.paramValue(i));
        const bool equal = std::fabs(loadedNorm - appliedNorm) < 1.0e-6f;
        if (!equal) {
            INFO("param " << i << " (" << loaded.params().info(i).id << "): loaded "
                          << loaded.paramValue(i) << " applied " << applied.paramValue(i));
            CHECK(equal);
        }
        same = same && equal;
    }
    CHECK(same);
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
    const auto on = render(true, 10); // Shure SM58

    float maxRel = 0.0f;
    for (double f : {500.0, 1000.0, 2000.0, 4000.0, 8000.0})
    {
        const float mOff = magnitudeAt(off, f);
        const float mOn = magnitudeAt(on, f);
        maxRel = std::max(maxRel, std::abs(mOn - mOff) / std::max(mOff, 1.0e-9f));
    }
    // ~13% max deviation for the SM58 once the shelf coefficients are read
    // in their intended order; 10% still proves the measured profile is applied.
    CHECK(maxRel > 0.10f);

    // Latency stays constant across the mic toggle.
    VocalPrepPlugin a, b;
    preparePlugin(a);
    setParam(b, "mic_on", 1.0f);
    preparePlugin(b);
    CHECK(a.latencySamples() == b.latencySamples());
}

TEST_CASE("Mic capsule reproduces its measured on-axis response", "[mic]") {
    for (const double sr : {44100.0, 48000.0, 96000.0, 192000.0})
    {
        INFO("sample rate " << sr);
        vocalprep::MicModel m;
        m.prepare(sr);
        m.setProfile(10); // Shure SM58
        m.setPattern(0.0f);
        m.setDistanceCm(50.0f);
        m.reset();

        const int n = static_cast<int>(sr / 2);
        std::vector<float> x(static_cast<std::size_t>(n));
        for (int i = 0; i < n; ++i)
            x[static_cast<std::size_t>(i)] =
                0.25f * static_cast<float>(std::sin(2.0 * kPi * 4000.0 * i / sr));

        m.process(x.data(), n);
        const float mag = magnitudeAt(x, 4000.0, sr);
        // Measured SM58 on-axis V at 4 kHz is +0.9 dB (1.10), so about 0.276.
        CHECK(mag > 0.25f * 0.9f);
        CHECK(mag < 0.25f * 1.4f);
    }
}

TEST_CASE("Mic capsule clamps pattern to the real capsule topology", "[mic]") {
    // A single-pattern capsule must sound identical whatever the pattern
    // control requests: the runtime clamps to the measured anchor.
    auto render = [](int profile, float pattern) {
        vocalprep::MicModel m;
        m.prepare(kSampleRate);
        m.setProfile(profile);
        m.setPattern(pattern);
        m.setDistanceCm(50.0f);
        m.reset();
        const int n = 12000;
        std::vector<float> x(static_cast<std::size_t>(n));
        for (int i = 0; i < n; ++i)
            x[static_cast<std::size_t>(i)] =
                0.2f * static_cast<float>(std::sin(2.0 * kPi * 1000.0 * i / kSampleRate));
        m.process(x.data(), n);
        return x;
    };

    const auto card = render(10, 0.0f);   // Shure SM58
    const auto fig8 = render(10, -1.0f);
    const auto omni = render(10, 1.0f);
    double maxDiff = 0.0;
    double peak = 0.0;
    for (std::size_t i = 0; i < card.size(); ++i)
    {
        maxDiff = std::max ({maxDiff,
                             std::abs (static_cast<double> (card[i]) - fig8[i]),
                             std::abs (static_cast<double> (card[i]) - omni[i])});
        peak = std::max (peak, std::abs (static_cast<double> (card[i])));
    }
    CHECK(maxDiff <= 1.0e-6 * std::max (peak, 1.0e-6));
}

TEST_CASE("AKG C414 hypercardioid is a real measured anchor", "[mic]") {
    auto impulse = [](float pattern) {
        vocalprep::MicModel m;
        m.prepare(kSampleRate);
        m.setProfile(1); // AKG C414 B-XLS: anchors at -1, -0.5, 0, +1
        m.setPattern(pattern);
        m.setDistanceCm(50.0f);
        m.reset();
        std::vector<float> x(4096, 0.0f);
        x[0] = 1.0f;
        m.process(x.data(), 4096);
        return x;
    };

    const auto card = impulse(0.0f);
    const auto hyper = impulse(-0.5f);
    double diffEnergy = 0.0;
    double refEnergy = 0.0;
    for (std::size_t i = 0; i < card.size(); ++i)
    {
        const double d = static_cast<double>(hyper[i]) - static_cast<double>(card[i]);
        diffEnergy += d * d;
        refEnergy += static_cast<double>(card[i]) * static_cast<double>(card[i]);
    }
    const double rel = std::sqrt(diffEnergy / std::max(refEnergy, 1.0e-30));
    INFO("C414 hyper vs cardioid relative IR difference " << rel);
    // The measured hyper anchor is a separate voicing (aMag 0.765 at 1 kHz);
    // if the profile silently clamped, this would be exactly 0.
    CHECK(rel > 0.10);
}

TEST_CASE("Mic capsule CPU", "[.bench]") {
    vocalprep::MicModel m;
    m.prepare(kSampleRate);
    m.setProfile(10); // Shure SM58
    m.setPattern(0.0f);
    m.setDistanceCm(15.0f);
    m.reset();
    std::vector<float> buf(512, 0.05f);
    BENCHMARK("MicModel 512-sample block")
    {
        m.process(buf.data(), 512);
        return buf[0];
    };
}

TEST_CASE("Chain CPU by stage", "[.bench]") {
    // Cost attribution for the full vocal chain: the same block rendered with
    // one stage disabled at a time. Absolute numbers are machine-specific; the
    // deltas against "full chain" show where the time goes.
    VocalPrepPlugin plugin;
    preparePlugin(plugin, 512, kSampleRate);
    plugin.reset();

    std::vector<float> left(512), right(512);
    for (int i = 0; i < 512; ++i) {
        left[static_cast<std::size_t>(i)] = right[static_cast<std::size_t>(i)] =
            0.1f * static_cast<float>(std::sin(2.0 * kPi * 440.0 * i / kSampleRate));
    }
    auto render = [&] {
        float* channels[2] = {left.data(), right.data()};
        plugin.process(makeContext(kSampleRate, 512), opk::AudioBlock{channels, 2, 512}, {});
        return left[0];
    };
    // Sets a parameter and returns its previous value, so each measurement
    // isolates one stage without changing the next one.
    auto set = [&](const char* id, float value) {
        const opk::ParamIndex index = plugin.params().find(id);
        const float previous = plugin.paramValue(index);
        plugin.paramChanged(index, value);
        return previous;
    };

    BENCHMARK("full chain (defaults)") { return render(); };

    float saved = set("nr", 0.0f);
    BENCHMARK("NR off") { return render(); };
    set("nr", saved);

    saved = set("ride", 0.0f);
    BENCHMARK("rider off") { return render(); };
    set("ride", saved);

    const float comp1 = set("comp1_on", 0.0f);
    const float comp2 = set("comp2_on", 0.0f);
    BENCHMARK("compressors off") { return render(); };
    set("comp1_on", comp1);
    set("comp2_on", comp2);

    saved = set("res_on", 1.0f);
    BENCHMARK("resonance on") { return render(); };
    set("res_on", saved);

    saved = set("mic_on", 1.0f);
    BENCHMARK("mic model on") { return render(); };
    set("mic_on", saved);

    saved = set("pre_char", 0.0f);
    BENCHMARK("preamp clean") { return render(); };
    set("pre_char", saved);

    // EQ is the other always-on cost: turn all eight bands off.
    std::array<float, 8> eqOn{};
    for (int band = 0; band < 8; ++band) {
        const std::string id = "eq" + std::to_string(band + 1) + "_on";
        eqOn[static_cast<std::size_t>(band)] = set(id.c_str(), 0.0f);
    }
    BENCHMARK("EQ bands off") { return render(); };
    for (int band = 0; band < 8; ++band) {
        const std::string id = "eq" + std::to_string(band + 1) + "_on";
        set(id.c_str(), eqOn[static_cast<std::size_t>(band)]);
    }
}

TEST_CASE("Analysis CPU", "[.bench]") {
    vocalprep::SpectrumTap tap;
    tap.prepare(kSampleRate);
    std::vector<float> buf(512);
    for (int i = 0; i < 512; ++i) {
        buf[static_cast<std::size_t>(i)] =
            0.1f * static_cast<float>(std::sin(2.0 * kPi * 440.0 * i / kSampleRate));
    }
    BENCHMARK("SpectrumTap 512-sample block") {
        tap.process(buf.data(), 512);
        return tap.bandDb(0);
    };

    vocalprep::MaskingEstimator masking;
    masking.prepare(30.0, 18000.0);
    std::array<float, vocalprep::MaskingEstimator::kNumBands> levels{};
    for (int i = 0; i < vocalprep::MaskingEstimator::kNumBands; ++i) {
        levels[static_cast<std::size_t>(i)] = -60.0f + static_cast<float>(i);
    }
    BENCHMARK("MaskingEstimator compute") {
        masking.compute(levels.data());
        return masking.noiseFloorDb();
    };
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
    CHECK(std::fabs(getParam(plugin, "amount") - 33.0f) < 0.001f);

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

// Diagnostic only: prints the preamp transfer and harmonic mix per model.
// Run with: opk_vocal_prep_tests.exe "[probe]" -s
TEST_CASE("Preamp behaviour probe", "[.][probe]") {
    constexpr double sr = 48000.0;
    constexpr int n = 48000;
    const char* names[] = {"Clean", "Warm", "Iron", "Tube", "Tube2", "Tape",
                          "Transformer", "Console", "610", "1073"};
    std::vector<float> in(static_cast<std::size_t>(n));

    std::printf("model        in_dB   gain_dB    THD%%     H2%%     H3%%\n");
    for (int model = 0; model < 10; ++model) {
        for (int db = -60; db <= 0; db += 6) {
            const float amp = std::pow(10.0f, static_cast<float>(db) / 20.0f) * 0.5f;
            for (int i = 0; i < n; ++i)
                in[static_cast<std::size_t>(i)] =
                    amp * static_cast<float>(std::sin(2.0 * kPi * 1000.0 * i / sr));

            Preamp pre;
            pre.prepare(sr, 512);
            pre.setPreGainDb(12.0);
            pre.setChar(50.0);
            pre.setModel(static_cast<PreModel>(model));
            pre.setTransformer(0.0);
            pre.setHysteresis(50.0);
            pre.setOutputDb(0.0);
            pre.setAutoGain(false);
            pre.setLowShelf(120.0, 0.0);

            std::vector<float> out = in;
            pre.process(out.data(), n);
            const std::vector<float> tail(out.begin() + n / 2, out.end());
            const float h1 = magnitudeAt(tail, 1000.0, sr);
            const float h2 = magnitudeAt(tail, 2000.0, sr);
            const float h3 = magnitudeAt(tail, 3000.0, sr);
            const float h4 = magnitudeAt(tail, 4000.0, sr);
            const float h5 = magnitudeAt(tail, 5000.0, sr);
            const float h1s = std::max(h1, 1.0e-9f);
            const float thd =
                std::sqrt(h2 * h2 + h3 * h3 + h4 * h4 + h5 * h5) / h1s * 100.0f;
            const float gain = 20.0f * std::log10(h1s / std::max(amp, 1.0e-9f));
            std::printf("%-11s %6d  %+7.2f  %6.2f  %6.2f  %6.2f\n", names[model], db, gain,
                        thd, h2 / h1s * 100.0f, h3 / h1s * 100.0f);
        }
    }
    CHECK(true);
}

// Diagnostic only: isolated EQ error against the analog bell prototype.
TEST_CASE("EQ prototype error probe", "[.][eqprobe]") {
    auto ideal = [](double hz, double f0, double gain, double q) {
        const double pi = 3.141592653589793;
        const double A = std::pow(10.0, gain / 40.0);
        const double w0 = 2.0 * pi * std::min(f0, 48000.0 * 0.49) / 48000.0;
        const double alpha = std::sin(w0) / (2.0 * q);
        const double c = std::cos(w0);
        const double b0 = 1 + alpha * A, b1 = -2 * c, b2 = 1 - alpha * A;
        const double a0 = 1 + alpha / A, a1 = -2 * c, a2 = 1 - alpha / A;
        const double w = 2.0 * pi * std::min(hz, 48000.0 * 0.499) / 48000.0;
        const std::complex<double> z1 = std::polar(1.0, -w), z2 = z1 * z1;
        return 20 * std::log10(std::max(std::abs((b0 + b1 * z1 + b2 * z2) / (a0 + a1 * z1 + a2 * z2)), 1e-12));
    };

    EightBandEq eq;
    eq.prepare(48000.0);
    EqBandSettings s;
    s.on = true;
    s.type = EqBandType::Bell;
    s.freq = 1000.0f;
    s.gainDb = 12.0f;
    s.q = 1.0f;
    eq.setBand(0, s);

    double sum = 0;
    int count = 0;
    double worst = 0;
    for (double hz = 100.0; hz <= 16000.0; hz *= 1.05) {
        const double error = eq.magnitudeDb(hz) - ideal(hz, 1000.0, 12.0, 1.0);
        sum += error * error;
        ++count;
        worst = std::max(worst, std::fabs(error));
    }
    std::printf("EQPROBE rms %.3f dB worst %.3f dB\n", std::sqrt(sum / count), worst);
    CHECK(true);
}

TEST_CASE("Plugin size probe", "[.][sizeprobe]") {
    std::printf("SIZEPROBE plugin %zu bytes, preamp %zu, analyzer %zu\n", sizeof(VocalPrepPlugin), sizeof(Preamp), sizeof(Analyzer));
    CHECK(true);
}
