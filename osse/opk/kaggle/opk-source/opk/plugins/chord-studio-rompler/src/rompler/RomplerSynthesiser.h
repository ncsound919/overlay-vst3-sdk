#pragma once

// Minimal polyphonic synthesiser for the ported Rompler. Replaces
// juce::Synthesiser + the original RomplerSynthesiser subclass:
//
//  * Click-free stealing: when the active count reaches a soft limit, the
//    least-active voice is fast-released so the new note lands on a spare
//    voice, instead of a hard stop->start on the same voice (which clicks).
//  * CC cache: JUCE forwards controllers only to already-active voices, so a
//    mod wheel moved before a note is otherwise lost to that note.

#include <array>
#include <span>

#include <opk/events.h>
#include <opk/process.h>

#include "SamplePlayerVoice.h"

namespace romp {

class RomplerSynthesiser {
  public:
    static constexpr int kNumVoices = 16;
    static constexpr int kChannels = 16;

    RomplerSynthesiser();

    void setCurrentPlaybackSampleRate(double sampleRate);
    double getSampleRate() const noexcept { return sampleRate; }

    void prepare(double sampleRate, int maxBlockSize, int numChannels);
    void reset();

    void setSoftLimit(int limit) noexcept { softLimit = std::max(1, limit); }
    int getSoftLimit() const noexcept { return softLimit; }

    // Bass/lead sets cut off: every new note fast-releases the previous voice.
    void setMono(bool shouldBeMono) noexcept { mono = shouldBeMono; }
    bool isMono() const noexcept { return mono; }

    int getCachedController(int channel, int cc) const noexcept {
        if (channel < 1 || channel > kChannels || cc < 0 || cc > 127) return 0;
        return cachedCC[channel - 1][cc];
    }

    int getNumVoices() const noexcept { return kNumVoices; }
    SamplePlayerVoice& getVoice(int index) noexcept {
        return voices[static_cast<std::size_t>(std::clamp(index, 0, kNumVoices - 1))];
    }
    const SamplePlayerVoice& getVoice(int index) const noexcept {
        return voices[static_cast<std::size_t>(std::clamp(index, 0, kNumVoices - 1))];
    }
    int getActiveVoiceCount() const noexcept;

    void noteOn(int midiChannel, int midiNoteNumber, float velocity);
    void noteOff(int midiChannel, int midiNoteNumber, float velocity, bool allowTailOff = true);
    void allNotesOff(bool allowTailOff);

    void handleController(int midiChannel, int controllerNumber, int controllerValue);
    void handlePitchWheel(int midiChannel, int value);

    // Renders events into the host block. `events` must be sorted by offset.
    void renderNextBlock(const opk::AudioBlock& output, std::span<const opk::Event> events,
                         int startSample, int numSamples);

  private:
    void handleMidiEvent(const opk::Event& event);

    std::array<SamplePlayerVoice, kNumVoices> voices;
    double sampleRate = 44100.0;
    int softLimit = 12;
    bool mono = false;
    int cachedCC[kChannels][128] = {};
    int pitchWheel = 8192;
};

} // namespace romp
