#include "selfsynth/components/component_host.hpp"
#include "selfsynth/components/manifest.hpp"
#include "selfsynth/components/registry.hpp"
#include "selfsynth/components/sandbox.hpp"
#include "selfsynth/components/sandbox_chain.hpp"
#include "selfsynth/components/signature.hpp"
#include "selfsynth/components/version.hpp"
#include "selfsynth/components/wasm_runtime.hpp"
#include "selfsynth/engine/engine.hpp"
#include "wasm_fixtures.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

using namespace selfsynth::components;

namespace {

auto manifest_for(std::string id, const char *version,
                  std::vector<Dependency> dependencies = {}) -> Manifest {
    Manifest manifest;
    manifest.id = std::move(id);
    manifest.name = "Test Component";
    manifest.version = *Version::parse(version);
    manifest.type = ComponentType::effect;
    manifest.engine = ">=0.1.0";
    manifest.license = "AGPL-3.0-or-later";
    manifest.cpu_budget_percent = 2.0;
    manifest.capabilities.grant(Capability::audio);
    manifest.dependencies = std::move(dependencies);
    return manifest;
}

auto temporary_directory() -> std::filesystem::path {
    const auto root = std::filesystem::temp_directory_path() / "selfsynth_components_test";
    std::error_code error;
    std::filesystem::remove_all(root, error);
    std::filesystem::create_directories(root, error);
    return root;
}

auto write_payload(const std::filesystem::path &directory,
                   const std::string &name) -> std::filesystem::path {
    const auto path = directory / name;
    std::ofstream out{path, std::ios::binary};
    out << "payload";
    return path;
}

auto hex_decode(std::string_view text) -> std::vector<std::uint8_t> {
    const auto value = [](char character) -> int {
        if (character >= '0' && character <= '9') {
            return character - '0';
        }
        if (character >= 'a' && character <= 'f') {
            return character - 'a' + 10;
        }
        if (character >= 'A' && character <= 'F') {
            return character - 'A' + 10;
        }
        return -1;
    };
    std::vector<std::uint8_t> out;
    out.reserve(text.size() / 2U);
    for (std::size_t index = 0; index + 1U < text.size(); index += 2U) {
        out.push_back(
            static_cast<std::uint8_t>((value(text[index]) << 4) | value(text[index + 1U])));
    }
    return out;
}

class PassthroughRuntime final : public IComponentRuntime {
  public:
    [[nodiscard]] auto prepare(double sample_rate, int max_frames) -> bool override {
        sample_rate_ = sample_rate;
        max_frames_ = max_frames;
        return true;
    }
    void process(std::span<float> left, std::span<float> right) noexcept override {
        ++blocks;
        for (std::size_t index = 0; index < left.size(); ++index) {
            left[index] += 0.25F;
            right[index] -= 0.25F;
        }
    }
    double sample_rate_{0.0};
    int max_frames_{0};
    int blocks{0};
};

class SlowRuntime final : public IComponentRuntime {
  public:
    [[nodiscard]] auto prepare(double, int) -> bool override { return true; }
    void process(std::span<float>, std::span<float>) noexcept override {
        std::this_thread::sleep_for(std::chrono::milliseconds{2});
    }
};

class ExplodingRuntime final : public IComponentRuntime {
  public:
    [[nodiscard]] auto prepare(double, int) -> bool override { return true; }
    void process(std::span<float> left, std::span<float> right) noexcept override {
        if (!left.empty()) {
            left[0] = std::numeric_limits<float>::quiet_NaN();
        }
        if (!right.empty()) {
            right[0] = 1000.0F;
        }
    }
};

} // namespace

TEST_CASE("Semantic versions parse, compare and reject junk", "[components][version]") {
    REQUIRE(*Version::parse("1.2.3") == Version{1, 2, 3});
    REQUIRE(*Version::parse("1.2") == Version{1, 2, 0});
    REQUIRE(*Version::parse("1") == Version{1, 0, 0});
    REQUIRE_FALSE(Version::parse("1.2.3-beta").has_value());
    REQUIRE_FALSE(Version::parse("1..2").has_value());
    REQUIRE_FALSE(Version::parse("").has_value());
    REQUIRE_FALSE(Version::parse("1.2.3.4").has_value());

    REQUIRE(Version{1, 9, 0}.compare(Version{2, 0, 0}) < 0);
    REQUIRE(Version{1, 2, 3}.compare(Version{1, 2, 3}) == 0);
    REQUIRE(Version{2, 0, 0}.compare(Version{1, 9, 9}) > 0);
    REQUIRE(Version{1, 2, 3}.to_string() == "1.2.3");
}

