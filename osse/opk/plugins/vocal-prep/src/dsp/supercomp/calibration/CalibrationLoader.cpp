#include "CalibrationLoader.h"
#include "CalibrationSchema.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <optional>
#include <sstream>

namespace supercomp::dsp {
namespace {

struct Cursor { std::string_view s; size_t i = 0; };

void skipWs(Cursor& c) { while (c.i < c.s.size() && std::isspace((unsigned char)c.s[c.i])) ++c.i; }

bool consume(Cursor& c, char ch) { skipWs(c); if (c.i < c.s.size() && c.s[c.i] == ch) { ++c.i; return true; } return false; }

std::optional<std::string> parseString(Cursor& c) {
    skipWs(c);
    if (c.i >= c.s.size() || c.s[c.i] != '"') return std::nullopt;
    ++c.i;
    std::string out;
    while (c.i < c.s.size()) {
        char ch = c.s[c.i++];
        if (ch == '"') return out;
        if (ch == '\\' && c.i < c.s.size()) {
            char esc = c.s[c.i++];
            switch (esc) { case '"': out.push_back('"'); break; case '\\': out.push_back('\\'); break; case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break; case 'f': out.push_back('\f'); break; case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break; case 't': out.push_back('\t'); break; default: out.push_back(esc); break; }
        } else out.push_back(ch);
    }
    return std::nullopt;
}

std::optional<double> parseNumber(Cursor& c) {
    skipWs(c);
    size_t start = c.i;
    if (c.i < c.s.size() && (c.s[c.i] == '-' || c.s[c.i] == '+')) ++c.i;
    bool any = false;
    while (c.i < c.s.size() && std::isdigit((unsigned char)c.s[c.i])) { ++c.i; any = true; }
    if (c.i < c.s.size() && c.s[c.i] == '.') { ++c.i; while (c.i < c.s.size() && std::isdigit((unsigned char)c.s[c.i])) { ++c.i; any = true; } }
    if (c.i < c.s.size() && (c.s[c.i] == 'e' || c.s[c.i] == 'E')) { ++c.i; if (c.i < c.s.size() && (c.s[c.i]=='+'||c.s[c.i]=='-')) ++c.i; while (c.i < c.s.size() && std::isdigit((unsigned char)c.s[c.i])) { ++c.i; any = true; } }
    if (!any) return std::nullopt;
    double v = 0.0;
    auto sv = c.s.substr(start, c.i - start);
    auto [ptr, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), v);
    if (ec == std::errc{}) return std::isfinite(v) ? std::optional<double>(v) : std::nullopt;
    try {
        const double parsed = std::stod(std::string(sv));
        return std::isfinite(parsed) ? std::optional<double>(parsed) : std::nullopt;
    } catch (...) {
        return std::nullopt;
    }
}

void skipValue(Cursor& c); // fwd

std::optional<std::unordered_map<std::string, float>> parseNumberObject(
    Cursor& c, std::vector<std::string>* skippedStringKeys = nullptr) {
    skipWs(c);
    if (!consume(c, '{')) return std::nullopt;
    std::unordered_map<std::string, float> out;
    skipWs(c);
    if (consume(c, '}')) return out;
    while (true) {
        auto key = parseString(c);
        if (!key || !consume(c, ':')) return std::nullopt;
        skipWs(c);
        if (c.i < c.s.size() && c.s[c.i] == '{') {
            // nested object: flatten not supported; skip for number map, keep simple
            skipValue(c);
        } else if (c.i < c.s.size() && c.s[c.i] == '"') {
            // string value in number map: skipped (profile maps are float-only); report for schema validation.
            (void)parseString(c);
            if (skippedStringKeys) skippedStringKeys->push_back(*key);
        } else {
            auto num = parseNumber(c);
            if (num) out[*key] = static_cast<float>(*num);
            else skipValue(c);
        }
        skipWs(c);
        if (consume(c, '}')) break;
        if (!consume(c, ',')) return std::nullopt;
    }
    return out;
}

void skipValue(Cursor& c) {
    skipWs(c);
    if (c.i >= c.s.size()) return;
    char ch = c.s[c.i];
    if (ch == '"') { (void)parseString(c); return; }
    if (ch == '{') { ++c.i; skipWs(c); if (consume(c,'}')) return; while (c.i < c.s.size()) { (void)parseString(c); consume(c,':'); skipValue(c); skipWs(c); if (consume(c,'}')) return; consume(c,','); } return; }
    if (ch == '[') { ++c.i; skipWs(c); if (consume(c,']')) return; while (c.i < c.s.size()) { skipValue(c); skipWs(c); if (consume(c,']')) return; consume(c,','); } return; }
    if (ch == 't') { c.i += 4; return; }
    if (ch == 'f') { c.i += 5; return; }
    if (ch == 'n') { c.i += 4; return; }
    (void)parseNumber(c);
}

CalibrationConfidence parseConfidence(std::string_view s) {
    if (s == "high") return CalibrationConfidence::High;
    if (s == "medium") return CalibrationConfidence::Medium;
    return CalibrationConfidence::Low;
}

OversamplingMode parseOs(std::string_view s) {
    if (s == "none") return OversamplingMode::None;
    if (s == "2x") return OversamplingMode::X2;
    return OversamplingMode::X4;
}

} // namespace

