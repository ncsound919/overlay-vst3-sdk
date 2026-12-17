// Host-free tests for the Custom Studio Tape OPK port.
//
// The first part is the original JUCE unit-test suite from
// Custom-Studio-Tape/native/Tests/ComponentDspTests.cpp, re-expressed in
// Catch2: every beginTest block is a SECTION and every expect* call is a
// Catch2 assertion. The helper measurements (Goertzel probes, delay traces,
// envelopes) are unchanged. The plugin-level section at the end adds OPK
// determinism, extremes, state round-trip, parameter-surface and program
// cases; ContractTests-style catalog checks close the file.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <numeric>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include "CustomStudioTapePlugin.h"
#include "dsp/Compat.h"
#include "dsp/Components.h"
#include "dsp/MachineData.h"
#include "dsp/NeuralCapture.h"
#include "dsp/Performance.h"
#include "dsp/TapeDsp.h"

namespace tape::tests {

// Shared harness: the JUCE UnitTest assertion helpers, backed by Catch2.
struct MachineTest {
    explicit MachineTest(std::string name) : name_(std::move(name)) {}
    virtual ~MachineTest() = default;

    virtual void runTest() {}

    void beginTest(const char*) {}

    void expect(bool condition) { CHECK(condition); }

    void expect(bool condition, const std::string& message) {
        INFO(message);
        CHECK(condition);
    }

    template <typename A, typename B>
    void expectEquals(const A& actual, const B& expected, const std::string& message = {}) {
        if (!message.empty()) INFO(message);
        CHECK(actual == expected);
    }

    void expectWithinAbsoluteError(double actual, double expected, double tolerance,
                                   const std::string& message = {}) {
        if (!message.empty()) INFO(message);
        CHECK(std::abs(actual - expected) <= tolerance);
    }

    std::string name_;
};

} // namespace tape::tests

/*
    ComponentDspTests — one RED-first block group per slot (all 11).

    Rules this file follows:

      * Every test builds its own ComponentSpec with the exact params it asserts
        on, so the tests do not move when catalog values are tuned. Catalog
        integrity is ContractTests' job.
      * Assertions are measured from the audio path wherever the quantity is
        audible (gain, THD, noise tilt, compression, gap loss, ballistics).
        Time-modulation quantities that are too small to resolve from audio
        (e.g. 0.055 ms of flutter) are read from the component's documented
        "probe" telemetry, which is live DSP state, not a mock.
      * Frequencies are chosen as integer Hz and buffers are integer seconds at
        48 kHz, so every Goertzel probe is bin-exact and leakage-free.

    Expected RED state: every block fails with a missing symbol or a default
    return until the slot's DSP lands.
*/


#include <algorithm>
#include <cmath>
#include <functional>
#include <numeric>
#include <vector>


namespace tape::tests
{
namespace
{
    constexpr double kSr = 48000.0;
    constexpr int    kBlock = 512;
    constexpr double kPi = juce::MathConstants<double>::pi;
    constexpr double kTwoPi = juce::MathConstants<double>::twoPi;

    // ---- globals -----------------------------------------------------------

    nlohmann::json gset (std::initializer_list<std::pair<const char*, nlohmann::json>> overrides = {})
    {
        nlohmann::json o = nlohmann::json::object();
        o["tapeSpeed"] = 15;
        o["eqStandard"] = "nab";
        o["bias"] = 0.0;
        o["wowFlutter"] = 0.3;
        o["noise"] = 0.4;
        o["crosstalk"] = 0.2;
        o["drive"] = 0.65;
        o["headroom"] = 0.7;
        o["printThrough"] = 0.15;
        o["inputGainDb"] = 0.0;
        o["outputGainDb"] = 0.0;
        o["dryWet"] = 1.0;

        for (const auto& kv : overrides)
            o[kv.first] = kv.second;

        return o;
    }

    // ---- spec / device under test -----------------------------------------

    ComponentSpec spec (const char* slot, const char* id,
                        std::initializer_list<std::pair<const char*, nlohmann::json>> params)
    {
        ComponentSpec s;
        s.slot = slot;
        s.id = id;

        nlohmann::json o = nlohmann::json::object();

        for (const auto& kv : params)
            o[kv.first] = kv.second;

        s.params = o;
        return s;
    }

    struct Dut
    {
        std::unique_ptr<TapeComponent> comp;

        explicit Dut (const ComponentSpec& s, nlohmann::json g = gset())
        {
            comp = ComponentFactory::create (s, g);

            if (comp != nullptr)
            {
                comp->prepare (kSr, kBlock, 2);
                comp->reset();
            }
        }

        juce::AudioBuffer<float> run (const juce::AudioBuffer<float>& in, int block = kBlock)
        {
            juce::AudioBuffer<float> out (in);
            juce::MidiBuffer midi;

            for (int pos = 0; pos < out.getNumSamples(); pos += block)
            {
                const int n = juce::jmin (block, out.getNumSamples() - pos);
                juce::AudioBuffer<float> view (out.getArrayOfWritePointers(),
                                               out.getNumChannels(), pos, n);
                comp->process (view, midi);
            }

            return out;
        }
    };

    // ---- signal helpers ---------------------------------------------------

    juce::AudioBuffer<float> sine (double hz, int n, double ampDb = -20.0, int channels = 1)
    {
        juce::AudioBuffer<float> b (channels, n);
        const auto a = juce::Decibels::decibelsToGain (ampDb);

        for (int ch = 0; ch < channels; ++ch)
        {
            auto* d = b.getWritePointer (ch);

            for (int i = 0; i < n; ++i)
                d[i] = (float) (a * std::sin (kTwoPi * hz * (double) i / kSr));
        }

        return b;
    }

    juce::AudioBuffer<float> silence (int n, int channels = 1)
    {
        juce::AudioBuffer<float> b (channels, n);
        b.clear();
        return b;
    }

    // ---- measurement ------------------------------------------------------

    /** Raw Goertzel power at an arbitrary (preferably bin-exact) frequency. */
    double goertzelP (const float* x, int n, double hz, double sr = kSr)
    {
        const double w = kTwoPi * hz / sr;
        const double cw = std::cos (w), sw = std::sin (w), coeff = 2.0 * cw;
        double s1 = 0.0, s2 = 0.0;

        for (int i = 0; i < n; ++i)
        {
            const double s0 = (double) x[i] + coeff * s1 - s2;
            s2 = s1;
            s1 = s0;
        }

        const double re = s1 - s2 * cw;
        const double im = s2 * sw;
        return re * re + im * im;
    }

    double goertzelP (const std::vector<double>& x, double hz, double sr)
    {
        std::vector<float> f (x.size());

        for (size_t i = 0; i < x.size(); ++i)
            f[i] = (float) x[i];

        return goertzelP (f.data(), (int) f.size(), hz, sr);
    }

    /** dBFS amplitude of a sine at `hz` (0 dBFS == amplitude 1.0). */
    double toneDb (const float* x, int n, double hz)
    {
        return juce::Decibels::gainToDecibels (2.0 * std::sqrt (goertzelP (x, n, hz)) / (double) n);
    }

    /** Narrowband noise density estimate in dB, averaged over independent-ish
        probes inside a +/- `spread` window (use a long buffer so probes are
        independent: 10 s at 48 kHz gives 0.1 Hz resolution). */
    double noiseBandDb (const float* x, int n, double centre, double spread, int probes)
    {
        double sum = 0.0;

        for (int i = 0; i < probes; ++i)
        {
            const double t = probes == 1 ? 0.0 : (double) i / (double) (probes - 1) * 2.0 - 1.0;
            sum += goertzelP (x, n, centre * (1.0 + t * spread));
        }

        const double mean = sum / (double) probes;
        return 10.0 * std::log10 (mean * 4.0 / ((double) n * (double) n));
    }

    double rmsDb (const float* x, int n)
    {
        double sum = 0.0;

        for (int i = 0; i < n; ++i)
            sum += (double) x[i] * (double) x[i];

        return juce::Decibels::gainToDecibels (std::sqrt (sum / (double) n));
    }

    /** Harmonic distortion of a sine, harmonics 2..8, in percent. */
    double thdPercent (const float* x, int n, double f0)
    {
        const double p1 = goertzelP (x, n, f0);
        double rest = 0.0;

        for (int h = 2; h <= 8; ++h)
        {
            const double f = f0 * (double) h;

            if (f < kSr * 0.45)
                rest += goertzelP (x, n, f);
        }

        return 100.0 * std::sqrt (rest / juce::jmax (p1, 1e-30));
    }

    /** Steady-state gain in dB at `hz`, measured over the second second of a
        2 s render so filters have settled and the window still spans whole
        cycles. */
    double responseDb (Dut& dut, double hz, double ampDb = -20.0)
    {
        auto out = dut.run (sine (hz, (int) (kSr * 2.0), ampDb), 64);
        return toneDb (out.getReadPointer (0) + (int) kSr, (int) kSr, hz) - ampDb;
    }

    /** Steady-state gain in dB at `hz` on `channel`, same windowing as responseDb. */
    double responseDbCh (Dut& dut, double hz, int channel, double ampDb = -20.0)
    {
        auto out = dut.run (sine (hz, (int) (kSr * 2.0), ampDb, 2), 64);
        return toneDb (out.getReadPointer (channel) + (int) kSr, (int) kSr, hz) - ampDb;
    }

    /** Instantaneous delay in samples, from the phase of a probe tone.
        Valid while |depth| stays under half a cycle of `probeHz`. */
    std::vector<double> delayTrace (const juce::AudioBuffer<float>& out, double probeHz, int win = 480)
    {
        std::vector<double> trace;
        const auto* x = out.getReadPointer (0);
        const int n = out.getNumSamples();
        const double w = kTwoPi * probeHz / kSr;

        // Phase is unwrapped window to window: a sine probe carries a constant
        // quarter-period offset, which would otherwise push the trace past the
        // +/-pi boundary and saturate it. Depth is what the tests assert, and
        // unwrapping keeps the variation exact regardless of the offset.
        double previousPhase = 0.0;
        bool havePrevious = false;

        for (int pos = 0; pos + win <= n; pos += win)
        {
            double re = 0.0, im = 0.0;

            for (int i = 0; i < win; ++i)
            {
                const double ang = w * (double) (pos + i);
                re += (double) x[pos + i] * std::cos (ang);
                im -= (double) x[pos + i] * std::sin (ang);
            }

            auto phase = std::atan2 (im, re);

            if (havePrevious)
            {
                while (phase - previousPhase > kPi) phase -= kTwoPi;
                while (previousPhase - phase > kPi) phase += kTwoPi;
            }

            previousPhase = phase;
            havePrevious = true;

            // A delay of d samples produces phase -w*d, so d = -phase / w.
            trace.push_back (-phase / w);
        }

        return trace;
    }

    double seriesAmplitude (const std::vector<double>& s, double hz, double sr)
    {
        const double mean = std::accumulate (s.begin(), s.end(), 0.0) / (double) s.size();
        std::vector<float> x (s.size());

        for (size_t i = 0; i < s.size(); ++i)
            x[i] = (float) (s[i] - mean);

        return 2.0 * std::sqrt (goertzelP (x.data(), (int) x.size(), hz, sr)) / (double) x.size();
    }

    double dominantHz (const std::vector<double>& s, double sr, double lo, double hi, double step = 0.01)
    {
        std::vector<float> x (s.size());
        const double mean = std::accumulate (s.begin(), s.end(), 0.0) / (double) s.size();

        for (size_t i = 0; i < s.size(); ++i)
            x[i] = (float) (s[i] - mean);

        double best = lo, bestP = -1.0;

        for (double f = lo; f <= hi; f += step)
        {
            const double p = goertzelP (x.data(), (int) x.size(), f, sr);

            if (p > bestP)
            {
                bestP = p;
                best = f;
            }
        }

        return best;
    }

    /** Steps the component over `in` and returns one probe value per block. */
    std::vector<double> probeSeries (Dut& dut, const char* key,
                                     const juce::AudioBuffer<float>& in, int block)
    {
        std::vector<double> series;
        juce::AudioBuffer<float> work (in);
        juce::MidiBuffer midi;

        for (int pos = 0; pos < work.getNumSamples(); pos += block)
        {
            const int n = juce::jmin (block, work.getNumSamples() - pos);
            juce::AudioBuffer<float> view (work.getArrayOfWritePointers(),
                                          work.getNumChannels(), pos, n);
            dut.comp->process (view, midi);

            const auto probe = dut.comp->telemetry();
            series.push_back (probe ? probe->get (key) : 0.0);
        }

        return series;
    }

    double probeValue (TapeComponent& c, const char* key)
    {
        const auto probe = c.telemetry();
        return probe ? probe->get (key) : 0.0;
    }

    /** RMS envelope in dB, one point per `win` samples. */
    std::vector<double> envelopeDb (const juce::AudioBuffer<float>& b, int win)
    {
        std::vector<double> env;
        const auto* x = b.getReadPointer (0);

        for (int pos = 0; pos + win <= b.getNumSamples(); pos += win)
            env.push_back (rmsDb (x + pos, win));

        return env;
    }

    double msAt (int index, int win)
    {
        return 1000.0 * (double) index * (double) win / kSr;
    }

    // ---- chassis ----------------------------------------------------------

    class ChassisTests final : public MachineTest
    {
    public:
        ChassisTests() : MachineTest("TapeMachine/DSP/chassis") {}

        ComponentSpec base (double humDb = -78.0) const
        {
            return spec ("chassis", "t-chassis", {
                { "mainsHumHz", 50 }, { "mainsHumDb", humDb },
                { "mainsHarmonics", nlohmann::json::array({ 2, 3, 5 }) },
                { "mainsHarmonicRolloffDb", -4.0 },
                { "groundNoiseDb", -95.0 },
                { "mechanicalRumbleHz", 22 }, { "mechanicalRumbleDb", -90.0 },
                { "colorHex", "#3a3a3a" }, { "material", "brushed-steel" } });
        }