TEST_CASE("Version ranges honour caret, tilde and comparator syntax", "[components][version]") {
    const auto caret = *VersionRange::parse("^1.2.3");
    REQUIRE(caret.contains(Version{1, 2, 3}));
    REQUIRE(caret.contains(Version{1, 9, 9}));
    REQUIRE_FALSE(caret.contains(Version{2, 0, 0}));
    REQUIRE(caret.contains(Version{1, 2, 4}));

    const auto zero_caret = *VersionRange::parse("^0.2.3");
    REQUIRE(zero_caret.contains(Version{0, 2, 9}));
    REQUIRE_FALSE(zero_caret.contains(Version{0, 3, 0}));

    const auto tilde = *VersionRange::parse("~1.2");
    REQUIRE(tilde.contains(Version{1, 2, 9}));
    REQUIRE_FALSE(tilde.contains(Version{1, 3, 0}));

    const auto bounded = *VersionRange::parse(">=1.0.0 <2.0.0");
    REQUIRE(bounded.contains(Version{1, 5, 0}));
    REQUIRE_FALSE(bounded.contains(Version{2, 0, 0}));

    REQUIRE(VersionRange::parse("*")->contains(Version{9, 9, 9}));
    REQUIRE_FALSE(VersionRange::parse("not-a-range").has_value());
}

TEST_CASE("Manifest JSON round-trips and validates", "[components][manifest]") {
    auto manifest = manifest_for("com.example.tape", "1.2.0");
    manifest.name = "Tape Saturator";
    manifest.type = ComponentType::effect;
    manifest.dataset_provenance = "first-party DSP";
    manifest.parameters.push_back(ParameterSpec{"drive", "Drive", 0.0, 1.0, 0.5});
    manifest.dependencies.push_back(Dependency{"com.example.core", "^1.0.0"});
    manifest.capabilities.grant(Capability::ui);

    const auto json = manifest_to_json(manifest);
    const auto parsed = parse_manifest(json);
    REQUIRE(parsed.ok());
    REQUIRE(*parsed.manifest == manifest);
    REQUIRE(parsed.manifest->capabilities.has(Capability::audio));
    REQUIRE(parsed.manifest->capabilities.has(Capability::ui));
    REQUIRE_FALSE(parsed.manifest->capabilities.has(Capability::analysis));

    const auto canonical = canonical_manifest_bytes(manifest);
    REQUIRE(canonical.find("signature") == std::string::npos);
    REQUIRE(canonical == manifest_to_json(manifest, false));
}

TEST_CASE("Malformed manifests are rejected with a field error", "[components][manifest]") {
    const auto base = manifest_to_json(manifest_for("com.example.tape", "1.2.0"));

    const auto with = [&base](const std::string &from, const std::string &to) {
        auto copy = base;
        const auto position = copy.find(from);
        REQUIRE(position != std::string::npos);
        copy.replace(position, from.size(), to);
        return copy;
    };

    const auto network = with("\"audio\"", "\"network\"");
    const auto network_parsed = parse_manifest(network);
    REQUIRE_FALSE(network_parsed.ok());
    REQUIRE(network_parsed.errors.front().field == "capabilities");

    const auto bad_id = parse_manifest(manifest_to_json(manifest_for("Bad Id!", "1.2.0")));
    REQUIRE_FALSE(bad_id.ok());

    auto no_provenance = manifest_for("com.example.weights", "1.0.0");
    no_provenance.type = ComponentType::model;
    const auto model_parsed = parse_manifest(manifest_to_json(no_provenance));
    REQUIRE_FALSE(model_parsed.ok());

    auto greedy = manifest_for("com.example.greedy", "1.0.0");
    greedy.cpu_budget_percent = 80.0;
    REQUIRE_FALSE(parse_manifest(manifest_to_json(greedy)).ok());

    REQUIRE_FALSE(parse_manifest("{}").ok());
    REQUIRE_FALSE(parse_manifest("not json").ok());

    const auto unknown = with("\"format\"", "\"unexpected\": 1, \"format\"");
    const auto unknown_parsed = parse_manifest(unknown);
    REQUIRE_FALSE(unknown_parsed.ok());
    REQUIRE(unknown_parsed.errors.front().message == "unknown field");
}

