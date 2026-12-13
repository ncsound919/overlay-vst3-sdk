#pragma once

#include "selfsynth/components/manifest.hpp"

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace selfsynth::components {

/// A pinned Ed25519 public key trusted by the host.
struct PublicKey {
    std::string key_id{};
    std::array<std::uint8_t, 32> bytes{};
};

/// Verifies detached Ed25519 signatures against trusted keys. Nothing is
/// trusted until a key is added, so an empty verifier rejects everything.
class SignatureVerifier {
  public:
    void add_trusted_key(const PublicKey &key);
    [[nodiscard]] auto is_trusted(std::string_view key_id) const -> bool;
    [[nodiscard]] auto trusted_key_count() const noexcept -> std::size_t { return keys_.size(); }

    [[nodiscard]] auto verify(const Manifest &manifest) const -> bool;
    [[nodiscard]] auto verify_bytes(std::span<const std::uint8_t> message, std::string_view key_id,
                                    std::span<const std::uint8_t> signature) const -> bool;

  private:
    std::map<std::string, std::array<std::uint8_t, 32>, std::less<>> keys_{};
};

/// Base64 (standard alphabet, padded) used for signatures in JSON.
[[nodiscard]] auto base64_encode(std::span<const std::uint8_t> bytes) -> std::string;
[[nodiscard]] auto base64_decode(std::string_view text) -> std::optional<std::vector<std::uint8_t>>;

/// Signing helpers used by first-party builds and developer mode. The seed is
/// 32 bytes; the public key is derived from it.
[[nodiscard]] auto
ed25519_public_key(std::span<const std::uint8_t, 32> seed) -> std::array<std::uint8_t, 32>;
[[nodiscard]] auto
ed25519_sign(std::span<const std::uint8_t> message,
             std::span<const std::uint8_t, 32> seed) -> std::array<std::uint8_t, 64>;

/// Signs `manifest` over `canonical_manifest_bytes` and stores the signature.
void sign_manifest(Manifest &manifest, std::span<const std::uint8_t, 32> seed, std::string key_id);

} // namespace selfsynth::components