        void runTest() override
        {
            SECTION ("mains hum fundamental sits at mainsHumDb and mainsHumHz")
            {
                Dut d { base(), gset ({ { "noise", 0.0 } }) };
                auto out = d.run (silence ((int) kSr * 2));
                const auto* x = out.getReadPointer (0) + (int) kSr;

                expectWithinAbsoluteError (toneDb (x, (int) kSr, 50.0), -78.0, 2.0,
                                           "50 Hz hum level");

                auto at60 = base();
                at60.params["mainsHumHz"] = 60;

                Dut d60 { at60, gset ({ { "noise", 0.0 } }) };
                auto out60 = d60.run (silence ((int) kSr * 2));
                const auto* y = out60.getReadPointer (0) + (int) kSr;

                expect (toneDb (y, (int) kSr, 60.0) - toneDb (y, (int) kSr, 50.0) > 20.0,
                        "a 60 Hz chassis must not hum at 50 Hz");
            }

            SECTION ("mains harmonics follow mainsHarmonicRolloffDb per order")
            {
                Dut d { base(), gset ({ { "noise", 0.0 } }) };
                auto out = d.run (silence ((int) kSr * 2));
                const auto* x = out.getReadPointer (0) + (int) kSr;

                expectWithinAbsoluteError (toneDb (x, (int) kSr, 100.0), -82.0, 2.0, "2nd order");
                expectWithinAbsoluteError (toneDb (x, (int) kSr, 150.0), -86.0, 2.0, "3rd order");
                expectWithinAbsoluteError (toneDb (x, (int) kSr, 250.0), -94.0, 3.5, "5th order");
                // -100 dB is Decibels::gainToDecibels' minus-infinity floor, so a
                // perfect null reads exactly -100 and must pass with <=.
                const auto fourth = toneDb (x, (int) kSr, 125.0);
                expect (fourth <= -100.0, "4th order must be absent, measured " + juce::String (fourth, 1) + " dB");
            }

            SECTION ("mechanical rumble is a separate line at mechanicalRumbleHz")
            {
                Dut d { base (-200.0), gset ({ { "noise", 0.0 } }) };
                auto out = d.run (silence ((int) kSr * 2));
                const auto* x = out.getReadPointer (0) + (int) kSr;

                expectWithinAbsoluteError (toneDb (x, (int) kSr, 22.0), -90.0, 2.5, "rumble");
            }

            SECTION ("the noise global scales chassis noise and mutes it at 0")
            {
                Dut loud { base (-200.0), gset ({ { "noise", 1.0 } }) };
                Dut half { base (-200.0), gset ({ { "noise", 0.5 } }) };
                Dut off  { base (-200.0), gset ({ { "noise", 0.0 } }) };

                auto a = loud.run (silence ((int) kSr * 2));
                auto b = half.run (silence ((int) kSr * 2));
                auto c = off.run (silence ((int) kSr * 2));

                const auto full = noiseBandDb (a.getReadPointer (0) + (int) kSr, (int) kSr, 1300.0, 0.2, 24);
                const auto mid  = noiseBandDb (b.getReadPointer (0) + (int) kSr, (int) kSr, 1300.0, 0.2, 24);
                const auto none = noiseBandDb (c.getReadPointer (0) + (int) kSr, (int) kSr, 1300.0, 0.2, 24);

                expectWithinAbsoluteError (mid - full, -6.02, 1.5, "half noise is -6 dB");
                expect (none < -110.0, "noise = 0 must mute the chassis floor");
            }
        }
    };

    // ---- transport --------------------------------------------------------

    class TransportTests final : public MachineTest
    {
    public:
        TransportTests() : MachineTest("TapeMachine/DSP/transport") {}

        ComponentSpec base() const
        {
            return spec ("transport", "t-transport", {
                { "reelSizeInch", 10.5 }, { "motorType", "dc-servo" },
                { "motorWhineHz", 180 }, { "motorWhineDb", -84.0 },
                { "motorWhineHarmonics", nlohmann::json::array({ 2, 3 }) },
                { "torqueRippleHz", 12.0 }, { "torqueRippleDepthMs", 0.004 },
                { "scrapeFlutterHz", 45.0 }, { "scrapeFlutterDepthMs", 0.0015 },
                { "startRampMs", 180.0 }, { "stopRampMs", 240.0 } });
        }

        void runTest() override
        {
            SECTION ("motor whine sits at motorWhineHz with audible harmonics")
            {
                Dut d { base(), gset ({ { "noise", 0.0 } }) };
                auto out = d.run (silence ((int) kSr * 2));
                const auto* x = out.getReadPointer (0) + (int) kSr;

                expectWithinAbsoluteError (toneDb (x, (int) kSr, 180.0), -84.0, 2.0, "whine");
                // An absolute margin over silence is meaningless because -100 dB is
                // the dB floor, so assert each harmonic's level relative to the
                // fundamental: clearly present, but below it.
                const auto h1 = toneDb (x, (int) kSr, 180.0);
                const auto h2 = toneDb (x, (int) kSr, 360.0) - h1;
                const auto h3 = toneDb (x, (int) kSr, 540.0) - h1;

                expect (h2 > -12.0 && h2 < -1.0, "2nd harmonic at " + juce::String (h2, 1) + " dB");
                expect (h3 > -12.0 && h3 < -1.0, "3rd harmonic at " + juce::String (h3, 1) + " dB");
            }

            SECTION ("speed ramps up over startRampMs and stops at 1.0")
            {
                Dut d { base() };
                auto series = probeSeries (d, "speedRatio", silence ((int) (kSr * 1.0)), 32);
                const auto at = [&] (double ms)
                {
                    const auto idx = (size_t) (ms / msAt (1, 32));
                    return series[juce::jmin (idx, series.size() - 1)];
                };

                expect (at (0.0) < 0.05, "ramp starts from rest");
                expect (at (90.0) > 0.40 && at (90.0) < 0.75, "half way through the ramp");
                expect (at (200.0) > 0.95, "ramp completes at startRampMs");
                expectWithinAbsoluteError (at (900.0), 1.0, 1e-3, "settled speed");
            }

            SECTION ("torque ripple modulates delay at torqueRippleHz")
            {
                Dut d { base() };
                auto spec2 = base();
                auto* p = &spec2.params;
                (*p)["scrapeFlutterDepthMs"] = 0.0;

                Dut ripple { spec2 };
                auto series = probeSeries (ripple, "delaySamples", silence ((int) (kSr * 4.0)), 64);

                // 0.004 ms at 48 kHz == 0.192 samples
                expectWithinAbsoluteError (seriesAmplitude (series, 12.0, kSr / 64.0), 0.192, 0.06,
                                           "ripple depth in samples");
                expectWithinAbsoluteError (dominantHz (series, kSr / 64.0, 5.0, 25.0), 12.0, 0.6,
                                           "ripple rate");
                juce::ignoreUnused (d);
            }

            SECTION ("scrape flutter is a separate 45 Hz term")
            {
                auto s = base();
                s.params["torqueRippleDepthMs"] = 0.0;

                Dut d { s };
                auto series = probeSeries (d, "delaySamples", silence ((int) (kSr * 2.0)), 64);

                // 0.0015 ms == 0.072 samples
                expectWithinAbsoluteError (seriesAmplitude (series, 45.0, kSr / 64.0), 0.072, 0.03,
                                           "scrape depth in samples");
                expectWithinAbsoluteError (dominantHz (series, kSr / 64.0, 30.0, 70.0), 45.0, 2.0,
                                           "scrape rate");
            }
        }
    };

    // ---- capstan ----------------------------------------------------------

    class CapstanTests final : public MachineTest
    {
    public:
        CapstanTests() : MachineTest("TapeMachine/DSP/capstan") {}

        ComponentSpec base() const
        {
            return spec ("capstan", "t-capstan", {
                { "wowRateHz", 0.55 }, { "wowDepthMs", 0.32 },
                { "flutterRateHz", 8.5 }, { "flutterDepthMs", 0.055 },
                { "scrapeRateHz", 62.0 }, { "scrapeDepthMs", 0.0015 },
                { "driftRateHz", 0.03 }, { "driftDepthMs", 0.8 },
                { "lfoShape", "sine" }, { "modulationJitter", 0.0 } });
        }

        ComponentSpec only (const char* keep) const
        {
            auto s = base();
            auto* p = &s.params;

            if (juce::String (keep) != "wow")     (*p)["wowDepthMs"] = 0.0;
            if (juce::String (keep) != "flutter") (*p)["flutterDepthMs"] = 0.0;
            if (juce::String (keep) != "scrape")  (*p)["scrapeDepthMs"] = 0.0;
            if (juce::String (keep) != "drift")   (*p)["driftDepthMs"] = 0.0;

            return s;
        }

        void runTest() override
        {
            SECTION ("wow swings the audio delay at wowRateHz by wowDepthMs")
            {
                Dut d { only ("wow"), gset ({ { "wowFlutter", 1.0 } }) };
                auto out = d.run (sine (200.0, (int) (kSr * 20.0), -20.0), 64);
                auto trace = delayTrace (out, 200.0);

                // 0.32 ms at 48 kHz == 15.36 samples
                const auto amp = seriesAmplitude (trace, 0.55, kSr / 480.0);
                const auto lo = *std::min_element (trace.begin(), trace.end());
                const auto hi = *std::max_element (trace.begin(), trace.end());


                expectWithinAbsoluteError (amp, 15.36, 1.5,
                                           "wow depth in samples: amp " + juce::String (amp, 2)
                                           + " range " + juce::String (lo, 1) + ".." + juce::String (hi, 1));
                expectWithinAbsoluteError (dominantHz (trace, kSr / 480.0, 0.05, 2.0, 0.005), 0.55, 0.03,
                                           "wow rate");
            }

            SECTION ("flutter swings at flutterRateHz by flutterDepthMs")
            {
                Dut d { only ("flutter"), gset ({ { "wowFlutter", 1.0 } }) };
                auto out = d.run (sine (400.0, (int) (kSr * 4.0), -20.0), 64);
                auto trace = delayTrace (out, 400.0);

                // 0.055 ms == 2.64 samples
                expectWithinAbsoluteError (seriesAmplitude (trace, 8.5, kSr / 480.0), 2.64, 0.5,
                                           "flutter depth in samples");
                expectWithinAbsoluteError (dominantHz (trace, kSr / 480.0, 4.0, 16.0, 0.02), 8.5, 0.3,
                                           "flutter rate");
            }

            SECTION ("drift is the slowest term at driftDepthMs peak")
            {
                Dut d { only ("drift"), gset ({ { "wowFlutter", 1.0 } }) };
                auto out = d.run (sine (200.0, (int) (kSr * 60.0), -20.0), 256);
                auto trace = delayTrace (out, 200.0, 1920);

                const auto lo = *std::min_element (trace.begin(), trace.end());
                const auto hi = *std::max_element (trace.begin(), trace.end());

                // 0.8 ms peak == 38.4 samples, so p2p ~= 76.8
                expectWithinAbsoluteError (hi - lo, 76.8, 12.0,
                                           "drift p2p " + juce::String (hi - lo, 1)
                                           + " (min " + juce::String (lo, 1)
                                           + " max " + juce::String (hi, 1) + ")");
            }

            SECTION ("the wowFlutter global scales capstan depths linearly")
            {
                Dut zero { only ("wow"), gset ({ { "wowFlutter", 0.0 } }) };
                Dut half { only ("wow"), gset ({ { "wowFlutter", 0.5 } }) };
                Dut full { only ("wow"), gset ({ { "wowFlutter", 1.0 } }) };

                const auto in = sine (200.0, (int) (kSr * 8.0), -20.0);
                const auto a = seriesAmplitude (delayTrace (zero.run (in), 200.0), 0.55, kSr / 480.0);
                const auto b = seriesAmplitude (delayTrace (half.run (in), 200.0), 0.55, kSr / 480.0);
                const auto c = seriesAmplitude (delayTrace (full.run (in), 200.0), 0.55, kSr / 480.0);

                expect (a < 0.05, "wowFlutter = 0 removes wow entirely");
                expectWithinAbsoluteError (b / c, 0.5, 0.08, "half the global is half the depth");
            }

            SECTION ("lfoShape changes the waveform: sine is clean, triangle is not")
            {
                auto tri = only ("wow");
                tri.params["lfoShape"] = "triangle";

                Dut sineDut { only ("wow") };
                Dut triDut { tri };

                const auto in = sine (200.0, (int) (kSr * 20.0), -20.0);
                auto s = delayTrace (sineDut.run (in), 200.0);
                auto t = delayTrace (triDut.run (in), 200.0);

                // Triangle H3 sits at -19.1 dB re H1; sine's 3rd is absent.
                const auto s3 = seriesAmplitude (s, 0.55 * 3.0, kSr / 480.0);
                const auto s1 = seriesAmplitude (s, 0.55, kSr / 480.0);
                const auto t3 = seriesAmplitude (t, 0.55 * 3.0, kSr / 480.0);
                const auto t1 = seriesAmplitude (t, 0.55, kSr / 480.0);

                expect (juce::Decibels::gainToDecibels (s3 / s1) < -30.0, "sine 3rd harmonic");
                expect (juce::Decibels::gainToDecibels (t3 / t1) > -23.0
                        && juce::Decibels::gainToDecibels (t3 / t1) < -15.0, "triangle 3rd harmonic");
            }

            SECTION ("modulationJitter is deterministic per machine model")
            {
                // Deviation from the source test: the JUCE build reseeded the
                // walk from the system RNG, so two instances differed. OPK's
                // determinism rule forbids that; the seed comes from the model
                // identity instead. Identical machines now agree, different
                // models still get different walks.
                auto jittered = only ("wow");
                jittered.params["modulationJitter"] = 0.12;

                auto jitteredOther = jittered;
                jitteredOther.id = "t-capstan-other";

                const auto full = gset ({ { "wowFlutter", 1.0 } });

                Dut a { only ("wow") };
                Dut b { only ("wow") };
                Dut j1 { jittered, full };
                Dut j2 { jittered, full };
                Dut j3 { jitteredOther, full };

                const auto in = sine (200.0, (int) (kSr * 4.0), -20.0);
                auto ta = delayTrace (a.run (in), 200.0);
                auto tb = delayTrace (b.run (in), 200.0);
                auto t1 = delayTrace (j1.run (in), 200.0);
                auto t2 = delayTrace (j2.run (in), 200.0);
                auto t3 = delayTrace (j3.run (in), 200.0);

                double detDiff = 0.0, jitDiff = 0.0, otherDiff = 0.0;

                for (size_t i = 0; i < ta.size(); ++i)
                {
                    detDiff = juce::jmax (detDiff, std::abs (ta[i] - tb[i]));
                    jitDiff = juce::jmax (jitDiff, std::abs (t1[i] - t2[i]));
                    otherDiff = juce::jmax (otherDiff, std::abs (t1[i] - t3[i]));
                }

                expect (detDiff < 1e-6, "jitter = 0 must be deterministic");
                expect (jitDiff < 1e-6, "identical machines must render identically");
                expect (otherDiff > 0.5, "a different model gets its own walk");
            }

            SECTION ("wowFlutter = 0 stops the mechanical jitter too")
            {
                // The transport's jitter is part of the time instability the
                // control governs: at zero the capstan has to be a fixed delay,
                // otherwise the machine keeps smearing a tone that the user
                // asked to leave alone.
                auto jittered = only ("wow");
                jittered.params["modulationJitter"] = 0.12;

                const auto still = gset ({ { "wowFlutter", 0.0 } });

                Dut a { jittered, still };
                Dut b { jittered, still };

                const auto in = sine (200.0, (int) (kSr * 4.0), -20.0);
                const auto outA = a.run (in, 64);
                const auto outB = b.run (in, 64);

                double diff = 0.0, deviation = 0.0;

                for (int i = 0; i < outA.getNumSamples(); ++i)
                    diff = juce::jmax (diff, (double) std::abs (outA.getSample (0, i)
                                                              - outB.getSample (0, i)));

                // A capstan that is not moving is a pure kBaseDelay-sample delay:
                // the output has to be the input shifted by exactly 48 samples.
                // Any jitter at all breaks that sample-for-sample.
                for (int i = 64; i < outA.getNumSamples(); ++i)
                    deviation = juce::jmax (deviation, (double) std::abs (outA.getSample (0, i)
                                                                      - in.getSample (0, i - 48)));

                expect (diff < 1e-6, "jitter must not fire at wowFlutter = 0");
                expect (deviation < 1.0e-5, "the capstan must be a fixed 48-sample delay at wowFlutter = 0 "
                                           "(max deviation " + juce::String (deviation, 6) + ")");
            }
        }
    };

