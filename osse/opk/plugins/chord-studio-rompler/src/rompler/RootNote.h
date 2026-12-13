#pragma once

// Root-note extraction from sample filenames. Ported from the JUCE plugin's
// RootNote.h: juce::String/juce::juce_wchar replaced by std::string/char, the
// parsing rules are unchanged.
//
// Accepted forms, case-insensitive, with any of `_ - . ( [ space` as the
// separator:
//
//     piano_C4.wav        -> 60
//     piano_F#3.wav       -> 54
//     piano_Bb2.wav       -> 46
//     piano_C-1.wav       -> 0
//     piano_root60.wav    -> 60
//     piano_r_072.wav     -> 72
//     piano-060.wav       -> 60
//
// A bare number is only accepted when it is a three-digit MIDI note or is
// prefixed by `root`/`r`, so names like `bass01` or `DX7` are not misread.
// The last valid token wins.

#include <cctype>
#include <string>

namespace romp {

inline int rootNoteFromFileName(const std::string& fileName, int fallback = 60,
                                bool* found = nullptr) {
    std::string base = fileName;
    const auto dot = base.find_last_of('.');
    // Same as juce::String::upToLastOccurrenceOf: no dot keeps the whole name.
    if (dot != std::string::npos) base = base.substr(0, dot);
    const int n = static_cast<int>(base.size());
    int result = fallback;
    if (found != nullptr) *found = false;

    auto setResult = [&](int value) {
        result = value;
        if (found != nullptr) *found = true;
    };

    auto isSeparator = [](char c) {
        return c == '_' || c == '-' || c == '.' || c == '(' || c == '[' || c == ' ' || c == ')';
    };
    auto isDigit = [](char c) { return c >= '0' && c <= '9'; };
    auto upper = [](char c) { return static_cast<char>(std::toupper(static_cast<unsigned char>(c))); };
    auto noteLetter = [&](char c) -> int {
        switch (upper(c)) {
            case 'C': return 0;
            case 'D': return 2;
            case 'E': return 4;
            case 'F': return 5;
            case 'G': return 7;
            case 'A': return 9;
            case 'B': return 11;
            default: return -1;
        }
    };

    for (int i = 0; i < n; ++i) {
        const bool atTokenStart = (i == 0) || isSeparator(base[static_cast<std::size_t>(i - 1)]);

        // --- explicit root number: root60 / root_072 / r60 -------------
        if (atTokenStart && upper(base[static_cast<std::size_t>(i)]) == 'R') {
            int j = i + 1;
            if (j < n && upper(base[static_cast<std::size_t>(j)]) == 'O') {
                if (j + 3 < n && upper(base[static_cast<std::size_t>(j + 1)]) == 'O' &&
                    upper(base[static_cast<std::size_t>(j + 2)]) == 'T') {
                    j += 3;
                } else {
                    continue;
                }
            }
            while (j < n && isSeparator(base[static_cast<std::size_t>(j)])) ++j;

            int value = 0;
            int digits = 0;
            while (j < n && isDigit(base[static_cast<std::size_t>(j)]) && digits < 3) {
                value = value * 10 + (base[static_cast<std::size_t>(j)] - '0');
                ++j;
                ++digits;
            }
            if (digits > 0 && value >= 0 && value <= 127) setResult(value);
        }

        // --- note name: C4 / F#3 / Bb2 / C-1 --------------------------
        if (atTokenStart) {
            const int pc = noteLetter(base[static_cast<std::size_t>(i)]);
            if (pc >= 0) {
                int j = i + 1;
                int semitone = pc;

                if (j < n && base[static_cast<std::size_t>(j)] == '#') {
                    semitone = (semitone + 1) % 12;
                    ++j;
                } else if (j < n && (base[static_cast<std::size_t>(j)] == 'b' ||
                                     base[static_cast<std::size_t>(j)] == 'B')) {
                    // Only treat 'b' as a flat when an octave follows;
                    // otherwise "B" alone is the note B.
                    if (j + 1 < n && (isDigit(base[static_cast<std::size_t>(j + 1)]) ||
                                     base[static_cast<std::size_t>(j + 1)] == '-')) {
                        semitone = (semitone + 11) % 12;
                        ++j;
                    }
                }

                int sign = 1;
                if (j < n && base[static_cast<std::size_t>(j)] == '-') {
                    sign = -1;
                    ++j;
                }

                if (j < n && isDigit(base[static_cast<std::size_t>(j)])) {
                    const int octave = sign * (base[static_cast<std::size_t>(j)] - '0');
                    const int midi = 12 * (octave + 1) + semitone;
                    if (midi >= 0 && midi <= 127) result = midi;
                }
            }
        }

        // --- bare three-digit MIDI note: _060 / -072 ------------------
        if (atTokenStart && isDigit(base[static_cast<std::size_t>(i)]) && (i + 2 < n) &&
            isDigit(base[static_cast<std::size_t>(i + 1)]) &&
            isDigit(base[static_cast<std::size_t>(i + 2)]) &&
            (i + 3 >= n || !isDigit(base[static_cast<std::size_t>(i + 3)]))) {
            const int value = (base[static_cast<std::size_t>(i)] - '0') * 100 +
                              (base[static_cast<std::size_t>(i + 1)] - '0') * 10 +
                              (base[static_cast<std::size_t>(i + 2)] - '0');
            if (value >= 0 && value <= 127) setResult(value);
        }
    }
    return result;
}

} // namespace romp
