#include "selfsynth/components/manifest.hpp"

#include "selfsynth/components/signature.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace selfsynth::components {
namespace {

using Json = nlohmann::json;

constexpr std::array<const char *, 14> allowed_fields{"format",
                                                      "id",
                                                      "name",
                                                      "version",
                                                      "type",
                                                      "engine",
                                                      "license",
                                                      "dataset_provenance",
                                                      "cpu_budget_percent",
                                                      "latency_frames",
                                                      "capabilities",
                                                      "parameters",
                                                      "dependencies",
                                                      "signature"};

constexpr double maximum_cpu_budget_percent = 25.0;
constexpr int maximum_latency_frames = 4096;

void report(std::vector<ManifestError> &errors, std::string field, std::string message) {
    errors.push_back(ManifestError{std::move(field), std::move(message)});
}

auto read_string(const Json &object, const char *key, std::string &out,
                 std::vector<ManifestError> &errors, bool required) -> bool {
    if (!object.contains(key)) {
        if (required) {
            report(errors, key, "missing");
        }
        return false;
    }
    if (!object[key].is_string()) {
        report(errors, key, "must be a string");
        return false;
    }
    out = object[key].get<std::string>();
    return true;
}

auto read_number(const Json &object, const char *key, double &out,
                 std::vector<ManifestError> &errors, bool required) -> bool {
    if (!object.contains(key)) {
        if (required) {
            report(errors, key, "missing");
        }
        return false;
    }
    if (!object[key].is_number()) {
        report(errors, key, "must be a number");
        return false;
    }
    out = object[key].get<double>();
    return true;
}

auto valid_id(std::string_view id) -> bool {
    if (id.size() < 3U || id.size() > 128U) {
        return false;
    }
    const auto alnum = [](char character) {
        return std::isalnum(static_cast<unsigned char>(character)) != 0;
    };
    if (!alnum(id.front()) || !alnum(id.back())) {
        return false;
    }
    for (const auto character : id) {
        const auto allowed =
            alnum(character) || character == '.' || character == '_' || character == '-';
        if (!allowed) {
            return false;
        }
    }
    return true;
}

} // namespace

auto parse_component_type(std::string_view text) -> std::optional<ComponentType> {
    if (text == "voice") {
        return ComponentType::voice;
    }
    if (text == "effect") {
        return ComponentType::effect;
    }
    if (text == "analyzer") {
        return ComponentType::analyzer;
    }
    if (text == "ruleset") {
        return ComponentType::ruleset;
    }
    if (text == "model") {
        return ComponentType::model;
    }
    if (text == "preset") {
        return ComponentType::preset;
    }
    if (text == "skin") {
        return ComponentType::skin;
    }
    return std::nullopt;
}

auto component_type_name(ComponentType type) -> std::string_view {
    switch (type) {
    case ComponentType::voice:
        return "voice";
    case ComponentType::effect:
        return "effect";
    case ComponentType::analyzer:
        return "analyzer";
    case ComponentType::ruleset:
        return "ruleset";
    case ComponentType::model:
        return "model";
    case ComponentType::preset:
        return "preset";
    case ComponentType::skin:
        return "skin";
    }
    return "effect";
}

auto parse_capability(std::string_view text) -> std::optional<Capability> {
    if (text == "audio") {
        return Capability::audio;
    }
    if (text == "ui") {
        return Capability::ui;
    }
    if (text == "analysis") {
        return Capability::analysis;
    }
    if (text == "parameters") {
        return Capability::parameters;
    }
    return std::nullopt;
}

auto capability_name(Capability capability) -> std::string_view {
    switch (capability) {
    case Capability::audio:
        return "audio";
    case Capability::ui:
        return "ui";
    case Capability::analysis:
        return "analysis";
    case Capability::parameters:
        return "parameters";
    }
    return "audio";
}

