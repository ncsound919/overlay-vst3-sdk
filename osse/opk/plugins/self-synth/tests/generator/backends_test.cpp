// Model backend tests: GGUF container parsing and the ONNX initializer reader.
// Both backends must fall back to the deterministic functional model rather
// than stall or crash when a file is absent or lacks the expected tensors.
#include "selfsynth/generator/functional_model.hpp"
#include "selfsynth/generator/gguf_model.hpp"
#include "selfsynth/generator/onnx_model.hpp"
#include "selfsynth/generator/vocabulary.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <vector>

using namespace selfsynth::generator;

namespace {

auto models_directory() -> std::filesystem::path {
    return std::filesystem::path{SELF_SYNTH_MODELS_DIR};
}

auto temporary_file(const std::string &name) -> std::filesystem::path {
    const auto path = std::filesystem::temp_directory_path() / name;
    return path;
}

void write_varint(std::vector<std::uint8_t> &out, std::uint64_t value) {
    while (value >= 0x80U) {
        out.push_back(static_cast<std::uint8_t>((value & 0x7FU) | 0x80U));
        value >>= 7U;
    }
    out.push_back(static_cast<std::uint8_t>(value));
}

void write_tag(std::vector<std::uint8_t> &out, std::uint32_t field, std::uint32_t wire) {
    write_varint(out, (static_cast<std::uint64_t>(field) << 3U) | wire);
}

void write_length_delimited(std::vector<std::uint8_t> &out, std::uint32_t field,
                            const std::vector<std::uint8_t> &payload) {
    write_tag(out, field, 2U);
    write_varint(out, payload.size());
    out.insert(out.end(), payload.begin(), payload.end());
}

auto make_tensor(const std::string &name, const std::vector<std::uint64_t> &dimensions,
                 const std::vector<float> &values) -> std::vector<std::uint8_t> {
    std::vector<std::uint8_t> tensor;
    for (const auto dimension : dimensions) {
        write_tag(tensor, 1U, 0U);
        write_varint(tensor, dimension);
    }
    // data_type = FLOAT (1)
    write_tag(tensor, 2U, 0U);
    write_varint(tensor, 1U);

    std::vector<std::uint8_t> float_bytes;
    float_bytes.reserve(values.size() * 4U);
    for (const auto value : values) {
        std::uint32_t bits = 0;
        std::memmove (&bits, &value, sizeof(bits));
        float_bytes.push_back(static_cast<std::uint8_t>(bits & 0xFFU));
        float_bytes.push_back(static_cast<std::uint8_t>((bits >> 8U) & 0xFFU));
        float_bytes.push_back(static_cast<std::uint8_t>((bits >> 16U) & 0xFFU));
        float_bytes.push_back(static_cast<std::uint8_t>((bits >> 24U) & 0xFFU));
    }
    write_length_delimited(tensor, 4U, float_bytes);
    write_length_delimited(tensor, 8U, std::vector<std::uint8_t>{name.begin(), name.end()});
    return tensor;
}

/// Minimal ModelProto -> graph (field 7) -> initializer (field 5).
auto make_onnx_file(const std::filesystem::path &path) -> std::vector<float> {
    const auto side = static_cast<std::size_t>(token_count);
    std::vector<float> matrix(side * side, 0.0F);
    for (std::size_t index = 0; index < matrix.size(); ++index) {
        matrix[index] = static_cast<float>(index % 97U) * 0.01F;
    }

    std::vector<std::uint8_t> graph;
    write_length_delimited(graph, 5U, make_tensor("transition_matrix", {side, side}, matrix));

    std::vector<std::uint8_t> model;
    write_length_delimited(model, 7U, graph);
    // ir_version (field 1)
    write_tag(model, 1U, 0U);
    write_varint(model, 8U);

    std::ofstream out{path, std::ios::binary};
    out.write(reinterpret_cast<const char *>(model.data()),
              static_cast<std::streamsize>(model.size()));
    return matrix;
}

auto fill_logits(const IModel &model, std::vector<TokenId> history,
                 bool cadence = false) -> std::vector<float> {
    std::vector<float> out(token_count, 0.0F);
    ModelInput input;
    input.history = history;
    input.cadence = cadence;
    model.logits(input, out);
    return out;
}

} // namespace

