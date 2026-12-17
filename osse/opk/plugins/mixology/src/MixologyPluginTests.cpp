// Host-free Catch2 suite for the Mixology OPK port.
//
// The original JUCE suite (tests/MixologyTests.cpp) is re-expressed here:
// BS.1770 loudness anchors, the lookahead limiter, the compressor, the biquad,
// NaN/Inf guards, the mix console, the resolver, the capability catalogue, the
// overlay-session document, the ChordStudio bridge, processor bypass/state and
// the reference A/B path. OPK additions: parameter-registry conformance,
// determinism, extremes, allocation-free processing, meters/response, mono
// processing and UI actions.

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <new>
#include <numbers>
#include <regex>
#include <set>
#include <string>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "MixologyPlugin.h"
#include "Engine/ChainCompiler.h"
#include "Engine/ChainVerifier.h"
#include "Engine/PluginChain.h"

constexpr double kSampleRate = 48000.0;
constexpr int kBlockSize = 512;

using opk::plugins::MixologyPlugin;

//==============================================================================
namespace
{
    bool isFiniteBuffer (const std::vector<float>& v)
    {
        for (float x : v)
            if (! std::isfinite (x))
                return false;
        return true;
    }

    double maxAbs (const std::vector<float>& v)
    {
        double m = 0.0;
        for (float x : v)
            m = std::max (m, std::abs (static_cast<double> (x)));
        return m;
    }

    std::vector<float> sine (double freq, double sr, int n, double amp)
    {
        std::vector<float> v (static_cast<std::size_t> (n));
        for (int i = 0; i < n; ++i)
            v[static_cast<std::size_t> (i)] = static_cast<float> (amp * std::sin (2.0 * std::numbers::pi * freq * i / sr));
        return v;
    }

    // Deterministic pseudo-random for transient material.
    struct Lcg
    {
        unsigned s { 12345u };
        double next()
        {
            s = s * 1664525u + 1013904223u;
            return (s >> 8) / static_cast<double> (1u << 24) - 0.5;
        }
    };

    void hashFloat (std::uint64_t& hash, float value)
    {
        std::uint32_t bits = 0;
        std::memcpy (&bits, &value, sizeof (bits));
        for (int i = 0; i < 4; ++i)
        {
            hash ^= (bits >> (8 * i)) & 0xFFu;
            hash *= 1099511628211ull;
        }
    }

    struct Render
    {
        std::uint64_t hash { 1469598103934665603ull };
        bool finite { true };
        float peak { 0.0f };
    };

    void processBlock (MixologyPlugin& plugin, std::vector<float>& left, std::vector<float>& right)
    {
        float* channels[2] = { left.data(), right.data() };
        opk::ProcessContext context;
        context.sampleRate = kSampleRate;
        context.maxBlockSize = static_cast<int> (left.size());
        plugin.process (context, opk::AudioBlock { channels, 2, static_cast<int> (left.size()) }, {});
    }

    Render render (MixologyPlugin& plugin, int blocks = 8, int frames = kBlockSize)
    {
        plugin.prepare (opk::PrepareContext { kSampleRate, frames });
        std::vector<float> left (static_cast<std::size_t> (frames));
        std::vector<float> right (static_cast<std::size_t> (frames));
        Render result;

        for (int block = 0; block < blocks; ++block)
        {
            for (int i = 0; i < frames; ++i)
            {
                const double t = static_cast<double> (block * frames + i) / kSampleRate;
                left[static_cast<std::size_t> (i)] = static_cast<float> (0.25 * std::sin (2.0 * std::numbers::pi * 220.0 * t));
                right[static_cast<std::size_t> (i)] = static_cast<float> (0.25 * std::sin (2.0 * std::numbers::pi * 330.0 * t));
            }

            processBlock (plugin, left, right);

            for (int i = 0; i < frames; ++i)
            {
                for (const float sample : { left[static_cast<std::size_t> (i)], right[static_cast<std::size_t> (i)] })
                {
                    result.finite = result.finite && std::isfinite (sample);
                    result.peak = std::max (result.peak, std::fabs (sample));
                    hashFloat (result.hash, sample);
                }
            }
        }
        return result;
    }
} // namespace

//==============================================================================
// Allocation probe: counts heap allocations while armed. Only the plugin's
// process() runs inside the armed window.
namespace
{
    std::atomic<bool> gCountAllocs { false };
    std::atomic<long long> gAllocCount { 0 };
}

void* operator new (std::size_t n)
{
    if (gCountAllocs.load (std::memory_order_relaxed))
        gAllocCount.fetch_add (1, std::memory_order_relaxed);
    void* p = std::malloc (n ? n : 1);
    if (p == nullptr)
        throw std::bad_alloc();
    return p;
}

void operator delete (void* p) noexcept { std::free (p); }
void operator delete (void* p, std::size_t) noexcept { std::free (p); }
void* operator new[] (std::size_t n) { return operator new (n); }
void operator delete[] (void* p) noexcept { std::free (p); }
void operator delete[] (void* p, std::size_t) noexcept { std::free (p); }

//==============================================================================
TEST_CASE ("LUFS meter matches the BS.1770-4 anchors", "[lufs]")
{
    const int n = static_cast<int> (kSampleRate * 5.0);
    const auto l = sine (1000.0, kSampleRate, n, 1.0);
    std::vector<float> silent (static_cast<std::size_t> (n), 0.0f);

    // Canonical BS.1770 anchor: a MONO full-scale 1 kHz sine measures ~-3.01 LUFS.
    const double lufsMono = mixology::measureBs1770IntegratedLufs (l.data(), silent.data(), n, kSampleRate);
    CHECK (lufsMono == Catch::Approx (-3.01).margin (0.2));

    // The same signal on both channels is 3 dB louder (K-weighted channel sum).
    const double lufsStereo = mixology::measureBs1770IntegratedLufs (l.data(), l.data(), n, kSampleRate);
    CHECK (lufsStereo == Catch::Approx (-0.01).margin (0.2));

    // Silence is far below the absolute gate.
    const double silentLufs = mixology::measureBs1770IntegratedLufs (silent.data(), silent.data(), n, kSampleRate);
    CHECK (silentLufs <= -70.0);
}

