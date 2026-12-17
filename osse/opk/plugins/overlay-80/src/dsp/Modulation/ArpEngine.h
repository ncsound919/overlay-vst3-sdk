#pragma once
#include "../Compat.h"
#include <array>
#include <algorithm>

namespace overlay80::arp {

// Mirrors src/types/synth.ts ArpMode / ArpRateDiv.
enum class ArpMode { Up, Down, UpDown, Random, Chord, Custom };

// One step of a CUSTOM pattern. Mirrors src/types/synth.ts ArpStep.
struct ArpStep
{
    bool active = true;
    int semitone = 0;    // -12..+12
    bool accent = false;
};

struct ArpConfig
{
    bool enabled = false;
    ArpMode mode = ArpMode::Up;
    int rateDivIndex = 3;  // 0 1/4, 1 1/8, 2 1/8T, 3 1/16, 4 1/32
    int octaves = 1;      // 1..4
    float gate = 60.0f;   // percent of the step
    float swing = 0.0f;   // percent
    int stepCount = 16;   // 4..16, used by CUSTOM
    std::array<ArpStep, 16> steps {}; // CUSTOM pattern
};

/** Per-layer arpeggiator.

    Held notes feed the pattern; process() advances the step clock and emits
    note-on/note-off callbacks. Events are block-quantised (the voice engines
    render whole blocks), which keeps the implementation allocation-free and
    real-time safe. CUSTOM reads config.steps: an inactive step is silent, a
    step semitone transposes the note and an accent raises its velocity.
*/
class ArpEngine
{
public:
    static constexpr int maxChordNotes = 16;

    void prepare (double newSampleRate) noexcept
    {
        sampleRate = newSampleRate > 0.0 ? newSampleRate : 48000.0;
        reset();
    }

    void reset() noexcept
    {
        held.fill (false);
        heldCount = 0;
        patternIndex = 0;
        stepIndex = 0;
        samplesToNextStep = 0.0;
        samplesToGate = -1.0;
        activeCount = 0;
        rngState = 0x1234567u;
    }

    void setConfig (const ArpConfig& c) noexcept { config = c; }
    const ArpConfig& getConfig() const noexcept { return config; }

    void noteOn (int note, float velocity) noexcept
    {
        if (note < 0 || note >= 128)
            return;

        if (! held[(size_t) note])
        {
            held[(size_t) note] = true;
            velocities[(size_t) note] = juce::jlimit (0.0f, 1.0f, velocity);
            ++heldCount;
        }
    }

    void noteOff (int note) noexcept
    {
        if (note < 0 || note >= 128)
            return;

        if (held[(size_t) note])
        {
            held[(size_t) note] = false;
            --heldCount;
        }
    }

    void allNotesOff() noexcept
    {
        held.fill (false);
        heldCount = 0;
    }

    template <typename NoteOnFn, typename NoteOffFn>
    void process (int numSamples, double bpm, NoteOnFn&& onNoteOn, NoteOffFn&& onNoteOff)
    {
        if (! config.enabled || heldCount == 0 || numSamples <= 0)
        {
            flushActive (onNoteOff);
            stepIndex = 0;
            patternIndex = 0;
            samplesToNextStep = 0.0;
            samplesToGate = -1.0;
            return;
        }

        const double safeBpm = juce::jmax (20.0, bpm);
        const double beatsPerStep = beatsForRate (config.rateDivIndex);
        const double samplesPerStep = (60.0 / safeBpm) * beatsPerStep * sampleRate;

        if (samplesPerStep <= 0.0)
            return;

        const double swing = juce::jlimit (0.0, 0.75, (double) config.swing / 100.0);
        double remaining = (double) numSamples;
        int guard = 0;

        while (remaining > 0.0 && guard++ < 512)
        {
            if (samplesToGate >= 0.0 && samplesToGate <= 0.0)
            {
                flushActive (onNoteOff);
                samplesToGate = -1.0;
            }

            if (samplesToNextStep <= 0.0)
            {
                flushActive (onNoteOff);

                const double stepLength = samplesPerStep
                                          * ((stepIndex % 2 == 1) ? (1.0 - swing * 0.5)
                                                                 : (1.0 + swing * 0.5));

                trigger (onNoteOn);

                samplesToGate = stepLength * juce::jlimit (0.05, 1.0, (double) config.gate / 100.0);
                samplesToNextStep = stepLength;
                ++stepIndex;
                continue;
            }

            double dt = remaining;
            if (samplesToGate >= 0.0)
                dt = juce::jmin (dt, samplesToGate);
            dt = juce::jmin (dt, samplesToNextStep);

            if (dt <= 0.0)
                break;

            remaining -= dt;
            if (samplesToGate >= 0.0)
                samplesToGate -= dt;
            samplesToNextStep -= dt;
        }
    }

