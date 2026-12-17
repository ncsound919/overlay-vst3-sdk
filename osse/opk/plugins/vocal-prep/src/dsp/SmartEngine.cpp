#include "SmartEngine.h"

#include <algorithm>
#include <cmath>

namespace vocalprep
{

namespace
{
constexpr float  kSilenceDb      = -60.0f; // same threshold as the auto gain stage
constexpr float  kDeadbandDb     = 3.0f;
constexpr float  kMinMove        = 0.01f;
constexpr double kUpdateInterval = 2.0;

float clampf (float v, float lo, float hi) noexcept
{
    return v < lo ? lo : (v > hi ? hi : v);
}

// The parameter value a decision would replace (used to avoid pointless
// host automation when the latched value is already in place).
float currentValue (const SmartCurrent& current, SmartParam param) noexcept
{
    switch (param)
    {
        case SmartParam::gain:     return current.gainDb;
        case SmartParam::amount:   return current.amountPct;
        case SmartParam::resDepth: return current.resDepthDb;
        case SmartParam::target:   return current.rideTargetDb;
        case SmartParam::preModel: return (float) current.preModel;
        case SmartParam::preChar:  return current.preChar;
        case SmartParam::count:    break;
    }
    return 0.0f;
}
} // namespace

void SmartEngine::reset() noexcept
{
    clearLatches();
}

void SmartEngine::clearLatches() noexcept
{
    for (auto& latch : latches_)
        latch = Latch {};
    lastUpdateSeconds_ = -1.0e9;
}

bool SmartEngine::hasLatches() const noexcept
{
    for (const auto& latch : latches_)
        if (latch.valid)
            return true;
    return false;
}

const char* SmartEngine::paramId (SmartParam param) noexcept
{
    const int index = (int) param;
    const int numIds = (int) (sizeof (kSmartParamIds) / sizeof (kSmartParamIds[0]));
    return index >= 0 && index < numIds ? kSmartParamIds[(size_t) index] : nullptr;
}

int SmartEngine::decide (const SmartSnapshot& snapshot, const SmartCurrent& current,
                         SmartDecision* out, int maxOut) noexcept
{
    if (out == nullptr || maxOut <= 0)
        return 0;

    int count = 0;
    auto add = [&] (const SmartDecision& decision)
    {
        if (count < maxOut)
            out[count++] = decision;
    };

    const AnalyzerSnapshot& analysis = snapshot.analysis;

    // Gain: mirror the trim the existing InAuto DSP computes. Gain is ignored
    // by the audio path while InAuto is on, so this only keeps the visible
    // control honest.
    if (current.inAuto)
    {
        SmartDecision d;
        d.stage = SmartStage::gain;
        d.param = SmartParam::gain;
        d.measureDb = snapshot.stageLevelDb;

        if (snapshot.stageLevelDb < kSilenceDb)
        {
            d.value = current.gainDb;
            d.reason = SmartReason::levelHeld;
            d.confidence = 0.5f;
        }
        else
        {
            d.value = clampf (current.stageTargetDb - snapshot.stageLevelDb, -24.0f, 24.0f);
            d.reason = SmartReason::levelToTarget;
            d.confidence = 0.9f;
        }
        add (d);
    }

    // NR: more amount as the measured SNR falls, capped at 60 %.
    if (current.nrAuto)
    {
        const float snr = analysis.loudnessDb - analysis.noiseFloorDb;
        const float base = 60.0f * clampf ((30.0f - snr) / 30.0f, 0.0f, 1.0f);
        const float floorTerm = clampf ((analysis.noiseFloorDb + 60.0f) * 0.5f, -5.0f, 10.0f);

        SmartDecision d;
        d.stage = SmartStage::nr;
        d.param = SmartParam::amount;
        d.measureDb = snr;
        d.value = clampf (base + floorTerm, 0.0f, 60.0f);
        d.reason = snr >= 30.0f ? SmartReason::snrHigh : SmartReason::snrLow;
        d.confidence = clampf (0.3f + snr / 40.0f, 0.3f, 1.0f);
        add (d);
    }

    // Resonance: depth scales with the strongest active excess, 6..12 dB.
    if (current.resOn && current.resAdaptive && current.resAutoLatched)
    {
        SmartDecision d;
        d.stage = SmartStage::resonance;
        d.param = SmartParam::resDepth;

        float maxExcess = 0.0f;
        int   numBands  = 0;
        const int num = analysis.numResonances < ResonanceDetector::kMaxBands
                            ? analysis.numResonances
                            : ResonanceDetector::kMaxBands;
        for (int i = 0; i < num; ++i)
        {
            if (! analysis.resonances[i].active)
                continue;
            d.bandHz[(size_t) numBands] = analysis.resonances[i].freqHz;
            ++numBands;
            maxExcess = std::max (maxExcess, analysis.resonances[i].excessDb);
        }

        d.numBands = (std::uint8_t) numBands;
        d.measureDb = maxExcess;

        if (numBands == 0)
        {
            d.value = current.resDepthDb;
            d.reason = SmartReason::noBands;
            d.apply = false;
            d.confidence = 0.3f;
        }
        else
        {
            d.value = clampf (6.0f + 0.5f * (maxExcess - 6.0f), 6.0f, 12.0f);
            d.reason = maxExcess > 18.0f ? SmartReason::bandsCapped : SmartReason::bandsPresent;
            d.confidence = clampf (0.3f + maxExcess / 24.0f, 0.3f, 1.0f);
        }
        add (d);
    }

    // Rider: nudge the target toward -18 dBFS output, half a dB per step.
    if (current.rideAuto)
    {
        const float error = (-18.0f - current.outTrimDb) - snapshot.outputLevelDb;

        SmartDecision d;
        d.stage = SmartStage::rider;
        d.param = SmartParam::target;
        d.measureDb = snapshot.outputLevelDb;

        if (std::fabs (error) >= 3.0f)
        {
            d.value = clampf (current.rideTargetDb + 0.5f * error, -24.0f, 0.0f);
            d.reason = error > 0.0f ? SmartReason::riderBelow : SmartReason::riderAbove;
        }
        else
        {
            d.value = current.rideTargetDb;
            d.reason = SmartReason::riderAtTarget;
        }
        d.confidence = clampf (0.3f + std::fabs (error) / 12.0f, 0.3f, 1.0f);
        add (d);
    }

    // Preamp: suggestion only, never written.
    {
        SmartDecision d;
        d.stage = SmartStage::preamp;
        d.param = SmartParam::preModel;
        d.apply = false;
        d.confidence = 0.5f;
        d.measureDb = analysis.spectralTiltDbPerOct;

        if (analysis.spectralTiltDbPerOct < -3.0f)
        {
            d.value = 1.0f; // Warm
            d.reason = SmartReason::toneDark;
        }
        else if (analysis.spectralTiltDbPerOct > 3.0f)
        {
            d.value = 0.0f; // Clean
            d.reason = SmartReason::toneBright;
        }
        else
        {
            d.value = (float) current.preModel;
            d.reason = SmartReason::toneBalanced;
        }
        add (d);
    }

    return count;
}

SmartSummary SmartEngine::summarize (const SmartSnapshot& snapshot) noexcept
{
    SmartSummary summary;
    summary.levelDb = snapshot.stageLevelDb;
    summary.noiseFloorDb = snapshot.analysis.noiseFloorDb;
    summary.tiltDbPerOct = snapshot.analysis.spectralTiltDbPerOct;
    summary.crestDb = snapshot.analysis.crestDb;

    const int num = snapshot.analysis.numResonances < ResonanceDetector::kMaxBands
                        ? snapshot.analysis.numResonances
                        : ResonanceDetector::kMaxBands;
    summary.numResonances = num;
    for (int i = 0; i < ResonanceDetector::kMaxBands; ++i)
        summary.resonanceHz[(size_t) i] =
            i < num ? snapshot.analysis.resonances[(size_t) i].freqHz : 0.0f;

    return summary;
}

int SmartEngine::update (const SmartSnapshot& snapshot, const SmartCurrent& current,
                         double nowSeconds, SmartDecision* out, bool* moved, int maxOut) noexcept
{
    if (out == nullptr || maxOut <= 0)
        return 0;

    for (int i = 0; i < maxOut; ++i)
        if (moved != nullptr)
            moved[i] = false;

    if (! current.smartOn)
    {
        clearLatches();
        return 0;
    }

    SmartDecision rows[(size_t) SmartStage::count];
    const int numRows = decide (snapshot, current, rows, (int) SmartStage::count);

    bool seen[(size_t) SmartStage::count] = {};
    const bool gateOpen = (nowSeconds - lastUpdateSeconds_) >= kUpdateInterval;
    const bool silent   = snapshot.analysis.rmsDb < kSilenceDb;
    const int  count    = numRows < maxOut ? numRows : maxOut;
    const bool advance  = gateOpen && ! silent;

    for (int i = 0; i < count; ++i)
    {
        const SmartDecision& row = rows[(size_t) i];
        const int stage = (int) row.stage;
        Latch& latch = latches_[(size_t) stage];
        seen[(size_t) stage] = true;

        SmartDecision result = row;

        // Suggestions and "nothing to do" rows carry no latch.
        if (! row.apply)
        {
            latch.valid = false;
            out[i] = result;
            continue;
        }

        // Cadence / silence hold: keep the latched value visible.
        if (! gateOpen || silent)
        {
            if (latch.valid)
                result.value = latch.value;
            out[i] = result;
            continue;
        }

        bool bandChange = false;
        if (row.stage == SmartStage::resonance)
        {
            bandChange = (int) row.numBands != (int) latch.numBands;
            for (int b = 0; ! bandChange && b < (int) row.numBands; ++b)
            {
                bool found = false;
                for (int lb = 0; lb < (int) latch.numBands; ++lb)
                {
                    const float newHz = row.bandHz[(size_t) b];
                    const float oldHz = latch.bandHz[(size_t) lb];
                    if (newHz > 0.0f && oldHz > 0.0f
                        && std::fabs (std::log2 (newHz / oldHz)) <= 1.0f / 3.0f)
                    {
                        found = true;
                        break;
                    }
                }
                if (! found)
                    bandChange = true;
            }
        }

        const bool accept = ! latch.valid
                         || std::fabs (row.measureDb - latch.measureDb) >= kDeadbandDb
                         || bandChange;

        if (! accept)
        {
            result.value = latch.value;
            out[i] = result;
            continue;
        }

        latch.valid = true;
        latch.measureDb = row.measureDb;
        latch.value = row.value;
        latch.numBands = row.numBands;
        for (int b = 0; b < ResonanceDetector::kMaxBands; ++b)
            latch.bandHz[(size_t) b] = row.bandHz[(size_t) b];

        out[i] = result;
        if (moved != nullptr)
            moved[i] = std::fabs (row.value - currentValue (current, row.param)) > kMinMove;
    }

    // A stage whose owner is no longer active loses its latch, so re-enabling
    // the auto starts from a fresh decision.
    for (int s = 0; s < (int) SmartStage::count; ++s)
        if (! seen[(size_t) s])
            latches_[(size_t) s].valid = false;

    if (advance)
        lastUpdateSeconds_ = nowSeconds;

    return count;
}

} // namespace vocalprep
