#include "selfsynth/components/signature.hpp"

#include "ed25519.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace selfsynth::components {
namespace {

constexpr char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

auto decode_character(char character) -> int {
    if (character >= 'A' && character <= 'Z') {
        return character - 'A';
    }
    if (character >= 'a' && character <= 'z') {
        return character - 'a' + 26;
    }
    if (character >= '0' && character <= '9') {
        return character - '0' + 52;
    }
    if (character == '+') {
        return 62;
    }
    if (character == '/') {
        return 63;
    }
    return -1;
}

} // namespace

auto base64_encode(std::span<const std::uint8_t> bytes) -> std::string {
    std::string out;
    out.reserve((bytes.size() + 2U) / 3U * 4U);
    for (std::size_t index = 0; index < bytes.size(); index += 3U) {
        const auto remaining = bytes.size() - index;
        const auto first = bytes[index];
        const auto second = remaining > 1U ? bytes[index + 1U] : std::uint8_t{0};
        const auto third = remaining > 2U ? bytes[index + 2U] : std::uint8_t{0};

        out.push_back(alphabet[first >> 2U]);
        out.push_back(alphabet[((first & 0x03U) << 4U) | (second >> 4U)]);
        if (remaining > 1U) {
            out.push_back(alphabet[((second & 0x0FU) << 2U) | (third >> 6U)]);
        } else {
            out.push_back('=');
        }
        if (remaining > 2U) {
            out.push_back(alphabet[third & 0x3FU]);
        } else {
            out.push_back('=');
        }
    }
    return out;
}

auto base64_decode(std::string_view text) -> std::optional<std::vector<std::uint8_t>> {
    if (text.size() % 4U != 0U) {
        return std::nullopt;
    }

    std::vector<std::uint8_t> out;
    out.reserve(text.size() / 4U * 3U);

    for (std::size_t index = 0; index < text.size(); index += 4U) {
        std::array<int, 4> values{};
        for (std::size_t offset = 0; offset < 4U; ++offset) {
            const auto character = text[index + offset];
            if (character == '=') {
                values[offset] = 0;
            } else {
                const auto decoded = decode_character(character);
                if (decoded < 0) {
                    return std::nullopt;
                }
                values[offset] = decoded;
            }
        }

        const auto chunk = static_cast<std::uint32_t>(values[0]) << 18U |
                           static_cast<std::uint32_t>(values[1]) << 12U |
                           static_cast<std::uint32_t>(values[2]) << 6U |
                           static_cast<std::uint32_t>(values[3]);

        out.push_back(static_cast<std::uint8_t>((chunk >> 16U) & 0xFFU));
        if (text[index + 2U] != '=') {
            out.push_back(static_cast<std::uint8_t>((chunk >> 8U) & 0xFFU));
        }
        if (text[index + 3U] != '=') {
            out.push_back(static_cast<std::uint8_t>(chunk & 0xFFU));
        }
    }
    return out;
}

auto ed25519_public_key(std::span<const std::uint8_t, 32> seed) -> std::array<std::uint8_t, 32> {
    std::array<std::uint8_t, 32> public_key{};
    std::array<std::uint8_t, 64> private_key{};
    ::ed25519_create_keypair(public_key.data(), private_key.data(), seed.data());
    return public_key;
}

auto ed25519_sign(std::span<const std::uint8_t> message,
                  std::span<const std::uint8_t, 32> seed) -> std::array<std::uint8_t, 64> {
    std::array<std::uint8_t, 32> public_key{};
    std::array<std::uint8_t, 64> private_key{};
    std::array<std::uint8_t, 64> signature{};
    ::ed25519_create_keypair(public_key.data(), private_key.data(), seed.data());
    ::ed25519_sign(signature.data(), message.data(), message.size(), public_key.data(),
                   private_key.data());
    return signature;
}

void sign_manifest(Manifest &manifest, std::span<const std::uint8_t, 32> seed, std::string key_id) {
    const auto message = canonical_manifest_bytes(manifest);
    const auto signature = ed25519_sign(
        std::span<const std::uint8_t>{reinterpret_cast<const std::uint8_t *>(message.data()),
                                      message.size()},
        seed);
    manifest.signature.key_id = std::move(key_id);
    manifest.signature.bytes.assign(signature.begin(), signature.end());
}

void SignatureVerifier::add_trusted_key(const PublicKey &key) {
    keys_[key.key_id] = key.bytes;
}

auto SignatureVerifier::is_trusted(std::string_view key_id) const -> bool {
    return keys_.find(key_id) != keys_.end();
}

auto SignatureVerifier::verify(const Manifest &manifest) const -> bool {
    if (manifest.signature.empty()) {
        return false;
    }
    const auto message = canonical_manifest_bytes(manifest);
    return verify_bytes(
        std::span<const std::uint8_t>{reinterpret_cast<const std::uint8_t *>(message.data()),
                                      message.size()},
        manifest.signature.key_id, manifest.signature.bytes);
}

auto SignatureVerifier::verify_bytes(std::span<const std::uint8_t> message, std::string_view key_id,
                                     std::span<const std::uint8_t> signature) const -> bool {
    const auto found = keys_.find(key_id);
    if (found == keys_.end() || signature.size() != 64U) {
        return false;
    }
    return ::ed25519_verify(signature.data(), message.data(), message.size(),
                            found->second.data()) == 1;
}

} // namespace selfsynth::components
