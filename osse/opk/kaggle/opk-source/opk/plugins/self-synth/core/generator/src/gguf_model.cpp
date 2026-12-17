#include "selfsynth/generator/gguf_model.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <map>
#include <string>
#include <vector>

namespace selfsynth::generator {
namespace {

constexpr std::uint32_t gguf_magic = 0x46554747; // "GGUF" in little-endian
constexpr std::size_t default_alignment = 32;

enum class GgufType : std::uint32_t {
    uint8 = 0,
    int8 = 1,
    uint16 = 2,
    int16 = 3,
    uint32 = 4,
    int32 = 5,
    float32 = 6,
    boolean = 7,
    string = 8,
    array = 9,
    uint64 = 10,
    int64 = 11,
    float64 = 12,
};

struct TensorInfo {
    std::string name;
    std::vector<std::uint64_t> dimensions;
    std::uint32_t type{0};
    std::uint64_t offset{0};
    std::vector<float> data_f32;
};

// Converts 16-bit half precision float to 32-bit float
auto fp16_to_fp32(std::uint16_t h) noexcept -> float {
    const std::uint32_t sign = (static_cast<std::uint32_t>(h) & 0x8000U) << 16U;
    const std::uint32_t exp = (static_cast<std::uint32_t>(h) & 0x7C00U) >> 10U;
    const std::uint32_t mant = static_cast<std::uint32_t>(h) & 0x03FFU;

    std::uint32_t result = 0;
    if (exp == 0) {
        if (mant != 0) {
            // subnormal
            float val = static_cast<float>(mant) / 1024.0F * (1.0F / 16384.0F);
            return (h & 0x8000U) != 0 ? -val : val;
        }
        result = sign;
    } else if (exp == 31) {
        result = sign | 0x7F800000U | (mant << 13U);
    } else {
        result = sign | ((exp + 112U) << 23U) | (mant << 13U);
    }
    float f = 0.0F;
    std::memmove (&f, &result, sizeof(f));
    return f;
}

auto read_string(std::istream &is) -> std::string {
    std::uint64_t len = 0;
    if (!is.read(reinterpret_cast<char *>(&len), sizeof(len)) || len > 1024 * 1024) {
        return {};
    }
    std::string str(static_cast<std::size_t>(len), '\0');
    if (!is.read(str.data(), static_cast<std::streamsize>(len))) {
        return {};
    }
    return str;
}

auto skip_value(std::istream &is, GgufType type) -> bool {
    switch (type) {
    case GgufType::uint8:
    case GgufType::int8:
    case GgufType::boolean:
        return static_cast<bool>(is.seekg(1, std::ios::cur));
    case GgufType::uint16:
    case GgufType::int16:
        return static_cast<bool>(is.seekg(2, std::ios::cur));
    case GgufType::uint32:
    case GgufType::int32:
    case GgufType::float32:
        return static_cast<bool>(is.seekg(4, std::ios::cur));
    case GgufType::uint64:
    case GgufType::int64:
    case GgufType::float64:
        return static_cast<bool>(is.seekg(8, std::ios::cur));
    case GgufType::string: {
        std::uint64_t len = 0;
        if (!is.read(reinterpret_cast<char *>(&len), sizeof(len)))
            return false;
        return static_cast<bool>(is.seekg(static_cast<std::streamoff>(len), std::ios::cur));
    }
    case GgufType::array: {
        std::uint32_t elem_type_raw = 0;
        std::uint64_t elem_count = 0;
        if (!is.read(reinterpret_cast<char *>(&elem_type_raw), sizeof(elem_type_raw)))
            return false;
        if (!is.read(reinterpret_cast<char *>(&elem_count), sizeof(elem_count)))
            return false;
        const auto elem_type = static_cast<GgufType>(elem_type_raw);
        for (std::uint64_t i = 0; i < elem_count; ++i) {
            if (!skip_value(is, elem_type))
                return false;
        }
        return true;
    }
    default:
        return false;
    }
}

} // namespace

struct GgufModel::Impl {
    std::string model_id{"gguf-chord-model"};
    std::map<std::string, TensorInfo> tensors;
    bool loaded{false};
    std::size_t alignment{default_alignment};

