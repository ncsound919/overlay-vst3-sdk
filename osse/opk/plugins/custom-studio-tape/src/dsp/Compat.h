#pragma once

// Minimal JUCE-compatible helper surface for the Custom Studio Tape port.
//
// This is NOT JUCE: every type below is re-implemented here (a buffer, a
// linear smoother, a deterministic RNG and a few scalar helpers) so the
// JUCE-free DSP from the source plugin can keep its original shape. Nothing
// from the JUCE headers is included or linked into OPK.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace juce
{
    using int64 = std::int64_t;
    using uint32 = std::uint32_t;

    template <typename T>
    constexpr T jmax (T a, T b) { return a < b ? b : a; }

    template <typename T>
    constexpr T jmin (T a, T b) { return b < a ? b : a; }

    template <typename T>
    constexpr T jlimit (T lower, T upper, T value)
    {
        return value < lower ? lower : (value > upper ? upper : value);
    }

    template <typename... Args>
    void ignoreUnused (Args&&...) {}

    template <typename T = double>
    struct MathConstants
    {
        static constexpr T pi = (T) 3.14159265358979323846;
        static constexpr T twoPi = (T) 6.28318530717958647692;
        static constexpr T halfPi = (T) 1.57079632679489661923;
        static constexpr T euler = (T) 2.71828182845904523536;
    };

    struct Decibels
    {
        // JUCE floors gainToDecibels at -100 dB, which several source tests
        // assert on ("a perfect null reads exactly -100"), so keep it.
        static constexpr double kMinusInfinity = -100.0;

        static double decibelsToGain (double db, double minusInfinityDb = kMinusInfinity)
        {
            return db <= minusInfinityDb ? 0.0 : std::pow (10.0, db * 0.05);
        }

        static double gainToDecibels (double gain, double minusInfinityDb = kMinusInfinity)
        {
            if (gain <= 0.0)
                return minusInfinityDb;

            return jmax (minusInfinityDb, 20.0 * std::log10 (gain));
        }
    };

    // Deterministic xorshift64* RNG. Same interface as juce::Random for the
    // calls the DSP makes; the stream is fixed by the seed.
    class Random
    {
    public:
        Random() : state_ (0x2545F4914F6CDD1Dull) {}
        explicit Random (int64 seed) { setSeed (seed); }

        void setSeed (int64 seed)
        {
            state_ = static_cast<std::uint64_t>(seed) != 0
                         ? static_cast<std::uint64_t>(seed)
                         : 0x9E3779B97F4A7C15ull;
        }

        std::uint64_t nextU64() noexcept
        {
            state_ ^= state_ >> 12;
            state_ ^= state_ << 25;
            state_ ^= state_ >> 27;
            return state_ * 0x2545F4914F6CDD1Dull;
        }

        // [0, 1)
        double nextDouble() noexcept
        {
            return static_cast<double>(nextU64() >> 11) * (1.0 / 9007199254740992.0);
        }

        int nextInt (int range) noexcept
        {
            return range > 0 ? static_cast<int>(nextU64() % static_cast<std::uint64_t> (range)) : 0;
        }

        int64 nextInt64() noexcept { return static_cast<int64>(nextU64()); }

        static Random& getSystemRandom()
        {
            static Random system;
            return system;
        }

    private:
        std::uint64_t state_ = 0x2545F4914F6CDD1Dull;
    };

    // A std::string with the few JUCE constructors the ported code relies on
    // (notably the (value, decimalPlaces) formatting used in test messages).
    class String : public std::string
    {
    public:
        String() = default;
        String (const char* text) : std::string (text != nullptr ? text : "") {}
        String (const std::string& text) : std::string (text) {}
        String (std::string&& text) : std::string (std::move (text)) {}
        explicit String (int value) : std::string (std::to_string (value)) {}
        explicit String (int64 value) : std::string (std::to_string (value)) {}
        explicit String (double value) : std::string (format (value, 6)) {}
        String (double value, int decimalPlaces) : std::string (format (value, decimalPlaces)) {}

        const char* toRawUTF8() const { return c_str(); }
        bool isNotEmpty() const { return ! empty(); }

        bool contains (const char* needle) const { return find (needle) != npos; }

    private:
        static std::string format (double value, int decimalPlaces)
        {
            if (decimalPlaces < 0)
                decimalPlaces = 0;

            char buffer[64] {};
            std::snprintf (buffer, sizeof (buffer), "%.*f", decimalPlaces, value);
            return buffer;
        }
    };

    inline String operator+ (const char* left, const String& right)
    {
        return String (std::string (left) + static_cast<const std::string&> (right));
    }

    // Multichannel float buffer with an owning mode and a non-owning view mode
    // (the tests slice a block out of a longer buffer exactly like
    // juce::AudioBuffer does).
    template <typename T>
    class AudioBuffer
    {
    public:
        AudioBuffer() = default;

        AudioBuffer (int numChannels, int numSamples)
        {
            setSize (numChannels, numSamples);
        }

        AudioBuffer (const AudioBuffer& other) { *this = other; }

        // Non-owning view over caller memory, offset by startSample. No
        // allocation: this constructor is used on the audio thread.
        AudioBuffer (T* const* dataToReferTo, int numChannels, int startSample, int numSamples)
            : channels_ (numChannels), samples_ (numSamples), view_ (true)
        {
            for (int ch = 0; ch < numChannels && ch < kMaxViewChannels; ++ch)
                viewPointers_[static_cast<std::size_t> (ch)] = dataToReferTo[ch] + startSample;
        }

        AudioBuffer& operator= (const AudioBuffer& other)
        {
            if (this == &other)
                return *this;

            view_ = false;
            data_.assign (static_cast<std::size_t> (other.channels_), {});
            pointers_.resize (static_cast<std::size_t> (other.channels_));
            channels_ = other.channels_;
            samples_ = other.samples_;

            for (int ch = 0; ch < channels_; ++ch)
            {
                data_[static_cast<std::size_t> (ch)].assign (
                    other.getReadPointer (ch), other.getReadPointer (ch) + samples_);
                pointers_[static_cast<std::size_t> (ch)] = data_[static_cast<std::size_t> (ch)].data();
            }

            return *this;
        }

        void setSize (int numChannels, int numSamples, bool keepExisting = false,
                      bool clearExtraSpace = true, bool = false)
        {
            const int oldChannels = channels_;
            const int oldSamples = samples_;

            if (view_)
            {
                // Materialise the view before resizing.
                std::vector<std::vector<T>> copy (static_cast<std::size_t> (channels_));

                for (int ch = 0; ch < channels_; ++ch)
                    copy[static_cast<std::size_t> (ch)].assign (
                        getReadPointer (ch), getReadPointer (ch) + samples_);

                data_ = std::move (copy);
                pointers_.clear();
                view_ = false;
            }

            data_.resize (static_cast<std::size_t> (jmax (0, numChannels)));
            pointers_.resize (static_cast<std::size_t> (jmax (0, numChannels)));
            channels_ = jmax (0, numChannels);
            samples_ = jmax (0, numSamples);

            for (int ch = 0; ch < channels_; ++ch)
            {
                auto& channel = data_[static_cast<std::size_t> (ch)];

                if (keepExisting && ch < oldChannels)
                    channel.resize (static_cast<std::size_t> (samples_));
                else
                    channel.assign (static_cast<std::size_t> (samples_), T {});

                if (keepExisting && oldSamples > 0 && clearExtraSpace && samples_ > oldSamples)
                    std::fill (channel.begin() + oldSamples, channel.end(), T {});

                pointers_[static_cast<std::size_t> (ch)] = channel.data();
            }
        }

        int getNumChannels() const { return channels_; }
        int getNumSamples() const { return samples_; }

        void clear()
        {
            for (int ch = 0; ch < channels_; ++ch)
                std::fill(channelPointer(ch), channelPointer(ch) + samples_, T {});
        }

        void clear (int channel, int startSample, int numSamples)
        {
            std::fill (getWritePointer (channel) + startSample,
                       getWritePointer (channel) + startSample + numSamples, T {});
        }

        T* getWritePointer (int channel) { return channelPointer (channel); }

        const T* getReadPointer (int channel) const { return channelPointer (channel); }

        T* const* getArrayOfWritePointers()
        {
            return view_ ? static_cast<T* const*> (viewPointers_.data()) : pointers_.data();
        }

        const T* const* getArrayOfReadPointers() const
        {
            return view_ ? static_cast<const T* const*> (viewPointers_.data()) : pointers_.data();
        }

        T getSample (int channel, int sampleIndex) const
        {
            return channelPointer (channel)[sampleIndex];
        }

        void setSample (int channel, int sampleIndex, T value)
        {
            channelPointer (channel)[sampleIndex] = value;
        }

        void addSample (int channel, int sampleIndex, T value)
        {
            channelPointer (channel)[sampleIndex] += value;
        }

        void copyFrom (int destChannel, int destStartSample, const AudioBuffer& source,
                       int sourceChannel, int sourceStartSample, int numSamples)
        {
            std::copy (source.getReadPointer (sourceChannel) + sourceStartSample,
                       source.getReadPointer (sourceChannel) + sourceStartSample + numSamples,
                       getWritePointer (destChannel) + destStartSample);
        }

    private:
        static constexpr int kMaxViewChannels = 16;

        T* channelPointer (int channel)
        {
            return view_ ? viewPointers_[static_cast<std::size_t> (channel)]
                         : pointers_[static_cast<std::size_t> (channel)];
        }

        const T* channelPointer (int channel) const
        {
            return view_ ? viewPointers_[static_cast<std::size_t> (channel)]
                         : pointers_[static_cast<std::size_t> (channel)];
        }

        std::vector<std::vector<T>> data_;
        std::vector<T*> pointers_;
        std::array<T*, kMaxViewChannels> viewPointers_ {};
        int channels_ = 0;
        int samples_ = 0;
        bool view_ = false;
    };

    // The tape DSP never reads MIDI; the signature stays for a verbatim port.
    class MidiBuffer
    {
    public:
        void clear() {}
        bool isEmpty() const { return true; }
    };

    // Linear-ramp smoother with juce::SmoothedValue's semantics: a fixed-length
    // ramp from the current to the target value, then exact.
    template <typename T>
    class SmoothedValue
    {
    public:
        void reset (double sampleRate, double rampLengthSeconds)
        {
            steps_ = jmax (1, static_cast<int> (std::lround (sampleRate * rampLengthSeconds)));
            countdown_ = 0;
            step_ = T {};
        }

        void setCurrentAndTargetValue (T value)
        {
            current_ = target_ = value;
            countdown_ = 0;
            step_ = T {};
        }

        void setTargetValue (T value)
        {
            if (value == target_)
                return;

            target_ = value;
            countdown_ = steps_;
            step_ = (target_ - current_) / static_cast<T> (countdown_);
        }

        T getNextValue()
        {
            if (countdown_ > 0)
            {
                current_ += step_;
                if (--countdown_ == 0)
                    current_ = target_;
            }

            return current_;
        }

        T getCurrentValue() const { return current_; }
        T getTargetValue() const { return target_; }
        bool isSmoothing() const { return countdown_ > 0; }

    private:
        T current_ {}, target_ {}, step_ {};
        int countdown_ = 0;
        int steps_ = 1;
    };
} // namespace juce
