#pragma once

// Small JSON value, parser and writer used by the SuperSynth port for engine
// voice state, keymaps and UI state. Message thread only: parsing allocates.

#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "Support.h"

namespace ss {

class JsonValue {
  public:
    enum class Type { Null, Bool, Number, String, Array, Object };

    JsonValue() = default;
    JsonValue(bool value) : type_(Type::Bool), bool_(value) {}
    JsonValue(double value) : type_(Type::Number), number_(value) {}
    JsonValue(int value) : type_(Type::Number), number_(static_cast<double>(value)) {}
    JsonValue(float value) : type_(Type::Number), number_(static_cast<double>(value)) {}
    JsonValue(const char* value) : type_(Type::String), text_(value == nullptr ? "" : value) {}
    JsonValue(std::string value) : type_(Type::String), text_(std::move(value)) {}
    JsonValue(const String& value) : type_(Type::String), text_(value.str()) {}

    static JsonValue makeArray() {
        JsonValue value;
        value.type_ = Type::Array;
        return value;
    }
    static JsonValue makeObject() {
        JsonValue value;
        value.type_ = Type::Object;
        return value;
    }

    Type type() const noexcept { return type_; }
    bool isNull() const noexcept { return type_ == Type::Null; }
    bool isBool() const noexcept { return type_ == Type::Bool; }
    bool isNumber() const noexcept { return type_ == Type::Number; }
    bool isString() const noexcept { return type_ == Type::String; }
    bool isArray() const noexcept { return type_ == Type::Array; }
    bool isObject() const noexcept { return type_ == Type::Object; }

    bool toBool() const noexcept {
        switch (type_) {
            case Type::Bool: return bool_;
            case Type::Number: return number_ != 0.0;
            case Type::String: return text_ == "true" || text_ == "on" || text_ == "yes";
            default: return false;
        }
    }
    double toNumber() const noexcept {
        switch (type_) {
            case Type::Number: return number_;
            case Type::Bool: return bool_ ? 1.0 : 0.0;
            case Type::String: {
                try {
                    return std::stod(text_);
                } catch (...) {
                    return 0.0;
                }
            }
            default: return 0.0;
        }
    }
    float toFloat() const noexcept { return static_cast<float>(toNumber()); }
    int toInt() const noexcept { return static_cast<int>(std::lround(toNumber())); }
    const std::string& toString() const noexcept { return text_; }

    // Array access.
    std::size_t size() const noexcept {
        return type_ == Type::Array ? array_.size() : (type_ == Type::Object ? object_.size() : 0);
    }
    const JsonValue& operator[](std::size_t index) const noexcept { return array_[index]; }

    // Object access. Missing keys return a shared null value.
    const JsonValue& get(std::string_view key) const noexcept {
        if (type_ == Type::Object) {
            for (const auto& member : object_)
                if (member.first == key) return member.second;
        }
        static const JsonValue kNull;
        return kNull;
    }
    bool has(std::string_view key) const noexcept {
        if (type_ != Type::Object) return false;
        for (const auto& member : object_)
            if (member.first == key) return true;
        return false;
    }
    const std::vector<JsonValue>& items() const noexcept { return array_; }
    const std::vector<std::pair<std::string, JsonValue>>& members() const noexcept {
        return object_;
    }

    JsonValue& add(JsonValue value) {
        array_.push_back(std::move(value));
        return array_.back();
    }
    JsonValue& set(std::string key, JsonValue value) {
        for (auto& member : object_) {
            if (member.first == key) {
                member.second = std::move(value);
                return member.second;
            }
        }
        object_.emplace_back(std::move(key), std::move(value));
        return object_.back().second;
    }

    // Convenience readers that mirror the juce::var calls in the original.
    float floatOr(std::string_view key, float fallback) const {
        const JsonValue& v = get(key);
        return v.isNull() ? fallback : v.toFloat();
    }
    int intOr(std::string_view key, int fallback) const {
        const JsonValue& v = get(key);
        return v.isNull() ? fallback : v.toInt();
    }
    bool boolOr(std::string_view key, bool fallback) const {
        const JsonValue& v = get(key);
        return v.isNull() ? fallback : v.toBool();
    }
    std::string stringOr(std::string_view key, std::string fallback = {}) const {
        const JsonValue& v = get(key);
        return v.isNull() ? std::move(fallback) : v.toString();
    }

    static JsonValue parse(std::string_view text) {
        Parser parser{text};
        JsonValue value = parser.parseValue();
        parser.skipWhitespace();
        return value;
    }

    std::string serialize() const {
        std::string out;
        writeTo(out);
        return out;
    }

    void writeTo(std::string& out) const {
        switch (type_) {
            case Type::Null: out += "null"; break;
            case Type::Bool: out += bool_ ? "true" : "false"; break;
            case Type::Number: {
                if (std::isfinite(number_) && number_ == std::floor(number_) &&
                    std::abs(number_) < 1.0e15) {
                    out += std::to_string(static_cast<long long>(number_));
                } else if (std::isfinite(number_)) {
                    char buffer[64];
                    std::snprintf(buffer, sizeof(buffer), "%.9g", number_);
                    out += buffer;
                } else {
                    out += "0";
                }
                break;
            }
            case Type::String: writeString(out, text_); break;
            case Type::Array: {
                out += '[';
                for (std::size_t i = 0; i < array_.size(); ++i) {
                    if (i != 0) out += ',';
                    array_[i].writeTo(out);
                }
                out += ']';
                break;
            }
            case Type::Object: {
                out += '{';
                for (std::size_t i = 0; i < object_.size(); ++i) {
                    if (i != 0) out += ',';
                    writeString(out, object_[i].first);
                    out += ':';
                    object_[i].second.writeTo(out);
                }
                out += '}';
                break;
            }
        }
    }

