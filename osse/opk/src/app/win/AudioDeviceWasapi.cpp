// Windows audio backend for the OPK app host: WASAPI shared mode, event
// driven, render and optional capture on one real-time thread.
//
// Contract notes:
//  - open() negotiates the device mix format and reports it through config().
//  - The app callback runs only on the audio thread created in start().
//  - Every buffer used by the audio thread is allocated in open().

#include "opk/app/audio_device.h"

#if defined(_WIN32)

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <audioclient.h>
#include <avrt.h>
#include <mmdeviceapi.h>
#include <mmreg.h>
#include <objbase.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace opk::app {
namespace {

// PKEY_Device_FriendlyName, spelled out to avoid the propkeydef.h include
// ordering the Windows SDK requires for functiondiscoverykeys_devpkey.h.
constexpr PROPERTYKEY kDeviceFriendlyName = {
    {0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};

// Minimal COM smart pointer (WRL is not available on every toolchain).
template <typename T>
class ComPtr {
  public:
    ComPtr() = default;
    ~ComPtr() { reset(); }
    ComPtr(const ComPtr&) = delete;
    ComPtr& operator=(const ComPtr&) = delete;

    T* get() const noexcept { return ptr_; }
    T* operator->() const noexcept { return ptr_; }
    T** put() noexcept {
        reset();
        return &ptr_;
    }
    explicit operator bool() const noexcept { return ptr_ != nullptr; }
    void reset() noexcept {
        if (ptr_ != nullptr) {
            ptr_->Release();
            ptr_ = nullptr;
        }
    }

  private:
    T* ptr_ = nullptr;
};

std::string wideToUtf8(const wchar_t* text) {
    if (text == nullptr) return {};
    const int length = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    if (length <= 1) return {};
    std::string result(static_cast<std::size_t>(length - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text, -1, result.data(), length, nullptr, nullptr);
    return result;
}

std::wstring utf8ToWide(const std::string& text) {
    if (text.empty()) return {};
    const int length = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, nullptr, 0);
    if (length <= 1) return {};
    std::wstring result(static_cast<std::size_t>(length - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, result.data(), length);
    return result;
}

bool createEnumerator(ComPtr<IMMDeviceEnumerator>& enumerator) {
    const HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                       __uuidof(IMMDeviceEnumerator),
                                       reinterpret_cast<void**>(enumerator.put()));
    return SUCCEEDED(hr);
}

bool openDevice(IMMDeviceEnumerator* enumerator, bool input, const std::string& id,
                ComPtr<IMMDevice>& device) {
    if (id.empty()) {
        return SUCCEEDED(enumerator->GetDefaultAudioEndpoint(input ? eCapture : eRender,
                                                             eConsole, device.put()));
    }
    const std::wstring wideId = utf8ToWide(id);
    return SUCCEEDED(enumerator->GetDevice(wideId.c_str(), device.put()));
}

std::string deviceName(IMMDevice* device) {
    ComPtr<IPropertyStore> properties;
    if (FAILED(device->OpenPropertyStore(STGM_READ, properties.put()))) return {};
    PROPVARIANT value;
    PropVariantInit(&value);
    std::string name;
    if (SUCCEEDED(properties->GetValue(kDeviceFriendlyName, &value)) &&
        value.vt == VT_LPWSTR) {
        name = wideToUtf8(value.pwszVal);
    }
    PropVariantClear(&value);
    return name;
}

std::string deviceId(IMMDevice* device) {
    LPWSTR id = nullptr;
    if (FAILED(device->GetId(&id)) || id == nullptr) return {};
    std::string result = wideToUtf8(id);
    CoTaskMemFree(id);
    return result;
}

// KSDATAFORMAT_SUBTYPE_IEEE_FLOAT, spelled out so the backend does not depend
// on ksmedia.h or a GUID import library.
constexpr GUID kSubtypeIeeeFloat = {0x00000003,
                                    0x0000,
                                    0x0010,
                                    {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};

bool formatIsFloat(const WAVEFORMATEX& format) {
    if (format.wFormatTag == WAVE_FORMAT_IEEE_FLOAT) return true;
    if (format.wFormatTag == WAVE_FORMAT_EXTENSIBLE) {
        const auto& extensible = reinterpret_cast<const WAVEFORMATEXTENSIBLE&>(format);
        return IsEqualGUID(extensible.SubFormat, kSubtypeIeeeFloat) != 0;
    }
    return false;
}

float readDeviceSample(const BYTE* source, const WAVEFORMATEX& format) {
    if (formatIsFloat(format)) {
        float value = 0.0f;
        std::memcpy(&value, source, sizeof(float));
        return value;
    }
    switch (format.wBitsPerSample) {
        case 16: {
            std::int16_t value = 0;
            std::memcpy(&value, source, 2);
            return static_cast<float>(value) / 32768.0f;
        }
        case 24: {
            std::int32_t value = static_cast<std::int32_t>(source[0]) |
                                 (static_cast<std::int32_t>(source[1]) << 8) |
                                 (static_cast<std::int32_t>(source[2]) << 16);
            if ((value & 0x800000) != 0) value |= ~0xFFFFFF;
            return static_cast<float>(value) / 8388608.0f;
        }
        case 32: {
            std::int32_t value = 0;
            std::memcpy(&value, source, 4);
            return static_cast<float>(static_cast<double>(value) / 2147483648.0);
        }
        default:
            return 0.0f;
    }
}

void writeDeviceSample(BYTE* destination, const WAVEFORMATEX& format, float value) {
    value = std::clamp(value, -1.0f, 1.0f);
    if (formatIsFloat(format)) {
        std::memcpy(destination, &value, sizeof(float));
        return;
    }
    switch (format.wBitsPerSample) {
        case 16: {
            const auto sample = static_cast<std::int16_t>(std::lround(value * 32767.0f));
            std::memcpy(destination, &sample, 2);
            break;
        }
        case 24: {
            const auto sample = static_cast<std::int32_t>(std::lround(value * 8388607.0f));
            destination[0] = static_cast<BYTE>(sample & 0xFF);
            destination[1] = static_cast<BYTE>((sample >> 8) & 0xFF);
            destination[2] = static_cast<BYTE>((sample >> 16) & 0xFF);
            break;
        }
        case 32: {
            const auto sample =
                static_cast<std::int32_t>(std::llround(static_cast<double>(value) * 2147483647.0));
            std::memcpy(destination, &sample, 4);
            break;
        }
        default:
            break;
    }
}

// Fixed-capacity interleaved float FIFO. Only the audio thread touches it, so
// there are no atomics and no allocation after prepare.
class SampleFifo {
  public:
    void prepare(std::size_t capacityFloats) {
        storage_.assign(capacityFloats, 0.0f);
        read_ = 0;
        write_ = 0;
        size_ = 0;
    }

    void clear() noexcept {
        read_ = 0;
        write_ = 0;
        size_ = 0;
    }

    std::size_t capacity() const noexcept { return storage_.size(); }
    std::size_t size() const noexcept { return size_; }

    void push(float value) noexcept {
        if (storage_.empty()) return;
        if (size_ == storage_.size()) {
            // Overrun: drop the oldest sample, keep the newest audio.
            read_ = (read_ + 1) % storage_.size();
            --size_;
        }
        storage_[write_] = value;
        write_ = (write_ + 1) % storage_.size();
        ++size_;
    }

    float pop() noexcept {
        if (size_ == 0) return 0.0f;
        const float value = storage_[read_];
        read_ = (read_ + 1) % storage_.size();
        --size_;
        return value;
    }

  private:
    std::vector<float> storage_;
    std::size_t read_ = 0;
    std::size_t write_ = 0;
    std::size_t size_ = 0;
};

class WasapiAudioDevice final : public AudioDevice {
  public:
    ~WasapiAudioDevice() override { close(); }

    std::vector<AudioDeviceInfo> devices(bool forInput) const override {
        std::vector<AudioDeviceInfo> result;
        ComScope com;
        if (!com.usable()) return result;
        ComPtr<IMMDeviceEnumerator> enumerator;
        if (!createEnumerator(enumerator)) return result;
        ComPtr<IMMDeviceCollection> collection;
        if (FAILED(enumerator->EnumAudioEndpoints(forInput ? eCapture : eRender,
                                                  DEVICE_STATE_ACTIVE, collection.put()))) {
            return result;
        }
        UINT count = 0;
        if (FAILED(collection->GetCount(&count))) return result;
        ComPtr<IMMDevice> defaultDevice;
        openDevice(enumerator.get(), forInput, std::string{}, defaultDevice);
        const std::string defaultId = defaultDevice ? deviceId(defaultDevice.get()) : std::string{};
        for (UINT index = 0; index < count; ++index) {
            ComPtr<IMMDevice> device;
            if (FAILED(collection->Item(index, device.put()))) continue;
            AudioDeviceInfo info;
            info.id = deviceId(device.get());
            info.name = deviceName(device.get());
            info.isDefault = !info.id.empty() && info.id == defaultId;
            ComPtr<IAudioClient> client;
            if (SUCCEEDED(device->Activate(__uuidof(IAudioClient), CLSCTX_INPROC_SERVER, nullptr,
                                          reinterpret_cast<void**>(client.put())))) {
                WAVEFORMATEX* mix = nullptr;
                if (SUCCEEDED(client->GetMixFormat(&mix)) && mix != nullptr) {
                    const int channels = static_cast<int>(mix->nChannels);
                    if (forInput) info.maxInputChannels = channels;
                    else info.maxOutputChannels = channels;
                    CoTaskMemFree(mix);
                }
            }
            result.push_back(std::move(info));
        }
        return result;
    }

    bool open(const AudioDeviceConfig& config, AudioDeviceCallback& callback,
              std::string* error) override {
        close();
        if (config.outputChannels <= 0 && config.inputChannels <= 0) {
            return fail(error, "no input or output channels requested");
        }

        comInitialized_ = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
        ComPtr<IMMDeviceEnumerator> enumerator;
        if (!createEnumerator(enumerator)) {
            close();
            return fail(error, "cannot create the device enumerator");
        }

        ComPtr<IMMDevice> renderDevice;
        ComPtr<IMMDevice> captureDevice;
        if (config.outputChannels > 0 && !openDevice(enumerator.get(), false,
                                                     config.outputDeviceId, renderDevice)) {
            close();
            return fail(error, "cannot open the output device");
        }
        if (config.inputChannels > 0 && !openDevice(enumerator.get(), true, config.inputDeviceId,
                                                    captureDevice)) {
            close();
            return fail(error, "cannot open the input device");
        }

        config_ = config;
        if (renderDevice) {
            if (!initRender(renderDevice.get(), error)) {
                close();
                return false;
            }
        }
        if (captureDevice) {
            if (!initCapture(captureDevice.get(), error)) {
                close();
                return false;
            }
        }
        if (renderFormat_ != nullptr && captureFormat_ != nullptr &&
            renderFormat_->nSamplesPerSec != captureFormat_->nSamplesPerSec) {
            close();
            return fail(error, "input and output devices use different sample rates");
        }

        if (renderFormat_ != nullptr) config_.sampleRate = static_cast<int>(renderFormat_->nSamplesPerSec);
        else if (captureFormat_ != nullptr) config_.sampleRate = static_cast<int>(captureFormat_->nSamplesPerSec);
        config_.outputChannels = renderFormat_ != nullptr ? static_cast<int>(renderFormat_->nChannels) : 0;
        config_.inputChannels = captureFormat_ != nullptr
                                    ? std::min<int>(static_cast<int>(captureFormat_->nChannels),
                                                    config.inputChannels)
                                    : 0;
        config_.blockSize = static_cast<int>(std::max(renderBufferFrames_, captureBufferFrames_));

        callback_ = &callback;
        prepareBuffers();
        callback.audioDevicePrepare(config_.sampleRate, config_.blockSize);
        prepared_ = true;
        return true;
    }

    void close() override {
        stop();
        if (prepared_ && callback_ != nullptr) {
            callback_->audioDeviceRelease();
            prepared_ = false;
        }
        callback_ = nullptr;
        render_.reset();
        capture_.reset();
        renderClient_.reset();
        captureClient_.reset();
        if (renderFormat_ != nullptr) {
            CoTaskMemFree(renderFormat_);
            renderFormat_ = nullptr;
        }
        if (captureFormat_ != nullptr) {
            CoTaskMemFree(captureFormat_);
            captureFormat_ = nullptr;
        }
        if (renderEvent_ != nullptr) {
            CloseHandle(renderEvent_);
            renderEvent_ = nullptr;
        }
        if (captureEvent_ != nullptr) {
            CloseHandle(captureEvent_);
            captureEvent_ = nullptr;
        }
        if (stopEvent_ != nullptr) {
            CloseHandle(stopEvent_);
            stopEvent_ = nullptr;
        }
        renderBufferFrames_ = 0;
        captureBufferFrames_ = 0;
        if (comInitialized_) {
            CoUninitialize();
            comInitialized_ = false;
        }
    }

    bool start() override {
        if (!prepared_ || running_) return false;
        stopEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (stopEvent_ == nullptr) return false;
        running_ = true;
        if (renderClient_) renderClient_->Start();
        if (captureClient_) captureClient_->Start();
        thread_ = CreateThread(nullptr, 0, &WasapiAudioDevice::threadEntry, this, 0, nullptr);
        if (thread_ == nullptr) {
            running_ = false;
            if (renderClient_) renderClient_->Stop();
            if (captureClient_) captureClient_->Stop();
            return false;
        }
        return true;
    }

    void stop() override {
        if (!running_) return;
        running_ = false;
        if (stopEvent_ != nullptr) SetEvent(stopEvent_);
        if (thread_ != nullptr) {
            WaitForSingleObject(thread_, 5000);
            CloseHandle(thread_);
            thread_ = nullptr;
        }
        if (renderClient_) renderClient_->Stop();
        if (captureClient_) captureClient_->Stop();
    }

    const AudioDeviceConfig& config() const noexcept override { return config_; }
    bool running() const noexcept override { return running_; }

  private:
    // Balances CoInitializeEx only for successful calls (S_OK and S_FALSE both
    // count as an acquired reference); RPC_E_CHANGED_MODE means COM is already
    // initialized in another apartment and must not be released here.
    struct ComScope {
        ComScope() {
            const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            balanced = SUCCEEDED(hr);
            usable_ = balanced || hr == RPC_E_CHANGED_MODE;
        }
        ~ComScope() {
            if (balanced) CoUninitialize();
        }
        bool usable() const { return usable_; }
        bool balanced = false;
        bool usable_ = false;
    };

    static bool fail(std::string* error, const char* message) {
        if (error != nullptr) *error = message;
        return false;
    }

    bool initRender(IMMDevice* device, std::string* error) {
        if (FAILED(device->Activate(__uuidof(IAudioClient), CLSCTX_INPROC_SERVER, nullptr,
                                   reinterpret_cast<void**>(renderClient_.put())))) {
            return fail(error, "cannot activate the output audio client");
        }
        if (FAILED(renderClient_->GetMixFormat(&renderFormat_)) || renderFormat_ == nullptr) {
            return fail(error, "cannot read the output mix format");
        }
        renderEvent_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (renderEvent_ == nullptr) return fail(error, "cannot create the output event");
        const HRESULT hr = renderClient_->Initialize(
            AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, 0, 0, renderFormat_,
            nullptr);
        if (FAILED(hr)) return fail(error, "cannot initialize the output audio client");
        if (FAILED(renderClient_->SetEventHandle(renderEvent_))) {
            return fail(error, "cannot attach the output event");
        }
        if (FAILED(renderClient_->GetService(__uuidof(IAudioRenderClient),
                                            reinterpret_cast<void**>(render_.put())))) {
            return fail(error, "cannot get the render service");
        }
        if (FAILED(renderClient_->GetBufferSize(&renderBufferFrames_))) {
            return fail(error, "cannot read the output buffer size");
        }
        return true;
    }

    bool initCapture(IMMDevice* device, std::string* error) {
        if (FAILED(device->Activate(__uuidof(IAudioClient), CLSCTX_INPROC_SERVER, nullptr,
                                   reinterpret_cast<void**>(captureClient_.put())))) {
            return fail(error, "cannot activate the input audio client");
        }
        if (FAILED(captureClient_->GetMixFormat(&captureFormat_)) || captureFormat_ == nullptr) {
            return fail(error, "cannot read the input mix format");
        }
        captureEvent_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (captureEvent_ == nullptr) return fail(error, "cannot create the input event");
        const HRESULT hr = captureClient_->Initialize(
            AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, 0, 0, captureFormat_,
            nullptr);
        if (FAILED(hr)) return fail(error, "cannot initialize the input audio client");
        if (FAILED(captureClient_->SetEventHandle(captureEvent_))) {
            return fail(error, "cannot attach the input event");
        }
        if (FAILED(captureClient_->GetService(__uuidof(IAudioCaptureClient),
                                             reinterpret_cast<void**>(capture_.put())))) {
            return fail(error, "cannot get the capture service");
        }
        if (FAILED(captureClient_->GetBufferSize(&captureBufferFrames_))) {
            return fail(error, "cannot read the input buffer size");
        }
        return true;
    }

    void prepareBuffers() {
        const int block = std::max(1, config_.blockSize);
        outputStorage_.assign(static_cast<std::size_t>(block) * std::max(2, config_.outputChannels),
                             0.0f);
        outputPointers_.assign(static_cast<std::size_t>(std::max(0, config_.outputChannels)),
                               nullptr);
        inputStorage_.assign(static_cast<std::size_t>(block) * std::max(1, config_.inputChannels),
                             0.0f);
        inputPointers_.assign(static_cast<std::size_t>(std::max(0, config_.inputChannels)),
                              nullptr);
        const int captureChannels =
            captureFormat_ != nullptr ? static_cast<int>(captureFormat_->nChannels) : 1;
        captureFifo_.prepare(static_cast<std::size_t>(std::max(1, block)) * 8 *
                             static_cast<std::size_t>(captureChannels));
    }

    static DWORD WINAPI threadEntry(LPVOID argument) {
        return static_cast<WasapiAudioDevice*>(argument)->threadMain();
    }

    DWORD threadMain() {
        const bool comBalanced = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
        DWORD taskIndex = 0;
        HANDLE task = AvSetMmThreadCharacteristicsW(L"Pro Audio", &taskIndex);

        while (running_) {
            const DWORD count = (renderEvent_ != nullptr && captureEvent_ != nullptr) ? 3
                                : (renderEvent_ != nullptr || captureEvent_ != nullptr) ? 2
                                                                                        : 1;
            HANDLE waitHandles[3];
            int index = 0;
            if (renderEvent_ != nullptr) waitHandles[index++] = renderEvent_;
            if (captureEvent_ != nullptr) waitHandles[index++] = captureEvent_;
            waitHandles[index++] = stopEvent_;
            const DWORD result = WaitForMultipleObjects(count, waitHandles, FALSE, 200);
            if (result == WAIT_FAILED) break;
            if (result == WAIT_TIMEOUT) continue;
            HANDLE signalled = waitHandles[result - WAIT_OBJECT_0];
            if (signalled == stopEvent_) break;
            if (signalled == captureEvent_) {
                captureOnce();
                continue;
            }
            if (signalled == renderEvent_) renderOnce();
        }

        if (task != nullptr) AvRevertMmThreadCharacteristics(task);
        if (comBalanced) CoUninitialize();
        return 0;
    }

    void captureOnce() {
        UINT32 packetFrames = 0;
        while (SUCCEEDED(capture_->GetNextPacketSize(&packetFrames)) && packetFrames > 0) {
            BYTE* data = nullptr;
            UINT32 frames = 0;
            DWORD flags = 0;
            if (FAILED(capture_->GetBuffer(&data, &frames, &flags, nullptr, nullptr))) return;
            const int channels = static_cast<int>(captureFormat_->nChannels);
            const int bytes = static_cast<int>(captureFormat_->nBlockAlign);
            for (UINT32 frame = 0; frame < frames; ++frame) {
                for (int channel = 0; channel < channels; ++channel) {
                    const BYTE* sample = data + frame * bytes + channel * (bytes / channels);
                    captureFifo_.push((flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0
                                          ? 0.0f
                                          : readDeviceSample(sample, *captureFormat_));
                }
            }
            capture_->ReleaseBuffer(frames);
        }
    }

    void renderOnce() {
        UINT32 padding = 0;
        if (FAILED(renderClient_->GetCurrentPadding(&padding))) return;
        UINT32 available = renderBufferFrames_ > padding ? renderBufferFrames_ - padding : 0;
        while (available > 0) {
            const int frames = static_cast<int>(std::min<UINT32>(available, static_cast<UINT32>(std::max(1, config_.blockSize))));
            BYTE* data = nullptr;
            if (FAILED(render_->GetBuffer(static_cast<UINT32>(frames), &data))) return;

            const int outputChannels = config_.outputChannels;
            const int inputChannels = config_.inputChannels;
            for (int channel = 0; channel < outputChannels; ++channel) {
                outputPointers_[static_cast<std::size_t>(channel)] =
                    outputStorage_.data() + static_cast<std::size_t>(channel) * config_.blockSize;
                std::fill_n(outputPointers_[static_cast<std::size_t>(channel)], frames, 0.0f);
            }
            for (int channel = 0; channel < inputChannels; ++channel) {
                inputPointers_[static_cast<std::size_t>(channel)] =
                    inputStorage_.data() + static_cast<std::size_t>(channel) * config_.blockSize;
                std::fill_n(inputPointers_[static_cast<std::size_t>(channel)], frames, 0.0f);
            }
            if (inputChannels > 0) {
                const int captureChannels = static_cast<int>(captureFormat_->nChannels);
                for (int frame = 0; frame < frames; ++frame) {
                    for (int channel = 0; channel < captureChannels; ++channel) {
                        const float sample = captureFifo_.pop();
                        if (channel < inputChannels) {
                            inputPointers_[static_cast<std::size_t>(channel)][frame] = sample;
                        }
                    }
                }
            }

            callback_->audioDeviceProcess(
                std::span<float* const>(inputPointers_.data(), inputPointers_.size()),
                std::span<float* const>(outputPointers_.data(), outputPointers_.size()), frames);

            const int renderChannels = static_cast<int>(renderFormat_->nChannels);
            const int bytes = static_cast<int>(renderFormat_->nBlockAlign);
            for (int frame = 0; frame < frames; ++frame) {
                for (int channel = 0; channel < renderChannels; ++channel) {
                    BYTE* sample = data + frame * bytes + channel * (bytes / renderChannels);
                    const float value =
                        channel < outputChannels
                            ? outputPointers_[static_cast<std::size_t>(channel)][frame]
                            : 0.0f;
                    writeDeviceSample(sample, *renderFormat_, value);
                }
            }
            render_->ReleaseBuffer(static_cast<UINT32>(frames), 0);
            available -= static_cast<UINT32>(frames);
        }
    }

    AudioDeviceConfig config_{};
    AudioDeviceCallback* callback_ = nullptr;
    ComPtr<IAudioClient> renderClient_;
    ComPtr<IAudioClient> captureClient_;
    ComPtr<IAudioRenderClient> render_;
    ComPtr<IAudioCaptureClient> capture_;
    WAVEFORMATEX* renderFormat_ = nullptr;
    WAVEFORMATEX* captureFormat_ = nullptr;
    HANDLE renderEvent_ = nullptr;
    HANDLE captureEvent_ = nullptr;
    HANDLE stopEvent_ = nullptr;
    HANDLE thread_ = nullptr;
    UINT32 renderBufferFrames_ = 0;
    UINT32 captureBufferFrames_ = 0;
    std::atomic<bool> running_{false};
    bool prepared_ = false;
    bool comInitialized_ = false;

    std::vector<float> outputStorage_;
    std::vector<float*> outputPointers_;
    std::vector<float> inputStorage_;
    std::vector<float*> inputPointers_;
    SampleFifo captureFifo_;
};

} // namespace

std::unique_ptr<AudioDevice> createAudioDevice() {
    return std::make_unique<WasapiAudioDevice>();
}

} // namespace opk::app

#endif // _WIN32
