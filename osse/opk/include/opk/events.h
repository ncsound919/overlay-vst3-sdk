#pragma once

#include <array>
#include <cstdint>
#include <span>

namespace opk {

enum class EventType : std::uint8_t {
    NoteOn = 0,
    NoteOff,
    ParamValue, // value is normalised 0..1
    Midi,
    Transport,
};

// One input event. sampleOffset is relative to the start of the block.
struct Event {
    EventType type = EventType::ParamValue;
    std::int32_t sampleOffset = 0;

    std::int32_t param = -1;            // ParamValue
    float value = 0.0f;                 // ParamValue: normalised; NoteOn: velocity 0..1
    std::int16_t note = -1;             // NoteOn / NoteOff
    // NoteOn / NoteOff: 0-based MIDI channel (0 = channel 1). Midi events carry
    // the channel in midi[0] instead.
    std::uint8_t channel = 0;
    std::array<std::uint8_t, 3> midi{}; // Midi: status, data1, data2
};

// Fixed-capacity, allocation-free event list filled by the adapter before
// process() is called.
class EventList {
  public:
    static constexpr int kMaxEvents = 1024;

    bool add(const Event& event) noexcept {
        if (count_ >= kMaxEvents) {
            ++dropped_;
            return false;
        }
        events_[count_++] = event;
        return true;
    }

    void clear() noexcept {
        count_ = 0;
        dropped_ = 0;
    }
    int size() const noexcept { return count_; }
    // Events rejected because the list was full since the last clear().
    int dropped() const noexcept { return dropped_; }

    // Stable, allocation-free ordering by sample offset. Adapters call this
    // after collecting events from per-parameter queues.
    void sortBySampleOffset() noexcept
    {
        for (int i = 1; i < count_; ++i) {
            const Event event = events_[i];
            int j = i - 1;
            while (j >= 0 && events_[j].sampleOffset > event.sampleOffset) {
                events_[j + 1] = events_[j];
                --j;
            }
            events_[j + 1] = event;
        }
    }

    std::span<const Event> view() const noexcept {
        return {events_, static_cast<std::size_t>(count_)};
    }

  private:
    Event events_[kMaxEvents]{};
    int count_ = 0;
    int dropped_ = 0;
};

} // namespace opk