    // ---- eraseHead --------------------------------------------------------

    class EraseHeadTests final : public MachineTest
    {
    public:
        EraseHeadTests() : MachineTest("TapeMachine/DSP/eraseHead") {}

        ComponentSpec base() const
        {
            return spec ("eraseHead", "t-erase", {
                { "eraseDepthDb", -58.0 }, { "eraseBleedDb", -72.0 },
                { "crosstalkHPHz", 350.0 }, { "crosstalkOrderDbPerOct", -6.0 },
                { "trackSpreadMs", 0.15 } });
        }

        void runTest() override
        {
            SECTION ("residual after erase is eraseDepthDb below the input")
            {
                Dut d { base() };
                expectWithinAbsoluteError (responseDb (d, 1000.0), -58.0, 0.5, "erase depth");
            }

            SECTION ("bleed reaches the other track at eraseBleedDb")
            {
                Dut d { base() };
                auto in = sine (1000.0, (int) kSr, -20.0, 2);
                in.clear (1, 0, in.getNumSamples());

                auto out = d.run (in, 64);
                const auto leak = toneDb (out.getReadPointer (1) + 4800, (int) kSr - 4800, 1000.0);

                expectWithinAbsoluteError (leak, -92.0, 2.0, "bleed level (-20 dB in, -72 dB leak)");
            }

            SECTION ("crosstalk = 0 mutes the bleed path")
            {
                Dut d { base(), gset ({ { "crosstalk", 0.0 } }) };
                auto in = sine (1000.0, (int) kSr, -20.0, 2);
                in.clear (1, 0, in.getNumSamples());

                auto out = d.run (in, 64);
                // -100 dB is the dB floor, so a fully muted path reads exactly -100.
                expect (toneDb (out.getReadPointer (1) + 4800, (int) kSr - 4800, 1000.0) <= -100.0,
                        "crosstalk = 0 must remove bleed");
            }

            SECTION ("bleed is high-passed at crosstalkHPHz at the declared slope")
            {
                Dut d { base() };
                // The bleed lives on channel 1; channel 0 is the erased main path.
                // A first-order high-pass only approaches 6 dB/octave well below
                // the corner, and is flat well above it. Comparing 175/700 Hz with
                // 350/1400 Hz cannot show that: both pairs straddle the transition
                // band, where the measured slope is about -3.3 dB either way.
                // The low probes need a loud input: at -20 dBFS a -72 dB bleed
                // one octave below the corner sits under the -100 dB floor.
                const auto lowSlope = responseDbCh (d, 43.75, 1, 6.0) - responseDbCh (d, 87.5, 1, 6.0);
                const auto highSlope = responseDbCh (d, 1400.0, 1) - responseDbCh (d, 2800.0, 1);

                expectWithinAbsoluteError (lowSlope, -5.8, 1.0, "crosstalk slope below the corner");
                expectWithinAbsoluteError (highSlope, -0.4, 1.0, "crosstalk flat above the corner");
            }

            SECTION ("bleed arrives trackSpreadMs later than the main track")
            {
                ComponentSpec s = base();
                s.params["trackSpreadMs"] = 0.5;

                Dut d { s };
                juce::AudioBuffer<float> in (2, 4096);
                in.clear();
                in.setSample (0, 512, 1.0f);

                auto out = d.run (in, 64);

                int mainPeak = 0, bleedPeak = 0;
                float mainVal = 0.0f, bleedVal = 0.0f;

                for (int i = 0; i < out.getNumSamples(); ++i)
                {
                    if (std::abs (out.getSample (0, i)) > mainVal) { mainVal = std::abs (out.getSample (0, i)); mainPeak = i; }
                    if (std::abs (out.getSample (1, i)) > bleedVal) { bleedVal = std::abs (out.getSample (1, i)); bleedPeak = i; }
                }

                // 0.5 ms at 48 kHz == 24 samples
                expectWithinAbsoluteError ((double) (bleedPeak - mainPeak), 24.0, 2.0, "track spread");
            }
        }
    };

    // ---- recordHead -------------------------------------------------------

    class RecordHeadTests final : public MachineTest
    {
    public:
        RecordHeadTests() : MachineTest("TapeMachine/DSP/recordHead") {}

        ComponentSpec base() const
        {
            return spec ("recordHead", "t-record", {
                { "gapMicrons", 4.0 }, { "biasRangeIps", nlohmann::json::array({ 0.35, 0.65 }) },
                { "recEqPreEmphasisHz", 3200.0 }, { "recEqGainDb", 0.0 },
                { "inductanceMh", 120.0 }, { "inductanceResonanceHz", 14000.0 },
                { "inductanceQ", 0.8 }, { "recordSaturationCurve", "asym-tanh" },
                { "recordDriveBias", 0.9 } });
        }

        void runTest() override
        {
            SECTION ("record pre-emphasis is the inverse of the NAB 50 us replay curve")
            {
                Dut d { base() };
                expectWithinAbsoluteError (responseDb (d, 1000.0), 0.0, 0.4, "1 kHz reference");
                // The standard curve is -9.96 dB at 10 kHz, so constant flux needs +9.96 dB.
                expectWithinAbsoluteError (responseDb (d, 10000.0), 9.96, 0.8, "10 kHz pre-emphasis");
                // Matched one-pole reciprocal: the digital curve is 3 dB shy of
                // the analog prototype at 20 kHz but exactly reciprocal to
                // ReplayEqComponent, so the record -> replay chain is flat.
                expectWithinAbsoluteError (responseDb (d, 20000.0), 13.3, 1.0, "20 kHz pre-emphasis");
            }

            SECTION ("recEqGainDb adds a per-head HF trim on top of the standard curve")
            {
                auto trim = base();
                trim.params["recEqGainDb"] = 6.0;

                Dut plain { base() };
                Dut lifted { trim };

                expectWithinAbsoluteError (responseDb (lifted, 6400.0) - responseDb (plain, 6400.0), 6.0, 0.9,
                                           "trim lift");
            }

            SECTION ("head inductance resonates at inductanceResonanceHz")
            {
                auto flatRes = base();
                flatRes.params["inductanceResonanceHz"] = 30000.0;

                Dut bumped { base() };
                Dut reference { flatRes };

                const auto liftAt14k = responseDb (bumped, 14000.0) - responseDb (reference, 14000.0);
                const auto liftAt7k = responseDb (bumped, 7000.0) - responseDb (reference, 7000.0);

                expect (liftAt14k > 0.8, "14 kHz lift (dB): " + juce::String (liftAt14k, 2));
                expect (liftAt14k > liftAt7k + 0.3, "lift peaks at the resonance, not at 7 kHz");
            }

            SECTION ("bias sweet spot minimises THD inside biasRangeIps")
            {
                const auto thdAt = [] (double bias)
                {
                    Dut d { spec ("recordHead", "t-record", {
                        { "recEqGainDb", 0.0 }, { "inductanceResonanceHz", 20000.0 },
                        { "recordSaturationCurve", "asym-tanh" } }),
                        gset ({ { "bias", bias }, { "drive", 0.8 } }) };

                    auto out = d.run (sine (1000.0, (int) kSr, 6.0), 128);
                    return thdPercent (out.getReadPointer (0) + 4800, (int) kSr - 4800, 1000.0);
                };

                const auto atSweet = thdAt (0.0);
                expect (atSweet < thdAt (-0.8), "THD rises below the sweet spot");
                expect (atSweet < thdAt (0.8), "THD rises above the sweet spot");
                expect (thdAt (0.8) - atSweet > 3.0, "detuned bias costs at least 3 points of THD");
            }

            SECTION ("the record stage's H2 falls with its residual asymmetry")
            {
                // Tape's even-order character is the B-H loop's asymmetry, which
                // TapeFormulaComponent applies. The record amplifier must not be
                // the stage that supplies it: 0.30 of static curvature here was
                // 1.5 % THD, and 0.08 still made the amplifier H2's main source.
                const auto harmonics = [] (double asym)
                {
                    Dut d { spec ("recordHead", "t-record", {
                        { "recEqGainDb", 0.0 }, { "inductanceResonanceHz", 20000.0 },
                        { "recordSaturationCurve", "asym-tanh" },
                        { "stageAsymmetry", asym } }) };

                    auto out = d.run (sine (1000.0, (int) kSr, -12.0), 128);
                    const auto* x = out.getReadPointer (0) + 4800;
                    const auto n = (int) kSr - 4800;
                    const auto h1 = toneDb (x, n, 1000.0);

                    return std::pair<double, double> { toneDb (x, n, 2000.0) - h1,
                                                       thdPercent (x, n, 1000.0) };
                };

                const auto legacy = harmonics (0.08);
                const auto current = harmonics (0.02);

                expect (current.first < legacy.first - 6.0,
                        "H2 " + juce::String (legacy.first, 1) + " -> "
                        + juce::String (current.first, 1) + " dBc");
                expect (current.second < legacy.second * 0.75,
                        "THD " + juce::String (legacy.second, 2) + " -> "
                        + juce::String (current.second, 2) + " %");
            }

            SECTION ("record stage stays near-linear at -12 dBFS")
            {
                Dut d { base() };
                auto out = d.run (sine (1000.0, (int) kSr, -12.0), 128);
                const auto thd = thdPercent (out.getReadPointer (0) + 4800, (int) kSr - 4800, 1000.0);

                // The record amplifier's own curvature must stay well under the
                // tape's saturation; a real machine is 0.1-0.5 % here.
                expect (thd < 0.6, "THD at -12 dBFS: " + juce::String (thd, 3) + " %");
            }

            SECTION ("recordDriveBias raises THD monotonically")
            {
                const auto thdFor = [] (double biasDrive)
                {
                    Dut d { spec ("recordHead", "t-record", {
                        { "recEqGainDb", 0.0 }, { "inductanceResonanceHz", 20000.0 },
                        { "recordDriveBias", biasDrive } }),
                        gset ({ { "drive", 0.9 } }) };

                    auto out = d.run (sine (1000.0, (int) kSr, 3.0), 128);
                    return thdPercent (out.getReadPointer (0) + 4800, (int) kSr - 4800, 1000.0);
                };

                expect (thdFor (0.3) < thdFor (0.6), "0.3 < 0.6");
                expect (thdFor (0.6) < thdFor (0.9), "0.6 < 0.9");
            }
        }
    };

    // ---- playHead ---------------------------------------------------------

    class PlayHeadTests final : public MachineTest
    {
    public:
        PlayHeadTests() : MachineTest("TapeMachine/DSP/playHead") {}

        /** Everything except gap loss switched off, so the response IS gap loss. */
        ComponentSpec onlyGapLoss (double gapMicrons = 3.5) const
        {
            return spec ("playHead", "t-play", {
                { "gapMicrons", gapMicrons }, { "gapLossScale", 1.0 },
                { "headBumpHz", 55.0 }, { "headBumpDb", 0.0 }, { "headBumpQ", 1.1 },
                { "inductanceMh", 90.0 }, { "inductanceResonanceHz", 200000.0 },
                { "inductanceQ", 0.9 }, { "hfFringingDb", 0.0 } });
        }

        /** Model pinned by this test set: |sinc(pi f d / v)| in dB. */
        static double gapLossDb (double hz, double gapMicrons, double ips)
        {
            const double v = ips * 0.0254;
            const double x = kPi * hz * gapMicrons * 1e-6 / v;
            return 20.0 * std::log10 (std::abs (std::sin (x) / x));
        }

