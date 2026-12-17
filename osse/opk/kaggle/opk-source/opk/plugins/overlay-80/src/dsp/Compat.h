#pragma once

// Minimal compatibility surface for the Overlay 80 port.
//
// This is NOT JUCE and links nothing from it: every type below is an
// independent implementation (a buffer, delay line, oversampler, FFT, RNG and
// a few scalar helpers) written for OPK so the JUCE-free DSP copied out of the
// source plugin keeps its original shape. The `juce` namespace is a local name
// only; the same approach is used by other OPK ports in the fleet.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <opk/rt/ScopedNoDenormals.h>

namespace juce
{
using int64 = std::int64_t;
using uint32 = std::uint32_t;

template <typename T>
constexpr T jmax (T a, T b) { return a < b ? b : a; }

template <typename T>
constexpr T jmin (T a, T b) { return b < a ? b : a; }

template <typename T>
constexpr T jmax (T a, T b, T c) { return jmax (jmax (a, b), c); }

template <typename T>
constexpr T jmin (T a, T b, T c) { return jmin (jmin (a, b), c); }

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
    static constexpr T sqrt2 = (T) 1.41421356237309504880;
};

struct Decibels
{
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

inline int roundToInt (double value) { return (int) std::lround (value); }
inline int roundToInt (float value) { return (int) std::lround (value); }

inline int nextPowerOfTwo (int value)
{
    int result = 1;
    while (result < value)
        result <<= 1;
    return result;
}

// Deterministic xorshift64* RNG with the juce::Random calls the DSP makes.
class Random
{
  public:
    Random() : state_ (0x2545F4914F6CDD1Dull) {}
    explicit Random (int64 seed) { setSeed (seed); }

    void setSeed (int64 seed)
    {
        state_ = static_cast<std::uint64_t> (seed) != 0 ? static_cast<std::uint64_t> (seed)
                                                       : 0x9E3779B97F4A7C15ull;
    }

    std::uint64_t nextU64() noexcept
    {
        state_ ^= state_ >> 12;
        state_ ^= state_ << 25;
        state_ ^= state_ >> 27;
        return state_ * 0x2545F4914F6CDD1Dull;
    }

    float nextFloat() noexcept
    {
        return static_cast<float> (nextU64() >> 40) * (1.0f / 16777216.0f);
    }

    double nextDouble() noexcept
    {
        return static_cast<double> (nextU64() >> 11) * (1.0 / 9007199254740992.0);
    }

    int nextInt (int range) noexcept
    {
        return range > 0 ? static_cast<int> (nextU64() % static_cast<std::uint64_t> (range)) : 0;
    }

  private:
    std::uint64_t state_ = 0x2545F4914F6CDD1Dull;
};

class String;

// Non-owning string view with the juce::StringRef surface the ported code uses
// (a public `text` pointer, length() and comparisons).
class StringRef
{
  public:
    StringRef() = default;
    StringRef (const char* textIn) : text (textIn != nullptr ? textIn : "") {}
    StringRef (const std::string& s) : text (s.c_str()) {}
    StringRef (const String& s);

    int length() const { return (int) std::strlen (text); }
    operator const char*() const { return text; }

    const char* text = "";
};

// A std::string with the few juce::String constructors the ported code relies
// on (notably the (value, decimalPlaces) formatting used in tests).
class String : public std::string
{
  public:
    String() = default;
    String (const char* text) : std::string (text != nullptr ? text : "") {}
    String (const std::string& text) : std::string (text) {}
    String (std::string&& text) : std::string (std::move (text)) {}
    String (std::string_view text) : std::string (text) {}
    String (StringRef ref) : std::string (ref.text) {}
    explicit String (int value) : std::string (std::to_string (value)) {}
    explicit String (int64 value) : std::string (std::to_string (value)) {}
    explicit String (double value) : std::string (format (value, 6)) {}
    String (double value, int decimalPlaces) : std::string (format (value, decimalPlaces)) {}

