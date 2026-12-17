#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "BarkModel.h"
#include "Fft.h"
#include "GainComputer.h"
#include "LoudnessMatcher.h"
#include "MaskingModel.h"
#include "MinPhase.h"
#include "ToneLearner.h"

namespace supalevel::dsp
{
    /// The SupaLevel spectral engine: 1024/256 Hann STFT, 24-Bark masking with
    /// temporal (forward) masking, the excess-normalised tame/recover gain rule
    /// with bias/tilt/boost/trim/tone, frequency + time smoothing, cepstral
    /// minimum-phase reconstruction (or zero-phase), stereo link, a delay-matched
    /// bypass/delta path, the output soft-clip limiter and the K-weighted
    /// loudness-matched A/B.
    class SupaLevelEngine
    {
    public:
        struct Params
        {
            double recover { 0.0 };
            double tame { 0.0 };
            double bias { 0.0 };
            double brighten { 0.0 };
            double boost { 0.0 };
            int listen { 0 };              // 0 processed, 1 bypass, 2 delta
            bool limit { true };
            double outGainDb { 0.0 };
            bool link { true };
            bool minPhase { true };
            bool punch { true };
            bool earWeighting { true };
            bool loudMatch { true };
            bool toneLearn { true };
            double trimDb[kNumBands] { };
        };

        void prepare (double sampleRate, int maxBlockSize);
        void reset();
        void setParams (const Params& p) { params_ = p; }
        void setTrimCurve (const double* bands);   // NUM_BANDS target

        void process (float* left, float* right, int numSamples) noexcept;

        int latencySamples() const noexcept { return latency_; }
        double truePeakDb() const noexcept { return matcher_.truePeakDb(); }
        double matchDb() const noexcept { return matcher_.matchGainDb(); }
        bool punchFlag() const noexcept { return punchFlag_; }
        bool limitActive() const noexcept { return limitActive_; }

        /// Latest per-bin gain curve (dB) for the analyser display.
        const double* lastGainDb() const noexcept { return lastGainDb_.data(); }

    private:
        struct Channel
        {
            std::vector<double> xring;      // kFftSize analysis ring
            std::vector<double> ola;        // kFftSize overlap-add accumulator
            std::vector<double> re, im;     // FFT scratch
            std::vector<double> olaWin;     // synthesis scratch
            std::vector<double> dry;        // dry delay ring
            std::vector<double> gainSmoothed;
            std::array<double, kNumBands> threshBand { };
            std::array<double, kNumBands> prevBandDb { };
            std::array<double, kNumBands> bandOnset { };
            std::vector<double> mag, levelDb, threshDb, toneBinDb, gainDb, gainSmooth;
            double dryIdx { 0.0 };
        };

        void processFrame() noexcept;

        BarkModel bark_;
        MaskingModel masking_;
        GainComputer gains_;
        MinPhase minPhase_;
        LoudnessMatcher matcher_;
        ToneLearner tone_;
        Fft analysisFft_ { static_cast<size_t> (kFftSize) };

        double sampleRate_ { 0.0 };
        int maxBlock_ { 512 };
        // Reported latency = analysis prefill (kFftSize) + STFT/OLA group delay
        // (kFftSize - kHopSize). A measured impulse delay must equal this value.
        int latency_ { 2 * kFftSize - kHopSize };
        Params params_ { };
        // Smoothed output gain (linear): ramps toward the block target so
        // Output-gain automation and preset/state recall can't zipper.
        double outGainSm_ { 1.0 };

        std::vector<Channel> channels_;
        double window_[kFftSize] { };
        double olaScale_ { 1.0 / 1.5 };
        double timeCoeff_ { 0.0 };

        // 64-bit so a long session can never wrap into a negative index
        // (the dry ring has its own per-sample cursor).
        std::uint64_t wp_ { 0 };    // input samples written
        std::uint64_t dryWp_ { 0 }; // dry delay ring cursor, per sample
        int sinceHop_ { 0 };
        int framesPending_ { 0 };

        // output FIFO (samples ready after latency)
        std::vector<float> outL_, outR_;
        int outRead_ { 0 }, outWrite_ { 0 }, outCount_ { 0 };

        // input staging for the current hop
        std::vector<double> stageL_, stageR_;
        int stageCount_ { 0 };

        double trimTarget_[kNumBands] { };
        double trimCurve_[kNumBands] { };
        bool trimDirty_ { false };

        // Preallocated per-frame scratch (processFrame must not allocate).
        std::vector<double> bandRawScratch_;
        std::vector<double> weightScratch_;
        std::vector<double> hreScratch_;
        std::vector<double> himScratch_;

        bool punchFlag_ { false };
        int punchHold_ { 0 };
        bool limitActive_ { false };
        std::vector<double> lastGainDb_;
    };
}
