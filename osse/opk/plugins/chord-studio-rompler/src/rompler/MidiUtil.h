#pragma once

// Small helpers over opk::Event for the chord engine. The JUCE original spoke
// juce::MidiBuffer; OPK's event list is the same information without a
// framework: typed note events plus raw MIDI bytes.

#include <algorithm>
#include <opk/events.h>

namespace romp::midi {

inline bool isNoteOn(const opk::Event& e) noexcept {
    return e.type == opk::EventType::NoteOn && e.note >= 0 && e.value > 0.0f;
}

inline bool isNoteOff(const opk::Event& e) noexcept {
    return (e.type == opk::EventType::NoteOff && e.note >= 0) ||
           (e.type == opk::EventType::NoteOn && e.note >= 0 && e.value <= 0.0f);
}

// Velocity 1..127 from a note event's 0..1 value.
inline int velocityOf(const opk::Event& e) noexcept {
    return std::clamp(static_cast<int>(e.value * 127.0f + 0.5f), 1, 127);
}

inline bool isController(const opk::Event& e, int controller) noexcept {
    return e.type == opk::EventType::Midi && (e.midi[0] & 0xF0) == 0xB0 && e.midi[1] == controller;
}

inline bool isAllNotesOff(const opk::Event& e) noexcept {
    return isController(e, 123) || isController(e, 120);
}

inline void addNoteOn(opk::EventList& out, int note, int velocity, int offset) noexcept {
    opk::Event event;
    event.type = opk::EventType::NoteOn;
    event.sampleOffset = std::max(0, offset);
    event.note = static_cast<std::int16_t>(std::clamp(note, 0, 127));
    event.value = static_cast<float>(std::clamp(velocity, 1, 127)) / 127.0f;
    out.add(event);
}

inline void addNoteOff(opk::EventList& out, int note, int offset) noexcept {
    opk::Event event;
    event.type = opk::EventType::NoteOff;
    event.sampleOffset = std::max(0, offset);
    event.note = static_cast<std::int16_t>(std::clamp(note, 0, 127));
    event.value = 0.0f;
    out.add(event);
}

} // namespace romp::midi
