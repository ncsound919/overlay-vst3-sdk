#pragma once

#include <array>
#include <atomic>

namespace vocalprep
{

// One fixed resonance captured by the static analyzer: where it sits and how
// strongly it stood above the local spectral envelope (0..1; 12 dB of excess
// after sensitivity maps to 1). ResDepth scales it when the suppressor runs.
struct StaticBand
{
    float freqHz   = 0.0f;
    float strength = 0.0f;
};

// Static analyze/apply mode for the resonance stage.
//
// Averages the magnitude spectrum over up to 4 s of frames louder than
// -50 dBFS, picks up to 12 peaks that stand above the local envelope, and
// holds them on request. The adaptive detector's live list is untouched: this
// is a separate fixed set used when ResMode = Static.
//
// Threading: start/stop/apply/clear and the held-band readers are safe to call
// from the message thread; update() runs on the audio thread. Capture requests
// are picked up at the next hop boundary, and bands cross threads through
// atomics only - no locks, no allocation and no unbounded waits anywhere.
class StaticResonance
{
public:
    static constexpr int kMaxBands = 12;

    void prepare (double sampleRate, int hopSize) noexcept;
    // Clears the capture and the analyzed set. Held bands are user state and
    // survive a reset; use clearHeld() to flatten them.
    void reset () noexcept;

    // Message thread. startCapture() publishes "capturing" immediately; the
    // audio thread resets the accumulator at the next hop.
    void  startCapture () noexcept;
    void  stopCapture () noexcept;
    bool  isCapturing () const noexcept { return capturing_.load (std::memory_order_acquire); }
    float progress () const noexcept { return progress_.load (std::memory_order_relaxed); }

    // Audio thread, once per FFT hop. Frames at or below -50 dBFS are skipped.
    void update (const float* magnitudeDb, int numBins, double binHz,
                 float levelDb, float sensitivityDb, float rangeLoHz, float rangeHiHz) noexcept;

    // Message thread. apply freezes the last completed analysis; clear
    // flattens the held set.
    void applyAnalyzed () noexcept;
    void clearHeld () noexcept;

    int       numHeld () const noexcept { return heldCount_.load (std::memory_order_acquire); }
    StaticBand heldBand (int index) const noexcept;

    // State restore (message thread).
    void setHeld (const StaticBand* bands, int numBands) noexcept;

    // Audio thread: returns the current held set into dest and caches it, so
    // a single publish is seen by every later hop until the next one.
    int fetchHeldBands (StaticBand* dest, int maxBands) noexcept;

private:
    static constexpr int kMaxBins       = 2049; // FFT 4096 / 2 + 1
    static constexpr int kMaxTableBands = 128;
    static constexpr int kMedianRadius  = 12;   // +/-1 octave at 1/12-octave spacing

    struct Snapshot
    {
        int                              count = 0;
        std::array<StaticBand, kMaxBands> bands {};
    };

    void beginCapture () noexcept;
    void finishCapture (float sensitivityDb, float rangeLoHz, float rangeHiHz) noexcept;
    void mapBins (double binHz, int numBins) noexcept;
    void publishAnalyzed (const StaticBand* bands, int count) noexcept;
    int  readAnalyzed (StaticBand* dest, int maxBands) const noexcept;
    void publishHeld (const StaticBand* bands, int count) noexcept;

    double sampleRate_ = 48000.0;
    int    hopSize_    = 512;
    int    maxFrames_  = 375;
    int    numBins_    = 0;
    double binHz_      = 0.0;
    int    tableBands_ = 0;

    std::array<float, kMaxTableBands> centreHz_ {};
    std::array<int, kMaxTableBands>   binStart_ {};
    std::array<int, kMaxTableBands>   binEnd_ {};
    std::array<float, kMaxTableBands> tableLevel_ {};
    std::array<float, kMaxTableBands> tableEnvelope_ {};
    std::array<float, kMaxTableBands> tableDeviation_ {};

    std::array<float, kMaxBins> sumDb_ {};
    std::array<float, kMaxBins> averageDb_ {};
    int frames_ = 0;

    std::atomic<bool>  capturing_ { false };
    std::atomic<bool>  startRequest_ { false };
    std::atomic<bool>  stopRequest_ { false };
    std::atomic<float> progress_ { -1.0f };

    // Analyzed set: the audio thread is the only writer; the message thread
    // reads it through a sequence counter with bounded retries.
    std::atomic<unsigned> analyzedSeq_ { 0 };
    std::atomic<int>      analyzedCount_ { 0 };
    std::array<std::atomic<float>, kMaxBands> analyzedFreq_ {};
    std::array<std::atomic<float>, kMaxBands> analyzedStrength_ {};

    // Held set: the message thread is the only writer. uiHeld*_ are atomics so
    // any thread can read the current set; the audio side claims published
    // slots from a four-slot ring (free-slot mask) so it never waits and the
    // writer never overwrites a slot that is being read.
    std::atomic<int>                  heldCount_ { 0 };
    std::array<std::atomic<float>, kMaxBands> uiHeldFreq_ {};
    std::array<std::atomic<float>, kMaxBands> uiHeldStrength_ {};
    std::array<Snapshot, 4>           heldSlots_ {};
    std::atomic<unsigned>             heldFreeMask_ { 0xFu };
    std::atomic<int>                  heldPublished_ { -1 };
    Snapshot                          heldCache_ {}; // audio thread only
};

} // namespace vocalprep
