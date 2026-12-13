#include "selfsynth/harness/harness.hpp"
#include "selfsynth/music/chord.hpp"
#include "selfsynth/music/key.hpp"
#include "selfsynth/music/progression.hpp"
#include "selfsynth/music/theory.hpp"
#include "selfsynth/music/voicing.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace selfsynth::music;

// Folders that are not genre packs: the compiled reference pack (no seed
// tables) and the user-local drum manifest. Every other folder is a genre
// pack and must carry the seed layer, whether staged or authored.
constexpr std::array<std::string_view, 2> non_genre_packs{"synth-80s", "drums-retro"};

auto genre_pack_directories(const fs::path &root) -> std::vector<fs::path> {
    std::vector<fs::path> directories;
    for (const auto &entry : fs::directory_iterator(root)) {
        if (!entry.is_directory()) {
            continue;
        }
        const auto name = entry.path().filename().string();
        if (name.empty() || name.front() == '_') {
            continue;
        }
        if (std::find(non_genre_packs.begin(), non_genre_packs.end(), std::string_view{name}) !=
            non_genre_packs.end()) {
            continue;
        }
        directories.push_back(entry.path());
    }
    std::sort(directories.begin(), directories.end());
    return directories;
}

auto trim(std::string_view text) -> std::string {
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos) {
        return {};
    }
    const auto last = text.find_last_not_of(" \t\r\n");
    return std::string{text.substr(first, last - first + 1)};
}

auto read_text(const fs::path &path) -> std::optional<std::string> {
    std::ifstream file{path, std::ios::binary};
    if (!file) {
        return std::nullopt;
    }
    return std::string(std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{});
}

auto split(std::string_view text, char delimiter) -> std::vector<std::string> {
    std::vector<std::string> parts;
    std::size_t start = 0;
    while (start <= text.size()) {
        const auto end = text.find(delimiter, start);
        const auto length = (end == std::string_view::npos ? text.size() : end) - start;
        parts.push_back(trim(text.substr(start, length)));
        if (end == std::string_view::npos) {
            break;
        }
        start = end + 1;
    }
    return parts;
}

struct Table {
    std::vector<std::string> header;
    std::vector<std::vector<std::string>> rows;
};

auto read_tsv(const fs::path &path) -> std::optional<Table> {
    const auto text = read_text(path);
    if (!text.has_value()) {
        return std::nullopt;
    }

    Table table;
    std::size_t start = 0;
    while (start < text->size()) {
        auto end = text->find('\n', start);
        if (end == std::string::npos) {
            end = text->size();
        }
        auto line = text->substr(start, end - start);
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        start = end + 1;
        if (trim(line).empty()) {
            continue;
        }

        auto cells = split(line, '\t');
        if (table.header.empty()) {
            table.header = std::move(cells);
        } else {
            table.rows.push_back(std::move(cells));
        }
    }

    if (table.header.empty()) {
        return std::nullopt;
    }
    return table;
}

auto parse_year(std::string_view text) -> std::optional<int> {
    int year = 0;
    const auto result = std::from_chars(text.data(), text.data() + text.size(), year);
    if (result.ec != std::errc{} || result.ptr != text.data() + text.size()) {
        return std::nullopt;
    }
    return year;
}

auto has_text(std::string_view haystack, std::string_view needle) -> bool {
    return haystack.find(needle) != std::string_view::npos;
}

} // namespace

