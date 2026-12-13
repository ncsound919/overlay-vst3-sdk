#include "NeuralCapture.h"

#include <array>
#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <vector>

#include "CatalogData.h"
#include "TapeDsp.h"

namespace tape
{
namespace
{
    // The source build's CMake cache: NEURAL_TAPE_SKIP=1. The checkpoint is a
    // residual capture, so the input is added back to the GRU output.
    constexpr bool kSkip = true;

    inline float sigmoid (float x)
    {
        return 1.0f / (1.0f + std::exp (-x));
    }

    /* GRU + linear output layer, sized at compile time from the checkpoint.
       The LinInterp recurrence correction lets a 44.1 kHz model run at 48/96
       kHz without retraining. */
    template <int Hidden>
    class NeuralModel
    {
    public:
        void load (const nlohmann::json& model)
        {
            const auto& wih = model.at ("gru.weight_ih_l0");
            const auto& whh = model.at ("gru.weight_hh_l0");
            const auto& bih = model.at ("gru.bias_ih_l0");
            const auto& bhh = model.at ("gru.bias_hh_l0");
            const auto& ow = model.at ("out.weight");
            const auto& ob = model.at ("out.bias");

            // PyTorch exports vectors either as [n][1] or as a flat [n] array
            // depending on the layer; accept both shapes.
            const auto rowValue = [](const nlohmann::json& v, int i) {
                return v[i].is_array() ? v[i][0].get<float>() : v[i].get<float>();
            };

            for (int j = 0; j < Hidden; ++j)
            {
                // PyTorch order is r, z, n.
                Wr1[j] = rowValue (wih, j);
                Wz1[j] = rowValue (wih, Hidden + j);
                Wh1[j] = rowValue (wih, 2 * Hidden + j);

                br[j] = rowValue (bih, j) + rowValue (bhh, j);
                bz[j] = rowValue (bih, Hidden + j) + rowValue (bhh, Hidden + j);
                bh0[j] = rowValue (bih, 2 * Hidden + j);
                bh1[j] = rowValue (bhh, 2 * Hidden + j);

                for (int k = 0; k < Hidden; ++k)
                {
                    Ur[j][k] = whh[j][k].get<float>();
                    Uz[j][k] = whh[Hidden + j][k].get<float>();
                    Uh[j][k] = whh[2 * Hidden + j][k].get<float>();
                }

                outW[j] = ow[0][j].get<float>();
            }

            outB = rowValue (ob, 0);
        }

        /* delaySamples is the host/model rate ratio. Mirrors
           GRULayerT::prepare(T delaySamples) for LinInterp. */
        void prepare (float delaySamples)
        {
            const auto delayOffFactor = delaySamples - std::floor (delaySamples);
            delayMult = 1.0f - delayOffFactor;
            delayPlus1Mult = delayOffFactor;

            delayWriteIdx = (int) std::ceil (delaySamples) - (int) std::ceil (delayOffFactor);
            delayed.assign ((size_t) (delayWriteIdx + 1), {});
            reset();
        }

        void reset()
        {
            for (auto& vec : delayed)
                vec.fill (0.0f);
            for (auto& value : state)
                value = 0.0f;
        }

        float forward (float x) noexcept
        {
            for (int j = 0; j < Hidden; ++j)
            {
                float accZ = bz[j] + Wz1[j] * x;
                float accR = br[j] + Wr1[j] * x;
                float accC = 0.0f;

                for (int k = 0; k < Hidden; ++k)
                {
                    accZ += Uz[j][k] * state[k];
                    accR += Ur[j][k] * state[k];
                    accC += Uh[j][k] * state[k];
                }

                zt[j] = sigmoid (accZ);
                rt[j] = sigmoid (accR);
                ct[j] = accC;
                ht[j] = std::tanh (rt[j] * (ct[j] + bh1[j]) + bh0[j] + Wh1[j] * x);
            }

            // computeOutput() for LinInterp: write the new GRU output, then
            // interpolate two delayed samples into the recurrence state.
            for (int j = 0; j < Hidden; ++j)
                delayed[(size_t) delayWriteIdx][j] = (1.0f - zt[j]) * ht[j] + zt[j] * state[j];

            for (int j = 0; j < Hidden; ++j)
                state[j] = delayPlus1Mult * delayed[0][j] + delayMult * delayed[1][j];

            for (int q = 0; q < delayWriteIdx; ++q)
                delayed[(size_t) q] = delayed[(size_t) q + 1];

            float y = outB;
            for (int j = 0; j < Hidden; ++j)
                y += outW[j] * state[j];

            return y;
        }

    private:
        float Wz1[Hidden] {}, Wr1[Hidden] {}, Wh1[Hidden] {};
        float Uz[Hidden][Hidden] {}, Ur[Hidden][Hidden] {}, Uh[Hidden][Hidden] {};
        float bz[Hidden] {}, br[Hidden] {}, bh0[Hidden] {}, bh1[Hidden] {};
        float zt[Hidden] {}, rt[Hidden] {}, ct[Hidden] {}, ht[Hidden] {};
        float state[Hidden] {};
        float outW[Hidden] {};
        float outB = 0.0f;
        std::vector<std::array<float, Hidden>> delayed;
        int delayWriteIdx = 0;
        float delayMult = 1.0f;
        float delayPlus1Mult = 0.0f;
    };

