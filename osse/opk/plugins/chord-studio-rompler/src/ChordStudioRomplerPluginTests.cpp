// Headless DSP/engine tests for the Chord Studio Rompler port.
//
// The original suites (tests/RomplerTests.cpp and tests/ChordTests.cpp) are
// re-expressed in Catch2 against the JUCE-free engine, plus OPK additions:
// parameter-registry surface, determinism, extremes, block sizes, mono output,
// meters/scope, latency, programs, UI JSON and state round-trip.

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "ChordStudioRomplerPlugin.h"
#include "rompler/BandCoordinator.h"
#include "rompler/ChordProgression.h"
#include "rompler/GrainCloud.h"
#include "rompler/Limiter.h"
#include "rompler/PackLibrary.h"
#include "rompler/Rng.h"
#include "rompler/RootNote.h"
#include "rompler/SampleAnalysis.h"
#include "rompler/SamplePlayerVoice.h"
#include "rompler/SampleSource.h"
#include "rompler/StretchStage.h"
#include "rompler/WavFile.h"
#include "signalsmith-linear/fft.h"

namespace {

constexpr double kSr = 48000.0;

romp::SampleSourcePtr makeSine(double freq, double sr, double seconds, int rootNote = 60) {
    auto s = std::make_shared<romp::SampleSource>();
    s->sampleRate = sr;
    s->rootNote = rootNote;
    s->name = "sine " + std::to_string(freq);

    const int n = static_cast<int>(sr * seconds);
    s->buffer.setSize(1, n);
    for (int i = 0; i < n; ++i) {
        s->buffer.setSample(0, i, 0.8f * static_cast<float>(std::sin(
                                               2.0 * 3.14159265358979323846 * freq *
                                               static_cast<double>(i) / sr)));
    }
    romp::buildMipmaps(*s);
    return s;
}

double rms(const romp::AudioBuffer& b, int ch, int start, int count) {
    double sum = 0.0;
    const int n = std::min(count, b.getNumSamples() - start);
    for (int i = 0; i < n; ++i) {
        const double v = b.getSample(ch, start + i);
        sum += v * v;
    }
    return n > 0 ? std::sqrt(sum / static_cast<double>(n)) : 0.0;
}

bool allFiniteBounded(const romp::AudioBuffer& b, float limit) {
    for (int ch = 0; ch < b.getNumChannels(); ++ch) {
        for (int i = 0; i < b.getNumSamples(); ++i) {
            const float v = b.getSample(ch, i);
            if (!std::isfinite(v) || std::abs(v) > limit) return false;
        }
    }
    return true;
}

double dominantFrequency(const romp::AudioBuffer& b, int ch, int start, int count, double sr) {
    const int order = 12;
    const int fftSize = 1 << order;
    if (count < fftSize || start + fftSize > b.getNumSamples()) return 0.0;

    std::vector<float> re(static_cast<std::size_t>(fftSize), 0.0f);
    std::vector<float> im(static_cast<std::size_t>(fftSize), 0.0f);
    std::vector<float> outR(static_cast<std::size_t>(fftSize), 0.0f);
    std::vector<float> outI(static_cast<std::size_t>(fftSize), 0.0f);

    for (int i = 0; i < fftSize; ++i) {
        const float w = 0.5f - 0.5f * static_cast<float>(std::cos(
                                 2.0 * 3.14159265358979323846 * static_cast<double>(i) /
                                 static_cast<double>(fftSize - 1)));
        re[static_cast<std::size_t>(i)] = b.getSample(ch, start + i) * w;
    }

    signalsmith::linear::Pow2FFT<float> fft(static_cast<std::size_t>(fftSize));
    fft.fft(re.data(), im.data(), outR.data(), outI.data());

    int peak = 1;
    float best = 0.0f;
    for (int i = 1; i < fftSize / 2; ++i) {
        const float m = outR[static_cast<std::size_t>(i)] * outR[static_cast<std::size_t>(i)] +
                        outI[static_cast<std::size_t>(i)] * outI[static_cast<std::size_t>(i)];
        if (m > best) {
            best = m;
            peak = i;
        }
    }
    return static_cast<double>(peak) * sr / static_cast<double>(fftSize);
}

double maxAbsFirstDifference(const romp::AudioBuffer& b, int ch, int start, int count) {
    double m = 0.0;
    const int end = std::min(start + count, b.getNumSamples());
    for (int i = std::max(1, start); i < end; ++i) {
        const double d = std::abs(static_cast<double>(b.getSample(ch, i)) -
                                 static_cast<double>(b.getSample(ch, i - 1)));
        m = std::max(m, d);
    }
    return m;
}

void configureVoice(romp::SamplePlayerVoice& v, double sr, romp::SustainMode sm,
                    romp::PitchMode pm) {
    v.setVoiceSeed(1);
    v.prepare(sr, 32768, 2);
    v.setAdsrParameters(0.001f, 0.0f, 1.0f, 0.05f);
    v.setSustainMode(sm);
    v.setPitchMode(pm);
    v.setLoopEnabled(true);
    v.setLoopPoints(0.0, 1.0);
    v.setCrossfade(0.0);
    v.setLevel(1.0f);
}

void renderNote(romp::SamplePlayerVoice& v, romp::AudioBuffer& out, int note) {
    out.clear();
    v.startNote(note, 1.0f, 8192); // 8192 == pitch wheel centre
    float* channels[2] = {out.getWritePointer(0), out.getNumChannels() > 1 ? out.getWritePointer(1)
                                                                         : out.getWritePointer(0)};
    opk::AudioBlock block{channels, out.getNumChannels(), out.getNumSamples()};
    v.renderAdd(block, 0, out.getNumSamples());
}

std::filesystem::path tempDir(const char* name) {
    auto dir = std::filesystem::temp_directory_path() / name;
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);
    return dir;
}

void writeWav(const std::filesystem::path& path, const romp::AudioBuffer& buffer, double sr) {
    std::ofstream out(path, std::ios::binary);
    const int channels = buffer.getNumChannels();
    const int frames = buffer.getNumSamples();
    const int dataBytes = frames * channels * 2;
    auto u16 = [&](std::uint16_t v) { out.write(reinterpret_cast<const char*>(&v), 2); };
    auto u32 = [&](std::uint32_t v) { out.write(reinterpret_cast<const char*>(&v), 4); };
    out.write("RIFF", 4);
    u32(static_cast<std::uint32_t>(36 + dataBytes));
    out.write("WAVE", 4);
    out.write("fmt ", 4);
    u32(16);
    u16(1);
    u16(static_cast<std::uint16_t>(channels));
    u32(static_cast<std::uint32_t>(sr));
    u32(static_cast<std::uint32_t>(sr * channels * 2));
    u16(static_cast<std::uint16_t>(channels * 2));
    u16(16);
    out.write("data", 4);
    u32(static_cast<std::uint32_t>(dataBytes));
    for (int i = 0; i < frames; ++i) {
        for (int ch = 0; ch < channels; ++ch) {
            const float v = std::clamp(buffer.getSample(ch, i), -1.0f, 1.0f);
            const auto pcm = static_cast<std::int16_t>(std::lround(v * 32767.0f));
            out.write(reinterpret_cast<const char*>(&pcm), 2);
        }
    }
}

