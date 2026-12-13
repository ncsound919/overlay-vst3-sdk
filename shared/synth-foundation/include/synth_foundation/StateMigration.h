#pragma once

#include <cstdint>
#include <functional>

namespace synth_foundation {

struct MigrationStep {
    int fromVersion = 0;
    int toVersion = 0;
    // Returns true on success. Payload is opaque to keep this header generic;
    // synths can pass a struct containing ValueTree/XML/JSON references.
    std::function<bool(void* payload)> migrate;
};

// Applies migration steps in order while currentVersion < targetVersion.
// Steps must form a valid forward path. No I/O, but migrate callbacks may do
// work; do not call from audio thread.
inline bool migrateState(int& currentVersion, int targetVersion,
                         const MigrationStep* steps, size_t stepCount,
                         void* payload) noexcept {
    if (currentVersion == targetVersion) return true;
    if (currentVersion > targetVersion) return false;

    int guard = 0;
    while (currentVersion < targetVersion && guard++ < 64) {
        bool advanced = false;
        for (size_t i = 0; i < stepCount; ++i) {
            const auto& s = steps[i];
            if (s.fromVersion != currentVersion) continue;
            if (s.toVersion <= currentVersion) return false;
            if (!s.migrate) return false;
            bool ok = false;
            try { ok = s.migrate(payload); }
            catch (...) { return false; }
            if (!ok) return false;
            currentVersion = s.toVersion;
            advanced = true;
            break;
        }
        if (!advanced) return false;
    }
    return currentVersion == targetVersion;
}

} // namespace synth_foundation
