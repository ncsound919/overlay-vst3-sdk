#pragma once

#include "selfsynth/components/version.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace selfsynth::components {

/// The component kinds from SELF-SYNTH §7.
enum class ComponentType : std::uint8_t {
    voice = 0,
    effect,
    analyzer,
    ruleset,
    model,
    preset,
    skin,
};

inline constexpr std::uint8_t component_type_count = 7;

[[nodiscard]] auto parse_component_type(std::string_view text) -> std::optional<ComponentType>;
[[nodiscard]] auto component_type_name(ComponentType type) -> std::string_view;

/// Capabilities a sandboxed component may receive. File and network access are
/// not part of the enum at all: a manifest that asks for them is rejected.
enum class Capability : std::uint32_t {
    audio = 1U << 0U,
    ui = 1U << 1U,
    analysis = 1U << 2U,
    parameters = 1U << 3U,
};

inline constexpr std::uint32_t all_capabilities = (1U << 4U) - 1U;

struct CapabilitySet {
    std::uint32_t mask{0};

    [[nodiscard]] auto has(Capability capability) const noexcept -> bool {
        return (mask & static_cast<std::uint32_t>(capability)) != 0U;
    }
    void grant(Capability capability) noexcept { mask |= static_cast<std::uint32_t>(capability); }

    friend auto operator==(const CapabilitySet &, const CapabilitySet &) noexcept -> bool = default;
};

[[nodiscard]] auto parse_capability(std::string_view text) -> std::optional<Capability>;
[[nodiscard]] auto capability_name(Capability capability) -> std::string_view;

/// A user-facing parameter a component exposes. The host clamps to this range.
struct ParameterSpec {
    std::string id{};
    std::string label{};
    double minimum{0.0};
    double maximum{1.0};
    double default_value{0.0};

    friend auto operator==(const ParameterSpec &, const ParameterSpec &) noexcept -> bool = default;
};

/// A dependency on another component and the versions that satisfy it.
struct Dependency {
    std::string id{};
    std::string range{"*"};

    friend auto operator==(const Dependency &, const Dependency &) noexcept -> bool = default;
};

/// Detached signature over the canonical manifest bytes.
struct Signature {
    std::string key_id{};
    std::vector<std::uint8_t> bytes{};

    [[nodiscard]] auto empty() const noexcept -> bool { return key_id.empty() || bytes.empty(); }

    friend auto operator==(const Signature &, const Signature &) noexcept -> bool = default;
};

/// The component contract (SELF-SYNTH §7). Values are validated on parse; a
/// manifest that cannot be honoured is rejected instead of partially loaded.
struct Manifest {
    int format{1};
    std::string id{};
    std::string name{};
    Version version{};
    ComponentType type{ComponentType::effect};
    /// Engine versions this component supports, e.g. ">=0.1.0 <1.0.0".
    std::string engine{">=0.1.0"};
    std::string license{"AGPL-3.0-or-later"};
    /// Required for model/preset components: where the data came from.
    std::string dataset_provenance{};
    /// Share of one audio block the component may use, 0..25 %.
    double cpu_budget_percent{2.0};
    int latency_frames{0};
    CapabilitySet capabilities{};
    std::vector<ParameterSpec> parameters{};
    std::vector<Dependency> dependencies{};
    Signature signature{};

    friend auto operator==(const Manifest &, const Manifest &) noexcept -> bool = default;
};

struct ManifestError {
    std::string field{};
    std::string message{};

    friend auto operator==(const ManifestError &, const ManifestError &) noexcept -> bool = default;
};

struct ManifestParseResult {
    std::optional<Manifest> manifest{};
    std::vector<ManifestError> errors{};

    [[nodiscard]] auto ok() const noexcept -> bool { return manifest.has_value(); }
};

/// Parses and validates a manifest. Unknown top-level keys, unknown component
/// types, unavailable capabilities and malformed versions are all errors.
[[nodiscard]] auto parse_manifest(std::string_view json) -> ManifestParseResult;

/// Serialises a manifest. `include_signature` false gives the bytes that are
/// signed.
[[nodiscard]] auto manifest_to_json(const Manifest &manifest,
                                    bool include_signature = true) -> std::string;

/// Deterministic bytes covered by the signature: sorted keys, no signature.
[[nodiscard]] auto canonical_manifest_bytes(const Manifest &manifest) -> std::string;

/// Contract validation independent of parsing.
[[nodiscard]] auto validate_manifest(const Manifest &manifest) -> std::vector<ManifestError>;

} // namespace selfsynth::components