void writeAiff(const std::filesystem::path& path, const romp::AudioBuffer& buffer, double sr) {
    std::ofstream out(path, std::ios::binary);
    const int channels = buffer.getNumChannels();
    const int frames = buffer.getNumSamples();
    const int dataBytes = frames * channels * 2;
    auto be16 = [&](std::uint16_t v) {
        const char bytes[2] = {static_cast<char>(v >> 8), static_cast<char>(v & 0xff)};
        out.write(bytes, 2);
    };
    auto be32 = [&](std::uint32_t v) {
        const char bytes[4] = {static_cast<char>(v >> 24), static_cast<char>((v >> 16) & 0xff),
                               static_cast<char>((v >> 8) & 0xff), static_cast<char>(v & 0xff)};
        out.write(bytes, 4);
    };
    out.write("FORM", 4);
    be32(static_cast<std::uint32_t>(4 + 8 + 18 + 8 + 8 + dataBytes));
    out.write("AIFF", 4);
    out.write("COMM", 4);
    be32(18);
    be16(static_cast<std::uint16_t>(channels));
    be32(static_cast<std::uint32_t>(frames));
    be16(16);
    // 80-bit extended sample rate.
    int exponentValue = 0;
    double mantissaValue = sr;
    while (mantissaValue >= 2.0) {
        mantissaValue /= 2.0;
        ++exponentValue;
    }
    be16(static_cast<std::uint16_t>(16383 + exponentValue));
    const auto mantissa = static_cast<std::uint64_t>(std::ldexp(mantissaValue, 63));
    for (int i = 7; i >= 0; --i) out.put(static_cast<char>((mantissa >> (i * 8)) & 0xff));
    out.write("SSND", 4);
    be32(static_cast<std::uint32_t>(8 + dataBytes));
    be32(0);
    be32(0);
    for (int i = 0; i < frames; ++i) {
        for (int ch = 0; ch < channels; ++ch) {
            const float x = std::clamp(buffer.getSample(ch, i), -1.0f, 1.0f);
            be16(static_cast<std::uint16_t>(static_cast<std::int16_t>(std::lround(x * 32767.0f))));
        }
    }
}

opk::Event noteOn(int note, float velocity = 0.8f, int offset = 0) {
    opk::Event e;
    e.type = opk::EventType::NoteOn;
    e.note = static_cast<std::int16_t>(note);
    e.value = velocity;
    e.sampleOffset = offset;
    return e;
}

opk::Event noteOff(int note, int offset = 0) {
    opk::Event e;
    e.type = opk::EventType::NoteOff;
    e.note = static_cast<std::int16_t>(note);
    e.sampleOffset = offset;
    return e;
}

struct Block {
    std::vector<float> left;
    std::vector<float> right;
    float* channels[2];

    explicit Block(int frames) : left(static_cast<std::size_t>(frames), 0.0f),
                                 right(static_cast<std::size_t>(frames), 0.0f) {
        channels[0] = left.data();
        channels[1] = right.data();
    }

    opk::AudioBlock view() {
        return opk::AudioBlock{channels, 2, static_cast<int>(left.size())};
    }
};

bool allFinite(const Block& b) {
    for (std::size_t i = 0; i < b.left.size(); ++i) {
        if (!std::isfinite(b.left[i]) || !std::isfinite(b.right[i])) return false;
    }
    return true;
}

int countNoteOns(const opk::EventList& list) {
    int count = 0;
    for (const auto& e : list.view()) {
        if (e.type == opk::EventType::NoteOn && e.value > 0.0f) ++count;
    }
    return count;
}

// Minimal recursive-descent JSON syntax check for the UI payloads (the port
// has no JSON DOM; the VST3 adapter parses these with nlohmann at runtime).
class JsonCheck {
  public:
    static bool valid(const std::string& text) {
        std::size_t pos = 0;
        return parseValue(text, pos) && afterValue(text, pos) && pos == text.size();
    }

  private:
    static void skipWs(const std::string& s, std::size_t& p) {
        while (p < s.size() && (s[p] == ' ' || s[p] == '\t' || s[p] == '\n' || s[p] == '\r')) ++p;
    }

    static bool parseValue(const std::string& s, std::size_t& p) {
        skipWs(s, p);
        if (p >= s.size()) return false;
        switch (s[p]) {
            case '{': return parseObject(s, p);
            case '[': return parseArray(s, p);
            case '"': return parseString(s, p);
            case 't': return literal(s, p, "true");
            case 'f': return literal(s, p, "false");
            case 'n': return literal(s, p, "null");
            default: return parseNumber(s, p);
        }
    }

    static bool literal(const std::string& s, std::size_t& p, const char* text) {
        const std::size_t n = std::strlen(text);
        if (s.compare(p, n, text) != 0) return false;
        p += n;
        return true;
    }

    static bool parseObject(const std::string& s, std::size_t& p) {
        ++p; // {
        skipWs(s, p);
        if (p < s.size() && s[p] == '}') { ++p; return true; }
        while (true) {
            skipWs(s, p);
            if (!parseString(s, p)) return false;
            skipWs(s, p);
            if (p >= s.size() || s[p] != ':') return false;
            ++p;
            if (!parseValue(s, p)) return false;
            skipWs(s, p);
            if (p < s.size() && s[p] == ',') { ++p; continue; }
            if (p < s.size() && s[p] == '}') { ++p; return true; }
            return false;
        }
    }

    static bool parseArray(const std::string& s, std::size_t& p) {
        ++p; // [
        skipWs(s, p);
        if (p < s.size() && s[p] == ']') { ++p; return true; }
        while (true) {
            if (!parseValue(s, p)) return false;
            skipWs(s, p);
            if (p < s.size() && s[p] == ',') { ++p; continue; }
            if (p < s.size() && s[p] == ']') { ++p; return true; }
            return false;
        }
    }

    static bool parseString(const std::string& s, std::size_t& p) {
        if (p >= s.size() || s[p] != '"') return false;
        ++p;
        while (p < s.size()) {
            const char c = s[p++];
            if (c == '"') return true;
            if (c == '\\') {
                if (p >= s.size()) return false;
                const char esc = s[p++];
                if (esc == 'u') {
                    for (int i = 0; i < 4; ++i) {
                        if (p >= s.size() || !std::isxdigit(static_cast<unsigned char>(s[p]))) return false;
                        ++p;
                    }
                }
            } else if (static_cast<unsigned char>(c) < 0x20) {
                return false;
            }
        }
        return false;
    }

    static bool parseNumber(const std::string& s, std::size_t& p) {
        const std::size_t start = p;
        if (p < s.size() && s[p] == '-') ++p;
        while (p < s.size() && std::isdigit(static_cast<unsigned char>(s[p]))) ++p;
        if (p < s.size() && s[p] == '.') {
            ++p;
            while (p < s.size() && std::isdigit(static_cast<unsigned char>(s[p]))) ++p;
        }
        if (p < s.size() && (s[p] == 'e' || s[p] == 'E')) {
            ++p;
            if (p < s.size() && (s[p] == '+' || s[p] == '-')) ++p;
            while (p < s.size() && std::isdigit(static_cast<unsigned char>(s[p]))) ++p;
        }
        return p > start;
    }

    static bool afterValue(const std::string& s, std::size_t& p) {
        skipWs(s, p);
        return true;
    }
};

} // namespace

// ===========================================================================
// Original RomplerTests suite
// ===========================================================================

TEST_CASE("rompler: filename root-note parsing", "[rompler][root]") {
    CHECK(romp::rootNoteFromFileName("piano_C4") == 60);
    CHECK(romp::rootNoteFromFileName("piano_F#3") == 54);
    CHECK(romp::rootNoteFromFileName("piano_Bb2") == 46);
    CHECK(romp::rootNoteFromFileName("piano_C-1") == 0);
    CHECK(romp::rootNoteFromFileName("piano-060") == 60);
    CHECK(romp::rootNoteFromFileName("piano_root72") == 72);
    CHECK(romp::rootNoteFromFileName("bass01", 60) == 60);
    CHECK(romp::rootNoteFromFileName("DX7", 60) == 60);
    CHECK(romp::rootNoteFromFileName("piano_r_072") == 72);

    auto s = makeSine(220.0, kSr, 1.0, 48); // recorded at C3
    romp::SamplePlayerVoice v;
    configureVoice(v, kSr, romp::SustainMode::loop, romp::PitchMode::chromatic);
    v.setSource(s.get());

    romp::AudioBuffer out(2, 16384);
    renderNote(v, out, 60); // C4 is one octave above the C3 root
    const double f = dominantFrequency(out, 0, 2048, 8192, kSr);
    CHECK(std::abs(f - 440.0) < 30.0);
}

