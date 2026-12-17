#pragma once
// Shared EQ band vocabulary. Kept in its own header so the hardware profile
// table (EqHardware.h) and the eight-band engine can both use it.

namespace vocalprep {

enum class EqBandType : int {
    Bell = 0,
    LowShelf,
    HighShelf,
    LowCut12,
    LowCut24,
    HighCut12,
    HighCut24,
    Notch,
    Count
};

struct EqBandSettings {
    bool on = false;
    EqBandType type = EqBandType::Bell;
    float freq = 1000.0f;
    float gainDb = 0.0f;
    float q = 0.707f;
    // Per-band dynamics: pull the band toward flat when its level is hot.
    bool dynOn = false;
    float dynThresholdDb = -24.0f;
    float dynRatio = 4.0f;
    float dynRangeDb = 12.0f;
};

} // namespace vocalprep