namespace {
struct Sha256 {
    std::array<uint32_t, 8> s{
        0x6a09e667u,0xbb67ae85u,0x3c6ef372u,0xa54ff53au,
        0x510e527fu,0x9b05688cu,0x1f83d9abu,0x5be0cd19u};
    std::array<uint8_t, 64> buf{};
    size_t n = 0;
    uint64_t total = 0;

    static uint32_t rotr(uint32_t x, uint32_t r) { return (x >> r) | (x << (32u - r)); }
    static uint32_t Ch(uint32_t x, uint32_t y, uint32_t z) { return (x & y) ^ (~x & z); }
    static uint32_t Maj(uint32_t x, uint32_t y, uint32_t z) { return (x & y) ^ (x & z) ^ (y & z); }
    static uint32_t S0(uint32_t x) { return rotr(x,2) ^ rotr(x,13) ^ rotr(x,22); }
    static uint32_t S1(uint32_t x) { return rotr(x,6) ^ rotr(x,11) ^ rotr(x,25); }
    static uint32_t s0(uint32_t x) { return rotr(x,7) ^ rotr(x,18) ^ (x >> 3); }
    static uint32_t s1(uint32_t x) { return rotr(x,17) ^ rotr(x,19) ^ (x >> 10); }

    void block(const uint8_t* p) {
        static constexpr uint32_t K[64] = {
            0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
            0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
            0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
            0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
            0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
            0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
            0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
            0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u};
        uint32_t w[64];
        for (int i = 0; i < 16; ++i) {
            const size_t j = static_cast<size_t>(i) * 4;
            w[i] = (uint32_t(p[j])<<24) | (uint32_t(p[j+1])<<16) | (uint32_t(p[j+2])<<8) | uint32_t(p[j+3]);
        }
        for (int i = 16; i < 64; ++i) w[i] = s1(w[i-2]) + w[i-7] + s0(w[i-15]) + w[i-16];
        uint32_t a=s[0],b=s[1],c=s[2],d=s[3],e=s[4],f=s[5],g=s[6],h=s[7];
        for (int i = 0; i < 64; ++i) {
            const uint32_t t1 = h + S1(e) + Ch(e,f,g) + K[i] + w[i];
            const uint32_t t2 = S0(a) + Maj(a,b,c);
            h=g; g=f; f=e; e=d+t1; d=c; c=b; b=a; a=t1+t2;
        }
        s[0]+=a; s[1]+=b; s[2]+=c; s[3]+=d; s[4]+=e; s[5]+=f; s[6]+=g; s[7]+=h;
    }

    void update(const uint8_t* data, size_t len) {
        total += static_cast<uint64_t>(len) * 8u;
        while (len > 0) {
            const size_t take = std::min(len, 64 - n);
            std::copy(data, data + take, buf.data() + n);
            n += take; data += take; len -= take;
            if (n == 64) { block(buf.data()); n = 0; }
        }
    }