TEST_CASE ("lookahead limiter reports its delay and never overshoots", "[limiter]")
{
    // Latency == lookahead: with a ceiling at 0 dB nothing is attenuated, so the
    // impulse simply emerges delayed by the lookahead length.
    {
        mixology::DspLookaheadLimiter lim;
        lim.prepare (kSampleRate, MixologyPlugin::kMaxLookaheadMs, 50.0);
        lim.setLookaheadMs (3.0);
        lim.setCeilingDb (0.0);
        std::vector<float> l (4096, 0.0f), r (4096, 0.0f);
        l[0] = 1.0f;
        r[0] = 1.0f;
        lim.processStereoBlock (l.data(), r.data(), 4096);
        int peakIndex = 0;
        double peak = 0.0;
        for (int i = 0; i < 4096; ++i)
            if (std::abs (l[static_cast<std::size_t> (i)]) > peak)
            {
                peak = std::abs (l[static_cast<std::size_t> (i)]);
                peakIndex = i;
            }
        CHECK (peakIndex == lim.lookaheadSamples());
    }

    // No overshoot on transients.
    {
        mixology::DspLookaheadLimiter lim;
        lim.prepare (kSampleRate, MixologyPlugin::kMaxLookaheadMs, 50.0);
        lim.setLookaheadMs (5.0);
        lim.setCeilingDb (-0.1);
        const double ceilingLinear = mixology::dbToLinear (-0.1);
        Lcg rng;
        const int n = 200000;
        std::vector<float> l (static_cast<std::size_t> (n)), r (static_cast<std::size_t> (n));
        for (int i = 0; i < n; ++i)
        {
            const double base = 0.1 * std::sin (0.01 * i);
            const double transient = (i % 4000 == 0) ? 1.5 : 0.0;
            const double v = base + transient + 0.2 * rng.next();
            l[static_cast<std::size_t> (i)] = static_cast<float> (v);
            r[static_cast<std::size_t> (i)] = static_cast<float> (v * 0.8);
        }
        lim.processStereoBlock (l.data(), r.data(), n);
        const double outPeak = std::max (maxAbs (l), maxAbs (r));
        CHECK (outPeak <= ceilingLinear * (1.0 + 1e-6));
        CHECK (isFiniteBuffer (l));
        CHECK (isFiniteBuffer (r));
    }
}

TEST_CASE ("compressor reduces over-threshold signal and is transparent below", "[compressor]")
{
    mixology::DspCompressor comp;
    comp.configure (-20.0, 4.0, 10.0, 100.0, 0.0, kSampleRate);
    comp.reset();
    double out = 0.0;
    for (int i = 0; i < 48000; ++i)
        out = comp.processSample (0.5); // -6.02 dBFS
    // env -> -6.02 dB; overshoot above -20 dB threshold = 13.98 dB;
    // GR = 13.98 * (1 - 1/4) = 10.48 dB, gain = 0.299.
    CHECK (out == Catch::Approx (0.5 * mixology::dbToLinear (-10.48)).margin (0.02));

    mixology::DspCompressor quiet;
    quiet.configure (-20.0, 4.0, 10.0, 100.0, 0.0, kSampleRate);
    quiet.reset();
    double q = 0.0;
    for (int i = 0; i < 1000; ++i)
        q = quiet.processSample (0.001); // -60 dBFS, below threshold
    CHECK (std::abs (q - 0.001) < 1e-6);
}

TEST_CASE ("peaking biquad hits its centre gain", "[biquad]")
{
    const auto coeffs = mixology::computeRbjCoefficients (mixology::BiquadType::peaking, 1000.0, kSampleRate, 1.4, 6.0);
    const double mag = mixology::evaluateBiquadAnalyticMagnitudeDb (coeffs, 1000.0, kSampleRate);
    CHECK (mag == Catch::Approx (6.0).margin (0.1));

    const double far = mixology::evaluateBiquadAnalyticMagnitudeDb (coeffs, 20.0, kSampleRate);
    CHECK (far < 1.0);
}

TEST_CASE ("NaN and Inf are sanitised", "[guards]")
{
    mixology::DspBiquadFilter f;
    f.setCoefficients (mixology::computeRbjCoefficients (mixology::BiquadType::peaking, 1000.0, kSampleRate, 1.0, 3.0));
    const double y1 = f.processSample (std::numeric_limits<double>::quiet_NaN());
    CHECK (std::isfinite (y1));

    mixology::DspCompressor comp;
    comp.configure (-18.0, 4.0, 10.0, 100.0, 0.0, kSampleRate);
    const double y2 = comp.processSample (std::numeric_limits<double>::infinity());
    CHECK (std::isfinite (y2));

    mixology::DspLookaheadLimiter lim;
    lim.prepare (kSampleRate, MixologyPlugin::kMaxLookaheadMs, 50.0);
    lim.setCeilingDb (-0.1);
    std::vector<float> l { 1.0f, std::numeric_limits<float>::quiet_NaN(), 0.5f };
    std::vector<float> r = l;
    lim.processStereoBlock (l.data(), r.data(), 3);
    CHECK (isFiniteBuffer (l));
}

TEST_CASE ("mix console pans and honours mute/solo", "[console]")
{
    // Constant-power pan: hard left keeps unity on L.
    double gl = 0.0, gr = 0.0;
    mixology::constantPowerPan (0.0, gl, gr);
    CHECK (gl * gl + gr * gr == Catch::Approx (1.0).margin (1e-9));

    // Mute/solo semantics.
    std::vector<mixology::MixTrackState> states (2);
    states[0].id = "a"; states[0].gainDb = 0.0; states[0].pan = 0.0;
    states[1].id = "b"; states[1].gainDb = 0.0; states[1].pan = 0.0;
    states[1].muted = true;
    std::vector<float> a (4, 0.5f), b (4, 0.5f);
    std::vector<const float*> inputs { a.data(), b.data() };
    std::vector<float> outL (4), outR (4);
    mixology::sumTracksWithMuteSolo (states, inputs, outL.data(), outR.data(), 4, 0.0);
    const double centreGain = gl; // cos(pi/4)
    CHECK (outL[0] == Catch::Approx (0.5 * std::cos (std::numbers::pi / 4.0)).margin (1e-6));

    // Solo overrides mute.
    states[1].muted = true; states[1].soloed = true;
    mixology::sumTracksWithMuteSolo (states, inputs, outL.data(), outR.data(), 4, 0.0);
    CHECK (outL[0] == Catch::Approx (0.5 * centreGain).margin (1e-6));
}

