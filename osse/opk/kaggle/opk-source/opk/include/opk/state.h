#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace opk {

// State chunk layout (little-endian):
//   u32 magic "OPKS" | u16 version | u16 flags | u32 payloadSize | u32 crc32
//   payload...
// The CRC covers the payload only. Header size is 16 bytes.
inline constexpr std::uint32_t kStateMagic = 0x534B504Fu; // bytes 'O','P','K','S'
inline constexpr std::uint16_t kStateVersion = 1;
inline constexpr std::size_t kStateHeaderSize = 16;

// Bounded binary writer. Call finalize() once, then hand bytesWritten() bytes
// to the host. All methods return false (and latch the failure) on overflow.
// Not for the audio thread.
class StateWriter {
  public:
    explicit StateWriter(std::span<std::byte> buffer,
                         std::uint16_t version = kStateVersion) noexcept;

    bool ok() const noexcept { return ok_; }
    bool finalized() const noexcept { return finalized_; }
    std::size_t bytesWritten() const noexcept { return pos_; }

    bool writeU8(std::uint8_t value) noexcept;
    bool writeU16(std::uint16_t value) noexcept;
    bool writeU32(std::uint32_t value) noexcept;
    bool writeU64(std::uint64_t value) noexcept;
    bool writeF32(float value) noexcept;
    bool writeF64(double value) noexcept;
    bool writeBytes(const void* data, std::size_t size) noexcept;
    bool writeString(std::string_view text) noexcept;

    bool finalize() noexcept;

  private:
    bool reserve(std::size_t size) noexcept;

    std::span<std::byte> buffer_;
    std::size_t pos_ = kStateHeaderSize;
    std::uint16_t version_ = kStateVersion;
    bool ok_ = true;
    bool finalized_ = false;
};

// Bounded reader. The constructor validates magic, declared payload size and
// CRC, so ok() is the only check needed before reading fields.
// Not for the audio thread.
class StateReader {
  public:
    explicit StateReader(std::span<const std::byte> data) noexcept;

    bool ok() const noexcept { return ok_; }
    std::uint16_t version() const noexcept { return version_; }
    std::span<const std::byte> payload() const noexcept { return payload_; }
    std::size_t remaining() const noexcept { return payload_.size() - pos_; }

    bool readU8(std::uint8_t& value) noexcept;
    bool readU16(std::uint16_t& value) noexcept;
    bool readU32(std::uint32_t& value) noexcept;
    bool readU64(std::uint64_t& value) noexcept;
    bool readF32(float& value) noexcept;
    bool readF64(double& value) noexcept;
    bool readBytes(void* destination, std::size_t size) noexcept;
    bool readString(std::string_view& text) noexcept;
    bool skip(std::size_t size) noexcept;

  private:
    bool take(std::size_t size, const std::byte*& out) noexcept;

    std::span<const std::byte> payload_;
    std::size_t pos_ = 0;
    std::uint16_t version_ = 0;
    bool ok_ = false;
};

// Standard IEEE CRC-32, exposed for tests and bundle hashing.
std::uint32_t crc32(const void* data, std::size_t size) noexcept;

} // namespace opk
