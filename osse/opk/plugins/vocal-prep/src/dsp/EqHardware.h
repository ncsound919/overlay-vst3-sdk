#pragma once
// Hardware-flavoured EQ laws.
//
// Each mode maps the modern parametric controls onto the switch detents,
// gain laws and Q behaviour of one classic equaliser. This is a behavioural
// model of published specs and measurements, not a circuit solver: the
// nonlinear stages (Pultec tube makeup, Neve transformers/inductors, SSL VCAs,
// API 2520 clipping) are not modelled here.
//
// Sources:
//   Pultec EQP-1A manual: low shelf 20/30/60/100 Hz (+13.5 dB / -17.5 dB),
//     high peak 3/4/5/8/10/12/16 kHz (0..18 dB, variable bandwidth),
//     high shelf attenuate 5/10/20 kHz (0..16 dB).
//   Sound On Sound EQP-1A review (Audio Precision plots): the low-cut
//     turnover starts about half an octave above the low-boost turnover, and
//     the narrowest bandwidth gives about 9 dB more max high boost than the
//     broadest. Access Analog's teardown says the same.
//   Neve 1073 manual: low shelf 35/60/110/220 Hz (+/-16 dB), mid bell
//     0.36/0.7/1.6/3.2/4.8/7.2 kHz (+/-18 dB, fixed Q), high shelf 12 kHz
//     (+/-16 dB), HPF 50/80/160/300 Hz. A measured WA-273 revival circuit
//     reports mid-band Q ~1.25-1.28 at 700 Hz; UA notes the effective Q rises
//     with centre frequency.
//   SSL 4000 E: continuous 4-band controls, LF 30-450 Hz, LMF 200-2500 Hz,
//     HMF 600-7000 Hz, HF 1.5-16 kHz, HPF 16-350 Hz, LPF 3-22 kHz, 18 dB/oct
//     HPF (Black/242), +/-15 dB (Brown/02) or +/-18 dB (Black/242), Q
//     0.5-2.5 (Brown) / 0.5-4 (Black), G series ties Q to gain.
//   API 550A: 21 points over 3 bands (LF 30/40/50/100/200/300/400 Hz,
//     MF 200/400/600/800/1500/3000/5000 Hz, HF 2.5/5/7/10/12.5/15/20 kHz),
//     +/-12 dB in 2/4/6/9/12 dB detents, reciprocal curves, proportional Q.
//     API's own notes: 2 dB at 200 Hz begins near 20 Hz and ends near 2 kHz;
//     about three octaves wide at 2 dB, one octave at 12 dB.

#include "EqBandSettings.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <iterator>

