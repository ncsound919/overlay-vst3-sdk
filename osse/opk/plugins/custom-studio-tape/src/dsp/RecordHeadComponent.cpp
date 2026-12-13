#include "Components.h"
#include "TapeDsp.h"

#include <array>
#include <string>
#include <vector>

namespace tape
{
namespace
{
    /* Record head: the standard record pre-emphasis (the exact inverse of the
       replay curve for the selected eqStandard and speed), an optional per-head
       HF trim, the winding resonance, and the bias-dependent asymmetric
       saturation that decides how hard the tape is hit.

       Constant-flux recording needs a +6 dB/octave rise above 1/(2*pi*tau):
       +10 dB at 10 kHz / +16 dB at 20 kHz for NAB at 15 ips, and +17.5 dB at
       10 kHz / +23.5 dB at 20 kHz at 3.75 ips. Feeding all of that into the
       saturator flat-tops any HF content near full scale, so the boost is split
       the way a real record amplifier splits it: the saturator sees a lift that
       stops at kDriveCornerHz (+9.5 dB at 20 kHz whatever the speed), and the
       remainder of the constant-flux curve is applied after it, linearly.

       The split is exact, not an approximation: the pre stage is the inverse of
       a one-pole at kDriveCornerHz and the post stage is that same one-pole
       followed by the inverse of the one-pole at the standard's corner, so
       pre * post is the full curve to the last bit. */
    class RecordHeadComponent final : public TapeComponent
    {
    public:
        RecordHeadComponent (const ComponentSpec& spec, const nlohmann::json& globals)
            : eqHz (spec.getD ("recEqPreEmphasisHz", 3200.0)),
              eqDb (spec.getD ("recEqGainDb", 0.0)),
              resHz (spec.getD ("inductanceResonanceHz", 14000.0)),
              resQ (spec.getD ("inductanceQ", 0.8)),
              driveBias (spec.getD ("recordDriveBias", 0.9)),
              stageAsymmetry (spec.getD ("stageAsymmetry", 0.002)),
              curve (spec.getS ("recordSaturationCurve", "asym-tanh")),
              gapMicrons (spec.getD ("gapMicrons", 5.0)),
              biasLinearity (spec.getD ("biasLinearity", 1.0)),
              driveGlobal (globalValue (globals, "drive", 0.65)),
              bias (globalValue (globals, "bias", 0.0)),
              standard (globals.is_object()
                            ? globals.value ("eqStandard", std::string ("nab"))
                            : std::string ("nab")),
              speedIps (globalValue (globals, "tapeSpeed", 15.0)),
              oversamplingFactor ((int) globalValue (globals, "oversampling", 16.0))
        {
            // Back-compat: older catalog entries encoded bias linearity as a
            // [lo, hi] ips window. Derive a single linearity factor from it so
            // both shapes drive the same detune sensitivity.
            if (const auto* range = spec.get ("biasRangeIps");
                range != nullptr && range->is_array() && range->size() >= 2)
            {
                const auto lo = (*range)[0].get<double>();
                const auto hi = (*range)[1].get<double>();
                const auto width = juce::jmax (0.0, hi - lo);
                if (width > 0.0)
                    biasLinearity = juce::jlimit (0.6, 1.6, 0.55 + width);
            }
        }