TEST_CASE("rompler: automatic root-note detection", "[rompler][root]") {
    auto a3 = makeSine(220.0, kSr, 1.0);
    auto c4 = makeSine(261.6256, kSr, 1.0);
    auto e2 = makeSine(82.4069, kSr, 1.0);

    CHECK(romp::detectRootNote(a3->buffer, kSr) == 57);
    CHECK(romp::detectRootNote(c4->buffer, kSr) == 60);
    CHECK(romp::detectRootNote(e2->buffer, kSr) == 40);

    romp::AudioBuffer noise(1, static_cast<int>(kSr));
    romp::Rng rng(1234);
    for (int i = 0; i < noise.getNumSamples(); ++i) {
        noise.setSample(0, i, rng.nextFloat() * 2.0f - 1.0f);
    }
    CHECK(romp::detectRootNote(noise, kSr) < 0);
}

TEST_CASE("rompler: mipmap construction and band-limiting", "[rompler][mips]") {
    auto s = makeSine(15000.0, kSr, 1.0);
    CHECK(s->numLevels() >= 4);

    const int n0 = s->levelBuffer(0).getNumSamples();
    const int n1 = s->levelBuffer(1).getNumSamples();
    const int n3 = s->levelBuffer(3).getNumSamples();
    CHECK(std::abs(n1 - n0 / 2) <= 1);
    CHECK(std::abs(n3 - n0 / 8) <= 1);

    const double rms0 = rms(s->levelBuffer(0), 0, 0, n0);
    const double rms1 = rms(s->levelBuffer(1), 0, 0, n1);
    const double rms3 = rms(s->levelBuffer(3), 0, 0, n3);
    CHECK(rms1 < rms0 * 0.5);
    CHECK(rms3 < rms0 * 0.1);
}

TEST_CASE("rompler: chromatic repitch accuracy", "[rompler][voice]") {
    auto s = makeSine(220.0, kSr, 1.0, 60);
    romp::SamplePlayerVoice v;
    configureVoice(v, kSr, romp::SustainMode::loop, romp::PitchMode::chromatic);
    v.setSource(s.get());

    romp::AudioBuffer out(2, 16384);
    renderNote(v, out, 60);
    CHECK(allFiniteBounded(out, 4.0f));
    CHECK(std::abs(dominantFrequency(out, 0, 2048, 8192, kSr) - 220.0) < 20.0);

    v.stopNote(0.0f, false);
    renderNote(v, out, 72);
    CHECK(std::abs(dominantFrequency(out, 0, 2048, 8192, kSr) - 440.0) < 30.0);
}

TEST_CASE("rompler: crossfade loop smooths the seam", "[rompler][voice]") {
    auto s = makeSine(200.0, kSr, 1.0, 60);

    // Loop length 10.5 periods => hard wrap lands out of phase (guaranteed click).
    const double loopStartN = 1000.0 / kSr;
    const double loopEndN = 3520.0 / kSr;

    romp::SamplePlayerVoice hard;
    configureVoice(hard, kSr, romp::SustainMode::loop, romp::PitchMode::chromatic);
    hard.setLoopPoints(loopStartN, loopEndN);
    hard.setSource(s.get());

    romp::SamplePlayerVoice xf;
    configureVoice(xf, kSr, romp::SustainMode::crossfade, romp::PitchMode::chromatic);
    xf.setLoopPoints(loopStartN, loopEndN);
    xf.setCrossfade(0.1);
    xf.setSource(s.get());

    romp::AudioBuffer hardOut(2, 24000), xfOut(2, 24000);
    renderNote(hard, hardOut, 60);
    renderNote(xf, xfOut, 60);

    CHECK(allFiniteBounded(hardOut, 4.0f));
    CHECK(allFiniteBounded(xfOut, 4.0f));

    const double hardDiff = maxAbsFirstDifference(hardOut, 0, 5000, 18000);
    const double xfDiff = maxAbsFirstDifference(xfOut, 0, 5000, 18000);
    CHECK(hardDiff > 0.02);
    CHECK(xfDiff <= hardDiff * 1.25 + 1e-3);
}

TEST_CASE("rompler: granular produces sound and transposes via grain rate",
          "[rompler][granular]") {
    auto s = makeSine(220.0, kSr, 1.0, 60);
    romp::SamplePlayerVoice v;
    configureVoice(v, kSr, romp::SustainMode::granular, romp::PitchMode::timePreserve);

    romp::GrainCloudParams gp;
    gp.grainSizeMs = 100.0;
    gp.density = 20.0;
    gp.spray = 0.1;
    gp.spread = 0.3;
    gp.timePreserve = true;
    v.setGranularParams(gp);
    v.setSource(s.get());

    romp::AudioBuffer out(2, 16384);
    renderNote(v, out, 60);
    CHECK(allFiniteBounded(out, 6.0f));
    CHECK(rms(out, 0, 2048, 8192) > 0.005);
    CHECK(std::abs(dominantFrequency(out, 0, 2048, 8192, kSr) - 220.0) < 40.0);

    v.stopNote(0.0f, false);
    renderNote(v, out, 72);
    CHECK(std::abs(dominantFrequency(out, 0, 2048, 8192, kSr) - 440.0) < 60.0);

    CHECK(romp::GrainCloud::kMaxGrains >= 100);
}

TEST_CASE("rompler: StretchStage transposes while preserving time", "[rompler][stretch]") {
    auto run = [&](float semitones, double expected) {
        romp::StretchStage stage;
        stage.prepare(kSr, 512, 2);
        stage.setTransposeSemitones(semitones);

        const int total = 48000;
        romp::AudioBuffer in(2, total), out(2, total);
        in.clear();
        for (int i = 0; i < total; ++i) {
            const float v = 0.6f * static_cast<float>(std::sin(
                                      2.0 * 3.14159265358979323846 * 220.0 *
                                      static_cast<double>(i) / kSr));
            in.setSample(0, i, v);
            in.setSample(1, i, v);
        }

        for (int pos = 0; pos < total; pos += 512) {
            const int n = std::min(512, total - pos);
            romp::AudioBuffer inChunk(2, n), outChunk(2, n);
            inChunk.copyFrom(0, 0, in, 0, pos, n);
            inChunk.copyFrom(1, 0, in, 1, pos, n);
            stage.processBlock(inChunk, outChunk, n);
            out.copyFrom(0, pos, outChunk, 0, 0, n);
            out.copyFrom(1, pos, outChunk, 1, 0, n);
        }

        const double f = dominantFrequency(out, 0, 24000, 8192, kSr);
        CHECK(stage.getLatencySamples() > 0);
        CHECK(allFiniteBounded(out, 6.0f));
        CHECK(std::abs(f - expected) < expected * 0.08);
    };

    run(12.0f, 440.0);
    run(0.0f, 220.0);
}

TEST_CASE("rompler: generative per-note selection", "[rompler][generative]") {
    auto a = makeSine(220.0, kSr, 1.0, 60);
    auto b = makeSine(330.0, kSr, 1.0, 60);

    romp::SamplePlayerVoice v;
    configureVoice(v, kSr, romp::SustainMode::loop, romp::PitchMode::chromatic);
    v.setSource(a.get());
    v.setPool(nullptr);
    v.setGenerativeMode(romp::GenMode::cycle, 1.0f);

    auto pool = std::make_shared<romp::SamplePoolView>();
    pool->sources.push_back(a);
    pool->sources.push_back(b);
    v.setPool(pool.get());

    romp::AudioBuffer out(2, 16384);
    renderNote(v, out, 60);
    const double first = dominantFrequency(out, 0, 2048, 8192, kSr);

    v.stopNote(0.0f, false);
    renderNote(v, out, 60);
    const double second = dominantFrequency(out, 0, 2048, 8192, kSr);

    CHECK(std::abs(first - 220.0) < 30.0);
    CHECK(std::abs(second - 330.0) < 30.0);

    // Random mode with probability 0 must always fall back to the selected sample.
    romp::SamplePlayerVoice r;
    configureVoice(r, kSr, romp::SustainMode::loop, romp::PitchMode::chromatic);
    r.setSource(a.get());
    r.setPool(pool.get());
    r.setGenerativeMode(romp::GenMode::random, 0.0f);
    renderNote(r, out, 60);
    CHECK(std::abs(dominantFrequency(out, 0, 2048, 8192, kSr) - 220.0) < 30.0);
}

