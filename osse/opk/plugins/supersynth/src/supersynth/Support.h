#pragma once

// Framework-free support layer for the SuperSynth OPK port.
//
// The original plugin is a JUCE application. OPK never includes or links JUCE,
// so this header provides the small set of non-DSP primitives the ported
// engine code needs: a string, a file wrapper, a byte block and binary
// streams, an audio buffer, MIDI messages and a fixed-capacity MIDI buffer.
// Everything here is plain C++20 written for this port - no JUCE code.

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ss {

// ---------------------------------------------------------------- math -----
inline constexpr float kPi = 3.14159265358979323846f;
inline constexpr double kPiD = 3.14159265358979323846;
inline constexpr float kTwoPi = 2.0f * kPi;
inline constexpr double kTwoPiD = 2.0 * kPiD;

// jlimit-style clamp: clampValue(lo, hi, value).
template <typename T> constexpr T clampValue(T lo, T hi, T value) noexcept {
    return value < lo ? lo : (value > hi ? hi : value);
}

// --------------------------------------------------------------- String ----
// Minimal string with the handful of helpers the ported code used from
// juce::String. Owns std::string storage.
class String {
  public:
    String() = default;
    String(const char* text) : text_(text == nullptr ? "" : text) {}
    String(std::string text) : text_(std::move(text)) {}
    String(std::string_view text) : text_(text) {}
    explicit String(int value) : text_(std::to_string(value)) {}
    explicit String(unsigned int value) : text_(std::to_string(value)) {}
    explicit String(float value) : text_(std::to_string(value)) {}
    explicit String(double value) : text_(std::to_string(value)) {}
    explicit String(bool value) : text_(value ? "true" : "false") {}

    const std::string& str() const noexcept { return text_; }
    const char* toRawUTF8() const noexcept { return text_.c_str(); }
    const char* c_str() const noexcept { return text_.c_str(); }
    bool isEmpty() const noexcept { return text_.empty(); }
    bool isNotEmpty() const noexcept { return !text_.empty(); }
    std::size_t length() const noexcept { return text_.size(); }
    std::size_t getNumBytesAsUTF8() const noexcept { return text_.size(); }
    void clear() noexcept { text_.clear(); }

    String toLowerCase() const {
        std::string out = text_;
        for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return String(std::move(out));
    }

    String trim() const {
        std::size_t begin = 0;
        std::size_t end = text_.size();
        while (begin < end && std::isspace(static_cast<unsigned char>(text_[begin]))) ++begin;
        while (end > begin && std::isspace(static_cast<unsigned char>(text_[end - 1]))) --end;
        return String(text_.substr(begin, end - begin));
    }

    bool containsIgnoreCase(std::string_view needle) const {
        if (needle.empty()) return true;
        const std::string hay = toLowerCase().str();
        std::string low(needle);
        for (char& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return hay.find(low) != std::string::npos;
    }

    bool startsWithIgnoreCase(std::string_view prefix) const {
        if (prefix.size() > text_.size()) return false;
        for (std::size_t i = 0; i < prefix.size(); ++i)
            if (std::tolower(static_cast<unsigned char>(text_[i])) !=
                std::tolower(static_cast<unsigned char>(prefix[i])))
                return false;
        return true;
    }

    bool endsWithIgnoreCase(std::string_view suffix) const {
        if (suffix.size() > text_.size()) return false;
        return String(text_.substr(text_.size() - suffix.size())).startsWithIgnoreCase(suffix);
    }

    bool equalsIgnoreCase(std::string_view other) const {
        return text_.size() == other.size() && startsWithIgnoreCase(other);
    }

    bool containsOnly(std::string_view allowed) const {
        for (char c : text_)
            if (allowed.find(c) == std::string_view::npos) return false;
        return true;
    }

    float getFloatValue() const noexcept {
        try {
            return std::stof(text_);
        } catch (...) {
            return 0.0f;
        }
    }

    static String fromUTF8(const char* data, int size) {
        if (data == nullptr || size <= 0) return String();
        return String(std::string(data, static_cast<std::size_t>(size)));
    }

    friend bool operator==(const String& a, const String& b) { return a.text_ == b.text_; }
    friend bool operator!=(const String& a, const String& b) { return a.text_ != b.text_; }
    friend String operator+(const String& a, const String& b) { return String(a.text_ + b.text_); }
    friend String operator+(const char* a, const String& b) { return String(std::string(a) + b.text_); }
    friend String operator+(const String& a, const char* b) { return String(a.text_ + b); }
    String& operator+=(const String& other) {
        text_ += other.text_;
        return *this;
    }
    String& operator+=(const char* other) {
        text_ += other;
        return *this;
    }

  private:
    std::string text_;
};

// ----------------------------------------------------------------- File ----
class File {
  public:
    File() = default;
    File(const char* path) : path_(path == nullptr ? "" : path) {}
    File(std::string path) : path_(std::move(path)) {}
    explicit File(std::filesystem::path path) : path_(std::move(path)) {}

    bool existsAsFile() const {
        std::error_code ec;
        return !path_.empty() && std::filesystem::is_regular_file(path_, ec);
    }
    bool isDirectory() const {
        std::error_code ec;
        return !path_.empty() && std::filesystem::is_directory(path_, ec);
    }
    bool exists() const {
        std::error_code ec;
        return !path_.empty() && std::filesystem::exists(path_, ec);
    }

    File getChildFile(const String& child) const { return File(path_ / child.str()); }
    File getChildFile(const char* child) const { return File(path_ / child); }
    File getSiblingFile(const String& sibling) const {
        return File(path_.parent_path() / sibling.str());
    }
    File getParentDirectory() const { return File(path_.parent_path()); }

    String getFileName() const { return String(path_.filename().string()); }
    String getFileNameWithoutExtension() const { return String(path_.stem().string()); }
    String getFileExtension() const { return String(path_.extension().string()); }
    String getFullPathName() const { return String(path_.string()); }

    bool isAChildOf(const File& parent) const {
        std::error_code ec;
        const auto rel = std::filesystem::relative(path_, parent.path_, ec);
        return !ec && !rel.empty() && rel.generic_string().rfind("..", 0) != 0;
    }

    bool loadFileAsData(std::vector<std::uint8_t>& out) const {
        std::ifstream in(path_, std::ios::binary);
        if (!in) return false;
        in.seekg(0, std::ios::end);
        const std::streamoff size = in.tellg();
        if (size < 0) return false;
        in.seekg(0, std::ios::beg);
        out.resize(static_cast<std::size_t>(size));
        if (size > 0) in.read(reinterpret_cast<char*>(out.data()), size);
        return static_cast<bool>(in) || in.eof();
    }

    bool loadFileAsString(std::string& out) const {
        std::ifstream in(path_, std::ios::binary);
        if (!in) return false;
        out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        return true;
    }

    const std::filesystem::path& path() const noexcept { return path_; }

    friend bool operator==(const File& a, const File& b) { return a.path_ == b.path_; }

  private:
    std::filesystem::path path_;
};

// ---------------------------------------------------------- MemoryBlock ----
class MemoryBlock {
  public:
    MemoryBlock() = default;
    MemoryBlock(const void* data, std::size_t size) {
        if (data != nullptr && size > 0)
            data_.assign(static_cast<const std::uint8_t*>(data),
                         static_cast<const std::uint8_t*>(data) + size);
    }

    std::size_t getSize() const noexcept { return data_.size(); }
    bool isEmpty() const noexcept { return data_.empty(); }
    const void* getData() const noexcept { return data_.data(); }
    void* getData() noexcept { return data_.data(); }
    void setSize(std::size_t size, bool keepExisting = false) {
        if (!keepExisting) data_.assign(size, 0);
        else data_.resize(size, 0);
    }
    void append(const void* data, std::size_t size) {
        if (data == nullptr || size == 0) return;
        const auto* bytes = static_cast<const std::uint8_t*>(data);
        data_.insert(data_.end(), bytes, bytes + size);
    }
    std::vector<std::uint8_t>& bytes() noexcept { return data_; }
    const std::vector<std::uint8_t>& bytes() const noexcept { return data_; }

  private:
    std::vector<std::uint8_t> data_;
};

// ------------------------------------------------- binary memory streams ----
class MemoryOutputStream {
  public:
    MemoryOutputStream(MemoryBlock& destination, bool /*appendToExisting*/)
        : destination_(destination) {}

    void writeInt(int value) {
        const std::uint32_t bits = static_cast<std::uint32_t>(value);
        write(&bits, sizeof(bits));
    }
    void writeFloat(float value) { write(&value, sizeof(value)); }
    void writeBool(bool value) {
        const std::uint8_t byte = value ? 1u : 0u;
        write(&byte, sizeof(byte));
    }
    void write(const void* data, std::size_t size) { destination_.append(data, size); }

  private:
    MemoryBlock& destination_;
};

class MemoryInputStream {
  public:
    MemoryInputStream(const void* data, std::size_t size, bool /*keepInternalCopy*/)
        : data_(static_cast<const std::uint8_t*>(data)), size_(data == nullptr ? 0 : size) {}

    std::size_t getNumBytesRemaining() const noexcept {
        return pos_ >= size_ ? 0 : size_ - pos_;
    }

    int readInt() {
        std::uint32_t bits = 0;
        read(&bits, sizeof(bits));
        return static_cast<int>(bits);
    }
    float readFloat() {
        float value = 0.0f;
        read(&value, sizeof(value));
        return value;
    }
    bool readBool() {
        std::uint8_t byte = 0;
        read(&byte, sizeof(byte));
        return byte != 0;
    }
    std::size_t read(void* destination, std::size_t size) {
        const std::size_t available = getNumBytesRemaining();
        const std::size_t take = std::min(size, available);
        if (take > 0) std::memcpy(destination, data_ + pos_, take);
        pos_ += take;
        return take;
    }

  private:
    const std::uint8_t* data_ = nullptr;
    std::size_t size_ = 0;
    std::size_t pos_ = 0;
};

// ----------------------------------------------------------- AudioBuffer ----
// Owning float buffer. Allocation happens in setSize()/construction only,
// which the port calls from prepare() or the message thread.
class AudioBuffer {
  public:
    AudioBuffer() = default;
    AudioBuffer(int numChannels, int numSamples) { setSize(numChannels, numSamples); }

    // Non-owning view over host/externally owned channel pointers. No
    // allocation: the pointer list is a fixed-size member array.
    AudioBuffer(float* const* channels, int numChannels, int numSamples) {
        channels_ = std::max(0, numChannels);
        samples_ = std::max(0, numSamples);
        externalCount_ = std::min(channels_, kMaxExternalChannels);
        for (int ch = 0; ch < externalCount_; ++ch) external_[static_cast<std::size_t>(ch)] = channels[ch];
    }

    void setSize(int numChannels, int numSamples, bool keepExisting = false,
                 bool clearExtra = false, bool /*avoidReallocating*/ = false) {
        externalCount_ = 0;
        const int oldChannels = channels_;
        const int oldSamples = samples_;
        channels_ = std::max(0, numChannels);
        samples_ = std::max(0, numSamples);
        if (!keepExisting) {
            data_.assign(static_cast<std::size_t>(channels_ * std::max(0, samples_)), 0.0f);
            return;
        }
        std::vector<float> next(static_cast<std::size_t>(channels_ * samples_), 0.0f);
        const int copyChannels = std::min(oldChannels, channels_);
        const int copySamples = std::min(oldSamples, samples_);
        for (int ch = 0; ch < copyChannels; ++ch) {
            for (int i = 0; i < copySamples; ++i) {
                next[static_cast<std::size_t>(ch * samples_ + i)] =
                    data_[static_cast<std::size_t>(ch * oldSamples + i)];
            }
        }
        (void)clearExtra;
        data_ = std::move(next);
    }

    int getNumChannels() const noexcept { return channels_; }
    int getNumSamples() const noexcept { return samples_; }

    float* getWritePointer(int channel) noexcept {
        if (externalCount_ > 0)
            return external_[static_cast<std::size_t>(channel < externalCount_ ? channel : externalCount_ - 1)];
        return data_.data() + static_cast<std::ptrdiff_t>(channel * samples_);
    }
    const float* getReadPointer(int channel) const noexcept {
        if (externalCount_ > 0)
            return external_[static_cast<std::size_t>(channel < externalCount_ ? channel : externalCount_ - 1)];
        return data_.data() + static_cast<std::ptrdiff_t>(channel * samples_);
    }
    float* getWritePointer(int channel, int startSample) noexcept {
        return getWritePointer(channel) + startSample;
    }
    const float* getReadPointer(int channel, int startSample) const noexcept {
        return getReadPointer(channel) + startSample;
    }

    void clear() noexcept {
        for (int ch = 0; ch < channels_; ++ch)
            std::fill_n(getWritePointer(ch), samples_, 0.0f);
    }
    void clear(int channel, int startSample, int numSamples) noexcept {
        std::fill_n(getWritePointer(channel, startSample), numSamples, 0.0f);
    }

    float getSample(int channel, int index) const noexcept {
        return getReadPointer(channel)[index];
    }
    void setSample(int channel, int index, float value) noexcept {
        getWritePointer(channel)[index] = value;
    }
    void addSample(int channel, int index, float value) noexcept {
        getWritePointer(channel)[index] += value;
    }

    void applyGain(float gain) noexcept {
        for (int ch = 0; ch < channels_; ++ch) {
            float* data = getWritePointer(ch);
            for (int i = 0; i < samples_; ++i) data[i] *= gain;
        }
    }
    void applyGain(int startSample, int numSamples, float gain) noexcept {
        for (int ch = 0; ch < channels_; ++ch) {
            float* data = getWritePointer(ch);
            for (int i = startSample; i < startSample + numSamples; ++i) data[i] *= gain;
        }
    }
    void applyGainRamp(int startSample, int numSamples, float startGain, float endGain) noexcept {
        if (numSamples <= 0) return;
        for (int ch = 0; ch < channels_; ++ch) {
            float* data = getWritePointer(ch);
            for (int i = 0; i < numSamples; ++i) {
                const float t = static_cast<float>(i) / static_cast<float>(numSamples);
                data[startSample + i] *= startGain + (endGain - startGain) * t;
            }
        }
    }
    void applyGainRamp(int channel, int startSample, int numSamples, float startGain,
                      float endGain) noexcept {
        if (numSamples <= 0) return;
        float* data = getWritePointer(channel);
        for (int i = 0; i < numSamples; ++i) {
            const float t = static_cast<float>(i) / static_cast<float>(numSamples);
            data[startSample + i] *= startGain + (endGain - startGain) * t;
        }
    }
    float getMagnitude(int channel, int startSample, int numSamples) const noexcept {
        float peak = 0.0f;
        const float* data = getReadPointer(channel) + startSample;
        for (int i = 0; i < numSamples; ++i) peak = std::max(peak, std::fabs(data[i]));
        return peak;
    }

  private:
    static constexpr int kMaxExternalChannels = 8;
    std::vector<float> data_;
    std::array<float*, kMaxExternalChannels> external_{};
    int externalCount_ = 0;
    int channels_ = 0;
    int samples_ = 0;
};

// ----------------------------------------------------------- MidiMessage ----
class MidiMessage {
  public:
    MidiMessage() = default;
    MidiMessage(std::uint8_t status, std::uint8_t data1, std::uint8_t data2)
        : status_(status), data1_(data1), data2_(data2) {}

    static MidiMessage noteOn(int channel, int note, float velocity) {
        return MidiMessage(static_cast<std::uint8_t>(0x90 | ((channel - 1) & 0x0F)),
                           static_cast<std::uint8_t>(clampValue(0, 127, note)),
                           static_cast<std::uint8_t>(
                               clampValue(0, 127, static_cast<int>(std::lround(velocity * 127.0f)))));
    }
    static MidiMessage noteOff(int channel, int note) {
        return MidiMessage(static_cast<std::uint8_t>(0x80 | ((channel - 1) & 0x0F)),
                           static_cast<std::uint8_t>(clampValue(0, 127, note)), 0);
    }
    static MidiMessage allNotesOff(int channel) {
        return MidiMessage(static_cast<std::uint8_t>(0xB0 | ((channel - 1) & 0x0F)), 123, 0);
    }
    static MidiMessage allSoundOff(int channel) {
        return MidiMessage(static_cast<std::uint8_t>(0xB0 | ((channel - 1) & 0x0F)), 120, 0);
    }
    static MidiMessage controllerEvent(int channel, int controller, int value) {
        return MidiMessage(static_cast<std::uint8_t>(0xB0 | ((channel - 1) & 0x0F)),
                           static_cast<std::uint8_t>(clampValue(0, 127, controller)),
                           static_cast<std::uint8_t>(clampValue(0, 127, value)));
    }
    static MidiMessage pitchWheel(int channel, int value) {
        const int v = clampValue(0, 16383, value);
        return MidiMessage(static_cast<std::uint8_t>(0xE0 | ((channel - 1) & 0x0F)),
                           static_cast<std::uint8_t>(v & 0x7F),
                           static_cast<std::uint8_t>((v >> 7) & 0x7F));
    }
    static MidiMessage channelPressureChange(int channel, int value) {
        return MidiMessage(static_cast<std::uint8_t>(0xD0 | ((channel - 1) & 0x0F)),
                           static_cast<std::uint8_t>(clampValue(0, 127, value)), 0);
    }

    std::uint8_t getRawData0() const noexcept { return status_; }
    bool isNoteOn() const noexcept {
        return (status_ & 0xF0) == 0x90 && data2_ > 0;
    }
    bool isNoteOff() const noexcept {
        return (status_ & 0xF0) == 0x80 || ((status_ & 0xF0) == 0x90 && data2_ == 0);
    }
    bool isAllNotesOff() const noexcept {
        return (status_ & 0xF0) == 0xB0 && data1_ == 123;
    }
    bool isAllSoundOff() const noexcept {
        return (status_ & 0xF0) == 0xB0 && data1_ == 120;
    }
    bool isPitchWheel() const noexcept { return (status_ & 0xF0) == 0xE0; }
    bool isChannelPressure() const noexcept { return (status_ & 0xF0) == 0xD0; }
    bool isAftertouch() const noexcept { return (status_ & 0xF0) == 0xA0; }
    bool isController() const noexcept { return (status_ & 0xF0) == 0xB0; }

    int getNoteNumber() const noexcept { return data1_; }
    int getVelocity() const noexcept { return data2_; }
    float getFloatVelocity() const noexcept {
        return static_cast<float>(data2_) / 127.0f;
    }
    int getPitchWheelValue() const noexcept {
        return static_cast<int>(data1_) | (static_cast<int>(data2_) << 7);
    }
    int getChannelPressureValue() const noexcept { return data1_; }
    int getAfterTouchValue() const noexcept { return data2_; }
    int getControllerNumber() const noexcept { return data1_; }
    int getControllerValue() const noexcept { return data2_; }

  private:
    std::uint8_t status_ = 0;
    std::uint8_t data1_ = 0;
    std::uint8_t data2_ = 0;
};

// ------------------------------------------------------------ MidiBuffer ----
// Fixed capacity, allocation-free after construction.
class MidiBuffer {
  public:
    static constexpr int kCapacity = 2048;

    struct EventRef {
        int samplePosition = 0;
        MidiMessage message;
        MidiMessage getMessage() const noexcept { return message; }
        int samplePositionValue() const noexcept { return samplePosition; }
    };

    class Iterator {
      public:
        Iterator(const MidiBuffer& buffer, int index) : buffer_(buffer), index_(index) {}
        const EventRef& operator*() const { return buffer_.events_[static_cast<std::size_t>(index_)]; }
        const EventRef* operator->() const {
            return &buffer_.events_[static_cast<std::size_t>(index_)];
        }
        Iterator& operator++() {
            ++index_;
            return *this;
        }
        bool operator!=(const Iterator& other) const { return index_ != other.index_; }

      private:
        const MidiBuffer& buffer_;
        int index_;
    };

    void clear() noexcept { count_ = 0; }
    bool isEmpty() const noexcept { return count_ == 0; }
    int size() const noexcept { return count_; }

    void addEvent(const MidiMessage& message, int samplePosition) noexcept {
        if (count_ >= kCapacity) return;
        int insert = 0;
        while (insert < count_ &&
               events_[static_cast<std::size_t>(insert)].samplePosition <= samplePosition)
            ++insert;
        for (int i = count_; i > insert; --i)
            events_[static_cast<std::size_t>(i)] = events_[static_cast<std::size_t>(i - 1)];
        events_[static_cast<std::size_t>(insert)] = EventRef{samplePosition, message};
        ++count_;
    }

    void addEvents(const MidiBuffer& other, int startSample, int numSamples,
                   int sampleDelta) noexcept {
        for (const auto& event : other) {
            if (event.samplePosition < startSample ||
                event.samplePosition >= startSample + numSamples)
                continue;
            addEvent(event.message, event.samplePosition + sampleDelta);
        }
    }

    Iterator begin() const { return Iterator(*this, 0); }
    Iterator end() const { return Iterator(*this, count_); }

  private:
    std::array<EventRef, kCapacity> events_{};
    int count_ = 0;
};

// ---------------------------------------------------------------- Random ----
class Random {
  public:
    Random() : engine_(1u) {}
    explicit Random(std::uint32_t seed) : engine_(seed) {}

    float nextFloat() noexcept {
        return static_cast<float>(engine_() >> 8) / 16777216.0f;
    }
    std::uint32_t nextInt() noexcept { return engine_(); }
    int nextInt(int limit) noexcept {
        if (limit <= 0) return 0;
        return static_cast<int>(engine_() % static_cast<std::uint32_t>(limit));
    }
    void setSeed(std::int64_t seed) { engine_.seed(static_cast<std::uint32_t>(seed)); }
    std::mt19937& engine() noexcept { return engine_; }

  private:
    std::mt19937 engine_;
};

inline void ignoreUnused(...) {}

} // namespace ss