TEST_CASE("Ed25519 matches the RFC 8032 test vector", "[components][signature]") {
    const auto seed_bytes =
        hex_decode("9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60");
    std::array<std::uint8_t, 32> seed{};
    std::copy(seed_bytes.begin(), seed_bytes.end(), seed.begin());

    const auto public_key = ed25519_public_key(seed);
    const auto expected_public =
        hex_decode("d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a");
    REQUIRE(std::equal(expected_public.begin(), expected_public.end(), public_key.begin()));

    const std::array<std::uint8_t, 0> empty{};
    const auto signature = ed25519_sign(std::span<const std::uint8_t>{empty}, seed);
    const auto expected_signature =
        hex_decode("e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e06522490155"
                   "5fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b");
    REQUIRE(std::equal(expected_signature.begin(), expected_signature.end(), signature.begin()));
}

TEST_CASE("Signed manifests verify only with the trusted key", "[components][signature]") {
    std::array<std::uint8_t, 32> seed{};
    for (std::size_t index = 0; index < seed.size(); ++index) {
        seed[index] = static_cast<std::uint8_t>(index * 7U + 1U);
    }

    auto manifest = manifest_for("com.example.signed", "1.0.0");
    sign_manifest(manifest, seed, "selfsynth-test-key");
    REQUIRE(manifest.signature.bytes.size() == 64U);

    SignatureVerifier verifier;
    verifier.add_trusted_key(PublicKey{"selfsynth-test-key", ed25519_public_key(seed)});
    REQUIRE(verifier.verify(manifest));

    auto tampered = manifest;
    tampered.name = "Tampered";
    REQUIRE_FALSE(verifier.verify(tampered));

    auto unknown_key = manifest;
    unknown_key.signature.key_id = "someone-else";
    REQUIRE_FALSE(verifier.verify(unknown_key));

    auto empty_signature = manifest;
    empty_signature.signature.bytes.clear();
    REQUIRE_FALSE(verifier.verify(empty_signature));

    REQUIRE_FALSE(base64_decode("not base64!").has_value());
    REQUIRE(base64_decode(base64_encode(manifest.signature.bytes)) == manifest.signature.bytes);
}

TEST_CASE("Registry resolves dependencies and load order", "[components][registry]") {
    const auto directory = temporary_directory();
    SignatureVerifier verifier;
    ComponentRegistry registry{&verifier};
    const InstallPolicy unsigned_policy{false, false};

    const auto core = manifest_for("com.example.core", "1.0.0");
    const auto tape = manifest_for("com.example.tape", "1.0.0", {{"com.example.core", "^1.0.0"}});

    REQUIRE(registry.install(core, write_payload(directory, "core.bin"), unsigned_policy).ok);
    REQUIRE(registry.install(tape, write_payload(directory, "tape.bin"), unsigned_policy).ok);
    REQUIRE(registry.has("com.example.tape"));
    REQUIRE(registry.find("com.example.tape")->version == Version{1, 0, 0});

    const auto order = registry.load_order();
    REQUIRE(order.size() == 2U);
    REQUIRE(order.front() == "com.example.core");
    REQUIRE(order.back() == "com.example.tape");

    REQUIRE_FALSE(registry.uninstall("com.example.core"));
    REQUIRE(registry.uninstall("com.example.core", true));
    REQUIRE_FALSE(registry.has("com.example.core"));
    REQUIRE(registry.load_order().empty());
    REQUIRE_FALSE(registry.dependency_error().empty());
}

TEST_CASE("Registry rejects missing, conflicting and cyclic dependencies",
          "[components][registry]") {
    const auto directory = temporary_directory();
    SignatureVerifier verifier;
    ComponentRegistry registry{&verifier};
    const InstallPolicy policy{false, false};

    const auto orphan = manifest_for("com.example.orphan", "1.0.0", {{"com.example.absent", "*"}});
    const auto orphan_result =
        registry.install(orphan, write_payload(directory, "orphan.bin"), policy);
    REQUIRE_FALSE(orphan_result.ok);
    REQUIRE(orphan_result.error.find("missing dependency") != std::string::npos);

    REQUIRE(registry
                .install(manifest_for("com.example.lib", "2.0.0"),
                         write_payload(directory, "lib.bin"), policy)
                .ok);
    const auto needs_one =
        manifest_for("com.example.needs1", "1.0.0", {{"com.example.lib", "^1.0.0"}});
    REQUIRE_FALSE(registry.install(needs_one, write_payload(directory, "needs1.bin"), policy).ok);

    // Cycle: A exists first, B depends on A, then updating A to depend on B
    // must be refused and leave A untouched.
    const auto a = manifest_for("com.example.a", "1.0.0");
    REQUIRE(registry.install(a, write_payload(directory, "a.bin"), policy).ok);
    const auto b = manifest_for("com.example.b", "1.0.0", {{"com.example.a", "^1.0.0"}});
    REQUIRE(registry.install(b, write_payload(directory, "b.bin"), policy).ok);

    auto cyclic_a = manifest_for("com.example.a", "2.0.0", {{"com.example.b", "^1.0.0"}});
    const auto cycle_result =
        registry.install(cyclic_a, write_payload(directory, "a2.bin"), policy);
    REQUIRE_FALSE(cycle_result.ok);
    REQUIRE(registry.find("com.example.a")->version == Version{1, 0, 0});
    REQUIRE(registry.load_order().size() == 3U);
}

