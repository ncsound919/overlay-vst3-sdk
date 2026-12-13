#include "opk/state.h"

#include <cstring>
#include <limits>

namespace opk {
namespace {

inline void storeU16(std::byte* out, std::uint16_t value) noexcept {
    const std::uint32_t v = value;
    out[0] = static_cast<std::byte>(v & 0xFFu);
    out[1] = static_cast<std::byte>((v >> 8u) & 0xFFu);
}

inline void storeU32(std::byte* out, std::uint32_t value) noexcept {
    for (std::uint32_t i = 0; i < 4; ++i) {
        out[i] = static_cast<std::byte>((value >> (8u * i)) & 0xFFu);
    }
}

inline std::uint16_t loadU16(const std::byte* in) noexcept {
    const std::uint32_t lo = static_cast<std::uint8_t>(in[0]);
    const std::uint32_t hi = static_cast<std::uint8_t>(in[1]);
    return static_cast<std::uint16_t>(lo | (hi << 8u));
}

inline std::uint32_t loadU32(const std::byte* in) noexcept {
    std::uint32_t value = 0;
    for (std::uint32_t i = 0; i < 4; ++i) {
        value |= static_cast<std::uint32_t>(static_cast<std::uint8_t>(in[i])) << (8u * i);
    }
    return value;
}

} // namespace

std::uint32_t crc32(const void* data, std::size_t size) noexcept {
    const auto* bytes = static_cast<const std::uint8_t*>(data);
    std::uint32_t crc = 0xFFFFFFFFu;
    for (std::size_t i = 0; i < size; ++i) {
        crc ^= bytes[i];
        for (std::uint32_t bit = 0; bit < 8; ++bit) {
            crc = (crc >> 1u) ^ (0xEDB88320u & (0u - (crc & 1u)));
        }
    }
    return ~crc;
}

// ---------------------------------------------------------------------------
// StateWriter
// ---------------------------------------------------------------------------

StateWriter::StateWriter(std::span<std::byte> buffer, std::uint16_t version) noexcept
    : buffer_(buffer), version_(version) {
    ok_ = buffer.size() >= kStateHeaderSize;
}

bool StateWriter::reserve(std::size_t size) noexcept {
    if (!ok_ || finalized_) return false;
    if (pos_ > buffer_.size() || size > buffer_.size() - pos_) {
        ok_ = false;
        return false;
    }
    return true;
}

bool StateWriter::writeU8(std::uint8_t value) noexcept {
    if (!reserve(1)) return false;
    buffer_[pos_++] = static_cast<std::byte>(value);
    return true;
}

bool StateWriter::writeU16(std::uint16_t value) noexcept {
    if (!reserve(2)) return false;
    storeU16(buffer_.data() + pos_, value);
    pos_ += 2;
    return true;
}

bool StateWriter::writeU32(std::uint32_t value) noexcept {
    if (!reserve(4)) return false;
    storeU32(buffer_.data() + pos_, value);
    pos_ += 4;
    return true;
}

bool StateWriter::writeU64(std::uint64_t value) noexcept {
    if (!writeU32(static_cast<std::uint32_t>(value & 0xFFFFFFFFull))) return false;
    return writeU32(static_cast<std::uint32_t>(value >> 32u));
}

bool StateWriter::writeF32(float value) noexcept {
    std::uint32_t bits = 0;
    static_assert(sizeof(bits) == sizeof(value), "float must be 32-bit");
    std::memcpy(&bits, &value, sizeof(bits));
    return writeU32(bits);
}

bool StateWriter::writeF64(double value) noexcept {
    std::uint64_t bits = 0;
    static_assert(sizeof(bits) == sizeof(value), "double must be 64-bit");
    std::memcpy(&bits, &value, sizeof(bits));
    return writeU64(bits);
}

bool StateWriter::writeBytes(const void* data, std::size_t size) noexcept {
    if (size == 0) return ok_ && !finalized_;
    if (data == nullptr) return false;
    if (!reserve(size)) return false;
    std::memcpy(buffer_.data() + pos_, data, size);
    pos_ += size;
    return true;
}

bool StateWriter::writeString(std::string_view text) noexcept {
    if (text.size() > std::numeric_limits<std::uint32_t>::max()) return false;
    if (!writeU32(static_cast<std::uint32_t>(text.size()))) return false;
    return writeBytes(text.data(), text.size());
}

bool StateWriter::finalize() noexcept {
    if (!ok_ || finalized_) return false;

    const std::size_t payloadSize = pos_ - kStateHeaderSize;
    if (payloadSize > std::numeric_limits<std::uint32_t>::max()) return false;

    const std::uint32_t checksum = crc32(buffer_.data() + kStateHeaderSize, payloadSize);

    storeU32(buffer_.data(), kStateMagic);
    storeU16(buffer_.data() + 4, version_);
    storeU16(buffer_.data() + 6, 0);
    storeU32(buffer_.data() + 8, static_cast<std::uint32_t>(payloadSize));
    storeU32(buffer_.data() + 12, checksum);

    finalized_ = true;
    return true;
}

// ---------------------------------------------------------------------------
// StateReader
// ---------------------------------------------------------------------------

StateReader::StateReader(std::span<const std::byte> data) noexcept {
    if (data.size() < kStateHeaderSize) return;

    const std::byte* header = data.data();
    if (loadU32(header) != kStateMagic) return;

    version_ = loadU16(header + 4);
    const std::uint32_t payloadSize = loadU32(header + 8);
    const std::uint32_t expectedCrc = loadU32(header + 12);

    if (payloadSize > data.size() - kStateHeaderSize) return;

    const std::span<const std::byte> payload = data.subspan(kStateHeaderSize, payloadSize);
    if (crc32(payload.data(), payload.size()) != expectedCrc) return;

    payload_ = payload;
    pos_ = 0;
    ok_ = true;
}

bool StateReader::take(std::size_t size, const std::byte*& out) noexcept {
    if (!ok_ || size > payload_.size() - pos_) {
        ok_ = false;
        return false;
    }
    out = payload_.data() + pos_;
    pos_ += size;
    return true;
}

bool StateReader::readU8(std::uint8_t& value) noexcept {
    const std::byte* p = nullptr;
    if (!take(1, p)) return false;
    value = static_cast<std::uint8_t>(p[0]);
    return true;
}

bool StateReader::readU16(std::uint16_t& value) noexcept {
    const std::byte* p = nullptr;
    if (!take(2, p)) return false;
    value = loadU16(p);
    return true;
}

bool StateReader::readU32(std::uint32_t& value) noexcept {
    const std::byte* p = nullptr;
    if (!take(4, p)) return false;
    value = loadU32(p);
    return true;
}

bool StateReader::readU64(std::uint64_t& value) noexcept {
    std::uint32_t lo = 0;
    std::uint32_t hi = 0;
    if (!readU32(lo) || !readU32(hi)) return false;
    value = static_cast<std::uint64_t>(lo) | (static_cast<std::uint64_t>(hi) << 32u);
    return true;
}

bool StateReader::readF32(float& value) noexcept {
    std::uint32_t bits = 0;
    if (!readU32(bits)) return false;
    std::memcpy(&value, &bits, sizeof(value));
    return true;
}

bool StateReader::readF64(double& value) noexcept {
    std::uint64_t bits = 0;
    if (!readU64(bits)) return false;
    std::memcpy(&value, &bits, sizeof(value));
    return true;
}

bool StateReader::readBytes(void* destination, std::size_t size) noexcept {
    if (size == 0) return ok_;
    if (destination == nullptr) return false;
    const std::byte* p = nullptr;
    if (!take(size, p)) return false;
    std::memcpy(destination, p, size);
    return true;
}

bool StateReader::readString(std::string_view& text) noexcept {
    std::uint32_t size = 0;
    if (!readU32(size)) return false;
    const std::byte* p = nullptr;
    if (!take(size, p)) return false;
    text = std::string_view(reinterpret_cast<const char*>(p), size);
    return true;
}

bool StateReader::skip(std::size_t size) noexcept {
    const std::byte* p = nullptr;
    return take(size, p);
}

} // namespace opk