        void runTest() override
        {
            SECTION ("gap loss matches sinc(pi f gap / v) at 15 ips")
            {
                Dut d { onlyGapLoss (3.5) };

                expectWithinAbsoluteError (responseDb (d, 5000.0), gapLossDb (5000.0, 3.5, 15.0), 0.15,
                                           "5 kHz gap loss");
                expectWithinAbsoluteError (responseDb (d, 15000.0), gapLossDb (15000.0, 3.5, 15.0), 0.15,
                                           "15 kHz gap loss");
                // 15 kHz at 15 ips must be about -0.28 dB, not -0.03.
                expectWithinAbsoluteError (responseDb (d, 15000.0), -0.28, 0.15, "pinned value");
            }

            SECTION ("doubling the gap doubles the loss in radians")
            {
                Dut d { onlyGapLoss (7.0) };
                expectWithinAbsoluteError (responseDb (d, 15000.0), gapLossDb (15000.0, 7.0, 15.0), 0.15,
                                           "7 um gap at 15 kHz");
            }

            SECTION ("halving tape speed moves the loss up an octave")
            {
                Dut d { onlyGapLoss (3.5), gset ({ { "tapeSpeed", 7.5 } }) };
                expectWithinAbsoluteError (responseDb (d, 15000.0), -1.11, 0.2, "15 kHz at 7.5 ips");
            }

            SECTION ("the fringing shelf costs hfFringingDb at 20 kHz")
            {
                ComponentSpec s = onlyGapLoss (0.01);   // gap loss ~0
                s.params["hfFringingDb"] = -0.5;

                Dut d { s };
                expectWithinAbsoluteError (responseDb (d, 20000.0), -0.5, 0.2, "fringing");
            }

            SECTION ("a shorter gap is never darker than a longer one")
            {
                const auto response = [this] (double gap, double hz)
                {
                    Dut d { spec ("playHead", "t-play", {
                        { "gapMicrons", gap }, { "gapLossScale", 1.0 },
                        { "headBumpHz", 55.0 }, { "headBumpDb", 0.0 }, { "headBumpQ", 1.1 },
                        { "inductanceResonanceHz", 22000.0 }, { "inductanceQ", 0.9 },
                        { "hfFringingDb", -0.5 } }) };
                    return responseDb (d, hz);
                };

                const auto narrow = response (2.54, 15000.0);
                const auto s80 = response (3.0, 15000.0);
                const auto mid = response (3.5, 15000.0);
                const auto wide = response (5.08, 15000.0);

                // The whole reason to cut a gap short is the top end it keeps.
                // Scaling the winding peak down with the gap measured the narrow
                // heads darker than the wide one, which is backwards.
                expect (narrow > wide + 0.4,
                        "2.54 um vs 5.08 um at 15 kHz: " + juce::String (narrow - wide, 2) + " dB");
                expect (narrow >= s80 && s80 >= mid && mid >= wide,
                        "15 kHz must fall as the gap grows");
            }

            SECTION ("a resonance above 0.45 fs is left out, not warped into the band")
            {
                const auto headAtRes = [this] (double res)
                {
                    Dut d { spec ("playHead", "t-play", {
                        { "gapMicrons", 5.08 }, { "gapLossScale", 1.0 },
                        { "headBumpHz", 55.0 }, { "headBumpDb", 0.0 }, { "headBumpQ", 1.1 },
                        { "inductanceResonanceHz", res }, { "inductanceQ", 0.9 },
                        { "hfFringingDb", 0.0 } }) };
                    return responseDb (d, 15000.0);
                };

                // 22 kHz is above 0.45*fs at 48 kHz, and an RBJ peak pinned that
                // close to Nyquist collapses to 0.1 dB at 15 kHz. It has to be
                // absent, not squeezed into the band.
                const auto lift = headAtRes (22000.0) - headAtRes (200000.0);
                expectWithinAbsoluteError (lift, 0.0, 0.05, "15 kHz lift from a 22 kHz spec");
            }

            SECTION ("the winding peak carries the gap loss back into the iron lift")
            {
                // A 5 kHz resonance fits under 0.45*fs, so the scaling is visible
                // here: the peak is 1.5 dB on the 5.08 um reference head plus
                // whatever that head's own gap loses at the resonance.
                const auto peakAt = [this] (double gap)
                {
                    Dut d { spec ("playHead", "t-play", {
                        { "gapMicrons", gap }, { "gapLossScale", 1.0 },
                        { "headBumpHz", 55.0 }, { "headBumpDb", 0.0 }, { "headBumpQ", 1.1 },
                        { "inductanceResonanceHz", 5000.0 }, { "inductanceQ", 0.9 },
                        { "hfFringingDb", 0.0 } }) };
                    return responseDb (d, 5000.0);
                };

                const auto narrow = peakAt (2.54);
                const auto reference = peakAt (5.08);
                const auto wide = peakAt (12.7);

                expectWithinAbsoluteError (reference, 1.44, 0.3, "5.08 um peak");
                expect (narrow > reference + 0.05 && reference > wide + 0.3,
                        "peak at 2.54 / 5.08 / 12.7 um: " + juce::String (narrow, 2) + " / "
                            + juce::String (reference, 2) + " / " + juce::String (wide, 2));
            }

            SECTION ("head bump peaks at headBumpHz by headBumpDb with Q shaping")
            {
                ComponentSpec s = spec ("playHead", "t-play", {
                    { "gapMicrons", 0.01 }, { "gapLossScale", 1.0 },
                    { "headBumpHz", 55.0 }, { "headBumpDb", 2.5 }, { "headBumpQ", 1.1 },
                    { "inductanceResonanceHz", 200000.0 }, { "hfFringingDb", 0.0 } });

                Dut d { s };

                expectWithinAbsoluteError (responseDb (d, 55.0), 2.5, 0.6, "bump peak");
                expect (std::abs (responseDb (d, 11.0)) < 1.0, "bump is gone by 11 Hz");

                // Q = 1.1 gives a 50 Hz bandwidth, so the skirt sits near
                // 55 +/- 25 Hz: 2..5 dB down from the peak at 32 Hz and 95 Hz.
                const auto lower = responseDb (d, 32.0);
                const auto upper = responseDb (d, 95.0);

                // A 2.5 dB boost at Q 1.1 is only about 0.5 dB down at +/-25 Hz:
                // the earlier 2..5 dB expectation was far outside what that Q
                // produces. The skirts must still sit clearly under the peak.
                expect (lower < 2.5 - 1.5 && lower > -1.0, "skirt below centre");
                expect (upper < 2.5 - 1.5 && upper > -1.0, "skirt above centre");
            }
        }
    };

    // ---- preampIn ---------------------------------------------------------

    class PreampInTests final : public MachineTest
    {
    public:
        PreampInTests() : MachineTest("TapeMachine/DSP/preampIn") {}

        ComponentSpec base (double colourDb = 0.0) const
        {
            return spec ("preampIn", "t-pin", {
                { "topology", "class-a-transformer" }, { "inputZOhm", 1200 },
                { "transformerLfHz", 18.0 }, { "transformerHfHz", 42000.0 },
                { "transformerColorDb", colourDb }, { "transformerDriveBias", 0.7 },
                { "gainDb", 0.0 }, { "thdPercent", 0.8 },
                { "saturationCurve", "tube-3-2" }, { "inputHeadroomDb", 18.0 } });
        }

        void runTest() override
        {
            SECTION ("gainDb is honoured exactly at 1 kHz")
            {
                Dut unity { base() };
                // 0.8 % THD at -18 dBFS is a 0.13 dB compression at -20 dBFS by
                // the saturated branch itself, so unity is only exact in the
                // small-signal limit. The tolerance admits that compression.
                expectWithinAbsoluteError (responseDb (unity, 1000.0), 0.0, 0.2, "unity");

                auto boosted = base();
                boosted.params["gainDb"] = 12.0;

                Dut d12 { boosted };
                expectWithinAbsoluteError (responseDb (d12, 1000.0), 12.0, 0.15, "+12 dB");
            }

            SECTION ("THD meets thdPercent at the inputHeadroomDb reference")
            {
                Dut d { base() };
                auto out = d.run (sine (1000.0, (int) kSr, -18.0), 128);
                const auto thd = thdPercent (out.getReadPointer (0) + 4800, (int) kSr - 4800, 1000.0);

                expect (thd > 0.55 && thd < 1.1, "0.8 % +/- 40 %: got " + juce::String (thd, 3) + " %");
            }

            SECTION ("transformer corners are -3 dB at LF and gentle at HF")
            {
                Dut d { base() };
                expectWithinAbsoluteError (responseDb (d, 18.0), -3.0, 1.0, "18 Hz corner");
                expectWithinAbsoluteError (responseDb (d, 20000.0), -0.89, 0.35, "20 kHz vs 42 kHz corner");
            }

            SECTION ("transformerColorDb adds that much even/odd harmonic weight")
            {
                Dut plain { base (0.0) };
                Dut coloured { base (1.5) };

                const auto in = sine (1000.0, (int) kSr, -12.0);
                auto a = plain.run (in, 128);
                auto b = coloured.run (in, 128);

                const auto ha = thdPercent (a.getReadPointer (0) + 4800, (int) kSr - 4800, 1000.0);
                const auto hb = thdPercent (b.getReadPointer (0) + 4800, (int) kSr - 4800, 1000.0);

                expect (hb > ha, "colour must add harmonics");
                expectWithinAbsoluteError (20.0 * std::log10 (hb / ha), 1.5, 0.8, "colour weight in dB");
            }

            SECTION ("THD rises steeply as the input approaches inputHeadroomDb")
            {
                Dut d { base() };
                const auto atRef = []
                {
                    Dut x { spec ("preampIn", "t-pin", {
                        { "transformerLfHz", 1.0 }, { "transformerHfHz", 42000.0 },
                        { "thdPercent", 0.8 }, { "gainDb", 0.0 } }) };
                    auto out = x.run (sine (1000.0, (int) kSr, -18.0), 128);
                    return thdPercent (out.getReadPointer (0) + 4800, (int) kSr - 4800, 1000.0);
                }();

                auto hot = d.run (sine (1000.0, (int) kSr, -3.0), 128);
                const auto atHot = thdPercent (hot.getReadPointer (0) + 4800, (int) kSr - 4800, 1000.0);

                expect (atHot > atRef * 2.5, "near-headroom THD must climb");
            }
        }
    };

    // ---- preampOut --------------------------------------------------------

    class PreampOutTests final : public MachineTest
    {
    public:
        PreampOutTests() : MachineTest("TapeMachine/DSP/preampOut") {}

        ComponentSpec base() const
        {
            return spec ("preampOut", "t-pout", {
                { "topology", "vari-mu" }, { "outputZOhm", 600 },
                { "transformerLfHz", 25.0 }, { "transformerHfHz", 35000.0 },
                { "transformerColorDb", 1.2 }, { "gainDb", 0.0 }, { "thdPercent", 1.2 },
                { "compressionRatio", 1.6 }, { "attackMs", 12.0 }, { "releaseMs", 220.0 },
                { "saturationCurve", "vari-mu" }, { "outputHeadroomDb", 22.0 } });
        }

        /** The same stage with its published distortion wound right down, so the
            compressor's ratio, attack and release are measured without the
            saturator adding its own level-dependent gain. */
        ComponentSpec baseClean() const
        {
            auto s = base();
            s.params["thdPercent"] = 0.1;
            s.params["transformerColorDb"] = 0.0;
            return s;
        }

        double steadyOut (double inDb)
        {
            Dut d { baseClean() };
            auto out = d.run (sine (1000.0, (int) (kSr * 1.5), inDb), 128);
            return rmsDb (out.getReadPointer (0) + (int) kSr, (int) (kSr * 0.5));
        }

        void runTest() override
        {
            SECTION ("above threshold the compressor ratio is compressionRatio")
            {
                const auto a = steadyOut (-16.0);
                const auto b = steadyOut (-6.0);

                // 10 dB of input at 1.6:1 -> 6.25 dB of output
                expectWithinAbsoluteError (b - a, 6.25, 0.7, "compressed slope");
            }

            SECTION ("below threshold the stage is linear")
            {
                const auto a = steadyOut (-30.0);
                const auto b = steadyOut (-20.0);
                expectWithinAbsoluteError (b - a, 10.0, 0.4, "linear slope");
            }

            SECTION ("attack reaches 63 % of the final gain reduction in attackMs")
            {
                // Adapted from the source test: there the audio path was not
                // delayed by a linear-phase oversampler, so 5 ms output windows
                // could see the attack directly. Here the output is delayed by
                // the oversampler's group delay, which mixes silence into the
                // first windows and makes the crossing land at t = 0. The gain
                // reduction is live DSP state, so probe it directly: same
                // intent, same 9..15 ms band.
                Dut d { baseClean() };
                const auto n = (int) (kSr * 0.5);
                juce::AudioBuffer<float> in (1, n);
                in.clear();

                for (int i = (int) (kSr * 0.1); i < n; ++i)
                    in.setSample (0, i, (float) (juce::Decibels::decibelsToGain (-6.0)
                                                  * std::sin (kTwoPi * 1000.0 * i / kSr)));

                auto series = probeSeries (d, "gainReductionDb", in, 64);
                const auto stepMs = 100.0;
                const auto settled = series.back();
                const auto target = settled * 0.63;

                double t = -1.0;

                for (size_t i = (size_t) (stepMs / msAt (1, 64)); i < series.size(); ++i)
                {
                    if (series[i] <= target)
                    {
                        t = msAt ((int) i, 64) - stepMs;
                        break;
                    }
                }

                // The source band (9..15 ms) was calibrated on the output
                // envelope, which includes ~3.7 ms of oversampler group delay.
                // The probe measures the detector itself, so the equivalent band
                // is the same intent without that delay.
                expect (t > 5.0 && t < 11.0, "63 % GR time (ms): " + juce::String (t, 2));
            }

            SECTION ("release recovers to 37 % of the reduction in releaseMs")
            {
                Dut d { baseClean() };
                const auto n = (int) (kSr * 1.2);
                juce::AudioBuffer<float> in (1, n);
                in.clear();

                // The level steps down at 400 ms instead of the signal stopping:
                // with a silent input there is nothing left for the release to
                // act on, so the gain reduction could never be heard recovering.
                for (int i = (int) (kSr * 0.1); i < n; ++i)
                {
                    const auto ampDb = i < (int) (kSr * 0.4) ? -6.0 : -26.0;
                    in.setSample (0, i, (float) (juce::Decibels::decibelsToGain (ampDb)
                                                  * std::sin (kTwoPi * 1000.0 * i / kSr)));
                }

                auto out = d.run (in, 64);
                auto env = envelopeDb (out, 480);   // 10 ms windows

                // Anchor on the trough of the envelope after the step: the window
                // that merely overlaps 400 ms is a mix of both levels and would
                // make the 63 % point trivially satisfied.
                size_t startIdx = 0;
                auto trough = 1e9;

                for (size_t i = 0; i < env.size(); ++i)
                    if (msAt ((int) i, 480) >= 400.0 && env[i] < trough)
                    {
                        trough = env[i];
                        startIdx = i;
                    }

                expect (trough < 0.0, "release window found");

                const auto atRelease = env[startIdx];
                const auto settled = env.back();              // quieter, uncompressed
                const auto target = atRelease + 0.63 * (settled - atRelease);
                double t = -1.0;

                for (size_t i = startIdx; i < env.size(); ++i)
                    if (env[i] >= target) { t = msAt ((int) i, 480) - msAt ((int) startIdx, 480); break; }

                expect (t > 165.0 && t < 275.0, "release time (ms): " + juce::String (t, 2));
            }

            SECTION ("vari-mu stage keeps thdPercent at the reference level")
            {
                Dut d { base() };
                auto out = d.run (sine (1000.0, (int) kSr, -18.0), 128);
                const auto thd = thdPercent (out.getReadPointer (0) + 4800, (int) kSr - 4800, 1000.0);

                expect (thd > 0.8 && thd < 1.7, "1.2 % +/- 40 %: got " + juce::String (thd, 3) + " %");
            }

            SECTION ("output transformer rolls off at transformerLfHz and transformerHfHz")
            {
                Dut d { base() };
                expectWithinAbsoluteError (responseDb (d, 25.0), -3.0, 1.0, "25 Hz corner");
                expectWithinAbsoluteError (responseDb (d, 20000.0), -1.23, 0.4, "20 kHz vs 35 kHz corner");
            }
        }
    };

    // ---- tapeFormula ------------------------------------------------------

    class TapeFormulaTests final : public MachineTest
    {
    public:
        TapeFormulaTests() : MachineTest("TapeMachine/DSP/tapeFormula") {}

        static nlohmann::json pick (double molDb, double noiseFloorDb, const char* colour,
                               double printThroughDb, double hfRolloffHz, double slope,
                               double thickness = 38.0, double sweetSpot = 0.0,
                               double mechSens = 0.8)
        {
            nlohmann::json o = nlohmann::json::object();
            o["biasSweetSpot"] = sweetSpot;
            o["biasSensitivity"] = 0.9;
            o["saturationModel"] = "jiles-atherton";
            o["saturationDrive"] = 1.0;
            o["molDb"] = molDb;
            o["headroomDb"] = molDb;
            o["noiseFloorDb"] = noiseFloorDb;
            o["noiseColor"] = colour;
            o["printThroughDb"] = printThroughDb;
            // The DSP derives the echo time from the caliper and the speed;
            // the stored value is the 15 ips reference (seven wraps).
            o["printThroughDelayMs"] = 1000.0 * juce::MathConstants<double>::twoPi * 7.0
                                                       * (thickness * 1.0e-6) / (15.0 * 0.0254);
            o["hfRolloffHz"] = hfRolloffHz;
            o["hfRolloffSlopeDbOct"] = slope;
            o["thicknessMicrons"] = thickness;
            o["mechanicalSensitivity"] = mechSens;
            return o;
        }

