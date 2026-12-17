#pragma once

// Instrument voice manager: turns OPK note and MIDI events into start /
// release / stop decisions for a fixed pool of DSP voices.
//
// Slot allocation and stealing come from synth_foundation::VoiceAllocator
// (reuse before rewrite). This layer adds what a real instrument needs and the
// allocator does not model: release tails, sustain (CC64), sostenuto (CC66),
// all-notes-off / all-sound-off, and deterministic reporting of which slot a
// decision belongs to. The plugin owns the DSP voices and indexes them by
// slot; the manager owns note lifecycle only.
//
// Real-time contract: handle() and every other method are allocation-free,
// lock-free and bounded by MaxVoices.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include <synth_foundation/VoiceAllocator.h>

#include "opk/events.h"

namespace opk {

enum class VoiceCommandType : std::uint8_t {
    Start = 0, // note-on: (re)initialise the voice in this slot
    Release,   // note-off: start the release tail
    Stop,      // panic / steal: silence the slot now
};

struct VoiceCommand {
    VoiceCommandType type = VoiceCommandType::Start;
    int voice = -1; // slot in the plugin's voice array
    int note = -1;
    float velocity = 0.0f;
    bool stolen = false; // Start replaced a sounding voice in this slot
    std::int32_t sampleOffset = 0;
};

template <int MaxVoices = 32> class VoiceManager {
  public:
    static constexpr int kMaxVoices = MaxVoices;
    static constexpr int kMaxCommands = MaxVoices + 1;
    static_assert(MaxVoices > 0, "VoiceManager needs at least one voice slot");

    VoiceManager() noexcept { reset(); }

    void reset() noexcept {
        allocator_.reset();
        keyDown_.fill(false);
        sustained_.fill(false);
        sostenutoHeld_.fill(false);
        releasing_.fill(false);
        releaseOrder_.fill(0);
        nextReleaseOrder_ = 1;
        sustain_ = false;
        sostenuto_ = false;
        commandCount_ = 0;
    }

    // Changes the usable polyphony (1..MaxVoices). Voices above the limit are
    // stopped and the commands are returned so the plugin can silence its DSP.
    std::span<const VoiceCommand> setVoiceCount(int count) noexcept {
        commandCount_ = 0;
        const int limit = std::clamp(count, 1, MaxVoices);
        for (int i = limit; i < MaxVoices; ++i) {
            const auto& slot = allocator_.voice(static_cast<std::size_t>(i));
            if (!slot.active) continue;
            addCommand(VoiceCommand{VoiceCommandType::Stop, i, slot.note, 0.0f, false, 0});
        }
        allocator_.setVoiceCount(static_cast<std::size_t>(limit));
        for (int i = limit; i < MaxVoices; ++i)
            clearSlot(i);
        return commands();
    }

    int voiceCount() const noexcept { return static_cast<int>(allocator_.getVoiceCount()); }

    // Oldest / LowestNote / HighestNote for held voices. Release tails are
    // always reclaimed first, whatever the mode.
    void setStealMode(synth_foundation::StealMode mode) noexcept { allocator_.setStealMode(mode); }

    // Translates one host event. The returned commands stay valid until the
    // next handle(), allNotesOff() or allSoundOff() call.
    std::span<const VoiceCommand> handle(const Event& event) noexcept {
        commandCount_ = 0;
        switch (event.type) {
        case EventType::NoteOn:
            if (event.note >= 0) {
                if (event.value > 0.0f) {
                    start(event.note, event.value, event.sampleOffset);
                } else {
                    noteOff(event.note, event.sampleOffset); // velocity 0 = note-off
                }
            }
            break;
        case EventType::NoteOff:
            if (event.note >= 0) noteOff(event.note, event.sampleOffset);
            break;
        case EventType::Midi:
            handleMidi(event);
            break;
        case EventType::ParamValue:
        case EventType::Transport:
            break;
        }
        return commands();
    }

    // The DSP voice finished its release tail: the slot may be reused.
    void voiceFinished(int voice) noexcept {
        if (voice < 0 || voice >= MaxVoices) return;
        if (allocator_.voice(static_cast<std::size_t>(voice)).active) {
            allocator_.noteOff(allocator_.voice(static_cast<std::size_t>(voice)).note);
        }
        clearSlot(voice);
    }

    // Hard stop every voice (panic, host reset, or a Start that steals).
    std::span<const VoiceCommand> allSoundOff(std::int32_t sampleOffset = 0) noexcept {
        commandCount_ = 0;
        for (int i = 0; i < MaxVoices; ++i) {
            if (!allocator_.voice(static_cast<std::size_t>(i)).active) continue;
            addCommand(VoiceCommand{VoiceCommandType::Stop, i,
                                    allocator_.voice(static_cast<std::size_t>(i)).note, 0.0f, false,
                                    sampleOffset});
            allocator_.noteOff(allocator_.voice(static_cast<std::size_t>(i)).note);
            clearSlot(i);
        }
        sustain_ = false;
        sostenuto_ = false;
        return commands();
    }

    // Release every sounding voice, ignoring the pedals (CC123).
    std::span<const VoiceCommand> allNotesOff(std::int32_t sampleOffset = 0) noexcept {
        commandCount_ = 0;
        for (int i = 0; i < MaxVoices; ++i) {
            if (!allocator_.voice(static_cast<std::size_t>(i)).active || releasing_[i]) continue;
            keyDown_[i] = false;
            sustained_[i] = false;
            sostenutoHeld_[i] = false;
            release(i, sampleOffset);
        }
        sustain_ = false;
        sostenuto_ = false;
        return commands();
    }

    int activeVoices() const noexcept { return static_cast<int>(allocator_.activeCount()); }

    // Voices that are still key-down or pedal-held (release tails excluded).
    int heldVoices() const noexcept {
        int count = 0;
        for (int i = 0; i < MaxVoices; ++i) {
            if (allocator_.voice(static_cast<std::size_t>(i)).active && !releasing_[i]) ++count;
        }
        return count;
    }

    bool sustainPedal() const noexcept { return sustain_; }
    bool sostenutoPedal() const noexcept { return sostenuto_; }

    bool isReleasing(int voice) const noexcept {
        return voice >= 0 && voice < MaxVoices && releasing_[voice];
    }

  private:
    std::span<const VoiceCommand> commands() const noexcept {
        return {commands_.data(), static_cast<std::size_t>(commandCount_)};
    }

    void handleMidi(const Event& event) noexcept {
        const std::uint8_t status = static_cast<std::uint8_t>(event.midi[0] & 0xF0u);
        const int data1 = event.midi[1];
        const int data2 = event.midi[2];
        switch (status) {
        case 0x90u: // note on (velocity 0 is a note off)
            if (data2 == 0) {
                noteOff(data1, event.sampleOffset);
            } else {
                start(data1, static_cast<float>(data2) / 127.0f, event.sampleOffset);
            }
            break;
        case 0x80u: // note off
            noteOff(data1, event.sampleOffset);
            break;
        case 0xB0u: // controller
            controller(data1, data2, event.sampleOffset);
            break;
        default:
            break;
        }
    }

    void start(int note, float velocity, std::int32_t sampleOffset) noexcept {
        note = std::clamp(note, 0, 127);
        velocity = std::clamp(velocity, 0.0f, 1.0f);

        bool wasSounding = false;
        for (int i = 0; i < MaxVoices; ++i) {
            const auto& slot = allocator_.voice(static_cast<std::size_t>(i));
            if (slot.active && slot.note == note) wasSounding = true;
        }
        const bool full = allocator_.activeCount() >= allocator_.getVoiceCount();

        // Prefer reclaiming the oldest release tail over stealing a held voice.
        // A repeated note is retriggered in place instead, so the allocator
        // never leaves a reclaimed slot orphaned with a still-sounding DSP voice.
        bool reclaimedTail = false;
        if (full && !wasSounding) {
            int victim = -1;
            for (int i = 0; i < MaxVoices; ++i) {
                if (!releasing_[i]) continue;
                if (victim < 0 || releaseOrder_[i] < releaseOrder_[victim]) victim = i;
            }
            if (victim >= 0) {
                allocator_.noteOff(allocator_.voice(static_cast<std::size_t>(victim)).note);
                clearSlot(victim);
                reclaimedTail = true;
            }
        }

        const int slot = allocator_.noteOn(note, static_cast<int>(velocity * 127.0f + 0.5f));
        if (slot < 0) return;

        keyDown_[slot] = true;
        sustained_[slot] = false;
        sostenutoHeld_[slot] = false;
        releasing_[slot] = false;
        releaseOrder_[slot] = 0;

        addCommand(VoiceCommand{VoiceCommandType::Start, slot, note, velocity,
                                wasSounding || full || reclaimedTail, sampleOffset});
    }

    void noteOff(int note, std::int32_t sampleOffset) noexcept {
        for (int i = 0; i < MaxVoices; ++i) {
            const auto& slot = allocator_.voice(static_cast<std::size_t>(i));
            if (!slot.active || releasing_[i] || slot.note != note) continue;
            keyDown_[i] = false;
            if (sustain_ || sostenutoHeld_[i]) {
                sustained_[i] = true;
                continue;
            }
            release(i, sampleOffset);
        }
    }

    void controller(int number, int value, std::int32_t sampleOffset) noexcept {
        switch (number) {
        case 64: // sustain
            if (value >= 64) {
                sustain_ = true;
            } else if (sustain_) {
                sustain_ = false;
                releaseSustained(sampleOffset);
            }
            break;
        case 66: // sostenuto
            if (value >= 64) {
                if (!sostenuto_) {
                    sostenuto_ = true;
                    for (int i = 0; i < MaxVoices; ++i) {
                        if (keyDown_[i]) sostenutoHeld_[i] = true;
                    }
                }
            } else if (sostenuto_) {
                sostenuto_ = false;
                for (int i = 0; i < MaxVoices; ++i)
                    sostenutoHeld_[i] = false;
                releaseSustained(sampleOffset);
            }
            break;
        case 120: // all sound off
            allSoundOff(sampleOffset);
            break;
        case 121: // reset all controllers
            sustain_ = false;
            sostenuto_ = false;
            for (int i = 0; i < MaxVoices; ++i)
                sostenutoHeld_[i] = false;
            releaseSustained(sampleOffset);
            break;
        case 123: // all notes off
            allNotesOff(sampleOffset);
            break;
        default:
            break;
        }
    }

    void releaseSustained(std::int32_t sampleOffset) noexcept {
        for (int i = 0; i < MaxVoices; ++i) {
            if (!sustained_[i] || releasing_[i] || keyDown_[i]) continue;
            if (sustain_ || sostenutoHeld_[i]) continue;
            sustained_[i] = false;
            release(i, sampleOffset);
        }
    }

    void release(int voice, std::int32_t sampleOffset) noexcept {
        if (voice < 0 || voice >= MaxVoices) return;
        if (!allocator_.voice(static_cast<std::size_t>(voice)).active || releasing_[voice]) return;
        releasing_[voice] = true;
        releaseOrder_[voice] = nextReleaseOrder_++;
        addCommand(VoiceCommand{
            VoiceCommandType::Release, voice,
            allocator_.voice(static_cast<std::size_t>(voice)).note,
            static_cast<float>(allocator_.voice(static_cast<std::size_t>(voice)).velocity) / 127.0f,
            false, sampleOffset});
    }

    void clearSlot(int voice) noexcept {
        if (voice < 0 || voice >= MaxVoices) return;
        keyDown_[voice] = false;
        sustained_[voice] = false;
        sostenutoHeld_[voice] = false;
        releasing_[voice] = false;
        releaseOrder_[voice] = 0;
    }

    void addCommand(const VoiceCommand& command) noexcept {
        if (commandCount_ >= kMaxCommands) return;
        commands_[static_cast<std::size_t>(commandCount_++)] = command;
    }

    synth_foundation::VoiceAllocator<MaxVoices> allocator_{};
    std::array<bool, MaxVoices> keyDown_{};
    std::array<bool, MaxVoices> sustained_{};
    std::array<bool, MaxVoices> sostenutoHeld_{};
    std::array<bool, MaxVoices> releasing_{};
    std::array<std::uint64_t, MaxVoices> releaseOrder_{};
    std::uint64_t nextReleaseOrder_ = 1;
    bool sustain_ = false;
    bool sostenuto_ = false;
    std::array<VoiceCommand, kMaxCommands> commands_{};
    int commandCount_ = 0;
};

} // namespace opk
