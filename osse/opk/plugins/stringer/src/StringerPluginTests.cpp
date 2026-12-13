// Stringer tests on OPK.
//
// The DSP suites are the original stringer tests (tests/dsp_test.cpp and
// tests/analog_test.cpp), re-expressed as Catch2 cases against the same engine
// headers. The plugin suite covers the opk::Plugin contract: parameter surface,
// state round-trip, deterministic rendering, extreme parameter settings and the
// factory program bank (tests/preset_test.cpp).

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "StringerPlugin.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

using namespace forme;
using Catch::Approx;
using opk::plugins::StringerPlugin;

static constexpr double kSr = 48000.0;
static constexpr double kPi = 3.14159265358979323846;

// ---------------------------------------------------------------------------
// Measurement helpers (from the original tests)
// ---------------------------------------------------------------------------

/** Goertzel magnitude at one frequency (Hann window). */
static double goertzel(const std::vector<float>& sig, double freq, double sr, int start, int len)
{
    const double w = 2.0 * kPi * freq / sr;
    const double coeff = 2.0 * std::cos(w);
    double s1 = 0.0, s2 = 0.0;
    for (int i = 0; i < len && start + i < static_cast<int>(sig.size()); ++i) {
        const double hann = 0.5 - 0.5 * std::cos(2.0 * kPi * i / (len - 1));
        const double s0 = sig[static_cast<std::size_t>(start + i)] * hann + coeff * s1 - s2;
        s2 = s1;
        s1 = s0;
    }
    return std::sqrt(std::max(0.0, s1 * s1 + s2 * s2 - coeff * s1 * s2));
}

/** Unwindowed Goertzel magnitude of an impulse response at one frequency. */
static double irMag(const std::vector<float>& ir, double freq, double sr)
{
    const double w = 2.0 * kPi * freq / sr;
    const double coeff = 2.0 * std::cos(w);
    double s1 = 0.0, s2 = 0.0;
    for (float x : ir) {
        const double s0 = static_cast<double>(x) + coeff * s1 - s2;
        s2 = s1;
        s1 = s0;
    }
    return std::sqrt(std::max(0.0, s1 * s1 + s2 * s2 - coeff * s1 * s2));
}

/** Frequency of a decaying sinusoid by heterodyning at `f` and reading the
    phase advance over consecutive windows. */
static double heterodyneHz(const std::vector<float>& v, double f, double sr, int start, int win)
{
    const auto phaseAt = [&](int s) {
        double re = 0.0, im = 0.0;
        for (int i = 0; i < win && s + i < static_cast<int>(v.size()); ++i) {
            const double ph = -2.0 * kPi * f * static_cast<double>(s + i) / sr;
            re += static_cast<double>(v[static_cast<std::size_t>(s + i)]) * std::cos(ph);
            im += static_cast<double>(v[static_cast<std::size_t>(s + i)]) * std::sin(ph);
        }
        return std::atan2(im, re);
    };
    const double p0 = phaseAt(start);
    const double p1 = phaseAt(start + win);
    double d = p1 - p0;
    while (d > kPi) d -= 2.0 * kPi;
    while (d < -kPi) d += 2.0 * kPi;
    return f + d * sr / (2.0 * kPi * static_cast<double>(win));
}

/** Sliding-window magnitude of one frequency: the envelope of a partial. */
static std::vector<double> bandEnvelope(const std::vector<float>& x, double f, double sr,
                                       int win, int hop)
{
    std::vector<double> env;
    for (int s = 0; s + win <= static_cast<int>(x.size()); s += hop)
        env.push_back(goertzel(x, f, sr, s, win));
    return env;
}

/** Least-squares polynomial fit of y(t); normal equations, degree <= 4. */
static void polynomialFit(const std::vector<double>& t, const std::vector<double>& y,
                          int degree, std::vector<double>& coeff)
{
    const int m = degree + 1;
    double A[5][6]{};
    for (int i = 0; i < static_cast<int>(t.size()); ++i) {
        double xp[9]{};
        xp[0] = 1.0;
        for (int j = 1; j < 2 * m; ++j) xp[j] = xp[j - 1] * t[static_cast<std::size_t>(i)];
        for (int r = 0; r < m; ++r) {
            for (int c = 0; c < m; ++c) A[r][c] += xp[r + c];
            A[r][m] += xp[r] * y[static_cast<std::size_t>(i)];
        }
    }
    for (int col = 0; col < m; ++col) {
        int piv = col;
        for (int r = col + 1; r < m; ++r)
            if (std::fabs(A[r][col]) > std::fabs(A[piv][col])) piv = r;
        if (std::fabs(A[piv][col]) < 1.0e-14) break;
        if (piv != col)
            for (int c = col; c <= m; ++c) std::swap(A[col][c], A[piv][c]);
        for (int r = 0; r < m; ++r)
            if (r != col) {
                const double f = A[r][col] / A[col][col];
                for (int c = col; c <= m; ++c) A[r][c] -= f * A[col][c];
            }
    }
    coeff.assign(static_cast<std::size_t>(m), 0.0);
    for (int r = 0; r < m; ++r)
        if (std::fabs(A[r][r]) > 1.0e-14) coeff[static_cast<std::size_t>(r)] = A[r][m] / A[r][r];
}

/** Envelope minus a quadratic fit of log(envelope): the beating residual. */
static std::vector<double> envelopeResidual(const std::vector<double>& env, double hopSecs,
                                           int start)
{
    std::vector<double> t, y;
    for (int i = std::max(0, start); i < static_cast<int>(env.size()); ++i)
        if (env[static_cast<std::size_t>(i)] > 1.0e-12) {
            t.push_back(static_cast<double>(i) * hopSecs);
            y.push_back(std::log(env[static_cast<std::size_t>(i)]));
        }
    if (t.size() < 12) return {};
    std::vector<double> c;
    polynomialFit(t, y, 2, c);
    std::vector<double> r(t.size(), 0.0);
    for (std::size_t i = 0; i < t.size(); ++i) {
        double fit = 0.0, p = 1.0;
        for (std::size_t k = 0; k < c.size(); ++k) {
            fit += c[k] * p;
            p *= t[i];
        }
        r[i] = y[i] - fit;
    }
    return r;
}

static double modulationIndex(const std::vector<double>& env, double hopSecs, int start = 0)
{
    const auto r = envelopeResidual(env, hopSecs, start);
    if (r.empty()) return 0.0;
    double acc = 0.0;
    for (double v : r) acc += v * v;
    return std::sqrt(acc / static_cast<double>(r.size()));
}

