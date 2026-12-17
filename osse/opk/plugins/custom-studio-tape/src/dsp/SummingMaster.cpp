#include "Components.h"
#include "TapeDsp.h"

#include <atomic>
#include <cmath>
#include <vector>

namespace tape
{
namespace
{
    /* ---------------------------------------------------------------------
       Glue compressor

       A stereo-linked, feed-forward bus compressor with a sidechain high-pass
       so bass does not pump the whole mix. It is deliberately slow (10 ms
       attack) and its release gets longer the deeper it is working, which is
       the program-dependent behaviour that reads as "glue" rather than
       "squash". No look-ahead: the summing master must not add latency.
       --------------------------------------------------------------------- */
    class GlueCompressor
    {
    public:
        void prepare (double sampleRate, int blockSize, int numChannels)
        {
            sr = sampleRate;
            channels = juce::jmax (1, numChannels);

            hpf.assign ((size_t) channels, {});
            for (auto& h : hpf)
                h.setCutoff (140.0, sr);

            attackCoef = 1.0 - std::exp (-1.0 / (0.010 * sr));
            releaseFastCoef = 1.0 - std::exp (-1.0 / (0.120 * sr));
            releaseSlowCoef = 1.0 - std::exp (-1.0 / (1.100 * sr));
            grSmoothCoef = 1.0 - std::exp (-1.0 / (0.006 * sr));

            amountSmoother.prepare (sr, blockSize, 0.04);
            makeupSmoother.prepare (sr, blockSize, 0.04);
            reset();
        }

        void reset()
        {
            for (auto& h : hpf)
                h.reset();

            envelope = 0.0;
            lastTargetGrDb = 0.0f;
            smoothedGrDb = 0.0f;
            amountSmoother.reset (0.0);
            makeupSmoother.reset (1.0);
            gainReductionDb.store (0.0f, std::memory_order_relaxed);
        }

        void process (juce::AudioBuffer<float>& buffer, float amount)
        {
            const auto amt = juce::jlimit (0.0f, 1.0f,
                                          (float) amountSmoother.next ((double) amount));
            const auto ratio = 1.0f + 3.0f * amt;
            const auto oneMinusInvRatio = 1.0f - 1.0f / ratio;
            const auto makeup = (float) dsp::dbToGain ((double) (oneMinusInvRatio * 5.0f * amt));
            const auto makeupNow = (float) makeupSmoother.next ((double) makeup);

            constexpr float thresholdDb = -15.0f;
            constexpr float kneeDb = 8.0f;

            const int n = buffer.getNumSamples();
            const int chs = juce::jmin (buffer.getNumChannels(), channels);

            for (int i = 0; i < n; ++i)
            {
                float detector = 0.0f;

                for (int ch = 0; ch < chs; ++ch)
                {
                    const auto sc = hpf[(size_t) ch].process (buffer.getSample (ch, i));
                    detector = juce::jmax (detector, std::abs (sc));
                }

                const auto release = releaseCoef (lastTargetGrDb);
                const auto envCoef = detector > envelope ? attackCoef : release;
                envelope += envCoef * ((double) detector - envelope);

                const auto envDb = (float) dsp::gainToDb (envelope);
                const auto over = envDb - thresholdDb;
                float targetDb = 0.0f;

                if (over >= kneeDb * 0.5f)
                {
                    targetDb = -over * oneMinusInvRatio;
                }
                else if (over > -kneeDb * 0.5f)
                {
                    const auto x = over + kneeDb * 0.5f;
                    targetDb = -(x * x) / (2.0f * kneeDb) * oneMinusInvRatio;
                }

                lastTargetGrDb = targetDb;

                const auto smooth = targetDb < smoothedGrDb ? attackCoef : grSmoothCoef;
                smoothedGrDb += (float) smooth * (targetDb - smoothedGrDb);

                const auto gain = (float) dsp::dbToGain ((double) smoothedGrDb) * makeupNow;

                for (int ch = 0; ch < chs; ++ch)
                    buffer.setSample (ch, i, buffer.getSample (ch, i) * gain);
            }

            gainReductionDb.store (juce::jmax (0.0f, -smoothedGrDb), std::memory_order_relaxed);
        }