TEST_CASE ("resolver detects conflicts and proposes bounded dips", "[resolver]")
{
    std::vector<mixology::SelectedModuleInstance> instances;
    instances.push_back ({ "lowend_harmonic_stack", 0.85, true, false, mixology::BusTarget::master });
    instances.push_back ({ "vocal_clarity_chain", 0.8, true, false, mixology::BusTarget::master });
    const auto result = mixology::resolveSignalChain (instances);

    bool hasMaskingConflict = false;
    for (const auto& c : result.conflicts)
        if (c.id == "conflict_freq_808_vocal_masking")
            hasMaskingConflict = true;
    CHECK (hasMaskingConflict);
    CHECK (! result.stepsByBus.at (mixology::BusTarget::bass808).empty());
    CHECK (! result.rpcPayload.empty());

    // Masking dip proposal is bounded by the library max cut.
    const auto dips = mixology::proposeMaskingDips (240.0, 220.0, 480.0, mixology::BusTarget::lead_vocal, 1.0);
    REQUIRE (! dips.empty());
    CHECK (dips[0].suggestedCutDb <= 0.0);
    CHECK (dips[0].suggestedCutDb >= -dips[0].maxCutDb);
}

TEST_CASE ("capability catalogue matches the host", "[capabilities]")
{
    CHECK (mixology::overlayPlugins().size() == 6);
    CHECK (mixology::findOverlayPlugin ("Overlay Channel Strip") != nullptr);
    CHECK (mixology::findOverlayPlugin ("OverlayReverb") != nullptr);
    CHECK (mixology::headlessCommands().size() == 6);
    CHECK (! mixology::mixerRoutes().empty());
    CHECK (mixology::kHostTracks == 16);
    CHECK (mixology::kHostSubmixes == 8);
    CHECK (mixology::kMaxInsertsPerChain == 12);
}

TEST_CASE ("overlay session has real plugins and an 808 duck", "[session]")
{
    std::vector<mixology::SelectedModuleInstance> instances {
        { "subtractive_foundation", 0.9, true, false, mixology::BusTarget::master },
        { "vocal_emotion_chain", 0.75, true, false, mixology::BusTarget::master },
        { "lowend_harmonic_stack", 0.85, true, false, mixology::BusTarget::master },
    };
    const auto resolution = mixology::resolveSignalChain (instances);

    std::vector<mixology::OverlayChannelBinding> bindings {
        { mixology::BusTarget::lead_vocal, "lead_vocal", 0 },
        { mixology::BusTarget::bass808, "808_bass", 3 },
        { mixology::BusTarget::master, "master", -1 },
    };

    const std::string jsonText = mixology::buildOverlaySessionJson (resolution, bindings, kSampleRate, 1.0);
    CHECK (jsonText.find ("chordstudio.overlay-session/v1") != std::string::npos);

    const mixology::json::Value document = mixology::buildOverlaySession (resolution, bindings, kSampleRate, 1.0);
    REQUIRE (document.type() == mixology::json::Value::Type::Object);
    const auto* channels = document.find ("channels");
    REQUIRE (channels != nullptr);
    CHECK (channels->type() == mixology::json::Value::Type::Array);

    // Guard against an invented plugin name slipping in and prove real ones appear.
    CHECK (jsonText.find ("FabFilter") == std::string::npos);
    bool sawInsert = false;
    for (const auto& p : mixology::overlayPlugins())
        if (jsonText.find (p.displayName) != std::string::npos)
            sawInsert = true;
    CHECK (sawInsert);

    // The technique mapping must resolve to real parameter ids.
    bool mappedSomething = false;
    for (const auto& step : resolution.stepsByBus.at (mixology::BusTarget::lead_vocal))
    {
        mixology::OverlayInstanceSpec spec;
        std::string skip;
        if (mixology::mapTechniqueToOverlay (step, spec, skip))
        {
            mappedSomething = true;
            CHECK (mixology::findOverlayPlugin (spec.plugin) != nullptr);
        }
    }
    CHECK (mappedSomething);

    // The masking conflict must produce an 808 duck keyed to the vocal track.
    CHECK (mixology::hasVocalMaskingConflict (resolution));
    bool foundDuck = false;
    if (channels != nullptr)
    {
        for (const auto& ch : channels->items())
        {
            const auto* trackId = ch.find ("trackId");
            if (trackId == nullptr || trackId->dump() != "\"808_bass\"")
                continue;
            const auto* duck = ch.find ("duck");
            if (duck != nullptr)
            {
                foundDuck = true;
                const auto* key = duck->find ("keyTrack");
                REQUIRE (key != nullptr);
                CHECK (key->dump() == "0");
                const auto* depth = duck->find ("depthDb");
                REQUIRE (depth != nullptr);
                CHECK (depth->dump() != "0");
            }
        }
    }
    CHECK (foundDuck);
}