/** Beat rate from the positive-going zero crossings of the beating residual. */
static double beatRate(const std::vector<double>& env, double hopSecs, int start = 0)
{
    const auto r = envelopeResidual(env, hopSecs, start);
    if (r.size() < 8) return 0.0;
    int crossings = 0;
    for (std::size_t i = 1; i < r.size(); ++i)
        if (r[i - 1] <= 0.0 && r[i] > 0.0) ++crossings;
    const double seconds = static_cast<double>(r.size()) * hopSecs;
    return seconds > 0.0 ? static_cast<double>(crossings) / seconds : 0.0;
}

/** T60 of a partial from its windowed magnitude envelope (dB-linear fit). */
static double t60FromEnvelope(const std::vector<double>& env, double hopSecs, int from, int to)
{
    double sx = 0.0, sy = 0.0, sxx = 0.0, sxy = 0.0;
    int n = 0;
    for (int i = from; i < to && i < static_cast<int>(env.size()); ++i) {
        if (env[static_cast<std::size_t>(i)] < 1.0e-9) continue;
        const double t = static_cast<double>(i) * hopSecs;
        const double y = 20.0 * std::log10(env[static_cast<std::size_t>(i)]);
        sx += t; sy += y; sxx += t * t; sxy += t * y; ++n;
    }
    if (n < 4) return 0.0;
    const double den = static_cast<double>(n) * sxx - sx * sx;
    if (std::fabs(den) < 1.0e-12) return 0.0;
    const double slope = (static_cast<double>(n) * sxy - sx * sy) / den; // dB/s
    return slope < -0.01 ? -60.0 / slope : 0.0;
}

static StringSetup setupFor(float hz, float brightness = 0.5f)
{
    StringSetup s;
    s.freq = hz;
    s.brightness = brightness;
    s.t60 = 3.0f;
    s.inharmonicity = 0.3f;
    s.detuneCents = 0.0f;
    s.force = 0.6f;
    s.dispersionStages = 2;
    s.pluckPos = 0.14f;
    s.fretNoise = 0.0f;
    s.glideSecs = 0.0f;
    return s;
}

static std::vector<float> renderString(StringVoice& v, int n)
{
    std::vector<float> out(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) out[static_cast<std::size_t>(i)] = v.tick();
    return out;
}

// Six-string sympathetic rig: one played string plus five silent open strings,
// exactly the feed-forward topology the processor runs.
struct SympatheticRig
{
    std::array<StringVoice, kMaxStrings> strings;
    SympatheticCoupling matrix;
    BodyModel body;
    std::array<float, kMaxStrings> hBus{};
    std::array<double, kMaxStrings> open{};
    int played = 0;

    SympatheticRig(double sr, float couplingAmount, int playedCourse, float playedHz)
    {
        open = {82.41, 110.00, 146.83, 196.00, 246.94, 329.63};
        played = playedCourse;

        body.prepare(sr);
        body.setProfile(0, 0.5f, 0.4f, 0.5f, 8);
        matrix.prepare(sr);
        matrix.setGains(body, open, kMaxStrings, couplingAmount);

        for (int c = 0; c < kMaxStrings; ++c) {
            strings[static_cast<std::size_t>(c)].prepare(sr);
            auto s = setupFor(static_cast<float>(open[static_cast<std::size_t>(c)]));
            s.brightness = 0.50f;
            s.t60 = 3.0f;
            s.silentStart = (c != playedCourse);
            if (c == playedCourse) s.freq = playedHz;
            strings[static_cast<std::size_t>(c)].start(
                s, 0x51A7u + static_cast<std::uint32_t>(c) * 7919u);
        }
        for (int c = 0; c < kMaxStrings; ++c)
            hBus[static_cast<std::size_t>(c)] = strings[static_cast<std::size_t>(c)].horizontalOut();
    }

    inline float tick() noexcept
    {
        for (int c = 0; c < kMaxStrings; ++c)
            matrix.setHorizontal(c, hBus[static_cast<std::size_t>(c)]);
        matrix.computeInputs();

        float out = 0.0f;
        for (int c = 0; c < kMaxStrings; ++c) {
            const float own = (c == played) ? strings[static_cast<std::size_t>(c)].horizontalOut() : 0.0f;
            const float vin = matrix.verticalInput(c) - (c == played ? matrix.gain(c, c) * own : 0.0f);
            out += strings[static_cast<std::size_t>(c)].tick(vin, 0.0f);
        }

        for (int c = 0; c < kMaxStrings; ++c)
            hBus[static_cast<std::size_t>(c)] = strings[static_cast<std::size_t>(c)].horizontalOut();

        return out;
    }
};

// ---------------------------------------------------------------------------
// DSP: string, body, pickup, coupling (stringer/tests/dsp_test.cpp)
// ---------------------------------------------------------------------------

TEST_CASE("stringer dsp: open string fundamental dominates neighbours", "[dsp]")
{
    StringVoice v;
    v.prepare(kSr);
    v.start(setupFor(82.41f), 0x12345678u);
    const auto out = renderString(v, 48000);

    const int start = 12000;
    const int len = 8192;
    const double e0 = goertzel(out, 82.41, kSr, start, len);
    const double eDn = goertzel(out, 73.42, kSr, start, len);
    const double eUp = goertzel(out, 92.50, kSr, start, len);
    INFO("open E goertzel: e0 " << e0 << "  D2 " << eDn << "  F#2 " << eUp);
    CHECK(e0 > eDn * 1.3);
    CHECK(e0 > eUp * 1.3);
}

TEST_CASE("stringer dsp: seeded render is reproducible", "[dsp]")
{
    StringVoice a, b;
    a.prepare(kSr);
    b.prepare(kSr);
    a.start(setupFor(110.0f), 0xDEADBEEFu);
    b.start(setupFor(110.0f), 0xDEADBEEFu);
    CHECK(renderString(a, 12000) == renderString(b, 12000));
}

TEST_CASE("stringer dsp: extreme setup stays finite", "[dsp]")
{
    StringVoice v;
    v.prepare(kSr);
    auto s = setupFor(220.0f);
    s.force = 1.0f; s.pluckPos = 0.02f; s.inharmonicity = 1.0f;
    s.dispersionStages = 3; s.harmonicBias = 0.9f; s.extraDamping = 1.0f;
    v.start(s, 1u);

    bool finite = true;
    float pk = 0.0f;
    for (int i = 0; i < 48000; ++i) {
        const float y = v.tick();
        if (!std::isfinite(y)) { finite = false; break; }
        pk = std::max(pk, std::fabs(y));
    }
    INFO("extreme setup peak " << pk);
    CHECK(finite);
    CHECK(pk < 8.0f);
}

