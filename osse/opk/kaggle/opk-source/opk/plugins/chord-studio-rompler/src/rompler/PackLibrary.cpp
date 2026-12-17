#include "PackLibrary.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>

namespace romp::packs {
namespace fs = std::filesystem;
namespace {

std::string toLower(std::string text) {
    for (char& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

bool samePath(const fs::path& a, const fs::path& b) {
    return toLower(a.string()) == toLower(b.string());
}

bool isChildOf(const fs::path& child, const fs::path& parent) {
    const std::string c = toLower(child.string());
    const std::string p = toLower(parent.string());
    if (c.size() <= p.size()) return false;
    return c.compare(0, p.size(), p) == 0 &&
           (c[p.size()] == '\\' || c[p.size()] == '/');
}

std::string readTextFile(const fs::path& file) {
    std::ifstream stream(file, std::ios::binary);
    if (!stream) return {};
    std::ostringstream out;
    out << stream.rdbuf();
    return out.str();
}

// Parses the "roots" array of strings from the registry JSON. Deliberately
// small: the registry is written by writeRoots() below, one array of paths.
std::vector<fs::path> parseRoots(const std::string& json) {
    std::vector<fs::path> roots;
    const std::size_t key = json.find("\"roots\"");
    if (key == std::string::npos) return roots;
    const std::size_t open = json.find('[', key);
    if (open == std::string::npos) return roots;
    std::size_t pos = open + 1;

    while (pos < json.size()) {
        while (pos < json.size() && std::isspace(static_cast<unsigned char>(json[pos]))) ++pos;
        if (pos >= json.size() || json[pos] == ']') break;
        if (json[pos] != '"') {
            ++pos;
            continue;
        }
        ++pos;
        std::string value;
        while (pos < json.size() && json[pos] != '"') {
            char c = json[pos++];
            if (c == '\\' && pos < json.size()) {
                const char escaped = json[pos++];
                switch (escaped) {
                    case 'n': value += '\n'; break;
                    case 't': value += '\t'; break;
                    case 'r': value += '\r'; break;
                    case 'b': value += '\b'; break;
                    case 'f': value += '\f'; break;
                    case 'u': {
                        // Keep basic escapes: \uXXXX is decoded to '?' unless
                        // it is plain ASCII, which covers the written format.
                        if (pos + 4 <= json.size()) {
                            const std::string hex = json.substr(pos, 4);
                            pos += 4;
                            const unsigned code = static_cast<unsigned>(std::stoul(hex, nullptr, 16));
                            if (code >= 0x20 && code < 0x7f) value += static_cast<char>(code);
                        }
                        break;
                    }
                    default: value += escaped; break;
                }
            } else {
                value += c;
            }
        }
        if (!value.empty()) roots.emplace_back(value);
        if (pos < json.size()) ++pos; // closing quote
    }
    return roots;
}

std::string escapeJson(const std::string& text) {
    std::string out;
    out.reserve(text.size() + 8);
    for (char c : text) {
        if (c == '\\' || c == '"') {
            out += '\\';
            out += c;
        } else if (static_cast<unsigned char>(c) < 0x20) {
            out += ' ';
        } else {
            out += c;
        }
    }
    return out;
}

std::vector<fs::path> sortedSubfolders(const fs::path& dir) {
    std::vector<fs::path> children;
    std::error_code ec;
    for (fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end;
         !ec && it != end; it.increment(ec)) {
        if (it->is_directory()) children.push_back(it->path());
    }
    std::sort(children.begin(), children.end(),
              [](const fs::path& a, const fs::path& b) { return a.string() < b.string(); });
    return children;
}

} // namespace

std::string audioWildcards() {
    return "*.wav;*.aif;*.aiff;*.flac;*.ogg;*.mp3";
}

bool isAudioFile(const fs::path& file) {
    const std::string ext = toLower(file.extension().string());
    return ext == ".wav" || ext == ".aif" || ext == ".aiff" || ext == ".flac" || ext == ".ogg" ||
           ext == ".mp3";
}

bool isImpulseResponseFolder(const fs::path& dir) {
    const std::string name = toLower(dir.filename().string());
    return name == "ir samples" || name == "irs" || name == "ir";
}

int countAudioFiles(const fs::path& dir, int cap) {
    std::error_code ec;
    if (!fs::is_directory(dir, ec) || cap <= 0) return 0;

    int n = 0;
    for (fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec),
         end;
         !ec && it != end; it.increment(ec)) {
        if (!it->is_regular_file()) continue;
        // Same rule as the browser: impulses are reverb IRs, not notes.
        if (isImpulseResponseFolder(it->path().parent_path())) continue;
        if (!isAudioFile(it->path())) continue;
        if (++n >= cap) break;
    }
    return n;
}

std::vector<fs::path> readRootEntries(const fs::path& registryFile) {
    std::vector<fs::path> roots;
    std::error_code ec;
    if (!fs::is_regular_file(registryFile, ec)) return roots;

    const auto parsed = parseRoots(readTextFile(registryFile));
    for (const auto& dir : parsed) {
        const bool duplicate =
            std::any_of(roots.begin(), roots.end(), [&](const fs::path& r) { return samePath(r, dir); });
        if (!duplicate) roots.push_back(dir);
    }
    return roots;
}

std::vector<fs::path> readRoots(const fs::path& registryFile) {
    std::vector<fs::path> roots;
    // Missing paths are kept in the registry (an unplugged drive must not lose
    // its entry) but skipped when scanning.
    std::error_code ec;
    for (const auto& dir : readRootEntries(registryFile)) {
        if (fs::is_directory(dir, ec)) roots.push_back(dir);
    }
    return roots;
}

void writeRoots(const fs::path& registryFile, const std::vector<fs::path>& roots) {
    std::string json = "{\n  \"roots\": [";
    for (std::size_t i = 0; i < roots.size(); ++i) {
        if (i != 0) json += ',';
        json += "\n    \"";
        json += escapeJson(roots[i].string());
        json += '"';
    }
    json += roots.empty() ? "]\n}\n" : "\n  ]\n}\n";

    std::error_code ec;
    if (!registryFile.parent_path().empty()) fs::create_directories(registryFile.parent_path(), ec);
    std::ofstream stream(registryFile, std::ios::binary | std::ios::trunc);
    if (stream) stream << json;
}

std::vector<PackInfo> scan(const ScanConfig& config) {
    std::vector<PackInfo> result;

    // Paths already listed. Roots may be nested inside each other (or the same
    // folder registered twice by hand), so dedupe by path: a pack must never
    // appear twice in the drawer.
    std::vector<std::string> listed;

    auto isFull = [&] { return static_cast<int>(result.size()) >= config.maxPacks; };

    auto addPack = [&](PackInfo info) {
        const std::string key = toLower(info.path);
        if (std::find(listed.begin(), listed.end(), key) == listed.end()) {
            listed.push_back(key);
            result.push_back(std::move(info));
        }
    };

    std::vector<fs::path> roots = readRoots(config.registryFile);
    std::error_code ec;
    if (fs::is_directory(config.dropInFolder, ec)) {
        const bool duplicate = std::any_of(
            roots.begin(), roots.end(), [&](const fs::path& r) { return samePath(r, config.dropInFolder); });
        if (!duplicate) roots.push_back(config.dropInFolder);
    }

    for (const auto& root : roots) {
        if (isFull()) break;

        const int total = countAudioFiles(root, config.maxSoundsPerPack);
        if (total > 0) {
            addPack({root.filename().string(), "Libraries", "library", root.string(), total, true, 0});
        }

        for (const auto& child : sortedSubfolders(root)) {
            if (isFull()) break;

            const int n = countAudioFiles(child, config.maxSoundsPerPack);
            if (n <= 0) continue;

            addPack({child.filename().string(), root.filename().string(),
                     toLower(child.filename().string()), child.string(), n, false, 1});

            // One level deeper: a category such as "synth" or "FX" often holds
            // several distinct sample sets. Those are the useful banks.
            for (const auto& grandchild : sortedSubfolders(child)) {
                if (isFull()) break;
                const int m = countAudioFiles(grandchild, config.maxSoundsPerPack);
                if (m > 0) {
                    addPack({grandchild.filename().string(), child.filename().string(),
                             toLower(grandchild.filename().string()), grandchild.string(), m, false,
                             2});
                }
            }
        }
    }

    return result;
}

} // namespace romp::packs
