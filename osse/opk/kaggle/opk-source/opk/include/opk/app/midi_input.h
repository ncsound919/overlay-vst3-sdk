#pragma once

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace opk::app {

struct MidiInputInfo {
    std::string id;
    std::string name;
    bool isDefault = false;
};

// Called on the backend's MIDI thread, not the audio thread. Copy the bytes
// into a lock-free queue and hand them to the audio thread.
class MidiInputCallback {
  public:
    virtual ~MidiInputCallback() = default;
    virtual void midiInputMessage(std::int64_t timestampNanos,
                                  std::span<const std::uint8_t> bytes) noexcept = 0;
};

// Owns one MIDI input port. open() selects the device; start()/stop() control
// delivery. Callbacks never run after stop() returns.
class MidiInput {
  public:
    virtual ~MidiInput() = default;

    virtual std::vector<MidiInputInfo> devices() const = 0;
    virtual bool open(const std::string& deviceId, MidiInputCallback& callback,
                      std::string* error) = 0;
    virtual void close() = 0;
    virtual bool start() = 0;
    virtual void stop() = 0;
};

// Platform factory. The app shell links exactly one implementation.
std::unique_ptr<MidiInput> createMidiInput();

} // namespace opk::app
