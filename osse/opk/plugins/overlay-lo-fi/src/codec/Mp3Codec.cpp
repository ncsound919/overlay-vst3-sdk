#include "Mp3Codec.h"

// minimp3 decoder (implementation in this TU)
#define MINIMP3_IMPLEMENTATION
#define MINIMP3_FLOAT_OUTPUT
extern "C" {
#include "minimp3.h"
}

// shine encoder (C library)
extern "C" {
#include "codec/shine/shine.h"
}

#include <cstring>
#include <utility>
#include <atomic>

namespace overlay::retrocolor::dsp
{
    Mp3Codec::~Mp3Codec()
    {
        release();
    }

    void Mp3Codec::release()
    {
        shutdownEncoder();
        decOutput.clear();
        encInput.clear();
        ready = false;
    }

    void Mp3Codec::shutdownEncoder()
    {
        if (encoder != nullptr)
        {
            shine_close (encoder);
            encoder = nullptr;
        }
        decoderInit = false;
    }

    static int pickShineSamplerate (int sr)
    {
        static const int rates[] = { 44100, 48000, 32000, 22050, 24000, 16000, 11025, 12000, 8000 };
        for (int r : rates) if (r == sr) return r;
        int best = 44100;
        int bestDist = 1000000;
        for (int r : rates)
        {
            int d = std::abs (r - sr);
            if (d < bestDist) { bestDist = d; best = r; }
        }
        return best;
    }

    static int pickShineBitrate (int kbps, int mpegVersion)
    {
        static const int cands[] = { 8,16,24,32,40,48,56,64,80,96,112,128,160,192,224,256,320 };
        int best = 64;
        int bestDist = 100000;
        for (int b : cands)
        {
            if (shine_find_bitrate_index (b, mpegVersion) < 0)
                continue;
            int d = std::abs (b - kbps);
            if (d < bestDist) { bestDist = d; best = b; }
        }
        return best;
    }

    bool Mp3Codec::initEncoder (int hostSampleRate, int ch, int kbps)
    {
        shutdownEncoder();

        hostSr = (double) hostSampleRate;
        const int shineSr = pickShineSamplerate (hostSampleRate);
        codecSr = (double) shineSr;

        shine_config_t cfg {};
        shine_set_config_mpeg_defaults (&cfg.mpeg);
        cfg.wave.samplerate = shineSr;
        cfg.wave.channels = ch;
        cfg.mpeg.mode = (ch == 1) ? SHINE_MONO : SHINE_JOINT_STEREO;

        const int mpegVer = shine_mpeg_version (shine_find_samplerate_index (shineSr));
        const int chosenBr = pickShineBitrate (kbps, mpegVer);
        cfg.mpeg.bitrate = chosenBr;

        if (shine_check_config (cfg.wave.samplerate, cfg.mpeg.bitrate) < 0)
            return false;

        encoder = shine_initialise (&cfg);
        if (encoder == nullptr)
            return false;

        sampPerPass = shine_samples_per_pass (encoder);
        if (sampPerPass <= 0) sampPerPass = 1152;

        auto* dec = reinterpret_cast<mp3dec_t*> (mp3decStorage);
        static_assert (sizeof (mp3decStorage) >= sizeof (mp3dec_t), "mp3dec storage too small");
        mp3dec_init (dec);
        decoderInit = true;

        channels = ch;
        bitrate = chosenBr;
        pendingBitrate.store (chosenBr, std::memory_order_relaxed);
        bitrateDirty.store (false, std::memory_order_relaxed);

        encInput.assign ((size_t) sampPerPass * (size_t) channels, 0);
        encInputPos = 0;

        const int maxPairs = sampPerPass * 8;
        decOutput.assign ((size_t) maxPairs * 2, 0.0f);
        decReadPos = 0;
        decAvailablePairs = 0;

        inPhase = 0.0; outPhase = 0.0;
        inPrevL = inPrevR = inNextL = inNextR = 0.0f;
        haveInPrev = false;
        outPrevL = outPrevR = outCurL = outCurR = 0.0f;
        haveOutCur = false;

        const double ratio = codecSr / hostSr;
        latency = (int) std::ceil (sampPerPass / (ratio > 0.0 ? ratio : 1.0));
        ready = true;
        return ready;
    }