        void prepare (double sampleRate, int blockSize, int numChannels) override
        {
            sr = sampleRate;
            driveSmoother.prepare (sampleRate, blockSize);
            driveSmoother.reset (driveGlobal);
            biasSmoother.prepare (sampleRate, blockSize);
            biasSmoother.reset (bias);

            const auto n = (size_t) juce::jmax (1, numChannels);
            shelves.assign (n, {});
            resonances.assign (n, {});
            driveHistory.assign (n, 0.0f);
            postState.assign (n, 0.0);
            postHistory.assign (n, 0.0);

            tauUs = dsp::replayTauUs (standard, speedIps);
            eqCornerHz = (tauUs > 0.0) ? 1.0e6 / (juce::MathConstants<double>::twoPi * tauUs)
                                       : sr * 0.45;

            // Drive guard: the saturator never sees more than this much HF lift.
            // A wider record gap records HF less efficiently, so the pre/during-tape
            // HF lift is slightly lower than a narrow-gap mastering head.
            // The pre/post split is exact (net EQ unchanged) so lowering the guard
            // corner moves HF energy from the nonlinear stage to the linear post
            // stage, cutting fold-back alias without changing the frequency response.
            const auto gapScale = juce::jlimit (0.75, 1.25, 6.35 / juce::jmax (1.0, gapMicrons));
            driveCornerHz = juce::jmin (kDriveCornerHz * (0.85 + 0.15 * gapScale), sr * 0.45);
            driveCoeff = onePoleCoefficient (driveCornerHz);
            postCoeff = onePoleCoefficient (eqCornerHz);

            driveNorm = 1.0 / std::sqrt (1.0 + std::pow (1000.0 / juce::jmax (1.0, driveCornerHz), 2.0));
            postNorm = std::sqrt (1.0 + std::pow (1000.0 / juce::jmax (1.0, driveCornerHz), 2.0))
                     / std::sqrt (1.0 + std::pow (1000.0 / juce::jmax (1.0, eqCornerHz), 2.0));

            for (auto& channelShelves : shelves)
            {
                // Optional per-head HF trim on top of the standard curve. The
                // corner names the top of the transition, so the lift is complete
                // at eqHz: three staggered stages make that transition steep
                // enough to be flat by 320 Hz and full by 3.2 kHz.
                const auto eq = eqDb * (0.85 + 0.15 * gapScale);
                if (std::abs (eq) > 0.001 && eqHz < sr * 0.45)
                    for (auto& stage : channelShelves)
                        stage.designHighShelf (eqHz * 0.28, eq / 3.0, sr);
            }

            for (auto& resonance : resonances)
                if (resHz > 0.0 && resHz < sr * 0.45)
                    resonance.designPeaking (resHz, resQ, 1.5, sr);

            for (auto& o : oversamplers)
                o.prepare (oversamplingFactor);

            reset();
        }

        void reset() override
        {
            for (auto& channelShelves : shelves)
                for (auto& stage : channelShelves)
                    stage.reset();

            for (auto& resonance : resonances)
                resonance.reset();

            for (auto& o : oversamplers)
                o.reset();

            for (auto& s : saturators)
                s.reset();

            std::fill (driveHistory.begin(), driveHistory.end(), 0.0f);
            std::fill (postState.begin(), postState.end(), 0.0);
            std::fill (postHistory.begin(), postHistory.end(), 0.0);
        }

        void setRuntimeGlobals (const RuntimeGlobals* globals) override { runtime = globals; }