    std::array<uint8_t, 32> finish() {
        buf[n++] = 0x80;
        if (n > 56) { while (n < 64) buf[n++] = 0; block(buf.data()); n = 0; }
        while (n < 56) buf[n++] = 0;
        for (int i = 7; i >= 0; --i) buf[n++] = static_cast<uint8_t>((total >> (i*8)) & 0xffu);
        block(buf.data());
        std::array<uint8_t, 32> out{};
        for (int i = 0; i < 8; ++i) {
            out[size_t(i*4)+0] = static_cast<uint8_t>((s[size_t(i)] >> 24) & 0xffu);
            out[size_t(i*4)+1] = static_cast<uint8_t>((s[size_t(i)] >> 16) & 0xffu);
            out[size_t(i*4)+2] = static_cast<uint8_t>((s[size_t(i)] >> 8) & 0xffu);
            out[size_t(i*4)+3] = static_cast<uint8_t>(s[size_t(i)] & 0xffu);
        }
        return out;
    }
};
} // namespace

std::string CalibrationLoader::sha256Hex(std::string_view data) {
    Sha256 h;
    h.update(reinterpret_cast<const uint8_t*>(data.data()), data.size());
    const auto digest = h.finish();
    std::ostringstream ss;
    ss << std::hex << std::setfill('0');
    for (uint8_t b : digest) ss << std::setw(2) << static_cast<unsigned>(b);
    return ss.str();
}

std::string CalibrationLoader::sha256FileHex(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return {};
    Sha256 h;
    std::array<char, 8192> buf{};
    while (f.good()) {
        f.read(buf.data(), static_cast<std::streamsize>(buf.size()));
        const std::streamsize got = f.gcount();
        if (got > 0) h.update(reinterpret_cast<const uint8_t*>(buf.data()), static_cast<size_t>(got));
    }
    const auto digest = h.finish();
    std::ostringstream ss;
    ss << std::hex << std::setfill('0');
    for (uint8_t b : digest) ss << std::setw(2) << static_cast<unsigned>(b);
    return ss.str();
}

namespace {

std::optional<std::vector<std::string>> parseStringArray(Cursor& c) {
    skipWs(c);
    if (!consume(c, '[')) return std::nullopt;
    std::vector<std::string> out;
    skipWs(c);
    if (consume(c, ']')) return out;
    while (true) {
        auto s = parseString(c);
        if (!s) { skipValue(c); }
        else out.push_back(*s);
        skipWs(c);
        if (consume(c, ']')) break;
        if (!consume(c, ',')) return std::nullopt;
    }
    return out;
}

std::optional<CalibrationCaptureRef> parseCaptureRef(Cursor& c) {
    skipWs(c);
    if (!consume(c, '{')) return std::nullopt;
    CalibrationCaptureRef ref;
    skipWs(c);
    if (consume(c, '}')) return ref;
    while (true) {
        auto key = parseString(c);
        if (!key || !consume(c, ':')) return std::nullopt;
        if (*key == "id") { auto s = parseString(c); if (s) ref.id = *s; }
        else if (*key == "kind") { auto s = parseString(c); if (s) ref.kind = *s; }
        else if (*key == "path") { auto s = parseString(c); if (s) ref.path = *s; }
        else if (*key == "sha256") { auto s = parseString(c); if (s) ref.sha256 = *s; }
        else if (*key == "notes") { auto s = parseString(c); if (s) ref.notes = *s; }
        else { skipValue(c); }
        skipWs(c);
        if (consume(c, '}')) break;
        if (!consume(c, ',')) return std::nullopt;
    }
    return ref;
}

std::optional<CalibrationProvenance> parseProvenance(Cursor& c) {
    skipWs(c);
    if (!consume(c, '{')) return std::nullopt;
    CalibrationProvenance p;
    skipWs(c);
    if (consume(c, '}')) return p;
    while (true) {
        auto key = parseString(c);
        if (!key || !consume(c, ':')) return std::nullopt;
        if (*key == "method") { auto s = parseString(c); if (s) p.method = *s; }
        else if (*key == "measured") {
            skipWs(c);
            if (c.i < c.s.size() && c.s[c.i] == 't') { p.measured = true; c.i += 4; }
            else if (c.i < c.s.size() && c.s[c.i] == 'f') { p.measured = false; c.i += 5; }
            else skipValue(c);
        }
        else if (*key == "date") { auto s = parseString(c); if (s) p.date = *s; }
        else if (*key == "sources") { auto arr = parseStringArray(c); if (arr) p.sources = *arr; else skipValue(c); }
        else if (*key == "revision_notes" || *key == "revisionNotes") { auto s = parseString(c); if (s) p.revisionNotes = *s; }
        else if (*key == "captures") {
            skipWs(c);
            if (consume(c, '[')) {
                skipWs(c);
                if (!consume(c, ']')) {
                    while (true) {
                        auto cap = parseCaptureRef(c);
                        if (cap) p.captures.push_back(*cap);
                        skipWs(c);
                        if (consume(c, ']')) break;
                        if (!consume(c, ',')) { skipValue(c); break; }
                    }
                }
            } else { skipValue(c); }
        }
        else { skipValue(c); }
        skipWs(c);
        if (consume(c, '}')) break;
        if (!consume(c, ',')) return std::nullopt;
    }
    return p;
}

} // namespace