TEST_CASE("rompler: mip level selection follows the true read rate", "[rompler][mips]") {
    using romp::SampleReader;
    CHECK(SampleReader::levelForRate(1.0) == 0);
    CHECK(SampleReader::levelForRate(0.5) == 0);
    CHECK(SampleReader::levelForRate(1.05) == 1);
    CHECK(SampleReader::levelForRate(2.0) == 1);
    CHECK(SampleReader::levelForRate(2.01) == 2);
    CHECK(SampleReader::levelForRate(4.0) == 2);

    const double srRatio = 96000.0 / 48000.0;
    CHECK(SampleReader::levelForRate(1.0 * srRatio) >= 1);
}

TEST_CASE("rompler: one-shot playback ends cleanly", "[rompler][voice]") {
    auto s = makeSine(200.0, kSr, 0.2, 60);
    romp::SamplePlayerVoice v;
    configureVoice(v, kSr, romp::SustainMode::loop, romp::PitchMode::chromatic);
    v.setLoopEnabled(false);
    v.setSource(s.get());

    romp::AudioBuffer out(2, 24000);
    renderNote(v, out, 60);

    CHECK(allFiniteBounded(out, 2.0f));
    CHECK(maxAbsFirstDifference(out, 0, 0, out.getNumSamples()) < 0.1);
    CHECK(rms(out, 0, out.getNumSamples() - 4096, 4096) < 1e-5);
    CHECK(!v.isVoiceActive());
}

TEST_CASE("rompler: velocity follows the squared curve", "[rompler][voice]") {
    auto s = makeSine(220.0, kSr, 1.0, 60);
    romp::SamplePlayerVoice full, half;
    configureVoice(full, kSr, romp::SustainMode::loop, romp::PitchMode::chromatic);
    configureVoice(half, kSr, romp::SustainMode::loop, romp::PitchMode::chromatic);
    full.setSource(s.get());
    half.setSource(s.get());

    romp::AudioBuffer a(2, 16384), b(2, 16384);
    a.clear();
    full.startNote(60, 1.0f, 8192);
    float* ca[2] = {a.getWritePointer(0), a.getWritePointer(1)};
    opk::AudioBlock ba{ca, 2, a.getNumSamples()};
    full.renderAdd(ba, 0, a.getNumSamples());

    b.clear();
    half.startNote(60, 0.5f, 8192);
    float* cb[2] = {b.getWritePointer(0), b.getWritePointer(1)};
    opk::AudioBlock bb{cb, 2, b.getNumSamples()};
    half.renderAdd(bb, 0, b.getNumSamples());

    const double rFull = rms(a, 0, 2048, 8192);
    const double rHalf = rms(b, 0, 2048, 8192);
    CHECK(rFull > 1e-4);
    CHECK(std::abs(rHalf / rFull - 0.25) < 0.05);
}

TEST_CASE("rompler: granular note-off drains to silence", "[rompler][granular]") {
    auto s = makeSine(220.0, kSr, 1.0, 60);
    romp::SamplePlayerVoice v;
    configureVoice(v, kSr, romp::SustainMode::granular, romp::PitchMode::timePreserve);

    romp::GrainCloudParams gp;
    gp.grainSizeMs = 60.0;
    gp.density = 25.0;
    gp.spray = 0.05;
    v.setGranularParams(gp);
    v.setSource(s.get());

    romp::AudioBuffer out(2, 8192);
    renderNote(v, out, 60);
    CHECK(rms(out, 0, 0, 4096) > 0.005);

    v.stopNote(0.0f, true);

    double tailRms = 1.0;
    for (int block = 0; block < 200; ++block) {
        out.clear();
        float* channels[2] = {out.getWritePointer(0), out.getWritePointer(1)};
        opk::AudioBlock view{channels, 2, out.getNumSamples()};
        v.renderAdd(view, 0, out.getNumSamples());
        tailRms = rms(out, 0, 0, out.getNumSamples());
        if (tailRms < 1e-6) break;
    }
    CHECK(tailRms < 1e-6);
}

TEST_CASE("rompler: per-voice filter attenuates as expected", "[rompler][filter]") {
    auto s = makeSine(5000.0, kSr, 1.0, 60);
    romp::SamplePlayerVoice v;
    configureVoice(v, kSr, romp::SustainMode::loop, romp::PitchMode::chromatic);
    v.setSource(s.get());

    romp::FilterSettings f;
    f.type = romp::FilterType::lowpass;
    f.resonance = 0.7;

    romp::AudioBuffer out(2, 16384);

    f.cutoffHz = 200.0;
    v.setFilterSettings(f);
    renderNote(v, out, 60);
    const double lpLow = rms(out, 0, 2048, 8192);

    f.cutoffHz = 18000.0;
    v.setFilterSettings(f);
    renderNote(v, out, 60);
    const double lpHigh = rms(out, 0, 2048, 8192);
    CHECK(lpHigh > 1e-3);
    CHECK(lpLow < lpHigh * 0.3);

    auto low = makeSine(150.0, kSr, 1.0, 60);
    romp::SamplePlayerVoice hv;
    configureVoice(hv, kSr, romp::SustainMode::loop, romp::PitchMode::chromatic);
    hv.setSource(low.get());

    f.type = romp::FilterType::highpass;
    f.cutoffHz = 5000.0;
    hv.setFilterSettings(f);
    renderNote(hv, out, 60);
    const double hp = rms(out, 0, 2048, 8192);

    f.cutoffHz = 20.0;
    hv.setFilterSettings(f);
    renderNote(hv, out, 60);
    const double hpOpen = rms(out, 0, 2048, 8192);
    CHECK(hpOpen > 1e-3);
    CHECK(hp < hpOpen * 0.3);
}

TEST_CASE("rompler: LFO shapes", "[rompler][mod]") {
    CHECK(std::abs(romp::lfoShapeValue(0, 0.25) - 1.0f) < 1e-4);
    CHECK(std::abs(romp::lfoShapeValue(0, 0.75) + 1.0f) < 1e-4);
    CHECK(std::abs(romp::lfoShapeValue(1, 0.25)) < 1e-4);
    CHECK(std::abs(romp::lfoShapeValue(2, 0.25) + 0.5f) < 1e-4);
    CHECK(romp::lfoShapeValue(3, 0.25) > 0.5f);
    CHECK(romp::lfoShapeValue(3, 0.75) < -0.5f);
}

TEST_CASE("rompler: mod matrix changes the output", "[rompler][mod]") {
    auto s = makeSine(2000.0, kSr, 1.0, 60);
    romp::SamplePlayerVoice v;
    configureVoice(v, kSr, romp::SustainMode::loop, romp::PitchMode::chromatic);
    v.setSource(s.get());

    romp::FilterSettings f;
    f.type = romp::FilterType::lowpass;
    f.cutoffHz = 1000.0;
    f.resonance = 0.7;
    v.setFilterSettings(f);

    romp::LfoSettings l1;
    l1.rateHz = 4.0;
    l1.shape = 0;
    l1.depth = 1.0f;
    v.setLfoSettings(0, l1);

    romp::ModMatrix none;
    v.setModMatrix(none);

    romp::AudioBuffer a(2, 32768), b(2, 32768);
    renderNote(v, a, 60);

    romp::ModMatrix mods;
    mods[0].source = romp::ModSource::lfo1;
    mods[0].dest = romp::ModDest::cutoff;
    mods[0].amount = 1.0f;
    v.setModMatrix(mods);
    renderNote(v, b, 60);

    double diff = 0.0;
    for (int i = 2048; i < 16384; ++i) {
        diff += std::abs(static_cast<double>(a.getSample(0, i)) -
                         static_cast<double>(b.getSample(0, i)));
    }
    CHECK(diff > 1.0);
}

