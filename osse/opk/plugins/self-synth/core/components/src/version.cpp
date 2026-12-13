#include "selfsynth/components/version.hpp"

#include <cctype>
#include <charconv>
#include <string>
#include <vector>

namespace selfsynth::components {
namespace {

auto parse_number(std::string_view text, std::size_t &index) -> std::optional<int> {
    const auto start = index;
    while (index < text.size() && std::isdigit(static_cast<unsigned char>(text[index])) != 0) {
        ++index;
    }
    if (index == start) {
        return std::nullopt;
    }
    int value = 0;
    const auto result = std::from_chars(text.data() + start, text.data() + index, value);
    if (result.ec != std::errc{} || result.ptr != text.data() + index || value < 0) {
        return std::nullopt;
    }
    return value;
}

auto is_separator(char character) noexcept -> bool {
    return character == ',' || std::isspace(static_cast<unsigned char>(character)) != 0;
}

/// Parse-time operator, including the two shorthand forms that expand into
/// comparator pairs.
enum class TokenOp { equal, greater, greater_equal, less, less_equal, caret, tilde };

auto to_comparator_op(TokenOp op) -> VersionRange::Op {
    switch (op) {
    case TokenOp::equal:
        return VersionRange::Op::equal;
    case TokenOp::greater:
        return VersionRange::Op::greater;
    case TokenOp::greater_equal:
        return VersionRange::Op::greater_equal;
    case TokenOp::less:
        return VersionRange::Op::less;
    case TokenOp::less_equal:
        return VersionRange::Op::less_equal;
    case TokenOp::caret:
    case TokenOp::tilde:
        return VersionRange::Op::greater_equal;
    }
    return VersionRange::Op::equal;
}

} // namespace

auto Version::parse(std::string_view text) -> std::optional<Version> {
    if (text.empty()) {
        return std::nullopt;
    }

    Version version;
    std::size_t index = 0;
    const auto major = parse_number(text, index);
    if (!major.has_value()) {
        return std::nullopt;
    }
    version.major = *major;

    if (index < text.size() && text[index] == '.') {
        ++index;
        const auto minor = parse_number(text, index);
        if (!minor.has_value()) {
            return std::nullopt;
        }
        version.minor = *minor;

        if (index < text.size() && text[index] == '.') {
            ++index;
            const auto patch = parse_number(text, index);
            if (!patch.has_value()) {
                return std::nullopt;
            }
            version.patch = *patch;
        }
    }

    if (index != text.size()) {
        return std::nullopt;
    }
    return version;
}

auto Version::to_string() const -> std::string {
    return std::to_string(major) + "." + std::to_string(minor) + "." + std::to_string(patch);
}

auto Version::compare(const Version &other) const noexcept -> int {
    if (major != other.major) {
        return major < other.major ? -1 : 1;
    }
    if (minor != other.minor) {
        return minor < other.minor ? -1 : 1;
    }
    if (patch != other.patch) {
        return patch < other.patch ? -1 : 1;
    }
    return 0;
}

auto VersionRange::parse(std::string_view text) -> std::optional<VersionRange> {
    VersionRange range;
    std::size_t index = 0;
    bool saw_token = false;

    while (index < text.size()) {
        while (index < text.size() && is_separator(text[index])) {
            ++index;
        }
        if (index >= text.size()) {
            break;
        }

        const auto start = index;
        while (index < text.size() && !is_separator(text[index])) {
            ++index;
        }
        const auto token = text.substr(start, index - start);
        saw_token = true;

        if (token == "*") {
            continue;
        }

        auto op = TokenOp::equal;
        std::string_view version_text = token;

        if (token.size() > 2 && token.substr(0, 2) == ">=") {
            op = TokenOp::greater_equal;
            version_text = token.substr(2);
        } else if (token.size() > 2 && token.substr(0, 2) == "<=") {
            op = TokenOp::less_equal;
            version_text = token.substr(2);
        } else if (token.size() > 1 && token[0] == '>') {
            op = TokenOp::greater;
            version_text = token.substr(1);
        } else if (token.size() > 1 && token[0] == '<') {
            op = TokenOp::less;
            version_text = token.substr(1);
        } else if (token.size() > 1 && token[0] == '=') {
            op = TokenOp::equal;
            version_text = token.substr(1);
        } else if (token.size() > 1 && token[0] == '^') {
            op = TokenOp::caret;
            version_text = token.substr(1);
        } else if (token.size() > 1 && token[0] == '~') {
            op = TokenOp::tilde;
            version_text = token.substr(1);
        }

        const auto version = Version::parse(version_text);
        if (!version.has_value()) {
            return std::nullopt;
        }

        if (op == TokenOp::caret) {
            range.comparators_.push_back(Comparator{Op::greater_equal, *version});
            const auto upper = version->major > 0 ? Version{version->major + 1, 0, 0}
                                                  : Version{0, version->minor + 1, 0};
            range.comparators_.push_back(Comparator{Op::less, upper});
        } else if (op == TokenOp::tilde) {
            range.comparators_.push_back(Comparator{Op::greater_equal, *version});
            range.comparators_.push_back(
                Comparator{Op::less, Version{version->major, version->minor + 1, 0}});
        } else {
            range.comparators_.push_back(Comparator{to_comparator_op(op), *version});
        }
    }

    if (!saw_token) {
        return std::nullopt;
    }
    return range;
}

auto VersionRange::contains(const Version &version) const noexcept -> bool {
    for (const auto &comparator : comparators_) {
        const auto comparison = version.compare(comparator.version);
        switch (comparator.op) {
        case Op::equal:
            if (comparison != 0) {
                return false;
            }
            break;
        case Op::greater:
            if (comparison <= 0) {
                return false;
            }
            break;
        case Op::greater_equal:
            if (comparison < 0) {
                return false;
            }
            break;
        case Op::less:
            if (comparison >= 0) {
                return false;
            }
            break;
        case Op::less_equal:
            if (comparison > 0) {
                return false;
            }
            break;
        }
    }
    return true;
}

auto VersionRange::to_string() const -> std::string {
    if (comparators_.empty()) {
        return "*";
    }
    std::string out;
    for (const auto &comparator : comparators_) {
        if (!out.empty()) {
            out.push_back(' ');
        }
        switch (comparator.op) {
        case Op::equal:
            out += "=";
            break;
        case Op::greater:
            out += ">";
            break;
        case Op::greater_equal:
            out += ">=";
            break;
        case Op::less:
            out += "<";
            break;
        case Op::less_equal:
            out += "<=";
            break;
        }
        out += comparator.version.to_string();
    }
    return out;
}

} // namespace selfsynth::components
