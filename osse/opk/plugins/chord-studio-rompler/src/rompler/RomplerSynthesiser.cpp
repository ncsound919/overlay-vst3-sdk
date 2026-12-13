#include "RomplerSynthesiser.h"

#include <algorithm>

namespace romp {

RomplerSynthesiser::RomplerSynthesiser() = default;

void RomplerSynthesiser::setCurrentPlaybackSampleRate(double newSampleRate) {
    sampleRate = newSampleRate > 0.0 ? newSampleRate : 44100.0;
}

void RomplerSynthesiser::prepare(double newSampleRate, int maxBlockSize, int numChannels) {
    setCurrentPlaybackSampleRate(newSampleRate);
    for (int i = 0; i < kNumVoices; ++i) {
        voices[static_cast<std::size_t>(i)].setVoiceSeed(static_cast<std::uint32_t>(i + 1));
        voices[static_cast<std::size_t>(i)].prepare(sampleRate, maxBlockSize, numChannels);
    }
    pitchWheel = 8192;
    for (auto& channel : cachedCC) {
        for (int& value : channel) value = 0;
    }
}

void RomplerSynthesiser::reset() {
    for (auto& voice : voices) {
        voice.stopNote(0.0f, false);
        voice.resetEngineState();
    }
    pitchWheel = 8192;
}

int RomplerSynthesiser::getActiveVoiceCount() const noexcept {
    int count = 0;
    for (const auto& voice : voices) {
        if (voice.isVoiceActive()) ++count;
    }
    return count;
}

void RomplerSynthesiser::noteOn(int midiChannel, int midiNoteNumber, float velocity) {
    (void)midiChannel;

    int active = 0;
    SamplePlayerVoice* victim = nullptr;
    float lowest = 2.0f;

    for (auto& voice : voices) {
        if (voice.isVoiceActive()) {
            ++active;
            const float a = voice.getActivityLevel();
            if (a < lowest) {
                lowest = a;
                victim = &voice;
            }
        }
    }

    if (mono) {
        for (auto& voice : voices) {
            if (voice.isVoiceActive()) voice.requestFastRelease();
        }
    } else if (active >= softLimit && victim != nullptr) {
        victim->requestFastRelease();
    }

    // Prefer a free voice; otherwise steal the least-active one (hard stop,
    // exactly like juce::Synthesiser::findFreeVoice).
    SamplePlayerVoice* target = nullptr;
    for (auto& voice : voices) {
        if (!voice.isVoiceActive()) {
            target = &voice;
            break;
        }
    }
    if (target == nullptr) {
        target = victim != nullptr ? victim : &voices[0];
        target->stopNote(0.0f, false);
    }

    target->startNote(midiNoteNumber, velocity, pitchWheel);
}

void RomplerSynthesiser::noteOff(int midiChannel, int midiNoteNumber, float velocity,
                                 bool allowTailOff) {
    (void)midiChannel;
    for (auto& voice : voices) {
        if (voice.isVoiceActive() && voice.getCurrentlyPlayingNote() == midiNoteNumber) {
            voice.stopNote(velocity, allowTailOff);
        }
    }
}

void RomplerSynthesiser::allNotesOff(bool allowTailOff) {
    for (auto& voice : voices) {
        if (voice.isVoiceActive()) voice.stopNote(0.0f, allowTailOff);
    }
}

void RomplerSynthesiser::handleController(int midiChannel, int controllerNumber,
                                          int controllerValue) {
    if (midiChannel >= 1 && midiChannel <= kChannels && controllerNumber >= 0 &&
        controllerNumber < 128) {
        cachedCC[midiChannel - 1][controllerNumber] = controllerValue;
    }

    if (controllerNumber == 120 || controllerNumber == 123) {
        allNotesOff(controllerNumber == 123);
    }

    for (auto& voice : voices) {
        if (voice.isVoiceActive()) voice.controllerMoved(controllerNumber, controllerValue);
    }
}

void RomplerSynthesiser::handlePitchWheel(int midiChannel, int value) {
    (void)midiChannel;
    pitchWheel = std::clamp(value, 0, 16383);
    for (auto& voice : voices) {
        if (voice.isVoiceActive()) voice.pitchWheelMoved(pitchWheel);
    }
}

void RomplerSynthesiser::handleMidiEvent(const opk::Event& event) {
    const int channel = 1;
    switch (event.type) {
        case opk::EventType::NoteOn:
            if (event.note >= 0) {
                if (event.value > 0.0f) {
                    noteOn(channel, event.note, event.value);
                } else {
                    noteOff(channel, event.note, 0.0f);
                }
            }
            break;
        case opk::EventType::NoteOff:
            if (event.note >= 0) noteOff(channel, event.note, event.value);
            break;
        case opk::EventType::Midi: {
            const int status = event.midi[0] & 0xF0;
            const int data1 = event.midi[1];
            const int data2 = event.midi[2];
            if (status == 0xB0) {
                handleController(channel, data1, data2);
            } else if (status == 0xE0) {
                handlePitchWheel(channel, (data2 << 7) | data1);
            } else if (status == 0x90) {
                if (data2 > 0) noteOn(channel, data1, static_cast<float>(data2) / 127.0f);
                else noteOff(channel, data1, 0.0f);
            } else if (status == 0x80) {
                noteOff(channel, data1, static_cast<float>(data2) / 127.0f);
            }
            break;
        }
        default:
            break;
    }
}

void RomplerSynthesiser::renderNextBlock(const opk::AudioBlock& output,
                                         std::span<const opk::Event> events, int startSample,
                                         int numSamples) {
    if (numSamples <= 0 || output.channels == nullptr) return;

    int position = 0;
    for (const auto& event : events) {
        const int offset = std::clamp(event.sampleOffset, 0, numSamples);
        if (offset > position) {
            const int count = offset - position;
            for (auto& voice : voices) {
                if (voice.isVoiceActive()) {
                    voice.renderAdd(output, startSample + position, count);
                }
            }
            position = offset;
        }
        handleMidiEvent(event);
    }

    if (position < numSamples) {
        const int count = numSamples - position;
        for (auto& voice : voices) {
            if (voice.isVoiceActive()) {
                voice.renderAdd(output, startSample + position, count);
            }
        }
    }
}

} // namespace romp
