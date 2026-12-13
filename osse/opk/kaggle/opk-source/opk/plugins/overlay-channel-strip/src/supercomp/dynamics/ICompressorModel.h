#pragma once

#include "CompressorTypes.h"

namespace supercomp::dsp {

struct CalibrationProfile; // forward decl; defined in calibration/CalibrationProfile.h

// Contract for all 10 circuit-based models. Implementations MUST be RT-safe in process().
class ICompressorModel {
public:
    virtual ~ICompressorModel() = default;

    [[nodiscard]] virtual ModelId id() const noexcept = 0;
    virtual void prepare(const ProcessSpec& spec) = 0;
    virtual void reset() = 0;
    virtual void setCalibration(const CalibrationProfile& profile) = 0;
    virtual void updateParameters(const ModelParams& params) = 0;

    // Processes audio in-place. sidechain may be null (use internal).
    // Implementations must not allocate, lock, or perform I/O.
    virtual void process(ProcessContext& ctx, MeteringFrame& meters) = 0;

    [[nodiscard]] virtual int latencySamples() const noexcept { return 0; }
};

} // namespace supercomp::dsp