auto validate_manifest(const Manifest &manifest) -> std::vector<ManifestError> {
    std::vector<ManifestError> errors;

    if (manifest.format != 1) {
        report(errors, "format", "only manifest format 1 is supported");
    }
    if (!valid_id(manifest.id)) {
        report(errors, "id", "must be 3-128 characters, alphanumeric with . _ - inside");
    }
    if (manifest.name.empty()) {
        report(errors, "name", "must not be empty");
    }
    if (manifest.license.empty()) {
        report(errors, "license", "must declare a licence");
    }
    if (!VersionRange::parse(manifest.engine).has_value()) {
        report(errors, "engine", "must be a valid version range");
    }
    if (!(manifest.cpu_budget_percent > 0.0) ||
        manifest.cpu_budget_percent > maximum_cpu_budget_percent) {
        report(errors, "cpu_budget_percent", "must be greater than 0 and at most 25");
    }
    if (manifest.latency_frames < 0 || manifest.latency_frames > maximum_latency_frames) {
        report(errors, "latency_frames", "must be between 0 and 4096");
    }
    if (manifest.capabilities.mask == 0U) {
        report(errors, "capabilities", "must grant at least one capability");
    }
    if ((manifest.capabilities.mask & ~all_capabilities) != 0U) {
        report(errors, "capabilities", "contains a capability the sandbox cannot grant");
    }
    if ((manifest.type == ComponentType::model || manifest.type == ComponentType::preset) &&
        manifest.dataset_provenance.empty()) {
        report(errors, "dataset_provenance",
               "model and preset components must declare their dataset provenance");
    }

    std::set<std::string> parameter_ids;
    for (const auto &parameter : manifest.parameters) {
        if (parameter.id.empty()) {
            report(errors, "parameters", "parameter id must not be empty");
        } else if (!parameter_ids.insert(parameter.id).second) {
            report(errors, "parameters", "duplicate parameter id: " + parameter.id);
        }
        if (parameter.label.empty()) {
            report(errors, "parameters", "parameter label must not be empty");
        }
        if (!(parameter.minimum <= parameter.maximum)) {
            report(errors, "parameters", "minimum must not exceed maximum");
        }
        if (parameter.default_value < parameter.minimum ||
            parameter.default_value > parameter.maximum) {
            report(errors, "parameters", "default value must lie inside the range");
        }
    }

    std::set<std::string> dependency_ids;
    for (const auto &dependency : manifest.dependencies) {
        if (dependency.id.empty()) {
            report(errors, "dependencies", "dependency id must not be empty");
        } else if (dependency.id == manifest.id) {
            report(errors, "dependencies", "a component cannot depend on itself");
        } else if (!dependency_ids.insert(dependency.id).second) {
            report(errors, "dependencies", "duplicate dependency: " + dependency.id);
        }
        if (!VersionRange::parse(dependency.range).has_value()) {
            report(errors, "dependencies",
                   "invalid version range for " + dependency.id + ": " + dependency.range);
        }
    }

    if (!manifest.signature.bytes.empty() && manifest.signature.bytes.size() != 64U) {
        report(errors, "signature", "an Ed25519 signature is 64 bytes");
    }

    return errors;
}