        void process (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override
        {
            const auto biasNow = biasSmoother.next (
                runtime != nullptr ? (double) runtime->bias.load (std::memory_order_relaxed)
                                   : bias);
            const auto driveNow = driveSmoother.next (
                runtime != nullptr ? (double) runtime->drive.load (std::memory_order_relaxed)
                                   : driveGlobal);

            // Detuning the bias away from the sweet spot over-drives the tape.
            const auto detune = std::abs (biasNow);
            // biasLinearity captures how forgiving the head's bias window is:
            // wide/mastering heads (approx 1.4) stay linear off-sweet-spot, narrow/
            // consumer heads (approx 0.85) compress and distort earlier.
            const auto biasPenalty = juce::jlimit (0.6, 2.2, 1.35 / juce::jmax (0.5, biasLinearity));
            // 0.45 (was 0.55) keeps the cubic shape but lands 0 VU closer to
            // real tape's ~0.2% than ~0.5% at the default drive setting.
            const auto drive = juce::jmax (0.001,
                driveBias * (0.10 + 0.45 * driveNow) * (1.0 + 3.0 * biasPenalty * detune));

            // A record amplifier is push-pull, so its own curve is close to odd:
            // 0.30 of asymmetry put 1.5 % THD on a 1 kHz tone at -12 dBFS (~10x a
            // real record amplifier) because the curvature is static. Real tape
            // is odd-dominant too (AC bias cancels the even order), so the
            // amplifier keeps only a 0.002 residual; the oxide supplies the rest
            // of the small even-order component as it approaches MOL.
            const double asym = curve == "soft-sat" ? 0.0 : stageAsymmetry;

            const int channels = juce::jmin (buffer.getNumChannels(), (int) shelves.size());

            for (int ch = 0; ch < channels; ++ch)
            {
                auto* x = buffer.getWritePointer (ch);
                auto& channelShelves = shelves[(size_t) ch];
                auto& resonance = resonances[(size_t) ch];
                auto& os = oversamplers[(size_t) juce::jmin (ch, 1)];
                auto& previous = driveHistory[(size_t) ch];
                auto& lp = postState[(size_t) ch];
                auto& postPrevious = postHistory[(size_t) ch];

                for (int i = 0; i < buffer.getNumSamples(); ++i)
                {
                    const double in = x[i];

                    // Drive pre-emphasis: inverse of the one-pole at the guard
                    // corner. Bounded to +9.5 dB at 20 kHz so the tape is not
                    // slammed by the slow-speed constant-flux curve.
                    const auto emphasised = (in - (1.0 - driveCoeff) * (double) previous) / driveCoeff;
                    previous = (float) in;

                    float v = (float) (emphasised * driveNorm);

                    for (auto& stage : channelShelves)
                        v = stage.process (v);

                    v = resonance.process (v);

                    auto& sat = saturators[(size_t) juce::jmin (ch, 1)];
                    const auto driveRef = drive;
                    const auto asymRef = asym;
                    v = os.process (v, [&sat, driveRef, asymRef] (float s)
                    {
                        return sat.process (s, driveRef, asymRef);
                    });

                    // The rest of the constant-flux curve, after the tape: the
                    // guard one-pole followed by the inverse of the standard one.
                    const double lowpassed = lp + driveCoeff * ((double) v - lp);
                    lp = lowpassed;

                    const double restored = (lowpassed - (1.0 - postCoeff) * postPrevious) / postCoeff;
                    postPrevious = lowpassed;

                    x[i] = (float) (restored * postNorm);
                }
            }
        }

        int latencySamples() const override
        {
            return oversamplers.front().latencySamples();
        }

        std::optional<Probe> telemetry() const override
        {
            Probe probe;
            probe.set ("eqCornerHz", eqCornerHz);
            probe.set ("driveCornerHz", driveCornerHz);
            probe.set ("preEmphasisDbAt20k",
                       dsp::gainToDb (std::sqrt (1.0 + std::pow (20000.0 / juce::jmax (1.0, eqCornerHz), 2.0)))
                       - dsp::gainToDb (std::sqrt (1.0 + std::pow (1000.0 / juce::jmax (1.0, eqCornerHz), 2.0))));
            probe.set ("driveDbAt20k", dsp::gainToDb (driveNorm)
                       + dsp::gainToDb (std::sqrt (1.0 + std::pow (20000.0 / juce::jmax (1.0, driveCornerHz), 2.0))));
            return probe;
        }

    private:
        // Lower than 7 kHz: the pre/post split is exact (net EQ unchanged) so this
        // moves HF energy from the nonlinear stage to the linear post stage,
        // reducing fold-back alias without altering the frequency response.
        static constexpr double kDriveCornerHz = 6000.0;

        double onePoleCoefficient (double cornerHz) const
        {
            return juce::jlimit (1.0e-4, 0.9999,
                                 1.0 - std::exp (-juce::MathConstants<double>::twoPi
                                                 * juce::jmin (cornerHz, sr * 0.49) / sr));
        }

        double eqHz, eqDb, resHz, resQ, driveBias, stageAsymmetry, driveGlobal, bias;
        double gapMicrons = 5.0, biasLinearity = 1.0;
        dsp::BlockSmoother driveSmoother, biasSmoother;
        const RuntimeGlobals* runtime = nullptr;
        std::string curve;
        std::string standard;
        double speedIps = 15.0;
        int oversamplingFactor = 2;

        double sr = 48000.0;
        double tauUs = 50.0, eqCornerHz = 3183.0, driveCornerHz = kDriveCornerHz;
        double driveCoeff = 0.34, postCoeff = 0.34, driveNorm = 1.0, postNorm = 1.0;

        std::array<dsp::Oversampler, 2> oversamplers;
        std::array<dsp::AsymTanhADAA1, 2> saturators;
        std::vector<std::array<dsp::Biquad, 3>> shelves;
        std::vector<dsp::Biquad> resonances;
        std::vector<float> driveHistory;
        std::vector<double> postState, postHistory;
    };
} // namespace

std::unique_ptr<TapeComponent> makeRecordHead (const ComponentSpec& spec, const nlohmann::json& globals)
{
    return std::make_unique<RecordHeadComponent> (spec, globals);
}
} // namespace tape
