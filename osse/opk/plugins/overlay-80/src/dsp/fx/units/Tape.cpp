// Tape FX unit.
#include "../FxRackEngineImpl.h"

namespace overlay80::fxrack
{
void FxRackEngine::Impl::runTape (juce::AudioBuffer<float>& b)
{
    const float maxTape = (float) tapeL.getMaximumDelayInSamples() - 2.0f;

    forEachSample (b, [&] (float& l, float& r)
    {
        const float wow = wowLfo.process() * wowDepthMs;
        const float flutter = flutterLfo.process() * flutterDepthMs;
        tapeBaseDelay = msToSamples (2.0f + wow + flutter);

        // Tape stop: the read head lags behind as speed drops and springs
        // back to the running delay when the tape is released.
        tapeSpeedSmoothed += 0.0002f * (tapeSpeedTarget - tapeSpeedSmoothed);
        tapeReadDelay += (1.0f - tapeSpeedSmoothed);
        tapeReadDelay += (tapeBaseDelay - tapeReadDelay) * (0.0002f + tapeSpeedSmoothed * 0.0004f);
        tapeReadDelay = juce::jlimit (1.0f, maxTape, tapeReadDelay);

        float wl = tapeL.popSample (0, tapeReadDelay, true);
        float wr = tapeR.popSample (0, tapeReadDelay, true);
        tapeL.pushSample (0, l);
        tapeR.pushSample (0, r);

        // Wear: slow random dropouts and level instability.
        if (--tapeDropoutCounter <= 0)
        {
            tapeDropoutCounter = (int) (sr * (0.02 + tapeRng.nextFloat() * 0.18));
            tapeDropoutTarget = 1.0f - tapeWearAmt * tapeRng.nextFloat() * 0.8f;
        }
        tapeDropout += 0.001f * (tapeDropoutTarget - tapeDropout);
        wl *= tapeDropout;
        wr *= tapeDropout;

        // Head bump: low-shelf resonance of the playback head.
        const float bumpL = tapeBumpL.process (wl);
        const float bumpR = tapeBumpR.process (wr);
        wl += bumpL * tapeBumpAmt;
        wr += bumpR * tapeBumpAmt;

        // High-frequency loss before saturation.
        wl = tapeHfL.process (wl);
        wr = tapeHfR.process (wr);

        // Record pre-emphasis, then complementary playback de-emphasis.
        if (tapeEmphasis != 0)
            tapePreEmph.process (wl, wr);

        // Tape compression (gentle, level dependent).
        const float peak = juce::jmax (std::abs (wl), std::abs (wr));
        tapeEnv = peak > tapeEnv ? peak + (tapeEnv - peak) * 0.999f
                                 : peak + (tapeEnv - peak) * 0.99995f;
        const float compGain = 1.0f / (1.0f + tapeEnv * 0.6f);
        wl *= compGain;
        wr *= compGain;

        tapeSat.process (wl, wr);

        if (tapeEmphasis != 0)
        {
            tapePostEmph.process (wl, wr);
            tapeEmphLow.process (wl, wr);
        }

        // Tape hiss, slightly decorrelated between channels.
        const float hiss = tapeHissLp.process (tapeRng.nextFloat() * 2.0f - 1.0f) * tapeNoiseAmt;
        wl += hiss;
        wr += hiss * 0.9f;

        // Stereo width.
        const float mid = 0.5f * (wl + wr);
        const float side = 0.5f * (wl - wr) * tapeWidth;
        l = mid + side;
        r = mid - side;
    });
}
void FxRackEngine::Impl::setTapeParams()
{
    // ---- Tape: wow + flutter + wear + noise + speed/tape stop + head bump ----
    {
        tapeSat.setMode (fx::Saturator::Mode::tape);
        tapeSat.setDriveDb (pct01 (p.tape.drive) * 20.0f);
        tapeSat.setBias ((p.tape.bias - 50.0f) / 50.0f * 0.45f);
        tapeSat.setTone ((p.tape.tone - 50.0f) / 50.0f);
        tapeSat.setMix (1.0f);
        tapeSat.setOutputDb ((p.tape.output - 50.0f) / 50.0f * 12.0f);
        tapeSat.setHarmonicOrders (pct01 (p.tape.h2), pct01 (p.tape.h3));

        // Separate wow (slow) and flutter (fast), each with its own rate.
        wowDepthMs = 0.02f + pct01 (p.tape.wow) * 1.5f;
        flutterDepthMs = 0.005f + pct01 (p.tape.flutter) * 0.25f;

        wowLfo.setRate (0.3f + pct01 (p.tape.wowRate) * 2.2f);
        wowLfo.setWave (fx::Lfo::Wave::sine);
        flutterLfo.setRate (5.0f + pct01 (p.tape.flutterRate) * 7.0f);
        flutterLfo.setWave (fx::Lfo::Wave::sine);

        tapeWearAmt = pct01 (p.tape.wear);
        tapeNoiseAmt = pct01 (p.tape.noise) * 0.03f;   // up to about -30 dB
        tapeWidth = pct01 (p.tape.width) * 2.0f;       // 0 mono, 1 normal, 2 wide
        tapeSpeedTarget = 1.0f - pct01 (p.tape.stop) * 0.95f;

        // Tape speed scales head bump and HF loss (7.5..30 ips feel).
        const float speedFactor = 0.5f + pct01 (p.tape.speed) * 1.5f;

        tapeBumpAmt = 0.08f + pct01 (p.tape.bias) * 0.22f;
        const float hfCut = (12000.0f - pct01 (p.tape.drive) * 7000.0f) * speedFactor;
        tapeHfL.setCutoff (sr, hfCut);
        tapeHfR.setCutoff (sr, hfCut);
        tapeBumpL.setCutoff (sr, 90.0f * speedFactor);
        tapeBumpR.setCutoff (sr, 90.0f * speedFactor);
        tapeHissLp.setCutoff (sr, 7000.0f * speedFactor);

        // Record/playback emphasis: NAB (IEC1) vs IEC (IEC2).
        tapeEmphasis = p.tape.emphasis;
        if (tapeEmphasis != 0)
        {
            const double hf = tapeEmphasis == 1 ? 2500.0 : 3200.0;
            tapePreEmph.set (fx::FilterType::highShelf, sr, hf, 0.7, 6.0);
            tapePostEmph.set (fx::FilterType::highShelf, sr, hf, 0.7, -6.0);
            tapeEmphLow.set (fx::FilterType::lowShelf, sr, 60.0, 0.7, tapeEmphasis == 1 ? 3.0 : 0.0);
        }
    }
}
} // namespace overlay80::fxrack