TEST_CASE ("chain compiler maps techniques to the Overlay six", "[chain]")
{
    using namespace mixology;

    std::vector<ChainStepSource> steps;
    {
        ChainStepSource s;
        s.techniqueId = "subtractive_eq_vocal";
        s.bus = "lead_vocal";
        s.intensity = 0.8;
        s.freqHz = 320.0;
        s.gainDb = -3.5;
        s.qFactor = 1.8;
        s.orderWeight = 1;
        steps.push_back (s);
    }
    {
        ChainStepSource s;
        s.techniqueId = "parallel_harmonic_crush";
        s.bus = "lead_vocal";
        s.intensity = 0.8;
        s.orderWeight = 2;
        steps.push_back (s);
    }

    const auto compiled = compileChain (steps);
    CHECK (compiled.errors.empty());

    // One insert per plugin, merged across techniques.
    std::set<std::string> plugins;
    for (const auto& insert : compiled.inserts)
        plugins.insert (insert.plugin);
    CHECK (plugins.size() == compiled.inserts.size());
    CHECK (plugins.count ("overlay-channel-strip") == 1);

    // Every emitted parameter exists in the plugin and is inside its range.
    for (const auto& insert : compiled.inserts)
        for (const auto& [id, value] : insert.params)
        {
            double lo = 0.0, hi = 0.0;
            REQUIRE (lookupPluginParamRange (insert.plugin, id, lo, hi));
            CHECK (value >= lo);
            CHECK (value <= hi);
        }

    // Optional creative inserts stay gated by default.
    CHECK (plugins.count ("overlay-lo-fi") == 0);

    // Techniques without an Overlay equivalent are reported, not dropped silently.
    ChainStepSource tune;
    tune.techniqueId = "waves_tune_realtime";
    tune.bus = "lead_vocal";
    tune.intensity = 0.5;
    const auto skipped = compileChain ({ tune });
    CHECK (skipped.inserts.empty());
    CHECK (! skipped.skippedReasons.empty());

    // Every technique compiles on every bus it applies to.
    for (const auto& tech : techniques())
        for (const auto bus : tech.applicableTo)
        {
            ChainStepSource s;
            s.techniqueId = tech.id;
            s.bus = busName (bus);
            s.intensity = 0.75;
            s.freqHz = tech.dspFreqHz;
            s.gainDb = tech.dspGainDb;
            s.qFactor = tech.dspQFactor;
            const auto result = compileChain ({ s }, true);
            CHECK (result.errors.empty());
        }
}

namespace
{
    class FakeHostedPlugin final : public opk::app::HostedPlugin
    {
      public:
        explicit FakeHostedPlugin (float gain = 1.0f) : gain_ (gain) {}

        const opk::app::PluginDescriptor& descriptor() const noexcept override { return descriptor_; }

        bool prepare (double, int, int, int, std::string*) override
        {
            prepared_ = true;
            return true;
        }
        void release() override { prepared_ = false; }

        void process (const opk::ProcessContext&, opk::AudioBlock& audio, std::span<const opk::Event>) noexcept override
        {
            if (! prepared_) return;
            ++processCount_;
            const float factor = gain_ * appliedParam_.load();
            for (int ch = 0; ch < audio.numChannels; ++ch)
                for (int i = 0; i < audio.numFrames; ++i)
                    audio.channels[ch][i] *= factor;
        }

        bool saveState (std::vector<std::uint8_t>* state, std::string*) const override
        {
            state->assign ({ 0xAB, 0xCD });
            return true;
        }
        bool loadState (std::span<const std::uint8_t> state, std::string*) override
        {
            if (! (state.size() == 2 && state[0] == 0xAB)) return false;
            appliedParam_.store (1.0f); // simulate restoring the saved parameter
            return true;
        }

        int parameterCount() const override { return 1; }
        bool parameterInfo (int index, opk::app::ParameterInfo* info) const override
        {
            if (index != 0 || info == nullptr) return false;
            info->id = 1;
            info->title = "Gain";
            info->defaultNormalized = 1.0;
            return true;
        }
        bool setParameter (std::uint32_t id, double normalized) override
        {
            if (id != 1) return false;
            appliedParam_.store (static_cast<float> (normalized));
            return true;
        }
        double getParameter (std::uint32_t) const override { return appliedParam_.load(); }
        int latencySamples() const override { return 64; }

        int processCount() const { return processCount_; }

      private:
        opk::app::PluginDescriptor descriptor_ {};
        float gain_ { 1.0f };
        std::atomic<float> appliedParam_ { 1.0f };
        int processCount_ { 0 };
        bool prepared_ { false };
    };

    class FakePluginHost final : public opk::app::PluginHost
    {
      public:
        opk::app::PluginScanResult scan (const std::vector<std::string>& modulePaths) override
        {
            opk::app::PluginScanResult result;
            for (const auto& modulePath : modulePaths)
            {
                opk::app::PluginDescriptor descriptor;
                descriptor.modulePath = modulePath;
                descriptor.name = "Fake " + modulePath;
                result.plugins.push_back (std::move (descriptor));
            }
            return result;
        }

        std::unique_ptr<opk::app::HostedPlugin> create (const opk::app::PluginDescriptor&, std::string*) override
        {
            return std::make_unique<FakeHostedPlugin>();
        }
    };
}

TEST_CASE ("plugin chain hosts, processes and controls plugins", "[chain]")
{
    mixology::PluginChain chain (std::make_unique<FakePluginHost>());
    std::string error;

    REQUIRE (chain.scan ({ "fake-a.vst3", "fake-b.vst3" }, &error));
    REQUIRE (chain.load ({ "slot-a", "overlay-channel-strip", "fake-a.vst3" }, &error));
    REQUIRE (chain.load ({ "slot-b", "overlay-master", "fake-b.vst3" }, &error));
    REQUIRE (chain.prepare (48000.0, 512, 2, &error));

    CHECK (chain.slots().size() == 2);
    CHECK (chain.availablePlugins().size() == 2);
    CHECK (chain.totalLatencySamples() == 128);
    CHECK (chain.slots()[0].parameterCount == 1);

    // A parameter write takes effect on the next process call.
    REQUIRE (chain.setParameter ("slot-a", 1, 0.5));
    CHECK (chain.getParameter ("slot-a", 1) == Catch::Approx (0.5));
    CHECK (chain.getParameter ("slot-b", 1) == Catch::Approx (1.0));

    std::vector<float> left (16, 1.0f), right (16, 1.0f);
    float* channels[] = { left.data(), right.data() };
    opk::AudioBlock block { channels, 2, 16 };
    opk::ProcessContext context {};
    chain.process (context, block, {});

    // slot-a applies 0.5, slot-b stays unity: the chain is serial.
    CHECK (left[0] == Catch::Approx (0.5f));
    CHECK (right[15] == Catch::Approx (0.5f));

    std::vector<std::uint8_t> state;
    REQUIRE (chain.saveState ("slot-a", &state, &error));
    REQUIRE (chain.loadState ("slot-a", state, &error));
    CHECK (! chain.loadState ("missing-slot", state, &error));

    chain.release();
    CHECK (chain.empty());
}

