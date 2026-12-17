// Filter FX unit.
#include "../FxRackEngineImpl.h"

namespace overlay80::fxrack
{
void FxRackEngine::Impl::runFilter (juce::AudioBuffer<float>& b)
{
    forEachSample (b, [&] (float& l, float& r)
    {
        const float dryL = l, dryR = r;
        const float env = fltEnv.process (0.5f * (l + r));

        // LFO + step sequencer modulation of cutoff and resonance.
        const float lfo = fltLfo.process();

        fltSeqPhase += fltSeqRateHz / (float) sr;
        if (fltSeqPhase >= 1.0f)
        {
            fltSeqPhase -= 1.0f;
            fltSeqStep = (fltSeqStep + 1) % juce::jmax (1, p.filter.seqSteps);
        }
        const float seqTarget = (p.filter.seqValues[(size_t) juce::jlimit (0, 15, fltSeqStep)] - 50.0f) / 50.0f;
        fltSeqSmoothed += fltSeqSmoothCoeff * (seqTarget - fltSeqSmoothed);

        const float octaves = env * fltEnvAmt * 5.0f
                            + lfo * fltLfoCutoffAmt * 3.0f
                            + fltSeqSmoothed * fltSeqCutoffAmt * 3.0f;

        const float target = fltCutoffTarget * std::pow (2.0f, octaves);
        fltCutoffSmoothed += 0.0015f * (target - fltCutoffSmoothed);

        const float qMod = juce::jlimit (0.2f, 3.0f, 1.0f + lfo * fltLfoResoAmt * 1.5f);

        if (--fltCounter <= 0)
        {
            fltCounter = 16;
            const float f1 = fltCutoffSmoothed;
            const float f2 = p.filter.type == 5
                ? juce::jlimit (30.0f, (float) sr * 0.45f, fltCutoffSmoothed * 2.5f)
                : fltCutoffSmoothed;

            const float qEff = juce::jlimit (0.1f, 30.0f, fltQ * qMod);

            fltL1.setParams (f1, qEff, sr);
            fltR1.setParams (f1, qEff, sr);
            fltL2.setParams (f2, qEff * 0.8f, sr);
            fltR2.setParams (f2, qEff * 0.8f, sr);

            const float resEff = juce::jlimit (0.0f, 1.0f, pct01 (p.filter.resonance) * qMod);
            moogL.setParams (f1, resEff * 4.2f, sr);
            moogR.setParams (f1, resEff * 4.2f, sr);
            m12L.setParams (f1, resEff * 3.8f, sr);
            m12R.setParams (f1, resEff * 3.8f, sr);
        }

        // Input drive with level compensation + optional H2/H3 blend.
        float xl = l, xr = r;
        if (fltDrive > 0.001f)
        {
            const float g = 1.0f + fltDrive * 4.0f;
            const float norm = 1.0f / (1.0f + fltDrive * 1.2f);
            xl = std::tanh (xl * g) * norm;
            xr = std::tanh (xr * g) * norm;
        }

        xl = addHarmonics (xl, fltH2, fltH3);
        xr = addHarmonics (xr, fltH2, fltH3);

        float yl = 0.0f, yr = 0.0f;

        if (fltIsLadder)
        {
            yl = moogL.process (xl);
            yr = moogR.process (xr);
        }
        else if (fltIsM12)
        {
            yl = m12L.process (xl);
            yr = m12R.process (xr);
        }
        else
        {
            yl = fltL1.process (xl, fltType1);
            yr = fltR1.process (xr, fltType1);

            if (fltUse2)
            {
                yl = fltL2.process (yl, fltType2);
                yr = fltR2.process (yr, fltType2);
            }
        }

        l = lerp (dryL, yl, fltMix);
        r = lerp (dryR, yr, fltMix);
    });
}
void FxRackEngine::Impl::setFilterParams()
{
    // ---- Filter: TPT SVF ----
    {
        fltCutoffTarget = 40.0f * std::pow (450.0f, pct01 (p.filter.cutoff));
        fltQ = 0.5f + pct01 (p.filter.resonance) * 19.5f;
        fltDrive = pct01 (p.filter.drive);
        fltEnvAmt = pct01 (p.filter.envFollow);
        fltMix = pct01 (p.filter.mix);
        fltH2 = pct01 (p.filter.h2);
        fltH3 = pct01 (p.filter.h3);

        fltIsLadder = false;
        fltIsM12 = false;
        fltUse2 = true;
        switch (p.filter.type)
        {
            case 1: fltType1 = TptSvf::lowPass;  fltType2 = TptSvf::lowPass;  fltUse2 = false; break;
            case 2: fltType1 = TptSvf::bandPass; fltType2 = TptSvf::bandPass; fltUse2 = false; break;
            case 3: fltType1 = TptSvf::highPass; fltType2 = TptSvf::highPass; break;
            case 4: fltType1 = TptSvf::notch;    fltType2 = TptSvf::notch;    fltUse2 = false; break;
            case 5: fltType1 = TptSvf::bandPass; fltType2 = TptSvf::bandPass; break;
            case 6: fltIsLadder = true; break;   // Moog ladder
            case 7: fltIsM12 = true; break;      // Oberheim Matrix-12 (CEM)
            case 0:
            default: fltType1 = TptSvf::lowPass; fltType2 = TptSvf::lowPass; break;
        }

        // LFO (0.1-20 Hz, 5 shapes) and 16-step sequencer (0.5-20 steps/s).
        fltLfo.setRate (0.1f + std::pow (pct01 (p.filter.lfoRate), 2.0f) * 19.9f);
        fltLfo.setWave (mapLfoShape (p.filter.lfoShape));
        fltLfoCutoffAmt = (p.filter.lfoCutoff - 50.0f) / 50.0f;
        fltLfoResoAmt = (p.filter.lfoReso - 50.0f) / 50.0f;

        fltSeqRateHz = 0.5f + std::pow (pct01 (p.filter.seqRate), 2.0f) * 19.5f;
        fltSeqSmoothCoeff = 1.0f - std::pow (pct01 (p.filter.seqSmooth), 2.0f) * 0.999f;
        fltSeqCutoffAmt = pct01 (p.filter.seqCutoff);
    }
}
} // namespace overlay80::fxrack