        float gainReduction() const
        {
            return gainReductionDb.load (std::memory_order_relaxed);
        }

    private:
        double releaseCoef (float targetGrDb) const
        {
            const auto depth = (double) juce::jlimit (0.0f, 1.0f, -targetGrDb / 6.0f);
            return releaseFastCoef + (releaseSlowCoef - releaseFastCoef) * depth;
        }

        double sr = 48000.0;
        int channels = 2;
        std::vector<dsp::OnePoleHP> hpf;
        dsp::BlockSmoother amountSmoother, makeupSmoother;

        double attackCoef = 0.01, releaseFastCoef = 0.001, releaseSlowCoef = 0.0001;
        double grSmoothCoef = 0.002;
        double envelope = 0.0;
        float lastTargetGrDb = 0.0f;
        float smoothedGrDb = 0.0f;

        std::atomic<float> gainReductionDb { 0.0f };
    };

    /* ---------------------------------------------------------------------
       Calibrated THD

       Two anti-aliased asymmetric tanh stages' worth of character in one:
       `drive` sets how hard the curve bends and `asym` weights even vs odd
       order. The flavours only choose that pair; the amount scales it. The
       ADAA form is used so no oversampler (and no extra latency) is needed.
       --------------------------------------------------------------------- */
    /* ---------------------------------------------------------------------
       Calibrated THD

       Two anti-aliased asymmetric tanh stages' worth of character in one:
       `drive` sets how hard the curve bends and `asym` weights even vs odd
       order. The flavours only choose that pair; the amount scales it. ADAA
       alone still leaves audible fold-back on a 9 kHz tone at full drive, so
       the stage runs at 2x through the shared half-band oversampler. That adds
       its ~95 samples to the master latency, which the host compensates.
       --------------------------------------------------------------------- */
    class ThdGenerator
    {
    public:
        void prepare (double sampleRate, int blockSize, int numChannels)
        {
            sr = sampleRate;

            const auto n = (size_t) juce::jmax (1, numChannels);
            saturators.assign (n, {});
            dcBlockers.assign (n, {});
            oversamplers.assign (n, {});

            for (auto& o : oversamplers)
                o.prepare (2);

            latency = oversamplers.front().latencySamples();

            // Reference delay for the THD meter: the oversampled path is
            // delayed by `latency`, so the error must compare against a
            // delayed input, not the current sample.
            const auto ring = (size_t) juce::jmax (1, latency + juce::jmax (1, blockSize) + 1);
            references.assign (n, std::vector<float> (ring, 0.0f));

            for (auto& h : dcBlockers)
                h.setCutoff (12.0, sr);

            reset();
        }

        void reset()
        {
            for (auto& s : saturators)
                s.reset();

            for (auto& h : dcBlockers)
                h.reset();

            for (auto& o : oversamplers)
                o.reset();

            for (auto& r : references)
                std::fill (r.begin(), r.end(), 0.0f);

            referencePos = 0;
            thdPercent.store (0.0f, std::memory_order_relaxed);
        }

        int latencySamples() const { return latency; }