    const char* toRawUTF8() const { return c_str(); }
    int length() const { return (int) size(); }
    bool isNotEmpty() const { return ! empty(); }
    bool isEmpty() const { return empty(); }
    bool contains (const char* needle) const { return find (needle) != npos; }
    bool startsWith (const char* prefix) const { return rfind (prefix, 0) == 0; }

    String trim() const
    {
        const auto first = find_first_not_of (" \t\r\n");
        if (first == npos)
            return {};
        const auto last = find_last_not_of (" \t\r\n");
        return String (substr (first, last - first + 1));
    }

    String toUpperCase() const
    {
        String out (*this);
        for (auto& c : out)
            c = (char) std::toupper ((unsigned char) c);
        return out;
    }

    String& operator<< (const char* text) { append (text); return *this; }
    String& operator<< (const String& text) { append (text); return *this; }

    String substring (int start, int end) const
    {
        const int n = (int) size();
        start = start < 0 ? 0 : (start > n ? n : start);
        end = end < start ? start : (end > n ? n : end);
        return String (substr ((std::size_t) start, (std::size_t) (end - start)));
    }

    String fromFirstOccurrenceOf (const char* needle, bool includeNeedle, bool ignoreCase) const
    {
        (void) ignoreCase;
        const auto pos = find (needle);
        if (pos == npos)
            return {};
        return String (substr (includeNeedle ? pos : pos + std::strlen (needle)));
    }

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

inline String operator+ (const String& left, const char* right)
{
    return String (static_cast<const std::string&> (left) + right);
}

inline String operator+ (const String& left, const String& right)
{
    return String (static_cast<const std::string&> (left) + static_cast<const std::string&> (right));
}

inline StringRef::StringRef (const String& s) : text (s.c_str()) {}

inline String operator+ (const String& left, StringRef right)
{
    return String (static_cast<const std::string&> (left) + right.text);
}

inline String operator+ (const char* left, StringRef right) { return String (std::string (left) + right.text); }
inline String operator+ (StringRef left, const char* right) { return String (std::string (left.text) + right); }
inline String operator+ (StringRef left, const String& right)
{
    return String (std::string (left.text) + static_cast<const std::string&> (right));
}

inline bool operator== (StringRef a, StringRef b) { return std::string_view (a.text) == std::string_view (b.text); }
inline bool operator== (StringRef a, const char* b) { return std::string_view (a.text) == std::string_view (b); }
inline bool operator== (const char* a, StringRef b) { return std::string_view (a) == std::string_view (b.text); }

// Small subset of juce::StringArray used by the key parser.
class StringArray
{
  public:
    static StringArray fromTokens (const String& text, const String& separator, const String& quote)
    {
        (void) quote;
        StringArray result;
        if (separator.empty())
        {
            result.items.push_back (text);
            return result;
        }

        std::size_t start = 0;
        for (;;)
        {
            const auto pos = text.find (separator, start);
            if (pos == std::string::npos)
            {
                result.items.push_back (text.substr (start));
                break;
            }
            result.items.push_back (text.substr (start, pos - start));
            start = pos + separator.size();
        }
        return result;
    }

    void trim()
    {
        for (auto& item : items)
            item = item.trim();
    }

    void removeEmptyStrings()
    {
        items.erase (std::remove_if (items.begin(), items.end(),
                                     [] (const String& s) { return s.empty(); }),
                     items.end());
    }

    int size() const { return (int) items.size(); }
    const String& operator[] (int index) const { return items[(std::size_t) index]; }

    String joinIntoString (const String& separator) const
    {
        String out;
        for (std::size_t i = 0; i < items.size(); ++i)
        {
            if (i != 0)
                out += separator;
            out += items[i];
        }
        return out;
    }

  private:
    std::vector<String> items;
};

namespace Thread
{
inline void yield() { std::this_thread::yield(); }
} // namespace Thread

// Deterministic stand-in for juce::Uuid: a process-wide counter formatted as a
// hex string. Routing ids only need to be unique within a session.
class Uuid
{
  public:
    Uuid() : value_ (next()) {}
    String toString() const
    {
        char buffer[40] {};
        std::snprintf (buffer, sizeof (buffer), "%08x-%04x-%04x",
                       (unsigned) (value_ >> 32), (unsigned) ((value_ >> 16) & 0xffff),
                       (unsigned) (value_ & 0xffff));
        return String (buffer);
    }