TEST_CASE("GGUF backend loads the shipped chord model", "[generator][gguf]") {
    const auto path = models_directory() / "chords_v1.gguf";
    if (!std::filesystem::exists(path)) {
        WARN("models/chords_v1.gguf is absent; skipping the loaded-model assertions");
        GgufModel missing{path};
        REQUIRE_FALSE(missing.is_loaded());
        const auto fallback = fill_logits(missing, {5});
        for (const auto value : fallback) {
            REQUIRE(std::isfinite(value));
        }
        return;
    }

    GgufModel model{path};
    REQUIRE(model.is_loaded());
    REQUIRE_FALSE(model.id().empty());
    REQUIRE(model.vocabulary_size() == token_count);

    const auto first = fill_logits(model, {0, 12});
    const auto second = fill_logits(model, {0, 12});
    REQUIRE(first == second);

    bool non_zero = false;
    for (const auto value : first) {
        REQUIRE(std::isfinite(value));
        non_zero = non_zero || std::abs(value) > 0.0F;
    }
    REQUIRE(non_zero);
}

TEST_CASE("GGUF backend falls back when the file is missing", "[generator][gguf][fallback]") {
    GgufModel model{models_directory() / "does_not_exist.gguf"};
    REQUIRE_FALSE(model.is_loaded());
    REQUIRE(model.vocabulary_size() == token_count);

    const auto baseline = FunctionalHarmonyModel{};
    const auto expected = fill_logits(baseline, {3, 9});
    const auto actual = fill_logits(model, {3, 9});
    REQUIRE(actual == expected);
}

TEST_CASE("ONNX backend reads a transition-matrix initializer", "[generator][onnx]") {
    const auto path = temporary_file("selfsynth_test_model.onnx");
    const auto matrix = make_onnx_file(path);

    OnnxModel model{path};
    REQUIRE(model.is_loaded());
    REQUIRE(model.vocabulary_size() == token_count);

    const auto previous = static_cast<TokenId>(5);
    const auto logits = fill_logits(model, {previous});
    const auto row = static_cast<std::size_t>(previous) * token_count;
    REQUIRE(logits[0] == matrix[row]);
    REQUIRE(logits[7] == matrix[row + 7U]);

    // Determinism: a second call returns the same scores.
    REQUIRE(fill_logits(model, {previous}) == logits);

    std::filesystem::remove(path);
}

TEST_CASE("ONNX backend rejects junk and falls back", "[generator][onnx][fallback]") {
    const auto path = temporary_file("selfsynth_test_junk.onnx");
    {
        std::ofstream out{path, std::ios::binary};
        out << "this is definitely not a protobuf model";
    }

    OnnxModel model{path};
    REQUIRE_FALSE(model.is_loaded());

    const auto baseline = FunctionalHarmonyModel{};
    REQUIRE(fill_logits(model, {1, 2}) == fill_logits(baseline, {1, 2}));

    OnnxModel absent{models_directory() / "absent.onnx"};
    REQUIRE_FALSE(absent.is_loaded());

    std::filesystem::remove(path);
}

TEST_CASE("ONNX backend falls back when the initializer is absent", "[generator][onnx][fallback]") {
    const auto path = temporary_file("selfsynth_test_empty.onnx");
    {
        std::vector<std::uint8_t> graph;
        write_length_delimited(graph, 5U,
                               make_tensor("something_else", {4}, {1.0F, 2.0F, 3.0F, 4.0F}));
        std::vector<std::uint8_t> model;
        write_length_delimited(model, 7U, graph);
        std::ofstream out{path, std::ios::binary};
        out.write(reinterpret_cast<const char *>(model.data()),
                  static_cast<std::streamsize>(model.size()));
    }

    OnnxModel backend{path};
    REQUIRE(backend.is_loaded());

    const auto baseline = FunctionalHarmonyModel{};
    REQUIRE(fill_logits(backend, {4}) == fill_logits(baseline, {4}));

    std::filesystem::remove(path);
}
