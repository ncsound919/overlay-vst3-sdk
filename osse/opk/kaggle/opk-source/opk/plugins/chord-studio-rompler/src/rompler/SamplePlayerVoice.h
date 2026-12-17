#pragma once

// One polyphonic voice: sample playback (loop / crossfade / granular /
// time-preserving), amp + filter envelopes, two per-voice LFOs, a small mod
// matrix, and a per-voice state-variable filter.
//
// Ported from the JUCE plugin's SamplePlayerVoice.{h,cpp}. The juce::Synthesiser
// base is replaced by romp::Voice, juce::ADSR by synth_foundation::AdsrEnvelope,
// juce::dsp::StateVariableTPTFilter by the local TPT SVF, and juce::Random by
// the seeded Rng. The DSP logic is otherwise unchanged.
//
// Audio-thread contract: renderAdd allocates and locks nothing; all scratch is
// sized in prepare().

#include <array>
#include <cstdint>
#include <vector>

#include <AnalogCore.hpp>
#include <opk/process.h>
#include <synth_foundation/AdsrEnvelope.h>

#include "AudioBuffer.h"
#include "GrainCloud.h"
#include "Modulation.h"
#include "Rng.h"
#include "SampleSource.h"
#include "StateVariableFilter.h"
#include "StretchStage.h"
#include "Voice.h"

namespace romp {

enum class SustainMode {
    loop = 0,      // wrap at the loop end
    crossfade = 1, // pre-roll crossfade across the loop seam
    granular = 2   // windowed grain cloud
};

enum class PitchMode {
    chromatic = 0,    // classic repitch: playback rate follows the note
    timePreserve = 1  // loop/crossfade via StretchStage; granular natively
};

enum class GenMode { off = 0, random = 1, cycle = 2 };

class SamplePlayerVoice final : public Voice {
  public:
    SamplePlayerVoice();

    void prepare(double sampleRate, int maxBlockSize, int numChannels) override;
    void setVoiceSeed(std::uint32_t seed);
    void resetEngineState() noexcept;

    // Raw pointers published by the processor's atomic slots; safe because
    // every published object is pinned until no voice can reference it.
    void setSource(const SampleSource* newSource) { pendingSource = newSource; }
    void setPool(const SamplePoolView* newPool) { pendingPool = newPool; }
    void setGenerativeMode(GenMode m, float probability) {
        genMode = m;
        genProbability = std::clamp(probability, 0.0f, 1.0f);
    }

    // --- parameter snapshots, pushed from the processor -------------------
    void setAdsrParameters(float attack, float decay, float sustain, float release) {
        adsrAttack = attack;
        adsrDecay = decay;
        adsrSustain = sustain;
        adsrRelease = release;
    }
    void setFilterEnvParameters(float attack, float decay, float sustain, float release) {
        fenvAttack = attack;
        fenvDecay = decay;
        fenvSustain = sustain;
        fenvRelease = release;
    }
    void setSustainMode(SustainMode m) { sustainMode = m; }
    void setPitchMode(PitchMode m) { pitchMode = m; }
    void setLoopPoints(double startNormalised, double endNormalised);
    void setCrossfade(double fractionOfLoop);
    void setCrossfadeCurve(int curve) { crossfadeCurve = std::clamp(curve, 0, 1); }
    void setLoopEnabled(bool enabled) { loopEnabled = enabled; }
    void setGranularParams(const GrainCloudParams& p) { grainParams = p; }
    void setLevel(float newLevel) { level = newLevel; }
    void setFilterSettings(const FilterSettings& f) { filterSettings = f; }
    void setLfoSettings(int index, const LfoSettings& l);
    void setModMatrix(const ModMatrix& m) { modMatrix = m; }
    void setModWheel(float v) { modWheel = std::clamp(v, 0.0f, 1.0f); }
    void setPitchBendRange(int semitones) { bendRangeSemitones = std::clamp(semitones, 1, 24); }
    int getStretchLatencySamples() const noexcept { return stretch.getLatencySamples(); }
    bool isUsingStretch() const noexcept;

    // --- analog character -------------------------------------------------
    // 0 = laboratory-matched unit, 1 = a real voice board's spread. Seeded
    // per voice, so the same voice is always the same "unit".
    void setComponentSpread(float spread);
    float getComponentSpread() const noexcept { return componentSpread; }

    // Shared engine rail (one analog::PowerSupply for the whole synth).
    void setPowerSupply(const analog::PowerSupply& supply) noexcept {
        psuPitchCents = supply.pitchCents();
        psuCutoffScale = supply.cutoffScale();
        psuGainScale = supply.gainScale();
    }
    float getPsuGainScale() const noexcept { return psuGainScale; }