TEST_CASE("Registry rollback restores the previous version", "[components][registry]") {
    const auto directory = temporary_directory();
    ComponentRegistry registry{nullptr};
    const InstallPolicy policy{false, false};

    REQUIRE(registry
                .install(manifest_for("com.example.roller", "1.0.0"),
                         write_payload(directory, "v1.bin"), policy)
                .ok);
    REQUIRE(registry
                .install(manifest_for("com.example.roller", "1.1.0"),
                         write_payload(directory, "v2.bin"), policy)
                .ok);
    REQUIRE(registry.find("com.example.roller")->version == Version{1, 1, 0});

    REQUIRE(registry.rollback("com.example.roller"));
    REQUIRE(registry.find("com.example.roller")->version == Version{1, 0, 0});
    REQUIRE(registry.rollback("com.example.roller"));
    REQUIRE(registry.find("com.example.roller")->version == Version{1, 1, 0});
    REQUIRE_FALSE(registry.rollback("com.example.absent"));
}

TEST_CASE("Registry refuses downgrades and signature failures", "[components][registry]") {
    const auto directory = temporary_directory();
    std::array<std::uint8_t, 32> seed{};
    for (std::size_t index = 0; index < seed.size(); ++index) {
        seed[index] = static_cast<std::uint8_t>(101U + index);
    }

    SignatureVerifier verifier;
    verifier.add_trusted_key(PublicKey{"key-1", ed25519_public_key(seed)});
    ComponentRegistry registry{&verifier};

    auto signed_v1 = manifest_for("com.example.signed", "1.0.0");
    sign_manifest(signed_v1, seed, "key-1");
    REQUIRE(registry.install(signed_v1, write_payload(directory, "signed1.bin"), {}).ok);

    auto unsigned_v2 = manifest_for("com.example.signed", "1.1.0");
    const auto unsigned_result =
        registry.install(unsigned_v2, write_payload(directory, "signed2.bin"), {});
    REQUIRE_FALSE(unsigned_result.ok);
    REQUIRE(unsigned_result.error.find("signature") != std::string::npos);

    auto signed_v2 = manifest_for("com.example.signed", "1.1.0");
    sign_manifest(signed_v2, seed, "key-1");
    REQUIRE(registry.install(signed_v2, write_payload(directory, "signed2.bin"), {}).ok);

    auto signed_v0 = manifest_for("com.example.signed", "0.9.0");
    sign_manifest(signed_v0, seed, "key-1");
    REQUIRE_FALSE(registry.install(signed_v0, write_payload(directory, "signed0.bin"), {}).ok);
    REQUIRE(
        registry
            .install(signed_v0, write_payload(directory, "signed0.bin"), InstallPolicy{true, true})
            .ok);
    REQUIRE(registry.find("com.example.signed")->version == Version{0, 9, 0});
}

TEST_CASE("An update that breaks a dependent is refused", "[components][registry]") {
    const auto directory = temporary_directory();
    ComponentRegistry registry{nullptr};
    const InstallPolicy policy{false, false};

    REQUIRE(registry
                .install(manifest_for("com.example.lib", "1.0.0"),
                         write_payload(directory, "lib1.bin"), policy)
                .ok);
    const auto app = manifest_for("com.example.app", "1.0.0", {{"com.example.lib", "=1.0.0"}});
    REQUIRE(registry.install(app, write_payload(directory, "app.bin"), policy).ok);

    REQUIRE_FALSE(registry
                      .install(manifest_for("com.example.lib", "1.1.0"),
                               write_payload(directory, "lib2.bin"), policy)
                      .ok);
    REQUIRE(registry.find("com.example.lib")->version == Version{1, 0, 0});
}