  private:
    static std::uint64_t next()
    {
        static std::atomic<std::uint64_t> counter { 0x9e3779b97f4a7c15ull };
        return counter.fetch_add (0x2545f4914f6cdd1dull);
    }

    std::uint64_t value_ = 0;
};

// Re-entrant lock matching the semantics the source engine relies on
// (setLayer -> update() nests).
class CriticalSection
{
  public:
    void enter() const { mutex_.lock(); }
    void exit() const { mutex_.unlock(); }

  private:
    mutable std::recursive_mutex mutex_;
};

class ScopedLock
{
  public:
    explicit ScopedLock (const CriticalSection& section) : section_ (section) { section_.enter(); }
    ~ScopedLock() { section_.exit(); }
    ScopedLock (const ScopedLock&) = delete;
    ScopedLock& operator= (const ScopedLock&) = delete;

  private:
    const CriticalSection& section_;
};

using ScopedNoDenormals = opk::rt::ScopedNoDenormals;

// ------------------------------------------------------------------- buffer --
// Multichannel float buffer with owning and non-owning view modes.
template <typename T>
class AudioBuffer
{
  public:
    AudioBuffer() = default;

    AudioBuffer (int numChannels, int numSamples) { setSize (numChannels, numSamples); }

    AudioBuffer (T* const* dataToReferTo, int numChannels, int numSamples)
        : channels_ (numChannels), samples_ (numSamples), view_ (true)
    {
        for (int ch = 0; ch < numChannels && ch < kMaxViewChannels; ++ch)
            viewPointers_[(std::size_t) ch] = dataToReferTo[ch];
    }

    // View with an offset into the caller's memory (juce's startSample form).
    AudioBuffer (T* const* dataToReferTo, int numChannels, int startSample, int numSamples)
        : channels_ (numChannels), samples_ (numSamples), view_ (true)
    {
        for (int ch = 0; ch < numChannels && ch < kMaxViewChannels; ++ch)
            viewPointers_[(std::size_t) ch] = dataToReferTo[ch] + startSample;
    }

    AudioBuffer (const AudioBuffer& other) { *this = other; }

    AudioBuffer& operator= (const AudioBuffer& other)
    {
        if (this == &other)
            return *this;

        view_ = false;
        data_.assign ((std::size_t) other.channels_, {});
        pointers_.resize ((std::size_t) other.channels_);
        channels_ = other.channels_;
        samples_ = other.samples_;

        for (int ch = 0; ch < channels_; ++ch)
        {
            data_[(std::size_t) ch].assign (other.getReadPointer (ch),
                                           other.getReadPointer (ch) + samples_);
            pointers_[(std::size_t) ch] = data_[(std::size_t) ch].data();
        }
        return *this;
    }

    void setSize (int numChannels, int numSamples, bool keepExisting = false,
                  bool clearExtraSpace = true, bool avoidReallocating = false)
    {
        (void) avoidReallocating;
        const int oldChannels = channels_;
        const int oldSamples = samples_;

        if (view_)
        {
            std::vector<std::vector<T>> copy ((std::size_t) channels_);
            for (int ch = 0; ch < channels_; ++ch)
                copy[(std::size_t) ch].assign (getReadPointer (ch), getReadPointer (ch) + samples_);
            data_ = std::move (copy);
            pointers_.clear();
            view_ = false;
        }

        data_.resize ((std::size_t) jmax (0, numChannels));
        pointers_.resize ((std::size_t) jmax (0, numChannels));
        channels_ = jmax (0, numChannels);
        samples_ = jmax (0, numSamples);

        for (int ch = 0; ch < channels_; ++ch)
        {
            auto& channel = data_[(std::size_t) ch];
            if (keepExisting && ch < oldChannels)
                channel.resize ((std::size_t) samples_);
            else
                channel.assign ((std::size_t) samples_, T {});

            if (keepExisting && oldSamples > 0 && clearExtraSpace && samples_ > oldSamples)
                std::fill (channel.begin() + oldSamples, channel.end(), T {});

            pointers_[(std::size_t) ch] = channel.data();
        }
    }

