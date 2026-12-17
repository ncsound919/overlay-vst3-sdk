// GestureProcessor.h - spring/mass/damper "inertia" model for the pitch dial, plus a
// transport-lockable LFO. Both are per-sample, allocation-free, and deterministic.
#pragma once
#include <algorithm>
#include <cmath>

namespace pitcho {

class SpringMassDamper {
public:
    void prepare(double sampleRate) { dt_ = 1.0 / sampleRate; reset(0.f); setNormalized(0.6f, 0.3f, 0.7f); }
    void reset(float x) { x_ = x; v_ = 0.0; }

    // Physical units: x'' = (-k (x - target) - c x') / m
    void setPhysical(float mass, float stiffness, float damping)
    {
        m_ = std::max(1e-3, (double) mass); k_ = std::max(0.0, (double) stiffness); c_ = std::max(0.0, (double) damping);
    }

    // 0..1 dial values. spring -> stiffness (10..20000), mass -> 0.1..10, damping -> damping ratio 0.05..2.
    // Natural frequency = sqrt(k/m); damping ratio zeta is exactly the mapped value.
    void setNormalized(float spring01, float mass01, float damping01)
    {
        const double k = 10.0 * std::pow(2000.0, std::clamp((double) spring01, 0.0, 1.0));
        const double m = 0.1 * std::pow(100.0, std::clamp((double) mass01, 0.0, 1.0));
        const double zeta = 0.05 * std::pow(40.0, std::clamp((double) damping01, 0.0, 1.0));
        setPhysical((float) m, (float) k, (float) (2.0 * zeta * std::sqrt(k * m)));
    }

    float tick(float target)
    {
        const double a = (-k_ * (x_ - target) - c_ * v_) / m_;
        v_ += a * dt_;                       // semi-implicit Euler: stable for omega*dt << 2
        x_ += v_ * dt_;
        if (std::fabs(x_ - target) < 1e-7 && std::fabs(v_) < 1e-7) { x_ = target; v_ = 0.0; }
        return (float) x_;
    }
    float position() const { return (float) x_; }
    float velocity() const { return (float) v_; }

private:
    double dt_ = 1.0 / 48000.0, x_ = 0.0, v_ = 0.0, m_ = 1.0, k_ = 400.0, c_ = 10.0;
};

class TempoLFO {
public:
    enum class Shape { Sine, Triangle, Saw, Square };

    void prepare(double sampleRate) { sr_ = sampleRate; phase_ = 0.0; }
    void setShape(Shape s) { shape_ = s; }
    void setFreeRateHz(float hz) { rateHz_ = std::max(0.f, hz); }
    void setSyncBeatsPerCycle(float beats) { beats_ = std::max(0.f, beats); }   // 0 = free-running

    // Call at the start of each block with the host's tempo and ppq position.
    void setTransport(double bpm, double ppqAtBlockStart, bool playing)
    {
        bpm_ = bpm; playing_ = playing;
        if (playing) ppq_ = ppqAtBlockStart;
    }

    // Tempo/transport without a ppq position: keeps the locally integrated phase.
    void setTransportPlayState(double bpm, bool playing)
    {
        bpm_ = bpm; playing_ = playing;
    }

    float tick()
    {
        double ph;
        if (beats_ > 0.f && playing_ && bpm_ > 0.0) {
            ph = ppq_ / beats_; ph -= std::floor(ph);
            ppq_ += bpm_ / (60.0 * sr_);
        } else {
            const double hz = beats_ > 0.f && bpm_ > 0.0 ? bpm_ / (60.0 * beats_) : (double) rateHz_;
            phase_ += hz / sr_; phase_ -= std::floor(phase_);
            ph = phase_;
        }
        switch (shape_) {
            case Shape::Sine:     return (float) std::sin(kTwoPi * ph);
            case Shape::Triangle: return (float) (ph < 0.5 ? 4.0 * ph - 1.0 : 3.0 - 4.0 * ph);
            case Shape::Saw:      return (float) (2.0 * ph - 1.0);
            case Shape::Square:   return (float) std::tanh(10.0 * std::sin(kTwoPi * ph));
        }
        return 0.f;
    }

private:
    static constexpr double kTwoPi = 6.28318530717958647692;
    double sr_ = 48000.0, phase_ = 0.0, ppq_ = 0.0, bpm_ = 120.0; bool playing_ = false;
    float rateHz_ = 2.f, beats_ = 0.f; Shape shape_ = Shape::Sine;
};

} // namespace pitcho
