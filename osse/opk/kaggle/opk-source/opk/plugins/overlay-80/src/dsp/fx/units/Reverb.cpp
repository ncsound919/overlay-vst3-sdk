// Reverb FX unit.
#include "../FxRackEngineImpl.h"

namespace overlay80::fxrack
{
void FxRackEngine::Impl::runPlate (float inL, float inR, float modBase, float& outL, float& outR)
{
    const double plateScale = sr / 29761.0;

    // Input bandwidth limiting + pre-tank gain.
    const float bwL = plateBwL.process (inL) * 0.6f;
    const float bwR = plateBwR.process (inR) * 0.6f;

    float xl = bwL, xr = bwR;

    // Four input diffusers per channel (Dattorro).
    static constexpr int diffBase[4] = { 142, 107, 379, 277 };
    for (int i = 0; i < 4; ++i)
    {
        const float g = i < 2 ? 0.75f : 0.625f;
        xl = plateDiffL[i].process (xl, (float) (diffBase[i] * plateScale), g);
        xr = plateDiffR[i].process (xr, (float) ((diffBase[i] + 23) * plateScale), g);
    }

    // Cross-coupled tank with decay feedback.
    const float tl = xl + plateFbR * plateDecay;
    const float tr = xr + plateFbL * plateDecay;

    const float mod = modBase * (float) plateScale;

    // Left tank: modulated allpass -> delay -> damping -> allpass.
    float s = plateModApL.process (tl, (float) (672 * plateScale) + mod, 0.7f);
    const float dl = plateDelayL.readFrac ((float) (4453 * plateScale * revSizeScale));
    plateDelayL.write (s);
    plateDampStateL = dl + plateDampCoeff * (plateDampStateL - dl);
    const float ol = plateApL.process (plateDampStateL, (float) (1800 * plateScale), 0.5f);

    // Right tank.
    s = plateModApR.process (tr, (float) (908 * plateScale) - mod, 0.7f);
    const float dr = plateDelayR.readFrac ((float) (4217 * plateScale * revSizeScale));
    plateDelayR.write (s);
    plateDampStateR = dr + plateDampCoeff * (plateDampStateR - dr);
    const float orr = plateApR.process (plateDampStateR, (float) (2656 * plateScale), 0.5f);

    plateFbL = ol;
    plateFbR = orr;

    outL = (ol * 0.6f + orr * 0.4f) * 1.6f;
    outR = (orr * 0.6f + ol * 0.4f) * 1.6f;
}
void FxRackEngine::Impl::runReverb (juce::AudioBuffer<float>& b)
{
    const int n = b.getNumSamples();
    const double srScale = sr / 44100.0;
    static constexpr int baseComb[numCombs] = { 1116, 1188, 1277, 1356, 1422, 1491, 1557, 1617 };

    for (int i = 0; i < n; ++i)
    {
        const float inL = b.getSample (0, i);
        const float inR = b.getNumChannels() > 1 ? b.getSample (1, i) : inL;

        // One modulation clock for both pre and post routing.
        plateModPhase += revModRateHz / (float) sr;
        if (plateModPhase >= 1.0f) plateModPhase -= 1.0f;
        const float modBase = std::sin (plateModPhase * 2.0f * kPi) * revModDepthSamples;

        preL.write (inL);
        preR.write (inR);

        // Pre modulation moves the predelay tap; post modulation moves the tank.
        const float preSamples = juce::jmax (1.0f, (float) revPreSamples + (revModPost ? 0.0f : modBase * 2.0f));
        float preOutL = preL.readFrac (preSamples);
        float preOutR = preR.readFrac (preSamples);

        // Tube preamp drive on the reverb input.
        revSat.process (preOutL, preOutR);

        float wetL = 0.0f, wetR = 0.0f;

        if (revMode == 0)
        {
            // Dedicated plate tank.
            runPlate (preOutL, preOutR, revModPost ? modBase : 0.0f, wetL, wetR);
        }
        else
        {
            // Freeverb-style hall / shimmer.
            const float input = (preOutL + preOutR) * 0.015f;

            // Post modulation wobbles the tank (the combs); pre modulation
            // is already applied to the predelay tap above.
            const float modOffset = revModPost ? modBase : 0.0f;

            float sumL = 0.0f, sumR = 0.0f;

            for (int c = 0; c < numCombs; ++c)
            {
                const float lenL = (float) baseComb[c] * (float) srScale * revSizeScale + modOffset;
                const float lenR = lenL + (float) stereoSpread;

                const float yL = combL[c].readFrac (lenL);
                const float yR = combR[c].readFrac (lenR);

                combDampL[c] = yL + revDamp * (combDampL[c] - yL);
                combDampR[c] = yR + revDamp * (combDampR[c] - yR);

                // Frequency-dependent decay: the low band lingers while
                // highs die away faster, as in a real hall.
                const float lowL = combDampL[c];
                const float highL = yL - lowL;
                const float lowR = combDampR[c];
                const float highR = yR - lowR;

                const float fbLow = revFeedback;
                const float fbHigh = revFeedback * (0.85f - revDamp * 0.75f);

                combL[c].write (input + lowL * fbLow + highL * fbHigh);
                combR[c].write (input + lowR * fbLow + highR * fbHigh);

                sumL += yL;
                sumR += yR;
            }

            for (int a = 0; a < numAllpasses; ++a)
            {
                sumL = apL[a].process (sumL, 0.5f);
                sumR = apR[a].process (sumR, 0.5f);
            }

            // Shimmer: gently detune the wet tail with a slow modulated blend.
            if (revMode == 2)
            {
                shimmerPhase += 0.0000009f;
                if (shimmerPhase > 1.0f) shimmerPhase -= 1.0f;
                const float shimmer = 0.5f + 0.5f * std::sin (shimmerPhase * 2.0f * kPi * 700.0f);
                sumL *= 0.96f + 0.04f * shimmer;
                sumR *= 0.96f + 0.04f * (1.0f - shimmer);
            }

            wetL = sumL * 3.0f;
            wetR = sumR * 3.0f;
        }

        // Early reflections tapped from the pre-delay line (TrueVerb-style
        // ER layer ahead of the diffuse tail).
        const float erScale = (float) sr * juce::jmax (0.5f, revSizeScale);
        const auto tap = [erScale] (csdsp::DelayLine& line, float ms)
        {
            return line.readFrac (juce::jmax (1.0f, ms * 0.001f * erScale));
        };

        const float erL = tap (preL, 7.0f) - tap (preL, 11.0f) + tap (preL, 17.0f) - tap (preL, 23.0f);
        const float erR = tap (preR, 7.0f) - tap (preR, 11.0f) + tap (preR, 17.0f) - tap (preR, 23.0f);
        wetL += erL * 0.10f;
        wetR += erR * 0.10f;

        // Tone section (HP/LP/tilt), optional post EQ, width and output trim.
        revHp.process (wetL, wetR);
        revLp.process (wetL, wetR);
        revTiltLow.process (wetL, wetR);
        revTiltHigh.process (wetL, wetR);

        if (revEqOn)
        {
            revEqLow.process (wetL, wetR);
            revEqHigh.process (wetL, wetR);
        }

        const float mid = 0.5f * (wetL + wetR);
        const float side = 0.5f * (wetL - wetR) * revWidth;
        wetL = (mid + side) * revOutputGain;
        wetR = (mid - side) * revOutputGain;

        b.setSample (0, i, lerp (inL, wetL, revMix));
        if (b.getNumChannels() > 1)
            b.setSample (1, i, lerp (inR, wetR, revMix));
    }
}
void FxRackEngine::Impl::setReverbParams()
{
    // ---- Reverb: Freeverb + plate tank, with Arturia-style tone section ----
    {
        revMode = p.reverb.mode;

        const float modelSize = p.reverb.plateModel == 0 ? 0.9f : p.reverb.plateModel == 2 ? 1.1f : 1.0f;
        const float modelDamp = p.reverb.plateModel == 0 ? 0.8f : p.reverb.plateModel == 2 ? 1.2f : 1.0f;

        revSizeScale = (0.6f + pct01 (p.reverb.size) * 0.9f)
                     * (revMode == 1 ? 1.2f : revMode == 2 ? 0.9f : 1.0f)
                     * modelSize;
        revFeedback = 0.70f + pct01 (p.reverb.decay) * 0.28f;
        revDamp = (0.15f + pct01 (p.reverb.damping) * 0.7f)
                * (revMode == 1 ? 1.1f : revMode == 2 ? 0.7f : 1.0f)
                * modelDamp;
        revDamp = juce::jlimit (0.05f, 0.95f, revDamp);
        revMix = pct01 (p.reverb.mix);
        revPreSamples = juce::jlimit (0, preL.size() - 2, (int) std::lround (pct01 (p.reverb.preDelay) * 0.2 * sr));

        plateDecay = revFeedback;
        plateDampCoeff = revDamp;

        // Drive: tube preamp on the reverb input.
        revSat.setMode (fx::Saturator::Mode::tube);
        revSat.setDriveDb (pct01 (p.reverb.drive) * 12.0f);
        revSat.setMix (pct01 (p.reverb.drive));
        revSat.setBias (0.05f);
        revSat.setTone (0.0f);
        revSat.setOutputDb (-pct01 (p.reverb.drive) * 4.0f);

        // Tone: HP filter 20-700 Hz, LP filter 1.5-20 kHz, tilt +/-6 dB.
        revHp.set (fx::FilterType::highPass, sr, 20.0 + pct01 (p.reverb.lowCut) * 680.0, 0.707, 0.0);
        revLp.set (fx::FilterType::lowPass, sr, 1500.0 * std::pow (20000.0 / 1500.0, pct01 (p.reverb.highCut)), 0.707, 0.0);

        const double tiltDb = ((double) p.reverb.tilt - 50.0) / 50.0 * 6.0;
        revTiltLow.set (fx::FilterType::lowShelf, sr, 700.0, 0.7, -tiltDb);
        revTiltHigh.set (fx::FilterType::highShelf, sr, 1200.0, 0.7, tiltDb);

        revWidth = pct01 (p.reverb.width) * 2.0f; // 0 mono, 1 normal, 2 wide
        revOutputGain = dbToGain ((p.reverb.output - 50.0f) / 50.0f * 12.0f);

        revModRateHz = 0.05f + std::pow (pct01 (p.reverb.modRate), 2.0f) * 5.0f;
        revModDepthSamples = pct01 (p.reverb.modDepth) * 24.0f;
        revModPost = p.reverb.modPost;

        // Dedicated post EQ (Arturia PLATE-140 style: low/high shelf + on/off).
        revEqOn = p.reverb.eqOn;
        const double eqLowHz = 20.0 * std::pow (100.0, pct01 (p.reverb.eqLowFreq));   // 20..2000
        const double eqHighHz = 200.0 * std::pow (100.0, pct01 (p.reverb.eqHighFreq)); // 200..20000
        revEqLow.set (fx::FilterType::lowShelf, sr, eqLowHz, 0.7,
                      ((double) p.reverb.eqLowGain - 50.0) / 50.0 * 18.0);
        revEqHigh.set (fx::FilterType::highShelf, sr, eqHighHz, 0.7,
                       ((double) p.reverb.eqHighGain - 50.0) / 50.0 * 18.0);
    }
}
} // namespace overlay80::fxrack