TEST_CASE("rompler: analog tolerance is seeded and bounded", "[rompler][analog]") {
    const auto a = analog::Tolerance::forVoice(1234u, 1.0f);
    const auto b = analog::Tolerance::forVoice(1234u, 1.0f);
    CHECK(a.pitchCents == b.pitchCents);
    CHECK(a.cutoffPct == b.cutoffPct);
    CHECK(a.levelPct == b.levelPct);
    CHECK(a.envPct == b.envPct);
    CHECK(a.resPct == b.resPct);
    CHECK(a.panOffset == b.panOffset);

    const auto c = analog::Tolerance::forVoice(4321u, 1.0f);
    CHECK(std::abs(c.pitchCents - a.pitchCents) > 1.0e-6f);

    const auto z = analog::Tolerance::forVoice(1234u, 0.0f);
    CHECK(z.pitchCents == 0.0f);
    CHECK(z.cutoffPct == 0.0f);
    CHECK(z.panOffset == 0.0f);
    CHECK(z.levelPct == 1.0f);
    CHECK(z.envPct == 1.0f);
    CHECK(z.resPct == 1.0f);

    bool bounded = true;
    for (std::uint32_t seed = 1; seed <= 64; ++seed) {
        const auto t = analog::Tolerance::forVoice(seed, 1.0f);
        bounded = bounded && std::abs(t.pitchCents) < 40.0f && std::abs(t.cutoffPct) < 0.20f &&
                  t.levelPct > 0.7f && t.levelPct < 1.3f && t.envPct > 0.6f &&
                  t.envPct < 1.4f && std::abs(t.panOffset) < 0.2f;
    }
    CHECK(bounded);
}

TEST_CASE("rompler: shared power supply sags and recovers", "[rompler][analog]") {
    analog::PowerSupply p;
    p.prepare(static_cast<float>(kSr));
    p.reset();

    const float idle = p.tick(0.0f);
    CHECK(std::abs(idle - 1.0f) < 1.0e-6f);

    float sagged = 1.0f;
    for (int i = 0; i < 4800; ++i) sagged = p.tick(3.0f);

    CHECK(sagged < 0.97f);
    CHECK(p.pitchCents() < 0.0f);
    CHECK(p.cutoffScale() < 1.0f);
    CHECK(p.gainScale() < 1.0f);

    float recovered = sagged;
    for (int i = 0; i < 48000; ++i) recovered = p.tick(0.0f);
    CHECK(recovered > sagged);
    CHECK(recovered > 0.995f);

    analog::PowerSupply a, b;
    a.prepare(static_cast<float>(kSr));
    b.prepare(static_cast<float>(kSr));
    a.reset();
    b.reset();
    bool identical = true;
    for (int i = 0; i < 2048; ++i) {
        const float demand = (i % 512 < 256) ? 2.5f : 0.0f;
        identical = identical && a.tick(demand) == b.tick(demand);
    }
    CHECK(identical);
}

TEST_CASE("rompler: analog VCA law", "[rompler][analog]") {
    analog::AnalogVca v;

    bool monotonic = true;
    float previous = -1.0f;
    for (int i = 0; i <= 200; ++i) {
        const float g = v.gain(static_cast<float>(i) / 200.0f);
        monotonic = monotonic && g >= previous - 1.0e-7f;
        previous = g;
    }
    CHECK(monotonic);
    CHECK(std::abs(v.gain(1.0f) - 1.0f) < 1.0e-6f);
    CHECK(std::abs(20.0f * std::log10(v.gain(0.0f)) + 60.0f) < 0.05f);

    const float half = v.gain(0.5f);
    CHECK(half > 0.30f);
    CHECK(half < 0.50f);

    analog::AnalogVca a;
    bool finite = true;
    float peak = 0.0f;
    float cv = 0.0f;
    for (int i = 0; i < 20000; ++i) {
        cv = std::clamp(cv + (i < 5000 ? 0.0002f : -0.0001f), 0.0f, 1.0f);
        const float y = a.apply(0.9f * std::sin(static_cast<float>(i) * 0.05f), cv, -94.0f);
        finite = finite && std::isfinite(y);
        peak = std::max(peak, std::abs(y));
    }
    CHECK(finite);
    CHECK(peak <= 1.5f);
}

TEST_CASE("rompler: master output stage is bounded by its rails", "[rompler][analog]") {
    analog::OutputStage stage;
    stage.prepare(static_cast<float>(kSr), 8.0f, 18000.0f);
    stage.setNoise(-104.0f, -112.0f);

    bool finite = true;
    float peak = 0.0f;
    double phase = 0.0;
    for (int i = 0; i < 200000; ++i) {
        const float in = 1.8f * static_cast<float>(std::sin(phase)) +
                         0.5f * static_cast<float>(std::sin(phase * 0.07));
        phase += 2.0 * 3.14159265358979323846 * 180.0 / kSr;
        const float y = stage.process(in, 1.0f, static_cast<float>(kSr));
        finite = finite && std::isfinite(y);
        peak = std::max(peak, std::abs(y));
    }
    CHECK(finite);
    CHECK(peak <= 1.0f);

    analog::OutputStage quiet;
    quiet.prepare(static_cast<float>(kSr), 8.0f, 18000.0f);
    quiet.setNoise(-104.0f, -112.0f);
    double energy = 0.0;
    for (int i = 0; i < 48000; ++i) {
        const float y = quiet.process(0.0f, 0.0f, static_cast<float>(kSr));
        energy += static_cast<double>(y) * static_cast<double>(y);
    }
    const double noiseRms = std::sqrt(energy / 48000.0);
    CHECK(noiseRms > 0.0);
    CHECK(noiseRms < 1.0e-3);
}

TEST_CASE("rompler: pack library discovery", "[rompler][packs]") {
    const auto tmp = tempDir("rompler_pack_tests");

    auto touch = [](const std::filesystem::path& f) {
        std::filesystem::create_directories(f.parent_path());
        std::ofstream stream(f);
        stream << "x";
    };

    const auto lib = tmp / "KILL SEPTEMBER - MERCURY III";
    touch(lib / "Bass" / "a.wav");
    touch(lib / "Bass" / "b.wav");
    touch(lib / "Keys" / "deep" / "c.wav");
    touch(lib / "IR Samples" / "hall.wav");
    touch(lib / "notes.txt");
    std::filesystem::create_directories(lib / "Empty");

    const auto other = tmp / "Makka";
    touch(other / "pads" / "p1.wav");
    touch(other / "pads" / "readme.txt");

    const auto registry = tmp / "nested" / "packs.json";
    const std::vector<std::filesystem::path> written{lib, other};
    romp::packs::writeRoots(registry, written);
    CHECK(std::filesystem::is_regular_file(registry));

    const auto roots = romp::packs::readRoots(registry);
    CHECK(roots.size() == 2);
    CHECK(romp::packs::readRoots(tmp / "missing.json").empty());

    const auto list = romp::packs::scan({registry, tmp / "DropIn", 9999, 512});
    REQUIRE(list.size() == 6);
    CHECK(list[0].isRoot);
    CHECK(list[0].depth == 0);
    CHECK(list[0].name == "KILL SEPTEMBER - MERCURY III");
    CHECK(list[0].group == "Libraries");
    CHECK(list[0].numSounds == 3);
    CHECK(!list[1].isRoot);
    CHECK(list[1].depth == 1);
    CHECK(list[1].name == "Bass");
    CHECK(list[1].numSounds == 2);
    CHECK(list[1].group == list[0].name);
    CHECK(list[2].name == "Keys");
    CHECK(list[2].numSounds == 1);
    CHECK(list[3].name == "deep");
    CHECK(list[3].group == "Keys");
    CHECK(list[3].depth == 2);
    CHECK(list[3].numSounds == 1);
    CHECK(list[4].isRoot);
    CHECK(list[4].name == "Makka");
    CHECK(list[5].name == "pads");
    CHECK(list[5].numSounds == 1);

    CHECK(romp::packs::scan({registry, lib, 9999, 512}).size() == 6);
    CHECK(romp::packs::scan({registry, lib / "Bass", 9999, 512}).size() == 6);

    const auto capped = romp::packs::scan({registry, tmp / "DropIn", 2, 512});
    REQUIRE(!capped.empty());
    CHECK(capped[0].numSounds == 2);

    // An unplugged drive: scanning skips it, but writing must not lose it.
    const auto offline = tmp / "Unplugged Library";
    auto entries = romp::packs::readRootEntries(registry);
    entries.push_back(offline);
    romp::packs::writeRoots(registry, entries);
    CHECK(romp::packs::readRoots(registry).size() == 2);
    CHECK(romp::packs::readRootEntries(registry).size() == 3);

    std::filesystem::remove_all(tmp);
}