namespace vocalprep {

enum class EqHwMode : int {
    Modern = 0,
    Pultec,
    Neve1073,
    Ssl4000,
    Api550,
    Count
};

inline constexpr float kPultecLowFreqs[] = {20.0f, 30.0f, 60.0f, 100.0f};
inline constexpr float kPultecHighFreqs[] = {3000.0f, 4000.0f, 5000.0f,
                                             8000.0f, 10000.0f, 12000.0f,
                                             16000.0f, 20000.0f};
inline constexpr float kPultecAttenFreqs[] = {5000.0f, 10000.0f, 20000.0f};
inline constexpr float kNeveLowFreqs[] = {35.0f, 50.0f, 60.0f, 80.0f,
                                         110.0f, 160.0f, 220.0f, 300.0f};
inline constexpr float kNeveHighFreqs[] = {360.0f, 700.0f, 1600.0f, 3200.0f,
                                          4800.0f, 7200.0f, 12000.0f};
inline constexpr float kApiLowFreqs[] = {30.0f, 40.0f, 50.0f, 100.0f,
                                        200.0f, 300.0f, 400.0f};
inline constexpr float kApiHighFreqs[] = {200.0f, 400.0f, 600.0f, 800.0f,
                                         1500.0f, 2500.0f, 3000.0f, 5000.0f,
                                         7000.0f, 10000.0f, 12500.0f,
                                         15000.0f, 20000.0f};
// API gain switch detents; the 6 -> 9 -> 12 step is wider than the 2 dB
// steps below it, so a plain 2 dB quantiser would invent 8 and 10 dB.
inline constexpr float kApiGainDetents[] = {0.0f, 2.0f, 4.0f, 6.0f, 9.0f, 12.0f};

struct EqHwProfile {
    float maxBoostDb = 24.0f;
    float maxCutDb = 24.0f;
    float shelfMaxBoostDb = 24.0f;
    float shelfMaxCutDb = 24.0f;
    const float* gainDetents = nullptr;
    int numGainDetents = 0;
    float shelfQ = 0.707f;
    float bellQ = 0.707f;
    bool bellQFollowsUser = false;
    // Proportional Q: q = qBase + qPerGain * t^qExponent, where t maps the
    // gain from qStartGainDb to qFullGainDb. The user Q trims the result.
    float qBase = 0.0f;
    float qPerGain = 0.0f;
    float qExponent = 1.0f;
    float qStartGainDb = 0.0f;
    float qFullGainDb = 12.0f;
    float minQ = 0.05f;
    float maxQ = 40.0f;
    float cutQ = 0.707f;
    float cutQScale = 1.0f;
    bool snapFrequency = true;
    const float* lowFreqs = nullptr;
    int numLowFreqs = 0;
    const float* highFreqs = nullptr;
    int numHighFreqs = 0;
    // The 1073 high shelf is fixed at 12 kHz; 0 means the band is switched.
    float fixedHighShelfHz = 0.0f;
};

inline EqHwProfile makePultecProfile() {
    EqHwProfile p;
    p.maxBoostDb = 18.0f;
    p.maxCutDb = 18.0f;
    p.shelfMaxBoostDb = 13.5f;
    p.shelfMaxCutDb = 17.5f;
    p.shelfQ = 0.55f;
    p.bellQFollowsUser = true;
    p.minQ = 0.40f;
    p.maxQ = 3.0f;
    p.cutQ = 0.60f;
    p.lowFreqs = kPultecLowFreqs;
    p.numLowFreqs = static_cast<int>(std::size(kPultecLowFreqs));
    p.highFreqs = kPultecHighFreqs;
    p.numHighFreqs = static_cast<int>(std::size(kPultecHighFreqs));
    return p;
}

inline EqHwProfile makeNeveProfile() {
    EqHwProfile p;
    p.maxBoostDb = 18.0f;
    p.maxCutDb = 18.0f;
    p.shelfMaxBoostDb = 16.0f;
    p.shelfMaxCutDb = 16.0f;
    p.shelfQ = 0.707f;
    p.bellQ = 1.25f;
    p.cutQ = 0.707f;
    p.lowFreqs = kNeveLowFreqs;
    p.numLowFreqs = static_cast<int>(std::size(kNeveLowFreqs));
    p.highFreqs = kNeveHighFreqs;
    p.numHighFreqs = static_cast<int>(std::size(kNeveHighFreqs));
    p.fixedHighShelfHz = 12000.0f;
    return p;
}

inline EqHwProfile makeSslProfile() {
    EqHwProfile p;
    p.maxBoostDb = 18.0f;
    p.maxCutDb = 18.0f;
    p.shelfMaxBoostDb = 18.0f;
    p.shelfMaxCutDb = 18.0f;
    p.shelfQ = 0.707f;
    // Black/242 Q spans 0.5-4 over the full gain range (G: Q tracks gain).
    p.qBase = 0.50f;
    p.qPerGain = 3.5f;
    p.qStartGainDb = 0.0f;
    p.qFullGainDb = 18.0f;
    p.minQ = 0.50f;
    p.maxQ = 4.0f;
    p.cutQ = 0.707f;
    p.snapFrequency = false;
    return p;
}

inline EqHwProfile makeApiProfile() {
    EqHwProfile p;
    p.maxBoostDb = 12.0f;
    p.maxCutDb = 12.0f;
    p.shelfMaxBoostDb = 12.0f;
    p.shelfMaxCutDb = 12.0f;
    p.gainDetents = kApiGainDetents;
    p.numGainDetents = static_cast<int>(std::size(kApiGainDetents));
    p.shelfQ = 0.707f;
    // Fit to API's span note (2 dB is very wide) and the reported ~1.1 at
    // 12 dB: 0.1 at 2 dB, rising to 1.2 at 12 dB.
    p.qBase = 0.10f;
    p.qPerGain = 1.10f;
    p.qExponent = 1.5f;
    p.qStartGainDb = 2.0f;
    p.qFullGainDb = 12.0f;
    p.minQ = 0.10f;
    p.maxQ = 1.40f;
    p.cutQ = 0.707f;
    p.cutQScale = 0.80f;
    p.lowFreqs = kApiLowFreqs;
    p.numLowFreqs = static_cast<int>(std::size(kApiLowFreqs));
    p.highFreqs = kApiHighFreqs;
    p.numHighFreqs = static_cast<int>(std::size(kApiHighFreqs));
    return p;
}

inline const EqHwProfile& hardwareProfile(EqHwMode mode) {
    static const EqHwProfile kModern{};
    static const EqHwProfile kPultec = makePultecProfile();
    static const EqHwProfile kNeve = makeNeveProfile();
    static const EqHwProfile kSsl = makeSslProfile();
    static const EqHwProfile kApi = makeApiProfile();

    switch (mode) {
    case EqHwMode::Pultec: return kPultec;
    case EqHwMode::Neve1073: return kNeve;
    case EqHwMode::Ssl4000: return kSsl;
    case EqHwMode::Api550: return kApi;
    case EqHwMode::Modern:
    case EqHwMode::Count:
    default: return kModern;
    }
}

// Nearest hardware detent in log-frequency space (the knob itself is log).
inline float snapToDetents(const float* freqs, int count, float hz) {
    if (freqs == nullptr || count <= 0 || hz <= 0.0f) return hz;
    float best = freqs[0];
    float bestDistance = std::fabs(std::log(hz / best));
    for (int i = 1; i < count; ++i) {
        const float distance = std::fabs(std::log(hz / freqs[i]));
        if (distance < bestDistance) {
            bestDistance = distance;
            best = freqs[i];
        }
    }
    return best;
}

inline float snapGain(const float* detents, int count, float gainDb) {
    if (detents == nullptr || count <= 0) return gainDb;
    const float sign = gainDb < 0.0f ? -1.0f : 1.0f;
    const float magnitude = std::fabs(gainDb);
    float best = detents[0];
    float bestDistance = std::fabs(magnitude - best);
    for (int i = 1; i < count; ++i) {
        const float distance = std::fabs(magnitude - detents[i]);
        if (distance < bestDistance) {
            bestDistance = distance;
            best = detents[i];
        }
    }
    return sign * best;
}

inline bool isGainBandType(EqBandType type) {
    return type == EqBandType::Bell || type == EqBandType::LowShelf
        || type == EqBandType::HighShelf;
}

// SSL has no switched points, but each band is confined to its console range.
inline void clampSslBandRange(EqBandSettings& s) {
    float low = 200.0f;
    float high = 7000.0f;
    switch (s.type) {
    case EqBandType::LowShelf:
        low = 30.0f; high = 450.0f; break;
    case EqBandType::LowCut12:
    case EqBandType::LowCut24:
        low = 16.0f; high = 350.0f; break;
    case EqBandType::HighShelf:
        low = 1500.0f; high = 16000.0f; break;
    case EqBandType::HighCut12:
    case EqBandType::HighCut24:
        low = 3000.0f; high = 22000.0f; break;
    default: // Bell / Notch: the two mid bands together
        break;
    }
    s.freq = std::clamp(s.freq, low, high);
}

// Map a modern band onto a hardware mode. Everything here is deterministic
// and cheap; the eight-band engine calls it whenever a band is (re)set.
inline EqBandSettings applyHardware(const EqBandSettings& in, EqHwMode mode) {
    if (mode == EqHwMode::Modern) return in;
    const EqHwProfile& profile = hardwareProfile(mode);
    EqBandSettings out = in;

    if (mode == EqHwMode::Ssl4000) clampSslBandRange(out);

    if (out.type == EqBandType::HighShelf && profile.fixedHighShelfHz > 0.0f) {
        out.freq = profile.fixedHighShelfHz;
    } else if (profile.snapFrequency) {
        // Low shelves stay in the low section, high shelves in the high one;
        // bells/cuts pick the section by where the user is pointing.
        const bool lowSection =
            out.type == EqBandType::LowShelf || out.type == EqBandType::LowCut12
            || out.type == EqBandType::LowCut24
            || (!(out.type == EqBandType::HighShelf
                  || out.type == EqBandType::HighCut12
                  || out.type == EqBandType::HighCut24)
                && out.freq < 500.0f);
        if (mode == EqHwMode::Pultec && out.type == EqBandType::HighShelf) {
            // The high attenuate selector is independent: 5/10/20 kHz.
            out.freq = snapToDetents(kPultecAttenFreqs,
                                     static_cast<int>(std::size(kPultecAttenFreqs)),
                                     out.freq);
        } else {
            out.freq = lowSection
                ? snapToDetents(profile.lowFreqs, profile.numLowFreqs, out.freq)
                : snapToDetents(profile.highFreqs, profile.numHighFreqs, out.freq);
        }
    }

    // The Pultec low-cut network turns over about half an octave above the
    // boost network even though both share one selector.
    if (mode == EqHwMode::Pultec && out.type == EqBandType::LowShelf
        && out.gainDb < 0.0f) {
        out.freq *= 1.41421356f;
    }

    if (!isGainBandType(out.type)) {
        out.q = profile.cutQ;
        return out;
    }

    const bool bell = out.type == EqBandType::Bell;
    const float boostLimit = bell ? profile.maxBoostDb : profile.shelfMaxBoostDb;
    const float cutLimit = bell ? profile.maxCutDb : profile.shelfMaxCutDb;
    out.gainDb = std::clamp(out.gainDb, -cutLimit, boostLimit);
    if (profile.gainDetents != nullptr) {
        out.gainDb = snapGain(profile.gainDetents, profile.numGainDetents, out.gainDb);
    }
    if (std::fabs(out.gainDb) < 1.0e-6f) out.gainDb = 0.0f;

    if (bell) {
        if (profile.qPerGain > 0.0f) {
            const float span = std::max(0.001f, profile.qFullGainDb - profile.qStartGainDb);
            const float t = std::clamp(
                (std::fabs(out.gainDb) - profile.qStartGainDb) / span, 0.0f, 1.0f);
            // The Q knob trims the proportional law around its default; the
            // gain still dominates, as on the real unit.
            const float trim = std::clamp(in.q / 0.70710678f, 0.5f, 2.0f);
            out.q = std::clamp(
                (profile.qBase + profile.qPerGain * std::pow(t, profile.qExponent)) * trim,
                profile.minQ, profile.maxQ);
        } else if (profile.bellQFollowsUser) {
            out.q = std::clamp(in.q, profile.minQ, profile.maxQ);
        } else {
            out.q = profile.bellQ;
        }

        // Pultec bandwidth trades shape for gain: the broadest setting
        // reaches ~9 dB less than the sharpest at full boost.
        if (mode == EqHwMode::Pultec && out.gainDb > 0.0f) {
            const float norm = std::clamp(
                (out.q - profile.minQ) / (profile.maxQ - profile.minQ), 0.0f, 1.0f);
            out.gainDb *= 0.5f + 0.5f * norm;
        }
    } else {
        out.q = profile.shelfQ;
    }
    // API cut curves are a little narrower than the boost curves.
    if (out.gainDb < 0.0f) out.q *= profile.cutQScale;
    return out;
}

} // namespace vocalprep
