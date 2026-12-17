#pragma once
#include "../Compat.h"
#include <array>
#include <vector>

namespace overlay80::granular {

/** Source character selected by the NYX GRN / PAD / AIR buttons
    (`synth.D.waveform`: grain = "GRN", saw = "PAD", sine = "AIR"; the other
    waveform choices fall back to their closest character). */
enum class SourceMode { Grain, Pad, Air };

/** Mirrors the UI filter selector: LP24, LP12, BP12, HP12. */
enum class FilterMode { LowPass24, LowPass12, BandPass12, HighPass12 };

/** UI contract for SYNTH D "Nyx" (src/components/pages/QuadSynthGrid.tsx):

      waveform    -> source character (GRN / PAD / AIR)
      subOrIndex  -> grain density (DENSITY knob and XY pad X)
      shapeOrFold -> shimmer pitch (SHIMMER knob and XY pad Y)
      detune      -> drift
      cutoff      -> air cut, resonance -> air resonance
      drive       -> warmth
      attack      -> bloom, decay/sustain/release -> envelope tail
      envAmount   -> filter envelope depth
      pan         -> cloud position, level -> output
      glide       -> pitch glide between notes
      octave      -> transpose

    Values are the raw 0..100 UI values; the processor converts them to DSP
    units internally so presets and the WebView bridge stay 1:1.

    The extended grain controls (size, spray, reverse, window, pitch jitter,
    width, scan, probability, freeze) follow the feature set shared by Beads,
    Granulator, Portal and Landforms. They are APVTS parameters
    (`synth.D.*`) and can be surfaced in the Nyx panel later without changing
    the DSP contract.
*/
struct GranularLayerParams
{
    int waveformIndex = 6;
    SourceMode sourceMode = SourceMode::Grain;
    FilterMode filterMode = FilterMode::LowPass24;

    float density = 50.0f;    // DENSITY / XY X
    float shimmer = 50.0f;    // SHIMMER / XY Y
    float drift = 40.0f;      // DRIFT
    float cutoff = 60.0f;     // AIR CUT
    float resonance = 20.0f;  // air resonance
    float envAmount = 50.0f;  // 50 = no filter envelope
    float drive = 20.0f;      // WARMTH

    float attack = 30.0f;     // BLOOM
    float decay = 50.0f;
    float sustain = 70.0f;
    float release = 50.0f;    // TAIL

    float level = 100.0f;     // set to 100 by the processor (combinator owns level)
    float pan = 50.0f;        // set to 50 by the processor (combinator owns pan)
    float glide = 0.0f;
    float octave = 0.0f;

    float pitchBendSemitones = 0.0f;
    float transposeSemitones = 0.0f;

    // ---- extended grain controls -------------------------------------
    float grainSize = 50.0f;    // 0..100 -> 0.25x..2x of the mode's base size
    float spray = 20.0f;        // 0..100 -> position scatter around the scan point
    float reverse = 0.0f;       // 0..100 -> chance a grain plays backwards
    int windowShape = 0;       // 0 Hann, 1 Tukey, 2 Triangle, 3 Expo, 4 Rect
    float pitchJitter = 8.0f;   // 0..100 -> random per-grain transposition
    float width = 70.0f;        // 0..100 -> per-grain stereo spread
    float scan = 20.0f;        // 0..100 -> speed of the position scan
    float probability = 100.0f; // 0..100 -> chance a scheduled grain fires
    bool freeze = false;       // hold the scan position (and override spray)
};

/** One NYX granular voice.

    Architecture: per-voice band-limited source loop -> grain scheduler -> grain
    pool (windowed grains with per-grain pitch/pan/direction) -> warmth drive ->
    resonant state-variable filter -> ADSR bloom/tail -> output.

    The source loop is generated at the note frequency with an exact integer
    number of cycles, so it loops seamlessly. Grain playback rate follows the
    voice frequency, shimmer (up to +1 octave), drift (random detune) and pitch
    jitter, which keeps pitch tracking and shimmer independent from the source.

    prepare() allocates and must run on the message thread. Everything else is
    real-time safe. Rendering is stereo; the combinator applies layer level/pan
    afterwards.
*/
class GranularLayerProcessor
{
public:
    void prepare (double sampleRate, int maximumBlockSize);
    void reset() noexcept;