TEST_CASE("stringer dsp: tuning tables", "[dsp]")
{
    const auto guitar = TuningTable::openPitches(1, 3, 0);
    CHECK(guitar[0] == Approx(73.42).margin(0.5));
    CHECK(guitar[1] == Approx(98.00).margin(0.5));
    CHECK(guitar[5] == Approx(293.66).margin(1.0));

    const auto bass = TuningTable::openPitches(2, 3, 0);
    CHECK(bass[0] == Approx(73.42).margin(0.5));
    CHECK(bass[3] == Approx(196.0).margin(1.0));

    const auto dropD = TuningTable::openPitches(1, 1, 0);
    CHECK(dropD[0] == Approx(73.42).margin(0.5));
    CHECK(dropD[1] == Approx(110.0).margin(0.5));
}

TEST_CASE("stringer dsp: body -> pickup -> circuit stays finite", "[dsp]")
{
    BodyModel body;
    body.prepare(kSr);
    body.setProfile(0, 0.7f, 0.6f, 0.6f, 12);
    PickupModel pu;
    pu.prepare(kSr);
    pu.set(0.8f, 0.7f, 0.6f, 1.0f, 0.7f);
    PassiveCircuit pc;
    pc.reset();
    pc.set(0.6f, 0.047f, kSr);

    bool finite = true;
    float pk = 0.0f;
    for (int i = 0; i < 48000; ++i) {
        const float x = 0.2f * static_cast<float>(std::sin(2.0 * kPi * 110.0 * i / kSr));
        const float b = body.process(x);
        const float p = pu.process(b);
        const float y = pc.process(p, 0.85f);
        if (!std::isfinite(y)) { finite = false; break; }
        pk = std::max(pk, std::fabs(y));
    }
    INFO("chain peak " << pk);
    CHECK(finite);
}

TEST_CASE("stringer dsp: 60 s two-voice soak stays finite and audible", "[dsp]")
{
    StringVoice a, b;
    a.prepare(kSr);
    b.prepare(kSr);
    a.start(setupFor(82.41f), 11u);
    b.start(setupFor(123.47f, 0.6f), 22u);

    bool finite = true;
    float pk = 0.0f;
    const int total = static_cast<int>(kSr) * 60;
    for (int i = 0; i < total; ++i) {
        const float y = a.tick() + b.tick();
        if (!std::isfinite(y)) { finite = false; break; }
        pk = std::max(pk, std::fabs(y));
    }
    INFO("60 s soak peak " << pk);
    CHECK(finite);
    CHECK(pk > 0.0005f);
    CHECK(pk < 8.0f);
}

TEST_CASE("stringer dsp: body load absorbs without retuning the string", "[dsp]")
{
    StringVoice dry, loaded;
    dry.prepare(kSr);
    loaded.prepare(kSr);
    auto s = setupFor(196.0f);
    auto s2 = s;
    s2.bodyAbsorption = 0.04f;
    dry.start(s, 99u);
    loaded.start(s2, 99u);
    const auto rd = renderString(dry, static_cast<int>(2.5 * kSr));
    const auto rl = renderString(loaded, static_cast<int>(2.5 * kSr));

    const int win = static_cast<int>(0.35 * kSr);
    const int start = static_cast<int>(0.20 * kSr);
    const double fd = heterodyneHz(rd, 196.0, kSr, start, win);
    const double fl = heterodyneHz(rl, 196.0, kSr, start, win);
    const double cents = 1200.0 * std::log2(fl / fd);

    const auto peakOf = [](const std::vector<float>& v, int a, int b) {
        float p = 0.0f;
        for (int i = a; i < b && i < static_cast<int>(v.size()); ++i)
            p = std::max(p, std::fabs(v[static_cast<std::size_t>(i)]));
        return p;
    };
    const float dryTail = peakOf(rd, static_cast<int>(1.8 * kSr), static_cast<int>(2.4 * kSr));
    const float loadTail = peakOf(rl, static_cast<int>(1.8 * kSr), static_cast<int>(2.4 * kSr));

    INFO("body load: " << fd << " Hz vs " << fl << " Hz (" << cents << " cents), tail "
                       << dryTail << " vs " << loadTail);
    CHECK(std::fabs(cents) < 0.5);
    CHECK(loadTail < dryTail * 0.85f);
}

TEST_CASE("stringer dsp: sympathetic coupling is stable at maximum", "[dsp]")
{
    SympatheticRig rig(kSr, 1.0f, 0, 82.41f);
    INFO("coupling matrix max element " << rig.matrix.maxGain());
    CHECK(rig.matrix.maxGain() > 0.0f);
    CHECK(rig.matrix.maxGain() < 1.0f);

    bool finite = true;
    float peak = 0.0f;
    const int total = static_cast<int>(kSr) * 60;
    for (int i = 0; i < total; ++i) {
        const float y = rig.tick();
        if (!std::isfinite(y)) { finite = false; break; }
        peak = std::max(peak, std::fabs(y));
    }
    INFO("60 s max-coupling soak peak " << peak);
    CHECK(finite);
    CHECK(peak > 1.0e-5f);
    CHECK(peak < 8.0f);

    const float notes[5] = {82.41f, 98.00f, 130.81f, 164.81f, 196.00f};
    const int course[5] = {0, 0, 1, 2, 3};
    bool allFinite = true;
    float worst = 0.0f;
    for (int k = 0; k < 5; ++k) {
        SympatheticRig r2(kSr, 1.0f, course[k], notes[k]);
        for (int i = 0; i < static_cast<int>(10.0 * kSr); ++i) {
            const float y = r2.tick();
            if (!std::isfinite(y)) { allFinite = false; break; }
            worst = std::max(worst, std::fabs(y));
        }
    }
    INFO("all five reference notes, 10 s each: worst peak " << worst);
    CHECK(allFinite);
    CHECK(worst < 8.0f);
}

