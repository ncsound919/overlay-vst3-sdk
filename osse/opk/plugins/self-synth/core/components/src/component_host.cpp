#include "selfsynth/components/component_host.hpp"

#include "selfsynth/components/wasm_runtime.hpp"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace selfsynth::components {
namespace {

/// Reads a payload into memory. Returns an empty string on success, otherwise a
/// message naming the path. Called off the audio thread only.
auto read_payload(const std::filesystem::path &path,
                  std::vector<std::uint8_t> &out) -> std::string {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        return "cannot open payload: " + path.string();
    }
    out.assign(std::istreambuf_iterator<char>{stream}, std::istreambuf_iterator<char>{});
    if (stream.bad()) {
        return "cannot read payload: " + path.string();
    }
    return {};
}

} // namespace

ComponentHost::ComponentHost(ComponentRegistry &registry, SandboxLimits limits)
    : registry_(&registry), sandbox_(limits) {}

auto ComponentHost::activate(std::string_view id, double sample_rate,
                             int max_frames) -> ActivationResult {
    if (registry_ == nullptr) {
        return ActivationResult{false, "no registry is attached"};
    }

    const auto *manifest = registry_->find(id);
    if (manifest == nullptr) {
        return ActivationResult{false, "component not installed: " + std::string{id}};
    }
    if (!manifest->capabilities.has(Capability::audio)) {
        return ActivationResult{false, "component " + std::string{id} +
                                           " does not declare the audio capability"};
    }

    const auto payload = registry_->payload_path(id);
    if (payload.empty()) {
        return ActivationResult{false, "component " + std::string{id} + " has no payload"};
    }

    std::vector<std::uint8_t> bytes;
    const auto read_error = read_payload(payload, bytes);
    if (!read_error.empty()) {
        return ActivationResult{false, read_error};
    }
    if (bytes.size() < 8U) {
        return ActivationResult{false, "payload is not a WebAssembly module"};
    }

    auto runtime = std::make_unique<WasmComponentRuntime>(std::move(bytes));
    if (!sandbox_.load(std::string{id}, std::move(runtime), *manifest, sample_rate, max_frames)) {
        return ActivationResult{false, "sandbox refused the module for " + std::string{id}};
    }
    return ActivationResult{true, {}};
}

auto ComponentHost::deactivate(std::string_view id) -> bool {
    return sandbox_.unload(id);
}

auto ComponentHost::process(std::string_view id, std::span<float> left,
                            std::span<float> right) -> SandboxStatus {
    return sandbox_.process(id, left, right);
}

auto ComponentHost::audio_chain() const -> std::vector<std::string> {
    if (registry_ == nullptr) {
        return {};
    }

    std::vector<std::string> chain;
    for (const auto &id : registry_->load_order()) {
        const auto *manifest = registry_->find(id);
        if (manifest != nullptr && manifest->capabilities.has(Capability::audio)) {
            chain.push_back(id);
        }
    }
    return chain;
}

} // namespace selfsynth::components
