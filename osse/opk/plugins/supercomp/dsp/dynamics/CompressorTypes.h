#pragma once

#include <array>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <optional>
#include <ostream>
#include <string>
#include <string_view>

namespace supercomp::dsp {

enum class ModelId : uint8_t {
    Ua1176 = 0,
    La2a,
    La3a,
    Cl1b,
    Fairchild670,
    ManleyVariMu,
    SslGBus,
    Dbx160,
    Api2500,
    Neve33609,
    Count
};

inline constexpr std::array<ModelId, 10> kAllModelIds = {
    ModelId::Ua1176, ModelId::La2a, ModelId::La3a, ModelId::Cl1b, ModelId::Fairchild670,
    ModelId::ManleyVariMu, ModelId::SslGBus, ModelId::Dbx160, ModelId::Api2500, ModelId::Neve33609,
};

[[nodiscard]] constexpr std::string_view toString(ModelId id) noexcept {
    switch (id) {
        case ModelId::Ua1176:        return "ua1176";
        case ModelId::La2a:          return "la2a";
        case ModelId::La3a:          return "la3a";
        case ModelId::Cl1b:          return "cl1b";
        case ModelId::Fairchild670:  return "fairchild670";
        case ModelId::ManleyVariMu:  return "manley_varimu";
        case ModelId::SslGBus:       return "ssl_gbus";
        case ModelId::Dbx160:        return "dbx160";
        case ModelId::Api2500:       return "api2500";
        case ModelId::Neve33609:     return "neve33609";
        default:                     return "unknown";
    }
}

[[nodiscard]] inline std::optional<ModelId> modelIdFromString(std::string_view s) noexcept {
    for (auto id : kAllModelIds)
        if (toString(id) == s) return id;
    return std::nullopt;
}

// Locked internal classification (separate from legacy UI topology labels).
enum class GainReductionType : uint8_t {
    FetVvr,
    OptoLdr,
    VariMu,
    Vca,
    DiodeBridge,
};

[[nodiscard]] constexpr GainReductionType gainReductionTypeFor(ModelId id) noexcept {
    switch (id) {
        case ModelId::Ua1176:        return GainReductionType::FetVvr;
        case ModelId::La2a:          return GainReductionType::OptoLdr;
        case ModelId::La3a:          return GainReductionType::OptoLdr;
        case ModelId::Cl1b:          return GainReductionType::OptoLdr;
        case ModelId::Fairchild670:  return GainReductionType::VariMu;
        case ModelId::ManleyVariMu:  return GainReductionType::VariMu;
        case ModelId::SslGBus:       return GainReductionType::Vca;
        case ModelId::Dbx160:        return GainReductionType::Vca;
        case ModelId::Api2500:       return GainReductionType::Vca;
        case ModelId::Neve33609:     return GainReductionType::DiodeBridge; // LOCKED correction
        default:                     return GainReductionType::Vca;
    }
}

enum class SaturationMode : uint8_t { Auto, Even, Odd, Xfmr };
enum class OversamplingMode : uint8_t { None, X2, X4 };
// Processing tier: Eco (cheap), Standard (T2 baseline), HD (T3, opt-in).
enum class QualityMode : uint8_t { Eco, Standard, HD };
enum class ScSource : uint8_t { Internal, ExternalBus };
enum class ScDetectorMode : uint8_t { Peak, Rms, Thrust };
enum class ScHpfSlope : uint8_t { Slope6 = 6, Slope12 = 12, Slope24 = 24 };

struct SidechainParams {
    bool enabled = true;
    bool listen = false;
    ScSource source = ScSource::Internal;
    ScDetectorMode detectorMode = ScDetectorMode::Rms;
    float hpfHz = 80.0f;
    ScHpfSlope hpfSlope = ScHpfSlope::Slope12;
    float lpfHz = 18000.0f;
    float bellHz = 2500.0f;
    float bellDb = 0.0f;
    float bellQ = 1.4f;
    float stereoLinkPct = 100.0f;
    float msBalancePct = 0.0f;
    float lookaheadMs = 0.5f;
};

// Fixed-capacity, non-allocating string for RT-safe model/mode identifiers.
template <size_t N = 16>
struct ShortString {
    std::array<char, N> data{};

    ShortString() = default;
    ShortString(const char* s) { assign(s); }
    ShortString(std::string_view s) { assign(s); }
    ShortString(const std::string& s) { assign(std::string_view{s}); }

    ShortString& operator=(const char* s) { assign(s); return *this; }
    ShortString& operator=(std::string_view s) { assign(s); return *this; }
    ShortString& operator=(const std::string& s) { assign(std::string_view{s}); return *this; }

    void assign(std::string_view s) noexcept {
        const size_t n = s.size() < (N - 1) ? s.size() : (N - 1);
        if (n > 0) std::memcpy(data.data(), s.data(), n);
        data[n] = '\0';
        if (n + 1 < N) std::memset(data.data() + n + 1, 0, N - (n + 1));
    }

