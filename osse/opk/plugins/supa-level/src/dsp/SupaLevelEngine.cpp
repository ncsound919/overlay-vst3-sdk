#include "SupaLevelEngine.h"

#if defined(_M_X64) || defined(_M_IX86) || defined(__SSE__)
#include <xmmintrin.h>
#endif

#include <algorithm>
#include <cmath>

namespace supalevel::dsp
{
    namespace
    {
        // Flush-to-zero / denormals-are-zero for the duration of a block: a
        // denormal tail in the detector costs more than the DSP itself.
        struct ScopedNoDenormals
        {
#if defined(_M_X64) || defined(_M_IX86) || defined(__SSE__)
            unsigned int previous = 0;
            ScopedNoDenormals() noexcept { previous = _mm_getcsr(); _mm_setcsr (previous | 0x8040u); }
            ~ScopedNoDenormals() noexcept { _mm_setcsr (previous); }
            ScopedNoDenormals (const ScopedNoDenormals&) = delete;
            ScopedNoDenormals& operator= (const ScopedNoDenormals&) = delete;
#endif
        };

        constexpr double kPi = 3.14159265358979323846;
        constexpr double kTimeConstSec = 0.030;
        constexpr double kSoftClipKnee = 0.9;

        double softClip (double x) noexcept
        {
            const double a = std::abs (x);
            if (a <= kSoftClipKnee)
                return x;
            const double over = a - kSoftClipKnee;
            const double shape = 1.0 - std::exp (-over / (1.0 - kSoftClipKnee));
            const double limited = kSoftClipKnee + shape * (1.0 - kSoftClipKnee);
            return x < 0.0 ? -limited : limited;
        }
    }

    void SupaLevelEngine::prepare (double sampleRate, int maxBlockSize)
    {
        sampleRate_ = sampleRate > 0.0 ? sampleRate : 1.0;
        maxBlock_ = maxBlockSize < 1 ? 1 : maxBlockSize;
        latency_ = 2 * kFftSize - kHopSize;

        bark_.prepare (sampleRate_);
        masking_.prepare (sampleRate_, bark_);
        gains_.prepare (bark_);
        minPhase_.prepare (kFftSize);
        matcher_.prepare (sampleRate_);
        tone_.prepare (sampleRate_, 2, bark_);

        fillPeriodicHannWindow (window_, kFftSize);
        olaScale_ = 1.0 / 1.5;   // COLA sum of Hann^2 at 75% overlap (measured in Fft.h)
        const double hopSec = kHopSize / sampleRate_;
        timeCoeff_ = 1.0 - std::exp (-hopSec / kTimeConstSec);

        channels_.assign (2, Channel {});
        for (auto& ch : channels_)
        {
            ch.xring.assign (kFftSize, 0.0);
            ch.ola.assign (kFftSize, 0.0);
            ch.re.assign (kFftSize, 0.0);
            ch.im.assign (kFftSize, 0.0);
            ch.olaWin.assign (kFftSize, 0.0);
            ch.dry.assign (static_cast<size_t> (latency_ + maxBlock_ + kFftSize + 16), 0.0);
            ch.gainSmoothed.assign (kNumBins, 0.0);   // dB
            ch.mag.assign (kNumBins, 0.0);
            ch.levelDb.assign (kNumBins, -120.0);
            ch.threshDb.assign (kNumBins, -120.0);
            ch.toneBinDb.assign (kNumBins, 0.0);
            ch.gainDb.assign (kNumBins, 0.0);
            ch.gainSmooth.assign (kNumBins, 0.0);
            ch.threshBand.fill (-120.0);
            ch.prevBandDb.fill (-120.0);
            ch.bandOnset.fill (0.0);
        }

        stageL_.assign (kHopSize, 0.0);
        stageR_.assign (kHopSize, 0.0);
        lastGainDb_.assign (kNumBins, 0.0);
        bandRawScratch_.assign (kNumBands, -120.0);
        weightScratch_.assign (kNumBins, 0.0);
        hreScratch_.assign (kFftSize, 0.0);
        himScratch_.assign (kFftSize, 0.0);
        const int cap = latency_ + maxBlock_ + 2 * kFftSize + 16;
        outL_.assign (static_cast<size_t> (cap), 0.0f);
        outR_.assign (static_cast<size_t> (cap), 0.0f);

        for (int b = 0; b < kNumBands; ++b)
        {
            trimTarget_[b] = 0.0;
            trimCurve_[b] = 0.0;
        }

        reset();
    }

