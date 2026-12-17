#pragma once

#include "mpm/Component.h"
#include "gearbase/AnalogCore.hpp"

#include <memory>

namespace mpm {

/// Tube2 model: Triode gain stage + Transformer + DC Servo (AnalogCore)
/// Based on AnalogEnhancement structure: input iron -> character stage -> DC servo -> tilt -> output stage
class Tube2Model final : public Component {
public:
    struct Params {
        double driveDb = 6.0;        // triode drive
        double bias = 0.3;           // triode bias
        double asymmetry = 0.5;      // triode asymmetry
        double xfmrDrive = 0.4;      // transformer drive
        double hpHz = 20.0;          // input coupling
        double lpHz = 18000.0;       // output bandwidth
    };

    Tube2Model() = default;
    explicit Tube2Model(const Params& p) : params_(p) {}

    void prepare(const ProcessSpec& spec) override {
        spec_ = spec;
        triode_.prepare(static_cast<float>(spec.sampleRate), static_cast<float>(params_.hpHz));
        triode_.set(static_cast<float>(params_.driveDb / 20.0), static_cast<float>(params_.bias), static_cast<float>(params_.asymmetry));
        
        xfmr_.prepare(static_cast<float>(spec.sampleRate), static_cast<float>(params_.lpHz));
        
        dcServo_.prepare(static_cast<float>(spec.sampleRate), 2.0f);
        
        tilt_.setCutoff(static_cast<float>(spec.sampleRate * 0.25), static_cast<float>(spec.sampleRate));
        
        output_.prepare(static_cast<float>(spec.sampleRate), static_cast<float>(params_.hpHz), static_cast<float>(params_.lpHz));
        output_.setNoise(-120.0f, -120.0f);
    }

    void reset() override {
        triode_.reset();
        xfmr_.reset();
        dcServo_.reset();
        tilt_.reset();
        output_.reset();
    }

    void process(Sample* data, int numSamples) override {
        for (int i = 0; i < numSamples; ++i) {
            float x = static_cast<float>(data[i]);
            x = triode_.process(x);
            x = xfmr_.process(x, static_cast<float>(params_.xfmrDrive));
            x = dcServo_.process(x);
            // Simple tilt: high-shelf
            float hp = tilt_.process(x);
            x = x + hp * 0.1f; // subtle tilt
            x = output_.process(x, 0.0f, static_cast<float>(spec_.sampleRate));
            data[i] = static_cast<Sample>(x);
        }
    }

    PortInfo inputPort() const override { return {{100000.0, 1.0e9}}; }
    PortInfo outputPort() const override { return {{1.0, 100.0}}; }
    int latencySamples() const override { return 0; } // AnalogCore stages are zero-latency
    int minOversampling() const override { return 1; }

private:
    Params params_;
    ProcessSpec spec_;
    drumo_analog::TriodeStage triode_;
    drumo_analog::TransformerStage xfmr_;
    drumo_analog::DcServo dcServo_;
    drumo_analog::OnePoleHP tilt_;
    drumo_analog::OutputStage output_;
};


/// Tape model: Tape saturator + hysteresis + HF loss + DC block (AnalogCore)
class TapeModel final : public Component {
public:
    struct Params {
        double driveDb = 8.0;
        double bias = 0.0;
        double hysteresis = 0.25;
        double hpHz = 5.0;
        double lpHz = 12000.0;
    };

    TapeModel() = default;
    explicit TapeModel(const Params& p) : params_(p) {}

    void prepare(const ProcessSpec& spec) override {
        spec_ = spec;
        tape_.prepare(static_cast<float>(spec.sampleRate), static_cast<float>(params_.lpHz), static_cast<float>(params_.hpHz));
        tape_.set(static_cast<float>(params_.driveDb / 20.0), static_cast<float>(params_.bias), static_cast<float>(params_.hysteresis));
    }

    void reset() override {
        tape_.reset();
    }

    void process(Sample* data, int numSamples) override {
        for (int i = 0; i < numSamples; ++i) {
            float x = static_cast<float>(data[i]);
            x = tape_.process(x);
            data[i] = static_cast<Sample>(x);
        }
    }

    PortInfo inputPort() const override { return {{100000.0, 1.0e9}}; }
    PortInfo outputPort() const override { return {{1.0, 100.0}}; }
    int latencySamples() const override { return 0; }
    int minOversampling() const override { return 1; }

private:
    Params params_;
    ProcessSpec spec_;
    drumo_analog::TapeSaturator tape_;
};


/// Transformer model: Transformer core saturation + leakage inductance (AnalogCore)
class TransformerModel final : public Component {
public:
    struct Params {
        double driveDb = 6.0;
        double hpHz = 25.0;
        double lpHz = 16000.0;
    };