TEST_CASE("Sandbox runs a component within budget and copies its output", "[components][sandbox]") {
    SandboxHost host{SandboxLimits{2.0, 3, 512}};
    auto runtime = std::make_unique<PassthroughRuntime>();
    auto *observer = runtime.get();
    auto manifest = manifest_for("com.example.passthrough", "1.0.0");
    manifest.cpu_budget_percent = 25.0;

    REQUIRE(host.load("com.example.passthrough", std::move(runtime), manifest, selfsynth::engine::default_sample_rate, 512));
    REQUIRE(host.is_active("com.example.passthrough"));
    REQUIRE(host.active_count() == 1U);
    REQUIRE(host.capabilities("com.example.passthrough").has(Capability::audio));
    REQUIRE_FALSE(host.capabilities("com.example.passthrough").has(Capability::ui));

    std::vector<float> left(256, 0.5F);
    std::vector<float> right(256, -0.5F);
    REQUIRE(host.process("com.example.passthrough", left, right) == SandboxStatus::ok);
    REQUIRE(left.front() == Catch::Approx(0.75F));
    REQUIRE(right.front() == Catch::Approx(-0.75F));
    REQUIRE(observer->blocks == 1);
    REQUIRE(host.stats("com.example.passthrough")->blocks == 1);

    REQUIRE(host.unload("com.example.passthrough"));
    REQUIRE(host.active_count() == 0U);
    REQUIRE(host.process("com.example.passthrough", left, right) == SandboxStatus::not_found);
}

TEST_CASE("Sandbox terminates an over-budget component without touching audio",
          "[components][sandbox][safety]") {
    SandboxHost host{SandboxLimits{2.0, 2, 512}};
    auto manifest = manifest_for("com.example.slow", "1.0.0");
    manifest.cpu_budget_percent = 0.1;

    REQUIRE(host.load("com.example.slow", std::make_unique<SlowRuntime>(), manifest, selfsynth::engine::default_sample_rate, 512));

    std::vector<float> left(256, 0.25F);
    std::vector<float> right(256, 0.25F);
    std::vector<float> original = left;

    auto status = SandboxStatus::ok;
    for (int attempt = 0; attempt < 4; ++attempt) {
        status = host.process("com.example.slow", left, right);
    }

    REQUIRE(status == SandboxStatus::terminated);
    REQUIRE(left == original);
    REQUIRE_FALSE(host.is_active("com.example.slow"));
    REQUIRE(host.active_count() == 0U);
    REQUIRE(host.stats("com.example.slow")->overruns >= 3);
    REQUIRE(host.stats("com.example.slow")->terminated);
    REQUIRE(host.process("com.example.slow", left, right) == SandboxStatus::terminated);
}

TEST_CASE("WASM component halves both channels through the sandbox",
          "[components][sandbox][wasm]") {
    SandboxHost host{SandboxLimits{2.0, 3, 512}};
    auto manifest = manifest_for("com.example.wasm-gain", "1.0.0");
    manifest.cpu_budget_percent = 25.0;

    auto runtime = std::make_unique<WasmComponentRuntime>(hex_decode(test::wasm_gain_hex));
    REQUIRE(host.load("com.example.wasm-gain", std::move(runtime), manifest, selfsynth::engine::default_sample_rate, 512));
    REQUIRE(host.is_active("com.example.wasm-gain"));

    std::vector<float> left(256, 0.5F);
    std::vector<float> right(256, -0.5F);
    REQUIRE(host.process("com.example.wasm-gain", left, right) == SandboxStatus::ok);
    REQUIRE(left.front() == Catch::Approx(0.25F));
    REQUIRE(left.back() == Catch::Approx(0.25F));
    REQUIRE(right.front() == Catch::Approx(-0.25F));
    REQUIRE(host.stats("com.example.wasm-gain")->blocks == 1);
}

TEST_CASE("WASM sandbox rejects modules with imports", "[components][sandbox][wasm][safety]") {
    WasmComponentRuntime runtime{hex_decode(test::wasm_imports_hex)};
    REQUIRE_FALSE(runtime.prepare(selfsynth::engine::default_sample_rate, 512));
    REQUIRE_FALSE(runtime.valid());
}

TEST_CASE("WASM sandbox rejects modules without a process export",
          "[components][sandbox][wasm][safety]") {
    WasmComponentRuntime runtime{hex_decode(test::wasm_no_process_hex)};
    REQUIRE_FALSE(runtime.prepare(selfsynth::engine::default_sample_rate, 512));
    REQUIRE_FALSE(runtime.valid());
}

TEST_CASE("WASM sandbox rejects junk bytes", "[components][sandbox][wasm][safety]") {
    WasmComponentRuntime runtime{hex_decode("0061736ddeadbeef")};
    REQUIRE_FALSE(runtime.prepare(selfsynth::engine::default_sample_rate, 512));
    REQUIRE_FALSE(runtime.valid());
}

