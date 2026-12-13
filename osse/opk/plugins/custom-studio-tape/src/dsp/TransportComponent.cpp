#include "Components.h"

#include <cmath>
#include <vector>

namespace tape
{
namespace
{
    /* Transport: motor whine plus its harmonic series, the start/stop speed
       ramp, and the mechanical tension modulation (torque ripple and scrape
       flutter) that the capstan stage consumes as fractional delay.

       Whine is structural, so it is not scaled by the noise global. */
    class TransportComponent final : public TapeComponent
    {
    public:
        TransportComponent (const ComponentSpec& spec, const nlohmann::json& globals)
            : whineHz (spec.getD ("motorWhineHz", 180.0)),
              whineGain (juce::Decibels::decibelsToGain (spec.getD ("motorWhineDb", -84.0))),
              rippleHz (spec.getD ("torqueRippleHz", 12.0)),
              rippleDepthMs (spec.getD ("torqueRippleDepthMs", 0.004)),
              scrapeHz (spec.getD ("scrapeFlutterHz", 45.0)),
              scrapeDepthMs (spec.getD ("scrapeFlutterDepthMs", 0.0015)),
              startRampMs (spec.getD ("startRampMs", 180.0))
        {
            juce::ignoreUnused (globals);

            if (const auto* list = spec.get ("motorWhineHarmonics"); list != nullptr)
                if (list->is_array())
                    for (const auto& h : *list)
                        harmonics.push_back (h.get<int>());

            if (harmonics.empty())
                harmonics = { 2, 3 };
        }

        void prepare (double sampleRate, int, int) override
        {
            sr = sampleRate;
            samplesPerMs = sr / 1000.0;
            reset();
        }

        void reset() override
        {
            whinePhase = 0.0;
            ripplePhase = 0.0;
            scrapePhase = 0.0;
            elapsedSamples = 0.0;
        }

        void process (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override
        {
            const int n = buffer.getNumSamples();
            const auto twoPi = juce::MathConstants<double>::twoPi;
            const double whineInc = twoPi * whineHz / sr;
            const double rippleInc = twoPi * rippleHz / sr;
            const double scrapeInc = twoPi * scrapeHz / sr;

            // -8 dB per harmonic: a mechanically noisy servo transport puts its
            // 2nd/3rd whine harmonics within ~10 dB of the fundamental.
            constexpr double harmonicGain = 0.4;   // -8 dB

            for (int i = 0; i < n; ++i)
            {
                double whine = std::sin (whinePhase);

                for (size_t k = 0; k < harmonics.size(); ++k)
                    whine += harmonicGain * std::sin (whinePhase * harmonics[k]);

                const auto v = (float) (whineGain * whine);

                for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
                    buffer.addSample (ch, i, v);

                whinePhase += whineInc;
                ripplePhase += rippleInc;
                scrapePhase += scrapeInc;
                elapsedSamples += 1.0;

                if (whinePhase > twoPi) whinePhase -= twoPi;
                if (ripplePhase > twoPi) ripplePhase -= twoPi;
                if (scrapePhase > twoPi) scrapePhase -= twoPi;
            }
        }

        std::optional<Probe> telemetry() const override
        {
            Probe probe;
            probe.set ("speedRatio", speedRatio());
            probe.set ("delaySamples", delaySamples());
            probe.set ("motorWhineHz", whineHz);
            probe.set ("motorWhineDb", juce::Decibels::gainToDecibels (whineGain));
            return probe;
        }

    private:
        double speedRatio() const
        {
            if (startRampMs <= 0.0)
                return 1.0;

            const auto elapsedMs = elapsedSamples / samplesPerMs;
            return juce::jlimit (0.0, 1.0, elapsedMs / startRampMs);
        }

        double delaySamples() const
        {
            return rippleDepthMs * samplesPerMs * std::sin (ripplePhase)
                 + scrapeDepthMs * samplesPerMs * std::sin (scrapePhase);
        }

        double whineHz, whineGain, rippleHz, rippleDepthMs, scrapeHz, scrapeDepthMs;
        double startRampMs;
        double sr = 48000.0, samplesPerMs = 48.0;
        double whinePhase = 0.0, ripplePhase = 0.0, scrapePhase = 0.0;
        double elapsedSamples = 0.0;
        std::vector<int> harmonics;
    };
} // namespace

std::unique_ptr<TapeComponent> makeTransport (const ComponentSpec& spec, const nlohmann::json& globals)
{
    return std::make_unique<TransportComponent> (spec, globals);
}
} // namespace tape
