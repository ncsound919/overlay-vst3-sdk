#pragma once

// Drawable modulation curve (ShaperBox-style), framework-free port of
// shared/fx/Curve.h.
//
// A curve is a sorted list of points on a cyclic [0,1) phase domain. The
// segment LEAVING a point is shaped by that point's weight:
//   hard   - linear (tight angle, can click on purpose)
//   medium - smoothstep (rounded corner)
//   soft   - cosine ease (smooth sweep)
// The last point connects back to the first across the phase wrap.
//
// Thread contract: edits happen on the message thread only. The audio thread
// reads a Curve handed off through CurveHandoff (atomic pointer swap).
// evaluate() is allocation-free and lock-free.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace overlay::modulator::dsp {

class Curve {
  public:
    enum class Weight : std::uint8_t { hard = 0, medium = 1, soft = 2 };

    struct Point {
        float x = 0.0f;
        float y = 0.0f;
        Weight w = Weight::hard;
    };

    static constexpr std::size_t kCapacity = 128;
    static constexpr int kLutSize = 2048; // power of two, wraps

    Curve() {
        points_[0] = {0.0f, 0.5f, Weight::hard};
        points_[1] = {1.0f, 0.5f, Weight::hard};
        count_ = 2;
        rebuildLut();
    }

    // Evaluation (audio thread safe). Phase wraps to [0,1).
    float evaluate(float phase) const noexcept {
        float wrapped = phase - std::floor(phase);
        return evaluateDirect(wrapped);
    }

    float evaluateFast(float phase) const noexcept {
        const float pos = (phase - std::floor(phase)) * static_cast<float>(kLutSize);
        int i0 = static_cast<int>(pos);
        if (i0 >= kLutSize) i0 = kLutSize - 1;
        const float f = pos - static_cast<float>(i0);
        const int i1 = (i0 + 1) & (kLutSize - 1);
        return lut_[static_cast<std::size_t>(i0)] +
               f * (lut_[static_cast<std::size_t>(i1)] - lut_[static_cast<std::size_t>(i0)]);
    }

    // Edits (message thread only).
    bool addPoint(float x, float y, Weight w = Weight::hard) {
        if (count_ >= kCapacity) return false;
        x = clamp01(x);
        y = clamp01(y);
        std::size_t i = 0;
        while (i < count_ && points_[i].x < x) ++i;
        if (i < count_ && points_[i].x == x) {
            points_[i].y = y;
            points_[i].w = w;
        } else {
            for (std::size_t k = count_; k > i; --k) points_[k] = points_[k - 1];
            points_[i] = {x, y, w};
            ++count_;
        }
        rebuildLut();
        return true;
    }

    bool removePoint(std::size_t index) {
        if (count_ <= 2 || index >= count_) return false;
        for (std::size_t k = index; k + 1 < count_; ++k) points_[k] = points_[k + 1];
        --count_;
        rebuildLut();
        return true;
    }

    void movePoint(std::size_t index, float x, float y) {
        if (index >= count_) return;
        points_[index].x = clamp01(x);
        points_[index].y = clamp01(y);
        sortPoints();
        rebuildLut();
    }

    void setWeight(std::size_t index, Weight w) {
        if (index >= count_) return;
        points_[index].w = w;
        rebuildLut();
    }

    void flipH() {
        for (std::size_t i = 0; i < count_; ++i) points_[i].x = 1.0f - points_[i].x;
        sortPoints();
        rebuildLut();
    }

    void flipV() {
        for (std::size_t i = 0; i < count_; ++i) points_[i].y = 1.0f - points_[i].y;
        rebuildLut();
    }

    void repeat(int times) {
        if (times <= 1 || count_ == 0) return;
        times = std::min(times, static_cast<int>(kCapacity / count_));
        if (times <= 1) return;

        std::array<Point, kCapacity> tmp{};
        std::size_t out = 0;
        const float inv = 1.0f / static_cast<float>(times);
        for (int k = 0; k < times; ++k) {
            for (std::size_t i = 0; i < count_; ++i) {
                tmp[out++] = {points_[i].x * inv + static_cast<float>(k) * inv, points_[i].y,
                              points_[i].w};
            }
        }
        for (std::size_t i = 0; i < out; ++i) points_[i] = tmp[i];
        count_ = out;
        rebuildLut();
    }

    void nudge(float amount) {
        for (std::size_t i = 0; i < count_; ++i) {
            points_[i].x = points_[i].x + amount;
            points_[i].x -= std::floor(points_[i].x);
        }
        sortPoints();
        rebuildLut();
    }

    // Versioned serialization. Malformed input returns defaultCurve(), never
    // throws, never returns a curve below the 2-point minimum.
    std::string serialize() const {
        std::string text = "CV1|" + std::to_string(count_);
        for (std::size_t i = 0; i < count_; ++i) {
            text += "|" + fmt(points_[i].x) + "," + fmt(points_[i].y) + "," +
                    std::to_string(static_cast<int>(points_[i].w));
        }
        return text;
    }