  private:
    static void writeString(std::string& out, const std::string& text) {
        out += '"';
        for (const char c : text) {
            switch (c) {
                case '"': out += "\\\""; break;
                case '\\': out += "\\\\"; break;
                case '\n': out += "\\n"; break;
                case '\r': out += "\\r"; break;
                case '\t': out += "\\t"; break;
                default:
                    if (static_cast<unsigned char>(c) < 0x20) out += ' ';
                    else out += c;
                    break;
            }
        }
        out += '"';
    }

    struct Parser {
        std::string_view text;
        std::size_t pos = 0;

        void skipWhitespace() {
            while (pos < text.size() &&
                   std::isspace(static_cast<unsigned char>(text[pos])))
                ++pos;
        }
        bool consume(char c) {
            skipWhitespace();
            if (pos < text.size() && text[pos] == c) {
                ++pos;
                return true;
            }
            return false;
        }
        JsonValue parseValue() {
            skipWhitespace();
            if (pos >= text.size()) return JsonValue();
            switch (text[pos]) {
                case '{': return parseObject();
                case '[': return parseArray();
                case '"': return JsonValue(parseString());
                case 't':
                    if (text.substr(pos, 4) == "true") {
                        pos += 4;
                        return JsonValue(true);
                    }
                    break;
                case 'f':
                    if (text.substr(pos, 5) == "false") {
                        pos += 5;
                        return JsonValue(false);
                    }
                    break;
                case 'n':
                    if (text.substr(pos, 4) == "null") {
                        pos += 4;
                        return JsonValue();
                    }
                    break;
                default: break;
            }
            return parseNumber();
        }
        JsonValue parseObject() {
            JsonValue value = JsonValue::makeObject();
            if (!consume('{')) return value;
            if (consume('}')) return value;
            while (pos < text.size()) {
                skipWhitespace();
                if (pos >= text.size() || text[pos] != '"') break;
                std::string key = parseString();
                if (!consume(':')) break;
                value.set(std::move(key), parseValue());
                if (!consume(',')) break;
            }
            consume('}');
            return value;
        }
        JsonValue parseArray() {
            JsonValue value = JsonValue::makeArray();
            if (!consume('[')) return value;
            if (consume(']')) return value;
            while (pos < text.size()) {
                value.add(parseValue());
                if (!consume(',')) break;
            }
            consume(']');
            return value;
        }
        std::string parseString() {
            std::string out;
            if (pos >= text.size() || text[pos] != '"') return out;
            ++pos;
            while (pos < text.size()) {
                const char c = text[pos++];
                if (c == '"') break;
                if (c != '\\') {
                    out += c;
                    continue;
                }
                if (pos >= text.size()) break;
                const char escape = text[pos++];
                switch (escape) {
                    case 'n': out += '\n'; break;
                    case 'r': out += '\r'; break;
                    case 't': out += '\t'; break;
                    case 'b': out += '\b'; break;
                    case 'f': out += '\f'; break;
                    case 'u': {
                        // Keep it simple: decode BMP code points as UTF-8.
                        if (pos + 4 <= text.size()) {
                            unsigned code = 0;
                            for (int i = 0; i < 4; ++i) {
                                const char h = text[pos + static_cast<std::size_t>(i)];
                                code <<= 4;
                                if (h >= '0' && h <= '9') code |= static_cast<unsigned>(h - '0');
                                else if (h >= 'a' && h <= 'f') code |= static_cast<unsigned>(h - 'a' + 10);
                                else if (h >= 'A' && h <= 'F') code |= static_cast<unsigned>(h - 'A' + 10);
                            }
                            pos += 4;
                            if (code < 0x80) {
                                out += static_cast<char>(code);
                            } else if (code < 0x800) {
                                out += static_cast<char>(0xC0 | (code >> 6));
                                out += static_cast<char>(0x80 | (code & 0x3F));
                            } else {
                                out += static_cast<char>(0xE0 | (code >> 12));
                                out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
                                out += static_cast<char>(0x80 | (code & 0x3F));
                            }
                        }
                        break;
                    }
                    default: out += escape; break;
                }
            }
            return out;
        }
        JsonValue parseNumber() {
            skipWhitespace();
            const std::size_t start = pos;
            if (pos < text.size() && (text[pos] == '-' || text[pos] == '+')) ++pos;
            while (pos < text.size() &&
                   (std::isdigit(static_cast<unsigned char>(text[pos])) || text[pos] == '.' ||
                    text[pos] == 'e' || text[pos] == 'E' || text[pos] == '+' || text[pos] == '-'))
                ++pos;
            if (pos == start) return JsonValue();
            try {
                return JsonValue(std::stod(std::string(text.substr(start, pos - start))));
            } catch (...) {
                return JsonValue();
            }
        }
    };

    Type type_ = Type::Null;
    bool bool_ = false;
    double number_ = 0.0;
    std::string text_;
    std::vector<JsonValue> array_;
    std::vector<std::pair<std::string, JsonValue>> object_;
};

} // namespace ss