    int getNumChannels() const { return channels_; }
    int getNumSamples() const { return samples_; }

    void clear()
    {
        for (int ch = 0; ch < channels_; ++ch)
            std::fill (channelPointer (ch), channelPointer (ch) + samples_, T {});
    }

    void clear (int channel, int startSample, int numSamples)
    {
        std::fill (getWritePointer (channel) + startSample,
                   getWritePointer (channel) + startSample + numSamples, T {});
    }

    T* getWritePointer (int channel) { return channelPointer (channel); }
    const T* getReadPointer (int channel) const { return channelPointer (channel); }
    T* getWritePointer (int channel, int startSample) { return channelPointer (channel) + startSample; }
    const T* getReadPointer (int channel, int startSample) const { return channelPointer (channel) + startSample; }

    T* const* getArrayOfWritePointers()
    {
        return view_ ? static_cast<T* const*> (viewPointers_.data()) : pointers_.data();
    }

    const T* const* getArrayOfReadPointers() const
    {
        return view_ ? static_cast<const T* const*> (viewPointers_.data()) : pointers_.data();
    }

    T getSample (int channel, int sampleIndex) const { return channelPointer (channel)[sampleIndex]; }
    void setSample (int channel, int sampleIndex, T value) { channelPointer (channel)[sampleIndex] = value; }
    void addSample (int channel, int sampleIndex, T value) { channelPointer (channel)[sampleIndex] += value; }

    void copyFrom (int destChannel, int destStartSample, const AudioBuffer& source,
                   int sourceChannel, int sourceStartSample, int numSamples)
    {
        std::copy (source.getReadPointer (sourceChannel) + sourceStartSample,
                   source.getReadPointer (sourceChannel) + sourceStartSample + numSamples,
                   getWritePointer (destChannel) + destStartSample);
    }

    void addFrom (int destChannel, int destStartSample, const AudioBuffer& source,
                  int sourceChannel, int sourceStartSample, int numSamples,
                  T gainToApplyToSource = T (1))
    {
        auto* dest = getWritePointer (destChannel) + destStartSample;
        const auto* src = source.getReadPointer (sourceChannel) + sourceStartSample;
        for (int i = 0; i < numSamples; ++i)
            dest[i] += src[i] * gainToApplyToSource;
    }

    void applyGain (int channel, int startSample, int numSamples, T gain)
    {
        auto* data = getWritePointer (channel) + startSample;
        for (int i = 0; i < numSamples; ++i)
            data[i] *= gain;
    }

    void applyGain (T gain)
    {
        for (int ch = 0; ch < channels_; ++ch)
            applyGain (ch, 0, samples_, gain);
    }

    T getMagnitude (int channel, int startSample, int numSamples) const
    {
        T magnitude {};
        const auto* data = getReadPointer (channel) + startSample;
        for (int i = 0; i < numSamples; ++i)
            magnitude = jmax (magnitude, (T) std::abs (data[i]));
        return magnitude;
    }

    T getMagnitude (int startSample, int numSamples) const
    {
        T magnitude {};
        for (int ch = 0; ch < channels_; ++ch)
            magnitude = jmax (magnitude, getMagnitude (ch, startSample, numSamples));
        return magnitude;
    }

  private:
    static constexpr int kMaxViewChannels = 16;

    T* channelPointer (int channel)
    {
        return view_ ? viewPointers_[(std::size_t) channel] : pointers_[(std::size_t) channel];
    }

    const T* channelPointer (int channel) const
    {
        return view_ ? viewPointers_[(std::size_t) channel] : pointers_[(std::size_t) channel];
    }

    std::vector<std::vector<T>> data_;
    std::vector<T*> pointers_;
    std::array<T*, kMaxViewChannels> viewPointers_ {};
    int channels_ = 0;
    int samples_ = 0;
    bool view_ = false;
};

// ---------------------------------------------------------------------- dsp --
namespace dsp
{
struct ProcessSpec
{
    double sampleRate = 48000.0;
    uint32 maximumBlockSize = 512;
    uint32 numChannels = 2;
};

template <typename T>
class AudioBlock
{
  public:
    AudioBlock() = default;