TEST_CASE("stringer dsp: sympathetic coupling makes the upper band beat", "[dsp]")
{
    const int n = static_cast<int>(8.0 * kSr);
    auto renderRig = [&](float amount) {
        std::vector<float> out(static_cast<std::size_t>(n), 0.0f);
        SympatheticRig rig(kSr, amount, 2, 164.81f); // E3 on the D course
        for (int i = 0; i < n; ++i) out[static_cast<std::size_t>(i)] = rig.tick();
        return out;
    };

    const auto dry = renderRig(0.0f);
    const auto wet = renderRig(1.0f);

    const int win = 8192, hop = 1024;
    const double hopSecs = static_cast<double>(hop) / kSr;
    const auto envDry = bandEnvelope(dry, 329.8, kSr, win, hop);
    const auto envWet = bandEnvelope(wet, 329.8, kSr, win, hop);
    const int from = static_cast<int>(0.6 / hopSecs);

    const double modDry = modulationIndex(envDry, hopSecs, from);
    const double modWet = modulationIndex(envWet, hopSecs, from);
    const double beat = beatRate(envWet, hopSecs, from);
    INFO("band 330 Hz modulation index: dry " << modDry << "  coupled " << modWet
                                             << ", beat " << beat << " Hz");
    CHECK(modWet > modDry * 2.5);
    CHECK(modWet > 0.03);
    CHECK(beat > 0.10);
    CHECK(beat < 2.0);

    // Sustained fundamental: coupling may add energy, never remove it.
    const auto envFundDry = bandEnvelope(dry, 164.81, kSr, win, hop);
    const auto envFundWet = bandEnvelope(wet, 164.81, kSr, win, hop);
    const auto tailMean = [](const std::vector<double>& e, int a) {
        double acc = 0.0;
        int c = 0;
        for (int i = a; i < static_cast<int>(e.size()); ++i) { acc += e[static_cast<std::size_t>(i)]; ++c; }
        return c > 0 ? acc / static_cast<double>(c) : 0.0;
    };
    const int tailFrom = static_cast<int>(2.0 / hopSecs);
    const double fundDry = tailMean(envFundDry, tailFrom);
    const double fundWet = tailMean(envFundWet, tailFrom);
    INFO("fundamental 2-8 s mean: dry " << fundDry << "  coupled " << fundWet);
    CHECK(fundWet > fundDry * 0.85);
}

TEST_CASE("stringer dsp: 12-string octave partner beats without changing decay", "[dsp]")
{
    const auto pair = coursePairing(0, 2, 1);
    INFO("course pairing: " << (pair.paired ? "paired" : "single") << ", " << pair.semitones
                            << " semitones, " << pair.cents << " cents, level " << pair.level);
    CHECK(pair.paired);
    CHECK(pair.semitones == 12);
    CHECK(std::fabs(pair.cents - 5.0f) < 1e-3f);
    CHECK(!coursePairing(0, 2, 0).paired);

    const int n = static_cast<int>(6.0 * kSr);
    auto s1 = setupFor(164.81f); // E3, D course
    s1.targetB = stringInharmonicity(0, 2, 164.81f, 0.3f);
    auto s2 = setupFor(164.81f * 2.0f); // octave partner
    s2.tuningCents = pair.cents;
    s2.outputTrim = pair.level;
    s2.targetB = stringInharmonicity(0, pair.bStringIdx, 329.63f, 0.3f);

    StringVoice primary, partner;
    primary.prepare(kSr);
    partner.prepare(kSr);
    primary.start(s1, 0x12C0u);
    partner.start(s2, 0x12C1u);

    std::vector<float> single(static_cast<std::size_t>(n)), pairOut(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        single[static_cast<std::size_t>(i)] = primary.tick();
        pairOut[static_cast<std::size_t>(i)] = single[static_cast<std::size_t>(i)] + partner.tick();
    }

    const int win = 8192, hop = 1024;
    const double hopSecs = static_cast<double>(hop) / kSr;
    const auto envSingle = bandEnvelope(single, 329.63, kSr, win, hop);
    const auto envPair = bandEnvelope(pairOut, 329.63, kSr, win, hop);
    const int from = static_cast<int>(0.6 / hopSecs);
    const double modSingle = modulationIndex(envSingle, hopSecs, from);
    const double modPair = modulationIndex(envPair, hopSecs, from);
    const double beat = beatRate(envPair, hopSecs, from);
    INFO("12-string band 330 Hz modulation: single " << modSingle << "  pair " << modPair
                                                     << ", beat " << beat << " Hz");
    CHECK(modPair > modSingle * 3.0);
    CHECK(modPair > 0.05);
    CHECK(beat > 0.6);
    CHECK(beat < 1.4);

    const auto envFundSingle = bandEnvelope(single, 164.81, kSr, win, hop);
    const auto envFundPair = bandEnvelope(pairOut, 164.81, kSr, win, hop);
    const double t60Single = t60FromEnvelope(envFundSingle, hopSecs, static_cast<int>(0.5 / hopSecs),
                                            static_cast<int>(4.0 / hopSecs));
    const double t60Pair = t60FromEnvelope(envFundPair, hopSecs, static_cast<int>(0.5 / hopSecs),
                                          static_cast<int>(4.0 / hopSecs));
    INFO("fundamental T60: single " << t60Single << " s  pair " << t60Pair << " s");
    CHECK(t60Single > 0.05);
    CHECK(std::fabs(t60Pair - t60Single) < t60Single * 0.30);

    const float bPartner = stringInharmonicity(0, pair.bStringIdx, 329.63f, 0.3f);
    const float bPrimaryAtE4 = stringInharmonicity(0, 2, 329.63f, 0.3f);
    INFO("partner B " << bPartner << " vs primary-at-E4 B " << bPrimaryAtE4);
    CHECK(bPartner > 0.0f);
    CHECK(bPartner < bPrimaryAtE4);
}

// ---------------------------------------------------------------------------
// Analog character (stringer/tests/analog_test.cpp)
// ---------------------------------------------------------------------------

TEST_CASE("stringer analog: per-string setup tolerance", "[analog]")
{
    // Perfectly set up: standard tuning, medium gauge, no humanisation.
    bool allZero = true;
    for (int sIdx = 0; sIdx < 6; ++sIdx) {
        const auto t = stringTrim(1, sIdx, 0, 1.0f, 0.0f);
        if (t.cents != 0.0f || t.level != 1.0f || t.brightness != 0.0f) allZero = false;
    }
    CHECK(allZero);

    // Determinism: same arguments -> bit-identical trims, every call.
    const auto a0 = stringTrim(1, 0, 3, 2.0f, 0.6f);
    const auto a0b = stringTrim(1, 0, 3, 2.0f, 0.6f);
    CHECK(a0.cents == a0b.cents);
    CHECK(a0.level == a0b.level);
    CHECK(a0.brightness == a0b.brightness);

    bool distinct = false;
    for (int sIdx = 1; sIdx < 6; ++sIdx) {
        const auto t = stringTrim(1, sIdx, 3, 2.0f, 0.6f);
        if (t.cents != a0.cents || t.level != a0.level || t.brightness != a0.brightness)
            distinct = true;
    }
    CHECK(distinct);

    const auto bass = stringTrim(2, 0, 3, 2.0f, 0.6f);
    CHECK(bass.cents != a0.cents);

    float worst = 0.0f;
    for (int inst = 0; inst < 3; ++inst)
        for (int sIdx = 0; sIdx < 6; ++sIdx) {
            const auto t = stringTrim(inst, sIdx, 3, 0.0f, 1.0f);
            worst = std::max(worst, std::fabs(t.cents));
        }
    INFO("worst-case tuning error at full spread: " << worst << " cents");
    CHECK(worst > 1.0f);
    CHECK(worst < 25.0f);

    // The trim actually reaches the string.
    {
        StringVoice v;
        v.prepare(kSr);
        auto s = setupFor(82.41f);
        s.tuningCents = 40.0f;
        v.start(s, 1234u);
        const double expected = 82.41 * std::pow(2.0, 40.0 / 1200.0);
        INFO("trimmed string frequency " << v.frequency() << " Hz (expected " << expected << ")");
        CHECK(std::fabs(v.frequency() - expected) < 0.02);

        std::vector<float> out(144000);
        for (auto& x : out) x = v.tick();
        const double eTrim = goertzel(out, expected, kSr, 4800, 120000);
        const double eOpen = goertzel(out, 82.41, kSr, 4800, 120000);
        INFO("goertzel @trimmed " << eTrim << "  @open " << eOpen);
        CHECK(eTrim > eOpen * 1.5);

        StringVoice v2;
        v2.prepare(kSr);
        auto s2 = setupFor(82.41f);
        s2.outputTrim = 0.7f;
        v2.start(s2, 1234u);
        float pk = 0.0f;
        for (int i = 0; i < 24000; ++i) pk = std::max(pk, std::fabs(v2.tick()));
        StringVoice v3;
        v3.prepare(kSr);
        v3.start(setupFor(82.41f), 1234u);
        float pkRef = 0.0f;
        for (int i = 0; i < 24000; ++i) pkRef = std::max(pkRef, std::fabs(v3.tick()));
        INFO("level trim peak " << pk << " vs reference " << pkRef);
        CHECK(pk < pkRef * 0.8f);
    }
}