TEST_CASE ("chain verifier renders, measures and rolls back", "[chain]")
{
    mixology::PluginChain chain (std::make_unique<FakePluginHost>());
    std::string error;
    REQUIRE (chain.scan ({ "fake-a.vst3" }, &error));
    REQUIRE (chain.load ({ "slot-a", "overlay-channel-strip", "fake-a.vst3" }, &error));
    REQUIRE (chain.prepare (48000.0, 512, 2, &error));

    const int frames = 96000; // 2 s
    std::vector<float> left (static_cast<std::size_t> (frames));
    std::vector<float> right (static_cast<std::size_t> (frames));
    for (int i = 0; i < frames; ++i)
    {
        const float v = 0.2f * std::sin (2.0f * 3.14159265f * 220.0f * static_cast<float> (i) / 48000.0f);
        left[static_cast<std::size_t> (i)] = v;
        right[static_cast<std::size_t> (i)] = v;
    }

    const auto pass = mixology::verifyChainRender (chain, left.data(), right.data(), frames, 48000.0);
    CHECK (pass.ok);
    CHECK (! pass.rolledBack);

    // A heavy gain cut violates the loudness threshold and must roll back.
    REQUIRE (chain.setParameter ("slot-a", 1, 0.05));
    const auto fail = mixology::verifyChainRender (chain, left.data(), right.data(), frames, 48000.0);
    CHECK (! fail.ok);
    CHECK (fail.rolledBack);
    CHECK (! fail.issues.empty());
    CHECK (chain.getParameter ("slot-a", 1) == Catch::Approx (1.0));
}

TEST_CASE ("mixology chain config is stored and reported", "[chain]")
{
    MixologyPlugin plugin;
    plugin.prepare ({ 48000.0, 512 });

    const std::string state = plugin.uiAction ("chain_config", "slot-a|overlay-channel-strip|C:\\missing-plugin.vst3");
    CHECK (state.find ("\"chain\"") != std::string::npos);
    CHECK (state.find ("\"active\":false") != std::string::npos);

    // A parameter write with no loaded slot is rejected, not fatal.
    const std::string afterParam = plugin.uiAction ("chain_param", "slot-a|1|0.5");
    CHECK (! afterParam.empty());

    // The missing module must not crash prepare; the chain stays inactive.
    plugin.prepare ({ 48000.0, 512 });
    const std::string cleared = plugin.uiAction ("chain_clear", "");
    CHECK (cleared.find ("\"chain\"") != std::string::npos);
}

TEST_CASE ("plugin chain loads the real Overlay plugins", "[chain][.integration]")
{
    // Machine-dependent by design: hidden behind [.integration] so the default
    // suite stays portable. Runs with: opk_mixology_tests "[integration]".
    struct Target
    {
        const char* id;
        const char* path;
    };
    const std::vector<Target> targets {
        { "overlay-channel-strip", "C:\\Program Files\\Common Files\\VST3\\Overlay Channel Strip.vst3" },
        { "vocalprep", "C:\\Program Files\\Common Files\\VST3\\Vocal Prep.vst3" },
        { "overlay-master", "C:\\Program Files\\Common Files\\VST3\\Overlay Master.vst3" },
        { "overlay-lo-fi", "C:\\Program Files\\Common Files\\VST3\\Overlay Lo-Fi.vst3" },
        { "overlay-modulator", "C:\\Program Files\\Common Files\\VST3\\Overlay Modulator.vst3" },
        { "overlay-space", "E:\\VST PLUGINS\\overlay-vst3-sdk\\osse\\opk\\build\\verify-msvc\\VST3\\Release\\Overlay Space.vst3" },
    };

    std::vector<std::string> paths;
    for (const auto& target : targets)
        if (std::filesystem::exists (target.path))
            paths.push_back (target.path);
    if (paths.empty())
    {
        SUCCEED ("no Overlay VST3 installed on this machine");
        return;
    }

    mixology::PluginChain chain;
    std::string error;
    REQUIRE (chain.scan (paths, &error));
    for (const auto& target : targets)
    {
        if (! std::filesystem::exists (target.path))
            continue;
        std::string loadError;
        const bool loaded = chain.load ({ target.id, target.id, target.path }, &loadError);
        INFO (loadError);
        CHECK (loaded);
    }
    REQUIRE (chain.prepare (48000.0, 512, 2, &error));
    CHECK (chain.totalLatencySamples() >= 0);

    std::vector<float> left (512), right (512);
    for (int i = 0; i < 512; ++i)
    {
        const float v = 0.1f * std::sin (2.0f * 3.14159265f * 440.0f * static_cast<float> (i) / 48000.0f);
        left[static_cast<std::size_t> (i)] = v;
        right[static_cast<std::size_t> (i)] = v;
    }
    float* channels[] = { left.data(), right.data() };
    opk::AudioBlock block { channels, 2, 512 };
    opk::ProcessContext context {};
    chain.process (context, block, {});

    bool finite = true;
    for (const float v : left)
        finite = finite && std::isfinite (v);
    CHECK (finite);

    // Prove parameter control on the first slot: pick an output/mix-ish param,
    // push it, and check the next block changes.
    const auto slotInfos = chain.slots();
    if (! slotInfos.empty())
    {
        const std::string slotId = slotInfos.front().id;
        opk::app::ParameterInfo chosen {};
        int chosenScore = -1;
        for (int i = 0; i < slotInfos.front().parameterCount; ++i)
        {
            opk::app::ParameterInfo info {};
            if (! chain.parameterInfo (slotId, i, &info) || info.isBypass)
                continue;
            const int score = std::regex_search (info.title, std::regex ("output|mix|gain|drive|sat", std::regex::icase)) ? 2 : 1;
            if (score > chosenScore)
            {
                chosenScore = score;
                chosen = info;
            }
        }
        if (chosenScore > 0)
        {
            CHECK (chain.setParameter (slotId, chosen.id, 0.5));
            for (auto& v : left) v = 0.1f;
            for (auto& v : right) v = 0.1f;
            chain.process (context, block, {});
            bool changed = false;
            for (const float v : left)
                changed = changed || std::fabs (v - 0.1f) > 1e-6f;
            CHECK (changed);
        }
    }

    chain.release();
    CHECK (chain.empty());

    // The plugin's own chain path: configure the real plugins, prepare (which
    // builds the chain and runs the probe verification), and inspect the state.
    {
        MixologyPlugin plugin;
        std::string config;
        for (const auto& target : targets)
            if (std::filesystem::exists (target.path))
                config += std::string (target.id) + "|" + target.id + "|" + target.path + "\n";

        plugin.uiAction ("chain_config", config);
        plugin.prepare ({ 48000.0, 512 });
        const std::string state = plugin.uiStateJson();
        CHECK (state.find ("\"active\":true") != std::string::npos);
        CHECK (state.find ("\"ran\":true") != std::string::npos);
        CHECK (state.find ("\"available\"") != std::string::npos);
    }
}