    template <typename BufferT>
    AudioBlock (AudioBuffer<BufferT>& buffer)
        : channels_ (buffer.getNumChannels()), samples_ ((std::size_t) buffer.getNumSamples())
    {
        for (int ch = 0; ch < channels_ && ch < kMaxChannels; ++ch)
            pointers_[(std::size_t) ch] = buffer.getWritePointer (ch);
    }

    AudioBlock (T* const* data, int numChannels, std::size_t startSample, std::size_t numSamples)
        : channels_ (numChannels), samples_ (numSamples)
    {
        for (int ch = 0; ch < numChannels && ch < kMaxChannels; ++ch)
            pointers_[(std::size_t) ch] = data[ch] + startSample;
    }

    AudioBlock getSubBlock (std::size_t startSample, std::size_t numSamples) const
    {
        AudioBlock result;
        result.channels_ = channels_;
        result.samples_ = jmin (samples_ - startSample, numSamples);
        for (int ch = 0; ch < channels_ && ch < kMaxChannels; ++ch)
            result.pointers_[(std::size_t) ch] = pointers_[(std::size_t) ch] + startSample;
        return result;
    }

    int getNumChannels() const { return channels_; }
    std::size_t getNumSamples() const { return samples_; }
    T* getChannelPointer (std::size_t channel) { return pointers_[channel]; }
    const T* getChannelPointer (std::size_t channel) const { return pointers_[channel]; }

  private:
    static constexpr int kMaxChannels = 16;
    std::array<T*, kMaxChannels> pointers_ {};
    int channels_ = 0;
    std::size_t samples_ = 0;
};

struct DelayLineInterpolationTypes
{
    struct None
    {
    };
    struct Linear
    {
    };
};

// Delay line with linear interpolation and one delay setting per line.
template <typename T, typename InterpolationType = DelayLineInterpolationTypes::Linear>
class DelayLine
{
  public:
    void setMaximumDelayInSamples (int samples) { maxSamples_ = jmax (1, samples); }
    int getMaximumDelayInSamples() const { return maxSamples_; }

    void prepare (const ProcessSpec& spec)
    {
        channels_ = jmax (1, (int) spec.numChannels);
        buffers_.assign ((std::size_t) channels_, std::vector<T> ((std::size_t) maxSamples_ + 2, T {}));
        writePos_ = 0;
        delay_ = T {};
    }

    void reset()
    {
        for (auto& buffer : buffers_)
            std::fill (buffer.begin(), buffer.end(), T {});
        writePos_ = 0;
    }

    void setDelay (T newDelay) { delay_ = newDelay; }

    void pushSample (int channel, T sample)
    {
        auto& buffer = buffers_[(std::size_t) channel];
        buffer[(std::size_t) writePos_] = sample;
        if (channel == channels_ - 1)
        {
            ++writePos_;
            if (writePos_ >= (int) buffer.size())
                writePos_ = 0;
        }
    }

    T popSample (int channel, T delayInSamples = -1, bool updateReadPointer = true)
    {
        (void) updateReadPointer;
        const auto& buffer = buffers_[(std::size_t) channel];
        const int size = (int) buffer.size();
        T delay = delayInSamples < T {} ? delay_ : delayInSamples;
        delay = jlimit (T { 0 }, (T) (size - 2), delay);

        T readPos = (T) writePos_ - delay;
        while (readPos < T {})
            readPos += (T) size;

        const int i0 = (int) readPos;
        const T frac = readPos - (T) i0;
        const int i1 = (i0 + 1) % size;
        return buffer[(std::size_t) i0] + frac * (buffer[(std::size_t) i1] - buffer[(std::size_t) i0]);
    }