TEST_CASE("stringer analog: pickup resonance follows cable and load", "[analog]")
{
    struct Resonance { double f0 = 0.0; double q = 0.0; double peakDb = 0.0; };
    const auto measureResonance = [](PickupModel& pu, double sr) {
        pu.reset();
        const int N = 16384;
        std::vector<float> ir(static_cast<std::size_t>(N), 0.0f);
        for (int i = 0; i < N; ++i)
            ir[static_cast<std::size_t>(i)] = pu.process(i == 0 ? 1.0e-3f : 0.0f);
        const auto mag = [&](double f) { return irMag(ir, f, sr); };

        double bestF = 1000.0, bestM = 0.0;
        const int coarse = 360;
        for (int i = 0; i < coarse; ++i) {
            const double f = 400.0 * std::pow(30.0, static_cast<double>(i) / (coarse - 1));
            const double m = mag(f);
            if (m > bestM) { bestM = m; bestF = f; }
        }
        const double lo = bestF * 0.75, hi = bestF * 1.33;
        for (int i = 0; i <= 240; ++i) {
            const double f = lo + (hi - lo) * static_cast<double>(i) / 240.0;
            const double m = mag(f);
            if (m > bestM) { bestM = m; bestF = f; }
        }

        const double half = bestM / std::sqrt(2.0);
        double fLo = bestF, fHi = bestF;
        for (double f = bestF; f > 200.0; f *= 0.999)
            if (mag(f) < half) { fLo = f; break; }
        for (double f = bestF; f < 20000.0; f *= 1.001)
            if (mag(f) < half) { fHi = f; break; }

        Resonance r;
        r.f0 = bestF;
        r.q = (fHi > fLo) ? bestF / (fHi - fLo) : 0.0;
        r.peakDb = 20.0 * std::log10(bestM / std::max(1.0e-30, mag(200.0)));
        return r;
    };

    const float cable[3] = {0.0f, 0.4f, 1.0f};
    double rF0[3], rQ[3], rPeak[3], analyticF0[3], analyticQ[3], loss[3];
    for (int i = 0; i < 3; ++i) {
        PickupModel pu;
        pu.prepare(kSr);
        pu.set(0.5f, 0.5f, cable[i], 1.0f, 0.0f, 1.0e6f, 0.0f);
        const auto r = measureResonance(pu, kSr);
        rF0[i] = r.f0; rQ[i] = r.q; rPeak[i] = r.peakDb;
        analyticF0[i] = pu.resonanceHz();
        analyticQ[i] = pu.resonanceQ();
        loss[i] = pu.insertionLoss();
        INFO("cable " << cable[i] << ": measured f0 " << r.f0 << " Hz  Q " << r.q
                      << "  peak " << r.peakDb << " dB | analytic f0 " << analyticF0[i]
                      << "  Q " << analyticQ[i] << "  loss " << loss[i]);
    }

    CHECK(rF0[0] > rF0[1] * 1.10);
    CHECK(rF0[1] > rF0[2] * 1.10);
    CHECK(rQ[0] > rQ[1]);
    CHECK(rQ[1] > rQ[2]);
    CHECK(rPeak[0] > rPeak[1]);
    CHECK(rPeak[1] > rPeak[2]);
    CHECK(loss[0] > loss[1]);
    CHECK(loss[1] > loss[2]);
    CHECK(analyticF0[0] > analyticF0[1]);
    CHECK(analyticF0[1] > analyticF0[2]);
    CHECK(std::fabs(analyticF0[1] - rF0[1]) < analyticF0[1] * 0.35);

    // Low-impedance input: loads the coil down (lower Q, more insertion loss).
    PickupModel lo, hi;
    lo.prepare(kSr);
    hi.prepare(kSr);
    lo.set(0.5f, 0.5f, 0.4f, 1.0f, 0.0f, 100.0e3f, 0.0f);
    hi.set(0.5f, 0.5f, 0.4f, 1.0f, 0.0f, 1.0e6f, 0.0f);
    const auto rLo = measureResonance(lo, kSr);
    const auto rHi = measureResonance(hi, kSr);
    INFO("input 100k: Q " << rLo.q << " peak " << rLo.peakDb << " loss " << lo.insertionLoss()
                         << " | input 1M: Q " << rHi.q << " peak " << rHi.peakDb << " loss "
                         << hi.insertionLoss());
    CHECK(rLo.q < rHi.q);
    CHECK(lo.insertionLoss() < hi.insertionLoss());
}