    void SupaLevelEngine::reset()
    {
        for (auto& ch : channels_)
        {
            std::fill (ch.xring.begin(), ch.xring.end(), 0.0);
            std::fill (ch.ola.begin(), ch.ola.end(), 0.0);
            std::fill (ch.re.begin(), ch.re.end(), 0.0);
            std::fill (ch.im.begin(), ch.im.end(), 0.0);
            std::fill (ch.dry.begin(), ch.dry.end(), 0.0);
            std::fill (ch.gainSmoothed.begin(), ch.gainSmoothed.end(), 0.0);
            ch.threshBand.fill (-120.0);
            ch.prevBandDb.fill (-120.0);
            ch.bandOnset.fill (0.0);
        }
        tone_.reset();
        matcher_.reset();
        // Snap the output-gain smoother to the current target: reset is
        // already discontinuous, so start clean instead of ramping.
        outGainSm_ = std::pow (10.0, params_.outGainDb / 20.0);
        wp_ = 0;
        dryWp_ = 0;
        sinceHop_ = 0;
        stageCount_ = 0;
        punchHold_ = 0;
        punchFlag_ = false;
        limitActive_ = false;

        // Prefill the output FIFO with one analysis window of silence so the
        // pipeline never runs dry. The measured impulse delay is
        // prefill + (kFftSize - kHopSize) = the reported latency.
        std::fill (outL_.begin(), outL_.end(), 0.0f);
        std::fill (outR_.begin(), outR_.end(), 0.0f);
        outRead_ = 0;
        outCount_ = kFftSize;
        if (outCount_ > static_cast<int> (outL_.size()))
            outCount_ = static_cast<int> (outL_.size());
    }

    void SupaLevelEngine::setTrimCurve (const double* bands)
    {
        for (int b = 0; b < kNumBands; ++b)
            trimTarget_[b] = std::max (-12.0, std::min (12.0, bands[b]));
        trimDirty_ = true;
    }