// ===========================================================================
// Original ChordTests suite
// ===========================================================================

TEST_CASE("chords: notes and labels", "[chords]") {
    romp::ChordStep s;
    s.root = 0;
    s.quality = 0;
    s.octave = 4;
    s.inversion = 0;
    s.enabled = true;
    auto notes = romp::ChordProgression::notesForStep(s);
    REQUIRE(notes.count == 3);
    CHECK(notes.notes[0] == 60);
    CHECK(notes.notes[1] == 64);
    CHECK(notes.notes[2] == 67);
    CHECK(romp::ChordProgression::stepLabel(s) == "CMaj");

    s.quality = 4; // m7
    s.inversion = 1;
    notes = romp::ChordProgression::notesForStep(s);
    CHECK(notes.count == 4);
    CHECK(notes.notes[0] >= 60);
}

TEST_CASE("chords: detection", "[chords]") {
    auto d = romp::ChordProgression::detectChord({60, 64, 67});
    CHECK(d.valid);
    CHECK(std::string(d.symbol).find('C') != std::string::npos);
    CHECK((std::string(d.quality) == "Maj" || std::string(d.symbol) == "C"));

    auto dm = romp::ChordProgression::detectChord({57, 60, 64}); // A C E = Am
    CHECK(dm.valid);
    CHECK(std::string(dm.symbol).find('A') != std::string::npos);

    auto d7 = romp::ChordProgression::detectChord({60, 64, 67, 70}); // C7
    CHECK(d7.valid);
    CHECK(std::string(d7.symbol).find('7') != std::string::npos);

    auto empty = romp::ChordProgression::detectChord({});
    CHECK(!empty.valid);
}

TEST_CASE("chords: generation and randomize", "[chords]") {
    romp::ChordProgression p;
    p.generateProgression(0, 0, 0, 42, 8); // soul-ish, C major
    auto snap = p.getSnapshot();
    CHECK(snap.length == 8);
    CHECK(snap.keyRoot == 0);
    CHECK(snap.styleIndex == 0);
    CHECK(snap.steps[0].enabled);
    CHECK(snap.steps[7].enabled);

    p.randomizeProgression(1.0f, true, 123);
    auto after = p.getSnapshot();
    CHECK(after.length == 8);
    CHECK(after.keyRoot == 0);
    bool anyEnabled = false;
    for (int i = 0; i < after.length; ++i) anyEnabled |= after.steps[static_cast<std::size_t>(i)].enabled;
    CHECK(anyEnabled);
}

TEST_CASE("chords: follow-detected remap", "[chords]") {
    romp::ChordProgression p;
    p.setEnabled(true);
    p.setInputMode(static_cast<int>(romp::ChordInputMode::followDetected));

    opk::EventList in, out;
    in.add(noteOn(60, 0.8f, 0));
    in.add(noteOn(64, 0.8f, 0));
    in.add(noteOn(67, 0.8f, 10));
    p.processInputMidi(in, out, 64);

    CHECK(countNoteOns(out) >= 3);

    const auto det = p.getDetectedChord();
    CHECK(det.valid);
    CHECK(det.noteCount >= 3);
}

TEST_CASE("chords: note-map remap", "[chords]") {
    romp::ChordProgression p;
    p.setEnabled(true);
    p.setInputMode(static_cast<int>(romp::ChordInputMode::noteMap));
    p.setLength(4);

    opk::EventList in, out;
    in.add(noteOn(36, 0.8f, 0)); // C2 -> step 0
    p.processInputMidi(in, out, 64);
    CHECK(countNoteOns(out) >= 3);
}

TEST_CASE("chords: band coordinator", "[chords][band]") {
    auto& bc = romp::BandCoordinator::getInstance();
    const std::string band = "TestBand-1";
    const std::string a = "inst-a-" + band;
    const std::string b = "inst-b-" + band;

    romp::BandMemberState ma;
    ma.instanceId = a;
    ma.bandId = band;
    ma.role = "keys";
    ma.instrument = "Keys";
    ma.isLeader = true;
    ma.followBand = false;
    ma.lastSeenMs = 1.0e15; // never stale
    ma.detectedSymbol = "Cmaj7";
    ma.hasChord = true;
    bc.registerOrUpdate(ma);

    romp::BandMemberState mb;
    mb.instanceId = b;
    mb.bandId = band;
    mb.role = "bass";
    mb.instrument = "Bass";
    mb.isLeader = false;
    mb.followBand = true;
    mb.lastSeenMs = 1.0e15;
    mb.hasChord = true;
    bc.registerOrUpdate(mb);

    auto snap = bc.getSnapshot(band, b);
    CHECK(static_cast<int>(snap.members.size()) == 2);
    CHECK(snap.hasLeader);
    CHECK(snap.leader.instanceId == a);

    auto leader = bc.getLeaderState(band);
    CHECK(leader.instanceId == a);

    bc.setLeader(band, b);
    snap = bc.getSnapshot(band, a);
    CHECK(snap.leader.instanceId == b);

    // The audio-thread relay sees the leader's progression.
    romp::ChordSnapshot relayed;
    CHECK(bc.readLeaderProgression(band.c_str(), relayed));

    bc.unregister(a);
    bc.unregister(b);
    snap = bc.getSnapshot(band, a);
    CHECK(snap.members.empty());
}

TEST_CASE("chords: state round-trip", "[chords][state]") {
    romp::ChordProgression p;
    p.generateProgression(2, 5, 1, 99, 6); // R&B, F minor, 6 steps
    p.setInputMode(static_cast<int>(romp::ChordInputMode::followDetected));
    p.setEnabled(true);

    std::vector<std::byte> storage(64 * 1024);
    opk::StateWriter writer(storage);
    p.writeState(writer);
    REQUIRE(writer.finalize());

    opk::StateReader reader(std::span<const std::byte>(storage.data(), writer.bytesWritten()));
    REQUIRE(reader.ok());

    romp::ChordProgression p2;
    REQUIRE(p2.readState(reader));

    const auto s1 = p.getSnapshot();
    const auto s2 = p2.getSnapshot();
    CHECK(s1.length == s2.length);
    CHECK(s1.keyRoot == s2.keyRoot);
    CHECK(s1.keyScale == s2.keyScale);
    CHECK(s1.inputMode == s2.inputMode);
    CHECK(s1.styleIndex == s2.styleIndex);
    CHECK(s1.steps[0].root == s2.steps[0].root);
    CHECK(s1.steps[0].quality == s2.steps[0].quality);
}

// ===========================================================================
// OPK additions
// ===========================================================================