CalibrationLoadResult CalibrationLoader::loadFromJson(std::string_view jsonText) {
    CalibrationLoadResult result;
    Cursor c{jsonText, 0};
    // Skip UTF-8 BOM if present.
    if (c.s.size() >= 3 &&
        static_cast<unsigned char>(c.s[0]) == 0xEF &&
        static_cast<unsigned char>(c.s[1]) == 0xBB &&
        static_cast<unsigned char>(c.s[2]) == 0xBF) {
        c.i = 3;
    }
    skipWs(c);
    if (!consume(c, '{')) { result.diagnostics.push_back({CalibrationDiagnostic::Level::Error, "Expected JSON object"}); return result; }

    std::optional<std::string> modelIdStr, revision, confidence, os;
    while (true) {
        skipWs(c);
        if (consume(c, '}')) break;
        auto key = parseString(c);
        if (!key || !consume(c, ':')) { result.diagnostics.push_back({CalibrationDiagnostic::Level::Error, "Malformed JSON key"}); return result; }
        skipWs(c);
        if (*key == "profileVersion") { auto n = parseNumber(c); if (n) result.profile.profileVersion = (int)*n; }
        else if (*key == "modelId") { modelIdStr = parseString(c); }
        else if (*key == "revision") { revision = parseString(c); }
        else if (*key == "confidence") { confidence = parseString(c); }
        else if (*key == "recommendedOversampling") { os = parseString(c); }
        else if (*key == "notes") { auto s = parseString(c); if (s) result.profile.notes = *s; }
        else if (*key == "profileHash") { auto s = parseString(c); if (s) result.profile.profileHash = *s; }
        else if (*key == "provenance") {
            auto prov = parseProvenance(c);
            if (prov) result.profile.provenance = *prov;
            else { result.diagnostics.push_back({CalibrationDiagnostic::Level::Warning, "Malformed provenance object; ignored"}); skipValue(c); }
        }
        else if (*key == "hiddenTrims") {
            std::vector<std::string> skipped;
            auto m = parseNumberObject(c, &skipped);
            if (m) result.profile.hiddenTrims = *m;
            for (const auto& sk : skipped)
                result.diagnostics.push_back({CalibrationDiagnostic::Level::Warning, "hiddenTrims." + sk + " is string-valued; skipped (number map only)"});
        }
        else if (*key == "detector") {
            std::vector<std::string> skipped;
            auto m = parseNumberObject(c, &skipped);
            if (m) result.profile.detector = *m;
            for (const auto& sk : skipped)
                result.diagnostics.push_back({CalibrationDiagnostic::Level::Warning, "detector." + sk + " is string-valued; skipped (number map only)"});
        }
        else if (*key == "gainElement") {
            std::vector<std::string> skipped;
            auto m = parseNumberObject(c, &skipped);
            if (m) result.profile.gainElement = *m;
            for (const auto& sk : skipped)
                result.diagnostics.push_back({CalibrationDiagnostic::Level::Warning, "gainElement." + sk + " is string-valued; skipped (number map only)"});
        }
        else if (*key == "color") {
            std::vector<std::string> skipped;
            auto m = parseNumberObject(c, &skipped);
            if (m) result.profile.color = *m;
            for (const auto& sk : skipped)
                result.diagnostics.push_back({CalibrationDiagnostic::Level::Warning, "color." + sk + " is string-valued; skipped (number map only)"});
        }
        else { skipValue(c); }
        skipWs(c);
        if (consume(c, '}')) break;
        if (!consume(c, ',')) { result.diagnostics.push_back({CalibrationDiagnostic::Level::Error, "Expected ',' or '}'"}); return result; }
    }

    if (!modelIdStr) { result.diagnostics.push_back({CalibrationDiagnostic::Level::Error, "Missing modelId"}); return result; }
    auto mid = modelIdFromString(*modelIdStr);
    if (!mid) { result.diagnostics.push_back({CalibrationDiagnostic::Level::Error, "Unknown modelId: " + *modelIdStr}); return result; }
    result.profile.modelId = *mid;
    if (revision) result.profile.revision = *revision;
    else result.diagnostics.push_back({CalibrationDiagnostic::Level::Warning, "Missing revision; using default"});
    if (confidence) result.profile.confidence = parseConfidence(*confidence);
    if (os) result.profile.recommendedOversampling = parseOs(*os);

    // Harden known schema keys before validation/swap: clamp out-of-range and replace NaN/Inf with defaults.
    const int fixed = CalibrationSchema::clampToSchema(result.profile);
    if (fixed > 0) {
        result.diagnostics.push_back({CalibrationDiagnostic::Level::Warning,
            "Clamped/repaired " + std::to_string(fixed) + " out-of-range or non-finite schema key(s)"});
    }

    auto v = validate(result.profile);
    result.diagnostics.insert(result.diagnostics.end(), v.begin(), v.end());
    result.ok = std::none_of(result.diagnostics.begin(), result.diagnostics.end(), [](const auto& d){ return d.level == CalibrationDiagnostic::Level::Error; });
    return result;
}