    void SupaLevelEngine::processFrame() noexcept
    {
        const int* binToBand = bark_.binToBand();
        const double engage = std::max (params_.tame, params_.recover);
        const bool toneOn = params_.toneLearn && engage > 0.001;

        // Glide the manual trim lane toward its target, then resolve it to
        // per-bin values (log-f interpolated).
        for (int b = 0; b < kNumBands; ++b)
            trimCurve_[b] += (trimTarget_[b] - trimCurve_[b]) * 0.18;
        for (int k = 0; k < kNumBins; ++k)
        {
            const int a = bark_.trimBinA (k);
            const int b = bark_.trimBinB (k);
            const double w = bark_.trimBinW (k);
            lastGainDb_[static_cast<size_t> (k)] = trimCurve_[a] * (1.0 - w) + trimCurve_[b] * w;
        }

        for (size_t c = 0; c < channels_.size(); ++c)
        {
            auto& ch = channels_[c];

            // Window + FFT.
            for (int k = 0; k < kFftSize; ++k)
            {
                int idx = static_cast<int>(static_cast<std::int64_t>(wp_) - kFftSize + k);
                idx %= kFftSize;
                if (idx < 0) idx += kFftSize;
                ch.re[static_cast<size_t> (k)] = ch.xring[static_cast<size_t> (idx)] * window_[k];
                ch.im[static_cast<size_t> (k)] = 0.0;
            }
            analysisFft_.forward (ch.re.data(), ch.im.data());

            for (int k = 0; k < kNumBins; ++k)
                ch.mag[static_cast<size_t> (k)] =
                    2.0 * std::sqrt (ch.re[static_cast<size_t> (k)] * ch.re[static_cast<size_t> (k)]
                                   + ch.im[static_cast<size_t> (k)] * ch.im[static_cast<size_t> (k)]) / kFftSize;

            auto& bandRaw = bandRawScratch_;
            masking_.compute (ch.mag.data(), ch.threshBand.data(), bandRaw.data(), ch.threshDb.data());

            if (toneOn)
                tone_.update (static_cast<int> (c), bandRaw.data(), engage, ch.toneBinDb.data());

            for (int k = 0; k < kNumBins; ++k)
                ch.levelDb[static_cast<size_t> (k)] = 20.0 * std::log10 (ch.mag[static_cast<size_t> (k)] + 1e-9);

            // Perception weighting per bin.
            auto& weight = weightScratch_;
            std::fill (weight.begin(), weight.end(), 0.0);
            if (params_.earWeighting)
            {
                double lvNum = 0.0, lvDen = 0.0;
                for (int k = 0; k < kNumBins; ++k)
                {
                    const double w = ch.mag[static_cast<size_t> (k)] * ch.mag[static_cast<size_t> (k)];
                    lvNum += ch.levelDb[static_cast<size_t> (k)] * w;
                    lvDen += w;
                }
                const double meanLevel = lvDen > 1e-12 ? lvNum / lvDen : BarkModel::kAdaptLoDb;
                double t = (meanLevel - BarkModel::kAdaptLoDb) / (BarkModel::kAdaptHiDb - BarkModel::kAdaptLoDb);
                t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
                t = t * t * (3.0 - 2.0 * t);
                for (int k = 0; k < kNumBins; ++k)
                    weight[static_cast<size_t> (k)] = bark_.perceptWeightDb (binToBand[k], t);
            }

            const double toneMean = toneOn ? tone_.toneMean (ch.toneBinDb.data(), ch.mag.data()) : 0.0;

            GainParams gp;
            gp.tame = params_.tame; gp.recover = params_.recover; gp.bias = params_.bias;
            gp.brighten = params_.brighten; gp.boost = params_.boost;
            gp.earWeighting = params_.earWeighting; gp.toneOn = toneOn;

            gains_.compute (ch.mag.data(), ch.levelDb.data(), ch.threshDb.data(),
                            weight.data(), ch.toneBinDb.data(), toneMean, gp,
                            lastGainDb_.data(), ch.gainDb.data());

            GainComputer::smooth3 (ch.gainDb.data(), ch.gainSmooth.data(), kNumBins);

            for (int k = 0; k < kNumBins; ++k)
                ch.gainSmoothed[static_cast<size_t> (k)] +=
                    (ch.gainSmooth[static_cast<size_t> (k)] - ch.gainSmoothed[static_cast<size_t> (k)]) * timeCoeff_;
        }

        // Stereo link: average the gain curves in dB.
        if (params_.link && channels_.size() == 2)
        {
            auto& a = channels_[0].gainSmoothed;
            auto& b = channels_[1].gainSmoothed;
            for (int k = 0; k < kNumBins; ++k)
            {
                const double avg = 0.5 * (a[static_cast<size_t> (k)] + b[static_cast<size_t> (k)]);
                a[static_cast<size_t> (k)] = avg;
                b[static_cast<size_t> (k)] = avg;
            }
        }

        // Synthesis.
        auto& hre = hreScratch_;
        auto& him = himScratch_;
        for (size_t c = 0; c < channels_.size(); ++c)
        {
            auto& ch = channels_[c];

            if (params_.minPhase)
            {
                minPhase_.reconstruct (ch.gainSmoothed.data(), hre.data(), him.data());
                for (int k = 0; k < kFftSize; ++k)
                {
                    const double rr = ch.re[static_cast<size_t> (k)];
                    const double ii = ch.im[static_cast<size_t> (k)];
                    const double hr = hre[static_cast<size_t> (k)];
                    const double hi = him[static_cast<size_t> (k)];
                    ch.re[static_cast<size_t> (k)] = rr * hr - ii * hi;
                    ch.im[static_cast<size_t> (k)] = rr * hi + ii * hr;
                }
            }
            else
            {
                for (int k = 0; k < kFftSize; ++k)
                {
                    const int m = k <= kFftSize / 2 ? k : kFftSize - k;
                    const double scale = std::pow (10.0, ch.gainSmoothed[static_cast<size_t> (m)] / 20.0);
                    ch.re[static_cast<size_t> (k)] *= scale;
                    ch.im[static_cast<size_t> (k)] *= scale;
                }
            }

            analysisFft_.inverse (ch.re.data(), ch.im.data());

            for (int k = 0; k < kFftSize; ++k)
                ch.ola[static_cast<size_t> (k)] += window_[k] * ch.re[static_cast<size_t> (k)];
        }

        // Emit HOP samples, then slide every channel's OLA window.
        {
            auto& oL = outL_;
            auto& oR = outR_;
            const int size = static_cast<int> (oL.size());
            auto& ch0 = channels_[0];
            Channel* ch1 = channels_.size() > 1 ? &channels_[1] : nullptr;
            for (int k = 0; k < kHopSize; ++k)
            {
                const int w = (outRead_ + outCount_ + k) % size;
                oL[static_cast<size_t> (w)] = static_cast<float> (ch0.ola[static_cast<size_t> (k)] * olaScale_);
                oR[static_cast<size_t> (w)] = ch1 != nullptr
                    ? static_cast<float> (ch1->ola[static_cast<size_t> (k)] * olaScale_)
                    : oL[static_cast<size_t> (w)];
            }
            outCount_ += kHopSize;

            for (auto& ch : channels_)
            {
                std::move (ch.ola.begin() + kHopSize, ch.ola.end(), ch.ola.begin());
                std::fill (ch.ola.end() - kHopSize, ch.ola.end(), 0.0);
            }
        }

        // Expose the applied gain curve (channel 0) for the analyser.
        for (int k = 0; k < kNumBins; ++k)
            lastGainDb_[static_cast<size_t> (k)] = channels_[0].gainSmoothed[static_cast<size_t> (k)];
    }