    template <int Hidden>
    class NeuralCaptureComponent final : public TapeComponent
    {
    public:
        NeuralCaptureComponent (const nlohmann::json& globals, const std::string& tapeName,
                                const nlohmann::json& modelJson)
            : tape (tapeName),
              fallbackInputGainDb (globals.is_object() ? globalValue (globals, "inputGainDb", 0.0) : 0.0)
        {
            for (auto& model : models)
                model.load (modelJson);
        }

        void setRuntimeGlobals (const RuntimeGlobals* globals) override { runtime = globals; }

        void prepare (double sampleRate, int, int numChannels) override
        {
            sr = sampleRate;
            const auto channels = (size_t) juce::jmax (1, numChannels);
            gains.assign (channels, {});
            dcBlockers.assign (channels, {});
            loaded = false;

            // The checkpoint was trained at 44.1 kHz. RTNeural's linearly
            // interpolated delay preserves the recurrence time constant at
            // higher host rates. Lower rates are not supported by the
            // correction, so fall back to the base recurrence.
            const auto ratio = sampleRate / 44100.0;

            for (size_t ch = 0; ch < channels; ++ch)
            {
                models[juce::jmin ((int) ch, 1)].prepare (ratio >= 1.0 ? (float) ratio : 1.0f);

                juce::SmoothedValue<float> gain;
                gain.reset (sampleRate, 0.02);
                gain.setCurrentAndTargetValue ((float) dsp::dbToGain (fallbackInputGainDb));
                gains[ch] = gain;

                dsp::OnePoleHP dc;
                dc.setCutoff (5.0, sampleRate);
                dc.reset();
                dcBlockers[ch] = dc;
            }

            loaded = true;
            reset();
        }

        void reset() override
        {
            for (auto& model : models)
                model.reset();

            for (auto& dc : dcBlockers)
                dc.reset();
        }

        void process (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override
        {
            const auto channels = juce::jmin (buffer.getNumChannels(), (int) gains.size());
            if (! loaded || channels <= 0)
                return;

            const auto targetGain = (float) dsp::dbToGain (
                runtime != nullptr ? (double) runtime->inputGainDb.load (std::memory_order_relaxed)
                                   : fallbackInputGainDb);

            for (auto& gain : gains)
                gain.setTargetValue (targetGain);

            for (int i = 0; i < buffer.getNumSamples(); ++i)
            {
                for (int ch = 0; ch < channels; ++ch)
                {
                    const auto in = buffer.getSample (ch, i) * gains[(size_t) ch].getNextValue();
                    auto out = models[juce::jmin (ch, 1)].forward (in);
                    if (kSkip)
                        out += in;
                    out = dcBlockers[(size_t) ch].process (out);
                    buffer.setSample (ch, i, out);
                }
            }
        }

        int latencySamples() const override { return 0; }

        std::optional<Probe> telemetry() const override
        {
            Probe probe;
            probe.set ("hidden", (double) Hidden);
            probe.set ("skip", kSkip ? 1.0 : 0.0);
            probe.set ("loaded", loaded ? 1.0 : 0.0);
            return probe;
        }

    private:
        std::string tape;
        double sr = 48000.0;
        double fallbackInputGainDb = 0.0;
        bool loaded = false;
        const RuntimeGlobals* runtime = nullptr;
        std::array<NeuralModel<Hidden>, 2> models {};
        std::vector<juce::SmoothedValue<float>> gains;
        std::vector<dsp::OnePoleHP> dcBlockers;
    };

    /* Reads the GRU width out of the checkpoint and dispatches. 16/32/64 cover
       every capture trained so far, matching the source plugin. */
    int readHidden (const nlohmann::json& json)
    {
        const auto& ih = json.at ("gru.weight_hh_l0");
        if (! ih.is_array() || ih.empty())
            throw std::runtime_error ("checkpoint has no gru.weight_hh_l0");
        return (int) ih.size() / 3;
    }

    template <int Hidden>
    std::unique_ptr<TapeComponent> build (const nlohmann::json& globals, const std::string& tape,
                                          const nlohmann::json& json)
    {
        return std::make_unique<NeuralCaptureComponent<Hidden>> (globals, tape, json);
    }
} // namespace

std::unique_ptr<TapeComponent> makeNeuralCapture (const nlohmann::json& globals,
                                                  const std::string& tapeName)
{
    // The snapshot is picked per engine selection; both are the same GRU+Dense
    // graph, so one loader serves both.
    const std::string& resourceData = tapeName == "scotch" ? data::kNeuralScotchJson
                                                           : data::kNeuralMaxellJson;

    try
    {
        const auto json = nlohmann::json::parse (resourceData);
        const auto hidden = readHidden (json);

        switch (hidden)
        {
            case 16:  return build<16> (globals, tapeName, json);
            case 32:  return build<32> (globals, tapeName, json);
            case 64:  return build<64> (globals, tapeName, json);
            default:  return nullptr;
        }
    }
    catch (const std::exception&)
    {
        return nullptr;
    }
}
} // namespace tape
