#include "smokin/harmony/blend.hpp"

#include <algorithm>
#include <numeric>
#include <utility>
#include <vector>

namespace smokin::harmony {

auto Blend::empty() const noexcept -> bool {
    return std::all_of(weights.begin(), weights.end(), [](double w) { return w <= 0.0; });
}

auto Blend::normalized() const noexcept -> std::array<double, strainCount> {
    std::array<double, strainCount> out{};
    const auto total = std::accumulate(weights.begin(), weights.end(), 0.0);
    if (total <= 0.0) {
        out[static_cast<std::size_t>(Strain::trap)] = 1.0;
        return out;
    }
    for (std::size_t i = 0; i < out.size(); ++i) {
        out[i] = weights[i] / total;
    }
    return out;
}

auto Blend::dominant() const noexcept -> Strain {
    const auto norm = normalized();
    std::size_t best = 0;
    for (std::size_t i = 1; i < norm.size(); ++i) {
        if (norm[i] > norm[best]) {
            best = i;
        }
    }
    return static_cast<Strain>(best);
}

auto Blend::label() const -> std::string {
    const auto norm = normalized();
    std::vector<std::pair<double, Strain>> ranked;
    ranked.reserve(strainCount);
    for (int i = 0; i < strainCount; ++i) {
        if (norm[static_cast<std::size_t>(i)] > 0.02) {
            ranked.emplace_back(norm[static_cast<std::size_t>(i)], static_cast<Strain>(i));
        }
    }
    std::sort(ranked.begin(), ranked.end(), [](const auto &a, const auto &b) { return a.first > b.first; });
    if (ranked.empty()) {
        return std::string(strainName(Strain::trap));
    }
    if (ranked.size() == 1) {
        return std::string(strainName(ranked.front().second));
    }
    return std::string(strainName(ranked[0].second)) + " x " +
           std::string(strainName(ranked[1].second));
}

auto single(Strain strain) noexcept -> Blend {
    Blend blend;
    blend.weights[static_cast<std::size_t>(strain)] = 1.0;
    return blend;
}

auto mix(Strain a, Strain b, double weightA) noexcept -> Blend {
    weightA = std::clamp(weightA, 0.0, 1.0);
    Blend blend;
    blend.weights[static_cast<std::size_t>(a)] += weightA;
    blend.weights[static_cast<std::size_t>(b)] += 1.0 - weightA;
    return blend;
}

auto blendProfiles(const Blend &blend) noexcept -> BlendedProfile {
    const auto norm = blend.normalized();
    BlendedProfile out;
    out.dominant = blend.dominant();

    for (std::size_t row = 0; row < 7; ++row) {
        for (std::size_t col = 0; col < 7; ++col) {
            out.transitions[row][col] = 0.0;
            for (int i = 0; i < strainCount; ++i) {
                out.transitions[row][col] +=
                    norm[static_cast<std::size_t>(i)] *
                    strainProfile(static_cast<Strain>(i)).transitions[row][col];
            }
        }
    }

    for (std::size_t d = 0; d < 7; ++d) {
        out.opening[d] = 0.0;
        out.cadence[d] = 0.0;
        for (int i = 0; i < strainCount; ++i) {
            const auto &p = strainProfile(static_cast<Strain>(i));
            out.opening[d] += norm[static_cast<std::size_t>(i)] * p.opening[d];
            out.cadence[d] += norm[static_cast<std::size_t>(i)] * p.cadence[d];
        }
    }

    double swing = 0.0;
    double sync = 0.0;
    double density = 0.0;
    double laidBack = 0.0;
    double humanize = 0.0;
    for (int i = 0; i < strainCount; ++i) {
        const auto w = norm[static_cast<std::size_t>(i)];
        const auto &p = strainProfile(static_cast<Strain>(i));
        out.extension += w * (p.extension - 0.5);
        out.upperStack += w * (p.upperStack - 0.3);
        out.borrowed += w * (p.borrowed - 0.1);
        out.sus += w * (p.sus - 0.12);
        out.altered += w * (p.altered - 0.12);
        swing += w * p.groove.swing;
        sync += w * p.groove.syncopation;
        density += w * p.groove.density;
        laidBack += w * p.groove.laidBack;
        humanize += w * p.groove.humanize;

        out.tricks.secondaryDominant += w * p.tricks.secondaryDominant;
        out.tricks.tritoneSub += w * p.tricks.tritoneSub;
        out.tricks.chromaticMediant += w * p.tricks.chromaticMediant;
        out.tricks.passingDiminished += w * p.tricks.passingDiminished;
        out.tricks.backdoor += w * p.tricks.backdoor;
        out.tricks.minorPlagal += w * p.tricks.minorPlagal;
        out.tricks.muMajor += w * p.tricks.muMajor;
        out.tricks.slashBass += w * p.tricks.slashBass;
        out.tricks.planing += w * p.tricks.planing;
        out.tricks.vamp += w * p.tricks.vamp;
    }
    out.groove = Groove{swing, sync, density, laidBack, humanize};
    out.bass = strainProfile(out.dominant).bass;
    out.accent = strainProfile(out.dominant).accent;
    out.voicing = strainProfile(out.dominant).voicing;
    return out;
}

} // namespace smokin::harmony