std::vector<CalibrationDiagnostic> CalibrationLoader::validate(const CalibrationProfile& profile) {
    std::vector<CalibrationDiagnostic> d;
    if (profile.profileVersion != 1)
        d.push_back({CalibrationDiagnostic::Level::Error, "Unsupported profileVersion (expected 1)"});
    if (profile.revision.empty())
        d.push_back({CalibrationDiagnostic::Level::Error, "revision must not be empty"});
    if (profile.modelId == ModelId::Count)
        d.push_back({CalibrationDiagnostic::Level::Error, "modelId must not be Count"});
    if (profile.confidence == CalibrationConfidence::Low)
        d.push_back({CalibrationDiagnostic::Level::Warning, "Low-confidence profile; not factory-reference"});

    auto isHexSha256 = [](const std::string& s) {
        if (s.size() != 64) return false;
        for (unsigned char ch : s) {
            if (!std::isxdigit(ch)) return false;
        }
        return true;
    };
    auto normalizeHash = [](std::string s) {
        if (s.rfind("sha256:", 0) == 0) s = s.substr(7);
        return s;
    };

    if (!profile.profileHash.empty() && !isHexSha256(normalizeHash(profile.profileHash))) {
        d.push_back({CalibrationDiagnostic::Level::Error, "profileHash must be sha256 hex (64 chars)"});
    }

    if (profile.provenance.measured && profile.provenance.captures.empty()) {
        d.push_back({CalibrationDiagnostic::Level::Warning, "Measured profile has no capture references"});
    }

    for (const auto& cap : profile.provenance.captures) {
        if (cap.id.empty())
            d.push_back({CalibrationDiagnostic::Level::Warning, "Capture reference missing id"});
        if (cap.kind.empty())
            d.push_back({CalibrationDiagnostic::Level::Warning, "Capture reference missing kind"});
        if (!cap.sha256.empty() && !isHexSha256(normalizeHash(cap.sha256))) {
            d.push_back({CalibrationDiagnostic::Level::Error, "Capture " + (cap.id.empty() ? "<unknown>" : cap.id) + " has invalid sha256"});
        }
    }

    // Schema field/range validation (known keys). Report as errors to prevent bad swaps.
    std::string schemaErr;
    if (!CalibrationSchema::validate(profile, schemaErr)) {
        // CalibrationSchema::validate also reports version/revision/modelId; avoid duplicate noise.
        // Keep only key-range/finite issues here.
        if (schemaErr.find('.') != std::string::npos || schemaErr.find("not finite") != std::string::npos || schemaErr.find("out of range") != std::string::npos) {
            d.push_back({CalibrationDiagnostic::Level::Error, "Schema validation: " + schemaErr});
        }
    }
    return d;
}

