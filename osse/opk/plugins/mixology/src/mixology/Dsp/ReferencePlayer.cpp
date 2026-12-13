// Re-expressed from Mixology `Source/Dsp/ReferencePlayer.h` without JUCE;
// see ReferencePlayer.h for the ownership change.

#include "ReferencePlayer.h"

namespace mixology
{
    bool ReferenceStore::loadWav (const std::string& path, std::string& error)
    {
        error.clear();
        const LoadedWav wav = ::mixology::loadWav (path, kMaxFrames);
        if (! wav.ok())
        {
            error = "unsupported, unreadable or empty WAV file";
            return false;
        }
        return setBuffer (wav.left.data(), wav.right.data(), wav.frames(),
                          wav.sampleRate, path, error);
    }

    bool ReferenceStore::setBuffer (const float* left, const float* right, int frames,
                                    double fileRate, const std::string& label, std::string& error)
    {
        error.clear();
        if (left == nullptr || frames <= 0)
        {
            error = "empty reference buffer";
            return false;
        }

        const int count = std::min (frames, kMaxFrames);
        auto data = std::make_unique<ReferenceData>();
        data->left.assign (left, left + count);
        data->right.assign (right != nullptr ? right : left,
                            (right != nullptr ? right : left) + count);
        data->fileRate = fileRate > 0.0 ? fileRate : kFallbackSampleRate;
        data->name = label;
        data->generation = nextGeneration_++;

        // Streaming BS.1770 measurement: bounded memory, unlike the offline
        // whole-signal helper (which would allocate two doubles per frame).
        {
            LufsMeter meter;
            meter.prepare (data->fileRate);
            constexpr int kChunk = 8192;
            for (int offset = 0; offset < count; offset += kChunk)
            {
                const int n = std::min (kChunk, count - offset);
                meter.processBlock (data->left.data() + offset, data->right.data() + offset, n);
            }
            data->lufs = meter.integratedLufs();
        }

        ReferenceData* raw = data.release();
        ReferenceData* old = active_.exchange (raw, std::memory_order_seq_cst);
        retire (old);
        collectGarbage();
        return true;
    }

    void ReferenceStore::clear()
    {
        ReferenceData* old = active_.exchange (nullptr, std::memory_order_seq_cst);
        retire (old);
        collectGarbage();
    }

    void ReferenceStore::retire (ReferenceData* data)
    {
        if (data != nullptr)
            retired_.emplace_back (data);
    }

    void ReferenceStore::collectGarbage()
    {
        const ReferenceData* active = active_.load (std::memory_order_acquire);
        const ReferenceData* reading = reading_.load (std::memory_order_acquire);
        retired_.erase (std::remove_if (retired_.begin(), retired_.end(),
                                       [active, reading] (const std::unique_ptr<ReferenceData>& candidate)
                                       {
                                           return candidate.get() != active && candidate.get() != reading;
                                       }),
                        retired_.end());
    }

    double ReferenceStore::integratedLufs() const noexcept
    {
        const ReferenceData* data = active_.load (std::memory_order_acquire);
        return data != nullptr ? data->lufs : -70.0;
    }

    double ReferenceStore::durationSeconds() const noexcept
    {
        const ReferenceData* data = active_.load (std::memory_order_acquire);
        return data != nullptr ? data->durationSeconds() : 0.0;
    }

    std::string ReferenceStore::name() const
    {
        const ReferenceData* data = active_.load (std::memory_order_acquire);
        return data != nullptr ? data->name : std::string {};
    }

    //==============================================================================
    void ReferencePlayer::prepare (double hostRate)
    {
        hostRate_ = hostRate > 0.0 ? hostRate : kFallbackSampleRate;
        delayL_.assign (kDelayCapacity, 0.0f);
        delayR_.assign (kDelayCapacity, 0.0f);
        reset();
    }

    void ReferencePlayer::reset() noexcept
    {
        std::fill (delayL_.begin(), delayL_.end(), 0.0f);
        std::fill (delayR_.begin(), delayR_.end(), 0.0f);
        delayWrite_ = 0;
        position_ = 0.0;
        lastGeneration_ = 0;
    }

    void ReferencePlayer::render (const ReferenceData& reference, float* l, float* r, int n,
                                  int delaySamples, float gain, bool advance) noexcept
    {
        const int len = reference.frames();
        if (len <= 0 || n <= 0 || delayL_.size() < static_cast<size_t> (kDelayCapacity))
            return;

        if (lastGeneration_ != reference.generation)
        {
            lastGeneration_ = reference.generation;
            position_ = 0.0;
        }

        const int d = std::clamp (delaySamples, 0, kDelayCapacity - 1);
        const double step = reference.fileRate / hostRate_;
        const float* bl = reference.left.data();
        const float* br = reference.right.data();

        for (int i = 0; i < n; ++i)
        {
            auto pos = position_;
            const int i0 = static_cast<int> (pos);
            const double frac = pos - static_cast<double> (i0);
            const int i1 = (i0 + 1) % len;
            const float sl = static_cast<float> (bl[i0] * (1.0 - frac) + bl[i1] * frac) * gain;
            const float sr = static_cast<float> (br[i0] * (1.0 - frac) + br[i1] * frac) * gain;

            const int w = delayWrite_;
            const int read = (w - d + kDelayCapacity) % kDelayCapacity;
            l[i] = delayL_[static_cast<size_t> (read)];
            r[i] = delayR_[static_cast<size_t> (read)];
            delayL_[static_cast<size_t> (w)] = sl;
            delayR_[static_cast<size_t> (w)] = sr;
            delayWrite_ = (w + 1) % kDelayCapacity;

            if (advance)
            {
                pos += step;
                while (pos >= static_cast<double> (len))
                    pos -= static_cast<double> (len);
                position_ = pos;
            }
        }
    }
}