    int getActiveNoteCount() const noexcept { return activeCount; }
    int getHeldNoteCount() const noexcept { return heldCount; }

private:
    static double beatsForRate (int index) noexcept
    {
        switch (index)
        {
            case 0: return 1.0;      // 1/4
            case 1: return 0.5;      // 1/8
            case 2: return 1.0 / 3.0; // 1/8T
            case 3: return 0.25;     // 1/16
            case 4: return 0.125;    // 1/32
            default: return 0.25;
        }
    }

    float nextRandom() noexcept
    {
        rngState = rngState * 1664525u + 1013904223u;
        return (float) (rngState >> 8) / (float) (1u << 24);
    }

    float heldVelocity() const noexcept
    {
        float v = 0.85f;
        for (int i = 0; i < 128; ++i)
            if (held[(size_t) i])
                v = juce::jmax (v, velocities[(size_t) i]);
        return v;
    }

    template <typename NoteOnFn>
    void trigger (NoteOnFn&& onNoteOn)
    {
        // 128 notes x 4 octaves can all be held at once.
        std::array<int, 512> expanded {};
        int count = 0;

        for (int octave = 0; octave < juce::jlimit (1, 4, config.octaves); ++octave)
            for (int note = 0; note < 128; ++note)
                if (held[(size_t) note] && note + 12 * octave <= 127 && count < (int) expanded.size())
                    expanded[(size_t) count++] = note + 12 * octave;

        if (count == 0)
            return;

        const float velocity = heldVelocity();

        if (config.mode == ArpMode::Chord)
        {
            activeCount = juce::jmin (count, maxChordNotes);
            for (int i = 0; i < activeCount; ++i)
            {
                active[(size_t) i] = expanded[i];
                onNoteOn (expanded[i], velocity);
            }
            ++patternIndex;
            return;
        }

        int index = 0;

        switch (config.mode)
        {
            case ArpMode::Down:
                index = (count - 1) - (patternIndex % count);
                break;

            case ArpMode::UpDown:
            {
                const int period = juce::jmax (1, 2 * count - 2);
                const int k = patternIndex % period;
                index = k < count ? k : period - k;
                break;
            }

            case ArpMode::Random:
                index = (int) (nextRandom() * (float) count) % count;
                break;

            case ArpMode::Custom:
            {
                const int stepCount = juce::jlimit (1, (int) config.steps.size(), config.stepCount);
                const auto& step = config.steps[(size_t) (stepIndex % stepCount)];

                // A muted step still advances the clock, it just plays nothing.
                if (! step.active)
                {
                    activeCount = 0;
                    ++patternIndex;
                    return;
                }

                const int note = juce::jlimit (0, 127,
                                               expanded[(size_t) (patternIndex % count)] + step.semitone);
                const float stepVelocity = juce::jlimit (0.0f, 1.0f,
                                                         velocity * (step.accent ? 1.0f : 0.8f));

                active[0] = note;
                activeCount = 1;
                onNoteOn (note, stepVelocity);
                ++patternIndex;
                return;
            }

            case ArpMode::Up:
            default:
                index = patternIndex % count;
                break;
        }

        active[0] = expanded[index];
        activeCount = 1;
        onNoteOn (expanded[index], velocity);
        ++patternIndex;
    }

    template <typename NoteOffFn>
    void flushActive (NoteOffFn&& onNoteOff)
    {
        for (int i = 0; i < activeCount; ++i)
            if (active[(size_t) i] >= 0)
                onNoteOff (active[(size_t) i]);

        activeCount = 0;
        active.fill (-1);
    }

    ArpConfig config;
    double sampleRate = 48000.0;

    std::array<bool, 128> held {};
    std::array<float, 128> velocities {};
    int heldCount = 0;

    std::array<int, maxChordNotes> active {};
    int activeCount = 0;

    int patternIndex = 0;
    int stepIndex = 0;
    double samplesToNextStep = 0.0;
    double samplesToGate = -1.0;

    juce::uint32 rngState = 0x1234567u;
};

} // namespace overlay80::arp
