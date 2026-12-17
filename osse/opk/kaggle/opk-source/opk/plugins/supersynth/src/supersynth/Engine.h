#pragma once

// Framework-free engine abstraction for the SuperSynth port. Mirrors the
// original plugin's Engine interface without any JUCE dependency.

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "Support.h"

namespace ss {

struct EngineContext {
    double sampleRate = 44100.0;
    int maxBlockSize = 512;
};

struct EngineControlDescriptor {
    int id = 0;              // stable control id within the engine descriptor space
    const char* name = nullptr;
    const char* group = nullptr;
    float defaultNorm = 0.0f; // 0..1 normalized
};

class Engine {
  public:
    virtual ~Engine() = default;
    virtual const char* getName() const = 0;
    virtual void prepare(const EngineContext& ctx) { context = ctx; }
    virtual void releaseResources() {}
    virtual void reset() {}
    virtual void handleMidi(const MidiMessage&) {}
    virtual void process(AudioBuffer& buffer, MidiBuffer& midi) = 0;

    // Versioned binary state. The default is the program index, which is all
    // the ROM players need; voice engines override with their full state.
    virtual void getState(MemoryBlock& dest) const {
        MemoryOutputStream out(dest, false);
        out.writeInt(1); // version
        out.writeInt(getProgram());
    }
    virtual void setState(const void* data, int size) {
        if (data == nullptr || size < 8) return;
        MemoryInputStream in(data, static_cast<std::size_t>(size), false);
        const int version = in.readInt();
        if (version < 1) return;
        setProgram(in.readInt());
    }

    /** True when setState() also understands the React panels' JSON voice state. */
    virtual bool handlesJsonState() const { return false; }
    virtual String getStatus() const { return String(); }
    virtual bool loadPatchData(const void* data, int size) {
        ignoreUnused(data, size);
        return false;
    }

    // Optional program/sound selection for multi-timbral use.
    virtual void setProgram(int) {}
    virtual int getProgram() const { return 0; }

    // Optional host-automatable macro controls (no-op by default).
    virtual void setCutoff(float) {}
    virtual void setResonance(float) {}
    virtual void setEnvAmount(float) {}
    virtual void setAttack(float) {}
    virtual void setDecay(float) {}
    virtual void setSustain(float) {}
    virtual void setReleaseTime(float) {}
    virtual void setLfoRate(float) {}
    virtual void setLfoDepth(float) {}
    virtual void setWavePosition(float) {}
    virtual void setDrive(float) {}
    virtual void setKeytrack(float) {}
    virtual void setGlide(float) {}
    virtual void setSpread(float) {}

    virtual std::vector<EngineControlDescriptor> getControlDescriptors() const {
        return {
            {1, "Cutoff", "Filter", 0.8f},       {2, "Resonance", "Filter", 0.09f},
            {3, "Env Amount", "Filter", 0.5f},   {4, "Attack", "Amp Env", 0.002f},
            {5, "Decay", "Amp Env", 0.05f},      {6, "Sustain", "Amp Env", 0.7f},
            {7, "Release", "Amp Env", 0.04f},    {8, "LFO Rate", "Mod", 0.1f},
            {9, "LFO Depth", "Mod", 0.2f},       {10, "Wave/Position", "Osc", 0.5f},
            {11, "Drive", "Tone", 0.0f},         {12, "Keytrack", "Filter", 0.0f},
            {13, "Glide", "Voice", 0.0f},        {14, "Spread", "Voice", 0.0f},
        };
    }

    virtual void setNormalizedControl(int id, float norm) {
        norm = clampValue(0.0f, 1.0f, norm);
        switch (id) {
            case 1: setCutoff(20.0f + norm * 19980.0f); break;
            case 2: setResonance(0.1f + norm * 11.9f); break;
            case 3: setEnvAmount(norm); break;
            case 4: setAttack(0.001f + norm * 4.999f); break;
            case 5: setDecay(0.01f + norm * 7.99f); break;
            case 6: setSustain(norm); break;
            case 7: setReleaseTime(0.01f + norm * 9.99f); break;
            case 8: setLfoRate(0.01f + norm * 19.99f); break;
            case 9: setLfoDepth(norm); break;
            case 10: setWavePosition(norm); break;
            case 11: setDrive(norm); break;
            case 12: setKeytrack(norm); break;
            case 13: setGlide(norm * 2.0f); break; // 0..2 s
            case 14: setSpread(norm); break;
            default: break;
        }
    }

  protected:
    EngineContext context;
};

using EngineFactoryFn = std::unique_ptr<Engine> (*)(int nativeIndex);

} // namespace ss