        void process (juce::AudioBuffer<float>& buffer, float amount, int flavour)
        {
            const auto amt = juce::jlimit (0.0f, 1.0f, amount);

            float drive = 1.0f;
            float asym = 0.0f;

            switch (flavour)
            {
                case 1: // triode: strong even-order curvature
                    drive = 2.8f * amt;
                    asym = 0.22f * amt;
                    break;

                case 2: // transformer: odd-dominant, harder knee
                    drive = 4.0f * amt;
                    asym = 0.05f * amt;
                    break;

                default: // tape head / oxide
                    drive = 3.2f * amt;
                    asym = 0.10f * amt;
                    break;
            }

            const int n = buffer.getNumSamples();
            const int channels = juce::jmin (buffer.getNumChannels(), (int) saturators.size());
            const int ringSize = references.empty() ? 1 : (int) references.front().size();

            double errorSum = 0.0;
            double inputSum = 0.0;

            for (int ch = 0; ch < channels; ++ch)
            {
                auto* x = buffer.getWritePointer (ch);
                auto& sat = saturators[(size_t) ch];
                auto& dc = dcBlockers[(size_t) ch];
                auto& os = oversamplers[(size_t) ch];
                auto& ref = references[(size_t) ch];
                auto pos = referencePos;

                for (int i = 0; i < n; ++i)
                {
                    const auto in = x[i];
                    const auto reference = ref[(size_t) pos];
                    ref[(size_t) pos] = in;
                    pos = pos + 1 == ringSize ? 0 : pos + 1;

                    auto out = os.process (in, [&sat, drive, asym] (float s)
                    {
                        return sat.process (s, drive, asym);
                    });
                    out = dc.process (out);
                    x[i] = out;

                    const auto e = (double) out - (double) reference;
                    errorSum += e * e;
                    inputSum += (double) reference * (double) reference;
                }
            }

            referencePos = (referencePos + n) % ringSize;

            const auto measured = (float) (std::sqrt (errorSum / juce::jmax (1.0e-12, inputSum)) * 100.0);
            const auto previous = thdPercent.load (std::memory_order_relaxed);
            thdPercent.store (previous + 0.2f * (measured - previous), std::memory_order_relaxed);
        }

        float thd() const
        {
            return thdPercent.load (std::memory_order_relaxed);
        }

    private:
        double sr = 48000.0;
        int latency = 0;
        int referencePos = 0;
        std::vector<dsp::AsymTanhADAA1> saturators;
        std::vector<dsp::OnePoleHP> dcBlockers;
        std::vector<dsp::Oversampler> oversamplers;
        std::vector<std::vector<float>> references;
        std::atomic<float> thdPercent { 0.0f };
    };

    /* ---------------------------------------------------------------------
       Analog circuitry

       Input and output transformer band-limits with a little core
       nonlinearity, plus the things a real summing bus adds for free:
       inter-channel bleed, a mains hum component and an electronics noise
       floor. Everything scales with the Analog control.
       --------------------------------------------------------------------- */
    class AnalogStage
    {
    public:
        void prepare (double sampleRate, int, int numChannels)
        {
            sr = sampleRate;

            const auto n = (size_t) juce::jmax (1, numChannels);
            channels.assign (n, {});

            const auto hfReference = juce::jmin (20000.0, sr * 0.42);

            for (auto& c : channels)
            {
                c.inHp.setCutoff (16.0, sr);
                c.outHp.setCutoff (9.0, sr);
                c.inLp.setCoefficient (dsp::onePoleLowpassCoefficient (34000.0, sr, hfReference));
                c.outLp.setCoefficient (dsp::onePoleLowpassCoefficient (26000.0, sr, hfReference));
            }

            noise.seed (0x51a7c0de);
            reset();
        }

        void reset()
        {
            for (auto& c : channels)
            {
                c.inHp.reset();
                c.outHp.reset();
                c.inLp.reset();
                c.outLp.reset();
                c.inSat.reset();
                c.outSat.reset();
            }

            noise.reset();
            humPhase = 0.0;
            analogDrive.store (0.0f, std::memory_order_relaxed);
        }

        void processInput (juce::AudioBuffer<float>& buffer, float amount)
        {
            const auto amt = juce::jlimit (0.0f, 1.0f, amount);
            const int n = buffer.getNumSamples();
            const int chs = juce::jmin (buffer.getNumChannels(), (int) channels.size());

            const auto drive = amt * 1.45f;
            const auto asym = amt * 0.05f;

            for (int ch = 0; ch < chs; ++ch)
            {
                auto* x = buffer.getWritePointer (ch);
                auto& c = channels[(size_t) ch];

                for (int i = 0; i < n; ++i)
                {
                    auto v = c.inHp.process (x[i]);
                    v = c.inLp.process (v);
                    v = c.inSat.process (v, drive, asym);
                    x[i] = v;
                }
            }
        }

