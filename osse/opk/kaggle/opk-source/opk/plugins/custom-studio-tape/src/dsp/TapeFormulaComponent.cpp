#include "Components.h"
#include "TapeDsp.h"

#include <string>
#include <vector>

namespace tape
{
namespace
{
    /* The tape itself: hiss at the formula's floor and colour, the high-frequency
       rolloff of the oxide, print-through from the adjacent layer, and the
       saturation whose 1 dB compression point is the formula's MOL. */
    class TapeFormulaComponent final : public TapeComponent
    {
    public:
        TapeFormulaComponent (const ComponentSpec& spec, const nlohmann::json& globals)
            : molDb (spec.getD ("molDb", 6.0)),
              noiseFloorDb (spec.getD ("noiseFloorDb", -68.0)),
              noiseColor (spec.getS ("noiseColor", "pink")),
              printThroughDb (spec.getD ("printThroughDb", -54.0)),
              printDelayMs (spec.getD ("printThroughDelayMs", 4.5)),
              hfRolloffHz (spec.getD ("hfRolloffHz", 16000.0)),
              sweetSpot (spec.getD ("biasSweetSpot", 0.0)),
              biasSensitivity (spec.getD ("biasSensitivity", 0.9)),
              mechSens (spec.getD ("mechanicalSensitivity", 0.8)),
              hfResponseDb (spec.getD ("hfResponseDb", 0.0)),
              saturationDrive (spec.getD ("saturationDrive", 1.0)),
              hfRolloffSlopeDbOct (spec.getD ("hfRolloffSlopeDbOct", -3.0)),
              saturationModel (spec.getS ("saturationModel", "asym-tanh")),
              noiseGlobal (globalValue (globals, "noise", 0.4)),
              drive (globalValue (globals, "drive", 0.65)),
              bias (globalValue (globals, "bias", 0.0)),
              printGlobal (globalValue (globals, "printThrough", 0.15)),
              wowFlutter (globalValue (globals, "wowFlutter", 0.3)),
              headroom (globalValue (globals, "headroom", 0.7)),
              speedIps (globalValue (globals, "tapeSpeed", 15.0)),
              caliper (spec.getD ("thicknessMicrons", 0.0)),
              asymmetry (spec.getD ("saturationAsymmetry", kTapeAsymmetry)),
              oversamplingFactor ((int) globalValue (globals, "oversampling", 16.0))
        {
        }

        void prepare (double sampleRate, int blockSize, int numChannels) override
        {
            sr = sampleRate;

            ceilingSmoother.prepare (sampleRate, blockSize);
            noiseSmoother.prepare (sampleRate, blockSize);
            echoSmoother.prepare (sampleRate, blockSize);
            driveSmoother.prepare (sampleRate, blockSize);
            biasSmoother.prepare (sampleRate, blockSize);

            const auto n = (size_t) juce::jmax (1, numChannels);
            lps.assign (n, {});
            hfShelves.assign (n, {});
            oversamplers.assign (n, {});
            saturators.assign (n, {});

            for (auto& o : oversamplers)
                o.prepare (oversamplingFactor);

            // A Butterworth corner keeps the passband flat to within a fraction
            // of a dB and is exactly -3 dB at hfRolloffHz. A gentler declared
            // slope (closer to 0) opens the Q slightly so the corner doesn't
            // bite as early; steeper formulas keep the Butterworth damping.
            // Default -3.0 maps to the canonical 0.7071 Butterworth.
            const auto slope = juce::jlimit (-6.0, -1.5, hfRolloffSlopeDbOct);
            const auto q = juce::jlimit (0.50, 0.95, 0.7071 + (slope + 3.0) * 0.08);
            for (auto& f : lps)
                if (hfRolloffHz < sr * 0.49)
                    f.designLowpass (hfRolloffHz, q, sr);

            // Per-formula HF response: real oxides differ by a couple of dB above
            // 10 kHz (RM-911 is +1.5 dB, 111 is -1.8 dB). Apply as a shelf so the
            // corner still rolls off, but the formula's own top-end character is
            // preserved. This is the main "air" difference between formulas.
            const auto shelfDb = juce::jlimit (-6.0, 6.0, hfResponseDb);
            for (auto& shelf : hfShelves)
                if (std::abs (shelfDb) > 0.01 && sr > 24000.0)
                    shelf.designHighShelf (juce::jmin (10000.0, hfRolloffHz * 0.45), shelfDb, sr);

            noiseNorm = calibrateNoise();
            driveSmoother.reset (drive);
            biasSmoother.reset (bias);
            refreshFromGlobals (true);
            // Print-through copies to the wrap kPrintLayers deeper in the pack, so
            // the echo arrives 2*pi*caliper*N / speed later. The layer count is
            // fixed by the wound pack; only the time in ms changes with speed.
            // printThroughDelayMs stays the 15 ips reference for the catalogue.
            double delayMs = printDelayMs;

            if (caliper > 0.0 && speedIps > 0.0)
                delayMs = 1000.0 * dsp::kTwoPi * kPrintLayers * (caliper * 1.0e-6) / (speedIps * 0.0254);

            echoDelay = juce::jlimit (0, 4095, (int) std::lround (delayMs * sr / 1000.0));

            reset();

            // Deterministic hiss: offline bounces and A/B renders must come out
            // identical run to run.
            noise.seed (0x7a9e15);
        }