  private:
    std::vector<std::vector<T>> buffers_;
    int channels_ = 1;
    int maxSamples_ = 1;
    int writePos_ = 0;
    T delay_ {};
};

// Radix-2 complex FFT with the juce real-only helpers the wavetable builder
// uses. Data is interleaved (re, im) and a real transform of N samples needs
// 2N floats, exactly like juce::dsp::FFT.
class FFT
{
  public:
    explicit FFT (int order) : size_ ((std::size_t) 1 << order)
    {
        cosTable_.resize (size_ / 2);
        sinTable_.resize (size_ / 2);
        for (std::size_t i = 0; i < size_ / 2; ++i)
        {
            cosTable_[i] = std::cos (2.0 * MathConstants<double>::pi * (double) i / (double) size_);
            sinTable_[i] = std::sin (2.0 * MathConstants<double>::pi * (double) i / (double) size_);
        }

        bitRev_.resize (size_);
        int levels = order;
        for (std::size_t i = 0; i < size_; ++i)
        {
            std::size_t r = 0;
            for (int j = 0; j < levels; ++j)
                r = (r << 1) | ((i >> j) & 1);
            bitRev_[i] = r;
        }
    }

    int getSize() const { return (int) size_; }

    void performRealOnlyForwardTransform (float* data, bool ignoreNegativeFreqs = false)
    {
        (void) ignoreNegativeFreqs;
        std::vector<double> re (size_), im (size_);
        for (std::size_t i = 0; i < size_; ++i)
            re[i] = (double) data[i];

        transform (re, im);

        for (std::size_t i = 0; i < size_; ++i)
        {
            data[2 * i] = (float) re[i];
            data[2 * i + 1] = (float) im[i];
        }
    }

    // Writes the magnitude of bins 0..N/2 into the first N/2 floats.
    void performFrequencyOnlyForwardTransform (float* data)
    {
        std::vector<double> re (size_), im (size_);
        for (std::size_t i = 0; i < size_; ++i) re[i] = (double) data[i];

        transform (re, im);

        for (std::size_t i = 0; i < size_ / 2; ++i)
            data[i] = (float) std::sqrt (re[i] * re[i] + im[i] * im[i]);
    }

    void performRealOnlyInverseTransform (float* data)
    {
        std::vector<double> re (size_), im (size_);
        for (std::size_t i = 0; i < size_; ++i)
        {
            re[i] = (double) data[2 * i];
            im[i] = -(double) data[2 * i + 1];
        }

        transform (re, im);

        const double inv = 1.0 / (double) size_;
        for (std::size_t i = 0; i < size_; ++i)
            data[i] = (float) (re[i] * inv);
    }

  private:
    void transform (std::vector<double>& re, std::vector<double>& im) const
    {
        for (std::size_t i = 0; i < size_; ++i)
        {
            const std::size_t j = bitRev_[i];
            if (j > i)
            {
                std::swap (re[i], re[j]);
                std::swap (im[i], im[j]);
            }
        }

        for (std::size_t span = 2; span <= size_; span *= 2)
        {
            const std::size_t half = span / 2;
            const std::size_t step = size_ / span;
            for (std::size_t i = 0; i < size_; i += span)
            {
                for (std::size_t j = i, k = 0; j < i + half; ++j, k += step)
                {
                    const std::size_t l = j + half;
                    const double tpre = re[l] * cosTable_[k] + im[l] * sinTable_[k];
                    const double tpim = -re[l] * sinTable_[k] + im[l] * cosTable_[k];
                    re[l] = re[j] - tpre;
                    im[l] = im[j] - tpim;
                    re[j] += tpre;
                    im[j] += tpim;
                }
            }
        }
    }

    std::size_t size_ = 0;
    std::vector<double> cosTable_, sinTable_;
    std::vector<std::size_t> bitRev_;
};

// Multi-stage oversampler (FIR halfband, power-of-two factor). Replaces
// juce::dsp::Oversampling; the constructor keeps its signature so ported DSP
// code is unchanged.
template <typename T>
class Oversampling
{
  public:
    enum FilterType
    {
        filterHalfBandPolyphaseIIR,
        filterHalfBandFIREquiripple,
        filterLowPass
    };

