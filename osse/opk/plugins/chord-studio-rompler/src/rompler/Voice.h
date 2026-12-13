#pragma once

// Minimal voice interface for the ported Rompler synthesiser. Replaces the
// juce::SynthesiserVoice contract (juce::Synthesiser is a JUCE class; OPK
// never links JUCE).

#include <opk/process.h>

namespace romp {

class Voice {
  public:
    virtual ~Voice() = default;

    virtual void prepare(double sampleRate, int maxBlockSize, int numChannels) = 0;
    virtual void startNote(int midiNoteNumber, float velocity, int pitchWheel) = 0;
    virtual void stopNote(float velocity, bool allowTailOff) = 0;
    virtual void pitchWheelMoved(int newValue) = 0;
    virtual void controllerMoved(int controllerNumber, int newValue) = 0;

    // Adds this voice's output into the host block for [startSample, +n).
    virtual void renderAdd(const opk::AudioBlock& output, int startSample, int numSamples) = 0;

    virtual bool isVoiceActive() const = 0;
    virtual int getCurrentlyPlayingNote() const = 0;
    virtual float getActivityLevel() const = 0;
    virtual void requestFastRelease() = 0;
};

} // namespace romp