    void SupaLevelEngine::process (float* left, float* right, int numSamples) noexcept
    {
        const ScopedNoDenormals noDenormals;
        if (channels_.empty() || numSamples <= 0)
            return;

        // The limiter indicator describes this block, not the whole session.
        limitActive_ = false;

        // Output gain ramps toward the block target (~5 ms) so automation
        // and preset/state recall can't zipper between blocks.
        const double outGainTarget = std::pow (10.0, params_.outGainDb / 20.0);
        const double outGainK = 1.0 - std::exp (-1.0 / (0.005 * sampleRate_));
        const double matchGainLin = std::pow (10.0, matcher_.matchGainDb() / 20.0);

        for (int i = 0; i < numSamples; ++i)
        {
            const double inL = left[i];
            const double inR = right ? right[i] : inL;

            // Push into the stage buffers.
            stageL_[static_cast<size_t> (stageCount_)] = inL;
            stageR_[static_cast<size_t> (stageCount_)] = inR;

            // Store dry delayed path. The cursor advances every sample: the
            // dry tap must be a continuous delay, not a hop-rate hold.
            const int dryLen = static_cast<int> (channels_[0].dry.size());
            const int dryWrite = static_cast<int> (dryWp_ % static_cast<std::uint64_t> (dryLen));
            for (size_t c = 0; c < channels_.size(); ++c)
            {
                auto& ch = channels_[c];
                const double v = c == 0 ? inL : inR;
                ch.dry[static_cast<size_t> (dryWrite)] = v;
            }
            dryWp_ = (dryWp_ + 1) % static_cast<std::uint64_t> (dryLen);

            ++stageCount_;
            if (stageCount_ >= kHopSize)
            {
                stageCount_ = 0;
                for (size_t c = 0; c < channels_.size(); ++c)
                {
                    auto& ch = channels_[c];
                    const double* stage = c == 0 ? stageL_.data() : stageR_.data();
                    for (int k = 0; k < kHopSize; ++k)
                    {
                        const int idx = static_cast<int>(
                            (wp_ + static_cast<std::uint64_t>(k)) % static_cast<std::uint64_t>(kFftSize));
                        ch.xring[static_cast<size_t> (idx)] = stage[k];
                    }
                }
                wp_ += kHopSize;
                processFrame();
            }

            // Pop one output sample.
            float wl = 0.0f, wr = 0.0f;
            if (outCount_ > 0)
            {
                wl = outL_[static_cast<size_t> (outRead_)];
                wr = outR_[static_cast<size_t> (outRead_)];
                outRead_ = (outRead_ + 1) % static_cast<int> (outL_.size());
                --outCount_;
            }

            // Dry delayed read, one sample behind the write cursor. The ring
            // is zero-initialised, so the first `latency_` samples read zeros.
            double dryL = 0.0, dryR = 0.0;
            int dryIdx = dryWrite - latency_;
            while (dryIdx < 0) dryIdx += dryLen;
            dryL = channels_[0].dry[static_cast<size_t> (dryIdx)];
            dryR = channels_[1].dry[static_cast<size_t> (dryIdx)];

            // Listen mode mix.
            double ol = wl, orr = wr;
            if (params_.listen == 1)
            {
                ol = dryL * matchGainLin;
                orr = dryR * matchGainLin;
            }
            else if (params_.listen == 2)
            {
                ol = (wl - dryL) * 2.0;
                orr = (wr - dryR) * 2.0;
            }

            outGainSm_ += (outGainTarget - outGainSm_) * outGainK;
            ol *= outGainSm_;
            orr *= outGainSm_;

            if (params_.limit)
            {
                const double cl = softClip (ol);
                const double cr = softClip (orr);
                if (std::abs (ol - cl) > 1e-9 || std::abs (orr - cr) > 1e-9)
                    limitActive_ = true;
                ol = cl; orr = cr;
            }

            if (! std::isfinite (ol)) ol = 0.0;
            if (! std::isfinite (orr)) orr = 0.0;

            left[i] = static_cast<float> (ol);
            if (right) right[i] = static_cast<float> (orr);

            matcher_.processSample (wl, dryL);
        }

        // Punch LED decay.
        if (punchHold_ > 0)
        {
            --punchHold_;
            punchFlag_ = true;
        }
        else
        {
            punchFlag_ = false;
        }
    }
}