    [[nodiscard]] const char* c_str() const noexcept { return data.data(); }
    [[nodiscard]] std::string_view view() const noexcept { return std::string_view{data.data()}; }
    [[nodiscard]] size_t size() const noexcept { return std::char_traits<char>::length(data.data()); }
    [[nodiscard]] bool empty() const noexcept { return data[0] == '\0'; }

    operator std::string_view() const noexcept { return view(); }

    bool operator==(const ShortString& rhs) const noexcept { return view() == rhs.view(); }
    bool operator!=(const ShortString& rhs) const noexcept { return !(*this == rhs); }
    bool operator==(std::string_view rhs) const noexcept { return view() == rhs; }
    bool operator!=(std::string_view rhs) const noexcept { return !(*this == rhs); }
    bool operator==(const char* rhs) const noexcept { return view() == std::string_view{rhs ? rhs : ""}; }
    bool operator!=(const char* rhs) const noexcept { return !(*this == rhs); }
    friend bool operator==(std::string_view lhs, const ShortString& rhs) noexcept { return rhs == lhs; }
    friend bool operator!=(std::string_view lhs, const ShortString& rhs) noexcept { return rhs != lhs; }
};

template <size_t N>
inline std::string to_string(const ShortString<N>& s) { return std::string{s.view()}; }

template <size_t N>
inline std::ostream& operator<<(std::ostream& os, const ShortString<N>& s) { return os << s.c_str(); }

template <size_t N = 16>
[[nodiscard]] inline ShortString<N> lowerAsciiShort(std::string_view s) noexcept {
    ShortString<N> out;
    const size_t n = s.size() < (N - 1) ? s.size() : (N - 1);
    for (size_t i = 0; i < n; ++i) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        out.data[i] = static_cast<char>(std::tolower(c));
    }
    out.data[n] = '\0';
    return out;
}

struct ModelParams {
    ModelId model = ModelId::Ua1176;
    float inputGainDb = 0.0f;
    float thresholdDb = -18.0f;
    float ratio = 4.0f;
    float attackMs = 10.0f;
    float releaseMs = 100.0f;
    float kneeDb = 6.0f;
    float outputGainDb = 0.0f;
    float saturationPct = 0.0f;
    SaturationMode saturationMode = SaturationMode::Auto;
    float saturationBiasPct = 50.0f;
    bool saturationEnabled = true;
    OversamplingMode oversampling = OversamplingMode::X4;
    QualityMode quality = QualityMode::Standard;
    float mixPct = 100.0f;
    bool autoGain = true;
    bool bypass = false;
    ShortString<16> modeSwitch;
    ShortString<16> secondarySwitch;
    SidechainParams sidechain;
};

struct MeteringFrame {
    float inputDbL = -100.0f;
    float inputDbR = -100.0f;
    float outputDbL = -100.0f;
    float outputDbR = -100.0f;
    float gainReductionDb = 0.0f;   // positive = dB reduced (max/linked report)
    float gainReductionDbL = 0.0f;  // per-channel GR (left/M when M/S matrix active)
    float gainReductionDbR = 0.0f;  // per-channel GR (right/S when M/S matrix active)
    float autoGainDb = 0.0f;
    float sidechainLevelDb = -100.0f;
    float peakHoldDb = -100.0f;
    float thdEstimatePct = 0.0f;
    float midLevelDb = -100.0f;     // stereo image mid energy (dBFS)
    float sideLevelDb = -100.0f;    // stereo image side energy (dBFS)
};

struct ProcessSpec {
    double sampleRate = 44100.0;
    int maximumBlockSize = 512;
    int numChannels = 2;
};

struct ProcessContext {
    float* const* channels = nullptr;        // in-place audio
    const float* const* sidechain = nullptr; // optional external SC; null => internal
    int numChannels = 0;
    int numSamples = 0;
    double sampleRate = 44100.0;
    bool bypassed = false;
};

// External sidechain is active only when the model selects the bus and the host
// actually supplied a buffer. Models otherwise keep their internal detector tap,
// so a missing buffer always falls back safely.
[[nodiscard]] inline bool externalSidechainActive(const ModelParams& params, const ProcessContext& ctx) noexcept {
    return params.sidechain.source == ScSource::ExternalBus && ctx.sidechain != nullptr;
}

// Copies the external sidechain bus into a model's stereo sidechain scratch.
// A mono bus feeds both channels. RT-safe: plain sample copies, no allocation.
inline void copyExternalSidechain(const ProcessContext& ctx, int numChannels,
                                  float* left, float* right, int numSamples) noexcept {
    const int chs = numChannels < 2 ? numChannels : 2;
    for (int i = 0; i < numSamples; ++i) {
        left[i] = ctx.sidechain[0][i];
        right[i] = chs > 1 ? ctx.sidechain[1][i] : left[i];
    }
}

} // namespace supercomp::dsp