TEST_CASE("WASM sandbox degrades a trapping component to passthrough",
          "[components][sandbox][wasm][safety]") {
    SandboxHost host;
    auto manifest = manifest_for("com.example.wasm-trap", "1.0.0");
    manifest.cpu_budget_percent = 25.0;

    REQUIRE(host.load("com.example.wasm-trap",
                      std::make_unique<WasmComponentRuntime>(hex_decode(test::wasm_trap_hex)),
                      manifest, selfsynth::engine::default_sample_rate, 512));

    std::vector<float> left(128, 0.5F);
    std::vector<float> right(128, 0.25F);
    // The first call pays one-time interpreter warm-up, so under machine load
    // the host may bill it as over budget; either way the block is discarded
    // and the audio is untouched. The retired instance is then pure passthrough.
    const auto first = host.process("com.example.wasm-trap", left, right);
    REQUIRE((first == SandboxStatus::ok || first == SandboxStatus::over_budget));
    REQUIRE(left.front() == Catch::Approx(0.5F));
    REQUIRE(right.front() == Catch::Approx(0.25F));
    REQUIRE(host.process("com.example.wasm-trap", left, right) == SandboxStatus::ok);
    REQUIRE(left.front() == Catch::Approx(0.5F));
    REQUIRE(right.front() == Catch::Approx(0.25F));
}

TEST_CASE("Sandbox rejects non-finite or unbounded component output",
          "[components][sandbox][safety]") {
    SandboxHost host;
    auto manifest = manifest_for("com.example.exploding", "1.0.0");
    manifest.cpu_budget_percent = 25.0;

    REQUIRE(host.load("com.example.exploding", std::make_unique<ExplodingRuntime>(), manifest,
                      48000.0, 256));

    std::vector<float> left(128, 0.5F);
    std::vector<float> right(128, 0.5F);
    const auto original = left;

    REQUIRE(host.process("com.example.exploding", left, right) == SandboxStatus::invalid_output);
    REQUIRE(left == original);
    REQUIRE(host.stats("com.example.exploding")->invalid_output);
    REQUIRE(host.stats("com.example.exploding")->terminated);
    REQUIRE_FALSE(host.is_active("com.example.exploding"));
}

namespace {

/// Overruns on the blocks its script flags, finishes instantly on the rest.
class ScriptedRuntime final : public IComponentRuntime {
  public:
    explicit ScriptedRuntime(std::vector<bool> slow) : slow_(std::move(slow)) {}

    auto prepare(double, int) -> bool override { return true; }

    void process(std::span<float>, std::span<float>) noexcept override {
        const auto index = calls_++;
        if (index < slow_.size() && slow_[index]) {
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }
    }

  private:
    std::vector<bool> slow_{};
    std::size_t calls_{0};
};

} // namespace

TEST_CASE("Sandbox counts only consecutive overruns toward termination", "[components][sandbox]") {
    // 1024 frames at 48 kHz is 21.3 ms, so 25 % allows 5.3 ms per block: the
    // scripted 15 ms blocks overrun and a no-op block is comfortably inside.
    SandboxHost host{SandboxLimits{2.0, 3, 1024}};
    auto manifest = manifest_for("com.example.bursty", "1.0.0");
    manifest.cpu_budget_percent = 25.0;

    const std::vector<bool> script{true, true, true, false, true, true, true, true};
    REQUIRE(host.load("com.example.bursty", std::make_unique<ScriptedRuntime>(script), manifest,
                      48000.0, 1024));

    std::vector<float> left(1024, 0.5F);
    std::vector<float> right(1024, 0.5F);

    for (int attempt = 0; attempt < 3; ++attempt) {
        REQUIRE(host.process("com.example.bursty", left, right) == SandboxStatus::over_budget);
    }
    REQUIRE(host.stats("com.example.bursty")->overruns == 3);
    REQUIRE(host.is_active("com.example.bursty"));

    // One block inside budget clears the streak: the three overruns that
    // follow are consecutive again, not a lifetime total.
    REQUIRE(host.process("com.example.bursty", left, right) == SandboxStatus::ok);
    REQUIRE(host.stats("com.example.bursty")->overruns == 0);

    for (int attempt = 0; attempt < 3; ++attempt) {
        REQUIRE(host.process("com.example.bursty", left, right) == SandboxStatus::over_budget);
    }
    REQUIRE(host.is_active("com.example.bursty"));

    REQUIRE(host.process("com.example.bursty", left, right) == SandboxStatus::terminated);
    REQUIRE_FALSE(host.is_active("com.example.bursty"));
}

