#include "selfsynth/generator/onnx_model.hpp"

#include <cstring>
#include <fstream>
#include <string>
#include <vector>

namespace selfsynth::generator {
namespace {

struct Reader {
    const std::uint8_t *data{nullptr};
    std::size_t size{0};
    std::size_t position{0};

    [[nodiscard]] auto at_end() const noexcept -> bool { return position >= size; }

    auto read_varint(std::uint64_t &out) -> bool {
        out = 0;
        int shift = 0;
        while (position < size && shift < 64) {
            const auto byte = data[position++];
            out |= static_cast<std::uint64_t>(byte & 0x7FU) << shift;
            if ((byte & 0x80U) == 0U) {
                return true;
            }
            shift += 7;
        }
        return false;
    }

    auto read_tag(std::uint32_t &field, std::uint32_t &wire) -> bool {
        std::uint64_t tag = 0;
        if (!read_varint(tag) || tag == 0) {
            return false;
        }
        field = static_cast<std::uint32_t>(tag >> 3U);
        wire = static_cast<std::uint32_t>(tag & 0x7U);
        return true;
    }

    auto read_length(std::size_t &out) -> bool {
        std::uint64_t length = 0;
        if (!read_varint(length) || length > size - position) {
            return false;
        }
        out = static_cast<std::size_t>(length);
        return true;
    }

    auto read_float32(float &out) -> bool {
        if (size - position < 4U) {
            return false;
        }
        std::uint32_t bits = 0;
        std::memmove (&bits, data + position, sizeof(bits));
        position += 4U;
        std::memmove (&out, &bits, sizeof(out));
        return true;
    }

    auto skip(std::uint32_t wire) -> bool {
        switch (wire) {
        case 0: {
            std::uint64_t ignored = 0;
            return read_varint(ignored);
        }
        case 1:
            if (size - position < 8U) {
                return false;
            }
            position += 8U;
            return true;
        case 2: {
            std::size_t length = 0;
            if (!read_length(length)) {
                return false;
            }
            position += length;
            return true;
        }
        case 5:
            if (size - position < 4U) {
                return false;
            }
            position += 4U;
            return true;
        default:
            return false;
        }
    }
};

struct Tensor {
    std::vector<std::uint64_t> dimensions{};
    std::uint32_t data_type{0};
    std::string name{};
    std::vector<std::uint8_t> raw{};
    std::vector<float> floats{};
};

auto parse_tensor(Reader reader) -> Tensor {
    Tensor tensor;
    while (!reader.at_end()) {
        std::uint32_t field = 0;
        std::uint32_t wire = 0;
        if (!reader.read_tag(field, wire)) {
            return tensor;
        }

        if (field == 1U && wire == 0U) {
            std::uint64_t dimension = 0;
            if (!reader.read_varint(dimension)) {
                return tensor;
            }
            tensor.dimensions.push_back(dimension);
        } else if (field == 1U && wire == 2U) {
            std::size_t length = 0;
            if (!reader.read_length(length)) {
                return tensor;
            }
            Reader packed{reader.data + reader.position, length, 0};
            reader.position += length;
            while (!packed.at_end()) {
                std::uint64_t dimension = 0;
                if (!packed.read_varint(dimension)) {
                    return tensor;
                }
                tensor.dimensions.push_back(dimension);
            }
        } else if (field == 2U && wire == 0U) {
            std::uint64_t type = 0;
            if (!reader.read_varint(type)) {
                return tensor;
            }
            tensor.data_type = static_cast<std::uint32_t>(type);
        } else if (field == 4U && wire == 2U) {
            std::size_t length = 0;
            if (!reader.read_length(length) || length % 4U != 0U) {
                return tensor;
            }
            const auto count = length / 4U;
            for (std::size_t index = 0; index < count; ++index) {
                float value = 0.0F;
                if (!reader.read_float32(value)) {
                    return tensor;
                }
                tensor.floats.push_back(value);
            }
        } else if (field == 4U && wire == 5U) {
            float value = 0.0F;
            if (!reader.read_float32(value)) {
                return tensor;
            }
            tensor.floats.push_back(value);
        } else if (field == 8U && wire == 2U) {
            std::size_t length = 0;
            if (!reader.read_length(length)) {
                return tensor;
            }
            tensor.name.assign(reinterpret_cast<const char *>(reader.data + reader.position),
                               length);
            reader.position += length;
        } else if (field == 9U && wire == 2U) {
            std::size_t length = 0;
            if (!reader.read_length(length)) {
                return tensor;
            }
            tensor.raw.assign(reader.data + reader.position,
                              reader.data + reader.position + length);
            reader.position += length;
        } else if (!reader.skip(wire)) {
            return tensor;
        }
    }
    return tensor;
}

void parse_graph(Reader reader, std::vector<Tensor> &tensors) {
    while (!reader.at_end()) {
        std::uint32_t field = 0;
        std::uint32_t wire = 0;
        if (!reader.read_tag(field, wire)) {
            return;
        }
        if (field == 5U && wire == 2U) {
            std::size_t length = 0;
            if (!reader.read_length(length)) {
                return;
            }
            Reader submessage{reader.data + reader.position, length, 0};
            reader.position += length;
            tensors.push_back(parse_tensor(submessage));
        } else if (!reader.skip(wire)) {
            return;
        }
    }
}

auto resolved_floats(const Tensor &tensor) -> std::vector<float> {
    if (!tensor.floats.empty()) {
        return tensor.floats;
    }
    if (tensor.data_type != 1U || tensor.raw.size() % 4U != 0U) {
        return {};
    }
    std::vector<float> floats;
    floats.reserve(tensor.raw.size() / 4U);
    for (std::size_t offset = 0; offset < tensor.raw.size(); offset += 4U) {
        std::uint32_t bits = 0;
        std::memmove (&bits, tensor.raw.data() + offset, sizeof(bits));
        float value = 0.0F;
        std::memmove (&value, &bits, sizeof(value));
        floats.push_back(value);
    }
    return floats;
}

} // namespace

struct OnnxModel::Impl {
    std::string model_id{"onnx-chord-model"};
    bool loaded{false};
    std::vector<float> transition{};