TEST_CASE("Every genre pack has a complete authoring scaffold", "[packs][seeds]") {
    const fs::path packs_root{SELF_SYNTH_PACKS_DIR};
    REQUIRE(fs::is_directory(packs_root));

    const auto directories = genre_pack_directories(packs_root);
    REQUIRE(directories.size() >= 13);

    for (const auto &directory : directories) {
        const auto slug = directory.filename().string();
        INFO("pack " << slug);
        REQUIRE(fs::is_regular_file(directory / "README.md"));
        REQUIRE(fs::is_regular_file(directory / "references.tsv"));
        REQUIRE(fs::is_regular_file(directory / "seeds.tsv"));

        const auto readme = read_text(directory / "README.md");
        REQUIRE(readme.has_value());
        INFO(*readme);
        REQUIRE_FALSE(has_text(*readme, "TODO"));
        REQUIRE(has_text(*readme, std::string{"id `"} + slug + "`"));
        // Staged packs start at 0.1.0; an authored pack bumps to 1.0.0.
        REQUIRE((has_text(*readme, "version `0.1.0`") || has_text(*readme, "version `1.0.0`")));
        REQUIRE(has_text(*readme, "AGPL-3.0-or-later"));
        REQUIRE(has_text(*readme, "## Reference records"));
        REQUIRE(has_text(*readme, "## Seed progressions"));
        REQUIRE(has_text(*readme, "references.tsv"));
        REQUIRE(has_text(*readme, "seeds.tsv"));

        // The identity line must name the pack, so a copied scaffold cannot
        // keep another genre's display name.
        constexpr std::string_view name_marker{"name `"};
        const auto name_start = readme->find(std::string{name_marker});
        REQUIRE(name_start != std::string::npos);
        const auto name_begin = name_start + name_marker.size();
        const auto name_end = readme->find('`', name_begin);
        REQUIRE(name_end != std::string::npos);
        REQUIRE(name_end > name_begin);

        // The moodboard is part of the brief, so a broken path must fail the
        // scaffold test rather than surface later as a missing UI asset.
        constexpr std::string_view image_marker{"Reference image: `"};
        const auto marker = readme->find(std::string{image_marker});
        REQUIRE(marker != std::string::npos);
        const auto image_begin = marker + image_marker.size();
        const auto image_end = readme->find('`', image_begin);
        REQUIRE(image_end != std::string::npos);
        const auto image_relative = readme->substr(image_begin, image_end - image_begin);
        const auto image_path = packs_root.parent_path() / image_relative;
        INFO(image_relative);
        REQUIRE(fs::is_regular_file(image_path));
    }
}

TEST_CASE("Genre references are real, distinct and comparative", "[packs][seeds]") {
    const fs::path packs_root{SELF_SYNTH_PACKS_DIR};
    int total_references = 0;
    std::set<std::string> all_ids;
    std::set<std::string> all_artists;
    std::set<std::string> all_recordings;

    for (const auto &directory : genre_pack_directories(packs_root)) {
        const auto slug = directory.filename().string();
        const auto table = read_tsv(directory / "references.tsv");
        REQUIRE(table.has_value());
        REQUIRE(table->header ==
                std::vector<std::string>{"id", "artist", "title", "year", "traits", "use"});
        INFO("pack " << slug);
        REQUIRE(table->rows.size() >= 3);

        std::set<std::string> local_ids;
        std::set<std::string> local_artists;
        std::set<std::string> local_recordings;
        int minimum_year = 10000;
        int maximum_year = 0;

        for (std::size_t index = 0; index < table->rows.size(); ++index) {
            const auto &row = table->rows[index];
            INFO("pack " << slug << " row " << index);
            REQUIRE(row.size() == 6);
            INFO(row[0] << " / " << row[1] << " / " << row[2]);

            REQUIRE_FALSE(row[0].empty());
            REQUIRE_FALSE(row[1].empty());
            REQUIRE_FALSE(row[2].empty());
            REQUIRE_FALSE(row[5].empty());
            REQUIRE(row[5].size() >= 20);
            REQUIRE(local_ids.insert(row[0]).second);
            REQUIRE(all_ids.insert(row[0]).second);

            const auto recording = row[1] + " - " + row[2];
            REQUIRE(local_recordings.insert(recording).second);
            REQUIRE(all_recordings.insert(recording).second);
            local_artists.insert(row[1]);
            all_artists.insert(row[1]);

            const auto year = parse_year(row[3]);
            REQUIRE(year.has_value());
            REQUIRE(*year >= 1950);
            REQUIRE(*year <= 2026);
            minimum_year = std::min(minimum_year, *year);
            maximum_year = std::max(maximum_year, *year);

            const auto traits = split(row[4], ';');
            REQUIRE(traits.size() >= 2);
            for (const auto &trait : traits) {
                REQUIRE_FALSE(trait.empty());
            }
        }

        // A single song is an anecdote, not a genre reference. Require more
        // than one artist and a meaningful time span so the seed can separate
        // the style from one record's production.
        REQUIRE(local_artists.size() >= 2);
        REQUIRE(maximum_year - minimum_year >= 5);
        total_references += static_cast<int>(table->rows.size());
    }

    REQUIRE(total_references >= 39);
    REQUIRE(all_ids.size() == static_cast<std::size_t>(total_references));
    REQUIRE(all_artists.size() >= 26);
}