    auto parse(std::istream &is) -> bool {
        std::uint32_t magic = 0;
        if (!is.read(reinterpret_cast<char *>(&magic), sizeof(magic)) || magic != gguf_magic) {
            return false;
        }

        std::uint32_t version = 0;
        if (!is.read(reinterpret_cast<char *>(&version), sizeof(version)) || version < 2) {
            return false;
        }

        std::uint64_t tensor_count = 0;
        std::uint64_t kv_count = 0;
        if (!is.read(reinterpret_cast<char *>(&tensor_count), sizeof(tensor_count)))
            return false;
        if (!is.read(reinterpret_cast<char *>(&kv_count), sizeof(kv_count)))
            return false;

        for (std::uint64_t i = 0; i < kv_count; ++i) {
            const auto key = read_string(is);
            std::uint32_t vtype_raw = 0;
            if (!is.read(reinterpret_cast<char *>(&vtype_raw), sizeof(vtype_raw)))
                return false;
            const auto vtype = static_cast<GgufType>(vtype_raw);

            if (key == "general.name" && vtype == GgufType::string) {
                model_id = read_string(is);
            } else if (key == "general.alignment" && vtype == GgufType::uint32) {
                std::uint32_t align = 32;
                if (!is.read(reinterpret_cast<char *>(&align), sizeof(align)))
                    return false;
                alignment = align;
            } else {
                if (!skip_value(is, vtype))
                    return false;
            }
        }

        std::vector<TensorInfo> tensor_list;
        tensor_list.reserve(static_cast<std::size_t>(tensor_count));

        for (std::uint64_t i = 0; i < tensor_count; ++i) {
            TensorInfo info;
            info.name = read_string(is);
            std::uint32_t n_dims = 0;
            if (!is.read(reinterpret_cast<char *>(&n_dims), sizeof(n_dims)))
                return false;
            info.dimensions.resize(n_dims);
            for (std::uint32_t d = 0; d < n_dims; ++d) {
                if (!is.read(reinterpret_cast<char *>(&info.dimensions[d]),
                             sizeof(std::uint64_t))) {
                    return false;
                }
            }
            if (!is.read(reinterpret_cast<char *>(&info.type), sizeof(info.type)))
                return false;
            if (!is.read(reinterpret_cast<char *>(&info.offset), sizeof(info.offset)))
                return false;
            tensor_list.push_back(std::move(info));
        }

        // Align stream position to tensor data start
        const auto current_pos = static_cast<std::size_t>(is.tellg());
        const auto rem = current_pos % alignment;
        if (rem != 0) {
            is.seekg(static_cast<std::streamoff>(current_pos + (alignment - rem)));
        }
        const auto tensor_data_start = static_cast<std::size_t>(is.tellg());

        for (auto &tensor : tensor_list) {
            std::size_t total_elements = 1;
            for (const auto dim : tensor.dimensions) {
                total_elements *= static_cast<std::size_t>(dim);
            }
            tensor.data_f32.resize(total_elements, 0.0F);

            is.seekg(static_cast<std::streamoff>(tensor_data_start + tensor.offset));
            if (tensor.type == 0) { // F32
                is.read(reinterpret_cast<char *>(tensor.data_f32.data()),
                        static_cast<std::streamsize>(total_elements * sizeof(float)));
            } else if (tensor.type == 1) { // F16
                std::vector<std::uint16_t> f16_buf(total_elements);
                is.read(reinterpret_cast<char *>(f16_buf.data()),
                        static_cast<std::streamsize>(total_elements * sizeof(std::uint16_t)));
                for (std::size_t idx = 0; idx < total_elements; ++idx) {
                    tensor.data_f32[idx] = fp16_to_fp32(f16_buf[idx]);
                }
            }
            tensors[tensor.name] = std::move(tensor);
        }

        loaded = true;
        return true;
    }
};

GgufModel::GgufModel() : impl_(std::make_unique<Impl>()) {}

GgufModel::GgufModel(const std::filesystem::path &path) : GgufModel() {
    load(path);
}

GgufModel::~GgufModel() = default;

GgufModel::GgufModel(GgufModel &&) noexcept = default;
auto GgufModel::operator=(GgufModel &&) noexcept -> GgufModel & = default;

auto GgufModel::load(const std::filesystem::path &path) -> bool {
    std::ifstream is(path, std::ios::binary);
    if (!is.is_open()) {
        impl_->loaded = false;
        return false;
    }
    return impl_->parse(is);
}

auto GgufModel::is_loaded() const noexcept -> bool {
    return impl_->loaded;
}

auto GgufModel::id() const noexcept -> std::string_view {
    return impl_->model_id;
}

auto GgufModel::vocabulary_size() const noexcept -> std::size_t {
    return token_count;
}

void GgufModel::logits(const ModelInput &input, std::span<float> out) const {
    if (out.size() != token_count) {
        return;
    }

    if (!impl_->loaded) {
        fallback_.logits(input, out);
        return;
    }

    // Attempt to score from transition matrix tensor: "transition_matrix" [token_count,
    // token_count]
    auto it = impl_->tensors.find("transition_matrix");
    if (it == impl_->tensors.end()) {
        it = impl_->tensors.find("output.weight");
    }

    if (it != impl_->tensors.end() && it->second.data_f32.size() >= token_count * token_count) {
        TokenId prev_token = end_token;
        if (!input.history.empty()) {
            prev_token = input.history.back();
        }
        if (prev_token >= token_count) {
            prev_token = 0;
        }

        const auto row_offset = static_cast<std::size_t>(prev_token) * token_count;
        for (std::size_t idx = 0; idx < token_count; ++idx) {
            out[idx] = it->second.data_f32[row_offset + idx];
        }

        // Add cadence bias if final bar
        if (input.cadence) {
            const auto cad_it = impl_->tensors.find("cadence_bias");
            if (cad_it != impl_->tensors.end() && cad_it->second.data_f32.size() >= token_count) {
                for (std::size_t idx = 0; idx < token_count; ++idx) {
                    out[idx] += cad_it->second.data_f32[idx];
                }
            }
        }
        return;
    }

    // Default to fallback if tensor shape doesn't match
    fallback_.logits(input, out);
}

} // namespace selfsynth::generator