TEST_CASE("opk: parameter registry matches the generated schema", "[opk][params]") {
    auto pluginOwner = std::make_unique<opk::plugins::ChordStudioRomplerPlugin>();
    auto& plugin = *pluginOwner;
    const auto& registry = plugin.params();
    REQUIRE(registry.size() == static_cast<int>(opk::generated::kChordStudioRomplerParams.size()));
    REQUIRE(registry.size() == opk::plugins::ChordStudioRomplerPlugin::kNumParams);

    std::vector<std::uint64_t> stableIds;
    for (int i = 0; i < registry.size(); ++i) {
        const auto& info = registry.info(i);
        const auto& expected = opk::generated::kChordStudioRomplerParams[static_cast<std::size_t>(i)];
        CHECK(info.id == expected.id);
        CHECK(info.name == expected.name);
        CHECK(info.min == expected.min);
        CHECK(info.max == expected.max);
        CHECK(info.defaultValue == expected.defaultValue);

        // Lowercase OPK ids.
        for (char c : std::string(info.id)) {
            CHECK(!(c >= 'A' && c <= 'Z'));
        }
        stableIds.push_back(info.stableId());
    }

    std::sort(stableIds.begin(), stableIds.end());
    CHECK(std::adjacent_find(stableIds.begin(), stableIds.end()) == stableIds.end());
}

TEST_CASE("opk: paramChanged clamps, ignores NaN and reads back", "[opk][params]") {
    auto pluginOwner = std::make_unique<opk::plugins::ChordStudioRomplerPlugin>();
    auto& plugin = *pluginOwner;
    const auto& registry = plugin.params();
    const opk::ParamIndex index = registry.find("filtercutoff");
    REQUIRE(index != opk::kInvalidParam);

    plugin.paramChanged(index, 1.0e9f);
    CHECK(plugin.paramValue(index) == registry.info(index).max);

    plugin.paramChanged(index, -1.0e9f);
    CHECK(plugin.paramValue(index) == registry.info(index).min);

    plugin.paramChanged(index, std::nanf(""));
    CHECK(std::isfinite(plugin.paramValue(index)));

    plugin.paramChanged(-1, 1.0f); // ignored
    plugin.paramChanged(registry.size(), 1.0f);
    CHECK(plugin.paramValue(-1) == 0.0f);
    CHECK(plugin.paramValue(registry.size()) == 0.0f);
}

TEST_CASE("opk: renders deterministically", "[opk][determinism]") {
    const auto dir = tempDir("rompler_determinism");
    const auto wav = dir / "tone_C4.wav";
    auto source = makeSine(261.6256, kSr, 1.0, 60);
    writeWav(wav, source->buffer, kSr);

    auto render = [&](opk::plugins::ChordStudioRomplerPlugin& plugin, Block& block,
                      const std::vector<opk::Event>& events) {
        plugin.prepare(opk::PrepareContext{kSr, 512});
        plugin.loadSampleFile(wav.string());
        opk::ProcessContext context;
        context.sampleRate = kSr;
        context.maxBlockSize = 512;
        auto view = block.view();
        plugin.process(context, view, events);
    };

    auto aOwner = std::make_unique<opk::plugins::ChordStudioRomplerPlugin>();
    auto bOwner = std::make_unique<opk::plugins::ChordStudioRomplerPlugin>();
    auto& a = *aOwner;
    auto& b = *bOwner;
    Block blockA(512), blockB(512);
    const std::vector<opk::Event> events = {noteOn(60, 0.9f)};
    render(a, blockA, events);
    render(b, blockB, events);

    CHECK(blockA.left == blockB.left);
    CHECK(blockA.right == blockB.right);
    CHECK(allFinite(blockA));

    double energy = 0.0;
    for (const float sample : blockA.left) energy += static_cast<double>(sample) * sample;
    CHECK(energy > 1.0e-6); // the note actually sounded

    std::filesystem::remove_all(dir);
}

TEST_CASE("opk: every parameter extreme stays finite", "[opk][extremes]") {
    const auto dir = tempDir("rompler_extremes");
    const auto wav = dir / "tone_C4.wav";
    auto source = makeSine(261.6256, kSr, 0.5, 60);
    writeWav(wav, source->buffer, kSr);

    auto pluginOwner = std::make_unique<opk::plugins::ChordStudioRomplerPlugin>();
    auto& plugin = *pluginOwner;
    plugin.prepare(opk::PrepareContext{kSr, 512});
    plugin.loadSampleFile(wav.string());

    opk::ProcessContext context;
    context.sampleRate = kSr;
    context.maxBlockSize = 512;
    context.transport.playing = true;

    Block block(512);
    const auto& registry = plugin.params();
    const opk::Event oneNote[1] = {noteOn(60, 1.0f)};

    for (int i = 0; i < registry.size(); ++i) {
        const auto& info = registry.info(i);
        for (const float value : {info.min, info.max}) {
            plugin.paramChanged(i, value);

            auto view = block.view();
            plugin.process(context, view, oneNote);
            CHECK(allFinite(block));
        }
    }

    std::filesystem::remove_all(dir);
}

TEST_CASE("opk: block sizes from 1 to 2048", "[opk][blocks]") {
    auto pluginOwner = std::make_unique<opk::plugins::ChordStudioRomplerPlugin>();
    auto& plugin = *pluginOwner;
    plugin.prepare(opk::PrepareContext{kSr, 2048});

    opk::ProcessContext context;
    context.sampleRate = kSr;
    context.maxBlockSize = 2048;

    for (const int frames : {1, 16, 64, 512, 2048}) {
        Block block(frames);
        const std::vector<opk::Event> events = {noteOn(60, 0.8f),
                                                noteOff(60, std::max(0, frames - 1))};
        auto view = block.view();
        plugin.process(context, view, events);
        CHECK(allFinite(block));
    }
}

TEST_CASE("opk: mono output stays finite", "[opk][mono]") {
    auto pluginOwner = std::make_unique<opk::plugins::ChordStudioRomplerPlugin>();
    auto& plugin = *pluginOwner;
    plugin.prepare(opk::PrepareContext{kSr, 256});

    std::vector<float> mono(256, 0.0f);
    float* channels[1] = {mono.data()};
    opk::ProcessContext context;
    context.sampleRate = kSr;
    context.maxBlockSize = 256;

    const opk::Event oneNote[1] = {noteOn(60, 0.8f)};
    plugin.process(context, opk::AudioBlock{channels, 1, 256}, oneNote);
    for (const float sample : mono) CHECK(std::isfinite(sample));
}

TEST_CASE("opk: meters and scope publish", "[opk][meters]") {
    auto pluginOwner = std::make_unique<opk::plugins::ChordStudioRomplerPlugin>();
    auto& plugin = *pluginOwner;
    plugin.prepare(opk::PrepareContext{kSr, 512});

    Block block(512);
    opk::ProcessContext context;
    context.sampleRate = kSr;
    auto view = block.view();
    const opk::Event oneNote[1] = {noteOn(60, 1.0f)};
            plugin.process(context, view, oneNote);

    REQUIRE(plugin.meters().size() >= 2);
    const opk::MeterIndex l = plugin.meters().find("out.l");
    REQUIRE(l != opk::kInvalidMeter);
    CHECK(plugin.meters().value(l) <= plugin.meters().info(l).max);

    std::vector<float> scope(128 * 2, 0.0f);
    REQUIRE(plugin.scope() != nullptr);
    CHECK(plugin.scope()->read(scope.data(), 128) == 128);
}

TEST_CASE("opk: latency follows the time-preserving path", "[opk][latency]") {
    auto pluginOwner = std::make_unique<opk::plugins::ChordStudioRomplerPlugin>();
    auto& plugin = *pluginOwner;
    plugin.prepare(opk::PrepareContext{kSr, 512});
    CHECK(plugin.latencySamples() == 0);

    const opk::ParamIndex pitchMode = plugin.params().find("pitchmode");
    const opk::ParamIndex sustainMode = plugin.params().find("sustainmode");
    REQUIRE(pitchMode != opk::kInvalidParam);
    REQUIRE(sustainMode != opk::kInvalidParam);

    plugin.paramChanged(pitchMode, 1.0f); // time preserve
    CHECK(plugin.latencySamples() > 0);

    plugin.paramChanged(sustainMode, 2.0f); // granular has no stretch latency
    CHECK(plugin.latencySamples() == 0);
}

