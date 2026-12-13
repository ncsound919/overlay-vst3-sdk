#include "Components.h"
#include "TapeDsp.h"

#include <vector>

namespace tape
{
namespace
{
    /* Reproduce head: gap loss as an FIR whose response is sinc(f*gap/v),
       plus the low-frequency head bump, the winding resonance and the
       high-frequency fringing shelf. Every filter keeps per-channel state -
       resetting between blocks would destroy the FIR's history. */
    class PlayHeadComponent final : public TapeComponent
    {
    public:
        PlayHeadComponent (const ComponentSpec& spec, const nlohmann::json& globals)
            : gapMicrons (spec.getD ("gapMicrons", 3.5)),
              gapScale (spec.getD ("gapLossScale", 1.0)),
              bumpHz (spec.getD ("headBumpHz", 55.0)),
              bumpDb (spec.getD ("headBumpDb", 2.5)),
              bumpQ (spec.getD ("headBumpQ", 1.1)),
              resHz (spec.getD ("inductanceResonanceHz", 22000.0)),
              resQ (spec.getD ("inductanceQ", 0.9)),
              fringingDb (spec.getD ("hfFringingDb", 0.0)),
              speedIps (globalValue (globals, "tapeSpeed", 15.0))
        {
        }

        void prepare (double sampleRate, int, int numChannels) override
        {
            sr = sampleRate;
            const auto n = (size_t) juce::jmax (1, numChannels);

            gaps.assign (n, {});
            bumps.assign (n, {});
            resonances.assign (n, {});
            fringes.assign (n, {});

            for (auto& g : gaps)
                g.design (juce::jmax (0.001, gapMicrons * gapScale), speedIps, sr);

            for (auto& b : bumps)
                if (bumpDb != 0.0 && bumpHz > 0.0 && bumpHz < sr * 0.45)
                    b.designPeaking (bumpHz, bumpQ, bumpDb, sr);

            // The winding peak is measured through the gap, so what a head
            // shows at its resonance is the iron's lift minus the gap loss at
            // that frequency. 1.5 dB is what the 5.08 um reference head shows,
            // so give the filter that lift plus whatever this head's own gap
            // loses there: a shorter gap always shows more of it, never less.
            // (Scaling the peak down with the gap did the opposite and measured
            // the narrow heads darker than the wide one.)
            const auto lossAt = [] (double gapUm, double speed, double hz)
            {
                const auto tau = (gapUm * 1.0e-6) / juce::jmax (0.01, speed * 0.0254);
                const auto x = juce::MathConstants<double>::pi * hz * tau;

                if (x < 1.0e-9)
                    return 0.0;

                return 20.0 * std::log10 (juce::jmax (1.0e-6, std::abs (std::sin (x) / x)));
            };

            const auto resonanceDb = juce::jlimit (0.5, 3.0,
                                                   1.5 - lossAt (5.08, speedIps, resHz)
                                                       + lossAt (gapMicrons * gapScale, speedIps, resHz));

            // A 22 kHz peak sits above 0.45*fs at 48 kHz, and an RBJ biquad
            // pinned that close to Nyquist collapses: designing it at 0.45*fs
            // measured 0.1 dB at 15 kHz, which is not the peak. Leave it out of
            // band (it is real at 88.2/96 kHz) and let gap loss alone decide
            // which head is the brighter one.
            for (auto& r : resonances)
                if (resHz > 0.0 && resHz < sr * 0.45)
                    r.designPeaking (resHz, resQ, resonanceDb, sr);

            for (auto& f : fringes)
                if (fringingDb != 0.0 && 10000.0 < sr * 0.45)
                    f.designHighShelf (10000.0, fringingDb, sr);

            reset();
        }

        void reset() override
        {
            for (auto& g : gaps) g.reset();
            for (auto& b : bumps) b.reset();
            for (auto& r : resonances) r.reset();
            for (auto& f : fringes) f.reset();
        }

        void process (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override
        {
            const int channels = juce::jmin (buffer.getNumChannels(), (int) gaps.size());

            for (int ch = 0; ch < channels; ++ch)
            {
                auto* x = buffer.getWritePointer (ch);
                auto& g = gaps[(size_t) ch];
                auto& b = bumps[(size_t) ch];
                auto& r = resonances[(size_t) ch];
                auto& f = fringes[(size_t) ch];

                for (int i = 0; i < buffer.getNumSamples(); ++i)
                {
                    float v = g.process (x[i]);
                    v = b.process (v);
                    v = r.process (v);
                    v = f.process (v);
                    x[i] = v;
                }
            }
        }

        int latencySamples() const override
        {
            return gaps.empty() ? 0 : gaps.front().latencySamples();
        }

    private:
        double gapMicrons, gapScale, bumpHz, bumpDb, bumpQ, resHz, resQ, fringingDb, speedIps;
        double sr = 48000.0;
        std::vector<dsp::GapLossFilter> gaps;
        std::vector<dsp::Biquad> bumps, resonances, fringes;
    };
} // namespace

std::unique_ptr<TapeComponent> makePlayHead (const ComponentSpec& spec, const nlohmann::json& globals)
{
    return std::make_unique<PlayHeadComponent> (spec, globals);
}
} // namespace tape
