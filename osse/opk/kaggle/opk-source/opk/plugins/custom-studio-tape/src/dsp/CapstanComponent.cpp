#include "Components.h"
#include "TapeDsp.h"

#include <cmath>
#include <vector>

namespace tape
{
namespace
{
    /* Resolved once at construction: comparing the spec's string against a
       literal inside the sample loop is both slower and a temporary the
       real-time-safety scanner flags, so the shape is an enum from here on. */
    enum class LfoShape { sine, triangle, random };

    LfoShape parseLfoShape (const std::string& name)
    {
        if (name == "triangle") return LfoShape::triangle;
        if (name == "smooth-random") return LfoShape::random;
        return LfoShape::sine;
    }

    /* Capstan: the timebase. A single fractional delay is modulated by four
       LFOs mapped to the IEC 60386 bands - drift (<0.5 Hz), wow (0.5-6 Hz),
       flutter (6-100 Hz) and scrape (>100 Hz) - plus an optional random walk.

       Depth in the spec is the peak delay deviation in milliseconds, quoted at
       wowFlutter = 1.0; the global scales all four terms linearly. */
    class CapstanComponent final : public TapeComponent
    {
    public:
        CapstanComponent (const ComponentSpec& spec, const nlohmann::json& globals)
            : wowHz (spec.getD ("wowRateHz", 0.55)), wowMs (spec.getD ("wowDepthMs", 0.3)),
              flutterHz (spec.getD ("flutterRateHz", 8.5)), flutterMs (spec.getD ("flutterDepthMs", 0.05)),
              scrapeHz (spec.getD ("scrapeRateHz", 62.0)), scrapeMs (spec.getD ("scrapeDepthMs", 0.0015)),
              driftHz (spec.getD ("driftRateHz", 0.03)), driftMs (spec.getD ("driftDepthMs", 0.8)),
              shape (parseLfoShape (spec.getS ("lfoShape", "sine"))),
              jitter (spec.getD ("modulationJitter", 0.0)),
              wowFlutter (globalValue (globals, "wowFlutter", 0.3))
        {
            // The source reseeded the walk from the system RNG so two live
            // machines never shared it. OPK requires byte-identical renders,
            // so the seed is derived from the machine identity instead: each
            // model keeps its own walk, and the same model renders the same.
            std::uint64_t seed = 1469598103934665603ull;
            for (const char c : spec.slot + "|" + spec.id + "|" + std::to_string (jitter))
            {
                seed ^= (unsigned char) c;
                seed *= 1099511628211ull;
            }
            jitterSeed = (juce::int64) seed;
        }

        /* The timebase delay line shifts the whole signal by its base delay. */
        int latencySamples() const override { return (int) kBaseDelay; }

        void prepare (double sampleRate, int blockSize, int numChannels) override
        {
            sr = sampleRate;
            samplesPerMs = sr / 1000.0;
            wowSmoother.prepare (sampleRate, blockSize);
            wowSmoother.reset (wowFlutter);
            // Two channels minimum so a mono prepare followed by a stereo block
            // never needs to grow the ring on the audio thread.
            ring.assign ((size_t) juce::jmax (2, numChannels),
                         std::vector<float> (kRingSize, 0.0f));

            reset();
        }

        void reset() override
        {
            wowPhase = 0.0;
            flutterPhase = 0.0;
            scrapePhase = 0.0;
            driftPhase = 0.0;
            jitterState = 0.0;
            randomState = 0.0;
            writeIndex = 0;

            // Deterministic: the walk's seed comes from the machine identity
            // (see the constructor), so offline renders are reproducible.
            rng.setSeed (jitter > 0.0 ? jitterSeed : (juce::int64) 0xca95a7);

            for (auto& channel : ring)
                std::fill (channel.begin(), channel.end(), 0.0f);
        }

        void setRuntimeGlobals (const RuntimeGlobals* globals) override { runtime = globals; }