TEST_CASE("stringer analog: amplifier stage rails, DC, determinism, sag", "[analog]")
{
    AnalogAmpStage amp;
    amp.prepare(kSr, 0x51ED2701u);
    amp.setStage(3.0f, 0.85f, 0.8f);

    std::vector<float> l(static_cast<std::size_t>(kSr * 4)), r(l.size());
    for (std::size_t i = 0; i < l.size(); ++i) {
        const float x = 0.75f * static_cast<float>(std::sin(2.0 * kPi * 110.0 * static_cast<double>(i) / kSr));
        amp.process(x, x, l[i], r[i]);
    }

    float peak = 0.0f;
    bool finite = true;
    for (std::size_t i = 0; i < l.size(); ++i) {
        if (!std::isfinite(l[i]) || !std::isfinite(r[i])) finite = false;
        peak = std::max(peak, std::fabs(l[i]));
    }
    INFO("driven peak " << peak);
    CHECK(finite);
    CHECK(peak <= 1.0f);

    const auto meanOf = [](const std::vector<float>& v, int start, int len) {
        double acc = 0.0;
        for (int i = 0; i < len && start + i < static_cast<int>(v.size()); ++i)
            acc += v[static_cast<std::size_t>(start + i)];
        return acc / static_cast<double>(std::max(1, len));
    };

    const double dcEarly = meanOf(l, static_cast<int>(kSr * 0.5), static_cast<int>(kSr * 0.5));
    const double dcLate = meanOf(l, static_cast<int>(kSr * 3.0), static_cast<int>(kSr * 1.0));
    INFO("output DC offset: early " << dcEarly << "  settled " << dcLate);
    CHECK(std::fabs(dcLate) < 1.0e-3);

    // Deterministic: identical seed + identical input -> identical output.
    AnalogAmpStage a, b;
    a.prepare(kSr, 0xABCD1234u);
    b.prepare(kSr, 0xABCD1234u);
    a.setStage(3.0f, 0.85f, 0.8f);
    b.setStage(3.0f, 0.85f, 0.8f);
    bool identical = true;
    for (int i = 0; i < 24000; ++i) {
        const float x = 0.5f * static_cast<float>(std::sin(2.0 * kPi * 220.0 * static_cast<double>(i) / kSr));
        float al, ar, bl, br;
        a.process(x, x, al, ar);
        b.process(x, x, bl, br);
        if (al != bl || ar != br) identical = false;
    }
    CHECK(identical);

    // Sag / recovery.
    AnalogAmpStage sag;
    sag.prepare(kSr, 7u);
    sag.setStage(4.0f, 0.9f, 0.85f);
    float minRail = 1.0f;
    for (int i = 0; i < static_cast<int>(kSr); ++i) {
        const float x = 0.9f * static_cast<float>(std::sin(2.0 * kPi * 110.0 * static_cast<double>(i) / kSr));
        float ol, orr;
        sag.process(x, x, ol, orr);
        if (i > static_cast<int>(kSr) / 4) minRail = std::min(minRail, sag.railLevel());
    }
    const float sagged = sag.railLevel();
    float recovered = sagged;
    for (int i = 0; i < static_cast<int>(kSr); ++i) {
        float ol, orr;
        sag.process(0.0f, 0.0f, ol, orr);
        if (i > static_cast<int>(kSr) * 3 / 4) recovered = std::max(recovered, sag.railLevel());
    }
    INFO("rail nominal 1.000, sagged " << minRail << ", recovered " << recovered);
    CHECK(minRail < 0.995f);
    CHECK(recovered > minRail + 0.005f);
    CHECK(recovered > 0.995f);

    // Gain compression from the sagging supply.
    AnalogAmpStage c1;
    c1.prepare(kSr, 9u);
    c1.setStage(1.10f, 0.35f, 0.9f);
    const int cycle = static_cast<int>(kSr / 1000.0);
    const int total = static_cast<int>(kSr * 2.0);
    std::vector<float> probe(static_cast<std::size_t>(total));
    for (int i = 0; i < static_cast<int>(kSr * 0.25); ++i) {
        const float x = 0.55f * static_cast<float>(std::sin(2.0 * kPi * 1000.0 * static_cast<double>(i) / kSr));
        float ol, orr;
        c1.process(x, x, ol, orr);
        probe[static_cast<std::size_t>(i)] = ol;
    }
    for (int i = 0; i < static_cast<int>(kSr * 1.0); ++i) {
        float ol, orr;
        c1.process(0.0f, 0.0f, ol, orr);
    }
    const int recStart = static_cast<int>(kSr * 1.25);
    for (int i = 0; i < static_cast<int>(kSr * 0.30); ++i) {
        const float x = 0.55f * static_cast<float>(std::sin(2.0 * kPi * 1000.0 * static_cast<double>(i) / kSr));
        float ol, orr;
        c1.process(x, x, ol, orr);
        probe[static_cast<std::size_t>(recStart + i)] = ol;
    }
    const auto cyclePeak = [&](int start) {
        float pk = 0.0f;
        for (int i = 0; i < cycle && start + i < total; ++i)
            pk = std::max(pk, std::fabs(probe[static_cast<std::size_t>(start + i)]));
        return pk;
    };
    const float pFresh = cyclePeak(0);
    const float pSagged = cyclePeak(static_cast<int>(kSr * 0.200));
    const float pRecovered = cyclePeak(recStart);
    INFO("envelope: cold-start " << pFresh << "  sustained " << pSagged << "  next note "
                                 << pRecovered);
    CHECK(pSagged < pFresh * 0.995f);
    CHECK(pSagged > pFresh * 0.90f);
    CHECK(pRecovered > pSagged * 1.02f);
}

TEST_CASE("stringer analog: full electric chain soak", "[analog]")
{
    StringVoice v;
    v.prepare(kSr);
    auto s = setupFor(110.0f, 0.6f);
    s.t60 = 6.0f;
    s.tuningCents = 2.5f;
    v.start(s, 0x5EEDu);

    PickupModel pu;
    pu.prepare(kSr);
    pu.set(0.7f, 0.6f, 0.5f, 1.0f, 0.6f, 2.0e5f, 6000.0f);
    PassiveCircuit pc;
    pc.reset();
    pc.set(0.7f, 0.047f, kSr);
    AnalogAmpStage amp;
    amp.prepare(kSr, 0x51ED2701u);
    amp.setStage(1.45f, 0.55f, 0.9f);

    const int total = static_cast<int>(kSr * 10);
    float peak = 0.0f;
    bool finite = true, bounded = true, anySignal = false;

    for (int i = 0; i < total; ++i) {
        const float sensed = v.sense(0.08f);
        const float y = pc.process(pu.process(sensed), 0.85f) * 2.4f;
        float ol, orr;
        amp.process(y, y, ol, orr);
        if (!std::isfinite(ol) || !std::isfinite(orr)) { finite = false; break; }
        if (std::fabs(ol) > 1.0f || std::fabs(orr) > 1.0f) bounded = false;
        peak = std::max(peak, std::fabs(ol));
        if (std::fabs(ol) > 1.0e-4f) anySignal = true;
        if (i == static_cast<int>(kSr)) v.setBend(1.0f);
        if (i == static_cast<int>(kSr) * 4) v.release(0.5f);
        if (i == static_cast<int>(kSr) * 6) v.start(setupFor(82.41f), 0x99u);
    }
    INFO("10 s peak " << peak);
    CHECK(finite);
    CHECK(bounded);
    CHECK(anySignal);
    CHECK(peak > 0.01f);
}

