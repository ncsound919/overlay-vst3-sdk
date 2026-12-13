#include "Components.h"
#include "TapeDsp.h"

#include <vector>

namespace tape
{
namespace
{
    /* Erase head: what survives the erase (eraseDepthDb), plus the bleed into
       the neighbouring track (eraseBleedDb) which is high-passed at
       crosstalkHPHz and offset by trackSpreadMs. */
    class EraseHeadComponent final : public TapeComponent
    {
    public:
        EraseHeadComponent (const ComponentSpec& spec, const nlohmann::json& globals)
            : eraseGain (dsp::dbToGain (spec.getD ("eraseDepthDb", -58.0))),
              bleedGain (dsp::dbToGain (spec.getD ("eraseBleedDb", -72.0))),
              hpHz (spec.getD ("crosstalkHPHz", 350.0)),
              spreadMs (spec.getD ("trackSpreadMs", 0.15)),
              chainMode (globalValue (globals, "chainMode", 0.0) != 0.0)
        {
            // The global is normalised so its 0.2 default is the component's
            // nominal spec value, matching how the UI calibrates crosstalk.
            const double crosstalk = globalValue (globals, "crosstalk", 0.2);
            bleedScale = juce::jlimit (0.0, 5.0, crosstalk / 0.2);
        }

        void prepare (double sampleRate, int blockSize, int) override
        {
            sr = sampleRate;
            samplesPerMs = sr / 1000.0;
            hp.setCutoff (hpHz, sr);
            bleedSmoother.prepare (sampleRate, blockSize);
            bleedSmoother.reset (bleedScale);
            reset();
        }

        void reset() override
        {
            hp.reset();
            history.assign (128, 0.0f);
            writeIndex = 0;
            smoothedDelay = spreadMs * samplesPerMs;
        }

        void setRuntimeGlobals (const RuntimeGlobals* globals) override { runtime = globals; }

        void process (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override
        {
            const int n = buffer.getNumSamples();
            const int channels = buffer.getNumChannels();
            const auto crosstalkNow = runtime != nullptr
                ? (double) runtime->crosstalk.load (std::memory_order_relaxed)
                : 0.2;
            const auto bleedTarget = runtime != nullptr
                ? juce::jlimit (0.0, 5.0, crosstalkNow / 0.2)
                : bleedScale;
            const auto bleedScaleNow = bleedSmoother.next (bleedTarget);
            const double targetDelay = juce::jlimit (0.0, 100.0, spreadMs * samplesPerMs);

            for (int i = 0; i < n; ++i)
            {
                // The bleed is un-erased signal crossing into the neighbouring
                // track, so it is tapped before the erase attenuation.
                const float raw = buffer.getSample (0, i);

                if (channels < 2)
                {
                    if (! chainMode)
                        buffer.setSample (0, i, raw * (float) eraseGain);

                    continue;
                }

                const float filtered = hp.process (raw);

                // Linear-interpolated read of the spread line.
                smoothedDelay += 0.05 * (targetDelay - smoothedDelay);
                const double readPos = (double) writeIndex - smoothedDelay;
                auto floorPos = (int) std::floor (readPos);
                const auto frac = (float) (readPos - std::floor (readPos));

                const auto wrap = [] (int idx)
                {
                    constexpr int size = 128;
                    while (idx < 0) idx += size;
                    return idx % size;
                };

                const float a = history[(size_t) wrap (floorPos)];
                const float b = history[(size_t) wrap (floorPos + 1)];
                const float delayed = a * (1.0f - frac) + b * frac;

                history[(size_t) writeIndex] = filtered;
                writeIndex = wrap (writeIndex + 1);

                if (chainMode)
                {
                    // Live signal path: the erase head clears old print-through
                    // but never attenuates the programme being recorded. What
                    // survives the erase is left as a very low ghost, and the
                    // residual bleed lands on the neighbouring track.
                    buffer.addSample (0, i, delayed * (float) eraseGain);
                    buffer.addSample (1, i, delayed * (float) (bleedGain * bleedScaleNow));
                }
                else
                {
                    // Standalone erase measurement: the main track carries only
                    // the residual, and the bleed replaces the second track.
                    buffer.setSample (0, i, raw * (float) eraseGain);
                    buffer.setSample (1, i, delayed * (float) (bleedGain * bleedScaleNow));
                }
            }
        }

    private:
        double eraseGain, bleedGain, hpHz, spreadMs;
        bool chainMode = false;
        double bleedScale = 1.0;
        dsp::BlockSmoother bleedSmoother;
        const RuntimeGlobals* runtime = nullptr;
        double sr = 48000.0, samplesPerMs = 48.0, smoothedDelay = 0.0;
        dsp::OnePoleHP hp;
        std::vector<float> history;
        int writeIndex = 0;
    };
} // namespace

std::unique_ptr<TapeComponent> makeEraseHead (const ComponentSpec& spec, const nlohmann::json& globals)
{
    return std::make_unique<EraseHeadComponent> (spec, globals);
}
} // namespace tape
