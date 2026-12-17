#pragma once
#include "../Compat.h"
#include "../Compat.h"
#include <array>
#include <memory>
#include "../State/PresetSchema.h"

namespace overlay80::mod { class ModulationEngine; }

namespace overlay80::fxrack {

// UI FX rack order/units (src/types/synth.ts):
// chorus, phaser, flanger, tape, drift, delay, reverse, glitch, reverb, filter, eq, compressor
//
// DSP is ported from the existing Overlay plugins / shared headers:
// - Shared/fx: Lfo, ModDelay, Biquad, Compressor, Saturator  (from Overlay-Modulator)
// - Shared/csdsp: Csdsp.h (Biquad, DelayLine, Allpass, softClip, BitCrusher, EnvFollower)
//   (from Overlay-Channel-Strip)
//
// All values below use the same 0..100 units as the React UI; the engine does the
// unit conversion (Hz, ms, dB, linear gain) internally.

enum class FxUnit {
    Chorus, Phaser, Flanger, Tape, Drift, Delay, Reverse, Glitch, Reverb, Filter, Eq, Compressor, Count
};

struct RouteMask
{
    bool a = true;
    bool b = true;
    bool c = true;
    bool d = true;

    bool allows (SynthId id) const noexcept
    {
        switch (id)
        {
            case SynthId::A: return a;
            case SynthId::B: return b;
            case SynthId::C: return c;
            case SynthId::D: return d;
        }
        return true;
    }
};

struct FxUnitState
{
    bool enabled = false;
    RouteMask routeTo;
};

// Runtime values mirroring the UI FxRackParams fields (0..100 unless noted).
struct FxParams
{
    struct Chorus     { int mode = 2;      float rate = 32, depth = 64, spread = 82, mix = 58, feedback = 10, width = 50; } chorus;      // mode: 0 I, 1 II, 2 I+II, 3 JUNO
    struct Phaser     { int stages = 1;    float rate = 28, depth = 56, feedback = 42, center = 54, mix = 44; } phaser; // stages index 0=4,1=8,2=12
    struct Flanger    { int polarity = 1;  float rate = 22, depth = 48, manual = 50, resonance = 38, mix = 38; } flanger; // 0 POS,1 TZF,2 NEG
    struct Tape       { float drive = 34, bias = 54, tone = 62, flutter = 18, output = 68, h2 = 0, h3 = 0;
                        float wow = 18, wowRate = 30, flutterRate = 40, wear = 10, noise = 8,
                              width = 50, speed = 50, stop = 0; int emphasis = 0; } tape; // 0 OFF, 1 NAB, 2 IEC
    struct Drift      { float rate = 24, wobble = 32, stereo = 58, age = 40, mix = 35; } drift;
    struct Delay      { bool sync = true;  float time = 45, feedback = 42, hiCut = 66, width = 78, mix = 32, duck = 0;
                        bool pingPong = false;
                        float fbLow = 0, fbHigh = 100, modRate = 20, modDepth = 20, output = 50; } delay;
    struct Reverse    { int windowSize = 1; float window = 52, smooth = 44, pitch = 50, feedback = 34, mix = 38; } reverse; // 0 1/4, 1 1/2, 2 1 BAR
    struct Glitch     { int mode = 0;      float prob = 35, division = 50, crush = 28, stutter = 42, mix = 32; } glitch;  // 0 RPT, 1 SLICE, 2 BIT
    struct Reverb     { int mode = 0; int plateModel = 1;
                        float preDelay = 24, decay = 68, size = 74, damping = 44, mix = 44;
                        float drive = 0, lowCut = 0, highCut = 100, tilt = 50, width = 50,
                              modRate = 30, modDepth = 50, output = 50;
                        bool modPost = true, eqOn = true;
                        float eqLowFreq = 35, eqHighFreq = 72, eqLowGain = 50, eqHighGain = 50; } reverb;  // 0 PLATE, 1 HALL, 2 SHIMMER
    struct Filter     { int type = 0;      float cutoff = 68, resonance = 34, drive = 26, envFollow = 62, mix = 100, h2 = 0, h3 = 0;
                        int lfoShape = 0;  float lfoRate = 30, lfoCutoff = 50, lfoReso = 50;      // amounts 50 = no mod
                        int seqSteps = 16; float seqRate = 50, seqSmooth = 20, seqCutoff = 0;         // seqCutoff 0 = no mod
                        std::array<float, 16> seqValues { 50, 50, 50, 50, 50, 50, 50, 50,
                                                         50, 50, 50, 50, 50, 50, 50, 50 }; } filter; // 0 LP24,1 LP12,2 BP12,3 HP24,4 NOTCH,5 FORMANT,6 MOOG,7 M12
    struct Eq         { int character = 0; float lowGain = 56, lowMidGain = 47, highMidFreq = 58, highMidGain = 54, highGain = 60, output = 52, h2 = 0, h3 = 0;
                        float lowFreq = 30, lowMidFreq = 30, highFreq = 50;
                        float lowQ = 30, lowMidQ = 30, highMidQ = 30, highQ = 30;
                        bool hpfOn = false, lpfOn = false, msMode = false;
                        float hpfFreq = 20, lpfFreq = 80;
                        int lowShape = 1, lowMidShape = 0, highMidShape = 0, highShape = 1; // 0 PEAK, 1 SHELF
                        float band5Freq = 40, band5Gain = 50, band5Q = 30;
                        float band6Freq = 60, band6Gain = 50, band6Q = 30; } eq; // 0 CONSOLE,1 TUBE,2 SURGICAL
    struct Compressor { float threshold = 62, ratio = 38, attack = 30, release = 46, makeup = 54;
                        float scHpf = 0, mix = 100, knee = 25; } compressor;

    double bpm = 120.0;
};

class FxRackEngine
{
public:
    FxRackEngine();
    ~FxRackEngine();

    void prepare (double sampleRate, int samplesPerBlock, int numChannels);
    void reset();

    // Called when any FX parameter changes (or once per block).
    void setParams (const FxParams& params);
    void setTempo (double bpm);

    void setUnitEnabled (FxUnit unit, bool enabled);
    void setUnitRoute (FxUnit unit, SynthId synth, bool enabled);
    bool isUnitEnabled (FxUnit unit) const;
    bool unitAllowsSource (FxUnit unit, SynthId synth) const;

    // Process the accumulated FX send bus (stereo). Units run in the UI rack order.
    void process (juce::AudioBuffer<float>& wetBus);

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;

    FxRackEngine (const FxRackEngine&) = delete;
    FxRackEngine& operator= (const FxRackEngine&) = delete;
};

} // namespace overlay80::fxrack
