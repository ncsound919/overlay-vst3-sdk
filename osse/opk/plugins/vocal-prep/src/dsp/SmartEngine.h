#pragma once

#include <cstdint>
#include <type_traits>

#include "Analyzer.h"
#include "Ids.h"
#include "ResonanceDetector.h"

namespace vocalprep
{

// ---------------------------------------------------------------------------
// Smart decision engine: a JUCE-free policy layer that turns the analyzer
// snapshot into parameter decisions. The processor owns the parameters and
// the latching state; this header only describes the data and the rules.
// ---------------------------------------------------------------------------

enum class SmartStage : std::uint8_t
{
    gain = 0,
    nr,
    resonance,
    rider,
    preamp,
    count
};

enum class SmartParam : std::uint8_t
{
    gain = 0,
    amount,
    resDepth,
    target,
    preModel,
    preChar,
    count
};

// Closed enum: telemetry formats it, so no heap string ever crosses the
// audio/engine boundary.
enum class SmartReason : std::uint8_t
{
    levelToTarget = 0,
    levelHeld,
    snrHigh,
    snrLow,
    bandsPresent,
    bandsCapped,
    noBands,
    riderAbove,
    riderBelow,
    riderAtTarget,
    toneDark,
    toneBright,
    toneBalanced
};

enum class SmartState : std::uint8_t
{
    listening = 0,
    decided,
    manual
};

// The four continuously owned controls (§5.2). Resonance has no ResAuto
// parameter: ResOn + Adaptive stands in for it.
enum class SmartOwner : std::uint8_t
{
    gain = 0,
    nr,
    resonance,
    rider,
    count
};

struct SmartOwnerEntry
{
    SmartOwner  owner;
    const char* autoId;  // nullptr when the auto is implicit (resonance)
    const char* ownedId; // the parameter the engine may rewrite
};

// Single owner table shared by the engine, the processor and the
// completeness test: no parameter may appear twice.
inline constexpr SmartOwnerEntry kSmartOwners[] = {
    { SmartOwner::gain,      ids::InAuto, ids::Gain   },
    { SmartOwner::nr,        ids::NrAuto, ids::Amount },
    { SmartOwner::resonance, nullptr,     ids::ResDepth },
    { SmartOwner::rider,     ids::RideAuto, ids::Target },
};
inline constexpr int kNumSmartOwners = (int) (sizeof (kSmartOwners) / sizeof (kSmartOwners[0]));

// SmartParam -> parameter id (used for the engine write and telemetry).
inline constexpr const char* kSmartParamIds[] = {
    ids::Gain, ids::Amount, ids::ResDepth, ids::Target, ids::PreModel, ids::PreChar,
};

// One analysis hop handed from the audio thread to the timer. Fixed arrays
// only: trivially copyable so it can cross an SPSC buffer without a lock.
struct SmartSnapshot
{
    AnalyzerSnapshot analysis {};        // levels, floor, tilt, resonance list
    float            stageLevelDb = -100.0f; // ~1 s input average (stageEnv)
    float            outputLevelDb = -100.0f; // ~1 s post-OutTrim RMS
    float            riderGainDb = 0.0f;
    std::uint32_t    serial = 0;          // increments per publish
};

static_assert (std::is_trivially_copyable<SmartSnapshot>::value,
               "SmartSnapshot must stay POD for the lock-free hand-off");

// The parameter side of a decision, read from the APVTS on the message thread.
struct SmartCurrent
{
    bool  smartOn = false, inAuto = false, nrAuto = false, rideAuto = false;
    bool  resOn = false, resAdaptive = true, resAutoLatched = false;
    float gainDb = 0.0f, stageTargetDb = -18.0f, outTrimDb = 0.0f;
    float amountPct = 50.0f, floorPct = 5.0f;
    float resDepthDb = 12.0f, resSensDb = 6.0f, resMixPct = 100.0f;
    float rideTargetDb = -18.0f, rideRangeDb = 12.0f, rideAmountPct = 100.0f;
    int   preModel = 1;
    float preChar = 35.0f;
};

// One row of the decision panel. value is the proposed parameter value;
// apply is false for suggestions (preamp, "no bands") that are never written.
struct SmartDecision
{
    SmartStage   stage = SmartStage::gain;
    SmartParam   param = SmartParam::gain;
    float        value = 0.0f;
    float        measureDb = 0.0f; // the latch key (level, SNR, excess, output)
    float        confidence = 0.0f;
    SmartReason  reason = SmartReason::levelToTarget;
    bool         apply = true;
    std::uint8_t numBands = 0;
    float        bandHz[ResonanceDetector::kMaxBands] {};
};

// Overall analysis for the decision panel.
struct SmartSummary
{
    float levelDb = -100.0f;
    float noiseFloorDb = -100.0f;
    float tiltDbPerOct = 0.0f;
    float crestDb = 0.0f;
    int   numResonances = 0;
    float resonanceHz[ResonanceDetector::kMaxBands] {};
};

// Pure policy + the latch state machine. decide() and summarize() are
// stateless; update() adds the 2 s cadence, the 3 dB deadband, the band-set
// check and the silence hold. No JUCE, no allocation, no locks.
class SmartEngine
{
public:
    static constexpr int kMaxDecisions = (int) SmartStage::count;

    void reset() noexcept;         // constructor / prepareToPlay
    void clearLatches() noexcept;  // resmart, Smart on/off
    bool hasLatches() const noexcept;

    static int decide (const SmartSnapshot& snapshot, const SmartCurrent& current,
                       SmartDecision* out, int maxOut) noexcept;
    static SmartSummary summarize (const SmartSnapshot& snapshot) noexcept;
    static const char* paramId (SmartParam param) noexcept;

    int update (const SmartSnapshot& snapshot, const SmartCurrent& current, double nowSeconds,
                SmartDecision* out, bool* moved, int maxOut) noexcept;

private:
    struct Latch
    {
        bool         valid = false;
        float        measureDb = 0.0f;
        float        value = 0.0f;
        std::uint8_t numBands = 0;
        float        bandHz[ResonanceDetector::kMaxBands] {};
    };

    Latch  latches_[(size_t) SmartStage::count] {};
    double lastUpdateSeconds_ = -1.0e9;
};

} // namespace vocalprep
