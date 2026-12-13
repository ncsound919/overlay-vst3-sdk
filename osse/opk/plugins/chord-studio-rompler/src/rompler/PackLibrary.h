#pragma once

// Pack discovery for the rompler's sample library. Ported from the JUCE
// plugin's PackLibrary.h: juce::File -> std::filesystem::path, juce::JSON ->
// the small roots-array parser below.
//
// A "pack" is simply a folder of one-shots. A *root* is a folder the user
// registered. Scanning a root yields the root itself as a Library pack, every
// immediate subfolder that contains audio as a category pack, and one level
// below that (categories often bundle distinct sample sets).

#include <filesystem>
#include <string>
#include <vector>

namespace romp::packs {

struct PackInfo {
    std::string name;
    std::string group; // UI section: "Libraries" for roots
    std::string category;
    std::string path; // absolute folder path
    int numSounds = 0;
    bool isRoot = false;
    int depth = 0; // 0 library root, 1 category, 2 sub-collection
};

struct ScanConfig {
    std::filesystem::path registryFile;
    std::filesystem::path dropInFolder;
    int maxSoundsPerPack = 9999;
    int maxPacks = 512;
};

/** Audio extensions the rompler can discover. */
std::string audioWildcards();

/** True for a path with an audio extension. */
bool isAudioFile(const std::filesystem::path& file);

/** True for convolution-IR folders: reverb impulses, not playable notes. */
bool isImpulseResponseFolder(const std::filesystem::path& dir);

/** Counts decodable files below `dir`, stopping at `cap`. */
int countAudioFiles(const std::filesystem::path& dir, int cap);

/** Every path stored in the registry, existing or not (preserves offline drives). */
std::vector<std::filesystem::path> readRootEntries(const std::filesystem::path& registryFile);

/** Reads existing directories from a registry file. Missing file == no roots. */
std::vector<std::filesystem::path> readRoots(const std::filesystem::path& registryFile);

/** Writes the registry, creating parent folders as needed. */
void writeRoots(const std::filesystem::path& registryFile,
                const std::vector<std::filesystem::path>& roots);

/** Returns the ordered pack list: root packs first, then their categories. */
std::vector<PackInfo> scan(const ScanConfig& config);

} // namespace romp::packs
