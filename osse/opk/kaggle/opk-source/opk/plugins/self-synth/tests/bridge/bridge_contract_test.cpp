#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

std::string read_file(const fs::path &path) {
    std::ifstream in(path, std::ios::binary);
    REQUIRE(in.is_open());
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

void require_contains(const std::string &haystack, const std::string &needle) {
    INFO("missing: " << needle);
    REQUIRE(haystack.find(needle) != std::string::npos);
}

fs::path bridge_golden_dir() {
#ifdef SELF_SYNTH_GOLDEN_DIR
    return fs::path(SELF_SYNTH_GOLDEN_DIR) / "bridge";
#else
    return fs::path("tests/golden/bridge");
#endif
}

} // namespace

TEST_CASE("FromNative golden fixtures exist and carry expected type tags", "[bridge][contract]") {
    const auto dir = bridge_golden_dir();
    const std::vector<std::pair<std::string, std::string>> fixtures = {
        {"snapshot.json", "\"type\": \"snapshot\""},
        {"mixer.json", "\"type\": \"mixer\""},
        {"pack.json", "\"type\": \"pack\""},
        {"visual.json", "\"type\": \"visual\""},
        {"notice.json", "\"type\": \"notice\""},
        {"ingest.json", "\"type\": \"ingest\""},
        {"error.json", "\"type\": \"error\""},
    };

    for (const auto &[name, typeTag] : fixtures) {
        const auto path = dir / name;
        INFO(path.string());
        REQUIRE(fs::exists(path));
        const auto json = read_file(path);
        require_contains(json, typeTag);
    }
}

TEST_CASE("FromNative snapshot golden fixture has required fields", "[bridge][contract]") {
    const auto json = read_file(bridge_golden_dir() / "snapshot.json");
    for (const char *field : {"\"version\"", "\"sessionId\"", "\"seed\"", "\"state\"", "\"bar\"",
                              "\"bpm\"", "\"key\"", "\"progression\"", "\"upcomingOrdinal\"",
                              "\"taste\"", "\"profileEntries\"", "\"sessionIds\""}) {
        require_contains(json, field);
    }
}

TEST_CASE("FromNative mixer golden fixture has required fields", "[bridge][contract]") {
    const auto json = read_file(bridge_golden_dir() / "mixer.json");
    for (const char *field : {"\"tracks\"", "\"masterGain\"", "\"masterPeak\"", "\"masterRms\"",
                              "\"masterStrip\"", "\"engine\"", "\"fx\""}) {
        require_contains(json, field);
    }
}

TEST_CASE("FromNative pack golden fixture has required fields", "[bridge][contract]") {
    const auto json = read_file(bridge_golden_dir() / "pack.json");
    for (const char *field : {"\"id\"", "\"name\"", "\"version\"", "\"license\"",
                              "\"activePatchId\"", "\"patches\"", "\"libraries\""}) {
        require_contains(json, field);
    }
}

TEST_CASE("FromNative visual golden fixture has required fields", "[bridge][contract]") {
    const auto json = read_file(bridge_golden_dir() / "visual.json");
    for (const char *field : {"\"bands\"", "\"wave\"", "\"rms\"", "\"peak\"", "\"partPeaks\"",
                              "\"partRms\"", "\"frame\""}) {
        require_contains(json, field);
    }
}

TEST_CASE("FromNative notice/error/ingest golden fixtures have required fields", "[bridge][contract]") {
    const auto dir = bridge_golden_dir();
    require_contains(read_file(dir / "notice.json"), "\"message\"");
    require_contains(read_file(dir / "error.json"), "\"message\"");
    const auto ingest = read_file(dir / "ingest.json");
    require_contains(ingest, "\"id\"");
    require_contains(ingest, "\"status\"");
    require_contains(ingest, "\"detail\"");
}
