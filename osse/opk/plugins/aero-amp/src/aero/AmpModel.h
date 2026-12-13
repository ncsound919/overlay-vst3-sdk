#pragma once

#include "ToneStack.h"
#include <vector>
#include <string>

namespace aero::dsp
{
    struct AmpModelSpecs
    {
        std::string name {};
        bool isBass { false };
        float bassFreqHz { 120.0f };
        float midFreqHz { 750.0f };
        float trebleFreqHz { 3000.0f };
        float defaultGain { 1.0f };
        float defaultSag { 0.25f };
    };

    class AmpModelEngine
    {
    public:
        enum class Model
        {
            B15_Bass = 0,
            SVT_Bass,
            Tweed_5F6,
            Plexi_1959,
            JCM_800,
            Twin_Reverb,
            AC30,          // Added per finalization plan
            Mark_IIC,      // Added per finalization plan
            Dual_Rectifier // Added per finalization plan
        };

        static const std::vector<AmpModelSpecs>& getSpecs()
        {
            static const std::vector<AmpModelSpecs> specs = {
                { "B15 Bass",       true,   60.0f,  400.0f, 3000.0f, 1.0f, 0.35f },
                { "SVT Bass",       true,   60.0f,  400.0f, 3000.0f, 1.2f, 0.40f },
                { "Tweed 5F6",      false, 120.0f,  750.0f, 3000.0f, 1.5f, 0.30f },
                { "Plexi 1959",     false, 120.0f,  750.0f, 3200.0f, 2.0f, 0.25f },
                { "JCM 800",        false, 120.0f,  750.0f, 3500.0f, 2.5f, 0.20f },
                { "Twin Reverb",    false, 100.0f,  650.0f, 3800.0f, 1.1f, 0.15f },
                { "AC30",           false,  90.0f,  550.0f, 4000.0f, 1.8f, 0.35f },
                { "Mark IIC+",      false,  80.0f,  700.0f, 3200.0f, 3.0f, 0.15f },
                { "Dual Rectifier", false, 110.0f,  800.0f, 3000.0f, 3.5f, 0.10f }
            };
            return specs;
        }

        void prepare(double sampleRate)
        {
            sr = static_cast<float>(sampleRate);
            reset();
        }

        void reset()
        {
            bassFilterL.reset();
            bassFilterR.reset();
            midFilterL.reset();
            midFilterR.reset();
            trebleFilterL.reset();
            trebleFilterR.reset();
        }

        void updateToneStack(Model model, float bassPercent, float midPercent, float treblePercent)
        {
            const auto idx = static_cast<size_t>(model);
            const auto& specs = getSpecs()[std::min(idx, getSpecs().size() - 1)];

            const float bassDb   = (bassPercent * 0.01f - 0.5f) * 24.0f;
            const float midDb    = (midPercent * 0.01f - 0.5f) * 24.0f;
            const float trebDb   = (treblePercent * 0.01f - 0.5f) * 20.0f;

            bassFilterL.setCoefficients(Biquad::Type::lowshelf,  specs.bassFreqHz,   0.707f, bassDb,  sr);
            bassFilterR.setCoefficients(Biquad::Type::lowshelf,  specs.bassFreqHz,   0.707f, bassDb,  sr);
            midFilterL.setCoefficients(Biquad::Type::peaking,   specs.midFreqHz,    1.1f,   midDb,   sr);
            midFilterR.setCoefficients(Biquad::Type::peaking,   specs.midFreqHz,    1.1f,   midDb,   sr);
            trebleFilterL.setCoefficients(Biquad::Type::highshelf, specs.trebleFreqHz, 0.707f, trebDb,  sr);
            trebleFilterR.setCoefficients(Biquad::Type::highshelf, specs.trebleFreqHz, 0.707f, trebDb,  sr);
        }

        void processStereo(float& sL, float& sR) noexcept
        {
            sL = trebleFilterL.processSample(midFilterL.processSample(bassFilterL.processSample(sL)));
            sR = trebleFilterR.processSample(midFilterR.processSample(bassFilterR.processSample(sR)));
        }

    private:
        Biquad bassFilterL, bassFilterR;
        Biquad midFilterL, midFilterR;
        Biquad trebleFilterL, trebleFilterR;
        float sr { 0.0f };
    };
}
