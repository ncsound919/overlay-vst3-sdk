#pragma once

// Single source of truth for where the SuperSynth port looks for ROM and
// sample content. Same search order as the original plugin, implemented with
// std::filesystem:
//
//   1. $SUPERSYNTH_ROM_DIR
//   2. $SUPERSYNTH_HOME
//   3. <user app data>/SuperSynth/roms
//   4. a source tree containing docs/rom-manifest.csv
//   5. the working directory and up to eight of its parents
//
// Missing content is not an error: every engine degrades exactly like the
// original (fallback waves, "not loaded" status, empty keymaps).

#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

#include "Support.h"

namespace ss::RomPaths {

namespace detail {

inline std::string environmentVariable(const char* name) {
#if defined(_MSC_VER)
    char* value = nullptr;
    std::size_t size = 0;
    if (_dupenv_s(&value, &size, name) != 0 || value == nullptr) return {};
    std::string out(value);
    std::free(value);
    return out;
#else
    const char* value = std::getenv(name);
    return value == nullptr ? std::string() : std::string(value);
#endif
}

inline File userRoot() {
    const std::string appData = environmentVariable("APPDATA");
    if (appData.empty()) return File();
    return File(std::filesystem::path(appData) / "SuperSynth" / "roms");
}

inline File sourceRoot() {
    std::error_code ec;
    std::filesystem::path dir = std::filesystem::current_path(ec);
    if (ec) return File();
    for (int up = 0; up < 8; ++up) {
        if (std::filesystem::exists(dir / "docs" / "rom-manifest.csv", ec)) return File(dir);
        const auto parent = dir.parent_path();
        if (parent == dir || parent.empty()) break;
        dir = parent;
    }
    return File();
}

} // namespace detail

inline const std::vector<File>& roots() {
    static const std::vector<File> cached = [] {
        std::vector<File> list;
        auto add = [&list](const File& file) {
            if (!file.isDirectory()) return;
            for (const auto& existing : list)
                if (existing == file) return;
            list.push_back(file);
        };
        add(File(detail::environmentVariable("SUPERSYNTH_ROM_DIR")));
        add(File(detail::environmentVariable("SUPERSYNTH_HOME")));
        add(detail::userRoot());
        add(detail::sourceRoot());
        return list;
    }();
    return cached;
}

inline File findDir(const String& relativeDir) {
    for (const auto& root : roots()) {
        const File dir = root.getChildFile(relativeDir);
        if (dir.isDirectory()) return dir;
    }
    std::error_code ec;
    std::filesystem::path base = std::filesystem::current_path(ec);
    if (ec) return File();
    for (int up = 0; up < 8; ++up) {
        const File candidate(base / relativeDir.str());
        if (candidate.isDirectory()) return candidate;
        const auto parent = base.parent_path();
        if (parent == base || parent.empty()) break;
        base = parent;
    }
    return File();
}

inline File findFile(const String& relativeFile) {
    for (const auto& root : roots()) {
        const File file = root.getChildFile(relativeFile);
        if (file.existsAsFile()) return file;
    }
    std::error_code ec;
    std::filesystem::path base = std::filesystem::current_path(ec);
    if (ec) return File();
    for (int up = 0; up < 8; ++up) {
        const File candidate(base / relativeFile.str());
        if (candidate.existsAsFile()) return candidate;
        const auto parent = base.parent_path();
        if (parent == base || parent.empty()) break;
        base = parent;
    }
    return File();
}

} // namespace ss::RomPaths