        void processOutput (juce::AudioBuffer<float>& buffer, float amount,
                            float crosstalk, float noiseAmount, float density)
        {
            const auto amt = juce::jlimit (0.0f, 1.0f, amount);
            const int n = buffer.getNumSamples();
            const int chs = juce::jmin (buffer.getNumChannels(), (int) channels.size());

            const auto drive = amt * 1.6f;
            const auto asym = amt * 0.03f;

            for (int ch = 0; ch < chs; ++ch)
            {
                auto* x = buffer.getWritePointer (ch);
                auto& c = channels[(size_t) ch];

                for (int i = 0; i < n; ++i)
                {
                    auto v = c.outSat.process (x[i], drive, asym);
                    v = c.outHp.process (v);
                    v = c.outLp.process (v);
                    x[i] = v;
                }
            }

            // Inter-channel bleed. More tracks on one machine means more of it.
            if (chs >= 2)
            {
                const auto bleed = (0.0008f + crosstalk * 0.004f) * density;
                auto* l = buffer.getWritePointer (0);
                auto* r = buffer.getWritePointer (1);

                for (int i = 0; i < n; ++i)
                {
                    const auto lv = l[i];
                    const auto rv = r[i];
                    l[i] = lv + bleed * rv;
                    r[i] = rv + bleed * lv;
                }
            }

            // Mains hum and the electronics noise floor. Hiss accumulates with
            // the number of tracks on the machine; hum is structural.
            const auto humGain = 1.8e-5 * (double) amt;
            const auto noiseGain = 3.0e-5 * (double) amt * (0.25 + (double) noiseAmount)
                                 * (double) density;
            const auto humInc = juce::MathConstants<double>::twoPi * 50.0 / sr;

            for (int i = 0; i < n; ++i)
            {
                const auto hum = (float) (humGain
                                          * (std::sin (humPhase) + 0.35 * std::sin (2.0 * humPhase)));
                const auto hiss = (float) ((double) noise.next (noiseColour, 1.0) * noiseGain);

                for (int ch = 0; ch < chs; ++ch)
                    buffer.addSample (ch, i, hum + hiss);

                humPhase += humInc;

                if (humPhase > juce::MathConstants<double>::twoPi)
                    humPhase -= juce::MathConstants<double>::twoPi;
            }

            analogDrive.store (0.5f * (drive + amt * 1.45f),
                               std::memory_order_relaxed);
        }

        float drive() const
        {
            return analogDrive.load (std::memory_order_relaxed);
        }

    private:
        struct Channel
        {
            dsp::OnePoleHP inHp, outHp;
            dsp::OnePoleLP inLp, outLp;
            dsp::AsymTanhADAA1 inSat, outSat;
        };

        std::vector<Channel> channels;
        dsp::NoiseGen noise;

        /* Constructed once with the component, never in the sample loop:
           juce::String from a literal allocates, and this stage is real-time. */
        const juce::String noiseColour { "pink" };

        double sr = 48000.0;
        double humPhase = 0.0;
        std::atomic<float> analogDrive { 0.0f };
    };

    /* ---------------------------------------------------------------------
       Summing master

       Sits after the machine chain in Master role. The host has already
       summed the tracks into this instance's input, so this stage is the
       "summing amplifier + master tape return": transformer input, glue,
       calibrated THD, transformer output, track-density noise and crosstalk.
       --------------------------------------------------------------------- */
    class SummingMasterComponent final : public TapeComponent
    {
    public:
        explicit SummingMasterComponent (const nlohmann::json& globals)
            : initialGlue (globalValue (globals, "glue", 0.35)),
              initialThd (globalValue (globals, "thd", 0.2)),
              initialAnalog (globalValue (globals, "analog", 0.4)),
              initialTracks (globalValue (globals, "sumTracks", 8.0)),
              initialTrimDb (globalValue (globals, "sumTrimDb", 0.0)),
              initialFlavour ((int) globalValue (globals, "thdFlavor", 0.0)),
              initialCrosstalk (globalValue (globals, "crosstalk", 0.2)),
              initialNoise (globalValue (globals, "noise", 0.4))
        {
        }