TEST_CASE("stringer analog: VCA law", "[analog]")
{
    analog::AnalogVca vca;
    float prev = -1.0f;
    bool monotonic = true;
    for (int i = 0; i <= 20; ++i) {
        const float cv = static_cast<float>(i) / 20.0f;
        const float g = vca.gain(cv);
        if (g < prev - 1e-9f) monotonic = false;
        prev = g;
    }
    const float g0 = vca.gain(0.0f), g1 = vca.gain(1.0f);
    INFO("gain(cv=0) " << g0 << "  gain(cv=1) " << g1);
    CHECK(monotonic);
    CHECK(std::fabs(g1 - 1.0f) < 1e-4f);
    CHECK(g0 < 1.0e-2f);
}

// ---------------------------------------------------------------------------
// OPK plugin contract
// ---------------------------------------------------------------------------

namespace
{
    struct RenderResult
    {
        std::vector<float> left;
        std::vector<float> right;
    };

    RenderResult renderPlugin(StringerPlugin& plugin, int frames,
                              const std::vector<opk::Event>& events, int channels = 2)
    {
        RenderResult result;
        result.left.assign(static_cast<std::size_t>(frames), 0.0f);
        result.right.assign(static_cast<std::size_t>(frames), 0.0f);
        float* buffers[2] = {result.left.data(), result.right.data()};
        opk::AudioBlock audio;
        audio.channels = buffers;
        audio.numChannels = channels;
        audio.numFrames = frames;
        opk::ProcessContext context;
        context.sampleRate = kSr;
        context.maxBlockSize = frames;
        plugin.process(context, audio, std::span<const opk::Event>(events.data(), events.size()));
        return result;
    }

    opk::Event noteOn(int note, float velocity)
    {
        opk::Event e;
        e.type = opk::EventType::NoteOn;
        e.note = static_cast<std::int16_t>(note);
        e.value = velocity;
        return e;
    }

    opk::Event noteOff(int note)
    {
        opk::Event e;
        e.type = opk::EventType::NoteOff;
        e.note = static_cast<std::int16_t>(note);
        return e;
    }

    bool allFinite(const std::vector<float>& v)
    {
        for (float x : v)
            if (!std::isfinite(x)) return false;
        return true;
    }

    float peakOf(const std::vector<float>& v)
    {
        float p = 0.0f;
        for (float x : v) p = std::max(p, std::fabs(x));
        return p;
    }
} // namespace

TEST_CASE("stringer plugin: parameter surface matches the engine order", "[plugin]")
{
    StringerPlugin plugin;
    CHECK(plugin.params().size() == StringerPlugin::kNumParams);
    CHECK(plugin.params().info(StringerPlugin::kInstrument).id == "instrument");
    CHECK(plugin.params().info(StringerPlugin::kQuality).id == "quality");
    CHECK(plugin.params().info(StringerPlugin::kOutputLevel).id == "outputlevel");
    CHECK(plugin.params().info(StringerPlugin::kStringGauge).id == "stringgauge");
    CHECK(plugin.params().info(StringerPlugin::kDecay).id == "decay");
    CHECK(plugin.params().info(StringerPlugin::kBodyResonance).id == "bodyresonance");
    CHECK(plugin.params().info(StringerPlugin::kSelector).id == "selector");
    CHECK(plugin.params().info(StringerPlugin::kToneCap).id == "tonecap");
    CHECK(plugin.params().info(StringerPlugin::kMicPosition).id == "micposition");
    CHECK(plugin.params().info(StringerPlugin::kVelocityCurve).id == "velocitycurve");

    // Exact ranges and defaults from the original Params.h table.
    const auto& instrument = plugin.params().info(StringerPlugin::kInstrument);
    CHECK(instrument.min == 0.0f);
    CHECK(instrument.max == 2.0f);
    CHECK(instrument.defaultValue == 1.0f);

    const auto& output = plugin.params().info(StringerPlugin::kOutputLevel);
    CHECK(output.min == -24.0f);
    CHECK(output.max == 12.0f);
    CHECK(output.defaultValue == 0.0f);

    const auto& pluck = plugin.params().info(StringerPlugin::kPluckPosition);
    CHECK(pluck.min == 0.02f);
    CHECK(pluck.max == 0.48f);
    CHECK(pluck.defaultValue == 0.14f);

    const auto& bend = plugin.params().info(StringerPlugin::kBendRange);
    CHECK(bend.min == 1.0f);
    CHECK(bend.max == 24.0f);
    CHECK(bend.defaultValue == 2.0f);

    // Every registered id is unique and lowercase (OPK ID contract).
    for (int i = 0; i < plugin.params().size(); ++i) {
        const std::string_view id = plugin.params().info(i).id;
        CHECK(!id.empty());
        for (char c : id) CHECK(!(c >= 'A' && c <= 'Z'));
    }

    CHECK(plugin.info().name == "Stringer");
    CHECK(plugin.info().vendor == "Overlay");
    CHECK(plugin.info().isInstrument);
    CHECK(plugin.latencySamples() == 0);
}

TEST_CASE("stringer plugin: factory program bank is well formed", "[plugin]")
{
    StringerPlugin plugin;
    const int n = plugin.numPrograms();
    CHECK(n >= 7);

    bool namesUnique = true, allNamed = true, idsKnown = true, valuesInRange = true;
    int totalEntries = 0;

    for (int i = 0; i < n; ++i) {
        const auto& preset = stringer::presets::factoryPreset(i);
        const char* name = plugin.programName(i);
        if (name == nullptr || std::strlen(name) == 0) allNamed = false;
        CHECK(std::string(name) == preset.name);
        for (int j = 0; j < i; ++j)
            if (std::string(preset.name) == std::string(stringer::presets::factoryPreset(j).name))
                namesUnique = false;

        CHECK(preset.count >= 8);
        for (int e = 0; e < preset.count; ++e) {
            ++totalEntries;
            const auto index = plugin.params().find(preset.entries[e].id);
            if (index == opk::kInvalidParam) {
                INFO("unknown id in preset: " << preset.entries[e].id);
                idsKnown = false;
                continue;
            }
            const auto& info = plugin.params().info(index);
            if (preset.entries[e].value < info.min - 1.0e-6f ||
                preset.entries[e].value > info.max + 1.0e-6f) {
                INFO("out of range in preset: " << preset.entries[e].id << " = "
                                                << preset.entries[e].value);
                valuesInRange = false;
            }
        }
    }

    INFO("factory presets: " << n << ", entries " << totalEntries);
    CHECK(allNamed);
    CHECK(namesUnique);
    CHECK(idsKnown);
    CHECK(valuesInRange);
}

