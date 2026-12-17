#pragma once

// Building blocks of the two-stage echo loop (see PluginProcessor.cpp):
//
//   input -> E (entry line, echo time + feel) --+
//                                               v
//        +-> A (loop, time d*(1+groove)) -> [stage A: echo 1, 3, 5...] --+--> out (accent: odd)
//        |                                                               |
//        +-- loop gain <- [stage B: echo 2, 4, 6...] <- B (d*(1-groove)) <-+--> out (accent: even)
//
// With groove 0, accent 0 and feel 0 every echo is exactly one pass through one
// stage, which is the same echo train (times, levels and per-repeat colouring)
// as a single recirculating delay. The split is what makes swing/shuffle,
// odd/even accents and rush/drag possible.

#include "DelayDsp.h"
#include "Biquad.h"
#include "Saturator.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace overlay::delay::dsp
{
    //==============================================================================
    // Per-instance xorshift: reproducible renders, nothing shared across threads.
    struct Rng
    {
        uint32_t s { 0x2545f491u };
        void seed (uint32_t v) noexcept { s = v != 0 ? v : 0x2545f491u; }
        float bipolar() noexcept
        {
            s ^= s << 13; s ^= s >> 17; s ^= s << 5;
            return (float) (s >> 8) * (2.0f / 16777216.0f) - 1.0f;
        }
    };

    //==============================================================================
    // Transparent below 0 dBFS, then bends smoothly towards +/-2 (slope-continuous
    // at 1). Keeps feedback above 100% musical instead of slamming a hard clip.
    inline float softLimit (float x) noexcept
    {
        const auto a = std::abs (x);
        if (a <= 1.0f) return x;
        return std::copysign (2.0f - std::exp (1.0f - a), x);
    }

    //==============================================================================
    // A read head whose delay time never jumps.
    //   glide:     the time slews (tape / BBD: the pitch bends like a real machine).
    //   crossfade: a new time fades in from a second head over ~30 ms (digital:
    //              no pitch artefact, no click).
    // Modulation (wow, flutter, LFO) scales the smoothed time.
    struct SmoothTap
    {
        enum class Kind { glide, crossfade, snap };

        float cur { -1.0f }, prev { 0.0f }, fade { 1.0f };

        void reset() noexcept { cur = -1.0f; fade = 1.0f; }

        // modFrac: modulation as a fraction of the (smoothed) time, so a time change
        // never makes the modulation offset itself jump.
        float read (const RingDelay& ring, float target, float modFrac, Kind kind, float glideK, float fadeStep) noexcept
        {
            if (cur < 0.0f)
                cur = target;

            switch (kind)
            {
                case Kind::snap:
                    cur = target; fade = 1.0f;
                    return ring.read (cur * (1.0f + modFrac));

                case Kind::glide:
                    cur += (target - cur) * glideK;
                    fade = 1.0f;
                    return ring.read (cur * (1.0f + modFrac));

                case Kind::crossfade:
                default:
                    if (fade >= 1.0f && std::abs (target - cur) > 0.5f)
                    {
                        prev = cur;
                        cur = target;
                        fade = 0.0f;
                    }

                    if (fade < 1.0f)
                    {
                        const auto a = ring.read (prev * (1.0f + modFrac)), b = ring.read (cur * (1.0f + modFrac));
                        const auto f = fade;
                        fade = std::min (1.0f, fade + fadeStep);
                        return a + (b - a) * f;
                    }

                    return ring.read (cur * (1.0f + modFrac));
            }
        }
    };

    //==============================================================================
    // Everything one echo goes through on one pass: loop filters, the mode's
    // character (tape/BBD band limit + noise, digital hold, pitch, ghost),
    // saturation and diffusion. Stereo.
    class EchoStage
    {
    public:
        void prepare (double sampleRate, int blockSize)
        {
            sr = sampleRate;
            const int diffMax = (int) (sr * 0.04) + 8;
            for (int s = 0; s < 4; ++s) { diffL[s].prepare (diffMax); diffR[s].prepare (diffMax); }
            pitchL.prepare (sr); pitchR.prepare (sr);
            fsL.prepare (sr); fsR.prepare (sr);
            sat.prepare (sr, blockSize, 2);
            sat.setOversample (false);
            sat.setMix (1.0f);
            sat.setBias (0.0f);
            sat.setTone (0.0f);
            reset();
        }

        void reset() noexcept
        {
            for (int s = 0; s < 4; ++s) { diffL[s].reset(); diffR[s].reset(); }
            pitchL.reset(); pitchR.reset(); fsL.reset(); fsR.reset();
            hp.reset(); lp.reset(); band.reset();
            sat.reset();
            holdL = holdR = 0.0f; holdCounter = 0;
        }

        struct Settings
        {
            int mode { 0 };                     // Digital, Tape, BBD, Pitch, Reverse, Ghost
            float age { 0.0f };
            float lowCutHz { 20.0f }, highCutHz { 20000.0f };
            float driveDb { 0.0f };
            fx::Saturator::Mode satMode { fx::Saturator::Mode::tape };
            float pitchRatio { 1.0f }, ghostHz { 0.0f };
            float diffusion { 0.0f };
            float diffDelays[4] {};
        };

        void configure (const Settings& s) noexcept
        {
            cfg = s;
            hp.set (fx::FilterType::highPass, sr, (double) s.lowCutHz, 0.707, 0.0);
            lp.set (fx::FilterType::lowPass, sr, (double) s.highCutHz, 0.707, 0.0);

            float modeCut = 20000.0f;
            if (s.mode == 1)      modeCut = 14000.0f * (1.0f - 0.8f * s.age) + 1000.0f;
            else if (s.mode == 2) modeCut = 5000.0f * (1.0f - 0.5f * s.age);
            band.set (fx::FilterType::lowPass, sr, (double) std::min (modeCut, s.highCutHz), 0.707, 0.0);

            sat.setDriveDb (s.driveDb);
            sat.setMode (s.satMode);

            if (s.mode == 3) { pitchL.setRatio (s.pitchRatio); pitchR.setRatio (s.pitchRatio); }
            if (s.mode == 5) { fsL.setShiftHz (s.ghostHz); fsR.setShiftHz (s.ghostHz); }

            const float g = s.diffusion * 0.72f;
            for (int k = 0; k < 4; ++k) { diffL[k].setGain (g); diffR[k].setGain (g); }
        }

        void process (float& l, float& r, Rng& rng) noexcept
        {
            hp.process (l, r);
            lp.process (l, r);

            if (cfg.mode == 1 || cfg.mode == 2)
                band.process (l, r);

            if (cfg.mode == 2)
            {
                const float nz = rng.bipolar() * cfg.age * 0.006f;
                l += nz; r += nz;
            }
            else if (cfg.mode == 0 && cfg.age > 0.001f)
            {
                const int holdFactor = 1 + (int) (cfg.age * 7.0f);
                if (++holdCounter >= holdFactor)
                {
                    holdCounter = 0;
                    const float bits = std::clamp (16.0f - 12.0f * cfg.age, 2.0f, 24.0f);
                    const float q = std::pow (2.0f, bits - 1.0f);
                    holdL = std::round (l * q) / q;
                    holdR = std::round (r * q) / q;
                }
                l = holdL; r = holdR;
            }
            else if (cfg.mode == 3) { l = pitchL.process (l); r = pitchR.process (r); }
            else if (cfg.mode == 5) { l = fsL.process (l); r = fsR.process (r); }

            sat.process (l, r);

            if (cfg.diffusion > 0.001f)
                for (int k = 0; k < 4; ++k)
                {
                    l = diffL[k].process (l, cfg.diffDelays[k]);
                    r = diffR[k].process (r, cfg.diffDelays[k]);
                }
        }

    private:
        double sr { 0.0 };
        Settings cfg;
        fx::StereoBand hp, lp, band;
        fx::Saturator sat;
        PitchShifter pitchL, pitchR;
        FrequencyShifter fsL, fsR;
        SchroederAllpass diffL[4], diffR[4];
        float holdL { 0.0f }, holdR { 0.0f };
        int holdCounter { 0 };
    };
}
