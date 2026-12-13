#pragma once

#include <cstdint>
#include <vector>
#include <cmath>
#include <algorithm>
#include <atomic>
#include <mutex>

struct shine_global_flags;
typedef struct shine_global_flags* shine_t;

namespace overlay::retrocolor::dsp
{
    // Real MP3 encode/decode round-trip for authentic codec artifacts.
    // Uses shine (MP3 encoder) + minimp3 (MP3 decoder).
    // RT-safe after prepare(): no allocations in process().
    class Mp3Codec
    {
    public:
        Mp3Codec() = default;
        ~Mp3Codec();

        void prepare (double sampleRate, int blockSize);
        void reset();
        void release();

        // Set desired bitrate in kbps. Actual reinit happens at a safe boundary.
        void setBitrate (int kbps);

        // Process one stereo sample pair through encode/decode.
        void processStereo (float& l, float& r);

        bool isReady() const noexcept { return ready; }
        int latencySamples() const noexcept { return latency; }
        int currentBitrate() const noexcept { return bitrate; }
        bool isIdle() const noexcept { return encInputPos == 0; }
        void applyPendingBitrate();

    private:
        bool initEncoder (int hostSampleRate, int ch, int kbps);
        void shutdownEncoder();
        void encodeAndDecodeFrame();
        void pushCodecSample (float l, float r);
        bool popCodecSample (float& l, float& r);

        shine_t encoder { nullptr };
        // minimp3 decoder storage (opaque, avoids including minimp3.h in header)
        alignas (8) unsigned char mp3decStorage[8192] {};
        bool decoderInit { false };

        double hostSr { 44100.0 };
        double codecSr { 44100.0 };
        int channels { 2 };
        int bitrate { 64 };
        int sampPerPass { 1152 }; // samples per channel per MP3 frame (MPEG1)
        bool ready { false };
        int latency { 0 };
        std::atomic<int> pendingBitrate { 64 };
        std::atomic<bool> bitrateDirty { false };
        mutable std::mutex mutex;

        // Host<->codec rate conversion (linear, RT-safe)
        double inPhase { 0.0 };   // accumulates host samples toward next codec sample
        double outPhase { 0.0 };  // accumulates codec samples toward next host sample
        float inPrevL { 0.0f }, inPrevR { 0.0f };
        float inNextL { 0.0f }, inNextR { 0.0f };
        bool haveInPrev { false };
        float outPrevL { 0.0f }, outPrevR { 0.0f };
        float outCurL { 0.0f }, outCurR { 0.0f };
        bool haveOutCur { false };

        // Input buffer for encoder (interleaved int16)
        std::vector<int16_t> encInput;
        int encInputPos { 0 }; // in samples per channel

        // Output buffer of decoded PCM (interleaved float stereo pairs)
        std::vector<float> decOutput;
        int decReadPos { 0 };       // in stereo pairs
        int decAvailablePairs { 0 }; // in stereo pairs
    };
}