    Oversampling (std::size_t numChannels, std::size_t factor, FilterType filterType,
                  bool isMaxQuality = true, bool useIntegerLatency = false)
        : channels_ (jmax (1, (int) numChannels)), factorLog2_ ((int) factor)
    {
        (void) filterType;
        (void) isMaxQuality;
        (void) useIntegerLatency;
        factorLog2_ = jlimit (0, 3, factorLog2_);
    }

    void initProcessing (std::size_t maximumNumberOfSamplesBeforeOversampling)
    {
        maxBlock_ = jmax (1, (int) maximumNumberOfSamplesBeforeOversampling);

        // A 47-tap Kaiser-windowed sinc halfband per stage: ~-75 dB stopband,
        // so the nonlinear stages' harmonics do not fold back as audible
        // inharmonic tones.
        constexpr int taps = 95;
        constexpr double beta = 8.0;
        kernel_.resize ((std::size_t) taps);
        double sum = 0.0;
        for (int i = 0; i < taps; ++i)
        {
            const double m = (double) (i - (taps - 1) / 2);
            const double sinc = m == 0.0 ? 0.5 : std::sin (MathConstants<double>::pi * m * 0.5)
                                            / (MathConstants<double>::pi * m);
            const double x = 2.0 * (double) i / (double) (taps - 1) - 1.0;
            const double window = besselI0 (beta * std::sqrt (std::max (0.0, 1.0 - x * x)))
                                  / besselI0 (beta);
            kernel_[(std::size_t) i] = sinc * window;
            sum += kernel_[(std::size_t) i];
        }
        for (auto& k : kernel_)
            k /= sum;

        const int maxUp = maxBlock_ * getOversamplingFactor();
        work_.assign ((std::size_t) channels_, std::vector<T> ((std::size_t) maxUp + (std::size_t) taps, T {}));
        scratch_.assign ((std::size_t) channels_, std::vector<T> ((std::size_t) maxUp * 2 + (std::size_t) taps, T {}));

        for (int stage = 0; stage < 3; ++stage)
        {
            upHistory_[(std::size_t) stage].assign ((std::size_t) channels_,
                                                    std::vector<T> ((std::size_t) taps - 1, T {}));
            downHistory_[(std::size_t) stage].assign ((std::size_t) channels_,
                                                      std::vector<T> ((std::size_t) taps - 1, T {}));
        }
    }

    int getOversamplingFactor() const { return 1 << factorLog2_; }

    double getLatencyInSamples() const
    {
        // Round-trip group delay of the up+down FIR pair, in host samples:
        // each halfband stage contributes (taps-1)/2 at its running rate.
        if (kernel_.empty())
            return 0.0;
        const double taps = (double) kernel_.size();
        return (taps - 1.0) * (1.0 - 1.0 / (double) getOversamplingFactor());
    }

    void reset()
    {
        for (auto& channel : work_)
            std::fill (channel.begin(), channel.end(), T {});
        for (auto& channel : scratch_)
            std::fill (channel.begin(), channel.end(), T {});

        for (auto& stage : upHistory_)
            for (auto& channel : stage)
                std::fill (channel.begin(), channel.end(), T {});
        for (auto& stage : downHistory_)
            for (auto& channel : stage)
                std::fill (channel.begin(), channel.end(), T {});
    }

