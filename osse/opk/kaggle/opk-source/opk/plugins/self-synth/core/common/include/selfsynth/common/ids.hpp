#pragma once

#include <cstdint>
#include <functional>

namespace selfsynth::common {

template <typename Tag> class Id {
  public:
    using value_type = std::uint64_t;

    constexpr Id() noexcept = default;
    explicit constexpr Id(value_type value) noexcept : value_(value) {}

    [[nodiscard]] constexpr auto value() const noexcept -> value_type { return value_; }
    [[nodiscard]] constexpr explicit operator bool() const noexcept { return value_ != 0; }

    friend constexpr auto operator==(Id lhs, Id rhs) noexcept -> bool {
        return lhs.value_ == rhs.value_;
    }
    friend constexpr auto operator!=(Id lhs, Id rhs) noexcept -> bool { return !(lhs == rhs); }
    friend constexpr auto operator<(Id lhs, Id rhs) noexcept -> bool {
        return lhs.value_ < rhs.value_;
    }

  private:
    value_type value_{};
};

struct SessionTag;
struct ProgressionTag;

using SessionId = Id<SessionTag>;
using ProgressionId = Id<ProgressionTag>;

} // namespace selfsynth::common

namespace std {

template <typename Tag> struct hash<selfsynth::common::Id<Tag>> {
    [[nodiscard]] auto operator()(selfsynth::common::Id<Tag> id) const noexcept -> std::size_t {
        return std::hash<std::uint64_t>{}(id.value());
    }
};

} // namespace std
