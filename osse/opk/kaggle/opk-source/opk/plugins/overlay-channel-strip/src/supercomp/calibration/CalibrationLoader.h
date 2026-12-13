#pragma once

#include "CalibrationProfile.h"

#include <string>
#include <string_view>
#include <vector>

namespace supercomp::dsp {

struct CalibrationDiagnostic {
    enum class Level { Warning, Error };
    Level level = Level::Warning;
    std::string message;
};

struct CalibrationLoadResult {
    CalibrationProfile profile;
    std::vector<CalibrationDiagnostic> diagnostics;
    bool ok = false;
};

// Off-audio-thread JSON loader/validator for calibration profiles (lock §5).
// RT rule: do not call from processBlock. Parse/validate here, then swap immutable profile.
class CalibrationLoader {
public:
    [[nodiscard]] static CalibrationLoadResult loadFromJson(std::string_view jsonText);
    [[nodiscard]] static std::vector<CalibrationDiagnostic> validate(const CalibrationProfile& profile);
    [[nodiscard]] static CalibrationProfile defaultProfile(ModelId modelId);

    // Deterministic content hashing for capture/provenance validation (off audio thread).
    [[nodiscard]] static std::string sha256Hex(std::string_view data);
    [[nodiscard]] static std::string sha256FileHex(const std::string& path);
};

} // namespace supercomp::dsp