    template <typename U>
    AudioBlock<T> processSamplesUp (const AudioBlock<U>& inputBlock)
    {
        int numSamples = (int) inputBlock.getNumSamples();
        const int channels = jmin (channels_, inputBlock.getNumChannels());

        for (int ch = 0; ch < channels; ++ch)
        {
            const U* src = inputBlock.getChannelPointer ((std::size_t) ch);
            std::copy (src, src + numSamples, work_[(std::size_t) ch].begin());
        }

        int currentSamples = numSamples;
        for (int s = 0; s < factorLog2_; ++s)
        {
            const int upSamples = currentSamples * 2;
            for (int ch = 0; ch < channels; ++ch)
            {
                const auto& input = work_[(std::size_t) ch];
                auto& output = scratch_[(std::size_t) ch];
                auto& history = upHistory_[(std::size_t) s][(std::size_t) ch];
                const int h = (int) history.size();

                for (int i = 0; i < upSamples; ++i)
                {
                    double acc = 0.0;
                    // Halfband: only taps with the output sample's parity are nonzero.
                    for (int k = i & 1; k < (int) kernel_.size(); k += 2)
                    {
                        const int position = (i - k) / 2 + h;
                        if (position < 0 || position >= h + currentSamples)
                            continue;
                        const T value = position < h ? history[(std::size_t) position]
                                                     : input[(std::size_t) (position - h)];
                        acc += (double) value * kernel_[(std::size_t) k];
                    }
                    output[(std::size_t) i] = (T) (acc * 2.0);
                }
                pushHistory (history, input, currentSamples);
                std::copy (output.begin(), output.begin() + upSamples, work_[(std::size_t) ch].begin());
            }
            currentSamples = upSamples;
        }

        std::array<T*, 16> pointers {};
        for (int ch = 0; ch < channels; ++ch)
            pointers[(std::size_t) ch] = work_[(std::size_t) ch].data();
        return AudioBlock<T> (pointers.data(), channels, 0, (std::size_t) currentSamples);
    }

    void processSamplesDown (AudioBlock<T>& outputBlock)
    {
        int numSamples = (int) outputBlock.getNumSamples();
        const int channels = jmin (channels_, outputBlock.getNumChannels());

        int currentSamples = numSamples * (1 << factorLog2_);

        for (int s = 0; s < factorLog2_; ++s)
        {
            const int downSamples = currentSamples / 2;
            for (int ch = 0; ch < channels; ++ch)
            {
                const auto& input = work_[(std::size_t) ch];
                auto& output = scratch_[(std::size_t) ch];
                auto& history = downHistory_[(std::size_t) s][(std::size_t) ch];
                const int h = (int) history.size();

                for (int i = 0; i < downSamples; ++i)
                {
                    double acc = 0.0;
                    for (int k = 0; k < (int) kernel_.size(); ++k)
                    {
                        const int position = i * 2 - k + h;
                        if (position < 0 || position >= h + currentSamples)
                            continue;
                        const T value = position < h ? history[(std::size_t) position]
                                                     : input[(std::size_t) (position - h)];
                        acc += (double) value * kernel_[(std::size_t) k];
                    }
                    output[(std::size_t) i] = (T) acc;
                }
                pushHistory (history, input, currentSamples);
                std::copy (output.begin(), output.begin() + downSamples, work_[(std::size_t) ch].begin());
            }
            currentSamples = downSamples;
        }

        for (int ch = 0; ch < channels; ++ch)
        {
            T* dst = outputBlock.getChannelPointer ((std::size_t) ch);
            const auto& line = work_[(std::size_t) ch];
            std::copy (line.begin(), line.begin() + numSamples, dst);
        }
    }

  private:
    // Keeps the last h input samples in `history` (chronological order) so the
    // FIR is continuous across process calls.
    static void pushHistory (std::vector<T>& history, const std::vector<T>& input, int count)
    {
        const int h = (int) history.size();
        if (count >= h)
        {
            std::copy (input.begin() + (count - h), input.begin() + count, history.begin());
            return;
        }
        std::copy (history.begin() + count, history.end(), history.begin());
        std::copy (input.begin(), input.begin() + count, history.end() - count);
    }

    // Zeroth-order modified Bessel function of the first kind (Kaiser window).
    static double besselI0 (double x)
    {
        double sum = 1.0;
        double term = 1.0;
        for (int k = 1; k < 32; ++k)
        {
            term *= (x / (2.0 * (double) k)) * (x / (2.0 * (double) k));
            sum += term;
            if (term < 1.0e-12 * sum)
                break;
        }
        return sum;
    }

    int channels_ = 1;
    int factorLog2_ = 1;
    int maxBlock_ = 512;
    std::vector<double> kernel_;
    std::vector<std::vector<T>> work_;
    std::vector<std::vector<T>> scratch_;
    std::array<std::vector<std::vector<T>>, 3> upHistory_;
    std::array<std::vector<std::vector<T>>, 3> downHistory_;
};
} // namespace dsp
} // namespace juce

#define jassert(x) ((void) 0)
#define jassertfalse ((void) 0)