        static ComponentSpec make (nlohmann::json params)
        {
            ComponentSpec s;
            s.slot = "tapeFormula";
            s.id = "t-formula";
            s.params = params;
            return s;
        }

        void runTest() override
        {
            constexpr int kNoiseN = 480000;     // 10 s -> 0.1 Hz bins, independent probes

            SECTION ("noiseFloorDb is the wideband floor at noise = 1")
            {
                Dut d { make (pick (6.0, -68.0, "pink", -54.0, 16000.0, -3.0)),
                        gset ({ { "noise", 1.0 }, { "drive", 0.0 }, { "printThrough", 0.0 } }) };

                auto out = d.run (silence (kNoiseN));
                expectWithinAbsoluteError (rmsDb (out.getReadPointer (0), kNoiseN), -68.0, 2.0,
                                           "wideband noise floor");
            }

            SECTION ("noiseColor sets the spectral tilt over four octaves")
            {
                const auto tilt = [kNoiseN] (const char* colour)
                {
                    Dut d { make (pick (6.0, -68.0, colour, -54.0, 16000.0, -3.0)),
                            gset ({ { "noise", 1.0 }, { "drive", 0.0 }, { "printThrough", 0.0 } }) };

                    auto out = d.run (silence (kNoiseN));
                    const auto* x = out.getReadPointer (0);
                    // 96 probes: single-bin density estimates are exponentially
                    // distributed, so 24 of them leaves ~0.8 dB of scatter and the
                    // tilt assertion becomes a coin flip.
                    return noiseBandDb (x, kNoiseN, 4800.0, 0.1, 96)
                         - noiseBandDb (x, kNoiseN, 300.0, 0.1, 96);
                };

                // 300 Hz -> 4.8 kHz is four octaves.
                expectWithinAbsoluteError (tilt ("pink"), -12.0, 2.5, "pink is -3 dB/oct");
                expectWithinAbsoluteError (tilt ("white"), 0.0, 2.5, "white is flat");
                expectWithinAbsoluteError (tilt ("brown"), -24.0, 3.0, "brown is -6 dB/oct");
            }

            SECTION ("hfRolloffHz is -3 dB at the corner for a -3 dB/oct slope")
            {
                Dut d { make (pick (6.0, -68.0, "pink", -54.0, 16000.0, -3.0)),
                        gset ({ { "noise", 0.0 }, { "drive", 0.0 }, { "printThrough", 0.0 },
                                   { "headroom", 0.7 } }) };

                expectWithinAbsoluteError (responseDb (d, 1000.0), 0.0, 0.5, "1 kHz reference");
                expectWithinAbsoluteError (responseDb (d, 8000.0), 0.0, 0.5, "octave below corner");
                expectWithinAbsoluteError (responseDb (d, 16000.0), -3.0, 0.9, "at the corner");
            }

            SECTION ("MOL is the level where the fundamental compresses by 1 dB")
            {
                double crossing = -99.0;

                for (double inDb = -6.0; inDb <= 18.0; inDb += 1.0)
                {
                    Dut d { make (pick (6.0, -68.0, "pink", -54.0, 20000.0, -2.0)),
                            gset ({ { "noise", 0.0 }, { "printThrough", 0.0 },
                                       { "drive", 1.0 }, { "bias", 0.0 } }) };

                    auto out = d.run (sine (1000.0, 24000, inDb), 128);
                    const auto fundamental = toneDb (out.getReadPointer (0) + 4800, 24000 - 4800, 1000.0);

                    if (fundamental < inDb - 1.0) { crossing = fundamental; break; }
                }

                expectWithinAbsoluteError (crossing, 6.0, 1.5, "MOL at molDb = +6");
            }

            SECTION ("the headroom global moves MOL by 10 dB per unit")
            {
                const auto molAt = [] (double headroom)
                {
                    for (double inDb = -12.0; inDb <= 18.0; inDb += 0.5)
                    {
                        Dut d { make (pick (6.0, -68.0, "pink", -54.0, 20000.0, -2.0)),
                                gset ({ { "noise", 0.0 }, { "printThrough", 0.0 },
                                           { "drive", 1.0 }, { "headroom", headroom } }) };

                        auto out = d.run (sine (1000.0, 24000, inDb), 128);
                        const auto fundamental = toneDb (out.getReadPointer (0) + 4800, 24000 - 4800, 1000.0);

                        if (fundamental < inDb - 1.0)
                            return fundamental;
                    }

                    return -99.0;
                };

                // headroom 0.7 -> molDb, headroom 0.1 -> molDb - 6
                expectWithinAbsoluteError (molAt (0.1) - molAt (0.7), -6.0, 1.5, "headroom scaling");
            }

            SECTION ("printThrough echoes the input printThroughDelayMs later")
            {
                ComponentSpec s = make (pick (6.0, -68.0, "pink", -62.0, 20000.0, -2.0, 38.0));
                Dut d { s, gset ({ { "noise", 0.0 }, { "drive", 0.0 }, { "printThrough", 1.0 } }) };

                juce::AudioBuffer<float> in (1, 8192);
                in.clear();
                in.setSample (0, 512, 1.0f);

                auto out = d.run (in, 128);
                const auto* x = out.getReadPointer (0);

                int echoPeak = 0;
                float echoVal = 0.0f;
                const int from = 512 + 48;   // 1 ms guard
                const int to = juce::jmin (8191, 512 + 720);   // 15 ms

                for (int i = from; i < to; ++i)
                    if (std::abs (x[i]) > echoVal) { echoVal = std::abs (x[i]); echoPeak = i; }

                // 2*pi*7*38 um / (15 ips) = 4.39 ms = 210.6 samples at 48 kHz
                expectWithinAbsoluteError ((double) (echoPeak - 512), 210.6, 12.0, "echo delay");
                expectWithinAbsoluteError ((double) juce::Decibels::gainToDecibels (echoVal), -62.0, 3.5, "echo level");
            }

            SECTION ("printThrough = 0 removes the echo entirely")
            {
                ComponentSpec s = make (pick (6.0, -62.0, "pink", -62.0, 20000.0, -2.0));
                Dut d { s, gset ({ { "noise", 0.0 }, { "drive", 0.0 }, { "printThrough", 0.0 } }) };

                juce::AudioBuffer<float> in (1, 8192);
                in.clear();
                in.setSample (0, 512, 1.0f);

                auto out = d.run (in, 128);
                expect (rmsDb (out.getReadPointer (0) + 560, 7600) <= -100.0, "no echo");
            }

            SECTION ("bias sweet spot is where THD bottoms out")
            {
                const auto thdAt = [] (double bias)
                {
                    Dut d { make (pick (6.0, -68.0, "pink", -54.0, 20000.0, -2.0, 38.0, 0.15)),
                            gset ({ { "noise", 0.0 }, { "printThrough", 0.0 },
                                       { "drive", 0.8 }, { "bias", bias } }) };

                    auto out = d.run (sine (1000.0, 24000, 3.0), 128);
                    return thdPercent (out.getReadPointer (0) + 4800, 24000 - 4800, 1000.0);
                };

                expect (thdAt (0.15) < thdAt (-0.6), "sweet spot beats under-bias");
                expect (thdAt (0.15) < thdAt (0.9), "sweet spot beats over-bias");
            }

            SECTION ("hard saturation does not fold harmonics back into the band")
            {
                // A low MOL forces the oxide well into clipping, which is the
                // only regime where the fold-back is measurable at all.
                Dut d { make (pick (-12.0, -68.0, "pink", -54.0, 20000.0, -2.0)),
                        gset ({ { "noise", 0.0 }, { "printThrough", 0.0 },
                                   { "drive", 1.0 }, { "bias", 0.0 } }) };

                auto out = d.run (sine (9000.0, (int) kSr, 6.0), 128);
                const auto* x = out.getReadPointer (0) + 4800;
                const auto n = (int) kSr - 4800;

                const auto fundamental = toneDb (x, n, 9000.0);

                // A symmetric clip makes odd harmonics only, so the loud fold is
                // the 5th: 45 kHz folds to 3 kHz at 48 kHz, and 3 kHz is not a
                // harmonic of 9 kHz, so anything there is a folded product.
                const auto folded = toneDb (x, n, 3000.0);

                expect (folded < fundamental - 50.0,
                        "3 kHz fold-back at " + juce::String (folded - fundamental, 1) + " dBc");
            }

            SECTION ("mechanicalSensitivity reports the wow/flutter multiplier it applies")
            {
                const auto gainAt = [] (double mechSens, double wowFlutter)
                {
                    Dut d { make (pick (6.0, -68.0, "pink", -54.0, 20000.0, -2.0, 38.0, 0.0, mechSens)),
                            gset ({ { "wowFlutter", wowFlutter }, { "noise", 0.0 } }) };

                    juce::AudioBuffer<float> in (1, 4800);
                    in.clear();
                    juce::MidiBuffer midi;
                    d.comp->process (in, midi);
                    return probeValue (*d.comp, "mechanicalGain");
                };

                expectWithinAbsoluteError (gainAt (0.8, 0.5), 0.4, 1e-6, "0.8 * 0.5");
                expectWithinAbsoluteError (gainAt (0.8, 1.0), 0.8, 1e-6, "0.8 * 1.0");
            }
        }
    };

    // ---- meterBridge ------------------------------------------------------

    class MeterBridgeTests final : public MachineTest
    {
    public:
        MeterBridgeTests() : MachineTest("TapeMachine/DSP/meterBridge") {}

        ComponentSpec base (const char* type = "vu") const
        {
            return spec ("meterBridge", "t-meter", {
                { "type", type }, { "ballisticMs", 300.0 }, { "releaseMs", 1500.0 },
                { "scaleDb", nlohmann::json::array({ -20.0, 3.0 }) },
                { "targetLevel", -18.0 }, { "label", "VU" } });
        }

        /** Needle for a level that maps to 0 VU: (0 - (-20)) / (3 - (-20)). */
        static constexpr double kZeroVu = 20.0 / 23.0;

        void runTest() override
        {
            SECTION ("a -18 dBFS tone settles at the 0 VU needle position")
            {
                Dut d { base() };
                const auto n = (int) (kSr * 3.0);
                auto out = d.run (sine (1000.0, n, -18.0), 32);

                expectWithinAbsoluteError (probeValue (*d.comp, "vuNeedle"), kZeroVu, 0.02,
                                           "0 VU needle");
            }

            SECTION ("a level at the bottom of scaleDb reads zero")
            {
                Dut d { base() };
                auto out = d.run (sine (1000.0, (int) (kSr * 3.0), -38.0), 32);
                expectWithinAbsoluteError (probeValue (*d.comp, "vuNeedle"), 0.0, 0.03, "below scale");
            }

            SECTION ("VU ballistics reach 99 % of the reading in ballisticMs")
            {
                Dut d { base() };
                const auto n = (int) (kSr * 1.2);
                juce::AudioBuffer<float> in (1, n);
                in.clear();

                for (int i = 0; i < n; ++i)
                    in.setSample (0, i, (float) (juce::Decibels::decibelsToGain (-18.0)
                                                  * std::sin (kTwoPi * 1000.0 * i / kSr)));

                auto series = probeSeries (d, "vuNeedle", in, 32);
                size_t idx = 0;

                for (; idx < series.size(); ++idx)
                    if (series[idx] >= 0.99 * kZeroVu) break;

                const auto t = msAt ((int) idx, 32);

                expect (t > 240.0 && t < 360.0, "99 % rise time (ms): " + juce::String (t, 2));
                expect (*std::max_element (series.begin(), series.end()) < kZeroVu * 1.05,
                        "VU must not overshoot meaningfully");
            }

            SECTION ("needle falls to 10 % within releaseMs after the signal stops")
            {
                Dut d { base() };
                const auto n = (int) (kSr * 3.0);
                juce::AudioBuffer<float> in (1, n);
                in.clear();

                for (int i = 0; i < (int) (kSr * 0.5); ++i)
                    in.setSample (0, i, (float) (juce::Decibels::decibelsToGain (-18.0)
                                                  * std::sin (kTwoPi * 1000.0 * i / kSr)));

                auto series = probeSeries (d, "vuNeedle", in, 32);

                size_t idx = (size_t) (kSr * 0.5 / 32.0);
                for (; idx < series.size(); ++idx)
                    if (series[idx] <= 0.1 * kZeroVu) break;

                const auto t = msAt ((int) idx, 32) - 500.0;
                expect (t > 1125.0 && t < 1875.0, "fall time (ms): " + juce::String (t, 2));
            }

            SECTION ("a peak meter reads a sine 3 dB higher than the VU does")
            {
                Dut vu { base ("vu") };
                Dut peak { base ("peak") };

                const auto in = sine (1000.0, (int) (kSr * 2.0), -18.0);
                vu.run (in, 32);
                peak.run (in, 32);

                const auto vuNeedle = probeValue (*vu.comp, "vuNeedle");
                const auto peakNeedle = probeValue (*peak.comp, "vuNeedle");

                // +3.01 dB across a 23 dB scale is 0.131 of full scale.
                expectWithinAbsoluteError (peakNeedle - vuNeedle, 3.01 / 23.0, 0.04,
                                           "peak vs VU reading");
                expect (peakNeedle > 0.95, "peak meter pins for a 0 VU sine");
            }
        }
    };

    // ---- knobSet ----------------------------------------------------------

    class KnobSetTests final : public MachineTest
    {
    public:
        KnobSetTests() : MachineTest("TapeMachine/DSP/knobSet") {}

        void runTest() override
        {
            SECTION ("knobSet is a bit-exact bypass")
            {
                Dut a { spec ("knobSet", "t-knobs", { { "material", "bakelite-black" },
                                                      { "shape", "round-fluted" } }) };

                const auto in = sine (1000.0, 4800, -12.0);
                auto out = a.run (in, 128);

                float worst = 0.0f;

                for (int ch = 0; ch < in.getNumChannels(); ++ch)
                    for (int i = 0; i < in.getNumSamples(); ++i)
                        worst = juce::jmax (worst, std::abs (out.getSample (ch, i) - in.getSample (ch, i)));

                expectEquals (worst, 0.0f, "knobSet must not touch a single sample");
            }

            SECTION ("knobSet publishes no audio telemetry")
            {
                Dut a { spec ("knobSet", "t-knobs", { { "material", "bakelite-grey" },
                                                      { "shape", "round-smooth" } }) };

                juce::AudioBuffer<float> in (1, 512);
                in.clear();
                juce::MidiBuffer midi;
                a.comp->process (in, midi);

                expect (! a.comp->telemetry().has_value(), "cosmetic slot returns no probe");
            }

            SECTION ("identical audio for two different knob sets")
            {
                Dut a { spec ("knobSet", "k1", { { "material", "bakelite-black" }, { "shape", "fluted" } }) };
                Dut b { spec ("knobSet", "k2", { { "material", "brass" }, { "shape", "knurled" } }) };

                const auto in = sine (440.0, 2400, -6.0);
                auto outA = a.run (in, 128);
                auto outB = b.run (in, 128);

                expectEquals (outA.getSample (0, 1200), outB.getSample (0, 1200), "cosmetics never differ");
            }
        }
    };