    TransformerModel() = default;
    explicit TransformerModel(const Params& p) : params_(p) {}

    void prepare(const ProcessSpec& spec) override {
        spec_ = spec;
        dcBlocker_.prepare(static_cast<float>(spec.sampleRate), static_cast<float>(params_.hpHz));
        xfmr_.prepare(static_cast<float>(spec.sampleRate), static_cast<float>(params_.lpHz));
    }

    void reset() override {
        dcBlocker_.reset();
        xfmr_.reset();
    }

    void process(Sample* data, int numSamples) override {
        for (int i = 0; i < numSamples; ++i) {
            float x = static_cast<float>(data[i]);
            x = dcBlocker_.process(x);
            x = xfmr_.process(x, static_cast<float>(params_.driveDb / 20.0));
            data[i] = static_cast<Sample>(x);
        }
    }

    PortInfo inputPort() const override { return {{100000.0, 1.0e9}}; }
    PortInfo outputPort() const override { return {{1.0, 100.0}}; }
    int latencySamples() const override { return 0; }
    int minOversampling() const override { return 1; }

private:
    Params params_;
    ProcessSpec spec_;
    drumo_analog::DcBlocker dcBlocker_;
    drumo_analog::TransformerStage xfmr_;
};


/// Console model: Input iron -> character stage -> DC servo -> tilt -> output stage (AnalogCore)
/// Full AnalogEnhancement chain
class ConsoleModel final : public Component {
public:
    struct Params {
        double inputDrive = 0.3;     // input transformer drive
        double charDrive = 0.4;      // character stage drive
        double hpHz = 10.0;
        double lpHz = 20000.0;
    };

    ConsoleModel() = default;
    explicit ConsoleModel(const Params& p) : params_(p) {}

    void prepare(const ProcessSpec& spec) override {
        spec_ = spec;
        input_.prepare(static_cast<float>(spec.sampleRate), static_cast<float>(params_.hpHz), static_cast<float>(params_.lpHz));
        input_.setGainDb(0.0f);
        
        triode_.prepare(static_cast<float>(spec.sampleRate), 10.0f);
        triode_.set(static_cast<float>(params_.charDrive), 0.0f, 0.3f);
        
        dcServo_.prepare(static_cast<float>(spec.sampleRate), 2.0f);
        
        tilt_.setCutoff(static_cast<float>(spec.sampleRate * 0.25), static_cast<float>(spec.sampleRate));
        
        output_.prepare(static_cast<float>(spec.sampleRate), static_cast<float>(params_.hpHz), static_cast<float>(params_.lpHz));
        output_.setNoise(-120.0f, -120.0f);
    }

    void reset() override {
        input_.reset();
        triode_.reset();
        dcServo_.reset();
        tilt_.reset();
        output_.reset();
    }

    void process(Sample* data, int numSamples) override {
        for (int i = 0; i < numSamples; ++i) {
            float x = static_cast<float>(data[i]);
            x = input_.process(x, static_cast<float>(params_.inputDrive));
            x = triode_.process(x);
            x = dcServo_.process(x);
            float hp = tilt_.process(x);
            x = x + hp * 0.05f; // subtle tilt
            x = output_.process(x, 0.0f, static_cast<float>(spec_.sampleRate));
            data[i] = static_cast<Sample>(x);
        }
    }

    PortInfo inputPort() const override { return {{100000.0, 1.0e9}}; }
    PortInfo outputPort() const override { return {{1.0, 100.0}}; }
    int latencySamples() const override { return 0; }
    int minOversampling() const override { return 1; }

private:
    Params params_;
    ProcessSpec spec_;
    drumo_analog::InputStage input_;
    drumo_analog::TriodeStage triode_;
    drumo_analog::DcServo dcServo_;
    drumo_analog::OnePoleHP tilt_;
    drumo_analog::OutputStage output_;
};

/// 610 model: two cascaded tube gain stages into input/output iron
/// (UA 610-style). The second stage is biased harder, which is where the
/// even-harmonic richness comes from. Topology: iron -> triode -> triode ->
/// DC servo -> output iron.
class Ua610Model final : public Component
{
public:
    struct Params {
        double driveDb = 8.0;       // first-stage drive
        double bias = 0.22;         // first-stage bias
        double asymmetry = 0.9;     // first-stage asymmetry
        double drive2Db = 4.0;      // second-stage drive
        double bias2 = 0.15;        // second-stage bias
        double asymmetry2 = 0.7;    // second-stage asymmetry
        double xfmrDrive = 0.4;     // input/output iron drive
        double hpHz = 20.0;         // coupling
        double lpHz = 20000.0;      // bandwidth
    };

    Ua610Model() = default;
    explicit Ua610Model(const Params& p) : params_(p) {}