    void noteOn (int midiNote, float velocity01) noexcept;
    void noteOff() noexcept;

    bool isActive() const noexcept { return active; }
    int getNote() const noexcept { return midiNote; }

    void render (juce::AudioBuffer<float>& buffer,
                 int startSample,
                 int numSamples,
                 const GranularLayerParams& params) noexcept;

    int getActiveGrainCount() const noexcept;
    int getGrainLengthSamples() const noexcept { return grainLengthSamples; }

    // First-order ADAA delays the drive by half a sample. That is less than one
    // sample, so it is not reported for host delay compensation.
    int getLatencySamples() const noexcept { return 0; }
    float getScanPosition() const noexcept { return scanPosition; }
    float getCurrentFrequency() const noexcept { return currentFrequency; }

private:
    struct Grain
    {
        bool active = false;
        bool reverse = false;
        int windowType = 0;
        int age = 0;
        int length = 0;
        double position = 0.0;
        float rate = 1.0f;
        float gainL = 0.7f;
        float gainR = 0.7f;
        float windowPos = 0.0f;
        float windowInc = 0.0f;
    };

    struct TptFilter
    {
        void setSampleRate (double newSampleRate) noexcept { sr = (float) newSampleRate; }
        void reset() noexcept { ic1 = ic2 = 0.0f; }
        void set (float cutoffHz, float resonance01) noexcept;
        void process (float v0, float& low, float& band, float& high) noexcept;

        float sr = 48000.0f;
        float k = 2.0f;
        float a1 = 0.0f, a2 = 0.0f, a3 = 0.0f;
        float ic1 = 0.0f, ic2 = 0.0f;
    };

    struct Smoothed
    {
        float current = 0.0f;
        float target = 0.0f;
        float coefficient = 0.01f;

        void setTarget (float t) noexcept { target = t; }
        float next() noexcept
        {
            current += (target - current) * coefficient;
            return current;
        }
    };

    enum class EnvStage { idle, attack, decay, sustain, release };

    void rebuildSource (int waveformIndex, float frequency, float maxPlaybackRate) noexcept;
    float readSource (double position) const noexcept;
    float nextRandom() noexcept;
    void spawnGrain (const GranularLayerParams& params) noexcept;
    void updateEnvelopeParams (const GranularLayerParams& params) noexcept;
    float nextEnvelope() noexcept;
    static float windowAt (int type, float phase01) noexcept;

    static constexpr int maxGrains = 64;
    static constexpr int windowSize = 2048;
    static constexpr int numWindowTypes = 5;

    double sampleRate = 48000.0;
    int maximumBlockSize = 0;

    int maxSourceLength = 0;
    std::vector<float> source;
    std::array<std::vector<float>, numWindowTypes> windows;
    int sourceLength = 0;
    float sourceFrequency = 0.0f;
    int sourceWaveform = -1;
    bool needsSourceRebuild = true;

    std::array<Grain, maxGrains> grains {};
    int grainLengthSamples = 0;
    float spawnAccumulator = 0.0f;
    float scanPosition = 0.0f;
    juce::uint32 rngState = 0x1234567u;

    int midiNote = -1;
    float velocity = 0.85f;
    float currentFrequency = 440.0f;
    float targetFrequency = 440.0f;
    float glideCoefficient = 1.0f;

    EnvStage envStage = EnvStage::idle;
    float envValue = 0.0f;
    float envSustain = 0.7f;
    float attackCoefficient = 0.01f;
    float decayCoefficient = 0.001f;
    float releaseCoefficient = 0.001f;

    Smoothed cutoffSmoother, driveSmoother;
    bool smoothersInitialised = false;

    // Previous drive inputs for the antiderivative anti-aliasing of tanh.
    float lastDriveL = 0.0f, lastDriveR = 0.0f;

    TptFilter filterL[2], filterR[2];

    bool active = false;
};

} // namespace overlay80::granular