    void Mp3Codec::prepare (double sampleRate, int blockSize)
    {
        (void) blockSize;
        shutdownEncoder();
        ready = false;
        initEncoder ((int) std::round (sampleRate), 2, bitrate > 0 ? bitrate : 64);
    }

    void Mp3Codec::reset()
    {
        if (hostSr <= 0.0) return;
        const int br = bitrate;
        initEncoder ((int) std::round (hostSr), 2, br);
    }

    void Mp3Codec::setBitrate (int kbps)
    {
        const int clamped = std::clamp (kbps, 8, 320);
        if (clamped == pendingBitrate.load (std::memory_order_relaxed) && ! bitrateDirty.load (std::memory_order_relaxed))
            return;
        pendingBitrate.store (clamped, std::memory_order_relaxed);
        bitrateDirty.store (true, std::memory_order_release);
    }

    void Mp3Codec::applyPendingBitrate()
    {
        if (! bitrateDirty.load (std::memory_order_acquire))
            return;
        std::lock_guard<std::mutex> lock (mutex);
        if (! bitrateDirty.load (std::memory_order_acquire))
            return;
        bitrateDirty.store (false, std::memory_order_relaxed);
        const int clamped = std::clamp (pendingBitrate.load (std::memory_order_relaxed), 8, 320);
        if (clamped == bitrate && ready)
            return;
        bitrate = clamped;
        if (hostSr > 0.0)
            initEncoder ((int) std::round (hostSr), 2, bitrate);
    }

    void Mp3Codec::encodeAndDecodeFrame()
    {
        if (! ready || encoder == nullptr || ! decoderInit)
            return;

        int written = 0;
        unsigned char* mp3Data = shine_encode_buffer_interleaved (encoder, encInput.data(), &written);

        if (mp3Data != nullptr && written > 0)
        {
            auto* dec = reinterpret_cast<mp3dec_t*> (mp3decStorage);
            int bytesLeft = written;
            const unsigned char* buf = mp3Data;
            while (bytesLeft > 0)
            {
                mp3d_sample_t pcm[MINIMP3_MAX_SAMPLES_PER_FRAME];
                mp3dec_frame_info_t info {};
                int samples = mp3dec_decode_frame (dec, buf, bytesLeft, pcm, &info);
                if (info.frame_bytes <= 0)
                    break;
                buf += info.frame_bytes;
                bytesLeft -= info.frame_bytes;
                if (samples > 0)
                {
                    const int chOut = info.channels > 0 ? info.channels : 2;
                    const int capPairs = (int) decOutput.size() / 2;
                    for (int i = 0; i < samples && decAvailablePairs < capPairs; ++i)
                    {
                        const float l = (float) pcm[i * chOut + 0];
                        const float r = (chOut > 1) ? (float) pcm[i * chOut + 1] : l;
                        const int w = (decReadPos + decAvailablePairs) % capPairs;
                        decOutput[(size_t) w * 2]     = std::clamp (l, -1.0f, 1.0f);
                        decOutput[(size_t) w * 2 + 1] = std::clamp (r, -1.0f, 1.0f);
                        ++decAvailablePairs;
                    }
                }
            }
        }

        encInputPos = 0;
    }

    void Mp3Codec::pushCodecSample (float l, float r)
    {
        const int idx = encInputPos * channels;
        if (idx + 1 < (int) encInput.size())
        {
            auto f2i = [] (float v) -> int16_t {
                v = std::clamp (v, -1.0f, 1.0f);
                return (int16_t) std::lround (v * 32767.0f);
            };
            encInput[(size_t) idx]     = f2i (l);
            encInput[(size_t) idx + 1] = f2i (r);
        }
        ++encInputPos;
        if (encInputPos >= sampPerPass)
            encodeAndDecodeFrame();
    }

