#pragma once

// Rompler one-shot catalog for the audition layer.
//
// The bank is a folder tree of WAV one-shots (E:\Soundbanks\Rompler): every
// top-level folder is a category and every WAV below it is a candidate. The
// scan is sorted and deterministic, so an index is a stable pick within one
// bank. Category 0 is the automatic mode: pitched bell material across the
// whole bank, which is what the seed alone selected before the pickers
// existed. A missing bank is not an error - it leaves the synth-only patch.

#include <algorithm>
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace opk::plugins::rompler {

struct Entry {
    std::string category;
    std::string path;
};

class Bank {
  public:
    /// Rescans `root` for WAV files grouped by their top-level folder.
    void scan(const std::string& root) {
        entries_.clear();
        categories_.clear();
        try {
            namespace fs = std::filesystem;
            const fs::path bank{root};
            std::error_code error;
            if (!fs::is_directory(bank, error)) return;

            std::vector<std::string> categories;
            for (const auto& entry : fs::recursive_directory_iterator(
                     bank, fs::directory_options::skip_permission_denied, error)) {
                if (!entry.is_regular_file(error)) continue;
                const std::string extension = entry.path().extension().string();
                if (extension != ".wav" && extension != ".WAV") continue;
                const fs::path relative = entry.path().lexically_relative(bank);
                const std::string category =
                    relative.has_parent_path() ? relative.begin()->string() : std::string{};
                entries_.push_back(Entry{category, entry.path().string()});
                categories.push_back(category);
            }
            std::sort(entries_.begin(), entries_.end(), [](const Entry& a, const Entry& b) {
                return a.path < b.path;
            });
            std::sort(categories.begin(), categories.end());
            categories.erase(std::unique(categories.begin(), categories.end()),
                             categories.end());
            categories_ = std::move(categories);
        } catch (...) {
            // A partially scanned bank is still usable; a broken one is not fatal.
        }
    }

    bool empty() const noexcept { return entries_.empty(); }
    int categoryCount() const noexcept { return static_cast<int>(categories_.size()); }

    std::string_view categoryName(int index) const noexcept {
        if (index < 0 || index >= categoryCount()) return {};
        return categories_[static_cast<std::size_t>(index)];
    }

    /// Resolves a pick. `category` 0 is automatic (bells, the seed's choice),
    /// 1..categoryCount() is a folder. `pick` 0 follows the seed, 1.. walks
    /// the chosen folder's sorted files. Returns an empty path when nothing
    /// matches (missing bank, empty folder, no bells).
    std::string resolve(int category, int pick, int seed) const {
        std::vector<const Entry*> candidates;
        if (category > 0 && category <= categoryCount()) {
            const std::string_view name = categoryName(category - 1);
            for (const Entry& entry : entries_) {
                if (entry.category == name) candidates.push_back(&entry);
            }
        } else {
            // Bells are pitched and blend under the progression; skip the
            // noise/FX material a random pick could otherwise land on.
            for (const Entry& entry : entries_) {
                const std::string& text = entry.path;
                if (text.find("bell") != std::string::npos ||
                    text.find("Bell") != std::string::npos) {
                    candidates.push_back(&entry);
                }
            }
        }
        if (candidates.empty()) return {};
        const std::size_t count = candidates.size();
        const std::size_t index =
            pick > 0 ? static_cast<std::size_t>(pick - 1) % count
                     : static_cast<std::size_t>(seed > 0 ? seed : 1) % count;
        return candidates[index]->path;
    }

  private:
    std::vector<Entry> entries_;
    std::vector<std::string> categories_;
};

} // namespace opk::plugins::rompler
