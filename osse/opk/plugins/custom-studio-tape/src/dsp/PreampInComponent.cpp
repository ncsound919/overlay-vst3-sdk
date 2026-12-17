#include "Components.h"
#include "TapeDsp.h"

#include <cmath>
#include <vector>

namespace tape
{
namespace
{
    /* Input electronics: a tube-style stage whose saturation sets the THD at
       the declared headroom, followed by the transformer band-limits and the
       gain. Saturating before the gain keeps gainDb exact: the trim is a
       fader, not a drive control. */
    class PreampInComponent final : public TapeComponent
    {
    public:
        PreampInComponent (const ComponentSpec& spec, const nlohmann::json& globals)
            : gainDb (spec.getD ("gainDb", 0.0)),
              lfHz (spec.getD ("transformerLfHz", 18.0)),
              hfHz (spec.getD ("transformerHfHz", 42000.0)),
              thdPercent (spec.getD ("thdPercent", 0.8)),
              colorDb (spec.getD ("transformerColorDb", 1.5)),
              asym (spec.getD ("stageAsymmetry", 0.02)),
              gainFromGlobals (globalValue (globals, "inputGainDb", 0.0)),
              oversamplingFactor ((int) globalValue (globals, "lineOversampling",
                                                     globalValue (globals, "oversampling", 16.0)))
        {
        }

        void prepare (double sampleRate, int, int numChannels) override
        {
            sr = sampleRate;
            gain = dsp::dbToGain (gainDb + gainFromGlobals);

            // thdPercent is the stage's THD at -18 dBFS. A push-pull input stage
            // is odd-dominant, so the drive carries the published distortion and
            // the bias offset is only a small residual. Scaling the drive by the
            // square root of the trim makes THD proportional to thdPercent; the
            // residual bias scales linearly, the way a transformer core's
            // asymmetry does. Applying transformerColorDb through the square
            // root of the drive turns +1.5 dB of colour into +1.5 dB of THD.
            const auto trim = std::sqrt (juce::jmax (0.0, thdPercent) / 0.8);
            drive = 2.35 * trim * std::sqrt (dsp::dbToGain (colorDb));
            asymEffective = asym * trim;

            const auto n = (size_t) juce::jmax (1, numChannels);
            lfs.assign (n, {});
            hfs.assign (n, {});
            oversamplers.assign (n, {});
            saturators.assign (n, {});

            // Line stage follows the global oversampling factor. Even a mild
            // nonlinearity folds HF content back as nonharmonic alias when driven
            // by pre-emphasised material, so this stage uses the same OS budget as
            // the rest of the chain plus ADAA on the tanh itself.
            for (auto& o : oversamplers)
                o.prepare (oversamplingFactor);

            for (auto& f : lfs)
                f.setCutoff (juce::jmax (1.0, lfHz), sr);

            const auto hfCoef = dsp::onePoleLowpassCoefficient (hfHz, sr, juce::jmin (20000.0, sr * 0.42));

            for (auto& f : hfs)
                f.setCoefficient (hfCoef);

            // Input trim is a fader after the saturation stage, so it can be
            // smoothed independently of the chain rebuild. 20 ms removes
            // automation zipper without audible lag.
            gainSmoothers.assign (n, {});
            for (auto& smoother : gainSmoothers)
            {
                smoother.reset (sampleRate, 0.02);
                smoother.setCurrentAndTargetValue ((float) gain);
            }

            reset();
        }

        void reset() override
        {
            for (auto& f : lfs) f.reset();
            for (auto& f : hfs) f.reset();
            for (auto& o : oversamplers) o.reset();
            for (auto& s : saturators) s.reset();
        }

        void setRuntimeGlobals (const RuntimeGlobals* globals) override { runtime = globals; }

        void process (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override
        {
            const auto targetGain = dsp::dbToGain (
                gainDb + (runtime != nullptr
                              ? (double) runtime->inputGainDb.load (std::memory_order_relaxed)
                              : gainFromGlobals));
            for (auto& smoother : gainSmoothers)
                smoother.setTargetValue ((float) targetGain);

            const int channels = juce::jmin (buffer.getNumChannels(), (int) lfs.size());

            for (int ch = 0; ch < channels; ++ch)
            {
                auto* x = buffer.getWritePointer (ch);

                for (int i = 0; i < buffer.getNumSamples(); ++i)
                {
                    // The stage's asymmetry is a nonlinearity, so it runs
                    // oversampled; the transformer filters stay at base rate.
                    // ADAA1 on the tanh suppresses fold-back from HF-rich input.
                    auto& sat = saturators[(size_t) ch];
                    const auto driveRef = drive;
                    const auto asymRef = asymEffective;
                    float v = oversamplers[(size_t) ch].process (x[i], [&sat, driveRef, asymRef] (float s)
                    {
                        return sat.process (s, driveRef, asymRef);
                    });

                    v = lfs[(size_t) ch].process (v);
                    v = hfs[(size_t) ch].process (v);

                    x[i] = v * gainSmoothers[(size_t) ch].getNextValue();
                }
            }
        }

        int latencySamples() const override
        {
            return oversamplers.empty() ? 0 : oversamplers.front().latencySamples();
        }

    private:
        double gainDb, lfHz, hfHz, thdPercent, colorDb, asym, gainFromGlobals;
        const RuntimeGlobals* runtime = nullptr;
        double sr = 48000.0, gain = 1.0, drive = 1.0, asymEffective = 0.02;
        int oversamplingFactor = 4;
        std::vector<juce::SmoothedValue<float>> gainSmoothers;
        std::vector<dsp::Oversampler> oversamplers;
        std::vector<dsp::AsymTanhADAA1> saturators;
        std::vector<dsp::OnePoleHP> lfs;
        std::vector<dsp::OnePoleLP> hfs;
    };
} // namespace

std::unique_ptr<TapeComponent> makePreampIn (const ComponentSpec& spec, const nlohmann::json& globals)
{
    return std::make_unique<PreampInComponent> (spec, globals);
}
} // namespace tape