        void reset() override
        {
            for (auto& f : lps) f.reset();
            for (auto& f : hfShelves) f.reset();
            for (auto& o : oversamplers) o.reset();
            for (auto& s : saturators) s.reset();
            noise.reset();
            echoLine.assign (4096, 0.0f);
            echoPos = 0;
        }

        void setRuntimeGlobals (const RuntimeGlobals* globals) override { runtime = globals; }

        void process (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override
        {
            refreshFromGlobals (false);

            const auto driveNow = driveSmoother.next (
                runtime != nullptr ? (double) runtime->drive.load (std::memory_order_relaxed)
                                   : drive);
            const auto biasNow = biasSmoother.next (
                runtime != nullptr ? (double) runtime->bias.load (std::memory_order_relaxed)
                                   : bias);

            const int channels = juce::jmin (buffer.getNumChannels(), (int) lps.size());
            const bool saturating = driveNow > 1e-4;
            const bool echoing = echoGain > 1e-12;

            // Bias detuning from the sweet spot over-drives the oxide.
            const auto detune = std::abs (biasNow - sweetSpot);
            // saturationDrive is the per-formula drive scale (modern +9 tapes are
            // a touch stiffer/cleaner at the same MOL reference than vintage ones).
            const auto driveScale = juce::jmax (0.1, saturationDrive);
            const auto satCeiling = (ceiling / driveScale)
                                  / juce::jmax (1.0, 1.0 + 4.0 * biasSensitivity * detune);

            // "soft-sat" formulas keep a slightly larger even-order residue
            // (older oxides / less symmetrical bias); "jiles-atherton"/modern
            // formulas stay close to the odd-dominant tape curve.
            const auto asym = (saturationModel == "soft-sat")
                ? juce::jmax (asymmetry, 0.012) : asymmetry;

            for (int i = 0; i < buffer.getNumSamples(); ++i)
            {
                const float input = buffer.getSample (0, i);
                float v = input;

                if (echoing)
                {
                    echoLine[(size_t) echoPos] = input;
                    const int read = (echoPos - echoDelay + 4096) % 4096;
                    v += echoLine[(size_t) read] * (float) echoGain;
                }

                if (echoing)
                    echoPos = (echoPos + 1) % 4096;

                for (int ch = 0; ch < channels; ++ch)
                {
                    auto x = buffer.getSample (ch, i);

                    if (ch == 0)
                        x = v;

                    x = lps[(size_t) ch].process (x);
                    x = hfShelves[(size_t) ch].process (x);

                    if (saturating)
                    {
                        // Oversampling + ADAA keep the harmonics the clip generates
                        // from folding back into the band.
                        const auto ceilingForClip = satCeiling * juce::jmax (0.001, driveNow);
                        const auto driveForClip = 1.0 / juce::jmax (1e-6, dsp::tanhCeiling (ceilingForClip));
                        auto& sat = saturators[(size_t) ch];
                        x = oversamplers[(size_t) ch].process (x, [&sat, driveForClip, asym] (float s)
                        {
                            return sat.process (s, driveForClip, asym);
                        });
                    }

                    x += noise.next (noiseColor, (float) (noiseGain * noiseNorm));

                    buffer.setSample (ch, i, x);
                }
            }
        }

        std::optional<Probe> telemetry() const override
        {
            Probe probe;
            probe.set ("mechanicalGain", mechSens * wowFlutter);
            return probe;
        }

        int latencySamples() const override
        {
            return oversamplers.empty() ? 0 : oversamplers.front().latencySamples();
        }

    private:
        /* Recomputes the level-dependent gains from the live controls. Cheap
           enough for every block, and far cheaper than rebuilding the chain on
           each automation step. */
        void refreshFromGlobals (bool snap)
        {
            const auto headroomNow = runtime != nullptr
                ? (double) runtime->headroom.load (std::memory_order_relaxed) : headroom;
            const auto noiseNow = runtime != nullptr
                ? (double) runtime->noise.load (std::memory_order_relaxed) : noiseGlobal;
            const auto printNow = runtime != nullptr
                ? (double) runtime->printThrough.load (std::memory_order_relaxed) : printGlobal;

            // The headroom global moves the 1 dB compression point 10 dB per
            // unit. tapeSaturate() calibrates its curve so the fundamental
            // compresses by 1 dB at the ceiling it is handed.
            const auto effectiveMol = molDb + (headroomNow - 0.7) * 10.0;
            const auto ceilingTarget = dsp::dbToGain (effectiveMol);
            const auto noiseTarget = dsp::dbToGain (noiseFloorDb) * juce::jmax (0.0, noiseNow);
            // printThroughDb is the absolute datasheet figure, so there is no
            // separate thin-stock pressure term to apply on top of it.
            const auto echoTarget = dsp::dbToGain (printThroughDb) * juce::jmax (0.0, printNow);

            if (snap)
            {
                ceilingSmoother.reset (ceilingTarget);
                noiseSmoother.reset (noiseTarget);
                echoSmoother.reset (echoTarget);
                ceiling = ceilingTarget;
                noiseGain = noiseTarget;
                echoGain = echoTarget;
            }
            else
            {
                ceiling = ceilingSmoother.next (ceilingTarget);
                noiseGain = noiseSmoother.next (noiseTarget);
                echoGain = echoSmoother.next (echoTarget);
            }
        }

        /* Measures the colour's RMS once so the floor is exact whatever the
           filter constants do to the level. */
        double calibrateNoise()
        {
            dsp::NoiseGen gen;
            gen.seed (0x5eed);

            double sum = 0.0;
            constexpr int n = 24000;

            for (int i = 0; i < n; ++i)
            {
                const double v = gen.next (noiseColor, 1.0);
                sum += v * v;
            }

            const double rms = std::sqrt (sum / (double) n);
            return rms > 1e-9 ? 1.0 / rms : 1.0;
        }

        /* Wraps between the recorded layer and the one that prints onto it.
           7 reproduces the 4.5 ms the catalogue used to hard-code at 15 ips. */
        static constexpr double kPrintLayers = 7.0;

        /* The oxide's residual B-H asymmetry after AC bias. The bias oscillator
           sweeps the whole loop every cycle, so the effective (anhysteretic)
           curve is nearly symmetric and the data sheets define MOL by the
           third harmonic alone: SM911 reads 0.10 % THD at reference level, of
           which H3 is essentially all of it. 0.006 keeps H2 about 20 dB under
           H3 at line level and lets it surface only as the curve approaches
           MOL. A larger static offset is a bias fault, not tape character. */
        static constexpr double kTapeAsymmetry = 0.006;

        double molDb, noiseFloorDb, printThroughDb, printDelayMs;
        double hfRolloffHz, sweetSpot, biasSensitivity, mechSens;
        double hfResponseDb = 0.0, saturationDrive = 1.0, hfRolloffSlopeDbOct = -3.0;
        std::string saturationModel;
        double noiseGlobal, drive, bias, printGlobal, wowFlutter, headroom;
        dsp::BlockSmoother ceilingSmoother, noiseSmoother, echoSmoother;
        dsp::BlockSmoother driveSmoother, biasSmoother;
        const RuntimeGlobals* runtime = nullptr;
        double speedIps, caliper, asymmetry;
        int oversamplingFactor = 4;
        std::string noiseColor;

        double sr = 48000.0, ceiling = 2.0, noiseGain = 0.0, noiseNorm = 1.0, echoGain = 0.0;
        int echoDelay = 216, echoPos = 0;

        std::vector<dsp::Biquad> lps;
        std::vector<dsp::Biquad> hfShelves;
        std::vector<dsp::Oversampler> oversamplers;
        std::vector<dsp::AsymTanhADAA1> saturators;
        dsp::NoiseGen noise;
        std::vector<float> echoLine;
    };
} // namespace

std::unique_ptr<TapeComponent> makeTapeFormula (const ComponentSpec& spec, const nlohmann::json& globals)
{
    return std::make_unique<TapeFormulaComponent> (spec, globals);
}
} // namespace tape