TEST_CASE("Genre seeds parse, stay in key and pass the harness", "[packs][seeds]") {
    const fs::path packs_root{SELF_SYNTH_PACKS_DIR};
    int total_seeds = 0;

    for (const auto &directory : genre_pack_directories(packs_root)) {
        const auto slug = directory.filename().string();
        const auto references = read_tsv(directory / "references.tsv");
        const auto seeds = read_tsv(directory / "seeds.tsv");
        REQUIRE(references.has_value());
        REQUIRE(seeds.has_value());
        REQUIRE(seeds->header ==
                std::vector<std::string>{"id", "key", "chords", "references", "note"});
        INFO("pack " << slug);
        REQUIRE(seeds->rows.size() >= 2);

        std::set<std::string> reference_ids;
        for (const auto &row : references->rows) {
            REQUIRE(row.size() == 6);
            reference_ids.insert(row[0]);
        }

        std::set<std::string> seed_ids;
        std::set<std::string> used_references;

        for (const auto &row : seeds->rows) {
            INFO("pack " << slug << " seed " << row[0]);
            REQUIRE(row.size() == 5);
            const auto &seed_id = row[0];
            REQUIRE_FALSE(seed_id.empty());
            REQUIRE(seed_ids.insert(seed_id).second);

            const auto key = parse_key(row[1]);
            REQUIRE(key.has_value());
            INFO("key " << row[1]);

            const auto chords = split(row[2], ' ');
            REQUIRE(chords.size() >= 4);
            REQUIRE(chords.size() <= 8);

            const auto sources = split(row[3], '|');
            REQUIRE_FALSE(sources.empty());
            for (const auto &source : sources) {
                REQUIRE(reference_ids.find(source) != reference_ids.end());
                used_references.insert(source);
            }
            REQUIRE(row[4].size() >= 16);

            std::optional<Voicing> previous;
            std::vector<ChordEvent> events;
            for (const auto &symbol : chords) {
                INFO("seed " << seed_id << " chord " << symbol);
                const auto chord = parse_chord(symbol);
                REQUIRE(chord.has_value());
                REQUIRE(key->contains(chord->root()));
                if (chord->has_slash_bass()) {
                    REQUIRE(key->contains(*chord->slash_bass()));
                }

                // Seeds are harmonic skeletons. Voice them through the same
                // function the generator uses so a seed cannot pass merely
                // because no one ever asked it to fit a register.
                const auto voiced = voice_chord(*chord, 48, 84, previous ? &*previous : nullptr);
                REQUIRE(voiced.has_value());
                events.push_back(ChordEvent{*chord, 1, *voiced});
                previous = *voiced;
            }

            const auto validation =
                selfsynth::harness::Harness::universal().validate(Progression{*key, events});
            if (!validation.ok()) {
                INFO("violation " << validation.violations.front().detail);
            }
            REQUIRE(validation.ok());
            ++total_seeds;
        }

        // Every reference should teach at least one seed; otherwise the table
        // becomes a discography that never influences the pack.
        for (const auto &reference_id : reference_ids) {
            INFO("reference " << reference_id << " is not used by a seed");
            REQUIRE(used_references.find(reference_id) != used_references.end());
        }
    }

    REQUIRE(total_seeds >= 26);
}