TEST_CASE("ComponentHost runs an installed WASM component end to end", "[components][host][wasm]") {
    const auto directory = temporary_directory();
    SignatureVerifier verifier;
    ComponentRegistry registry{&verifier};
    const InstallPolicy policy{false, false};

    auto manifest = manifest_for("com.example.hosted", "1.0.0");
    manifest.cpu_budget_percent = 25.0;

    const auto payload = directory / "hosted.wasm";
    {
        const auto bytes = hex_decode(test::wasm_gain_hex);
        std::ofstream out{payload, std::ios::binary};
        out.write(reinterpret_cast<const char *>(bytes.data()),
                  static_cast<std::streamsize>(bytes.size()));
    }
    REQUIRE(registry.install(manifest, payload, policy).ok);

    ComponentHost host{registry};
    REQUIRE(host.audio_chain() == std::vector<std::string>{"com.example.hosted"});

    const auto activated = host.activate("com.example.hosted", 48000.0, 512);
    REQUIRE(activated.ok);
    REQUIRE(activated.error.empty());
    REQUIRE(host.sandbox().is_active("com.example.hosted"));

    std::vector<float> left(256, 0.5F);
    std::vector<float> right(256, -0.5F);
    REQUIRE(host.process("com.example.hosted", left, right) == SandboxStatus::ok);
    REQUIRE(left.front() == Catch::Approx(0.25F));
    REQUIRE(right.front() == Catch::Approx(-0.25F));

    REQUIRE(host.deactivate("com.example.hosted"));
    REQUIRE(host.process("com.example.hosted", left, right) == SandboxStatus::not_found);
}

TEST_CASE("ComponentHost refuses components it cannot run", "[components][host][safety]") {
    const auto directory = temporary_directory();
    SignatureVerifier verifier;
    ComponentRegistry registry{&verifier};
    const InstallPolicy policy{false, false};

    auto ui_only = manifest_for("com.example.noaudio", "1.0.0");
    ui_only.capabilities = CapabilitySet{};
    ui_only.capabilities.grant(Capability::ui);
    REQUIRE(registry.install(ui_only, write_payload(directory, "noaudio.bin"), policy).ok);

    auto junk = manifest_for("com.example.junk", "1.0.0");
    REQUIRE(registry.install(junk, write_payload(directory, "junk.bin"), policy).ok);

    ComponentHost host{registry};

    const auto missing = host.activate("com.example.missing", 48000.0, 512);
    REQUIRE_FALSE(missing.ok);
    REQUIRE_FALSE(missing.error.empty());

    const auto no_audio = host.activate("com.example.noaudio", 48000.0, 512);
    REQUIRE_FALSE(no_audio.ok);
    REQUIRE_FALSE(no_audio.error.empty());

    const auto not_wasm = host.activate("com.example.junk", 48000.0, 512);
    REQUIRE_FALSE(not_wasm.ok);
    REQUIRE_FALSE(not_wasm.error.empty());

    REQUIRE(host.audio_chain() == std::vector<std::string>{"com.example.junk"});
}

TEST_CASE("WASM component block cost stays inside the audio budget", "[components][wasm][perf]") {
    // Measure the interpreter itself, not the host's wall-clock budget: under a
    // loaded machine a single block can legitimately be billed as over budget,
    // which would make a budget-based assertion flaky rather than informative.
    WasmComponentRuntime runtime{hex_decode(test::wasm_gain_hex)};
    REQUIRE(runtime.prepare(selfsynth::engine::default_sample_rate, 512));

    std::vector<float> left(256, 0.25F);
    std::vector<float> right(256, 0.25F);

    // First block pays the one-time per-thread interpreter setup.
    runtime.process(left, right);

    constexpr int blocks = 400;
    const auto start = std::chrono::steady_clock::now();
    for (int block = 0; block < blocks; ++block) {
        // The module halves in place, so reset the signal each block.
        std::fill(left.begin(), left.end(), 0.25F);
        std::fill(right.begin(), right.end(), 0.25F);
        runtime.process(left, right);
    }
    const auto elapsed =
        std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count();

    const auto per_block_us = elapsed / static_cast<double>(blocks);
    WARN("WASM gain component: " << per_block_us << " us per 256-frame block");
    // 256 frames at 48 kHz is 5.33 ms of audio, so the block budget is measured
    // against that. Debug carries the interpreter's uninlined VM loop and is not
    // the shipping configuration; Release asserts the real ceiling.
#ifdef NDEBUG
    REQUIRE(per_block_us < 1000.0);
#endif
    REQUIRE(left.front() == Catch::Approx(0.125F));
}