TEST_CASE("opk: factory programs", "[opk][programs]") {
    auto pluginOwner = std::make_unique<opk::plugins::ChordStudioRomplerPlugin>();
    auto& plugin = *pluginOwner;
    REQUIRE(plugin.numPrograms() == 5);
    CHECK(std::string(plugin.programName(0)) == "Init");
    CHECK(plugin.currentProgram() == 0);

    const opk::ParamIndex attack = plugin.params().find("attack");
    const float before = plugin.paramValue(attack);

    plugin.setProgram(1); // Soft Pad
    CHECK(plugin.currentProgram() == 1);
    CHECK(plugin.paramValue(attack) != before);

    plugin.setProgram(0); // Init restores defaults
    CHECK(plugin.paramValue(attack) == plugin.params().info(attack).defaultValue);
}

TEST_CASE("opk: state round-trip", "[opk][state]") {
    auto aOwner = std::make_unique<opk::plugins::ChordStudioRomplerPlugin>();
    auto& a = *aOwner;
    a.paramChanged(a.params().find("density"), 55.0f);
    a.paramChanged(a.params().find("chordstyle"), 4.0f);
    a.paramChanged(a.params().find("chordstep3root"), 10.0f);
    a.paramChanged(a.params().find("bandslot"), 3.0f);

    std::vector<std::byte> storage(256 * 1024);
    opk::StateWriter writer(storage);
    a.saveState(writer);
    REQUIRE(writer.finalize());

    auto bOwner = std::make_unique<opk::plugins::ChordStudioRomplerPlugin>();
    auto& b = *bOwner;
    opk::StateReader reader(std::span<const std::byte>(storage.data(), writer.bytesWritten()));
    REQUIRE(reader.ok());
    REQUIRE(b.loadState(reader));

    for (int i = 0; i < a.params().size(); ++i) {
        CHECK(b.paramValue(i) == a.paramValue(i));
    }

    // A foreign magic is rejected.
    std::vector<std::byte> junk(64, std::byte{0});
    opk::StateReader bad(junk);
    CHECK(!b.loadState(bad));
}

TEST_CASE("opk: ui state JSON and actions", "[opk][ui]") {
    const auto dir = tempDir("rompler_ui");
    const auto wav = dir / "tone_C4.wav";
    auto source = makeSine(261.6256, kSr, 0.5, 60);
    writeWav(wav, source->buffer, kSr);

    auto pluginOwner = std::make_unique<opk::plugins::ChordStudioRomplerPlugin>();
    auto& plugin = *pluginOwner;
    plugin.prepare(opk::PrepareContext{kSr, 512});

    const std::string json = plugin.uiStateJson();
    CHECK(JsonCheck::valid(json));
    CHECK(json.front() == '{');
    CHECK(json.back() == '}');
    CHECK(json.find("\"sample\"") != std::string::npos);
    CHECK(json.find("\"chord\"") != std::string::npos);
    CHECK(json.find("\"band\"") != std::string::npos);
    CHECK(json.find("\"packs\"") != std::string::npos);

    const std::string after = plugin.uiAction("loadbank", wav.string());
    CHECK(JsonCheck::valid(after));
    CHECK(plugin.getLoadedSampleName() == "tone_C4");
    CHECK(after.find("\"tone_C4\"") != std::string::npos);
    CHECK(plugin.getNumBrowserSamples() == 1);

    plugin.uiAction("sample.next", "");
    plugin.uiAction("sample.prev", "");
    CHECK(plugin.getNumBrowserSamples() == 1);

    // Chord actions regenerate the steps and keep the engine in sync.
    plugin.uiAction("chord.generate", "");
    plugin.uiAction("chord.reroll", "");
    plugin.uiAction("chord.randomize", "");
    plugin.uiAction("chord.trigger.1", "");
    plugin.uiAction("chord.release", "");

    Block block(512);
    opk::ProcessContext context;
    context.sampleRate = kSr;
    auto view = block.view();
    plugin.process(context, view, std::span<const opk::Event>{});
    CHECK(allFinite(block));

    std::filesystem::remove_all(dir);
}

TEST_CASE("rompler: WAV and AIFF decoding", "[rompler][file]") {
    const auto dir = tempDir("rompler_files");
    const auto wav = dir / "roundtrip.wav";

    romp::AudioBuffer buffer(2, 1000);
    for (int i = 0; i < 1000; ++i) {
        buffer.setSample(0, i, 0.5f * std::sin(static_cast<float>(i) * 0.1f));
        buffer.setSample(1, i, 0.25f);
    }
    writeWav(wav, buffer, 44100.0);

    const auto loaded = romp::loadAudioFile(wav.string());
    REQUIRE(loaded.ok());
    CHECK(loaded.buffer.getNumChannels() == 2);
    CHECK(loaded.buffer.getNumSamples() == 1000);
    CHECK(loaded.sampleRate == 44100.0);
    CHECK(std::abs(loaded.buffer.getSample(0, 10) - buffer.getSample(0, 10)) < 1.0e-3f);

    // AIFF PCM round-trip (big-endian, 80-bit sample rate).
    const auto aiff = dir / "roundtrip.aiff";
    writeAiff(aiff, buffer, 44100.0);
    const auto loadedAiff = romp::loadAudioFile(aiff.string());
    REQUIRE(loadedAiff.ok());
    CHECK(loadedAiff.buffer.getNumChannels() == 2);
    CHECK(loadedAiff.buffer.getNumSamples() == 1000);
    CHECK(std::abs(loadedAiff.sampleRate - 44100.0) < 1.0e-6);
    CHECK(std::abs(loadedAiff.buffer.getSample(0, 10) - buffer.getSample(0, 10)) < 1.0e-3f);

    // Unsupported/absent file: empty, not a crash.
    CHECK(!romp::loadAudioFile((dir / "missing.wav").string()).ok());

    std::filesystem::remove_all(dir);
}

TEST_CASE("rompler: limiter and grain determinism", "[rompler][determinism]") {
    romp::Limiter limiter;
    limiter.prepare(kSr);
    limiter.setThreshold(-1.0f);
    limiter.setRelease(50.0f);

    std::vector<float> l(512), r(512);
    for (int i = 0; i < 512; ++i) {
        l[static_cast<std::size_t>(i)] = 2.0f * std::sin(static_cast<float>(i) * 0.2f);
        r[static_cast<std::size_t>(i)] = -2.0f * std::cos(static_cast<float>(i) * 0.2f);
    }
    limiter.process(l.data(), r.data(), 512);
    for (int i = 0; i < 512; ++i) {
        CHECK(std::abs(l[static_cast<std::size_t>(i)]) <= 1.0f);
        CHECK(std::abs(r[static_cast<std::size_t>(i)]) <= 1.0f);
    }

    // Two grain clouds with the same seed render identical grains.
    auto source = makeSine(220.0, kSr, 1.0, 60);
    romp::GrainCloudParams gp;
    gp.grainSizeMs = 50.0;
    gp.density = 20.0;

    auto renderCloud = [&](romp::GrainCloud& cloud) {
        cloud.prepare(kSr);
        cloud.setSeed(1234u);
        cloud.setParams(gp);
        cloud.start(source, 1.0, 0.0, 0.0, static_cast<double>(source->numSamples()), false, true);
        romp::AudioBuffer out(2, 2048);
        cloud.render(out, 0, 2048, nullptr, 1.0f);
        return out;
    };

    romp::GrainCloud a, b;
    const auto outA = renderCloud(a);
    const auto outB = renderCloud(b);
    bool identical = true;
    for (int ch = 0; ch < 2; ++ch) {
        for (int i = 0; i < 2048; ++i) identical = identical && outA.getSample(ch, i) == outB.getSample(ch, i);
    }
    CHECK(identical);
}