    auto parse(std::istream &stream) -> bool {
        stream.seekg(0, std::ios::end);
        const auto length = stream.tellg();
        stream.seekg(0, std::ios::beg);
        if (length < 8) {
            return false;
        }

        std::vector<std::uint8_t> bytes(static_cast<std::size_t>(length), 0U);
        stream.read(reinterpret_cast<char *>(bytes.data()),
                    static_cast<std::streamsize>(bytes.size()));
        if (!stream) {
            return false;
        }

        Reader reader{bytes.data(), bytes.size(), 0};
        std::vector<Tensor> tensors;
        bool saw_graph = false;

        while (!reader.at_end()) {
            std::uint32_t field = 0;
            std::uint32_t wire = 0;
            if (!reader.read_tag(field, wire)) {
                break;
            }
            if (field == 7U && wire == 2U) {
                std::size_t graph_length = 0;
                if (!reader.read_length(graph_length)) {
                    return false;
                }
                Reader graph{reader.data + reader.position, graph_length, 0};
                reader.position += graph_length;
                parse_graph(graph, tensors);
                saw_graph = true;
            } else if (!reader.skip(wire)) {
                return false;
            }
        }

        if (!saw_graph) {
            return false;
        }

        for (const auto &tensor : tensors) {
            if (tensor.name != "transition_matrix" || tensor.dimensions.size() != 2U) {
                continue;
            }
            if (tensor.dimensions[0] != token_count || tensor.dimensions[1] != token_count) {
                continue;
            }
            transition = resolved_floats(tensor);
            if (transition.size() == static_cast<std::size_t>(token_count) * token_count) {
                loaded = true;
                return true;
            }
        }

        // A valid graph without the expected initializer still loads, but
        // `logits` delegates to the deterministic fallback.
        loaded = true;
        return true;
    }
};

OnnxModel::OnnxModel() : impl_(std::make_unique<Impl>()) {}

OnnxModel::OnnxModel(const std::filesystem::path &path) : OnnxModel() {
    load(path);
}

OnnxModel::~OnnxModel() = default;

OnnxModel::OnnxModel(OnnxModel &&) noexcept = default;
auto OnnxModel::operator=(OnnxModel &&) noexcept -> OnnxModel & = default;

auto OnnxModel::load(const std::filesystem::path &path) -> bool {
    std::ifstream stream(path, std::ios::binary);
    if (!stream.is_open()) {
        impl_->loaded = false;
        return false;
    }
    const auto ok = impl_->parse(stream);
    impl_->loaded = impl_->loaded && ok;
    return impl_->loaded;
}

auto OnnxModel::is_loaded() const noexcept -> bool {
    return impl_->loaded;
}

auto OnnxModel::id() const noexcept -> std::string_view {
    return impl_->model_id;
}

auto OnnxModel::vocabulary_size() const noexcept -> std::size_t {
    return token_count;
}

void OnnxModel::logits(const ModelInput &input, std::span<float> out) const {
    if (out.size() != token_count) {
        return;
    }

    if (!impl_->loaded || impl_->transition.size() != token_count * token_count) {
        fallback_.logits(input, out);
        return;
    }

    auto previous = end_token;
    if (!input.history.empty()) {
        previous = input.history.back();
    }
    if (previous >= token_count) {
        previous = 0;
    }

    const auto row = static_cast<std::size_t>(previous) * token_count;
    for (std::size_t index = 0; index < token_count; ++index) {
        out[index] = impl_->transition[row + index];
    }
}

} // namespace selfsynth::generator
