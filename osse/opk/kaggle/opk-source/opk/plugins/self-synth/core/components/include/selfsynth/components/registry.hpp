#pragma once

#include "selfsynth/components/manifest.hpp"
#include "selfsynth/components/signature.hpp"

#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace selfsynth::components {

struct InstallPolicy {
    /// Marketplace components must be signed. First-party fixtures may opt out.
    bool require_signature{true};
    bool allow_downgrade{false};
};

struct InstallResult {
    bool ok{false};
    std::string error{};

    friend auto operator==(const InstallResult &, const InstallResult &) noexcept -> bool = default;
};

/// Versioned component store: install, update, rollback and uninstall with
/// dependency resolution (SELF-SYNTH §7). The registry holds metadata and the
/// payload path; loading code into the sandbox is `SandboxHost`'s job.
class ComponentRegistry {
  public:
    explicit ComponentRegistry(SignatureVerifier *verifier = nullptr);

    void set_verifier(SignatureVerifier *verifier) noexcept { verifier_ = verifier; }

    /// Installs or updates a component. Rejects unsigned packages when the
    /// policy requires signatures, unsatisfied dependencies, downgrades (unless
    /// allowed) and updates that would break an installed dependent.
    [[nodiscard]] auto install(const Manifest &manifest, std::filesystem::path payload,
                               const InstallPolicy &policy = {}) -> InstallResult;

    /// Removes a component. Refuses while an installed component depends on it
    /// unless `force` is set.
    [[nodiscard]] auto uninstall(std::string_view id, bool force = false) -> bool;

    /// Swaps the active version with the previous one. Returns false when there
    /// is no history for `id`.
    [[nodiscard]] auto rollback(std::string_view id) -> bool;

    [[nodiscard]] auto has(std::string_view id) const -> bool;
    [[nodiscard]] auto find(std::string_view id) const -> const Manifest *;
    [[nodiscard]] auto payload_path(std::string_view id) const -> std::filesystem::path;

    [[nodiscard]] auto list() const -> std::vector<Manifest>;

    /// Dependency-first load order. Empty when a dependency is missing or the
    /// graph contains a cycle; `dependency_error()` then explains why.
    [[nodiscard]] auto load_order() const -> std::vector<std::string>;

    [[nodiscard]] auto dependency_error() const -> const std::string & { return dependency_error_; }

  private:
    struct Record {
        Manifest manifest{};
        std::filesystem::path payload{};
    };

    [[nodiscard]] auto missing_dependency(const Manifest &candidate) const -> std::string;

    std::map<std::string, Record, std::less<>> installed_{};
    /// Previous versions per id, newest last, for rollback.
    std::map<std::string, std::vector<Record>, std::less<>> history_{};
    SignatureVerifier *verifier_{nullptr};
    mutable std::string dependency_error_{};
};

} // namespace selfsynth::components
