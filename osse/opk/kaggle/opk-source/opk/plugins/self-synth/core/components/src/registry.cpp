#include "selfsynth/components/registry.hpp"

#include <algorithm>
#include <functional>
#include <set>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace selfsynth::components {

ComponentRegistry::ComponentRegistry(SignatureVerifier *verifier) : verifier_(verifier) {}

auto ComponentRegistry::missing_dependency(const Manifest &candidate) const -> std::string {
    for (const auto &dependency : candidate.dependencies) {
        const auto installed = installed_.find(dependency.id);
        if (installed == installed_.end()) {
            return "missing dependency " + dependency.id;
        }
        const auto range = VersionRange::parse(dependency.range);
        if (!range.has_value()) {
            return "invalid version range for " + dependency.id;
        }
        if (!range->contains(installed->second.manifest.version)) {
            return "dependency " + dependency.id + " " +
                   installed->second.manifest.version.to_string() + " does not satisfy " +
                   dependency.range;
        }
    }
    return {};
}

auto ComponentRegistry::install(const Manifest &manifest, std::filesystem::path payload,
                                const InstallPolicy &policy) -> InstallResult {
    const auto validation = validate_manifest(manifest);
    if (!validation.empty()) {
        return InstallResult{false, validation.front().field + ": " + validation.front().message};
    }

    if (policy.require_signature) {
        if (verifier_ == nullptr) {
            return InstallResult{false, "signature required but no verifier is configured"};
        }
        if (!verifier_->verify(manifest)) {
            return InstallResult{false, "signature verification failed"};
        }
    }

    std::error_code error;
    if (!std::filesystem::exists(payload, error) || error) {
        return InstallResult{false, "payload not found: " + payload.string()};
    }

    const auto dependency_problem = missing_dependency(manifest);
    if (!dependency_problem.empty()) {
        return InstallResult{false, dependency_problem};
    }

    const auto current = installed_.find(manifest.id);
    if (current != installed_.end()) {
        const auto comparison = manifest.version.compare(current->second.manifest.version);
        if (comparison == 0) {
            return InstallResult{false, "version " + manifest.version.to_string() +
                                            " is already installed"};
        }
        if (comparison < 0 && !policy.allow_downgrade) {
            return InstallResult{false, "downgrade refused"};
        }
    }

    // Apply to a copy first: an update must not break an installed dependent,
    // and a rejected install must leave the registry untouched.
    auto previous_installed = installed_;
    auto previous_history = history_;

    if (current != installed_.end()) {
        history_[manifest.id].push_back(current->second);
    }
    installed_[manifest.id] = Record{manifest, std::move(payload)};

    if (load_order().empty()) {
        installed_ = std::move(previous_installed);
        history_ = std::move(previous_history);
        return InstallResult{false, dependency_error_};
    }

    return InstallResult{true, {}};
}

auto ComponentRegistry::uninstall(std::string_view id, bool force) -> bool {
    const auto found = installed_.find(id);
    if (found == installed_.end()) {
        return false;
    }

    if (!force) {
        for (const auto &[other_id, record] : installed_) {
            if (other_id == id) {
                continue;
            }
            for (const auto &dependency : record.manifest.dependencies) {
                if (dependency.id == id) {
                    return false;
                }
            }
        }
    }

    installed_.erase(found);
    history_.erase(std::string{id});
    return true;
}

auto ComponentRegistry::rollback(std::string_view id) -> bool {
    const auto current = installed_.find(id);
    if (current == installed_.end()) {
        return false;
    }
    auto history = history_.find(id);
    if (history == history_.end() || history->second.empty()) {
        return false;
    }

    auto previous = history->second.back();
    history->second.pop_back();
    history->second.push_back(current->second);
    installed_[std::string{id}] = std::move(previous);
    return true;
}

auto ComponentRegistry::has(std::string_view id) const -> bool {
    return installed_.find(id) != installed_.end();
}

auto ComponentRegistry::find(std::string_view id) const -> const Manifest * {
    const auto found = installed_.find(id);
    return found == installed_.end() ? nullptr : &found->second.manifest;
}

auto ComponentRegistry::payload_path(std::string_view id) const -> std::filesystem::path {
    const auto found = installed_.find(id);
    return found == installed_.end() ? std::filesystem::path{} : found->second.payload;
}

auto ComponentRegistry::list() const -> std::vector<Manifest> {
    std::vector<Manifest> manifests;
    manifests.reserve(installed_.size());
    for (const auto &[id, record] : installed_) {
        manifests.push_back(record.manifest);
    }
    return manifests;
}

auto ComponentRegistry::load_order() const -> std::vector<std::string> {
    dependency_error_.clear();

    std::vector<std::string> order;
    std::set<std::string> visiting;
    std::set<std::string> done;

    std::function<bool(const std::string &)> visit = [&](const std::string &id) -> bool {
        if (done.count(id) != 0U) {
            return true;
        }
        if (visiting.count(id) != 0U) {
            dependency_error_ = "dependency cycle at " + id;
            return false;
        }
        const auto found = installed_.find(id);
        if (found == installed_.end()) {
            dependency_error_ = "missing dependency " + id;
            return false;
        }

        visiting.insert(id);
        for (const auto &dependency : found->second.manifest.dependencies) {
            const auto target = installed_.find(dependency.id);
            if (target == installed_.end()) {
                dependency_error_ = "missing dependency " + dependency.id;
                return false;
            }
            const auto range = VersionRange::parse(dependency.range);
            if (!range.has_value() || !range->contains(target->second.manifest.version)) {
                dependency_error_ = "dependency " + dependency.id + " has the wrong version";
                return false;
            }
            if (!visit(dependency.id)) {
                return false;
            }
        }
        visiting.erase(id);
        done.insert(id);
        order.push_back(id);
        return true;
    };

    for (const auto &[id, record] : installed_) {
        (void)record;
        if (!visit(id)) {
            order.clear();
            return order;
        }
    }
    return order;
}

} // namespace selfsynth::components