    // ---- replayEq ---------------------------------------------------------

    class ReplayEqTests final : public MachineTest
    {
    public:
        ReplayEqTests() : MachineTest("TapeMachine/DSP/replayEq") {}

        static double responseDb (const nlohmann::json& g, double hz)
        {
            auto comp = makeReplayEq (g);

            if (comp == nullptr)
                return 0.0;

            comp->prepare (kSr, kBlock, 1);
            comp->reset();

            auto b = sine (hz, (int) (kSr * 2.0), -20.0);
            juce::MidiBuffer midi;

            for (int pos = 0; pos < b.getNumSamples(); pos += 64)
            {
                juce::AudioBuffer<float> view (b.getArrayOfWritePointers(), 1, pos,
                                               juce::jmin (64, b.getNumSamples() - pos));
                comp->process (view, midi);
            }

            return toneDb (b.getReadPointer (0) + (int) kSr, (int) kSr, hz) + 20.0;
        }

        void runTest() override
        {
            SECTION ("NAB 15 ips follows the 50 us reproduce curve")
            {
                const auto g = gset ({ { "eqStandard", "nab" }, { "tapeSpeed", 15 } });
                expectWithinAbsoluteError (responseDb (g, 1000.0), 0.0, 0.4, "1 kHz reference");
                expectWithinAbsoluteError (responseDb (g, 10000.0), -9.96, 0.7, "10 kHz");
                // The matched one-pole is ~3 dB flat of the analog prototype at
                // 20 kHz; the record head applies its exact reciprocal.
                expectWithinAbsoluteError (responseDb (g, 20000.0), -13.1, 1.0, "20 kHz");
            }

            SECTION ("each standard gets its own time constant")
            {
                expectWithinAbsoluteError (responseDb (gset ({ { "eqStandard", "iec" }, { "tapeSpeed", 15 } }), 10000.0),
                                           -7.5, 0.7, "IEC 15 ips");
                expectWithinAbsoluteError (responseDb (gset ({ { "eqStandard", "aes" }, { "tapeSpeed", 30 } }), 10000.0),
                                           -3.4, 0.7, "AES 30 ips");
            }

            SECTION ("slower NAB speeds de-emphasise more")
            {
                expectWithinAbsoluteError (responseDb (gset ({ { "eqStandard", "nab" }, { "tapeSpeed", 7.5 } }), 10000.0),
                                           -14.0, 1.0, "NAB 7.5 ips");
            }
        }
    };

    // ---- shared saturation curves -----------------------------------------

    /* The two bends in the chain, pinned once here instead of once per stage:
       dsp::asymTanh for the amplifier and dsp::tapeSaturate for the oxide are
       the same curve, one with the drive written as a gain and one as a
       ceiling. Their calibration decides every distortion figure in the
       benchmark, so it gets its own block. */
    /* The oversampler is the plugin's dominant CPU cost and its latency is
       reported to the host. These tests pin both the arithmetic that replaced
       the full zero-stuffed convolution and the group delay the host compensates
       for. */
    class OversamplerTests final : public MachineTest
    {
    public:
        OversamplerTests() : MachineTest("TapeMachine/DSP/oversampler") {}

        static int impulsePeak (dsp::Oversampler& os, int length)
        {
            std::vector<float> out ((size_t) length, 0.0f);
            const auto identity = [] (float s) { return s; };

            for (int i = 0; i < length; ++i)
                out[(size_t) i] = os.process (i == 0 ? 1.0f : 0.0f, identity);

            int peak = 0;

            for (int i = 1; i < length; ++i)
                if (std::abs (out[(size_t) i]) > std::abs (out[(size_t) peak]))
                    peak = i;

            return peak;
        }

        void runTest() override
        {
            SECTION ("2x impulse peak matches the reported 47-sample delay")
            {
                dsp::Oversampler os;
                os.prepare (2);
                os.reset();

                const auto peak = impulsePeak (os, 256);
                expectWithinAbsoluteError (peak, os.latencySamples(), 1,
                                           "peak " + juce::String (peak)
                                               + " vs reported " + juce::String (os.latencySamples()));
            }

            SECTION ("4x impulse peak matches the reported cascaded delay")
            {
                dsp::Oversampler os;
                os.prepare (4);
                os.reset();

                const auto peak = impulsePeak (os, 512);
                expectWithinAbsoluteError (peak, os.latencySamples(), 2,
                                           "peak " + juce::String (peak)
                                               + " vs reported " + juce::String (os.latencySamples()));
            }

            SECTION ("2x DC gain is unity")
            {
                dsp::Oversampler os;
                os.prepare (2);
                os.reset();

                const auto identity = [] (float s) { return s; };
                float last = 0.0f;

                for (int i = 0; i < 2000; ++i)
                    last = os.process (1.0f, identity);

                expectWithinAbsoluteError (last, 1.0f, 0.001f,
                                           "settled DC " + juce::String (last, 5));
            }
        }
    };

    class SaturationCurveTests final : public MachineTest
    {
    public:
        SaturationCurveTests() : MachineTest("TapeMachine/DSP/saturation") {}

        /** Fundamental amplitude of `f` driven by a unit sine: 100 cycles of
            1 kHz in 4800 samples, so the correlator is an exact bin. */
        static double fundamental (const std::function<double (double)>& f)
        {
            constexpr int n = 4800;
            double sum = 0.0;

            for (int i = 0; i < n; ++i)
            {
                const double ang = kTwoPi * 100.0 * (double) i / (double) n;
                sum += f (std::sin (ang)) * std::sin (ang);
            }

            return 2.0 * sum / (double) n;
        }

        void runTest() override
        {
            SECTION ("zero bias reproduces the symmetric curve exactly")
            {
                const double ceiling = 0.5;
                const double A = dsp::tanhCeiling (ceiling);

                for (double x = -1.0; x <= 1.0; x += 0.05)
                    expectWithinAbsoluteError ((double) dsp::tapeSaturate ((float) x, ceiling),
                                               A * std::tanh (x / A), 1.0e-6,
                                               "x = " + juce::String (x, 2));
            }

            SECTION ("the curve keeps a unity slope at the origin whatever the bias")
            {
                // The bias must reweight H2 and H3, not change the level the
                // stage passes; a gain step here would move every MOL figure.
                const double x = 1.0e-4;

                for (const double asym : { 0.0, 0.02, 0.08, 0.15 })
                {
                    const auto slope = ((double) dsp::tapeSaturate ((float) x, 0.5, asym)
                                        - (double) dsp::tapeSaturate ((float) -x, 0.5, asym)) / (2.0 * x);

                    expectWithinAbsoluteError (slope, 1.0, 2.0e-3,
                                               "bias " + juce::String (asym, 2));
                }
            }

            SECTION ("the fundamental still compresses by 1 dB at the ceiling")
            {
                const double ceiling = 0.5;

                for (const double asym : { 0.0, 0.08, 0.15 })
                {
                    const auto h1 = fundamental ([ceiling, asym] (double s)
                    {
                        return (double) dsp::tapeSaturate ((float) (s * ceiling), ceiling, asym);
                    });

                    // The 0.71269713 constant is solved for the symmetric curve;
                    // the oxide's bias moves the 1 dB point by under 0.1 dB.
                    expectWithinAbsoluteError (dsp::gainToDb (h1 / ceiling), -1.0, 0.1,
                                               "bias " + juce::String (asym, 2));
                }
            }

            SECTION ("tapeSaturate is asymTanh with the drive given as a ceiling")
            {
                const double ceiling = 0.35;

                for (const double asym : { 0.0, 0.05, 0.08, 0.15 })
                {
                    for (double x = -2.0; x <= 2.0; x += 0.1)
                        expectWithinAbsoluteError (
                            (double) dsp::tapeSaturate ((float) x, ceiling, asym),
                            (double) dsp::asymTanh ((float) x, 1.0 / dsp::tanhCeiling (ceiling), asym),
                            1.0e-6, "x = " + juce::String (x, 1) + ", bias " + juce::String (asym, 2));
                }
            }
        }
    };

    // ---- record -> tape chain ---------------------------------------------

    /* The two saturating stages in series, measured the way a machine plays:
       record head first, then the oxide. The oxide's B-H asymmetry is the
       chain's only even-order source, and H3 has to take over once the curve
       is driven. The per-level H2/H3 table lives in the benchmark, which
       generates it; these assertions pin the shape it has to keep. */
    class ChainHarmonicTests final : public MachineTest
    {
    public:
        ChainHarmonicTests() : MachineTest("TapeMachine/DSP/chain") {}

        struct Row
        {
            double h2 = 0.0, h3 = 0.0, thd = 0.0;
        };

        static Row measure (double levelDb, double tapeAsym)
        {
            auto params = TapeFormulaTests::pick (6.0, -68.0, "pink", -54.0, 20000.0, -2.0);
            params["saturationAsymmetry"] = tapeAsym;

            Dut record { spec ("recordHead", "t-record", {
                { "recEqGainDb", 0.0 }, { "inductanceResonanceHz", 20000.0 },
                { "recordSaturationCurve", "asym-tanh" },
                { "stageAsymmetry", 0.002 } }) };

            Dut tape { TapeFormulaTests::make (params),
                       gset ({ { "noise", 0.0 }, { "printThrough", 0.0 },
                                  { "drive", 0.65 }, { "bias", 0.0 } }) };

            auto out = tape.run (record.run (sine (1000.0, (int) kSr, levelDb), 128), 128);

            const auto* x = out.getReadPointer (0) + 4800;
            const auto n = (int) kSr - 4800;
            const auto h1 = toneDb (x, n, 1000.0);

            return { toneDb (x, n, 2000.0) - h1,
                     toneDb (x, n, 3000.0) - h1,
                     thdPercent (x, n, 1000.0) };
        }

        void runTest() override
        {
            const double levels[] = { -30.0, -24.0, -18.0, -12.0, -6.0, 0.0, 3.0 };
            constexpr int n = (int) (sizeof (levels) / sizeof (levels[0]));

            SECTION ("odd order dominates at every level, even order surfaces at MOL")
            {
                Row at[n] {};

                for (int i = 0; i < n; ++i)
                    at[i] = measure (levels[i], 0.006);

                // AC bias symmetrises the B-H loop, so a correctly biased tape is
                // third-harmonic dominant at line level, not a half-wave
                // rectifier. SM911 reads 0.10 % at reference level and its data
                // sheet defines MOL by H3 alone.
                expect (at[2].h3 - at[2].h2 > 6.0,
                        "H3 leads H2 at -18 dBFS by " + juce::String (at[2].h3 - at[2].h2, 1) + " dB");

                // A 1 kHz tone at line level on real tape sits around 0.1-0.5 %
                // THD; the old static curvature put 0.8 % here.
                expect (at[3].thd > 0.1 && at[3].thd < 0.5,
                        "THD at -12 dBFS: " + juce::String (at[3].thd, 3) + " %");

                // At full scale the curve is driven and reaches the 3 %-at-MOL
                // band, still with H3 above H2.
                expect (at[5].thd > 2.0, "THD at 0 dBFS: " + juce::String (at[5].thd, 2) + " %");
                expect (at[5].h3 > at[5].h2,
                        "H3 leads at 0 dBFS: " + juce::String (at[5].h3, 1)
                        + " dBc vs H2 " + juce::String (at[5].h2, 1) + " dBc");

                // Cubic, not quadratic: THD must climb ~2 dB per dB, which is
                // what 0.10 % at 0 VU and 3 % at +12.5 VU imply. Row.thd is in
                // percent, so the slope has to be taken in dB.
                const auto slope = 20.0 * std::log10 (at[4].thd / at[2].thd)
                                 / (levels[4] - levels[2]);
                expect (slope > 1.5 && slope < 2.6,
                        "THD slope at 1 kHz: " + juce::String (slope, 2) + " dB/dB"
                        + " (THD " + juce::String (at[2].thd, 3) + " % at -18, "
                        + juce::String (at[4].thd, 3) + " % at -6)");

                for (int i = 1; i < n; ++i)
                    expect (at[i].thd > at[i - 1].thd,
                            "THD must rise with level at " + juce::String (levels[i], 1) + " dBFS");
            }

            SECTION ("the oxide is the chain's only even-order source")
            {
                // The same chain with a symmetric curve falls back to the
                // record amplifier's residual, so the character really did move.
                const auto asymmetric = measure (-18.0, 0.08);
                const auto symmetric = measure (-18.0, 0.0);

                expect (asymmetric.h2 > symmetric.h2 + 10.0,
                        "oxide asymmetry buys " + juce::String (asymmetric.h2 - symmetric.h2, 1)
                        + " dB of H2 at -18 dBFS (" + juce::String (symmetric.h2, 1)
                        + " -> " + juce::String (asymmetric.h2, 1) + " dBc)");
            }
        }
    };

    
    
    
    
    
    
    
    
    
    
    
    
    
    
    
}

TEST_CASE("ChassisTests", "[tape]") {
    ChassisTests{}.runTest();
}

TEST_CASE("TransportTests", "[tape]") {
    TransportTests{}.runTest();
}

TEST_CASE("CapstanTests", "[tape]") {
    CapstanTests{}.runTest();
}

TEST_CASE("EraseHeadTests", "[tape]") {
    EraseHeadTests{}.runTest();
}

TEST_CASE("RecordHeadTests", "[tape]") {
    RecordHeadTests{}.runTest();
}

TEST_CASE("PlayHeadTests", "[tape]") {
    PlayHeadTests{}.runTest();
}

TEST_CASE("PreampInTests", "[tape]") {
    PreampInTests{}.runTest();
}

TEST_CASE("PreampOutTests", "[tape]") {
    PreampOutTests{}.runTest();
}

TEST_CASE("TapeFormulaTests", "[tape]") {
    TapeFormulaTests{}.runTest();
}

TEST_CASE("MeterBridgeTests", "[tape]") {
    MeterBridgeTests{}.runTest();
}

TEST_CASE("KnobSetTests", "[tape]") {
    KnobSetTests{}.runTest();
}

TEST_CASE("ReplayEqTests", "[tape]") {
    ReplayEqTests{}.runTest();
}

TEST_CASE("SaturationCurveTests", "[tape]") {
    SaturationCurveTests{}.runTest();
}

TEST_CASE("ChainHarmonicTests", "[tape]") {
    ChainHarmonicTests{}.runTest();
}

TEST_CASE("OversamplerTests", "[tape]") {
    OversamplerTests{}.runTest();
}
} // namespace tape::tests

// ===========================================================================
// OPK plugin-level tests: parameter surface, determinism, extremes, state,
// programs, latency alignment, neural engine and catalog contracts.
// ===========================================================================

