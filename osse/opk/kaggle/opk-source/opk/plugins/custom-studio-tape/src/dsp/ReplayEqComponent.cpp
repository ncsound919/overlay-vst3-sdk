#include "Components.h"
#include "TapeDsp.h"

#include <cmath>
#include <string>
#include <vector>

namespace tape
{
namespace
{
    /* Replay de-emphasis is the standard reproduce curve, not a voicing shelf.

       Each standard/speed pair is defined by a high-frequency time constant
       (17.5 us AES / 25 us NAB 30 / 35 us IEC 15 / 50 us NAB 15 / 70 us IEC 7.5
       / 90 us NAB 7.5 / 140 us IEC 3.75 / 180 us NAB 3.75). The reproduce
       amplifier response is the first-order low-pass at 1/(2*pi*tau), which is
       -10.0 dB at 10 kHz for NAB 15 ips and -16 dB at 20 kHz.

       The 3180 us low-frequency term is deliberately not applied here: it is
       flat above 50 Hz, and the head-bump/transformer stages already provide the
       low-frequency rise (applying it twice would double the bass lift).

       Normalised to 0 dB at 1 kHz, so changing standard changes the tilt and not
       the level. RecordHeadComponent applies the exact inverse of this curve, so
       record -> replay is flat by construction. */
    class ReplayEqComponent final : public TapeComponent
    {
    public:
        explicit ReplayEqComponent (const nlohmann::json& globals)
            : standard (globals.is_object()
                            ? globals.value ("eqStandard", std::string ("nab"))
                            : std::string ("nab")),
              speedIps (globalValue (globals, "tapeSpeed", 15.0))
        {
        }

        void prepare (double sampleRate, int, int numChannels) override
        {
            sr = sampleRate;

            tauUs = dsp::replayTauUs (standard, speedIps);
            cornerHz = (tauUs > 0.0) ? 1.0e6 / (juce::MathConstants<double>::twoPi * tauUs) : sr * 0.5;

            filters.assign ((size_t) juce::jmax (1, numChannels), {});

            for (auto& f : filters)
                f.setCutoff (juce::jmin (cornerHz, sr * 0.49), sr);

            // One-pole magnitude is 1/sqrt(1+(f/fc)^2), so this restores 0 dB at 1 kHz.
            normalise = std::sqrt (1.0 + std::pow (1000.0 / juce::jmax (1.0, cornerHz), 2.0));

            reset();
        }

        void reset() override
        {
            for (auto& f : filters)
                f.reset();
        }

        void process (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override
        {
            const int channels = juce::jmin (buffer.getNumChannels(), (int) filters.size());

            for (int ch = 0; ch < channels; ++ch)
            {
                auto* x = buffer.getWritePointer (ch);
                auto& f = filters[(size_t) ch];

                for (int i = 0; i < buffer.getNumSamples(); ++i)
                    x[i] = (float) (f.process (x[i]) * normalise);
            }
        }

        std::optional<Probe> telemetry() const override
        {
            Probe probe;
            probe.set ("cornerHz", cornerHz);
            probe.set ("tauUs", tauUs);
            probe.set ("hfDbAt10k",
                       dsp::gainToDb (std::sqrt (1.0 / (1.0 + std::pow (10000.0 / juce::jmax (1.0, cornerHz), 2.0))))
                       - dsp::gainToDb (std::sqrt (1.0 / (1.0 + std::pow (1000.0 / juce::jmax (1.0, cornerHz), 2.0)))));
            return probe;
        }

    private:
        std::string standard;
        double speedIps = 15.0;
        double sr = 48000.0, cornerHz = 3183.0, tauUs = 50.0, normalise = 1.0;
        std::vector<dsp::OnePoleLP> filters;
    };
} // namespace

std::unique_ptr<TapeComponent> makeReplayEq (const nlohmann::json& globals)
{
    return std::make_unique<ReplayEqComponent> (globals);
}
} // namespace tape