    bool Mp3Codec::popCodecSample (float& l, float& r)
    {
        const int capPairs = (int) decOutput.size() / 2;
        if (decAvailablePairs > 0 && capPairs > 0)
        {
            const int base = decReadPos * 2;
            l = decOutput[(size_t) base];
            r = decOutput[(size_t) base + 1];
            decReadPos = (decReadPos + 1) % capPairs;
            --decAvailablePairs;
            return true;
        }
        return false;
    }

    void Mp3Codec::processStereo (float& l, float& r)
    {
        if (! ready || encoder == nullptr)
            return; // passthrough

        std::unique_lock<std::mutex> lock (mutex, std::try_to_lock);
        if (! lock.owns_lock())
            return; // message thread is reinitializing; passthrough

        const double ratio = codecSr / hostSr; // codec samples per host sample
        if (std::abs (ratio - 1.0) < 1.0e-6)
        {
            // Fast path: no resampling
            pushCodecSample (l, r);
            float outL = 0.0f, outR = 0.0f;
            if (! popCodecSample (outL, outR)) { outL = 0.0f; outR = 0.0f; }
            l = outL; r = outR;
            return;
        }

        // Host -> codec: linear interpolation resampling
        if (! haveInPrev)
        {
            inPrevL = l; inPrevR = r;
            inNextL = l; inNextR = r;
            haveInPrev = true;
            inPhase = 0.0;
        }
        else
        {
            inPrevL = inNextL; inPrevR = inNextR;
            inNextL = l; inNextR = r;
        }

        inPhase += ratio;
        while (inPhase >= 1.0)
        {
            // Interpolate at position (1 - inPhase/ratioOld?) - simpler: use frac
            // We advanced from prev to next over one host sample; codec sample occurs at t
            const double t = 1.0 - (inPhase - ratio) / 1.0; // approx
            // Better: track fractional position between inPrev (at host sample boundary) and inNext
            // Simpler approach: emit codec sample with linear interp using inPhase-ratio as offset
            const float frac = (float) std::clamp (1.0 - (inPhase - 1.0) / ratio, 0.0, 1.0);
            const float cl = inPrevL + (inNextL - inPrevL) * frac;
            const float cr = inPrevR + (inNextR - inPrevR) * frac;
            pushCodecSample (cl, cr);
            inPhase -= 1.0;
        }

        // Codec -> host: emit one host sample by consuming codec samples
        if (! haveOutCur)
        {
            // Prime output
            haveOutCur = popCodecSample (outCurL, outCurR);
            outPrevL = outCurL; outPrevR = outCurR;
            outPhase = 0.0;
        }

        outPhase += ratio;
        float oL = outCurL, oR = outCurR;
        if (outPhase >= 1.0)
        {
            while (outPhase >= 1.0)
            {
                outPrevL = outCurL; outPrevR = outCurR;
                float nl = 0.0f, nr = 0.0f;
                if (popCodecSample (nl, nr)) { outCurL = nl; outCurR = nr; }
                else { /* hold last */ }
                outPhase -= 1.0;
            }
            const float frac = (float) std::clamp (outPhase / std::max (1.0e-9, ratio), 0.0, 1.0);
            oL = outPrevL + (outCurL - outPrevL) * frac;
            oR = outPrevR + (outCurR - outPrevR) * frac;
        }
        else
        {
            const float frac = (float) std::clamp (outPhase / std::max (1.0e-9, ratio), 0.0, 1.0);
            oL = outPrevL + (outCurL - outPrevL) * frac;
            oR = outPrevR + (outCurR - outPrevR) * frac;
        }

        if (decAvailablePairs == 0 && encInputPos < sampPerPass && ! haveOutCur)
        {
            l = 0.0f; r = 0.0f;
        }
        else
        {
            l = oL; r = oR;
        }
    }
}
