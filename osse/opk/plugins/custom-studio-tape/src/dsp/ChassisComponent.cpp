#include "Components.h"
#include "TapeDsp.h"

#include <cmath>

namespace tape
{
namespace
{
    /* Chassis: mains hum with its harmonic series, mechanical rumble, and a
       ground-noise floor scaled by the noise global.

       The hum and rumble are structural to the machine and are NOT scaled by
       the noise control (the UI's noise knob is the tape/electronics hiss);
       only the ground-noise floor follows it. */
    class ChassisComponent final : public TapeComponent
    {
    public:
        ChassisComponent (const ComponentSpec& spec, const nlohmann::json& globals)
            : humHz (spec.getD ("mainsHumHz", 50.0)),
              humGain (juce::Decibels::decibelsToGain (spec.getD ("mainsHumDb", -80.0))),
              perOrder (juce::Decibels::decibelsToGain (spec.getD ("mainsHarmonicRolloffDb", -4.0))),
              rumbleHz (spec.getD ("mechanicalRumbleHz", 22.0)),
              rumbleGain (juce::Decibels::decibelsToGain (spec.getD ("mechanicalRumbleDb", -90.0))),
              groundGain (juce::Decibels::decibelsToGain (spec.getD ("groundNoiseDb", -95.0))),
              noiseAmount (globalValue (globals, "noise", 0.4))
        {
            if (const auto* harmonics = spec.get ("mainsHarmonics"); harmonics != nullptr)
                if (harmonics->is_array())
                    for (const auto& h : *harmonics)
                        orders.push_back (h.get<int>());

            if (orders.empty())
                orders = { 2, 3, 5 };
        }

        void prepare (double sampleRate, int blockSize, int) override
        {
            sr = sampleRate;
            noiseSmoother.prepare (sampleRate, blockSize);
            noiseSmoother.reset (noiseAmount);
            reset();
        }

        void reset() override
        {
            humPhase = 0.0;
            rumblePhase = 0.0;
            rng.setSeed (0x5eed1234);
        }

        void setRuntimeGlobals (const RuntimeGlobals* globals) override { runtime = globals; }

        void process (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override
        {
            const int n = buffer.getNumSamples();
            const auto noiseNow = noiseSmoother.next (
                runtime != nullptr ? (double) runtime->noise.load (std::memory_order_relaxed)
                                   : noiseAmount);
            const double humInc = juce::MathConstants<double>::twoPi * humHz / sr;
            const double rumbleInc = juce::MathConstants<double>::twoPi * rumbleHz / sr;

            for (int i = 0; i < n; ++i)
            {
                double hum = std::sin (humPhase);

                for (size_t k = 0; k < orders.size(); ++k)
                    hum += std::pow (perOrder, orders[k] - 1) * std::sin (humPhase * orders[k]);

                double v = humGain * hum;
                v += rumbleGain * std::sin (rumblePhase);
                v += groundGain * std::sqrt (3.0) * noiseNow * (rng.nextDouble() * 2.0 - 1.0);

                for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
                    buffer.addSample (ch, i, (float) v);

                humPhase += humInc;
                rumblePhase += rumbleInc;

                if (humPhase > juce::MathConstants<double>::twoPi)
                    humPhase -= juce::MathConstants<double>::twoPi;

                if (rumblePhase > juce::MathConstants<double>::twoPi)
                    rumblePhase -= juce::MathConstants<double>::twoPi;
            }
        }

    private:
        double humHz, humGain, perOrder, rumbleHz, rumbleGain, groundGain;
        double noiseAmount;
        dsp::BlockSmoother noiseSmoother;
        const RuntimeGlobals* runtime = nullptr;
        double sr = 48000.0;
        double humPhase = 0.0, rumblePhase = 0.0;
        std::vector<int> orders;
        juce::Random rng;
    };
} // namespace

std::unique_ptr<TapeComponent> makeChassis (const ComponentSpec& spec, const nlohmann::json& globals)
{
    return std::make_unique<ChassisComponent> (spec, globals);
}
} // namespace tape