    static Curve deserialize(const std::string& text) {
        const std::vector<std::string> parts = split(text, '|');
        if (parts.size() < 2 || parts[0] != "CV1") return defaultCurve();

        const int n = std::atoi(parts[1].c_str());
        if (n < 2 || n > static_cast<int>(kCapacity)) return defaultCurve();
        if (static_cast<int>(parts.size()) < 2 + n) return defaultCurve();

        Curve curve;
        std::size_t out = 0;
        for (int i = 0; i < n; ++i) {
            const std::vector<std::string> values = split(parts[static_cast<std::size_t>(2 + i)], ',');
            if (values.size() != 3) return defaultCurve();

            const float x = std::strtof(values[0].c_str(), nullptr);
            const float y = std::strtof(values[1].c_str(), nullptr);
            const int w = std::atoi(values[2].c_str());

            if (!std::isfinite(x) || !std::isfinite(y)) return defaultCurve();
            if (w < 0 || w > 2) return defaultCurve();

            curve.points_[out++] = {clamp01(x), clamp01(y), static_cast<Weight>(w)};
        }

        curve.count_ = out;
        curve.sortPoints();
        curve.rebuildLut();
        return curve;
    }

    static Curve defaultCurve() { return Curve(); }

    std::size_t size() const noexcept { return count_; }
    const Point& point(std::size_t index) const noexcept { return points_[index]; }
    std::uint32_t version() const noexcept { return version_; }

  private:
    static float clamp01(float value) noexcept {
        return value < 0.0f ? 0.0f : (value > 1.0f ? 1.0f : value);
    }

    static std::vector<std::string> split(const std::string& text, char separator) {
        std::vector<std::string> parts;
        std::string current;
        for (const char c : text) {
            if (c == separator) {
                parts.push_back(current);
                current.clear();
            } else {
                current += c;
            }
        }
        parts.push_back(current);
        return parts;
    }

    static std::string fmt(float value) {
        char buffer[32];
        std::snprintf(buffer, sizeof(buffer), "%.7g", static_cast<double>(value));
        return buffer;
    }

    static float interp(float y0, float y1, float t, Weight w) noexcept {
        switch (w) {
            case Weight::medium:
                t = t * t * (3.0f - 2.0f * t);
                break;
            case Weight::soft:
                t = 0.5f * (1.0f - std::cos(3.14159265358979323846f * t));
                break;
            case Weight::hard:
            default:
                break;
        }
        return y0 + t * (y1 - y0);
    }

    float evaluateDirect(float phase) const noexcept {
        const int n = static_cast<int>(count_);
        if (n < 2) return 0.5f;

        if (phase < points_[0].x || phase >= points_[static_cast<std::size_t>(n - 1)].x) {
            const float xa = points_[static_cast<std::size_t>(n - 1)].x;
            const float xb = points_[0].x + 1.0f;
            const float ph = phase < xa ? phase + 1.0f : phase;
            const float t = (xb > xa) ? (ph - xa) / (xb - xa) : 0.0f;
            return interp(points_[static_cast<std::size_t>(n - 1)].y, points_[0].y, t,
                          points_[static_cast<std::size_t>(n - 1)].w);
        }

        int i = 0;
        while (points_[static_cast<std::size_t>(i) + 1].x <= phase) ++i;

        const float xa = points_[static_cast<std::size_t>(i)].x;
        const float xb = points_[static_cast<std::size_t>(i) + 1].x;
        const float t = (xb > xa) ? (phase - xa) / (xb - xa) : 0.0f;
        return interp(points_[static_cast<std::size_t>(i)].y,
                      points_[static_cast<std::size_t>(i) + 1].y, t,
                      points_[static_cast<std::size_t>(i)].w);
    }

    void sortPoints() {
        for (std::size_t i = 1; i < count_; ++i) {
            const Point key = points_[i];
            std::size_t j = i;
            while (j > 0 && points_[j - 1].x > key.x) {
                points_[j] = points_[j - 1];
                --j;
            }
            points_[j] = key;
        }
    }

    void rebuildLut() {
        for (int i = 0; i < kLutSize; ++i) {
            lut_[static_cast<std::size_t>(i)] =
                evaluateDirect(static_cast<float>(i) / static_cast<float>(kLutSize));
        }
        ++version_;
    }

    std::array<Point, kCapacity> points_{};
    std::size_t count_ = 2;
    std::array<float, kLutSize> lut_{};
    std::uint32_t version_ = 0;
};

// Lock-free hand-off of an edited curve from the message thread to the audio
// thread. The audio thread never allocates or frees: the curve it replaces is
// parked in `retired` and freed by the message thread on its next publish().
class CurveHandoff {
  public:
    CurveHandoff() : active_(new Curve()) {}
    ~CurveHandoff() {
        delete active_;
        delete pending_.exchange(nullptr);
        delete retired_.exchange(nullptr);
    }

    // Message thread.
    void publish(const Curve& curve) {
        reclaim();
        delete pending_.exchange(new Curve(curve));
    }

    void reclaim() { delete retired_.exchange(nullptr); }

    // Audio thread: the current curve (switches to a published one when the
    // previous hand-off has been reclaimed).
    const Curve& acquire() noexcept {
        if (retired_.load() == nullptr) {
            if (Curve* next = pending_.exchange(nullptr)) {
                retired_.store(active_);
                active_ = next;
            }
        }
        return *active_;
    }

  private:
    Curve* active_;
    std::atomic<Curve*> pending_{nullptr};
    std::atomic<Curve*> retired_{nullptr};
};

} // namespace overlay::modulator::dsp