TEST_CASE ("ChordStudio bridge is disabled by default", "[bridge]")
{
    mixology::ChordStudioBridge bridge;
    std::vector<mixology::HostCommand> calls;
    mixology::HostCommand c;
    c.method = "addInsertFromCatalog";
    c.params["bus"] = "master";
    calls.push_back (c);

    bridge.enqueue (calls); // disabled by default
    CHECK (bridge.pendingCount() == 0);
    bridge.setEnabled (true);
    bridge.enqueue (calls);
    CHECK (bridge.pendingCount() == 1);
    const auto drained = bridge.drain();
    CHECK (drained.size() == 1);
    CHECK (bridge.pendingCount() == 0);

    // The typed helpers speak the host vocabulary.
    bridge.applyOverlaySession ("{}");
    bridge.regenerate (128.0, 0, 7);
    bridge.exportStems ("C:/tmp");
    const auto typed = bridge.drain();
    REQUIRE (typed.size() == 3);
    CHECK (typed[0].method == "automixApplySession");
    CHECK (typed[1].method == "gen.regenerate");
    CHECK (typed[2].method == "io.export_stems");

    // Direct mixer routes for controlling the other channels.
    bridge.requestChainState();
    bridge.addInsert (0, "OverlayChannelStrip");
    bridge.addMasterInsert ("OverlayMaster");
    bridge.setTrackMix (0, -6.0, 0.25);
    bridge.setSlotBypass ("track", 0, 1, true);
    bridge.setChannelRouting (0, 0, 0, 1);
    const auto routes = bridge.drain();
    REQUIRE (routes.size() == 6);
    CHECK (routes[0].method == "getChainState");
    CHECK (routes[1].params.at ("pluginID") == "OverlayChannelStrip");
    CHECK (routes[2].method == "addMasterInsertFromCatalog");
    CHECK (routes[3].params.at ("gain") == "-6.000000");
    CHECK (routes[4].params.at ("bypass") == "1");
    CHECK (routes[5].method == "setChannelRouting");
}

TEST_CASE ("parameter registry matches the generated schema", "[params]")
{
    MixologyPlugin plugin;
    REQUIRE (plugin.params().size() == MixologyPlugin::kNumParams);
    REQUIRE (plugin.params().size() == static_cast<int> (opk::generated::kMixologyParams.size()));

    std::set<std::uint64_t> stableIds;
    for (int i = 0; i < plugin.params().size(); ++i)
    {
        const opk::ParamInfo& info = plugin.params().info (i);
        const opk::ParamInfo& generated = opk::generated::kMixologyParams[static_cast<std::size_t> (i)];
        INFO ("parameter " << info.id);
        CHECK (info.id == generated.id);
        CHECK (info.min == generated.min);
        CHECK (info.max == generated.max);
        CHECK (info.defaultValue == generated.defaultValue);
        CHECK (info.kind == generated.kind);
        CHECK (! info.id.empty());
        CHECK ((info.id.front() >= 'a' && info.id.front() <= 'z'));
        CHECK (stableIds.insert (info.stableId()).second);
        CHECK (plugin.paramValue (i) == info.defaultValue);
    }
}

TEST_CASE ("render is deterministic", "[determinism]")
{
    MixologyPlugin a;
    MixologyPlugin b;
    const Render ra = render (a);
    const Render rb = render (b);
    CHECK (ra.hash == rb.hash);
    CHECK (ra.finite);
    CHECK (ra.peak > 1.0e-4f);
    CHECK (ra.peak < 32.0f);
}

TEST_CASE ("extreme parameter values stay finite", "[extremes]")
{
    for (int p = 0; p < MixologyPlugin::kNumParams; ++p)
    {
        for (const bool atMax : { false, true })
        {
            MixologyPlugin plugin;
            const opk::ParamInfo& info = plugin.params().info (p);
            plugin.paramChanged (p, atMax ? info.max : info.min);
            const Render result = render (plugin, 2);
            INFO ("parameter " << p << (atMax ? " at max" : " at min"));
            CHECK (result.finite);
            CHECK (result.peak < 100.0f);
        }
    }
}

TEST_CASE ("latency is fixed at the maximum lookahead", "[latency]")
{
    MixologyPlugin plugin;
    plugin.prepare (opk::PrepareContext { kSampleRate, kBlockSize });
    CHECK (plugin.latencySamples() == 960); // 20 ms at 48 kHz

    std::vector<float> left (2048, 0.0f), right (2048, 0.0f);
    left[0] = 1.0f;
    right[0] = 1.0f;
    processBlock (plugin, left, right);
    int peakIndex = 0;
    double peak = 0.0;
    for (int i = 0; i < 2048; ++i)
        if (std::abs (left[static_cast<std::size_t> (i)]) > peak)
        {
            peak = std::abs (left[static_cast<std::size_t> (i)]);
            peakIndex = i;
        }
    CHECK (peakIndex == plugin.latencySamples());
}