namespace {

using CustomTape = opk::plugins::CustomStudioTapePlugin;

constexpr double kPluginSr = 48000.0;
constexpr int kPluginBlock = 512;

struct PluginRender {
    std::uint64_t hash = 1469598103934665603ull;
    bool finite = true;
    float peak = 0.0f;
    double energy = 0.0;
};

void hashFloat(std::uint64_t& hash, float value) {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    for (int i = 0; i < 4; ++i) {
        hash ^= (bits >> (8 * i)) & 0xFFu;
        hash *= 1099511628211ull;
    }
}

PluginRender renderPlugin(CustomTape& plugin, int blocks = 4, bool prepareFirst = true) {
    if (prepareFirst) plugin.prepare(opk::PrepareContext{kPluginSr, kPluginBlock});

    std::vector<float> left(kPluginBlock);
    std::vector<float> right(kPluginBlock);
    PluginRender result;

    for (int block = 0; block < blocks; ++block) {
        for (int i = 0; i < kPluginBlock; ++i) {
            const float t = static_cast<float>(block * kPluginBlock + i) / static_cast<float>(kPluginSr);
            left[static_cast<std::size_t>(i)] = 0.25f * std::sin(2.0f * 3.14159265358979f * 220.0f * t);
            right[static_cast<std::size_t>(i)] = 0.25f * std::sin(2.0f * 3.14159265358979f * 330.0f * t);
        }

        float* channels[2] = {left.data(), right.data()};
        opk::ProcessContext context;
        context.sampleRate = kPluginSr;
        context.maxBlockSize = kPluginBlock;
        plugin.process(context, opk::AudioBlock{channels, 2, kPluginBlock}, {});

        for (int i = 0; i < kPluginBlock; ++i) {
            for (const float sample : {left[static_cast<std::size_t>(i)], right[static_cast<std::size_t>(i)]}) {
                result.finite = result.finite && std::isfinite(sample);
                result.peak = std::max(result.peak, std::fabs(sample));
                result.energy += static_cast<double>(sample) * sample;
                hashFloat(result.hash, sample);
            }
        }
    }
    return result;
}

std::vector<float> renderImpulse(CustomTape& plugin, int length) {
    plugin.prepare(opk::PrepareContext{kPluginSr, kPluginBlock});

    std::vector<float> out(static_cast<std::size_t>(length), 0.0f);
    std::vector<float> right(static_cast<std::size_t>(length), 0.0f);
    out[0] = 1.0f;
    right[0] = 1.0f;

    for (int pos = 0; pos < length; pos += kPluginBlock) {
        const int n = std::min(kPluginBlock, length - pos);
        float* channels[2] = {out.data() + pos, right.data() + pos};
        opk::ProcessContext context;
        context.sampleRate = kPluginSr;
        context.maxBlockSize = kPluginBlock;
        plugin.process(context, opk::AudioBlock{channels, 2, n}, {});
    }
    return out;
}

int peakIndex(const std::vector<float>& x) {
    int peak = 0;
    for (int i = 1; i < static_cast<int>(x.size()); ++i)
        if (std::abs(x[static_cast<std::size_t>(i)]) > std::abs(x[static_cast<std::size_t>(peak)])) peak = i;
    return peak;
}

} // namespace

TEST_CASE("custom studio tape registers the full parameter surface", "[custom-studio-tape]") {
    CustomTape plugin;
    CHECK(plugin.params().size() == CustomTape::kNumParams);

    // Every slot choice covers exactly its catalogue list, in order.
    for (int slot = 0; slot < CustomTape::kNumSlots; ++slot) {
        const auto index = static_cast<opk::ParamIndex>(CustomTape::kChassis + slot);
        const auto ids = tape::componentIdsFor(CustomTape::slotName(slot));
        INFO("slot " << CustomTape::slotName(slot));
        CHECK(static_cast<int>(plugin.params().info(index).max) == static_cast<int>(ids.size()) - 1);
        CHECK(plugin.selectedComponentId(slot) == tape::defaultIdFor(CustomTape::slotName(slot)));
    }

    // The source APVTS ranges and defaults, exactly.
    struct Row { int param; float min, max, def; };
    const Row rows[] = {
        {CustomTape::kInputGainDb, -24.0f, 24.0f, 0.0f},
        {CustomTape::kOutputGainDb, -24.0f, 24.0f, 0.0f},
        {CustomTape::kBias, -1.0f, 1.0f, -0.15f},
        {CustomTape::kDrive, 0.0f, 1.0f, 0.65f},
        {CustomTape::kHeadroom, 0.0f, 1.0f, 0.7f},
        {CustomTape::kWowFlutter, 0.0f, 1.0f, 0.3f},
        {CustomTape::kNoise, 0.0f, 1.0f, 0.4f},
        {CustomTape::kCrosstalk, 0.0f, 1.0f, 0.2f},
        {CustomTape::kPrintThrough, 0.0f, 1.0f, 0.15f},
        {CustomTape::kDryWet, 0.0f, 1.0f, 1.0f},
        {CustomTape::kTapeSpeed, 0.0f, 3.0f, 2.0f},
        {CustomTape::kEqStandard, 0.0f, 3.0f, 0.0f},
        {CustomTape::kOversampling, 0.0f, 3.0f, 2.0f},
        {CustomTape::kRole, 0.0f, 2.0f, 0.0f},
        {CustomTape::kPerformance, 0.0f, 2.0f, 1.0f},
        {CustomTape::kSumTracks, 1.0f, 64.0f, 8.0f},
        {CustomTape::kGlue, 0.0f, 1.0f, 0.35f},
        {CustomTape::kThd, 0.0f, 1.0f, 0.2f},
        {CustomTape::kThdFlavor, 0.0f, 2.0f, 0.0f},
        {CustomTape::kAnalog, 0.0f, 1.0f, 0.4f},
        {CustomTape::kSumTrimDb, -12.0f, 12.0f, 0.0f},
        {CustomTape::kEngine, 0.0f, 1.0f, 0.0f},
        {CustomTape::kNeuralTape, 0.0f, 1.0f, 0.0f},
        {CustomTape::kBypass, 0.0f, 1.0f, 0.0f},
    };

    for (const auto& row : rows) {
        const auto& info = plugin.params().info(row.param);
        INFO("parameter " << info.id);
        CHECK(info.min == row.min);
        CHECK(info.max == row.max);
        CHECK(info.defaultValue == row.def);
    }
}

TEST_CASE("custom studio tape render is deterministic", "[custom-studio-tape]") {
    CustomTape a;
    CustomTape b;
    CHECK(renderPlugin(a).hash == renderPlugin(b).hash);
}

TEST_CASE("custom studio tape render is finite and audible", "[custom-studio-tape]") {
    CustomTape plugin;
    const PluginRender result = renderPlugin(plugin);
    CHECK(result.finite);
    CHECK(result.peak > 1.0e-4f);
    CHECK(result.peak < 32.0f);
}

TEST_CASE("custom studio tape processes mono blocks", "[custom-studio-tape]") {
    CustomTape plugin;
    plugin.prepare(opk::PrepareContext{kPluginSr, kPluginBlock});

    std::vector<float> mono(kPluginBlock, 0.1f);
    float* channels[1] = {mono.data()};
    opk::ProcessContext context;
    context.sampleRate = kPluginSr;
    context.maxBlockSize = kPluginBlock;
    plugin.process(context, opk::AudioBlock{channels, 1, kPluginBlock}, {});

    for (const float sample : mono) CHECK(std::isfinite(sample));
    CHECK(mono[0] != 0.1f); // the chain ran
}

TEST_CASE("custom studio tape extreme values stay finite", "[custom-studio-tape]") {
    for (int p = 0; p < CustomTape::kNumParams; ++p) {
        CustomTape plugin;
        plugin.paramChanged(p, plugin.params().info(p).max);
        const PluginRender result = renderPlugin(plugin, 2);
        INFO("parameter " << plugin.params().info(p).id);
        CHECK(result.finite);
        CHECK(result.peak < 100.0f);
    }
}

TEST_CASE("custom studio tape state round-trips", "[custom-studio-tape][state]") {
    CustomTape source;
    source.paramChanged(CustomTape::kDrive, 0.85f);
    source.paramChanged(CustomTape::kOutputGainDb, -6.0f);
    source.paramChanged(CustomTape::kTapeSpeed, 3.0f);
    source.paramChanged(CustomTape::kChassis, 4.0f);
    source.paramChanged(CustomTape::kEqStandard, 2.0f);
    source.setProgram(5);

    std::array<std::byte, 8192> buffer{};
    opk::StateWriter writer(buffer);
    source.saveState(writer);
    REQUIRE(writer.finalize());

    opk::StateReader reader(std::span<const std::byte>(buffer.data(), writer.bytesWritten()));
    REQUIRE(reader.ok());

    CustomTape destination;
    REQUIRE(destination.loadState(reader));

    for (int p = 0; p < CustomTape::kNumParams; ++p) {
        INFO("parameter " << destination.params().info(p).id);
        CHECK(destination.paramValue(p) == Catch::Approx(source.paramValue(p)));
    }
    CHECK(destination.currentProgram() == source.currentProgram());
}

TEST_CASE("custom studio tape exposes the catalog machines as programs", "[custom-studio-tape]") {
    CustomTape plugin;
    CHECK(plugin.numPrograms() == static_cast<int>(tape::machineData().machines().size()));
    CHECK(plugin.numPrograms() == 33);
    CHECK(plugin.programName(0) != nullptr);
    CHECK(plugin.programName(5) != nullptr);

    const std::string firstName = plugin.programName(5);
    std::array<float, CustomTape::kNumParams> before{};
    for (int p = 0; p < CustomTape::kNumParams; ++p) before[static_cast<std::size_t>(p)] = plugin.paramValue(p);

    plugin.setProgram(5);
    CHECK(plugin.currentProgram() == 5);
    CHECK(std::string(plugin.programName(5)) == firstName);

    bool changed = false;
    for (int p = 0; p < CustomTape::kNumParams; ++p)
        changed = changed || plugin.paramValue(p) != before[static_cast<std::size_t>(p)];
    CHECK(changed);
}

TEST_CASE("custom studio tape dry path is latency aligned", "[custom-studio-tape]") {
    CustomTape plugin;
    plugin.paramChanged(CustomTape::kDryWet, 0.0f);
    plugin.paramChanged(CustomTape::kOutputGainDb, 0.0f);
    plugin.paramChanged(CustomTape::kInputGainDb, 0.0f);
    plugin.paramChanged(CustomTape::kDrive, 0.0f);
    plugin.paramChanged(CustomTape::kNoise, 0.0f);
    plugin.paramChanged(CustomTape::kWowFlutter, 0.0f);
    plugin.paramChanged(CustomTape::kPrintThrough, 0.0f);
    plugin.paramChanged(CustomTape::kCrosstalk, 0.0f);
    plugin.paramChanged(CustomTape::kBias, 0.0f);

    const auto dry = renderImpulse(plugin, 4096);
    const int reported = plugin.latencySamples();

    CHECK(reported > 0);
    CHECK(std::abs(peakIndex(dry) - reported) <= 1);

    // 50 % mix must not leak an undelayed dry copy at sample 0.
    plugin.paramChanged(CustomTape::kDryWet, 0.5f);
    const auto mixed = renderImpulse(plugin, 4096);
    CHECK(std::abs(mixed[0]) < 0.01f);
    CHECK(std::abs(peakIndex(mixed) - reported) <= 2);

    // Bypass emits the delayed dry signal, not an early copy.
    plugin.paramChanged(CustomTape::kBypass, 1.0f);
    const auto bypassed = renderImpulse(plugin, 4096);
    CHECK(std::abs(peakIndex(bypassed) - reported) <= 1);
    CHECK(std::abs(bypassed[0]) < 0.01f);
}

TEST_CASE("neural capture engine renders both tapes at every rate", "[custom-studio-tape][neural]") {
    for (const double sampleRate : {44100.0, 48000.0, 96000.0}) {
        for (const int tapeIndex : {0, 1}) {
            auto component = tape::makeNeuralCapture(nlohmann::json{{"inputGainDb", 0.0}}, tapeIndex == 0 ? "maxell" : "scotch");
            REQUIRE(component != nullptr);
            component->prepare(sampleRate, 512, 2);
            component->reset();

            juce::AudioBuffer<float> buffer(2, 512);
            buffer.clear();
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < 512; ++i)
                    buffer.setSample(ch, i, 0.1f * std::sin(2.0f * 3.14159265f * 1000.0f
                                                           * (float) i / (float) sampleRate));

            juce::MidiBuffer midi;
            component->process(buffer, midi);

            bool finite = true;
            double energy = 0.0;
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < 512; ++i) {
                    const float v = buffer.getSample(ch, i);
                    finite = finite && std::isfinite(v);
                    energy += (double) v * v;
                }

            INFO("tape " << tapeIndex << " at " << sampleRate);
            CHECK(finite);
            CHECK(energy > 1.0e-9);
            CHECK(component->latencySamples() == 0);
            const auto probe = component->telemetry();
            REQUIRE(probe.has_value());
            CHECK(probe->get("loaded") == 1.0);
        }
    }
}

TEST_CASE("neural engine switches the modular chain out", "[custom-studio-tape][neural]") {
    CustomTape modular;
    renderPlugin(modular, 1);

    CustomTape neural;
    neural.paramChanged(CustomTape::kEngine, 1.0f);
    const PluginRender result = renderPlugin(neural, 1);

    CHECK(result.finite);
    CHECK(result.peak > 1.0e-4f);
    // Neural capture is zero-latency plus the capstan's fixed 48 samples.
    CHECK(neural.latencySamples() == 48);
}

TEST_CASE("structural changes rebuild the live chain", "[custom-studio-tape]") {
    CustomTape a;
    CustomTape b;
    a.prepare(opk::PrepareContext{kPluginSr, kPluginBlock});
    b.prepare(opk::PrepareContext{kPluginSr, kPluginBlock});

    const int latencyBefore = a.latencySamples();

    // Both machines run the same two blocks from the same state.
    renderPlugin(a, 2, false);
    renderPlugin(b, 2, false);

    // A different play head is a structural change: paramChanged rebuilds the
    // chain on this thread and the audio thread picks it up.
    a.paramChanged(CustomTape::kPlayHead, 3.0f);

    const PluginRender afterA = renderPlugin(a, 2, false);
    const PluginRender afterB = renderPlugin(b, 2, false);

    CHECK(latencyBefore > 48);
    CHECK(afterA.hash != afterB.hash);

    a.paramChanged(CustomTape::kEngine, 1.0f);
    CHECK(a.latencySamples() == 48);
}