    void prepare(const ProcessSpec& spec) override {
        spec_ = spec;
        const float sr = static_cast<float>(spec.sampleRate);
        triode_.prepare(sr, static_cast<float>(params_.hpHz));
        triode_.set(static_cast<float>(params_.driveDb / 20.0), static_cast<float>(params_.bias), static_cast<float>(params_.asymmetry));
        triode2_.prepare(sr, static_cast<float>(params_.hpHz));
        triode2_.set(static_cast<float>(params_.drive2Db / 20.0), static_cast<float>(params_.bias2), static_cast<float>(params_.asymmetry2));
        input_.prepare(sr, static_cast<float>(params_.hpHz), static_cast<float>(params_.lpHz));
        dcServo_.prepare(sr, 2.0f);
        output_.prepare(sr, static_cast<float>(params_.hpHz), static_cast<float>(params_.lpHz));
        output_.setNoise(-120.0f, -120.0f);
    }

    void reset() override {
        triode_.reset();
        triode2_.reset();
        input_.reset();
        dcServo_.reset();
        output_.reset();
    }

    void process(Sample* data, int numSamples) override {
        for (int i = 0; i < numSamples; ++i) {
            float x = static_cast<float>(data[i]);
            x = input_.process(x, static_cast<float>(params_.xfmrDrive));
            x = triode_.process(x);
            x = triode2_.process(x);
            x = dcServo_.process(x);
            x = output_.process(x, static_cast<float>(params_.xfmrDrive * 0.5), static_cast<float>(spec_.sampleRate));
            data[i] = static_cast<Sample>(x);
        }
    }

    PortInfo inputPort() const override { return {{100000.0, 1.0e9}}; }
    PortInfo outputPort() const override { return {{1.0, 100.0}}; }
    int latencySamples() const override { return 0; }
    int minOversampling() const override { return 1; }

private:
    Params params_;
    ProcessSpec spec_;
    drumo_analog::InputStage input_;
    drumo_analog::TriodeStage triode_;
    drumo_analog::TriodeStage triode2_;
    drumo_analog::DcServo dcServo_;
    drumo_analog::OutputStage output_;
};


/// 1073 model: Class-A discrete stage between transformers, followed by the
/// 1073N manual's 18 dB/oct 80 Hz high-pass (three one-pole sections).
class Neve1073Model final : public Component
{
public:
    struct Params {
        double driveDb = 6.0;       // input iron drive
        double classADrive = 0.35;  // Class-A stage drive
        double hpHz = 80.0;         // 1073N high-pass
        double lpHz = 40000.0;      // 1073N bandwidth (-3 dB at 40 kHz)
    };

    Neve1073Model() = default;
    explicit Neve1073Model(const Params& p) : params_(p) {}

    void prepare(const ProcessSpec& spec) override {
        spec_ = spec;
        const float sr = static_cast<float>(spec.sampleRate);
        input_.prepare(sr, 10.0f, static_cast<float>(params_.lpHz));
        input_.setGainDb(0.0f);
        classA_.set(static_cast<float>(params_.classADrive), 0.0f, 0.0f); // symmetric: odd harmonics
        hpf_[0].setCutoff(static_cast<float>(params_.hpHz), sr);
        hpf_[1].setCutoff(static_cast<float>(params_.hpHz), sr);
        hpf_[2].setCutoff(static_cast<float>(params_.hpHz), sr);
        dcServo_.prepare(sr, 2.0f);
        output_.prepare(sr, 10.0f, static_cast<float>(params_.lpHz));
        output_.setNoise(-120.0f, -120.0f);
    }

    void reset() override {
        input_.reset();
        hpf_[0].reset(); hpf_[1].reset(); hpf_[2].reset();
        dcServo_.reset();
        output_.reset();
    }

    void process(Sample* data, int numSamples) override {
        for (int i = 0; i < numSamples; ++i) {
            float x = static_cast<float>(data[i]);
            x = input_.process(x, static_cast<float>(params_.driveDb / 20.0));
            x = classA_.process(x);
            x = hpf_[0].process(x);
            x = hpf_[1].process(x);
            x = hpf_[2].process(x);
            x = dcServo_.process(x);
            x = output_.process(x, 0.0f, static_cast<float>(spec_.sampleRate));
            data[i] = static_cast<Sample>(x);
        }
    }

    PortInfo inputPort() const override { return {{100000.0, 1.0e9}}; }
    PortInfo outputPort() const override { return {{1.0, 100.0}}; }
    int latencySamples() const override { return 0; }
    int minOversampling() const override { return 1; }

private:
    Params params_;
    ProcessSpec spec_;
    drumo_analog::InputStage input_;
    drumo_analog::DiodeClipper classA_;
    drumo_analog::OnePoleHP hpf_[3];
    drumo_analog::DcServo dcServo_;
    drumo_analog::OutputStage output_;
};

} // namespace mpm
