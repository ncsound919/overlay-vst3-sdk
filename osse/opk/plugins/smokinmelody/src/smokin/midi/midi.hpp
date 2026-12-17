#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace smokin::midi {

/// One MIDI note event, in beats relative to the start of the song.
struct Note {
    int channel = 1; // 1-16
    int pitch = 60;
    double startBeats = 0.0;
    double lengthBeats = 1.0;
    int velocity = 100; // 1-127

    friend auto operator==(const Note &, const Note &) noexcept -> bool = default;
};

struct Track {
    std::string name;
    std::vector<Note> notes;
};

/// A multi-track song that can be written as a type-1 Standard MIDI File.
struct Song {
    int bpm = 120;
    int ppq = 480;
    std::vector<Track> tracks;

    /// Serialises to SMF bytes: tempo track first, then one MTrk per track.
    [[nodiscard]] auto toSmf() const -> std::vector<std::uint8_t>;

    bool writeSmf(const std::filesystem::path &path) const;
};

} // namespace smokin::midi