    void requestFastRelease() override;
    float getActivityLevel() const noexcept override { return envelopeLevel; }

    void startNote(int midiNoteNumber, float velocity, int pitchWheel) override;
    void stopNote(float velocity, bool allowTailOff) override;
    void pitchWheelMoved(int newValue) override;
    void controllerMoved(int controllerNumber, int newValue) override;
    void renderAdd(const opk::AudioBlock& output, int startSample, int numSamples) override;

    bool isVoiceActive() const override { return active; }
    int getCurrentlyPlayingNote() const override { return currentNote; }

  private:
    float readLooped(int channel, double pos, double rate) const noexcept;
    void computeBaseReadRate();
    void resolveLoopForSource();
    SampleSourcePtr pickSource(int note);
    float voiceGain() const noexcept { return level * velocityGain * expressionGain; }
    void clearCurrentNote() noexcept {
        active = false;
        currentNote = -1;
    }

    void updateModulation(int chunkSamples);
    bool generateChunk(AudioBuffer& scratch, int numSamples);
    void refreshTolerance();
    void resetAnalogState() noexcept;
    float servo(float x, int channel) noexcept;
    float slewLimit(float x, int channel) noexcept;

    SampleSourcePtr source;
    const SampleSource* pendingSource = nullptr;
    const SamplePoolView* pendingPool = nullptr;
    GenMode genMode = GenMode::off;
    float genProbability = 0.5f;
    int cycleIndex = 0;
    Rng random{0xC0FFEE11u};

    synth_foundation::AdsrEnvelope adsr;
    float adsrAttack = 0.005f, adsrDecay = 0.2f, adsrSustain = 0.8f, adsrRelease = 0.4f;
    synth_foundation::AdsrEnvelope filterAdsr;
    float fenvAttack = 0.005f, fenvDecay = 0.2f, fenvSustain = 0.8f, fenvRelease = 0.4f;

    SustainMode sustainMode = SustainMode::loop;
    PitchMode pitchMode = PitchMode::chromatic;
    GrainCloudParams grainParams;

    GrainCloud cloud;
    StretchStage stretch;
    StateVariableFilter vcf;

    FilterSettings filterSettings;
    LfoSettings lfo[2];
    ModMatrix modMatrix;
    float modWheel = 0.0f;
    double lfoPhase[2]{0.0, 0.0};

    // Per-chunk modulation results.
    double modCutoffOct = 0.0;
    double modResonance = 0.0;
    double modPitchSemis = 0.0;
    float modLevel = 1.0f;
    double modGrainSize = 1.0;
    double modGrainDensity = 1.0;

    double position = 0.0;
    double baseReadRate = 1.0; // includes sample-rate and pitch ratio
    double readRate = 1.0;    // baseReadRate * pitch modulation
    double pitchRatio = 1.0;
    double currentMipRatio = 1.0;

    double loopStartNorm = 0.0;
    double loopEndNorm = 1.0;
    double crossfadeNorm = 0.02;
    int crossfadeCurve = 0;

    double loopStart = 0.0;
    double loopEnd = 0.0;
    double crossfadeLen = 0.0;
    bool loopEnabled = false;

    int currentNote = -1;
    bool active = false;
    int currentMidiNote = 60;
    int bendRangeSemitones = 2;
    double bendSemitones = 0.0;

    float velocityGain = 1.0f;
    float expressionGain = 1.0f;
    float level = 1.0f;

    int declickSamples = 0;
    bool granularReleasing = false;
    int stretchEndCounter = 0;
    float envelopeLevel = 0.0f;

    // --- analog voice chain ---------------------------------------------
    int voiceSeed = 1;
    float componentSpread = 0.30f;
    analog::Tolerance tolerance;
    bool toleranceValid = false;

    float psuPitchCents = 0.0f;
    float psuCutoffScale = 1.0f;
    float psuGainScale = 1.0f;

    // One VCA / reconstruction filter / servo per output channel: a real
    // board has a separate VCA per side, and the thump must not differ
    // between channels or the stereo image collapses at note-on.
    analog::AnalogVca vca[2];
    analog::OtaFilter recon[2];
    float servoX[2]{}, servoY[2]{}, slewZ[2]{};

    AudioBuffer stretchIn, stretchOut, voiceScratch;
    std::vector<float> envScratch;
    int maxBlock = 512;
    int configuredChannels = 2;
    double sampleRate = 44100.0;

    static constexpr int kControlBlock = 32;
};

} // namespace romp