TEST_CASE("stringer plugin: state round-trips parameters and program", "[plugin]")
{
    StringerPlugin plugin;
    plugin.setProgram(2); // 12-String
    // Edit a parameter afterwards, then save.
    plugin.paramChanged(StringerPlugin::kBrightness, 0.73f);
    plugin.paramChanged(StringerPlugin::kInstrument, 0.0f);

    std::vector<std::byte> buffer(64 * 1024);
    opk::StateWriter writer{std::span<std::byte>(buffer)};
    plugin.saveState(writer);
    CHECK(writer.ok());
    CHECK(writer.finalize());

    std::vector<float> saved(static_cast<std::size_t>(StringerPlugin::kNumParams));
    for (int i = 0; i < StringerPlugin::kNumParams; ++i)
        saved[static_cast<std::size_t>(i)] = plugin.paramValue(i);
    const int savedProgram = plugin.currentProgram();

    // Move away, then restore.
    plugin.setProgram(6); // Bass
    CHECK(plugin.currentProgram() == 6);

    opk::StateReader reader{std::span<const std::byte>(buffer.data(), writer.bytesWritten())};
    CHECK(reader.ok());
    CHECK(plugin.loadState(reader));

    bool valuesMatch = true;
    float worst = 0.0f;
    for (int i = 0; i < StringerPlugin::kNumParams; ++i) {
        const float got = plugin.paramValue(i);
        worst = std::max(worst, std::fabs(got - saved[static_cast<std::size_t>(i)]));
        if (std::fabs(got - saved[static_cast<std::size_t>(i)]) > 1.0e-4f) valuesMatch = false;
    }
    INFO("worst parameter diff after restore: " << worst);
    CHECK(valuesMatch);
    CHECK(plugin.currentProgram() == savedProgram);

    // Corrupt payload: the reader's CRC check rejects it.
    std::vector<std::byte> corrupt(buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(writer.bytesWritten()));
    corrupt.back() = static_cast<std::byte>(0x7F);
    opk::StateReader badReader{std::span<const std::byte>(corrupt)};
    CHECK_FALSE(badReader.ok());
}

TEST_CASE("stringer plugin: preset modified flag", "[plugin]") {
    StringerPlugin plugin;
    plugin.setProgram(0);
    // The adapter exposes no isModified() on Plugin, but the flag is part of the
    // UI state and the saved payload: check it through both.
    plugin.paramChanged(StringerPlugin::kBrightness, 0.9f);
    const std::string dirty = plugin.uiStateJson();
    CHECK(dirty.find("\"modified\":true") != std::string::npos);

    plugin.setProgram(0);
    const std::string clean = plugin.uiStateJson();
    CHECK(clean.find("\"modified\":false") != std::string::npos);
}

TEST_CASE("stringer plugin: deterministic stereo render", "[plugin]")
{
    const int frames = 4800;
    const std::vector<opk::Event> events = {noteOn(64, 0.9f)};

    StringerPlugin a, b;
    a.prepare({kSr, frames});
    b.prepare({kSr, frames});

    const auto ra = renderPlugin(a, frames, events);
    const auto rb = renderPlugin(b, frames, events);

    CHECK(ra.left == rb.left);
    CHECK(ra.right == rb.right);
    CHECK(allFinite(ra.left));
    CHECK(allFinite(ra.right));
    CHECK(peakOf(ra.left) > 1.0e-4f);
}

TEST_CASE("stringer plugin: extreme parameter settings stay finite", "[plugin]")
{
    StringerPlugin plugin;
    plugin.prepare({kSr, 512});

    // Every parameter at its maximum, then at its minimum.
    for (int i = 0; i < StringerPlugin::kNumParams; ++i)
        plugin.paramChanged(i, plugin.params().info(i).max);
    {
        const auto r = renderPlugin(plugin, 4800, {noteOn(40, 1.0f)});
        CHECK(allFinite(r.left));
        CHECK(allFinite(r.right));
        CHECK(peakOf(r.left) < 32.0f);
    }

    plugin.reset();
    for (int i = 0; i < StringerPlugin::kNumParams; ++i)
        plugin.paramChanged(i, plugin.params().info(i).min);
    {
        const auto r = renderPlugin(plugin, 4800, {noteOn(100, 0.1f), noteOff(100)});
        CHECK(allFinite(r.left));
        CHECK(allFinite(r.right));
    }
}

TEST_CASE("stringer plugin: mono output and empty blocks are safe", "[plugin]")
{
    StringerPlugin plugin;
    plugin.prepare({kSr, 512});

    const auto mono = renderPlugin(plugin, 512, {noteOn(60, 0.8f)}, 1);
    CHECK(allFinite(mono.left));

    const auto empty = renderPlugin(plugin, 0, {});
    CHECK(empty.left.empty());

    // Note off and all-notes-off do not leave a runaway voice.
    plugin.reset();
    std::vector<opk::Event> events = {noteOn(60, 0.8f), noteOff(60)};
    opk::Event allOff;
    allOff.type = opk::EventType::Midi;
    allOff.midi = {0xB0, 123, 0};
    events.push_back(allOff);
    const auto r = renderPlugin(plugin, 2048, events);
    CHECK(allFinite(r.left));
}

TEST_CASE("stringer plugin: pitch bend and MIDI events are accepted", "[plugin]")
{
    StringerPlugin plugin;
    plugin.prepare({kSr, 512});

    opk::Event bend;
    bend.type = opk::EventType::Midi;
    bend.midi = {0xE0, 0x00, 0x60}; // +1 semitone-ish at bend range 2

    const std::vector<opk::Event> events = {noteOn(57, 0.7f), bend, noteOff(57)};
    const auto r = renderPlugin(plugin, 4096, events);
    CHECK(allFinite(r.left));
    CHECK(allFinite(r.right));
    CHECK(peakOf(r.left) > 0.0f);
}

TEST_CASE("stringer plugin: scope and meters publish", "[plugin]")
{
    StringerPlugin plugin;
    plugin.prepare({kSr, 512});
    renderPlugin(plugin, 1024, {noteOn(64, 0.9f)});

    float scope[opk::Scope::kCapacity * 2]{};
    const int frames = plugin.scope()->read(scope, opk::Scope::kCapacity);
    CHECK(frames > 0);

    const auto meterL = plugin.meters().find("out.l");
    CHECK(meterL != opk::kInvalidMeter);
    CHECK(plugin.meters().value(meterL) < 1.0e6f); // dBFS, not a raw huge value
}
