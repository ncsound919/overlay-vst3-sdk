#pragma once

#include "../dynamics/CompressorTypes.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace supercomp::dsp {

enum class CalibrationConfidence : uint8_t { High, Medium, Low };

struct CalibrationCaptureRef {
    std::string id;       // stable capture identifier (e.g. golden case id)
    std::string kind;     // transfer | ballistics | thd | spectrum | program-dependency | render | ...
    std::string path;     // repo-relative path to capture artifact
    std::string sha256;   // hex sha256 of capture artifact bytes (optional but recommended)
    std::string notes;
};

struct CalibrationProvenance {
    std::string method;          // documented-spec-default | model-fit | reference-capture | hardware-measured | ...
    bool measured = false;       // true when backed by measured/reference capture data
    std::string date;            // YYYY-MM-DD
    std::vector<std::string> sources;
    std::vector<CalibrationCaptureRef> captures;
    std::string revisionNotes;
};

struct CalibrationProfile {
    int profileVersion = 1;
    ModelId modelId = ModelId::Ua1176;
    std::string revision = "default";
    CalibrationConfidence confidence = CalibrationConfidence::Low;
    OversamplingMode recommendedOversampling = OversamplingMode::X4;

    // Hidden trims / revision-dependent coefficients. Keys are model-specific.
    std::unordered_map<std::string, float> hiddenTrims;
    std::unordered_map<std::string, float> detector;
    std::unordered_map<std::string, float> gainElement;
    std::unordered_map<std::string, float> color;

    std::string notes;
    CalibrationProvenance provenance;
    std::string profileHash; // optional sha256 of canonical profile content/capture bundle

    [[nodiscard]] float trim(std::string_view key, float fallback = 0.0f) const noexcept {
        auto it = hiddenTrims.find(std::string(key));
        return it == hiddenTrims.end() ? fallback : it->second;
    }

    [[nodiscard]] bool hasCaptureKind(std::string_view kind) const noexcept {
        for (const auto& c : provenance.captures) {
            if (c.kind == kind) return true;
        }
        return false;
    }
};

} // namespace supercomp::dsp
