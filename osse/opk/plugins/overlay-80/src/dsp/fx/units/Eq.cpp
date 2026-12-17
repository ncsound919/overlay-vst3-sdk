// Eq FX unit.
#include "../FxRackEngineImpl.h"

namespace overlay80::fxrack
{
void FxRackEngine::Impl::runEq (juce::AudioBuffer<float>& b)
{
    forEachSample (b, [&] (float& l, float& r)
    {
        float xl = l, xr = r;

        // Mid/side: run the bands on M and S, then decode back.
        if (eqMsMode)
        {
            xl = 0.5f * (l + r);
            xr = 0.5f * (l - r);
        }

        if (eqHpfOn) eqHp.process (xl, xr);

        eqLow.process (xl, xr);
        eqLowMid.process (xl, xr);
        eqHighMid.process (xl, xr);
        eqBand5.process (xl, xr);
        eqBand6.process (xl, xr);
        eqHigh.process (xl, xr);

        if (eqLpfOn) eqLp.process (xl, xr);

        eqSat.process (xl, xr);

        xl *= eqOutputGain;
        xr *= eqOutputGain;

        if (eqMsMode)
        {
            l = xl + xr;
            r = xl - xr;
        }
        else
        {
            l = xl;
            r = xr;
        }
    });
}
void FxRackEngine::Impl::setEqParams()
{
    // ---- EQ: 4 bands with user freq/Q, HPF/LPF and M/S ----
    {
        eqCharacter = p.eq.character;
        eqMsMode = p.eq.msMode;
        eqHpfOn = p.eq.hpfOn;
        eqLpfOn = p.eq.lpfOn;

        const auto gainDb = [] (float v) { return (double) ((v - 50.0f) / 50.0f * 12.0f); };
        const auto qFrom = [] (float v) { return 0.3 + pct01 (v) * 5.7; }; // 0.3..6.0

        const double lowFreq = 40.0 * std::pow (300.0 / 40.0, pct01 (p.eq.lowFreq));
        const double lowMidFreq = 150.0 * std::pow (1200.0 / 150.0, pct01 (p.eq.lowMidFreq));
        const double highMidFreq = 350.0 * std::pow (7500.0 / 350.0, pct01 (p.eq.highMidFreq));
        const double highFreq = 3000.0 * std::pow (16000.0 / 3000.0, pct01 (p.eq.highFreq));

        eqLow.set (p.eq.lowShape == 1 ? fx::FilterType::lowShelf : fx::FilterType::peak,
                   sr, lowFreq, qFrom (p.eq.lowQ), gainDb (p.eq.lowGain));
        eqLowMid.set (p.eq.lowMidShape == 1 ? fx::FilterType::lowShelf : fx::FilterType::peak,
                      sr, lowMidFreq, qFrom (p.eq.lowMidQ), gainDb (p.eq.lowMidGain));
        eqHighMid.set (p.eq.highMidShape == 1 ? fx::FilterType::lowShelf : fx::FilterType::peak,
                       sr, highMidFreq, qFrom (p.eq.highMidQ), gainDb (p.eq.highMidGain));
        eqHigh.set (p.eq.highShape == 1 ? fx::FilterType::highShelf : fx::FilterType::peak,
                    sr, highFreq, qFrom (p.eq.highQ), gainDb (p.eq.highGain));

        // Two extra parametric bands (5: 200-5k, 6: 3k-18k).
        const double b5 = 200.0 * std::pow (25.0, pct01 (p.eq.band5Freq));
        const double b6 = 3000.0 * std::pow (6.0, pct01 (p.eq.band6Freq));
        eqBand5.set (fx::FilterType::peak, sr, b5, qFrom (p.eq.band5Q), gainDb (p.eq.band5Gain));
        eqBand6.set (fx::FilterType::peak, sr, b6, qFrom (p.eq.band6Q), gainDb (p.eq.band6Gain));

        eqHp.set (fx::FilterType::highPass, sr,
                  20.0 * std::pow (1000.0 / 20.0, pct01 (p.eq.hpfFreq)), 0.707, 0.0);
        eqLp.set (fx::FilterType::lowPass, sr,
                  1000.0 * std::pow (20000.0 / 1000.0, pct01 (p.eq.lpfFreq)), 0.707, 0.0);

        eqOutputGain = dbToGain ((p.eq.output - 50.0f) / 50.0f * 12.0f);

        eqSat.setMode (eqCharacter == 1 ? fx::Saturator::Mode::tube : fx::Saturator::Mode::tape);
        eqSat.setDriveDb (eqCharacter == 1 ? 6.0f : eqCharacter == 0 ? 2.5f : 0.0f);
        eqSat.setMix (eqCharacter == 1 ? 0.25f : eqCharacter == 0 ? 0.12f : 0.0f);
        eqSat.setBias (eqCharacter == 1 ? 0.08f : 0.0f);
        eqSat.setTone (0.0f);
        eqSat.setOutputDb (0.0f);
        eqSat.setHarmonicOrders (pct01 (p.eq.h2), pct01 (p.eq.h3));
    }
}
} // namespace overlay80::fxrack
