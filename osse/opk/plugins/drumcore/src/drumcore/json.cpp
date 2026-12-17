#include "drum/json.h"

#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>

namespace drum {
namespace {

[[noreturn]] void fail(const std::string& message, std::size_t pos) {
  throw std::runtime_error("json: " + message + " at byte " + std::to_string(pos));
}

void appendUtf8(std::string& out, uint32_t cp) {
  if (cp <= 0x7f) {
    out.push_back(static_cast<char>(cp));
  } else if (cp <= 0x7ff) {
    out.push_back(static_cast<char>(0xc0 | (cp >> 6)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
  } else if (cp <= 0xffff) {
    out.push_back(static_cast<char>(0xe0 | (cp >> 12)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3f)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
  } else {
    out.push_back(static_cast<char>(0xf0 | (cp >> 18)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3f)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3f)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
  }
}

void appendEscaped(std::string& out, const std::string& s) {
  out.push_back('"');
  for (const char ch : s) {
    switch (ch) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (static_cast<unsigned char>(ch) < 0x20) {
          static const char* hex = "0123456789abcdef";
          out += "\\u00";
          out.push_back(hex[(ch >> 4) & 0xf]);
          out.push_back(hex[ch & 0xf]);
        } else {
          out.push_back(ch);
        }
    }
  }
  out.push_back('"');
}

class Parser {
 public:
  explicit Parser(const std::string& text) : s_(text) {}

  Json parse() {
    skipWs();
    Json v = parseValue();
    skipWs();
    if (p_ != s_.size()) fail("trailing characters", p_);
    return v;
  }

 private:
  void skipWs() {
    while (p_ < s_.size()) {
      const char c = s_[p_];
      if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
        ++p_;
      } else {
        break;
      }
    }
  }

  bool consume(char c) {
    if (p_ < s_.size() && s_[p_] == c) {
      ++p_;
      return true;
    }
    return false;
  }

  Json parseValue() {
    if (p_ >= s_.size()) fail("unexpected end", p_);
    const char c = s_[p_];
    if (c == '{') return parseObject();
    if (c == '[') return parseArray();
    if (c == '"') return Json(parseString());
    if (c == 't' || c == 'f') return parseBool();
    if (c == 'n') return parseNull();
    if (c == '-' || (c >= '0' && c <= '9')) return parseNumber();
    fail("unexpected character", p_);
  }

  Json parseObject() {
    ++p_;  // {
    Json obj;
    obj.obj();  // force object type
    skipWs();
    if (consume('}')) return obj;
    while (true) {
      skipWs();
      if (p_ >= s_.size() || s_[p_] != '"') fail("expected object key", p_);
      std::string key = parseString();
      skipWs();
      if (!consume(':')) fail("expected ':'", p_);
      skipWs();
      obj[key] = parseValue();
      skipWs();
      if (consume('}')) return obj;
      if (!consume(',')) fail("expected ',' or '}'", p_);
    }
  }

  Json parseArray() {
    ++p_;  // [
    Json arr;
    arr.arr();
    skipWs();
    if (consume(']')) return arr;
    while (true) {
      skipWs();
      arr.push(parseValue());
      skipWs();
      if (consume(']')) return arr;
      if (!consume(',')) fail("expected ',' or ']'", p_);
    }
  }

  std::string parseString() {
    if (!consume('"')) fail("expected string", p_);
    std::string out;
    while (p_ < s_.size()) {
      const unsigned char c = static_cast<unsigned char>(s_[p_++]);
      if (c == '"') return out;
      if (c == '\\') {
        if (p_ >= s_.size()) fail("bad escape", p_);
        const char e = s_[p_++];
        switch (e) {
          case '"': out.push_back('"'); break;
          case '\\': out.push_back('\\'); break;
          case '/': out.push_back('/'); break;
          case 'b': out.push_back('\b'); break;
          case 'f': out.push_back('\f'); break;
          case 'n': out.push_back('\n'); break;
          case 'r': out.push_back('\r'); break;
          case 't': out.push_back('\t'); break;
          case 'u': {
            uint32_t cp = parseHex4();
            if (cp >= 0xd800 && cp <= 0xdbff && p_ + 1 < s_.size() && s_[p_] == '\\' &&
                s_[p_ + 1] == 'u') {
              p_ += 2;
              const uint32_t lo = parseHex4();
              if (lo >= 0xdc00 && lo <= 0xdfff) {
                cp = 0x10000 + ((cp - 0xd800) << 10) + (lo - 0xdc00);
              }
            }
            appendUtf8(out, cp);
            break;
          }
          default: fail("bad escape", p_);
        }
      } else {
        out.push_back(static_cast<char>(c));
      }
    }
    fail("unterminated string", p_);
  }

  uint32_t parseHex4() {
    uint32_t v = 0;
    for (int i = 0; i < 4; ++i) {
      if (p_ >= s_.size()) fail("short \\u escape", p_);
      const char c = s_[p_++];
      v <<= 4;
      if (c >= '0' && c <= '9') {
        v |= static_cast<uint32_t>(c - '0');
      } else if (c >= 'a' && c <= 'f') {
        v |= static_cast<uint32_t>(c - 'a' + 10);
      } else if (c >= 'A' && c <= 'F') {
        v |= static_cast<uint32_t>(c - 'A' + 10);
      } else {
        fail("bad hex digit", p_);
      }
    }
    return v;
  }

  Json parseNumber() {
    const std::size_t start = p_;
    if (consume('-')) {
    }
    while (p_ < s_.size() && s_[p_] >= '0' && s_[p_] <= '9') ++p_;
    if (p_ < s_.size() && s_[p_] == '.') {
      ++p_;
      while (p_ < s_.size() && s_[p_] >= '0' && s_[p_] <= '9') ++p_;
    }
    if (p_ < s_.size() && (s_[p_] == 'e' || s_[p_] == 'E')) {
      ++p_;
      if (p_ < s_.size() && (s_[p_] == '+' || s_[p_] == '-')) ++p_;
      while (p_ < s_.size() && s_[p_] >= '0' && s_[p_] <= '9') ++p_;
    }
    if (p_ == start) fail("bad number", start);

    double value = 0.0;
    const char* first = s_.data() + start;
    const char* last = s_.data() + p_;
    const auto result = std::from_chars(first, last, value);
    if (result.ec != std::errc() || result.ptr != last) fail("bad number", start);
    return Json(value);
  }

  Json parseBool() {
    if (s_.compare(p_, 4, "true") == 0) {
      p_ += 4;
      return Json(true);
    }
    if (s_.compare(p_, 5, "false") == 0) {
      p_ += 5;
      return Json(false);
    }
    fail("bad literal", p_);
  }

  Json parseNull() {
    if (s_.compare(p_, 4, "null") == 0) {
      p_ += 4;
      return Json();
    }
    fail("bad literal", p_);
  }

  const std::string& s_;
  std::size_t p_ = 0;
};

}  // namespace

Json::Array& Json::arr() {
  if (type_ != Type::Array) {
    type_ = Type::Array;
    arr_.clear();
    obj_.clear();
    str_.clear();
  }
  return arr_;
}

Json::Object& Json::obj() {
  if (type_ != Type::Object) {
    type_ = Type::Object;
    obj_.clear();
    arr_.clear();
    str_.clear();
  }
  return obj_;
}

const Json::Array& Json::arr() const {
  if (type_ != Type::Array) throw std::runtime_error("json: not an array");
  return arr_;
}

const Json::Object& Json::obj() const {
  if (type_ != Type::Object) throw std::runtime_error("json: not an object");
  return obj_;
}

std::size_t Json::size() const {
  if (type_ == Type::Array) return arr_.size();
  if (type_ == Type::Object) return obj_.size();
  return 0;
}

const Json* Json::find(const std::string& key) const {
  if (type_ != Type::Object) return nullptr;
  for (const auto& member : obj_) {
    if (member.first == key) return &member.second;
  }
  return nullptr;
}

Json& Json::operator[](const std::string& key) {
  obj();
  for (auto& member : obj_) {
    if (member.first == key) return member.second;
  }
  obj_.emplace_back(key, Json());
  return obj_.back().second;
}

Json& Json::operator[](std::size_t index) {
  arr();
  if (index >= arr_.size()) arr_.resize(index + 1);
  return arr_[index];
}

const Json& Json::at(const std::string& key) const {
  if (const Json* v = find(key)) return *v;
  throw std::runtime_error("json: missing key '" + key + "'");
}

Json& Json::push(Json value) {
  arr();
  arr_.push_back(std::move(value));
  return arr_.back();
}

std::string Json::dump(int indent) const {
  std::string out;
  dumpTo(out, indent, 0);
  out.push_back('\n');
  return out;
}

void Json::dumpTo(std::string& out, int indent, int depth) const {
  const bool pretty = indent > 0;
  switch (type_) {
    case Type::Null:
      out += "null";
      break;
    case Type::Bool:
      out += bool_ ? "true" : "false";
      break;
    case Type::Number: {
      if (!std::isfinite(num_)) {
        out += "null";  // JSON has no NaN/Infinity; never disguise them as real zeros.
        break;
      }
      char buf[64];
      const auto result = std::to_chars(buf, buf + sizeof buf, num_);
      out.append(buf, result.ptr);
      break;
    }
    case Type::String:
      appendEscaped(out, str_);
      break;
    case Type::Array: {
      if (arr_.empty()) {
        out += "[]";
        break;
      }
      bool inlineArray = arr_.size() <= 32;
      for (const auto& v : arr_) {
        if (!v.isNumber() && !v.isBool()) inlineArray = false;
      }
      out.push_back('[');
      for (std::size_t i = 0; i < arr_.size(); ++i) {
        if (i) out += inlineArray ? ", " : ",";
        if (!inlineArray && pretty) {
          out.push_back('\n');
          out.append(static_cast<std::size_t>((depth + 1) * indent), ' ');
        }
        arr_[i].dumpTo(out, indent, depth + 1);
      }
      if (!inlineArray && pretty) {
        out.push_back('\n');
        out.append(static_cast<std::size_t>(depth * indent), ' ');
      }
      out.push_back(']');
      break;
    }
    case Type::Object: {
      if (obj_.empty()) {
        out += "{}";
        break;
      }
      out.push_back('{');
      for (std::size_t i = 0; i < obj_.size(); ++i) {
        if (i) out.push_back(',');
        if (pretty) {
          out.push_back('\n');
          out.append(static_cast<std::size_t>((depth + 1) * indent), ' ');
        }
        appendEscaped(out, obj_[i].first);
        out += pretty ? ": " : ":";
        obj_[i].second.dumpTo(out, indent, depth + 1);
      }
      if (pretty) {
        out.push_back('\n');
        out.append(static_cast<std::size_t>(depth * indent), ' ');
      }
      out.push_back('}');
      break;
    }
  }
}

Json Json::parse(const std::string& text) { return Parser(text).parse(); }

}  // namespace drum