TEST_CASE("Sandbox chain halves the engine's rendered mix through WASM",
          "[components][host][wasm][engine]") {
    const auto directory = temporary_directory();
    SignatureVerifier verifier;
    ComponentRegistry registry{&verifier};
    const InstallPolicy policy{false, false};

    auto manifest = manifest_for("com.example.engine-gain", "1.0.0");
    manifest.cpu_budget_percent = 25.0;

    const auto payload = directory / "engine_gain.wasm";
    {
        const auto bytes = hex_decode(test::wasm_gain_hex);
        std::ofstream out{payload, std::ios::binary};
        out.write(reinterpret_cast<const char *>(bytes.data()),
                  static_cast<std::streamsize>(bytes.size()));
    }
    REQUIRE(registry.install(manifest, payload, policy).ok);

    ComponentHost components{registry};
    REQUIRE(components.activate("com.example.engine-gain", 48000.0, 512).ok);

    const selfsynth::engine::EngineConfig config{48000.0, 8, 909};
    selfsynth::engine::Engine plain{config};
    selfsynth::engine::Engine wrapped{config};
    plain.note_on(60, 0.9F);
    wrapped.note_on(60, 0.9F);

    std::vector<float> scratch_left(128, 0.0F);
    std::vector<float> scratch_right(128, 0.0F);
    for (int block = 0; block < 6; ++block) {
        plain.render(scratch_left.data(), scratch_right.data(), 128);
        wrapped.render(scratch_left.data(), scratch_right.data(), 128);
    }

    std::vector<float> reference_left(128, 0.0F);
    std::vector<float> reference_right(128, 0.0F);
    plain.render(reference_left.data(), reference_right.data(), 128);

    SandboxChain chain{components};
    chain.set_chain({"com.example.engine-gain"});
    REQUIRE(chain.chain() == std::vector<std::string>{"com.example.engine-gain"});
    wrapped.set_audio_chain(&chain);

    std::vector<float> chained_left(128, 0.0F);
    std::vector<float> chained_right(128, 0.0F);
    wrapped.render(chained_left.data(), chained_right.data(), 128);

    float loudest = 0.0F;
    for (const auto sample : reference_left) {
        if (std::abs(sample) > loudest) {
            loudest = std::abs(sample);
        }
    }
    REQUIRE(loudest > 1.0e-4F);

    for (std::size_t frame = 0; frame < reference_left.size(); ++frame) {
        REQUIRE(chained_left[frame] == Catch::Approx(0.5F * reference_left[frame]));
        REQUIRE(chained_right[frame] == Catch::Approx(0.5F * reference_right[frame]));
    }
}

TEST_CASE("A trapping component in the chain leaves the mix bit-identical",
          "[components][host][wasm][engine][safety]") {
    const auto directory = temporary_directory();
    SignatureVerifier verifier;
    ComponentRegistry registry{&verifier};
    const InstallPolicy policy{false, false};

    auto manifest = manifest_for("com.example.engine-trap", "1.0.0");
    manifest.cpu_budget_percent = 25.0;

    const auto payload = directory / "engine_trap.wasm";
    {
        const auto bytes = hex_decode(test::wasm_trap_hex);
        std::ofstream out{payload, std::ios::binary};
        out.write(reinterpret_cast<const char *>(bytes.data()),
                  static_cast<std::streamsize>(bytes.size()));
    }
    REQUIRE(registry.install(manifest, payload, policy).ok);

    ComponentHost components{registry};
    REQUIRE(components.activate("com.example.engine-trap", 48000.0, 512).ok);

    const selfsynth::engine::EngineConfig config{48000.0, 8, 31337};
    selfsynth::engine::Engine plain{config};
    selfsynth::engine::Engine wrapped{config};
    plain.note_on(57, 0.9F);
    wrapped.note_on(57, 0.9F);

    std::vector<float> scratch_left(128, 0.0F);
    std::vector<float> scratch_right(128, 0.0F);
    for (int block = 0; block < 4; ++block) {
        plain.render(scratch_left.data(), scratch_right.data(), 128);
        wrapped.render(scratch_left.data(), scratch_right.data(), 128);
    }

    std::vector<float> reference_left(128, 0.0F);
    std::vector<float> reference_right(128, 0.0F);
    plain.render(reference_left.data(), reference_right.data(), 128);

    SandboxChain chain{components};
    chain.set_chain({"com.example.engine-trap"});
    wrapped.set_audio_chain(&chain);

    std::vector<float> chained_left(128, 0.0F);
    std::vector<float> chained_right(128, 0.0F);
    wrapped.render(chained_left.data(), chained_right.data(), 128);

    // The module traps on every call; the sandbox degrades it to passthrough,
    // so not one sample differs from the engine that never had a chain.
    REQUIRE(chained_left == reference_left);
    REQUIRE(chained_right == reference_right);
}
