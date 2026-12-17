#include "CalibrationSchema.h"

#include <algorithm>
#include <cmath>
#include <sstream>

namespace supercomp::dsp {

const std::array<CalibrationKey, 86>& CalibrationSchema::keys() noexcept {
    static const std::array<CalibrationKey, 86> k = {{
        // FET VVR
        {"gainElement", "fet.r0",    200000.0f,  100.0f, 1.0e6f, "ohm",   "Quiescent Rds at vc=0 (near-unity at rest)"},
        {"gainElement", "fet.rIn",   10000.0f,   100.0f, 1.0e6f, "ohm",   "Input/feed resistor"},
        {"gainElement", "fet.vpEff", 1.0f,       0.1f,   10.0f,  "",      "Effective pinch-off/control scale"},
        {"gainElement", "fet.alpha", 12.0f,      0.1f,   30.0f,  "",      "Rds curve exponent"},
        {"gainElement", "fet.d2",    0.08f,      0.0f,   2.0f,   "",      "Signal-dependent Rds modulation"},
        {"gainElement", "fet.bias",  0.0f,      -1.0f,   1.0f,   "",      "Control bias offset (all-buttons hook)"},
        {"gainElement", "fet.grSpanDb", 30.0f,  6.0f,    60.0f,  "dB",    "GR dB mapped to full FET control span (model-fit)"},
        {"gainElement", "fet.ratioExp", 0.0f,   0.0f,    2.0f,   "",      "Ratio-dependent control scale exponent: controlScale = (ratio/4)^exp"},
        {"gainElement", "fet.ratioDrive", 1.0f, 0.1f,   50.0f,   "",      "Ratio-law drive: controlScale = ratioDrive*(ratio/4)^ratioExp (servo)"},
        {"gainElement", "fet.servo",  0.0f,     0.0f,    1.0f,   "",      "0=legacy GR->vc mapping, 1=servo FET gain to the target GR"},
        {"gainElement", "fet.hdMemMs",  0.03f,  0.001f,  5.0f,   "ms",    "HD gate-junction control memory"},
        {"gainElement", "fet.hdD3",     0.35f,  0.0f,    5.0f,   "",      "HD asymmetric channel modulation"},
        {"gainElement", "fet.hdCubic",  0.10f,  0.0f,    1.0f,   "",      "HD class-A cubic softness"},
        // Opto LDR
        {"gainElement", "opto.rDark",     1.0e6f, 1000.0f, 1.0e7f, "ohm", "LDR dark resistance"},
        {"gainElement", "opto.rMin",      200.0f, 10.0f,   50000.0f,"ohm", "LDR bright resistance"},
        {"gainElement", "opto.rSeries",   10000.0f,100.0f,  1.0e6f, "ohm", "Series resistance"},
        {"gainElement", "opto.alpha",     1.0f,   0.01f,   20.0f,  "",    "EL->LDR sensitivity"},
        {"gainElement", "opto.gamma",     0.7f,   0.1f,    4.0f,   "",    "EL->LDR curve exponent"},
        {"gainElement", "opto.tauPanelMs",5.0f,   0.1f,    200.0f, "ms",  "EL panel response"},
        {"gainElement", "opto.tauFastMs", 60.0f,  1.0f,    5000.0f,"ms",  "Fast recovery"},
        {"gainElement", "opto.tauSlowMs", 2000.0f,10.0f,   60000.0f,"ms", "Slow recovery base"},
        {"gainElement", "opto.kMem",      0.5f,   0.0f,    10.0f,  "",    "Memory/program dependency"},
        {"gainElement", "opto.wFast",     0.6f,   0.0f,    1.0f,   "",    "Fast/slow blend"},
        {"gainElement", "opto.drive",     1.0f,   0.01f,   20.0f,  "",    "Sidechain drive into panel"},
        {"gainElement", "opto.hdBlend",    0.15f,  0.0f,    1.0f,   "",    "HD fast-carrier blend"},
        {"gainElement", "opto.hdTauFastMs",5.0f,   0.5f,    100.0f, "ms",  "HD fast-carrier response"},
        // Vari-mu
        {"gainElement", "varimu.gain0",    1.0f, 0.1f, 4.0f, "", "Nominal gain at low bias"},
        {"gainElement", "varimu.minGmNorm",0.05f,0.001f,1.0f,"", "Minimum normalized gm"},
        {"gainElement", "varimu.curveKnee",1.5f, 0.1f, 10.0f,"", "Bias curve knee/shape"},
        {"gainElement", "varimu.curveMid", 0.5f, 0.0f, 2.0f, "", "Bias midpoint"},
        {"gainElement", "varimu.drive",    1.0f, 0.01f,10.0f,"", "Control drive scaling"},
        {"gainElement", "varimu.evenHarm", 0.02f,0.0f, 0.5f, "", "Even harmonic stage coloration"},
        {"gainElement", "varimu.oddHarm",  0.01f,0.0f, 0.5f, "", "Odd harmonic stage coloration"},
        // VCA
        {"gainElement", "vca.lawKnee", 0.0f, 0.0f, 1.0f, "", "VCA law bend (0=linear)"},
        {"gainElement", "vca.drive",   0.0f, 0.0f, 1.0f, "", "Optional VCA saturation drive"},
        {"gainElement", "vca.asym",    0.0f, 0.0f, 0.2f, "", "VCA second-harmonic asymmetry (DC-blocked)"},
        {"gainElement", "dbx.vcaLaw",  0.12f, 0.0f, 1.0f, "", "dbx 160 Blackmer VCA law bend"},
        // Diode bridge
        {"gainElement", "diode.rd0",    26.0f,   1.0f,  200.0f, "ohm*mA-ref", "Diode reference resistance scale"},
        {"gainElement", "diode.nVt",    0.026f,  0.001f,0.2f,   "V",     "Thermal voltage factor"},
        {"gainElement", "diode.rSeries",1000.0f, 10.0f, 100000.0f,"ohm", "Series resistance"},
        {"gainElement", "diode.iMin",   1.0e-5f, 1.0e-7f,1.0e-2f,"A",    "Minimum control current"},
        {"gainElement", "diode.nl",     0.02f,   0.0f,  1.0f,   "",      "Signal-dependent resistance modulation"},
        {"gainElement", "diode.balance",0.0f,   -1.0f,  1.0f,   "",      "Bridge asymmetry/even harmonic"},
        {"gainElement", "diode.hdIcMs", 0.05f,  0.001f, 10.0f,  "ms",    "HD diode junction memory"},
        {"gainElement", "diode.hdCubic",2.0f,  -20.0f,  20.0f,  "",      "HD signal-dependent bridge nonlinearity"},
        // Transformer/saturator color
        {"color", "xfmr.drive",          1.0f, 0.1f, 20.0f, "", "Saturation drive"},
        {"color", "xfmr.even",           0.05f,0.0f, 1.0f,  "", "Even harmonic amount"},
        {"color", "xfmr.odd",            0.10f,0.0f, 1.0f,  "", "Odd harmonic amount"},
        {"color", "xfmr.lfMemory",       0.02f,0.0f, 1.0f,  "", "Transformer LF memory/bias drift"},
        {"color", "xfmr.hfTiltDbPerOct", 0.0f,-6.0f, 6.0f,  "dB/oct", "Transformer HF tilt"},
        {"color", "xfmr.outputTrim",     1.0f, 0.1f, 4.0f,  "", "Transformer/output trim"},
        // Model-specific detector/timing tuning (reference-capture defaults; hardware calibration can supersede)
        {"detector", "thresholdOffsetDb", 0.0f,  -24.0f, 24.0f,  "dB", "Calibration threshold offset (model-side)"},
        {"detector", "kneeOffsetDb",      0.0f,  -12.0f, 24.0f,  "dB", "Calibration knee offset (model-side)"},
        {"detector", "autoReleaseFastMs", 100.0f, 10.0f,  2000.0f, "ms", "SSL auto-release fast stage"},
        {"detector", "autoReleaseSlowMs", 1200.0f,50.0f, 10000.0f,"ms", "SSL auto-release slow stage"},
        {"detector", "autoReleaseSlowAttackMs", 400.0f, 10.0f, 5000.0f, "ms", "SSL auto-release slow-capacitor attack"},
        {"detector", "autoReleaseFastLeak", 4.0f, 0.0f, 12.0f, "", "SSL auto-release fast-path low-program leak scale"},
        {"detector", "rmsWindowMs",       10.0f,  1.0f,  200.0f,  "ms", "RMS detector window (dbx160/API)"},
        {"detector", "overEasyWidthDb",   8.0f,   0.0f,  24.0f,   "dB", "dbx160 OverEasy knee width"},
        {"detector", "dbxProgRel",        0.8f,   0.0f,  1.0f,    "",   "dbx160 program-dependent release depth"},
        {"detector", "thrustNorm",        0.0f,   0.0f,  2.0f,    "",   "API Thrust norm amount"},
        {"detector", "thrustMed",         0.5f,   0.0f,  2.0f,    "",   "API Thrust med amount"},
        {"detector", "thrustLoud",        1.0f,   0.0f,  2.0f,    "",   "API Thrust loud amount"},
        {"detector", "recoveryA1FastMs",  100.0f, 10.0f, 2000.0f, "ms", "Neve 33609 A1 fast recovery"},
        {"detector", "recoveryA1SlowMs",  2000.0f,50.0f, 20000.0f,"ms", "Neve 33609 A1 sustained recovery"},
        {"detector", "recoveryA2FastMs",  50.0f,  10.0f, 2000.0f, "ms", "Neve 33609 A2 fast recovery"},
        {"detector", "recoveryA2SlowMs",  5000.0f,50.0f, 30000.0f,"ms", "Neve 33609 A2 sustained recovery"},
        {"detector", "neveLimThreshOffDb",12.0f,  0.0f,  30.0f,   "dB", "Neve COMP+LIM threshold offset above comp"},
        {"detector", "fairchildTc1AtkMs", 0.2f,   0.05f, 50.0f,   "ms", "Fairchild TC1 attack"},
        {"detector", "fairchildTc1RelMs", 300.0f, 10.0f, 30000.0f,"ms", "Fairchild TC1 release"},
        {"detector", "fairchildTc2AtkMs", 0.2f,   0.05f, 50.0f,   "ms", "Fairchild TC2 attack"},
        {"detector", "fairchildTc2RelMs", 800.0f, 10.0f, 30000.0f,"ms", "Fairchild TC2 release"},
        {"detector", "fairchildTc3AtkMs", 0.4f,   0.05f, 50.0f,   "ms", "Fairchild TC3 attack"},
        {"detector", "fairchildTc3RelMs", 2000.0f,10.0f, 30000.0f,"ms", "Fairchild TC3 release"},
        {"detector", "fairchildTc4AtkMs", 0.8f,   0.05f, 50.0f,   "ms", "Fairchild TC4 attack"},
        {"detector", "fairchildTc4RelMs", 5000.0f,10.0f, 30000.0f,"ms", "Fairchild TC4 release"},
        {"detector", "fairchildTc5AtkMs", 0.2f,   0.05f, 50.0f,   "ms", "Fairchild TC5 attack"},
        {"detector", "fairchildTc5RelMs", 2000.0f,10.0f, 30000.0f,"ms", "Fairchild TC5 release"},
        {"detector", "fairchildTc6AtkMs", 0.2f,   0.05f, 50.0f,   "ms", "Fairchild TC6 attack"},
        {"detector", "fairchildTc6RelMs", 10000.0f,10.0f,60000.0f,"ms", "Fairchild TC6 release"},
        {"detector", "manleyHpScHz",      100.0f, 20.0f, 500.0f,  "Hz", "Manley HP SC reference frequency"},
        {"detector", "r37HfEmph",         0.0f,   0.0f,  1.0f,    "",   "LA-2A R37 HF emphasis amount"},
        {"detector", "cl1bFixedAtkMs",     1.0f,   0.1f,  100.0f,  "ms", "CL1B Fixed timing attack"},
        {"detector", "cl1bFixedRelMs",     50.0f,  10.0f, 5000.0f, "ms", "CL1B Fixed timing release"},
        {"detector", "cl1bFixManManualWt", 0.5f,   0.0f,  1.0f,    "",   "CL1B Fix-Man manual timing weight"},
        {"detector", "cl1bFixManFixedWt",  0.5f,   0.0f,  1.0f,    "",   "CL1B Fix-Man fixed timing weight"},
    }};
    return k;
}

static std::unordered_map<std::string, float>* mapFor(CalibrationProfile& profile, std::string_view map) {
    if (map == "gainElement") return &profile.gainElement;
    if (map == "detector") return &profile.detector;
    if (map == "color") return &profile.color;
    if (map == "hiddenTrims") return &profile.hiddenTrims;
    return nullptr;
}

static const std::unordered_map<std::string, float>* mapForConst(const CalibrationProfile& profile, std::string_view map) {
    if (map == "gainElement") return &profile.gainElement;
    if (map == "detector") return &profile.detector;
    if (map == "color") return &profile.color;
    if (map == "hiddenTrims") return &profile.hiddenTrims;
    return nullptr;
}

void CalibrationSchema::applyDefaults(CalibrationProfile& profile) {
    for (const auto& k : keys()) {
        auto* m = mapFor(profile, k.map);
        if (!m) continue;
        const std::string key(k.key);
        if (m->find(key) == m->end()) (*m)[key] = k.defaultValue;
    }
}

int CalibrationSchema::clampToSchema(CalibrationProfile& profile) {
    int fixed = 0;
    for (const auto& k : keys()) {
        auto* m = mapFor(profile, k.map);
        if (!m) continue;
        const std::string key(k.key);
        auto it = m->find(key);
        if (it == m->end()) continue;
        float v = it->second;
        if (!std::isfinite(v)) { v = k.defaultValue; }
        const float clamped = std::clamp(v, k.minValue, k.maxValue);
        if (clamped != it->second) { it->second = clamped; ++fixed; }
    }
    return fixed;
}

bool CalibrationSchema::validate(const CalibrationProfile& profile, std::string& outError) {
    std::ostringstream err;
    bool ok = true;
    if (profile.profileVersion < 1) { err << "profileVersion must be >= 1; "; ok = false; }
    if (profile.revision.empty()) { err << "revision must not be empty; "; ok = false; }
    // modelId is enum; always valid in-range by type, but check Count.
    if (profile.modelId == ModelId::Count) { err << "modelId must not be Count; "; ok = false; }

    for (const auto& k : keys()) {
        const auto* m = mapForConst(profile, k.map);
        if (!m) continue;
        const std::string key(k.key);
        auto it = m->find(key);
        if (it == m->end()) continue;
        if (!std::isfinite(it->second)) {
            err << k.map << "." << k.key << " not finite; ";
            ok = false;
        } else if (it->second < k.minValue || it->second > k.maxValue) {
            err << k.map << "." << k.key << " out of range [" << k.minValue << "," << k.maxValue << "]; ";
            ok = false;
        }
    }
    outError = err.str();
    return ok;
}

float CalibrationSchema::defaultFor(std::string_view map, std::string_view key, float fallback) noexcept {
    for (const auto& k : keys()) {
        if (k.map == map && k.key == key) return k.defaultValue;
    }
    return fallback;
}

} // namespace supercomp::dsp