TEST_CASE ("mono input processes without doubling", "[mono]")
{
    MixologyPlugin plugin;
    plugin.prepare (opk::PrepareContext { kSampleRate, kBlockSize });
    std::vector<float> mono (kBlockSize);
    const auto signal = sine (440.0, kSampleRate, kBlockSize, 0.5);
    mono = signal;
    float* channels[1] = { mono.data() };
    opk::ProcessContext context;
    context.sampleRate = kSampleRate;
    context.maxBlockSize = kBlockSize;
    // Four blocks: the plugin reports a fixed 960-sample latency, so a single
    // block is all delay-line silence.
    for (int block = 0; block < 4; ++block)
    {
        mono = signal;
        plugin.process (context, opk::AudioBlock { channels, 1, kBlockSize }, {});
        CHECK (isFiniteBuffer (mono));
    }
    CHECK (maxAbs (mono) > 1.0e-4);
}

TEST_CASE ("meters and response are published", "[meters]")
{
    MixologyPlugin plugin;
    render (plugin, 8);

    const auto outL = plugin.meters().find ("out.l");
    REQUIRE (outL != opk::kInvalidMeter);
    CHECK (plugin.meters().value (outL) > -60.0f);

    const auto bands = plugin.meters().find ("band.3");
    REQUIRE (bands != opk::kInvalidMeter);
    CHECK (std::isfinite (plugin.meters().value (bands)));

    REQUIRE (plugin.response() != nullptr);
    CHECK (plugin.response()->pointCount() == 48);
}

TEST_CASE ("EQ gain moves the response curve", "[response]")
{
    MixologyPlugin plugin;
    plugin.prepare (opk::PrepareContext { kSampleRate, kBlockSize });
    plugin.paramChanged (MixologyPlugin::kEqFreq, 1000.0f);
    plugin.paramChanged (MixologyPlugin::kEqGain, 6.0f);
    plugin.paramChanged (MixologyPlugin::kEqQ, 1.4f);

    std::vector<float> left (kBlockSize, 0.0f), right (kBlockSize, 0.0f);
    processBlock (plugin, left, right);

    REQUIRE (plugin.response()->pointCount() == 48);
    int nearest = 0;
    float best = 1.0e9f;
    for (int i = 0; i < plugin.response()->pointCount(); ++i)
    {
        const float distance = std::fabs (plugin.response()->frequency (i) - 1000.0f);
        if (distance < best)
        {
            best = distance;
            nearest = i;
        }
    }
    CHECK (plugin.response()->gainDb (nearest) == Catch::Approx (6.0f).margin (0.5f));
}

TEST_CASE ("process performs no heap allocation in steady state", "[realtime]")
{
    MixologyPlugin plugin;
    plugin.prepare (opk::PrepareContext { kSampleRate, kBlockSize });
    std::vector<float> left (kBlockSize), right (kBlockSize);
    for (int i = 0; i < kBlockSize; ++i)
    {
        left[static_cast<std::size_t> (i)] = 0.3f * std::sin (0.05f * static_cast<float> (i));
        right[static_cast<std::size_t> (i)] = 0.2f * std::sin (0.07f * static_cast<float> (i));
    }

    for (int warm = 0; warm < 20; ++warm)
        processBlock (plugin, left, right);

    gAllocCount.store (0);
    gCountAllocs.store (true);
    for (int block = 0; block < 400; ++block)
        processBlock (plugin, left, right);
    gCountAllocs.store (false);
    CHECK (gAllocCount.load() == 0);
}

TEST_CASE ("bypass is bit-transparent", "[bypass]")
{
    MixologyPlugin plugin;
    plugin.prepare (opk::PrepareContext { kSampleRate, kBlockSize });
    plugin.paramChanged (MixologyPlugin::kBypass, 1.0f);

    std::vector<float> left (kBlockSize), right (kBlockSize);
    for (int i = 0; i < kBlockSize; ++i)
    {
        left[static_cast<std::size_t> (i)] = 0.25f * std::sin (0.1f * static_cast<float> (i));
        right[static_cast<std::size_t> (i)] = -0.25f * std::cos (0.1f * static_cast<float> (i));
    }
    const std::vector<float> beforeL = left;
    const std::vector<float> beforeR = right;
    processBlock (plugin, left, right);
    CHECK (left == beforeL);
    CHECK (right == beforeR);
}

TEST_CASE ("plugin state round-trips parameters", "[state]")
{
    MixologyPlugin source;
    source.paramChanged (MixologyPlugin::kEqGain, 5.5f);
    source.paramChanged (MixologyPlugin::kCompRatio, 8.0f);
    source.paramChanged (MixologyPlugin::kLimitLookahead, 12.5f);
    source.paramChanged (MixologyPlugin::kUniMix, 42.0f);

    std::vector<std::byte> buffer (8192);
    opk::StateWriter writer (buffer);
    source.saveState (writer);
    REQUIRE (writer.finalize());

    opk::StateReader reader (std::span<const std::byte> (buffer.data(), writer.bytesWritten()));
    REQUIRE (reader.ok());

    MixologyPlugin restored;
    REQUIRE (restored.loadState (reader));
    CHECK (restored.paramValue (MixologyPlugin::kEqGain) == Catch::Approx (5.5f));
    CHECK (restored.paramValue (MixologyPlugin::kCompRatio) == Catch::Approx (8.0f));
    CHECK (restored.paramValue (MixologyPlugin::kLimitLookahead) == Catch::Approx (12.5f));
    CHECK (restored.paramValue (MixologyPlugin::kUniMix) == Catch::Approx (42.0f));

    // A truncated or foreign chunk is rejected, never crashes.
    std::vector<std::byte> garbage (64, std::byte { 0x42 });
    opk::StateReader bad (garbage);
    CHECK (! bad.ok());
}

