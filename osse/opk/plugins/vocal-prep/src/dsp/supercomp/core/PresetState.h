#pragma once

#include "../dynamics/CompressorTypes.h"

#include <cstdint>
#include <cstdio>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>

namespace supercomp::dsp {

// Deterministic preset/state serialization for DSP parity.
// Format: line-based `key=value`, stable key ordering on write, tolerant read.
// Intended for host/plugin state chunk round-trips; no allocation in audio path.
struct PresetState {
    static constexpr int kVersion = 1;

    static std::string serialize(const ModelParams& p) {
        std::ostringstream os;
        os.setf(std::ios::fixed); os.precision(9);
        os << "version=" << kVersion << '\n';
        os << "model=" << toString(p.model) << '\n';
        os << "inputGainDb=" << p.inputGainDb << '\n';
        os << "thresholdDb=" << p.thresholdDb << '\n';
        os << "ratio=" << p.ratio << '\n';
        os << "attackMs=" << p.attackMs << '\n';
        os << "releaseMs=" << p.releaseMs << '\n';
        os << "kneeDb=" << p.kneeDb << '\n';
        os << "outputGainDb=" << p.outputGainDb << '\n';
        os << "saturationPct=" << p.saturationPct << '\n';
        os << "saturationMode=" << static_cast<int>(p.saturationMode) << '\n';
        os << "saturationBiasPct=" << p.saturationBiasPct << '\n';
        os << "saturationEnabled=" << (p.saturationEnabled ? 1 : 0) << '\n';
        os << "oversampling=" << static_cast<int>(p.oversampling) << '\n';
        os << "quality=" << static_cast<int>(p.quality) << '\n';
        os << "mixPct=" << p.mixPct << '\n';
        os << "autoGain=" << (p.autoGain ? 1 : 0) << '\n';
        os << "bypass=" << (p.bypass ? 1 : 0) << '\n';
        os << "modeSwitch=" << p.modeSwitch << '\n';
        os << "secondarySwitch=" << p.secondarySwitch << '\n';
        os << "sc.enabled=" << (p.sidechain.enabled ? 1 : 0) << '\n';
        os << "sc.listen=" << (p.sidechain.listen ? 1 : 0) << '\n';
        os << "sc.source=" << static_cast<int>(p.sidechain.source) << '\n';
        os << "sc.detectorMode=" << static_cast<int>(p.sidechain.detectorMode) << '\n';
        os << "sc.hpfHz=" << p.sidechain.hpfHz << '\n';
        os << "sc.hpfSlope=" << static_cast<int>(p.sidechain.hpfSlope) << '\n';
        os << "sc.lpfHz=" << p.sidechain.lpfHz << '\n';
        os << "sc.bellHz=" << p.sidechain.bellHz << '\n';
        os << "sc.bellDb=" << p.sidechain.bellDb << '\n';
        os << "sc.bellQ=" << p.sidechain.bellQ << '\n';
        os << "sc.stereoLinkPct=" << p.sidechain.stereoLinkPct << '\n';
        os << "sc.msBalancePct=" << p.sidechain.msBalancePct << '\n';
        os << "sc.lookaheadMs=" << p.sidechain.lookaheadMs << '\n';
        return os.str();
    }

    static bool deserialize(std::string_view text, ModelParams& out) {
        std::unordered_map<std::string, std::string> kv;
        size_t start = 0;
        while (start < text.size()) {
            size_t end = text.find('\n', start);
            if (end == std::string_view::npos) end = text.size();
            std::string_view line = text.substr(start, end - start);
            if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
            const size_t eq = line.find('=');
            if (eq != std::string_view::npos) {
                kv[std::string(line.substr(0, eq))] = std::string(line.substr(eq + 1));
            }
            start = end + 1;
        }

        auto getS = [&](const char* k, std::string_view def = {}) -> std::string {
            auto it = kv.find(k);
            return it == kv.end() ? std::string(def) : it->second;
        };
        auto getF = [&](const char* k, float def) -> float {
            auto it = kv.find(k); if (it == kv.end()) return def;
            try { return std::stof(it->second); } catch (...) { return def; }
        };
        auto getI = [&](const char* k, int def) -> int {
            auto it = kv.find(k); if (it == kv.end()) return def;
            try { return std::stoi(it->second); } catch (...) { return def; }
        };
        auto getB = [&](const char* k, bool def) -> bool { return getI(k, def ? 1 : 0) != 0; };

        if (auto mid = modelIdFromString(getS("model", toString(out.model)))) out.model = *mid;
        out.inputGainDb = getF("inputGainDb", out.inputGainDb);
        out.thresholdDb = getF("thresholdDb", out.thresholdDb);
        out.ratio = getF("ratio", out.ratio);
        out.attackMs = getF("attackMs", out.attackMs);
        out.releaseMs = getF("releaseMs", out.releaseMs);
        out.kneeDb = getF("kneeDb", out.kneeDb);
        out.outputGainDb = getF("outputGainDb", out.outputGainDb);
        out.saturationPct = getF("saturationPct", out.saturationPct);
        out.saturationMode = static_cast<SaturationMode>(getI("saturationMode", static_cast<int>(out.saturationMode)));
        out.saturationBiasPct = getF("saturationBiasPct", out.saturationBiasPct);
        out.saturationEnabled = getB("saturationEnabled", out.saturationEnabled);
        out.oversampling = static_cast<OversamplingMode>(getI("oversampling", static_cast<int>(out.oversampling)));
        out.quality = static_cast<QualityMode>(getI("quality", static_cast<int>(out.quality)));
        out.mixPct = getF("mixPct", out.mixPct);
        out.autoGain = getB("autoGain", out.autoGain);
        out.bypass = getB("bypass", out.bypass);
        out.modeSwitch = getS("modeSwitch", out.modeSwitch);
        out.secondarySwitch = getS("secondarySwitch", out.secondarySwitch);
        out.sidechain.enabled = getB("sc.enabled", out.sidechain.enabled);
        out.sidechain.listen = getB("sc.listen", out.sidechain.listen);
        out.sidechain.source = static_cast<ScSource>(getI("sc.source", static_cast<int>(out.sidechain.source)));
        out.sidechain.detectorMode = static_cast<ScDetectorMode>(getI("sc.detectorMode", static_cast<int>(out.sidechain.detectorMode)));
        out.sidechain.hpfHz = getF("sc.hpfHz", out.sidechain.hpfHz);
        out.sidechain.hpfSlope = static_cast<ScHpfSlope>(getI("sc.hpfSlope", static_cast<int>(out.sidechain.hpfSlope)));
        out.sidechain.lpfHz = getF("sc.lpfHz", out.sidechain.lpfHz);
        out.sidechain.bellHz = getF("sc.bellHz", out.sidechain.bellHz);
        out.sidechain.bellDb = getF("sc.bellDb", out.sidechain.bellDb);
        out.sidechain.bellQ = getF("sc.bellQ", out.sidechain.bellQ);
        out.sidechain.stereoLinkPct = getF("sc.stereoLinkPct", out.sidechain.stereoLinkPct);
        out.sidechain.msBalancePct = getF("sc.msBalancePct", out.sidechain.msBalancePct);
        out.sidechain.lookaheadMs = getF("sc.lookaheadMs", out.sidechain.lookaheadMs);
        return true;
    }
};

} // namespace supercomp::dsp