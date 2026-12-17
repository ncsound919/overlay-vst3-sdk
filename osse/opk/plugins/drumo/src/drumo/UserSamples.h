#pragma once

// User one-shot bank: WAV files loaded from a folder the user points DrumO at.
// The factory bank stays embedded; this is an override layer for the 16 drum
// pads (pad N plays the Nth file, sorted by name). Loading happens on the
// message thread; the audio thread only reads immutable generations.

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "Pattern.h"
#include "SampleBank.h"
#include "WavLoad.h"

namespace drumo {

// User-loaded slots: 16 drum pads + the 8 FX pads.
inline constexpr int kNumUserPads = kNumPads + bank::kNumFxPads;
// First user slot of the FX bank (16).
inline constexpr int kFxSlotBase = kNumPads;

struct UserSampleBank {
    // Owns the PCM; views point into it. The bank is heap-allocated once and
    // never mutated after creation, so the pointers stay valid for its life.
    std::array<std::vector<std::int16_t>, kNumUserPads> pcm;
    std::array<SampleView, kNumUserPads> views;
    std::array<std::string, kNumUserPads> names;
    std::uint64_t generation = 0;
    int loadedPads = 0;
};

inline std::filesystem::path pathFromUtf8(const std::string& text) {
    const auto bytes = reinterpret_cast<const char8_t*>(text.data());
    return std::filesystem::path(std::u8string(bytes, bytes + text.size()));
}

inline std::string pathToUtf8(const std::filesystem::path& path) {
    const std::u8string text = path.u8string();
    return std::string(reinterpret_cast<const char*>(text.data()), text.size());
}

// Sorted *.wav files of `folder` (non-recursive, case-insensitive extension).
// An empty list with an error means the folder could not be read.
inline std::vector<std::filesystem::path> listWavFolder(const std::string& folder,
                                                       std::string* error) {
    if (error != nullptr) error->clear();
    const std::filesystem::path root = pathFromUtf8(folder);
    std::error_code ec;
    if (root.empty() || !std::filesystem::is_directory(root, ec)) {
        if (error != nullptr) *error = "not a folder";
        return {};
    }

    std::vector<std::filesystem::path> files;
    for (const auto& entry : std::filesystem::directory_iterator(root, ec)) {
        if (!entry.is_regular_file()) continue;
        std::string ext = entry.path().extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (ext == ".wav") files.push_back(entry.path());
    }
    if (ec) {
        if (error != nullptr) *error = "cannot read folder";
        return {};
    }
    std::sort(files.begin(), files.end(), [](const auto& a, const auto& b) {
        std::string left = a.filename().string();
        std::string right = b.filename().string();
        std::transform(left.begin(), left.end(), left.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        std::transform(right.begin(), right.end(), right.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return left < right;
    });
    return files;
}

// Scans `folder` for *.wav (case-insensitive), sorts by file name and maps the
// first kNumPads playable files to the drum pads 1..16. Files that fail to
// decode are skipped. Returns nullptr when the folder has no usable WAV.
inline std::unique_ptr<UserSampleBank> loadUserFolder(const std::string& folder,
                                                      std::string* error) {
    if (error != nullptr) error->clear();
    const auto files = listWavFolder(folder, error);
    if (files.empty()) {
        if (error != nullptr && error->empty()) *error = "no WAV files";
        return nullptr;
    }

    auto bank = std::make_unique<UserSampleBank>();
    for (std::size_t i = 0; i < files.size() && i < static_cast<std::size_t>(kNumPads); ++i) {
        LoadedWav wav;
        if (!loadWavMono16(files[i], wav)) continue;
        const auto pad = static_cast<std::size_t>(i);
        bank->pcm[pad] = std::move(wav.pcm);
        bank->views[pad] = {bank->pcm[pad].data(),
                            static_cast<std::uint32_t>(bank->pcm[pad].size()), wav.sampleRate,
                            0.0f};
        bank->names[pad] = pathToUtf8(files[i].filename());
        bank->loadedPads += 1;
    }
    if (bank->loadedPads == 0) {
        if (error != nullptr) *error = "no playable WAV files";
        return nullptr;
    }
    return bank;
}

}  // namespace drumo