TEST_CASE ("reference A/B streams, returns to A and clears", "[reference]")
{
    MixologyPlugin plugin;
    plugin.prepare (opk::PrepareContext { kSampleRate, kBlockSize });

    CHECK (plugin.latencySamples() == 960);

    const int n = 48000;
    std::vector<float> refL (static_cast<std::size_t> (n)), refR (static_cast<std::size_t> (n));
    for (int i = 0; i < n; ++i)
    {
        const float v = static_cast<float> (0.25 * std::sin (2.0 * std::numbers::pi * 1000.0 * i / kSampleRate));
        refL[static_cast<std::size_t> (i)] = v;
        refR[static_cast<std::size_t> (i)] = v;
    }
    std::string error;
    REQUIRE (plugin.setReferenceBuffer (refL.data(), refR.data(), n, kSampleRate, "test", error));
    CHECK (plugin.hasReference());
    CHECK (plugin.getReferenceLufs() > -30.0);
    CHECK (plugin.getReferenceLufs() < 0.0);

    // B with silent input: after the crossfade the output must be the reference.
    plugin.paramChanged (MixologyPlugin::kAbSource, 1.0f);
    std::vector<float> left (kBlockSize, 0.0f), right (kBlockSize, 0.0f);
    for (int b = 0; b < 4; ++b)
    {
        std::fill (left.begin(), left.end(), 0.0f);
        std::fill (right.begin(), right.end(), 0.0f);
        processBlock (plugin, left, right);
    }
    CHECK (maxAbs (left) > 0.1);

    // A with silent input: back to the silent processed mix. Eight blocks let
    // the pad (720 samples) and the DC blocker's 0.995 pole drain.
    plugin.paramChanged (MixologyPlugin::kAbSource, 0.0f);
    for (int b = 0; b < 8; ++b)
    {
        std::fill (left.begin(), left.end(), 0.0f);
        std::fill (right.begin(), right.end(), 0.0f);
        processBlock (plugin, left, right);
    }
    CHECK (maxAbs (left) < 1e-3);

    // Clearing the reference must make B fall back to A, not replay a stale buffer.
    plugin.paramChanged (MixologyPlugin::kAbSource, 1.0f);
    plugin.clearReference();
    CHECK (! plugin.hasReference());
    for (int b = 0; b < 8; ++b)
    {
        std::fill (left.begin(), left.end(), 0.0f);
        std::fill (right.begin(), right.end(), 0.0f);
        processBlock (plugin, left, right);
    }
    CHECK (maxAbs (left) < 1e-3);
}

TEST_CASE ("WAV reference loads from disk", "[reference][wav]")
{
    // Write a tiny 16-bit stereo WAV, then decode it through the store.
    const std::string path = "opk_mixology_test_reference.wav";
    {
        std::ofstream out (path, std::ios::binary);
        REQUIRE (out.good());
        const std::uint32_t frames = 480;
        const std::uint32_t dataBytes = frames * 4;
        const std::uint32_t riffSize = 36 + dataBytes;
        auto write32 = [&out] (std::uint32_t v)
        { out.write (reinterpret_cast<const char*> (&v), 4); };
        auto write16 = [&out] (std::uint16_t v)
        { out.write (reinterpret_cast<const char*> (&v), 2); };
        out.write ("RIFF", 4);
        write32 (riffSize);
        out.write ("WAVE", 4);
        out.write ("fmt ", 4);
        write32 (16);
        write16 (1);      // PCM
        write16 (2);      // stereo
        write32 (48000);  // rate
        write32 (48000 * 4);
        write16 (4);
        write16 (16);
        out.write ("data", 4);
        write32 (dataBytes);
        for (std::uint32_t i = 0; i < frames; ++i)
        {
            const auto v = static_cast<std::int16_t> (8000 * std::sin (0.05 * i));
            out.write (reinterpret_cast<const char*> (&v), 2);
            out.write (reinterpret_cast<const char*> (&v), 2);
        }
    }

    mixology::ReferenceStore store;
    std::string error;
    CHECK (store.loadWav (path, error));
    CHECK (store.hasBuffer());
    CHECK (store.name() == path);
    CHECK (store.durationSeconds() == Catch::Approx (0.01).margin (1e-6));

    store.clear();
    CHECK (! store.hasBuffer());
    std::remove (path.c_str());
}

TEST_CASE ("UI actions drive the reference and the assistant", "[ui]")
{
    MixologyPlugin plugin;
    plugin.prepare (opk::PrepareContext { kSampleRate, kBlockSize });

    const int n = 4800;
    std::vector<float> refL (static_cast<std::size_t> (n), 0.1f);
    std::vector<float> refR (static_cast<std::size_t> (n), 0.1f);
    std::string error;
    REQUIRE (plugin.setReferenceBuffer (refL.data(), refR.data(), n, kSampleRate, "memory", error));

    const std::string state = plugin.uiStateJson();
    CHECK (state.find ("reference") != std::string::npos);
    CHECK (state.find ("proposals") != std::string::npos);
    CHECK (state.find ("autonomy") != std::string::npos);

    const std::string applied = plugin.uiAction ("apply_plan", "");
    CHECK (applied.find ("\"status\":\"applied\"") != std::string::npos);
    CHECK (applied.find ("\"pending\":1") != std::string::npos);

    const std::string reverted = plugin.uiAction ("revert_plan", "");
    CHECK (reverted.find ("\"status\":\"open\"") != std::string::npos);

    // The first proposal is the 240 Hz lead/808 masking dip.
    const std::string proposalApplied = plugin.uiAction ("apply_proposal:dip_240hz", "");
    CHECK (plugin.paramValue (MixologyPlugin::kEqFreq) == Catch::Approx (240.0f));
    CHECK (plugin.paramValue (MixologyPlugin::kEqGain) < 0.0f);
    CHECK (proposalApplied.find ("\"status\":\"applied\"") != std::string::npos);

    const std::string cleared = plugin.uiAction ("clear_reference", "");
    CHECK (! plugin.hasReference());
    CHECK (cleared.find ("reference") == std::string::npos);
}
