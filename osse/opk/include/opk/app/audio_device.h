#pragma once

#include <memory>
#include <span>
#include <string>
#include <vector>

namespace opk::app {

// One audio endpoint the platform backend can open.
struct AudioDeviceInfo {
    std::string id;   // stable backend identifier
    std::string name; // display name
    int maxInputChannels = 0;
    int maxOutputChannels = 0;
    bool isDefault = false;
};

// Requested stream format. The backend may adjust these and reports the
// negotiated values through AudioDevice::config().
struct AudioDeviceConfig {
    std::string outputDeviceId; // empty = system default
    std::string inputDeviceId;  // empty = system default
    int sampleRate = 48000;
    int blockSize = 256;
    int inputChannels = 0;
    int outputChannels = 2;
};

// Implemented by the app. Process methods run on the device's own audio
// thread; prepare/release run while audio is stopped.
class AudioDeviceCallback {
  public:
    virtual ~AudioDeviceCallback() = default;

    // Called once after open() with the negotiated format. Allocate here.
    virtual void audioDevicePrepare(int sampleRate, int blockSize) = 0;

    // Real-time path. Channel pointers are non-interleaved float buffers of
    // numFrames. No allocation, locks, logging or UI calls.
    virtual void audioDeviceProcess(std::span<float* const> inputs,
                                    std::span<float* const> outputs,
                                    int numFrames) noexcept = 0;

    virtual void audioDeviceRelease() = 0;
};

// Owns one audio stream. open() negotiates the format and calls
// callback.audioDevicePrepare before returning true; close() calls
// audioDeviceRelease after the stream has stopped.
class AudioDevice {
  public:
    virtual ~AudioDevice() = default;

    virtual std::vector<AudioDeviceInfo> devices(bool forInput) const = 0;
    virtual bool open(const AudioDeviceConfig& config, AudioDeviceCallback& callback,
                      std::string* error) = 0;
    virtual void close() = 0;
    virtual bool start() = 0;
    virtual void stop() = 0;
    virtual const AudioDeviceConfig& config() const noexcept = 0;
    virtual bool running() const noexcept = 0;
};

// Platform factory. The app shell links exactly one implementation.
std::unique_ptr<AudioDevice> createAudioDevice();

} // namespace opk::app
