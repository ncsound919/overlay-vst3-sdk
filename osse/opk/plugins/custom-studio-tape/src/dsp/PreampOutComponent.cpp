#include "Components.h"
#include "TapeDsp.h"

#include <cmath>
#include <vector>

namespace tape
{
namespace
{
    /* Output stage: a line amplifier. The detector is still here so a card can
       opt into compression (ratio > 1), but the catalogue's output stages are
       line amps: ratio 1.0 makes the gain computer a no-op and the output iron
       (asymTanh) is the stage's only nonlinearity. The filters keep per-channel
       state. */
    class PreampOutComponent final : public TapeComponent
    {
    public:
        PreampOutComponent (const ComponentSpec& spec, const nlohmann::json& globals)
            : thresholdDb (spec.getD ("compThresholdDb", -18.0)),
              ratio (spec.getD ("compressionRatio", 1.6)),
              attackMs (spec.getD ("attackMs", 12.0)),
              releaseMs (spec.getD ("releaseMs", 220.0)),
              thdPercent (spec.getD ("thdPercent", 1.2)),
              lfHz (spec.getD ("transformerLfHz", 25.0)),
              hfHz (spec.getD ("transformerHfHz", 35000.0)),
              gainDb (spec.getD ("gainDb", 0.0)),
              colorDb (spec.getD ("transformerColorDb", 1.2)),
              asym (spec.getD ("stageAsymmetry", 0.02)),
              osFactor ((int) globalValue (globals, "lineOversampling",
                                           globalValue (globals, "oversampling", 16.0)))
        {
        }

        void prepare (double sampleRate, int, int numChannels) override
        {
            sr = sampleRate;

            const auto n = (size_t) juce::jmax (1, numChannels);
            lfs.assign (n, {});
            hfs.assign (n, {});
            oversamplers.assign (n, {});
            saturators.assign (n, {});

            // Follow the global oversampling factor; line-stage shaping is
            // always-on and can fold HF content into nonharmonic alias otherwise.
            for (auto& o : oversamplers)
                o.prepare (osFactor);

            for (auto& f : lfs)
                f.setCutoff (juce::jmax (1.0, lfHz), sr);

            const auto hfCoef = dsp::onePoleLowpassCoefficient (hfHz, sr, juce::jmin (20000.0, sr * 0.42));

            for (auto& f : hfs)
                f.setCoefficient (hfCoef);

            // The gain smoother and the RMS measurement already add a few ms,
            // so the detector itself runs a little faster than the spec time.
            attackCoef = 1.0 - std::exp (-1.0 / (juce::jmax (0.1, attackMs * 0.30) * 0.001 * sr));
            releaseCoef = 1.0 - std::exp (-1.0 / (juce::jmax (0.1, releaseMs) * 0.001 * sr));
            // thdPercent is the stage's THD at -18 dBFS. As in
            // PreampInComponent, the drive carries the published distortion and
            // the bias offset is a push-pull residual: a line amplifier's
            // distortion is odd-dominant, unlike a static curvature.
            const auto trim = std::sqrt (juce::jmax (0.0, thdPercent) / 1.2);
            drive = 2.95 * trim * std::sqrt (dsp::dbToGain (colorDb - 1.2));
            asymEffective = asym * trim;
            gain = dsp::dbToGain (gainDb);

            reset();
        }

        void reset() override
        {
            for (auto& f : lfs) f.reset();
            for (auto& f : hfs) f.reset();
            for (auto& o : oversamplers) o.reset();
            for (auto& s : saturators) s.reset();
            envelope = 0.0;
            gainReduction = 1.0;
        }

        void process (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override
        {
            const int n = buffer.getNumSamples();
            const int channels = juce::jmin (buffer.getNumChannels(), (int) lfs.size());

            for (int i = 0; i < n; ++i)
            {
                double level = 0.0;
                float filtered[2] = { 0.0f, 0.0f };

                for (int ch = 0; ch < channels; ++ch)
                {
                    float v = lfs[(size_t) ch].process (buffer.getSample (ch, i));
                    v = hfs[(size_t) ch].process (v);

                    filtered[juce::jmin (ch, 1)] = v;
                    level = juce::jmax (level, std::abs ((double) v));
                }

                envelope += (level > envelope ? attackCoef : releaseCoef) * (level - envelope);

                const double over = dsp::gainToDb (envelope) - thresholdDb;

                const double targetGr = over > 0.0
                    ? dsp::dbToGain (-over * (1.0 - 1.0 / juce::jmax (1.0, ratio)))
                    : 1.0;

                // 5 ms smoothing on the gain so the knee does not click.
                gainReduction += 0.01 * (targetGr - gainReduction);

                for (int ch = 0; ch < channels; ++ch)
                {
                    const auto input = (float) (filtered[juce::jmin (ch, 1)] * gainReduction);
                    const auto& driveRef = drive;
                    const auto& asymRef = asymEffective;
                    auto& sat = saturators[(size_t) ch];

                    buffer.setSample (ch, i,
                                      oversamplers[(size_t) ch].process (input, [&sat, driveRef, asymRef] (float s)
                                      {
                                          return sat.process (s, driveRef, asymRef);
                                      }));
                }
            }
        }

        int latencySamples() const override
        {
            return oversamplers.empty() ? 0 : oversamplers.front().latencySamples();
        }

        // Live detector state, read by the attack-time test. The audio path is
        // delayed by the oversampler, so measuring the gain reduction itself is
        // the only latency-free way to see the detector's attack.
        std::optional<Probe> telemetry() const override
        {
            Probe probe;
            probe.set ("gainReductionDb", dsp::gainToDb (gainReduction));
            probe.set ("envelopeDb", dsp::gainToDb (envelope));
            return probe;
        }

    private:
        double thresholdDb, ratio, attackMs, releaseMs, thdPercent, lfHz, hfHz, gainDb, colorDb, asym;
        int osFactor = 16;
        std::vector<dsp::Oversampler> oversamplers;
        std::vector<dsp::AsymTanhADAA1> saturators;
        double sr = 48000.0, drive = 1.5, gain = 1.0, asymEffective = 0.02;
        double attackCoef = 0.01, releaseCoef = 0.0001, envelope = 0.0, gainReduction = 1.0;

        std::vector<dsp::OnePoleHP> lfs;
        std::vector<dsp::OnePoleLP> hfs;
    };
} // namespace

std::unique_ptr<TapeComponent> makePreampOut (const ComponentSpec& spec, const nlohmann::json& globals)
{
    return std::make_unique<PreampOutComponent> (spec, globals);
}
} // namespace tape
