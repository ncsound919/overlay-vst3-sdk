// Shared FX rack lifecycle: prepare/reset, parameter dispatch and the
// per-block unit chain. Per-unit DSP lives in Units/.
#include "FxRackEngineImpl.h"

namespace overlay80::fxrack
{
void FxRackEngine::Impl::prepare (double sampleRate, int samplesPerBlock, int channels)
{
    sr = sampleRate > 0.0 ? sampleRate : 44100.0;
    blockSize = juce::jmax (1, samplesPerBlock);
    numChannels = juce::jmax (1, channels);

    // Chorus / flanger / tape delay lines (mono, per channel).
    for (auto entry : { std::pair { &chL, 60.0 }, std::pair { &chR, 60.0 },
                        std::pair { &flL, 30.0 }, std::pair { &flR, 30.0 },
                        std::pair { &tapeL, 30.0 }, std::pair { &tapeR, 30.0 } })
    {
        entry.first->setMaximumDelayInSamples ((int) std::ceil (sr * entry.second / 1000.0) + 8);
        entry.first->prepare ({ sr, (juce::uint32) blockSize, 1 });
        entry.first->reset();
    }

    chLfoL.prepare (sr);
    chLfoR.prepare (sr);
    chToneL.setCutoff (sr, 6500.0f);
    chToneR.setCutoff (sr, 6500.0f);

    phaserLfo.prepare (sr);
    for (int i = 0; i < 12; ++i) { phL[(size_t) i].reset(); phR[(size_t) i].reset(); }

    flangerLfo.prepare (sr);
    flangerLfoR.prepare (sr);
    flToneL.setCutoff (sr, 7000.0f);
    flToneR.setCutoff (sr, 7000.0f);

    tapeSat.prepare (sr, blockSize, numChannels);
    wowLfo.prepare (sr);
    flutterLfo.prepare (sr);
    tapeHissLp.setCutoff (sr, 7000.0f);

    driftDelay.prepare (sr, 60.0f);
    driftLfoL.prepare (sr);
    driftLfoR.prepare (sr);

    constexpr int maxDelaySamples = 4 * 192000; // 4 s at 192 kHz
    for (auto* d : { &dlyL, &dlyR })
    {
        d->setMaximumDelayInSamples (maxDelaySamples);
        d->prepare ({ sr, (juce::uint32) blockSize, 1 });
        d->reset();
    }

    const int maxWindow = (int) std::ceil (sr * 16.0); // 1 bar at 15 BPM
    revRec.setSize (numChannels, maxWindow, false, true, false);
    revPlay.setSize (numChannels, maxWindow, false, true, false);
    revRec.clear();
    revPlay.clear();

    glBuf.setSize (numChannels, (int) std::ceil (sr * 16.0), false, true, false);
    glBuf.clear();

    preL.prepare ((int) std::ceil (sr * 0.25) + 8);
    preR.prepare ((int) std::ceil (sr * 0.25) + 8);

    // Freeverb comb/allpass lengths at 44.1 kHz, scaled by sample rate.
    static constexpr int baseComb[numCombs] = { 1116, 1188, 1277, 1356, 1422, 1491, 1557, 1617 };
    static constexpr int baseAp[numAllpasses]   = { 556, 441, 341, 225 };
    const double srScale = sr / 44100.0;

    for (int i = 0; i < numCombs; ++i)
    {
        // revSizeScale reaches ~1.98 (hall + max size + modern model) and the
        // right channel adds stereoSpread, so allocate for the real maximum.
        const int len = (int) std::ceil ((double) baseComb[i] * srScale * 2.0)
                      + stereoSpread + 40; // + modulation headroom (see runReverb)
        combL[i].prepare (len);
        combR[i].prepare (len);
        combL[i].clear();
        combR[i].clear();
    }

    for (int i = 0; i < numAllpasses; ++i)
    {
        const int len = (int) std::ceil ((double) baseAp[i] * srScale) + 8;
        apL[i].prepare (len);
        apR[i].prepare (len);
        apL[i].clear();
        apR[i].clear();
    }

    // Plate tank (Dattorro tuning at 29.761 kHz, scaled to the host rate).
    const double plateScale = sr / 29761.0;
    static constexpr int plateDiffBase[4] = { 142, 107, 379, 277 };
    for (int i = 0; i < 4; ++i)
    {
        plateDiffL[i].line.prepare ((int) std::ceil (plateDiffBase[i] * plateScale * 1.6) + 8);
        plateDiffR[i].line.prepare ((int) std::ceil ((plateDiffBase[i] + 23) * plateScale * 1.6) + 8);
    }
    plateModApL.line.prepare ((int) std::ceil (672 * plateScale * 1.6) + 8);
    plateModApR.line.prepare ((int) std::ceil (908 * plateScale * 1.6) + 8);
    plateDelayL.prepare ((int) std::ceil (4453 * plateScale * 2.2) + 8);
    plateDelayR.prepare ((int) std::ceil (4217 * plateScale * 2.2) + 8);
    plateApL.line.prepare ((int) std::ceil (1800 * plateScale * 1.6) + 8);
    plateApR.line.prepare ((int) std::ceil (2656 * plateScale * 1.6) + 8);

    plateBwL.setCutoff (sr, 8500.0f);
    plateBwR.setCutoff (sr, 8500.0f);

    fltEnv.set (sr, 5.0, 80.0);
    fltLfo.prepare (sr);

    eqSat.prepare (sr, blockSize, numChannels);
    revSat.prepare (sr, blockSize, numChannels);

    comp.prepare (sr, numChannels);

    reset();
}

void FxRackEngine::Impl::reset()
{
    chL.reset();
    chR.reset();
    chLfoL.reset();
    chLfoR.reset();
    chToneL.reset();
    chToneR.reset();
    chFbL = chFbR = 0.0f;

    phaserLfo.reset();
    for (int i = 0; i < 12; ++i) { phL[(size_t) i].reset(); phR[(size_t) i].reset(); }
    phFbL = phFbR = 0.0f;

    flL.reset();
    flR.reset();
    flangerLfo.reset();
    flangerLfoR.reset();
    flToneL.reset();
    flToneR.reset();
    flFbL = flFbR = 0.0f;

    tapeL.reset();
    tapeR.reset();
    tapeSat.reset();
    wowLfo.reset();
    flutterLfo.reset();
    tapeHfL.reset();
    tapeHfR.reset();
    tapeBumpL.reset();
    tapeBumpR.reset();
    tapeEnv = 0.0f;
    tapeHissLp.reset();
    tapeSpeedSmoothed = tapeSpeedTarget;
    tapeReadDelay = tapeBaseDelay;
    tapeDropout = tapeDropoutTarget = 1.0f;
    tapeDropoutCounter = 0;
    tapePreEmph.reset();
    tapePostEmph.reset();
    tapeEmphLow.reset();

    driftDelay.reset();
    driftLfoL.reset();
    driftLfoR.reset();
    driftSmoothL = driftSmoothR = 0.0f;

    dlyL.reset();
    dlyR.reset();
    dlyLpL = dlyLpR = 0.0f;
    duckEnv = 0.0f;
    dlyModPhase = 0.0f;
    dlyFbHpL.reset();
    dlyFbHpR.reset();
    dlyFbLpL.reset();
    dlyFbLpR.reset();

    revRec.clear();
    revPlay.clear();
    revRecPos = 0;
    revPlayPosF = -1.0f;
    revPlayFilled = false;

    glBuf.clear();
    glState = GlitchState::idle;
    glCountdown = glSliceLen;
    glRecordPos = glReplayPos = glReplayStart = glRepeatsLeft = 0;
    crushL.reset();
    crushR.reset();

    preL.clear();
    preR.clear();
    for (int i = 0; i < numCombs; ++i)
    {
        combL[i].clear();
        combR[i].clear();
        combDampL[i] = combDampR[i] = 0.0f;
    }
    for (int i = 0; i < numAllpasses; ++i) { apL[i].clear(); apR[i].clear(); }
    shimmerPhase = 0.0f;

    for (int i = 0; i < 4; ++i)
    {
        plateDiffL[i].line.clear();
        plateDiffR[i].line.clear();
    }
    plateModApL.line.clear();
    plateModApR.line.clear();
    plateDelayL.clear();
    plateDelayR.clear();
    plateApL.line.clear();
    plateApR.line.clear();
    plateBwL.reset();
    plateBwR.reset();
    plateDampStateL = plateDampStateR = 0.0f;
    plateFbL = plateFbR = 0.0f;
    plateModPhase = 0.0f;

    revSat.reset();
    revHp.reset();
    revLp.reset();
    revTiltLow.reset();
    revTiltHigh.reset();
    revEqLow.reset();
    revEqHigh.reset();

    fltL1.reset(); fltL2.reset(); fltR1.reset(); fltR2.reset();
    moogL.reset(); moogR.reset();
    m12L.reset(); m12R.reset();
    fltEnv.reset();
    fltLfo.reset();
    fltSeqPhase = 0.0f;
    fltSeqStep = 0;
    fltSeqSmoothed = 0.0f;
    fltCutoffSmoothed = fltCutoffTarget;
    fltCounter = 16;

    eqLow.reset();
    eqLowMid.reset();
    eqHighMid.reset();
    eqHigh.reset();
    eqBand5.reset();
    eqBand6.reset();
    eqHp.reset();
    eqLp.reset();
    eqSat.reset();

    comp.reset();
}

void FxRackEngine::Impl::setParams (const FxParams& np)
{
    p = np;
    bpm = p.bpm > 1.0 ? p.bpm : 120.0;

    setChorusParams();
    setPhaserParams();
    setFlangerParams();
    setTapeParams();
    setDriftParams();
    setDelayParams();
    setReverseParams();
    setGlitchParams();
    setReverbParams();
    setFilterParams();
    setEqParams();
    setCompressorParams();
}

void FxRackEngine::Impl::process (juce::AudioBuffer<float>& buffer)
{
    if (buffer.getNumChannels() < 1 || buffer.getNumSamples() <= 0)
        return;

    if (tempoDirty)
    {
        // Deferred from setTempo(): the tempo-derived lengths live in
        // setParams(), and process() is only reached after prepare().
        tempoDirty = false;
        setParams (p);
    }

    // Chain order follows the UI rack order (kUnitKeys / src/types/synth.ts).
    if (units[(size_t) FxUnit::Chorus].enabled)     runChorus (buffer);
    if (units[(size_t) FxUnit::Phaser].enabled)     runPhaser (buffer);
    if (units[(size_t) FxUnit::Flanger].enabled)    runFlanger (buffer);
    if (units[(size_t) FxUnit::Tape].enabled)       runTape (buffer);
    if (units[(size_t) FxUnit::Drift].enabled)      runDrift (buffer);
    if (units[(size_t) FxUnit::Delay].enabled)      runDelay (buffer);
    if (units[(size_t) FxUnit::Reverse].enabled)    runReverse (buffer);
    if (units[(size_t) FxUnit::Glitch].enabled)     runGlitch (buffer);
    if (units[(size_t) FxUnit::Reverb].enabled)     runReverb (buffer);
    if (units[(size_t) FxUnit::Filter].enabled)     runFilter (buffer);
    if (units[(size_t) FxUnit::Eq].enabled)         runEq (buffer);
    if (units[(size_t) FxUnit::Compressor].enabled) runCompressor (buffer);
}
} // namespace overlay80::fxrack