        void process (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override
        {
            const int n = buffer.getNumSamples();
            const int channels = buffer.getNumChannels();
            const auto twoPi = juce::MathConstants<double>::twoPi;
            const auto wowNow = wowSmoother.next (
                runtime != nullptr ? (double) runtime->wowFlutter.load (std::memory_order_relaxed)
                                   : wowFlutter);

            // The ring is sized in prepare(); growing it here would allocate in
            // the callback, so the channel count is clamped instead.
            const int chCount = juce::jmin (channels, (int) ring.size());

            const double wowInc = twoPi * wowHz / sr;
            const double flutterInc = twoPi * flutterHz / sr;
            const double scrapeInc = twoPi * scrapeHz / sr;
            const double driftInc = twoPi * driftHz / sr;

            for (int i = 0; i < n; ++i)
            {
                if (jitter > 0.0)
                {
                    jitterState += (rng.nextDouble() * 2.0 - 1.0) * jitter * 0.03;
                    jitterState = juce::jlimit (-jitter * 60.0, jitter * 60.0, jitterState);
                }

                if (shape == LfoShape::random)
                {
                    randomState += (rng.nextDouble() * 2.0 - 1.0) * 0.0008;
                    randomState = juce::jlimit (-1.0, 1.0, randomState);
                }

                double delay = kBaseDelay;
                delay += wowNow * samplesPerMs * wowMs * wave (wowPhase);
                delay += wowNow * samplesPerMs * flutterMs * wave (flutterPhase);
                delay += wowNow * samplesPerMs * scrapeMs * wave (scrapePhase);
                delay += wowNow * samplesPerMs * driftMs * wave (driftPhase);

                // Mechanical jitter is part of the same time instability as wow
                // and flutter, so it follows the same control. Left unscaled it
                // kept the capstan moving at wowFlutter = 0, which made the
                // machine's residual non-harmonic energy impossible to switch
                // off without also disabling the modelled transport.
                delay += wowNow * jitterState;

                delay = juce::jlimit (1.0, (double) (kRingSize - 2), delay);
                lastDelay = delay;

                for (int ch = 0; ch < chCount; ++ch)
                {
                    auto& channel = ring[(size_t) ch];
                    channel[(size_t) writeIndex] = buffer.getSample (ch, i);

                    const double readPos = (double) writeIndex - delay;
                    const auto floorPos = std::floor (readPos);
                    const auto frac = (float) (readPos - floorPos);

                    // 4-point Catmull-Rom. Linear interpolation loses up to
                    // ~12 dB at 20 kHz at a half-sample delay, which would
                    // turn the capstan into an audible low-pass as wow and
                    // flutter sweep the fractional part.
                    const auto y0 = channel[(size_t) wrapIndex ((int) floorPos - 1)];
                    const auto y1 = channel[(size_t) wrapIndex ((int) floorPos)];
                    const auto y2 = channel[(size_t) wrapIndex ((int) floorPos + 1)];
                    const auto y3 = channel[(size_t) wrapIndex ((int) floorPos + 2)];

                    const auto a = -0.5f * y0 + 1.5f * y1 - 1.5f * y2 + 0.5f * y3;
                    const auto b = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
                    const auto c = -0.5f * y0 + 0.5f * y2;

                    const auto value = ((a * frac + b) * frac + c) * frac + y1;
                    buffer.setSample (ch, i, value);
                }

                writeIndex = wrapIndex (writeIndex + 1);

                wowPhase += wowInc;
                flutterPhase += flutterInc;
                scrapePhase += scrapeInc;
                driftPhase += driftInc;

                if (wowPhase > twoPi) wowPhase -= twoPi;
                if (flutterPhase > twoPi) flutterPhase -= twoPi;
                if (scrapePhase > twoPi) scrapePhase -= twoPi;
                if (driftPhase > twoPi) driftPhase -= twoPi;
            }
        }

        std::optional<Probe> telemetry() const override
        {
            Probe probe;
            probe.set ("wowDepthMs", wowMs * wowFlutter);
            probe.set ("flutterDepthMs", flutterMs * wowFlutter);
            probe.set ("driftMs", driftMs * wowFlutter);
            probe.set ("jitterSamples", jitterState);
            probe.set ("delaySamples", lastDelay);
            return probe;
        }

    private:
        static constexpr int kRingSize = 512;
        static constexpr double kBaseDelay = 48.0;

        int wrapIndex (int index) const
        {
            const int size = (int) ring.empty() ? kRingSize : (int) ring[0].size();

            while (index < 0)
                index += size;

            return index % size;
        }

        double wave (double phase) const
        {
            if (shape == LfoShape::triangle)
                return (2.0 / juce::MathConstants<double>::pi) * std::asin (std::sin (phase));

            if (shape == LfoShape::random)
                return randomState;

            return std::sin (phase);
        }

        double wowHz, wowMs, flutterHz, flutterMs, scrapeHz, scrapeMs, driftHz, driftMs;
        LfoShape shape;
        double jitter, wowFlutter;
        dsp::BlockSmoother wowSmoother;
        const RuntimeGlobals* runtime = nullptr;
        double sr = 48000.0, samplesPerMs = 48.0;
        double wowPhase = 0.0, flutterPhase = 0.0, scrapePhase = 0.0, driftPhase = 0.0;
        double jitterState = 0.0, randomState = 0.0, lastDelay = kBaseDelay;
        juce::int64 jitterSeed = 0xca95a7;
        int writeIndex = 0;
        std::vector<std::vector<float>> ring;
        juce::Random rng;
    };
} // namespace

std::unique_ptr<TapeComponent> makeCapstan (const ComponentSpec& spec, const nlohmann::json& globals)
{
    return std::make_unique<CapstanComponent> (spec, globals);
}
} // namespace tape
