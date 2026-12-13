#include "Components.h"
#include "TapeDsp.h"

#include <cmath>
#include <string>

namespace tape
{
namespace
{
    /* Meter bridge: a mechanically damped needle over the declared scale. The
       VU law reads RMS (with the +3 dB calibration a VU meter is aligned to),
       the peak law reads the peak; both fall back at releaseMs.

       Every meter type the UI ships (VU, BBC/EBU PPM, LED bargraph) is a
       different ballistic over the same two detectors, so the DSP carries the
       detector and the web layer draws the face. */
    class MeterBridgeComponent final : public TapeComponent
    {
    public:
        MeterBridgeComponent (const ComponentSpec& spec, const nlohmann::json& globals)
            : type (spec.getS ("type", "vu")),
              ballisticMs (spec.getD ("ballisticMs", 300.0)),
              releaseMs (spec.getD ("releaseMs", 1500.0)),
              targetLevel (spec.getD ("targetLevel", -18.0))
        {
            juce::ignoreUnused (globals);

            if (const auto* scale = spec.get ("scaleDb"); scale != nullptr && scale->is_array())
                if (scale->size() >= 2)
                {
                    scaleMin = (*scale)[0].get<double>();
                    scaleMax = (*scale)[1].get<double>();
                }
        }

        void prepare (double sampleRate, int, int) override
        {
            sr = sampleRate;

            // The standards define the RISE as 99 % of the final reading in
            // ballisticMs (300 ms for a VU), which is 4.605 time constants; the
            // fall is quoted as the 10 % point, 2.303 time constants.
            riseCoef = 1.0 - std::exp (-4.605 / (juce::jmax (1.0, ballisticMs) * 0.001 * sr));
            fallCoef = 1.0 - std::exp (-2.303 / (juce::jmax (1.0, releaseMs) * 0.001 * sr));
            powerCoef = 1.0 - std::exp (-1.0 / (0.030 * sr));
            peakCoef = 1.0 - std::exp (-2.3 / (0.002 * sr));

            reset();
        }

        void reset() override
        {
            for (auto& p : power) p = 0.0;
            for (auto& p : peak) p = 0.0;
            for (auto& n : needle) n = 0.0;
        }

        void process (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override
        {
            const int n = buffer.getNumSamples();
            const int channels = juce::jmin (buffer.getNumChannels(), 2);
            const bool peakLaw = type != "vu";

            for (int i = 0; i < n; ++i)
            {
                for (int ch = 0; ch < channels; ++ch)
                {
                    const double x = (double) buffer.getSample (ch, i);
                    power[(size_t) ch] += powerCoef * (x * x - power[(size_t) ch]);

                    if (peakLaw)
                    {
                        const double mag = std::abs (x);
                        peak[(size_t) ch] += (mag > peak[(size_t) ch] ? peakCoef : fallCoef)
                                             * (mag - peak[(size_t) ch]);
                    }
                }

                for (int ch = 0; ch < channels; ++ch)
                {
                    const double rms = std::sqrt (juce::jmax (0.0, power[(size_t) ch]));

                    // Both laws are aligned so a -18 dBFS sine reads 0 VU.
                    const double level = (peakLaw ? peak[(size_t) ch] : rms) * dsp::dbToGain (3.0);
                    const double displayed = dsp::gainToDb (level) - targetLevel;
                    const double target = juce::jlimit (0.0, 1.0,
                                                        (displayed - scaleMin) / juce::jmax (1.0, scaleMax - scaleMin));

                    const double coef = target > needle[(size_t) ch] ? riseCoef : fallCoef;
                    needle[(size_t) ch] += coef * (target - needle[(size_t) ch]);
                }
            }
        }

        std::optional<Probe> telemetry() const override
        {
            Probe probe;
            probe.set ("vuNeedle", juce::jmax (needle[0], needle[1]));
            probe.set ("vuLeft", needle[0]);
            probe.set ("vuRight", needle[1]);
            probe.set ("peakLeft", peak[0]);
            probe.set ("peakRight", peak[1]);
            probe.set ("scaleMin", scaleMin);
            probe.set ("scaleMax", scaleMax);
            return probe;
        }

    private:
        std::string type;
        double ballisticMs, releaseMs, targetLevel;
        double scaleMin = -20.0, scaleMax = 3.0;
        double sr = 48000.0;
        double riseCoef = 0.001, fallCoef = 0.0001, powerCoef = 0.001, peakCoef = 0.1;
        double power[2] = { 0.0, 0.0 };
        double peak[2] = { 0.0, 0.0 };
        double needle[2] = { 0.0, 0.0 };
    };
} // namespace

std::unique_ptr<TapeComponent> makeMeterBridge (const ComponentSpec& spec, const nlohmann::json& globals)
{
    return std::make_unique<MeterBridgeComponent> (spec, globals);
}
} // namespace tape