auto parse_manifest(std::string_view text) -> ManifestParseResult {
    ManifestParseResult result;

    const auto parsed = Json::parse(text, nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object()) {
        report(result.errors, "", "manifest must be a JSON object");
        return result;
    }

    for (auto iterator = parsed.begin(); iterator != parsed.end(); ++iterator) {
        const auto known =
            std::any_of(allowed_fields.begin(), allowed_fields.end(),
                        [&iterator](const char *field) { return iterator.key() == field; });
        if (!known) {
            report(result.errors, iterator.key(), "unknown field");
        }
    }

    Manifest manifest;

    if (!parsed.contains("format")) {
        report(result.errors, "format", "missing");
    } else if (!parsed["format"].is_number_integer()) {
        report(result.errors, "format", "must be an integer");
    } else {
        manifest.format = parsed["format"].get<int>();
    }

    read_string(parsed, "id", manifest.id, result.errors, true);
    read_string(parsed, "name", manifest.name, result.errors, true);

    std::string version_text;
    if (read_string(parsed, "version", version_text, result.errors, true)) {
        const auto version = Version::parse(version_text);
        if (!version.has_value()) {
            report(result.errors, "version", "must be a valid semantic version");
        } else {
            manifest.version = *version;
        }
    }

    std::string type_text;
    if (read_string(parsed, "type", type_text, result.errors, true)) {
        const auto type = parse_component_type(type_text);
        if (!type.has_value()) {
            report(result.errors, "type", "unknown component type: " + type_text);
        } else {
            manifest.type = *type;
        }
    }

    read_string(parsed, "engine", manifest.engine, result.errors, false);
    read_string(parsed, "license", manifest.license, result.errors, false);
    read_string(parsed, "dataset_provenance", manifest.dataset_provenance, result.errors, false);

    read_number(parsed, "cpu_budget_percent", manifest.cpu_budget_percent, result.errors, false);

    if (parsed.contains("latency_frames")) {
        if (!parsed["latency_frames"].is_number_integer()) {
            report(result.errors, "latency_frames", "must be an integer");
        } else {
            manifest.latency_frames = parsed["latency_frames"].get<int>();
        }
    }

    if (!parsed.contains("capabilities")) {
        report(result.errors, "capabilities", "missing");
    } else if (!parsed["capabilities"].is_array()) {
        report(result.errors, "capabilities", "must be an array");
    } else {
        for (const auto &entry : parsed["capabilities"]) {
            if (!entry.is_string()) {
                report(result.errors, "capabilities", "entries must be strings");
                continue;
            }
            const auto name = entry.get<std::string>();
            const auto capability = parse_capability(name);
            if (!capability.has_value()) {
                report(result.errors, "capabilities",
                       "capability '" + name + "' is not available to sandboxed components");
            } else {
                manifest.capabilities.grant(*capability);
            }
        }
    }

    if (parsed.contains("parameters")) {
        if (!parsed["parameters"].is_array()) {
            report(result.errors, "parameters", "must be an array");
        } else {
            for (const auto &entry : parsed["parameters"]) {
                if (!entry.is_object()) {
                    report(result.errors, "parameters", "entries must be objects");
                    continue;
                }
                ParameterSpec parameter;
                const auto id = entry.value("id", std::string{});
                parameter.id = id;
                parameter.label = entry.value("label", std::string{});
                parameter.minimum = entry.value("min", 0.0);
                parameter.maximum = entry.value("max", 1.0);
                parameter.default_value = entry.value("default", parameter.minimum);
                manifest.parameters.push_back(std::move(parameter));
            }
        }
    }

    if (parsed.contains("dependencies")) {
        if (!parsed["dependencies"].is_array()) {
            report(result.errors, "dependencies", "must be an array");
        } else {
            for (const auto &entry : parsed["dependencies"]) {
                if (!entry.is_object()) {
                    report(result.errors, "dependencies", "entries must be objects");
                    continue;
                }
                Dependency dependency;
                dependency.id = entry.value("id", std::string{});
                dependency.range = entry.value("range", std::string{"*"});
                manifest.dependencies.push_back(std::move(dependency));
            }
        }
    }

    if (parsed.contains("signature")) {
        if (!parsed["signature"].is_object()) {
            report(result.errors, "signature", "must be an object");
        } else {
            const auto &signature = parsed["signature"];
            manifest.signature.key_id = signature.value("key_id", std::string{});
            const auto value = signature.value("value", std::string{});
            const auto decoded = base64_decode(value);
            if (!decoded.has_value()) {
                report(result.errors, "signature", "value must be base64");
            } else {
                manifest.signature.bytes = *decoded;
            }
        }
    }

    const auto validation = validate_manifest(manifest);
    result.errors.insert(result.errors.end(), validation.begin(), validation.end());

    if (result.errors.empty()) {
        result.manifest = std::move(manifest);
    }
    return result;
}

auto manifest_to_json(const Manifest &manifest, bool include_signature) -> std::string {
    Json object = Json::object();
    object["format"] = manifest.format;
    object["id"] = manifest.id;
    object["name"] = manifest.name;
    object["version"] = manifest.version.to_string();
    object["type"] = std::string{component_type_name(manifest.type)};
    object["engine"] = manifest.engine;
    object["license"] = manifest.license;
    if (!manifest.dataset_provenance.empty()) {
        object["dataset_provenance"] = manifest.dataset_provenance;
    }
    object["cpu_budget_percent"] = manifest.cpu_budget_percent;
    object["latency_frames"] = manifest.latency_frames;

    auto capabilities = Json::array();
    for (const auto capability :
         {Capability::audio, Capability::ui, Capability::analysis, Capability::parameters}) {
        if (manifest.capabilities.has(capability)) {
            capabilities.push_back(std::string{capability_name(capability)});
        }
    }
    object["capabilities"] = std::move(capabilities);

    auto parameters = Json::array();
    for (const auto &parameter : manifest.parameters) {
        parameters.push_back(Json{{"id", parameter.id},
                                  {"label", parameter.label},
                                  {"min", parameter.minimum},
                                  {"max", parameter.maximum},
                                  {"default", parameter.default_value}});
    }
    object["parameters"] = std::move(parameters);

    auto dependencies = Json::array();
    for (const auto &dependency : manifest.dependencies) {
        dependencies.push_back(Json{{"id", dependency.id}, {"range", dependency.range}});
    }
    object["dependencies"] = std::move(dependencies);

    if (include_signature && !manifest.signature.empty()) {
        object["signature"] = Json{{"key_id", manifest.signature.key_id},
                                   {"value", base64_encode(manifest.signature.bytes)}};
    }

    return object.dump();
}

auto canonical_manifest_bytes(const Manifest &manifest) -> std::string {
    return manifest_to_json(manifest, false);
}

} // namespace selfsynth::components