CalibrationProfile CalibrationLoader::defaultProfile(ModelId modelId) {
    CalibrationProfile p;
    p.profileVersion = 1;
    p.modelId = modelId;
    p.revision = std::string(toString(modelId)) + ".default";
    p.confidence = CalibrationConfidence::Low;
    p.recommendedOversampling = (gainReductionTypeFor(modelId) == GainReductionType::Vca) ? OversamplingMode::X2 : OversamplingMode::X4;
    p.notes = "Generated code default profile. Use a calibration asset with provenance/capture hashes for release-grade model behavior.";
    p.provenance.method = "code-default";
    p.provenance.measured = false;
    p.provenance.date = "2026-12-02";
    p.provenance.revisionNotes = "Fallback profile generated in code; not a measured hardware/reference capture.";
    p.hiddenTrims["outputTrimDb"] = 0.0f;
    p.detector["attackScale"] = 1.0f;
    p.detector["releaseScale"] = 1.0f;
    p.gainElement["drive"] = 1.0f;
    p.color["saturationDrive"] = 0.2f;
    if (modelId == ModelId::SslGBus) {
        p.detector["autoReleaseFastMs"] = 100.0f;
        p.detector["autoReleaseSlowMs"] = 1200.0f;
        p.detector["autoReleaseSlowAttackMs"] = 400.0f;
        p.detector["autoReleaseFastLeak"] = 4.0f;
        p.confidence = CalibrationConfidence::Medium;
    } else if (modelId == ModelId::Dbx160) {
        p.detector["rmsWindowMs"] = 10.0f;
        p.detector["overEasyWidthDb"] = 8.0f;
        p.confidence = CalibrationConfidence::Medium;
    } else if (modelId == ModelId::Api2500) {
        p.detector["rmsWindowMs"] = 10.0f;
        p.detector["thrustNorm"] = 0.0f;
        p.detector["thrustMed"] = 0.5f;
        p.detector["thrustLoud"] = 1.0f;
        p.confidence = CalibrationConfidence::Medium;
    } else if (modelId == ModelId::Neve33609) {
        p.detector["recoveryA1FastMs"] = 100.0f;
        p.detector["recoveryA1SlowMs"] = 2000.0f;
        p.detector["recoveryA2FastMs"] = 50.0f;
        p.detector["recoveryA2SlowMs"] = 5000.0f;
        p.detector["neveLimThreshOffDb"] = 12.0f;
        p.confidence = CalibrationConfidence::Medium;
    } else if (modelId == ModelId::Fairchild670) {
        p.detector["fairchildTc1AtkMs"] = 0.2f; p.detector["fairchildTc1RelMs"] = 300.0f;
        p.detector["fairchildTc2AtkMs"] = 0.2f; p.detector["fairchildTc2RelMs"] = 800.0f;
        p.detector["fairchildTc3AtkMs"] = 0.4f; p.detector["fairchildTc3RelMs"] = 2000.0f;
        p.detector["fairchildTc4AtkMs"] = 0.8f; p.detector["fairchildTc4RelMs"] = 5000.0f;
        p.detector["fairchildTc5AtkMs"] = 0.2f; p.detector["fairchildTc5RelMs"] = 2000.0f;
        p.detector["fairchildTc6AtkMs"] = 0.2f; p.detector["fairchildTc6RelMs"] = 10000.0f;
    } else if (modelId == ModelId::ManleyVariMu) {
        p.detector["manleyHpScHz"] = 100.0f;
    } else if (modelId == ModelId::Cl1b) {
        p.detector["cl1bFixedAtkMs"] = 5.0f;
        p.detector["cl1bFixedRelMs"] = 250.0f;
        p.detector["cl1bFixManManualWt"] = 0.5f;
        p.detector["cl1bFixManFixedWt"] = 0.5f;
    }
    return p;
}

} // namespace supercomp::dsp
