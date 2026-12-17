#include "ModulationEngine.h"
#include <algorithm>
#include <cstring>

namespace overlay80::mod {

ModulationEngine::ModulationEngine()
{
    for (auto& m : macroValues)
        m.store (0.0f, std::memory_order_relaxed);

    for (auto& s : sourceTelemetry)
        s.store (0.0f, std::memory_order_relaxed);

    for (auto& s : laneStepTelemetry)
        s.store (-1, std::memory_order_relaxed);
}

void ModulationEngine::prepare (double sr, int maxBlock)
{
    sampleRate = sr > 0.0 ? sr : 44100.0;
    maxBlockSize = juce::jmax (1, maxBlock);

    lfo1.setSampleRate (sampleRate);
    lfo2.setSampleRate (sampleRate);

    ModSourceConfig c1; c1.id = ModSourceId::LFO1; c1.label = "LFO 1"; c1.shape = LfoShape::Sine; c1.rate = 28.0f; c1.sync = true; c1.phase = 0.0f;
    ModSourceConfig c2; c2.id = ModSourceId::LFO2; c2.label = "LFO 2"; c2.shape = LfoShape::Tri;  c2.rate = 54.0f; c2.sync = false; c2.phase = 25.0f;
    if (lfo1.getConfig().label.isEmpty()) lfo1.setConfig (c1);
    if (lfo2.getConfig().label.isEmpty()) lfo2.setConfig (c2);

    for (auto& state : laneStates)
        state = LaneState {};

    // No audio runs during prepare, so the audio copy can be filled directly.
    makeAudioConfig (audioConfig);
    configBanks[0] = audioConfig;
    configBanks[1] = audioConfig;
    publishedConfig.store (0, std::memory_order_relaxed);
    publishedVersion.store (0, std::memory_order_relaxed);
    appliedVersion = 0;
    configInUse.store (-1, std::memory_order_relaxed);
    configWriting.store (-1, std::memory_order_relaxed);

    numPublishedLanes = juce::jmin ((int) lanes.size(), maxAudioLanes);
    for (int i = 0; i < numPublishedLanes; ++i)
        publishedLaneIds[(size_t) i] = lanes[(size_t) i].id;

    for (auto& step : laneStepTelemetry)
        step.store (-1, std::memory_order_relaxed);
}

void ModulationEngine::setLfoConfig (const ModSourceConfig& cfg)
{
    auto normalized = cfg;
    normalized.phase = juce::jlimit (0.0f, 100.0f, normalized.phase);
    normalized.rate = juce::jlimit (0.0f, 100.0f, normalized.rate);

    if (normalized.id == ModSourceId::LFO1)
        lfo1.setConfig (normalized);
    else if (normalized.id == ModSourceId::LFO2)
        lfo2.setConfig (normalized);
}

void ModulationEngine::setLfoNumbers (ModSourceId id, float rate0to100, float phase0to100,
                                      bool sync, int shapeIndex) noexcept
{
    auto& lfo = (id == ModSourceId::LFO2) ? lfo2 : lfo1;
    lfo.setNumbers (rate0to100, phase0to100, sync, shapeIndex);
}

void ModulationEngine::setMacro (const juce::String& macroId, float value0to100)
{
    int index = -1;
    if (macroId == "MACRO1") index = 0;
    else if (macroId == "MACRO2") index = 1;
    else if (macroId == "MACRO3") index = 2;
    else if (macroId == "MACRO4") index = 3;

    if (index >= 0)
        setMacro (index, value0to100);
}

void ModulationEngine::setMacro (int macroIndex0to3, float value0to100) noexcept
{
    if (macroIndex0to3 < 0 || macroIndex0to3 > 3)
        return;

    macroValues[(size_t) macroIndex0to3].store (clamp01 (value0to100 / 100.0f),
                                                 std::memory_order_relaxed);
}

void ModulationEngine::setMacros (const std::vector<MacroControl>& macros)
{
    for (const auto& m : macros)
        setMacro (m.id, m.value);
}

void ModulationEngine::setRoutings (std::vector<ModulationRouting> r)
{
    matrix.setRoutings (std::move (r));
    publishAudioConfig();
}

void ModulationEngine::upsertRouting (const ModulationRouting& r)
{
    matrix.upsert (r);
    publishAudioConfig();
}

void ModulationEngine::removeRouting (const juce::String& routingId)
{
    matrix.removeById (routingId);
    publishAudioConfig();
}

void ModulationEngine::toggleRoutingEnabled (const juce::String& routingId)
{
    auto copy = matrix.getRoutings();
    for (auto& r : copy)
    {
        if (r.id == routingId)
        {
            r.enabled = ! r.enabled;
            break;
        }
    }
    matrix.setRoutings (std::move (copy));
    publishAudioConfig();
}

void ModulationEngine::setAutomationLanes (std::vector<AutomationLane> newLanes)
{
    lanes = std::move (newLanes);
    publishAudioConfig();
}

void ModulationEngine::upsertAutomationLane (const AutomationLane& lane)
{
    for (auto& existing : lanes)
    {
        if (existing.id == lane.id || existing.paramKey == lane.paramKey)
        {
            existing = lane;
            publishAudioConfig();
            return;
        }
    }

    lanes.push_back (lane);
    publishAudioConfig();
}

void ModulationEngine::removeAutomationLane (const juce::String& laneId)
{
    lanes.erase (std::remove_if (lanes.begin(), lanes.end(),
                                 [&] (const auto& l) { return l.id == laneId; }),
                 lanes.end());
    publishAudioConfig();
}

void ModulationEngine::setModWheel (float value01)
{
    // Visible through getSourceValues() until the next block; the block
    // context is authoritative. Atomic, so it cannot race the audio thread.
    sourceTelemetry[5].store (clamp01 (value01), std::memory_order_relaxed);
}

void ModulationEngine::setLastVelocity (float value01)
{
    sourceTelemetry[4].store (clamp01 (value01), std::memory_order_relaxed);
}

void ModulationEngine::setEnv2 (float value01)
{
    sourceTelemetry[3].store (clamp01 (value01), std::memory_order_relaxed);
}

std::vector<ModulationRouting> ModulationEngine::getRoutingsCopy() const
{
    return matrix.getRoutings();
}

std::vector<AutomationLane> ModulationEngine::getLanesCopy() const
{
    return lanes;
}

void ModulationEngine::setKey (char (&destination)[maxKeyLength], const juce::String& text) noexcept
{
    const int length = juce::jmin (maxKeyLength - 1, text.length());
    std::memcpy (destination, text.toRawUTF8(), (size_t) length);
    destination[(size_t) length] = '\0';
}

void ModulationEngine::makeAudioConfig (AudioConfig& destination) const
{
    const auto& routings = matrix.getRoutings();
    destination.numRoutings = juce::jmin ((int) routings.size(), maxAudioRoutings);

    for (int i = 0; i < destination.numRoutings; ++i)
    {
        const auto& source = routings[(size_t) i];
        auto& target = destination.routings[(size_t) i];
        target.source = (int) source.source;
        target.depth = source.depth;
        target.enabled = source.enabled;
        setKey (target.key, source.targetParamKey);
    }

    destination.numLanes = juce::jmin ((int) lanes.size(), maxAudioLanes);

    for (int i = 0; i < destination.numLanes; ++i)
    {
        const auto& source = lanes[(size_t) i];
        auto& target = destination.lanes[(size_t) i];
        target.enabled = source.enabled;
        target.rateDiv = (int) source.rateDiv;
        target.steps = source.steps;
        setKey (target.key, source.paramKey);
    }
}

void ModulationEngine::publishAudioConfig()
{
    AudioConfig next;
    makeAudioConfig (next);

    numPublishedLanes = next.numLanes;
    for (int i = 0; i < numPublishedLanes; ++i)
        publishedLaneIds[(size_t) i] = lanes[(size_t) i].id;

    // Announce the back bank, then wait (message thread only) until the audio
    // thread has released it. The audio thread never waits.
    const int back = 1 - publishedConfig.load (std::memory_order_seq_cst);
    configWriting.store (back, std::memory_order_seq_cst);

    while (configInUse.load (std::memory_order_seq_cst) == back)
        juce::Thread::yield();

    configBanks[(size_t) back] = next;
    publishedConfig.store (back, std::memory_order_seq_cst);
    configWriting.store (-1, std::memory_order_seq_cst);

    // Distinguish "a new edit arrived" from "the edit landed on the bank the
    // audio thread already applied". Two publishes between blocks reuse that
    // bank, so the bank index alone must never mean "nothing new".
    publishedVersion.fetch_add (1, std::memory_order_release);
}

void ModulationEngine::beginAudioBlock() noexcept
{
    const int version = publishedVersion.load (std::memory_order_acquire);

    if (version == appliedVersion)
        return;

    const int bank = publishedConfig.load (std::memory_order_seq_cst);
    configInUse.store (bank, std::memory_order_seq_cst);

    if (configWriting.load (std::memory_order_seq_cst) == bank)
    {
        // A publish is in progress. Keep the current audio config for one more
        // block instead of waiting; the unapplied version retries next block.
        configInUse.store (-1, std::memory_order_seq_cst);
        return;
    }

    audioConfig = configBanks[(size_t) bank];
    appliedVersion = version;
    configInUse.store (-1, std::memory_order_seq_cst);
}

void ModulationEngine::processBlock (const ModContext& ctx)
{
    beginAudioBlock();

    // Update LFOs.
    sources.lfo1 = lfo1.processBlock (ctx);
    sources.lfo2 = lfo2.processBlock (ctx);

    // Macros (0..1).
    sources.macro1 = macroValues[0].load (std::memory_order_relaxed);
    sources.macro2 = macroValues[1].load (std::memory_order_relaxed);
    sources.macro3 = macroValues[2].load (std::memory_order_relaxed);
    sources.macro4 = macroValues[3].load (std::memory_order_relaxed);

    // MIDI/global sources come from the audio context (mod wheel, velocity,
    // envelope 2), so routings targeting them hear the live performance.
    sources.modWheel = clamp01 (ctx.modWheel);
    sources.velocity = clamp01 (ctx.lastVelocity);
    sources.env2 = clamp01 (ctx.env2);

    // Lanes. The last active lane is the STEP source (same as before).
    float step = 0.0f;

    for (int i = 0; i < audioConfig.numLanes; ++i)
    {
        const auto& lane = audioConfig.lanes[(size_t) i];
        auto& state = laneStates[(size_t) i];

        if (! lane.enabled)
        {
            state.current = 0.0f;
            state.step = -1;
            laneStepTelemetry[(size_t) i].store (-1, std::memory_order_relaxed);
            continue;
        }

        constexpr int stepCount = 16;
        const auto rateDiv = (RateDiv) lane.rateDiv;
        int currentStep = 0;

        if (ctx.hasTransport)
        {
            const double qnPerStep = rateDivToQuarterNotes (rateDiv);
            const double pos = juce::jmax (0.0, ctx.ppqPosition);
            currentStep = ((int) std::floor (pos / juce::jmax (0.001, qnPerStep))) % stepCount;
        }
        else
        {
            state.phaseSamples += (double) juce::jmax (1, ctx.blockSize);
            const double secondsPerStep = rateDivToQuarterNotes (rateDiv)
                                          / juce::jmax (1.0, ctx.bpm / 60.0);
            const double samplesPerStep = juce::jmax (1.0, secondsPerStep * sampleRate);
            currentStep = ((int) std::floor (state.phaseSamples / samplesPerStep)) % stepCount;
        }

        state.step = (currentStep + stepCount) % stepCount;
        state.current = juce::jlimit (0.0f, 1.0f,
                                      lane.steps[(size_t) state.step] / 100.0f);
        step = state.current;

        laneStepTelemetry[(size_t) i].store (state.step, std::memory_order_relaxed);
    }

    for (int i = audioConfig.numLanes; i < maxAudioLanes; ++i)
        laneStepTelemetry[(size_t) i].store (-1, std::memory_order_relaxed);

    sources.step = step;

    storeSourceTelemetry();
}

float ModulationEngine::laneContribution (juce::StringRef targetParamKey,
                                          float rangeMin,
                                          float rangeMax) const noexcept
{
    const float fullRange = rangeMax - rangeMin;
    if (fullRange <= 0.0f) return 0.0f;

    float offset = 0.0f;

    for (int i = 0; i < audioConfig.numLanes; ++i)
    {
        const auto& lane = audioConfig.lanes[(size_t) i];
        if (! lane.enabled) continue;
        if (std::strncmp (lane.key, targetParamKey.text, maxKeyLength) != 0) continue;

        // Lane steps are absolute 0..100 values in the UI. Convert to an offset
        // around center (50 => no offset), so lanes and matrix can co-exist.
        const float centered = (laneStates[(size_t) i].current - 0.5f) * 2.0f;
        offset += centered * 0.5f * fullRange;
    }

    return offset;
}

float ModulationEngine::getModulatedValue (juce::StringRef targetParamKey,
                                           float baseValue,
                                           float rangeMin,
                                           float rangeMax) const
{
    const float fullRange = rangeMax - rangeMin;
    float value = baseValue;

    if (fullRange > 0.0f)
    {
        float offset = 0.0f;

        for (int i = 0; i < audioConfig.numRoutings; ++i)
        {
            const auto& r = audioConfig.routings[(size_t) i];
            if (! r.enabled) continue;
            if (std::strncmp (r.key, targetParamKey.text, maxKeyLength) != 0) continue;

            const float src = sourceValue (sources, (ModSourceId) r.source);
            const float depthNorm = juce::jlimit (-1.0f, 1.0f, r.depth / 100.0f);
            offset += src * depthNorm * fullRange;
        }

        value = juce::jlimit (rangeMin, rangeMax, baseValue + offset);
    }

    value += laneContribution (targetParamKey, rangeMin, rangeMax);

    return juce::jlimit (rangeMin, rangeMax, value);
}

float ModulationEngine::getModulated0to100 (juce::StringRef targetParamKey, float baseValue) const
{
    return getModulatedValue (targetParamKey, baseValue, 0.0f, 100.0f);
}

bool ModulationEngine::hasRoutingTargetPrefix (juce::StringRef prefix) const noexcept
{
    const int prefixLength = prefix.length();

    if (prefixLength <= 0)
        return audioConfig.numRoutings > 0;

    for (int i = 0; i < audioConfig.numRoutings; ++i)
    {
        const auto& r = audioConfig.routings[(size_t) i];

        if (! r.enabled)
            continue;

        if (std::strncmp (r.key, prefix, (size_t) juce::jmin (prefixLength, maxKeyLength)) == 0)
            return true;
    }

    return false;
}

void ModulationEngine::storeSourceTelemetry() noexcept
{
    sourceTelemetry[0].store (sources.lfo1, std::memory_order_relaxed);
    sourceTelemetry[1].store (sources.lfo2, std::memory_order_relaxed);
    sourceTelemetry[2].store (sources.step, std::memory_order_relaxed);
    sourceTelemetry[3].store (sources.env2, std::memory_order_relaxed);
    sourceTelemetry[4].store (sources.velocity, std::memory_order_relaxed);
    sourceTelemetry[5].store (sources.modWheel, std::memory_order_relaxed);
    sourceTelemetry[6].store (sources.macro1, std::memory_order_relaxed);
    sourceTelemetry[7].store (sources.macro2, std::memory_order_relaxed);
    sourceTelemetry[8].store (sources.macro3, std::memory_order_relaxed);
    sourceTelemetry[9].store (sources.macro4, std::memory_order_relaxed);
}

SourceValues ModulationEngine::loadSourceTelemetry() const noexcept
{
    SourceValues v;
    v.lfo1 = sourceTelemetry[0].load (std::memory_order_relaxed);
    v.lfo2 = sourceTelemetry[1].load (std::memory_order_relaxed);
    v.step = sourceTelemetry[2].load (std::memory_order_relaxed);
    v.env2 = sourceTelemetry[3].load (std::memory_order_relaxed);
    v.velocity = sourceTelemetry[4].load (std::memory_order_relaxed);
    v.modWheel = sourceTelemetry[5].load (std::memory_order_relaxed);
    v.macro1 = sourceTelemetry[6].load (std::memory_order_relaxed);
    v.macro2 = sourceTelemetry[7].load (std::memory_order_relaxed);
    v.macro3 = sourceTelemetry[8].load (std::memory_order_relaxed);
    v.macro4 = sourceTelemetry[9].load (std::memory_order_relaxed);
    return v;
}

SourceValues ModulationEngine::getSourceValues() const noexcept
{
    return loadSourceTelemetry();
}

float ModulationEngine::getLfoValue (ModSourceId id) const noexcept
{
    return sourceValue (loadSourceTelemetry(), id);
}

int ModulationEngine::getLaneCurrentStep (const juce::String& laneId) const noexcept
{
    for (int i = 0; i < numPublishedLanes; ++i)
        if (publishedLaneIds[(size_t) i] == laneId)
            return laneStepTelemetry[(size_t) i].load (std::memory_order_relaxed);

    return -1;
}

const ModSourceConfig& ModulationEngine::getLfoConfigRef (ModSourceId id) const noexcept
{
    return (id == ModSourceId::LFO2) ? lfo2.getConfig() : lfo1.getConfig();
}

ModSourceConfig ModulationEngine::getLfoConfig (ModSourceId id) const
{
    auto cfg = getLfoConfigRef (id);
    const auto& lfo = (id == ModSourceId::LFO2) ? lfo2 : lfo1;

    // Merge the numbers the audio thread uses, so host automation shows up.
    cfg.rate = lfo.getRate();
    cfg.phase = lfo.getPhase();
    cfg.sync = lfo.getSync();
    cfg.shape = lfo.getShape();
    return cfg;
}

ModulationRouting ModulationEngine::makeRouting (ModSourceId source,
                                                 const juce::String& targetParamKey,
                                                 const juce::String& targetLabel,
                                                 float depth)
{
    ModulationRouting r;
    r.id = "mod-" + juce::Uuid().toString().substring (0, 8);
    r.source = source;
    r.targetParamKey = targetParamKey;
    r.targetLabel = targetLabel;
    r.depth = depth;
    r.enabled = true;
    return r;
}

} // namespace overlay80::mod