        void prepare (double sampleRate, int blockSize, int numChannels) override
        {
            sr = sampleRate;

            glue.prepare (sampleRate, blockSize, numChannels);
            thd.prepare (sampleRate, blockSize, numChannels);
            analog.prepare (sampleRate, blockSize, numChannels);

            trimSmoother.reset (sampleRate, 0.02);
            trimSmoother.setCurrentAndTargetValue ((float) dsp::dbToGain (initialTrimDb));

            glueSmoother.prepare (sampleRate, blockSize, 0.05);
            thdSmoother.prepare (sampleRate, blockSize, 0.05);
            analogSmoother.prepare (sampleRate, blockSize, 0.05);
            tracksSmoother.prepare (sampleRate, blockSize, 0.10);

            glueSmoother.reset (initialGlue);
            thdSmoother.reset (initialThd);
            analogSmoother.reset (initialAnalog);
            tracksSmoother.reset (initialTracks);

            reset();
        }

        void reset() override
        {
            glue.reset();
            thd.reset();
            analog.reset();
            trimSmoother.setCurrentAndTargetValue (trimSmoother.getTargetValue());
        }

        void setRuntimeGlobals (const RuntimeGlobals* globals) override
        {
            runtime = globals;
        }

        void process (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override
        {
            const auto glueTarget = runtime != nullptr
                ? runtime->glue.load (std::memory_order_relaxed) : (float) initialGlue;
            const auto thdTarget = runtime != nullptr
                ? runtime->thd.load (std::memory_order_relaxed) : (float) initialThd;
            const auto analogTarget = runtime != nullptr
                ? runtime->analog.load (std::memory_order_relaxed) : (float) initialAnalog;
            const auto tracksTarget = runtime != nullptr
                ? runtime->sumTracks.load (std::memory_order_relaxed) : (float) initialTracks;
            const auto trimTarget = runtime != nullptr
                ? runtime->sumTrimDb.load (std::memory_order_relaxed) : (float) initialTrimDb;
            const auto flavour = runtime != nullptr
                ? runtime->thdFlavour.load (std::memory_order_relaxed) : initialFlavour;
            const auto crosstalk = runtime != nullptr
                ? runtime->crosstalk.load (std::memory_order_relaxed) : (float) initialCrosstalk;
            const auto noiseAmount = runtime != nullptr
                ? runtime->noise.load (std::memory_order_relaxed) : (float) initialNoise;

            const auto glueNow = (float) glueSmoother.next ((double) glueTarget);
            const auto thdNow = (float) thdSmoother.next ((double) thdTarget);
            const auto analogNow = (float) analogSmoother.next ((double) analogTarget);
            const auto tracksNow = tracksSmoother.next ((double) tracksTarget);
            const auto density = (float) juce::jlimit (0.35, 2.5,
                                                       std::sqrt (juce::jmax (1.0, tracksNow) / 8.0));

            const int n = buffer.getNumSamples();
            trimSmoother.setTargetValue ((float) dsp::dbToGain ((double) trimTarget));

            for (int i = 0; i < n; ++i)
            {
                const auto g = trimSmoother.getNextValue();

                for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
                    buffer.setSample (ch, i, buffer.getSample (ch, i) * g);
            }

            analog.processInput (buffer, analogNow);
            glue.process (buffer, glueNow);
            thd.process (buffer, thdNow, flavour);
            analog.processOutput (buffer, analogNow, crosstalk, noiseAmount, density);

            if (runtime != nullptr)
            {
                runtime->glueGrDb.store (glue.gainReduction(), std::memory_order_relaxed);
                runtime->thdPct.store (thd.thd(), std::memory_order_relaxed);
                runtime->analogDrive.store (analog.drive(), std::memory_order_relaxed);
            }
        }

        int latencySamples() const override { return thd.latencySamples(); }

    private:
        double initialGlue, initialThd, initialAnalog, initialTracks, initialTrimDb;
        int initialFlavour;
        double initialCrosstalk, initialNoise;

        const RuntimeGlobals* runtime = nullptr;
        double sr = 48000.0;

        GlueCompressor glue;
        ThdGenerator thd;
        AnalogStage analog;
        juce::SmoothedValue<float> trimSmoother;
        dsp::BlockSmoother glueSmoother, thdSmoother, analogSmoother, tracksSmoother;
    };
}

std::unique_ptr<TapeComponent> makeSummingMaster (const nlohmann::json& globals)
{
    return std::make_unique<SummingMasterComponent> (globals);
}
}