TEST_CASE("catalog contract: tape formula data", "[custom-studio-tape][contract]") {
    const auto& data = tape::machineData();
    REQUIRE(data.formulas.contains("formulas"));
    const auto& formulas = data.formulas.at("formulas");

    CHECK(formulas.size() == 16);

    std::set<std::string> ids;
    std::set<std::string> aliases;

    for (const auto& formula : formulas) {
        const auto id = formula.value("id", std::string());
        const auto alias = formula.value("specAlias", std::string());
        INFO("formula " << id);
        CHECK(ids.insert(id).second);
        CHECK(aliases.insert(alias).second);

        for (const auto* key : {"id", "specAlias", "manufacturer", "model", "era",
                                "biasSweetSpot", "biasSensitivity", "saturationModel",
                                "saturationDrive", "molDb", "headroomDb", "noiseFloorDb",
                                "noiseColor", "printThroughDb", "printThroughDelayMs",
                                "hfRolloffHz", "hfRolloffSlopeDbOct", "hfResponseDb",
                                "thicknessMicrons", "mechanicalSensitivity"})
            CHECK(formula.contains(key));

        const auto thickness = formula.value("thicknessMicrons", 0.0);
        const auto delay = formula.value("printThroughDelayMs", 0.0);
        const auto expected = 1000.0 * juce::MathConstants<double>::twoPi * 7.0
                              * (thickness * 1.0e-6) / (15.0 * 0.0254);
        CHECK(std::abs(delay - expected) < 0.05);

        CHECK(formula.value("molDb", 0.0) == formula.value("headroomDb", 0.0));
        CHECK(formula.value("hfRolloffHz", 0.0) >= 8000.0);
        CHECK(formula.value("hfRolloffHz", 0.0) <= 24000.0);
        CHECK(formula.value("hfRolloffSlopeDbOct", 0.0) <= -2.0);
        CHECK(formula.value("hfRolloffSlopeDbOct", 0.0) >= -6.0);

        const auto colour = formula.value("noiseColor", std::string());
        CHECK((colour == "white" || colour == "pink" || colour == "brown"));
    }
}

TEST_CASE("catalog contract: slots and components", "[custom-studio-tape][contract]") {
    CHECK(tape::slots::all().size() == static_cast<std::size_t>(tape::slots::count));
    CHECK(tape::slots::all().size() == 11);
    CHECK(tape::slots::contains("playHead"));
    CHECK_FALSE(tape::slots::contains("tapeSpeed"));
    CHECK_FALSE(tape::slots::contains("eqStandard"));

    const auto& catalog = tape::machineData().catalog;
    int total = 0;
    for (const auto& slot : tape::slots::all()) {
        const auto ids = tape::componentIdsFor(slot);
        INFO("slot " << slot);
        CHECK(!ids.empty());
        if (slot != "tapeFormula") CHECK(ids.size() == catalog.at("components").at(slot).size());
        total += static_cast<int>(ids.size());
    }
    CHECK(total == 79); // 63 catalog components + 16 tape formulas

    // Every catalogue entry sits in a known slot and resolves to a spec with a
    // family default merged underneath its overrides.
    for (const auto& slot : tape::slots::all())
        for (const auto& id : tape::componentIdsFor(slot)) {
            const auto spec = tape::makeSpecFor(slot, id);
            INFO(slot << "/" << id);
            CHECK(spec.slot == slot);
            CHECK(!spec.params.is_null());
        }

    // The default machine's tape formula resolves to mtc-456's datasheet.
    const auto formula = tape::makeSpecFor("tapeFormula", "mtc-456");
    CHECK(formula.getS("noiseColor") == "pink");
    CHECK(formula.getD("molDb") == 6.0);
}

TEST_CASE("catalog contract: global helpers", "[custom-studio-tape][contract]") {
    CHECK(tape::indexOfSpeed(3.75) == 0);
    CHECK(tape::indexOfSpeed(7.5) == 1);
    CHECK(tape::indexOfSpeed(15.0) == 2);
    CHECK(tape::indexOfSpeed(30.0) == 3);
    CHECK(tape::eqStandardFromIndex(2) == "ccir");
    CHECK(tape::indexOfEqStandard("AES") == 3);
    CHECK(tape::indexOfEqStandard("bogus") == 0);
    CHECK(tape::oversamplingFactorFor(0) == 2);
    CHECK(tape::oversamplingFactorFor(2) == 8);
    CHECK(tape::oversamplingFactorFor(3) == 16);
}

// ===========================================================================
// Summing / master section and the performance budget.
// ===========================================================================

namespace {

constexpr double kSumSr = 48000.0;
constexpr int kSumBlock = 512;

nlohmann::json summingGlobals(double glue, double thd, int flavour, double analog,
                              double tracks = 8.0, double noise = 0.0) {
    nlohmann::json o = nlohmann::json::object();
    o["glue"] = glue;
    o["thd"] = thd;
    o["thdFlavor"] = flavour;
    o["analog"] = analog;
    o["sumTracks"] = tracks;
    o["sumTrimDb"] = 0.0;
    o["crosstalk"] = 0.2;
    o["noise"] = noise;
    o["oversampling"] = 2;
    o["lineOversampling"] = 2;
    return o;
}

std::vector<std::vector<float>> renderSumming(const nlohmann::json& globals,
                                              const std::vector<std::vector<float>>& input) {
    const int channels = static_cast<int>(input.size());
    const std::size_t length = input[0].size();

    auto component = tape::makeSummingMaster(globals);
    component->prepare(kSumSr, kSumBlock, channels);
    component->reset();

    std::vector<std::vector<float>> output(input.size(), std::vector<float>(length, 0.0f));
    juce::AudioBuffer<float> block(channels, kSumBlock);
    juce::MidiBuffer midi;

    for (std::size_t pos = 0; pos < length; pos += static_cast<std::size_t>(kSumBlock)) {
        const int n = static_cast<int>(
            juce::jmin(static_cast<std::size_t>(kSumBlock), length - pos));
        block.clear();

        for (int ch = 0; ch < channels; ++ch)
            std::copy(input[static_cast<std::size_t>(ch)].begin() + static_cast<std::ptrdiff_t>(pos),
                      input[static_cast<std::size_t>(ch)].begin() +
                          static_cast<std::ptrdiff_t>(pos + static_cast<std::size_t>(n)),
                      block.getWritePointer(ch));

        component->process(block, midi);

        for (int ch = 0; ch < channels; ++ch)
            std::copy(block.getReadPointer(ch), block.getReadPointer(ch) + n,
                      output[static_cast<std::size_t>(ch)].begin() +
                          static_cast<std::ptrdiff_t>(pos));
    }

    return output;
}

std::vector<float> sumSine(double hz, double amp, int n) {
    std::vector<float> x(static_cast<std::size_t>(n), 0.0f);

    for (int i = 0; i < n; ++i)
        x[static_cast<std::size_t>(i)] = static_cast<float>(
            amp * std::sin(juce::MathConstants<double>::twoPi * hz * i / kSumSr));

    return x;
}

std::vector<float> sumTail(const std::vector<float>& x, std::size_t skip = 4800) {
    if (x.size() <= skip) return {};
    return {x.begin() + static_cast<std::ptrdiff_t>(skip), x.end()};
}

double sumRms(const std::vector<float>& x) {
    double s = 0.0;
    for (auto v : x) s += static_cast<double>(v) * v;
    return std::sqrt(s / static_cast<double>(juce::jmax<std::size_t>(1, x.size())));
}

double sumPeak(const std::vector<float>& x) {
    double p = 0.0;
    for (auto v : x) p = std::max(p, std::abs(static_cast<double>(v)));
    return p;
}

double sumMag(const std::vector<float>& x, double hz) {
    double re = 0.0, im = 0.0;

    for (std::size_t n = 0; n < x.size(); ++n) {
        const auto phase = juce::MathConstants<double>::twoPi * hz *
                           static_cast<double>(n) / kSumSr;
        re += x[n] * std::cos(phase);
        im += x[n] * std::sin(phase);
    }

    return std::sqrt(re * re + im * im) /
           static_cast<double>(juce::jmax<std::size_t>(1, x.size()));
}

struct GateProbe {
    bool quietZero = false;
    double wakeEnergy = 0.0;
};

GateProbe probeGate(CustomTape& plugin) {
    plugin.prepare(opk::PrepareContext{kPluginSr, kPluginBlock});
    plugin.paramChanged(CustomTape::kRole, 1.0f);        // Channel
    plugin.paramChanged(CustomTape::kPerformance, 1.0f);  // Balanced

    std::vector<float> left(kPluginBlock), right(kPluginBlock);
    opk::ProcessContext context;
    context.sampleRate = kPluginSr;
    context.maxBlockSize = kPluginBlock;

    const auto run = [&](double amp) {
        for (int i = 0; i < kPluginBlock; ++i) {
            const auto t = static_cast<float>(i) / static_cast<float>(kPluginSr);
            left[static_cast<std::size_t>(i)] = static_cast<float>(
                amp * std::sin(juce::MathConstants<double>::twoPi * 440.0 * t));
            right[static_cast<std::size_t>(i)] = left[static_cast<std::size_t>(i)];
        }

        float* channels[2] = {left.data(), right.data()};
        plugin.process(context, opk::AudioBlock{channels, 2, kPluginBlock}, {});
    };

    for (int b = 0; b < 80; ++b) run(0.0);

    run(1.0e-7);
    GateProbe probe;
    probe.quietZero = true;

    for (int i = 0; i < kPluginBlock; ++i)
        probe.quietZero = probe.quietZero &&
                          left[static_cast<std::size_t>(i)] == 0.0f &&
                          right[static_cast<std::size_t>(i)] == 0.0f;

    run(0.2);

    for (int i = 0; i < kPluginBlock; ++i)
        probe.wakeEnergy += static_cast<double>(left[static_cast<std::size_t>(i)]) *
                            left[static_cast<std::size_t>(i)];

    return probe;
}

} // namespace

TEST_CASE("summing master is transparent at zero and reports the THD oversampler latency",
          "[custom-studio-tape][summing]") {
    auto component = tape::makeSummingMaster(summingGlobals(0, 0, 0, 0));
    component->prepare(kSumSr, kSumBlock, 2);

    tape::dsp::Oversampler reference;
    reference.prepare(2);
    CHECK(component->latencySamples() == reference.latencySamples());

    const auto input = sumSine(1000.0, 0.25, static_cast<int>(kSumSr));
    const auto output = renderSumming(summingGlobals(0, 0, 0, 0), {input, input});
    const auto gainDb = tape::dsp::gainToDb(sumRms(sumTail(output[0])) /
                                           juce::jmax(1.0e-9, sumRms(sumTail(input))));
    CHECK(std::abs(gainDb) < 0.5);
}

TEST_CASE("summing glue reduces peaks only when asked",
          "[custom-studio-tape][summing]") {
    const auto input = sumSine(220.0, 0.6, static_cast<int>(kSumSr));
    const auto clean = renderSumming(summingGlobals(0, 0, 0, 0), {input});
    const auto glued = renderSumming(summingGlobals(1, 0, 0, 0), {input});

    CHECK(sumPeak(sumTail(glued[0])) < sumPeak(sumTail(clean[0])) * 0.92);
    CHECK(sumRms(sumTail(glued[0])) < sumRms(sumTail(clean[0])) * 0.98);
}

TEST_CASE("summing THD adds harmonics and blocks DC",
          "[custom-studio-tape][summing]") {
    const auto input = sumSine(220.0, 0.25, static_cast<int>(kSumSr));
    const auto output = renderSumming(summingGlobals(0, 1, 1, 0), {input});

    const auto h1 = sumMag(output[0], 220.0);
    const auto h2 = sumMag(output[0], 440.0);
    const auto h3 = sumMag(output[0], 660.0);

    CHECK(h1 > 0.01);
    CHECK(h3 / juce::jmax(1.0e-12, h1) > 0.01);
    CHECK(h2 / juce::jmax(1.0e-12, h1) > 0.005);

    double mean = 0.0;
    const auto settled = sumTail(output[0]);
    for (auto v : settled) mean += static_cast<double>(v);
    mean /= static_cast<double>(juce::jmax<std::size_t>(1, settled.size()));
    CHECK(std::abs(mean) < 1.0e-4);
}

TEST_CASE("summing analog adds a floor and inter-channel bleed",
          "[custom-studio-tape][summing]") {
    const std::vector<float> silence(static_cast<std::size_t>(kSumSr), 0.0f);
    const auto floor = renderSumming(summingGlobals(0, 0, 0, 1, 8, 0.8), {silence});
    CHECK(sumRms(floor[0]) > 1.0e-6);

    const auto left = sumSine(440.0, 0.4, static_cast<int>(kSumSr));
    const std::vector<float> right(left.size(), 0.0f);
    const auto stereo = renderSumming(summingGlobals(0, 0, 0, 1, 8, 0.0), {left, right});

    CHECK(sumRms(stereo[1]) > 1.0e-6);
    CHECK(sumRms(stereo[1]) < sumRms(stereo[0]) * 0.1);
}

TEST_CASE("summing performance budget splits work between channel and master",
          "[custom-studio-tape][summing]") {
    using namespace tape::perf;

    const auto insert = makeBudget(Role::insert, Quality::balanced, 16);
    CHECK(insert.tapeFactor == 16);
    CHECK(insert.lineFactor == 2);
    CHECK(insert.includeTransport);
    CHECK(insert.includeCapstan);

    const auto channel = makeBudget(Role::channel, Quality::balanced, 16);
    CHECK(channel.tapeFactor == 4);
    CHECK(channel.lineFactor == 2);
    CHECK(!channel.includeTransport);
    CHECK(!channel.includeEraseHead);
    CHECK(!channel.includeCapstan);
    CHECK(!channel.includeMeterBridge);
    CHECK(!channel.includeChassis);
    CHECK(channel.silenceGate);

    CHECK(makeBudget(Role::channel, Quality::eco, 16).tapeFactor == 2);
    CHECK(makeBudget(Role::channel, Quality::high, 16).tapeFactor == 8);
    CHECK(!makeBudget(Role::channel, Quality::high, 16).silenceGate);

    const auto master = makeBudget(Role::master, Quality::balanced, 16);
    CHECK(master.tapeFactor == 16);
    CHECK(master.includeTransport);
    CHECK(master.includeCapstan);
}

TEST_CASE("summing roles change latency and the channel gate runs",
          "[custom-studio-tape][summing]") {
    CustomTape insert;
    insert.prepare(opk::PrepareContext{kPluginSr, kPluginBlock});
    const int insertLatency = insert.latencySamples();

    CustomTape channel;
    channel.prepare(opk::PrepareContext{kPluginSr, kPluginBlock});
    channel.paramChanged(CustomTape::kRole, 1.0f);
    CHECK(channel.latencySamples() < insertLatency);

    CustomTape master;
    master.prepare(opk::PrepareContext{kPluginSr, kPluginBlock});
    master.paramChanged(CustomTape::kRole, 2.0f);
    CHECK(master.latencySamples() > insertLatency);

    const auto probe = probeGate(channel);
    CHECK(probe.quietZero);
    CHECK(probe.wakeEnergy > 1.0e-6);
}
