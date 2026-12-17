#include "MicModel.h"

#include <algorithm>
#include <cmath>

namespace vocalprep
{

namespace
{

constexpr float kMaxProximityDb = 12.0f;

// Zero-phase directional magnitude, designed from the multi-mic median Surrey
// cardioid polar response (see data/mic-ir/CALIBRATION.md and
// plans/gearbase/design_dir_fir.py). Symmetric taps give linear phase; the
// mid path is delayed by kFirDelay to stay aligned.
constexpr int kDirFirTaps = 129;
constexpr float kDirFir[kDirFirTaps] = {
    -0.00000000f, -0.00000092f, -0.00000393f, -0.00000995f, -0.00001826f, -0.00002832f,
    -0.00004021f, -0.00005198f, -0.00006861f, -0.00009156f, -0.00011516f, -0.00014843f,
    -0.00018123f, -0.00019240f, -0.00021331f, -0.00024887f, -0.00026462f, -0.00030062f,
    -0.00036520f, -0.00040506f, -0.00045691f, -0.00052385f, -0.00057022f, -0.00066625f,
    -0.00077505f, -0.00085957f, -0.00106231f, -0.00125090f, -0.00126140f, -0.00133727f,
    -0.00141346f, -0.00129096f, -0.00130066f, -0.00141290f, -0.00131942f, -0.00125308f,
    -0.00118074f, -0.00111347f, -0.00156857f, -0.00213940f, -0.00253357f, -0.00331451f,
    -0.00352213f, -0.00268791f, -0.00253866f, -0.00271246f, -0.00236485f, -0.00323766f,
    -0.00474277f, -0.00548105f, -0.00671391f, -0.00701673f, -0.00604912f, -0.00690336f,
    -0.00621550f, -0.00461407f, -0.01056629f, -0.01403898f, -0.00643441f, -0.00611703f,
    -0.00040250f, 0.03872599f, 0.04806875f, -0.03062266f, 0.67619601f, -0.03062266f,
    0.04806875f, 0.03872599f, -0.00040250f, -0.00611703f, -0.00643441f, -0.01403898f,
    -0.01056629f, -0.00461407f, -0.00621550f, -0.00690336f, -0.00604912f, -0.00701673f,
    -0.00671391f, -0.00548105f, -0.00474277f, -0.00323766f, -0.00236485f, -0.00271246f,
    -0.00253866f, -0.00268791f, -0.00352213f, -0.00331451f, -0.00253357f, -0.00213940f,
    -0.00156857f, -0.00111347f, -0.00118074f, -0.00125308f, -0.00131942f, -0.00141290f,
    -0.00130066f, -0.00129096f, -0.00141346f, -0.00133727f, -0.00126140f, -0.00125090f,
    -0.00106231f, -0.00085957f, -0.00077505f, -0.00066625f, -0.00057022f, -0.00052385f,
    -0.00045691f, -0.00040506f, -0.00036520f, -0.00030062f, -0.00026462f, -0.00024887f,
    -0.00021331f, -0.00019240f, -0.00018123f, -0.00014843f, -0.00011516f, -0.00009156f,
    -0.00006861f, -0.00005198f, -0.00004021f, -0.00002832f, -0.00001826f, -0.00000995f,
    -0.00000393f, -0.00000092f, -0.00000000f
};

// Voicing profiles fitted to the measured on-axis response of each mic
// (data/mic-ir/derived/on-axis-voicing.csv, fit by
// plans/gearbase/fit_mic_profiles.py). Multi-pattern mics use cardioid, the
// vocal-recording pattern; the reference mics are excluded because the
// measurements are relative to them.
const std::array<MicModel::Profile, 20>& profiles()
{
    static const std::array<MicModel::Profile, 20> value = []
    {
        std::array<MicModel::Profile, 20> p{};

        p[0].name = "Neutral";
        p[0].hpfHz = 20.0f;
        p[0].numBands = 0;

        p[1].name = "AKG C414";
        p[1].hpfHz = 20.0f;
        p[1].numBands = 6;
        p[1].bands[0] = { MicModel::Band::Type::shelfLow, 100.0f, -1.6f, 0.7f };
        p[1].bands[1] = { MicModel::Band::Type::peaking, 2512.0f, -1.9f, 3.00f };
        p[1].bands[2] = { MicModel::Band::Type::peaking, 3476.0f, 2.4f, 2.34f };
        p[1].bands[3] = { MicModel::Band::Type::peaking, 5669.0f, 1.0f, 3.00f };
        p[1].bands[4] = { MicModel::Band::Type::peaking, 13528.0f, 8.0f, 1.35f };
        p[1].bands[5] = { MicModel::Band::Type::shelfHigh, 9645.0f, -6.5f, 0.7f };

        p[2].name = "AKG C451";
        p[2].hpfHz = 34.0f;
        p[2].numBands = 6;
        p[2].bands[0] = { MicModel::Band::Type::shelfLow, 137.0f, -3.0f, 0.7f };
        p[2].bands[1] = { MicModel::Band::Type::peaking, 1688.0f, 2.3f, 1.23f };
        p[2].bands[2] = { MicModel::Band::Type::peaking, 3280.0f, 4.7f, 1.82f };
        p[2].bands[3] = { MicModel::Band::Type::peaking, 4335.0f, -5.8f, 0.55f };
        p[2].bands[4] = { MicModel::Band::Type::peaking, 4990.0f, 5.4f, 1.87f };
        p[2].bands[5] = { MicModel::Band::Type::shelfHigh, 6963.0f, 2.6f, 0.7f };

        p[3].name = "Coles 4038";
        p[3].hpfHz = 41.0f;
        p[3].numBands = 6;
        p[3].bands[0] = { MicModel::Band::Type::shelfLow, 139.0f, -3.7f, 0.7f };
        p[3].bands[1] = { MicModel::Band::Type::peaking, 300.0f, 5.9f, 1.10f };
        p[3].bands[2] = { MicModel::Band::Type::peaking, 304.0f, -5.4f, 2.17f };
        p[3].bands[3] = { MicModel::Band::Type::peaking, 2634.0f, -0.8f, 0.50f };
        p[3].bands[4] = { MicModel::Band::Type::peaking, 14000.0f, -5.8f, 0.65f };
        p[3].bands[5] = { MicModel::Band::Type::shelfHigh, 13187.0f, -8.0f, 0.7f };

        p[4].name = "EV RE20";
        p[4].hpfHz = 55.0f;
        p[4].numBands = 6;
        p[4].bands[0] = { MicModel::Band::Type::shelfLow, 400.0f, 0.8f, 0.7f };
        p[4].bands[1] = { MicModel::Band::Type::peaking, 262.0f, 8.0f, 0.55f };
        p[4].bands[2] = { MicModel::Band::Type::peaking, 2637.0f, -8.0f, 3.00f };
        p[4].bands[3] = { MicModel::Band::Type::peaking, 3988.0f, 6.4f, 1.04f };
        p[4].bands[4] = { MicModel::Band::Type::peaking, 6872.0f, 6.5f, 3.00f };
        p[4].bands[5] = { MicModel::Band::Type::shelfHigh, 16000.0f, 8.0f, 0.7f };

        p[5].name = "Neumann U47 FET";
        p[5].hpfHz = 33.0f;
        p[5].numBands = 6;
        p[5].bands[0] = { MicModel::Band::Type::shelfLow, 134.0f, -3.5f, 0.7f };
        p[5].bands[1] = { MicModel::Band::Type::peaking, 275.0f, -1.2f, 0.66f };
        p[5].bands[2] = { MicModel::Band::Type::peaking, 4526.0f, 5.6f, 0.79f };
        p[5].bands[3] = { MicModel::Band::Type::peaking, 8192.0f, -8.0f, 0.56f };
        p[5].bands[4] = { MicModel::Band::Type::peaking, 8976.0f, 8.0f, 2.20f };
        p[5].bands[5] = { MicModel::Band::Type::shelfHigh, 14410.0f, 1.8f, 0.7f };

        p[6].name = "Neumann U87";
        p[6].hpfHz = 33.0f;
        p[6].numBands = 6;
        p[6].bands[0] = { MicModel::Band::Type::shelfLow, 139.0f, -3.2f, 0.7f };
        p[6].bands[1] = { MicModel::Band::Type::peaking, 365.0f, -0.6f, 0.66f };
        p[6].bands[2] = { MicModel::Band::Type::peaking, 2407.0f, -4.9f, 2.15f };
        p[6].bands[3] = { MicModel::Band::Type::peaking, 2588.0f, 3.7f, 1.70f };
        p[6].bands[4] = { MicModel::Band::Type::peaking, 11184.0f, 7.3f, 0.98f };
        p[6].bands[5] = { MicModel::Band::Type::shelfHigh, 7341.0f, -8.0f, 0.7f };

        p[7].name = "Rode K2";
        p[7].hpfHz = 26.0f;
        p[7].numBands = 6;
        p[7].bands[0] = { MicModel::Band::Type::shelfLow, 248.0f, -0.9f, 0.7f };
        p[7].bands[1] = { MicModel::Band::Type::peaking, 3215.0f, 1.6f, 3.00f };
        p[7].bands[2] = { MicModel::Band::Type::peaking, 5055.0f, 4.2f, 2.43f };
        p[7].bands[3] = { MicModel::Band::Type::peaking, 9426.0f, -5.9f, 0.59f };
        p[7].bands[4] = { MicModel::Band::Type::peaking, 10159.0f, 6.9f, 1.60f };
        p[7].bands[5] = { MicModel::Band::Type::shelfHigh, 11060.0f, 2.8f, 0.7f };

        p[8].name = "Rode NT2-A";
        p[8].hpfHz = 36.0f;
        p[8].numBands = 6;
        p[8].bands[0] = { MicModel::Band::Type::shelfLow, 205.0f, -1.6f, 0.7f };
        p[8].bands[1] = { MicModel::Band::Type::peaking, 2472.0f, -2.8f, 3.00f };
        p[8].bands[2] = { MicModel::Band::Type::peaking, 2723.0f, 2.3f, 2.07f };
        p[8].bands[3] = { MicModel::Band::Type::peaking, 5218.0f, 1.1f, 3.00f };
        p[8].bands[4] = { MicModel::Band::Type::peaking, 8057.0f, -2.3f, 3.00f };
        p[8].bands[5] = { MicModel::Band::Type::shelfHigh, 5926.0f, 0.9f, 0.7f };

        p[9].name = "Rode NTG8";
        p[9].hpfHz = 37.0f;
        p[9].numBands = 6;
        p[9].bands[0] = { MicModel::Band::Type::shelfLow, 120.0f, -4.8f, 0.7f };
        p[9].bands[1] = { MicModel::Band::Type::peaking, 430.0f, -0.8f, 1.21f };
        p[9].bands[2] = { MicModel::Band::Type::peaking, 1531.0f, 0.6f, 1.08f };
        p[9].bands[3] = { MicModel::Band::Type::peaking, 2926.0f, -4.0f, 1.71f };
        p[9].bands[4] = { MicModel::Band::Type::peaking, 3087.0f, 4.3f, 2.62f };
        p[9].bands[5] = { MicModel::Band::Type::shelfHigh, 5000.0f, -1.7f, 0.7f };

        p[10].name = "Rode NTR";
        p[10].hpfHz = 51.0f;
        p[10].numBands = 6;
        p[10].bands[0] = { MicModel::Band::Type::shelfLow, 384.0f, 0.8f, 0.7f };
        p[10].bands[1] = { MicModel::Band::Type::peaking, 872.0f, -0.7f, 0.95f };
        p[10].bands[2] = { MicModel::Band::Type::peaking, 1096.0f, 1.1f, 3.00f };
        p[10].bands[3] = { MicModel::Band::Type::peaking, 3301.0f, 1.4f, 2.09f };
        p[10].bands[4] = { MicModel::Band::Type::peaking, 11697.0f, -7.7f, 0.50f };
        p[10].bands[5] = { MicModel::Band::Type::shelfHigh, 5000.0f, 1.0f, 0.7f };

        p[11].name = "Rode Reporter";
        p[11].hpfHz = 32.0f;
        p[11].numBands = 6;
        p[11].bands[0] = { MicModel::Band::Type::shelfLow, 117.0f, -5.4f, 0.7f };
        p[11].bands[1] = { MicModel::Band::Type::peaking, 943.0f, -8.0f, 2.73f };
        p[11].bands[2] = { MicModel::Band::Type::peaking, 1066.0f, 8.0f, 2.48f };
        p[11].bands[3] = { MicModel::Band::Type::peaking, 3976.0f, 5.6f, 1.30f };
        p[11].bands[4] = { MicModel::Band::Type::peaking, 11228.0f, 8.0f, 1.40f };
        p[11].bands[5] = { MicModel::Band::Type::shelfHigh, 5000.0f, -2.3f, 0.7f };

        p[12].name = "Royer R121";
        p[12].hpfHz = 54.0f;
        p[12].numBands = 6;
        p[12].bands[0] = { MicModel::Band::Type::shelfLow, 154.0f, -8.0f, 0.7f };
        p[12].bands[1] = { MicModel::Band::Type::peaking, 210.0f, 0.8f, 1.85f };
        p[12].bands[2] = { MicModel::Band::Type::peaking, 495.0f, -1.8f, 1.50f };
        p[12].bands[3] = { MicModel::Band::Type::peaking, 5163.0f, 1.6f, 2.91f };
        p[12].bands[4] = { MicModel::Band::Type::peaking, 12750.0f, -4.0f, 1.85f };
        p[12].bands[5] = { MicModel::Band::Type::shelfHigh, 12956.0f, -5.2f, 0.7f };

        p[13].name = "Schoeps CMC5U";
        p[13].hpfHz = 37.0f;
        p[13].numBands = 6;
        p[13].bands[0] = { MicModel::Band::Type::shelfLow, 130.0f, -4.8f, 0.7f };
        p[13].bands[1] = { MicModel::Band::Type::peaking, 263.0f, -0.5f, 0.50f };
        p[13].bands[2] = { MicModel::Band::Type::peaking, 2389.0f, -1.1f, 3.00f };
        p[13].bands[3] = { MicModel::Band::Type::peaking, 11563.0f, 7.9f, 0.60f };
        p[13].bands[4] = { MicModel::Band::Type::peaking, 11823.0f, -4.9f, 1.28f };
        p[13].bands[5] = { MicModel::Band::Type::shelfHigh, 5000.0f, -4.4f, 0.7f };

        p[14].name = "Schoeps CMIT5U";
        p[14].hpfHz = 31.0f;
        p[14].numBands = 6;
        p[14].bands[0] = { MicModel::Band::Type::shelfLow, 109.0f, -4.3f, 0.7f };
        p[14].bands[1] = { MicModel::Band::Type::peaking, 2407.0f, -1.6f, 3.00f };
        p[14].bands[2] = { MicModel::Band::Type::peaking, 4078.0f, 3.6f, 1.31f };
        p[14].bands[3] = { MicModel::Band::Type::peaking, 4078.0f, -3.3f, 1.96f };
        p[14].bands[4] = { MicModel::Band::Type::peaking, 11616.0f, -1.1f, 2.36f };
        p[14].bands[5] = { MicModel::Band::Type::shelfHigh, 5156.0f, 0.7f, 0.7f };

        p[15].name = "Sennheiser MD441";
        p[15].hpfHz = 40.0f;
        p[15].numBands = 6;
        p[15].bands[0] = { MicModel::Band::Type::shelfLow, 131.0f, -6.0f, 0.7f };
        p[15].bands[1] = { MicModel::Band::Type::peaking, 212.0f, 1.6f, 0.50f };
        p[15].bands[2] = { MicModel::Band::Type::peaking, 2301.0f, -2.4f, 1.70f };
        p[15].bands[3] = { MicModel::Band::Type::peaking, 4961.0f, 8.0f, 1.85f };
        p[15].bands[4] = { MicModel::Band::Type::peaking, 5640.0f, -7.2f, 3.00f };
        p[15].bands[5] = { MicModel::Band::Type::shelfHigh, 6203.0f, -7.5f, 0.7f };

        p[16].name = "Shure SM57";
        p[16].hpfHz = 40.0f;
        p[16].numBands = 6;
        p[16].bands[0] = { MicModel::Band::Type::shelfLow, 113.0f, -7.0f, 0.7f };
        p[16].bands[1] = { MicModel::Band::Type::peaking, 378.0f, -1.8f, 0.80f };
        p[16].bands[2] = { MicModel::Band::Type::peaking, 5467.0f, 4.1f, 1.08f };
        p[16].bands[3] = { MicModel::Band::Type::peaking, 8132.0f, -7.1f, 3.00f };
        p[16].bands[4] = { MicModel::Band::Type::peaking, 8641.0f, 8.0f, 1.99f };
        p[16].bands[5] = { MicModel::Band::Type::shelfHigh, 13611.0f, -8.0f, 0.7f };

        p[17].name = "Shure SM58";
        p[17].hpfHz = 42.0f;
        p[17].numBands = 6;
        p[17].bands[0] = { MicModel::Band::Type::shelfLow, 119.0f, -7.0f, 0.7f };
        p[17].bands[1] = { MicModel::Band::Type::peaking, 395.0f, -1.5f, 0.96f };
        p[17].bands[2] = { MicModel::Band::Type::peaking, 4158.0f, 4.1f, 1.21f };
        p[17].bands[3] = { MicModel::Band::Type::peaking, 5718.0f, 5.5f, 3.00f };
        p[17].bands[4] = { MicModel::Band::Type::peaking, 9433.0f, 8.0f, 3.00f };
        p[17].bands[5] = { MicModel::Band::Type::shelfHigh, 5000.0f, -6.5f, 0.7f };

        p[18].name = "Sony C800";
        p[18].hpfHz = 23.0f;
        p[18].numBands = 6;
        p[18].bands[0] = { MicModel::Band::Type::shelfLow, 182.0f, 0.4f, 0.7f };
        p[18].bands[1] = { MicModel::Band::Type::peaking, 1355.0f, 0.8f, 2.43f };
        p[18].bands[2] = { MicModel::Band::Type::peaking, 2439.0f, -1.5f, 3.00f };
        p[18].bands[3] = { MicModel::Band::Type::peaking, 10413.0f, 3.7f, 1.34f };
        p[18].bands[4] = { MicModel::Band::Type::peaking, 12862.0f, -8.0f, 0.56f };
        p[18].bands[5] = { MicModel::Band::Type::shelfHigh, 9051.0f, 4.8f, 0.7f };

        p[19].name = "Sony ECM670";
        p[19].hpfHz = 50.0f;
        p[19].numBands = 6;
        p[19].bands[0] = { MicModel::Band::Type::shelfLow, 113.0f, -8.0f, 0.7f };
        p[19].bands[1] = { MicModel::Band::Type::peaking, 2571.0f, -5.4f, 2.85f };
        p[19].bands[2] = { MicModel::Band::Type::peaking, 2757.0f, 5.6f, 1.93f };
        p[19].bands[3] = { MicModel::Band::Type::peaking, 8198.0f, 3.2f, 1.00f };
        p[19].bands[4] = { MicModel::Band::Type::peaking, 11807.0f, 4.1f, 2.42f };
        p[19].bands[5] = { MicModel::Band::Type::shelfHigh, 16000.0f, -0.2f, 0.7f };

        return p;
    }();
    return value;
}

} // namespace

int MicModel::numProfiles() noexcept
{
    return (int) profiles().size();
}

const MicModel::Profile& MicModel::profile (int index) noexcept
{
    const auto& all = profiles();
    return all[(size_t) std::clamp (index, 0, (int) all.size() - 1)];
}

void MicModel::prepare (double sampleRate) noexcept
{
    sr_ = sampleRate > 0.0 ? sampleRate : 48000.0;

    proximity_.setSampleRate (sr_);
    hpf_.setSampleRate (sr_);
    for (auto& band : bands_)
        band.setSampleRate (sr_);

    updateProximity();
    updateVoicing();
    reset();
}

void MicModel::reset() noexcept
{
    for (auto& v : diffHistory_) v = 0.0f;
    for (auto& v : pressureDelay_) v = 0.0f;
    historyPos_ = 0;
    pressureDelayPos_ = 0;
    proximity_.reset();
    hpf_.reset();
    for (auto& band : bands_)
        band.reset();
}

void MicModel::setEnabled (bool on) noexcept
{
    if (on == enabled_)
        return;
    enabled_ = on;

    // The delay/FIR state stays continuous (latency never jumps); only the
    // coloration filters restart, and only when they are switched back in.
    if (on)
    {
        proximity_.reset();
        hpf_.reset();
        for (auto& band : bands_)
            band.reset();
    }
}

void MicModel::setPattern (float pattern) noexcept
{
    pattern_ = std::clamp (pattern, -1.0f, 1.0f);
    updateProximity();
}

void MicModel::setDistanceCm (float cm) noexcept
{
    distanceCm_ = std::clamp (cm, 1.0f, 100.0f);
    updateProximity();
}

void MicModel::setProfile (int index) noexcept
{
    profileIndex_ = std::clamp (index, 0, numProfiles() - 1);
    updateVoicing();
}

void MicModel::setOutputGainDb (float db) noexcept
{
    outputGain_ = (float) std::pow (10.0, (double) db / 20.0);
}

void MicModel::process (const float* front, const float* back, float* out, int n) noexcept
{
    processImpl (front, back, out, n);
}

void MicModel::process (float* x, int n) noexcept
{
    processImpl (x, nullptr, x, n);
}

void MicModel::processImpl (const float* front, const float* backOrNull, float* out, int n) noexcept
{
    // Gradient blend: 0 = omni (pressure only), 0.5 = cardioid, 1 = figure-8.
    const float alpha = 0.5f * (1.0f - pattern_);

    for (int i = 0; i < n; ++i)
    {
        const float rear = backOrNull != nullptr ? backOrNull[i] : 0.0f;
        const float pressure = front[i] + rear;
        const float gradient = front[i] - rear;

        // Zero-phase directional filter (symmetric FIR) on the gradient path.
        diffHistory_[(size_t) historyPos_] = gradient;
        float filtered = 0.0f;
        int idx = historyPos_;
        for (int t = 0; t < kDirFirTaps; ++t)
        {
            filtered += kDirFir[t] * diffHistory_[(size_t) idx];
            idx = (idx == 0) ? kDirFirTaps - 1 : idx - 1;
        }
        historyPos_ = (historyPos_ + 1 == kDirFirTaps) ? 0 : historyPos_ + 1;

        // Delay the pressure path by the FIR's group delay to stay aligned.
        const float delayedPressure = pressureDelay_[(size_t) pressureDelayPos_];
        pressureDelay_[(size_t) pressureDelayPos_] = pressure;
        pressureDelayPos_ = (pressureDelayPos_ + 1 == kFirDelay) ? 0 : pressureDelayPos_ + 1;

        const float modeled = (1.0f - alpha) * delayedPressure + alpha * filtered;
        out[i] = enabled_ ? modeled : delayedPressure;
    }

    if (! enabled_)
        return;

    proximity_.process (out, n);
    hpf_.process (out, n);
    for (auto& band : bands_)
        band.process (out, n);

    if (outputGain_ != 1.0f)
        for (int i = 0; i < n; ++i)
            out[i] *= outputGain_;
}

void MicModel::updateProximity() noexcept
{
    const float metres = distanceCm_ / 100.0f;
    const float closeness = std::clamp (1.0f - metres, 0.0f, 1.0f);
    // Proximity is a pressure-gradient effect: it scales with the gradient
    // blend, not with the raw pattern value.
    const float gradientBlend = 0.5f * (1.0f - pattern_);
    const float gainDb = kMaxProximityDb * closeness * gradientBlend;
    proximity_.setShelfLow (150.0, 0.7, (double) gainDb, 1.0);
}

void MicModel::updateVoicing() noexcept
{
    const auto& p = profile (profileIndex_);
    hpf_.setHighPass ((double) p.hpfHz, 0.707);

    for (int i = 0; i < kMaxBands; ++i)
    {
        auto& band = bands_[(size_t) i];
        if (i >= p.numBands)
        {
            band.setIdentity();
            continue;
        }

        const auto& b = p.bands[i];
        switch (b.type)
        {
            case Band::Type::peaking:   band.setPeaking (b.freq, b.q, b.gainDb); break;
            case Band::Type::shelfLow:  band.setShelfLow (b.freq, b.q, b.gainDb, 1.0); break;
            case Band::Type::shelfHigh: band.setShelfHigh (b.freq, b.q, b.gainDb, 1.0); break;
        }
    }
}

} // namespace vocalprep
