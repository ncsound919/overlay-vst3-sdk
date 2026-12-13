#pragma once

#include <cctype>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <map>
#include <string>
#include <variant>
#include <vector>

namespace mpc3000::json {

struct Value;
using Array = std::vector<Value>;
using Object = std::map<std::string, Value>;
struct Null {};
using Variant = std::variant<Null, bool, double, std::string, Array, Object>;

struct Value : Variant {
  using Variant::Variant;
  using Variant::operator=;

  bool isNull() const { return std::holds_alternative<Null>(*this); }
  bool isBool() const { return std::holds_alternative<bool>(*this); }
  bool isNumber() const { return std::holds_alternative<double>(*this); }
  bool isString() const { return std::holds_alternative<std::string>(*this); }
  bool isArray() const { return std::holds_alternative<Array>(*this); }
  bool isObject() const { return std::holds_alternative<Object>(*this); }

  const bool* asBool() const { return std::get_if<bool>(this); }
  const double* asNumber() const { return std::get_if<double>(this); }
  const std::string* asString() const { return std::get_if<std::string>(this); }
  const Array* asArray() const { return std::get_if<Array>(this); }
  const Object* asObject() const { return std::get_if<Object>(this); }

  const Value* get(const std::string& key) const {
    auto* o = asObject();
    if (!o) return nullptr;
    auto it = o->find(key);
    return it == o->end() ? nullptr : &it->second;
  }
  const Value* at(size_t i) const {
    auto* a = asArray();
    if (!a || i >= a->size()) return nullptr;
    return &(*a)[i];
  }
  std::string stringOr(const std::string& def = {}) const { auto* v = asString(); return v ? *v : def; }
  // Non-finite numbers (inf/nan, e.g. 1e999) fall back to `def`, never propagate.
  double numberOr(double def = 0.0) const {
    auto* v = asNumber();
    if (!v || !std::isfinite(*v)) return def;
    return *v;
  }
  int intOr(int def = 0) const {
    auto* v = asNumber();
    if (!v || !std::isfinite(*v)) return def;
    const double d = *v;
    if (d >= (double)std::numeric_limits<int>::max()) return std::numeric_limits<int>::max();
    if (d <= (double)std::numeric_limits<int>::min()) return std::numeric_limits<int>::min();
    return int(d);
  }
  bool boolOr(bool def = false) const { auto* v = asBool(); return v ? *v : def; }
};

struct Parser {
  const std::string& s;
  size_t i = 0;
  std::string error;
  size_t depth = 0;
  // Cap nesting so adversarial JSON can't exhaust the call stack.
  static constexpr size_t kMaxDepth = 256;

  explicit Parser(const std::string& s) : s(s) {}

  void skipWs() { while (i < s.size() && std::isspace((unsigned char)s[i])) ++i; }
  bool fail(const std::string& msg) { if (error.empty()) { error = msg + " at " + std::to_string(i); } return false; }

  bool parseValue(Value& out) {
    skipWs();
    if (i >= s.size()) return fail("unexpected end");
    char ch = s[i];
    if (ch == '"') { std::string v; if (!parseString(v)) return false; out = v; return true; }
    if (ch == '{') {
      if (++depth > kMaxDepth) { --depth; return fail("max nesting depth exceeded"); }
      bool ok = parseObject(out); --depth; return ok;
    }
    if (ch == '[') {
      if (++depth > kMaxDepth) { --depth; return fail("max nesting depth exceeded"); }
      bool ok = parseArray(out); --depth; return ok;
    }
    if (ch == 't') { if (s.compare(i, 4, "true") == 0) { i += 4; out = true; return true; } return fail("invalid literal"); }
    if (ch == 'f') { if (s.compare(i, 5, "false") == 0) { i += 5; out = false; return true; } return fail("invalid literal"); }
    if (ch == 'n') { if (s.compare(i, 4, "null") == 0) { i += 4; out = Null{}; return true; } return fail("invalid literal"); }
    if (ch == '-' || (ch >= '0' && ch <= '9')) { double n; if (!parseNumber(n)) return false; out = n; return true; }
    return fail("unexpected char");
  }

  bool parseString(std::string& out) {
    skipWs();
    if (i >= s.size() || s[i] != '"') return fail("expected string");
    ++i; out.clear();
    while (i < s.size()) {
      char ch = s[i++];
      if (ch == '"') return true;
      if (ch == '\\') {
        if (i >= s.size()) return fail("bad escape");
        char esc = s[i++];
        switch (esc) {
          case '"': out.push_back('"'); break;
          case '\\': out.push_back('\\'); break;
          case '/': out.push_back('/'); break;
          case 'b': out.push_back('\b'); break;
          case 'f': out.push_back('\f'); break;
          case 'n': out.push_back('\n'); break;
          case 'r': out.push_back('\r'); break;
          case 't': out.push_back('\t'); break;
          case 'u': {
            auto readHex4 = [&](unsigned& value) -> bool {
              value = 0;
              for (int k = 0; k < 4; ++k) {
                if (i >= s.size()) return false;
                char h = s[i]; value <<= 4;
                if (h >= '0' && h <= '9') value |= unsigned(h - '0');
                else if (h >= 'a' && h <= 'f') value |= unsigned(h - 'a' + 10);
                else if (h >= 'A' && h <= 'F') value |= unsigned(h - 'A' + 10);
                else return false;
                ++i;
              }
              return true;
            };
            unsigned code = 0;
            if (!readHex4(code)) return fail("bad unicode escape");

            // Combine valid UTF-16 surrogate pairs; reject lone/unpaired ones.
            if (code >= 0xD800u && code <= 0xDBFFu) {
              if (i + 1 >= s.size() || s[i] != '\\' || s[i + 1] != 'u')
                return fail("unpaired high surrogate");
              i += 2;
              unsigned low = 0;
              if (!readHex4(low) || low < 0xDC00u || low > 0xDFFFu)
                return fail("bad low surrogate");
              code = 0x10000u + ((code - 0xD800u) << 10) + (low - 0xDC00u);
            } else if (code >= 0xDC00u && code <= 0xDFFFu) {
              return fail("unpaired low surrogate");
            }

            if (code <= 0x7F) out.push_back(char(code));
            else if (code <= 0x7FF) { out.push_back(char(0xC0 | (code >> 6))); out.push_back(char(0x80 | (code & 0x3F))); }
            else if (code <= 0xFFFF) { out.push_back(char(0xE0 | (code >> 12))); out.push_back(char(0x80 | ((code >> 6) & 0x3F))); out.push_back(char(0x80 | (code & 0x3F))); }
            else { out.push_back(char(0xF0 | (code >> 18))); out.push_back(char(0x80 | ((code >> 12) & 0x3F))); out.push_back(char(0x80 | ((code >> 6) & 0x3F))); out.push_back(char(0x80 | (code & 0x3F))); }
            break;
          }
          default: return fail("bad escape");
        }
      } else {
        if (static_cast<unsigned char>(ch) < 0x20) return fail("control character in string");
        out.push_back(ch);
      }
    }
    return fail("unterminated string");
  }

  bool parseNumber(double& out) {
    skipWs();
    size_t start = i;
    if (i < s.size() && s[i] == '-') ++i;
    if (i >= s.size()) return fail("bad number");
    if (s[i] == '0') { ++i; }
    else if (s[i] >= '1' && s[i] <= '9') { while (i < s.size() && std::isdigit((unsigned char)s[i])) ++i; }
    else return fail("bad number");
    if (i < s.size() && s[i] == '.') { ++i; if (i >= s.size() || !std::isdigit((unsigned char)s[i])) return fail("bad number"); while (i < s.size() && std::isdigit((unsigned char)s[i])) ++i; }
    if (i < s.size() && (s[i] == 'e' || s[i] == 'E')) { ++i; if (i < s.size() && (s[i] == '+' || s[i] == '-')) ++i; if (i >= s.size() || !std::isdigit((unsigned char)s[i])) return fail("bad number"); while (i < s.size() && std::isdigit((unsigned char)s[i])) ++i; }
    out = std::strtod(s.c_str() + start, nullptr);
    // Reject out-of-range numbers (HUGE_VAL/inf) instead of propagating inf.
    if (!std::isfinite(out)) return fail("number out of range");
    return true;
  }

  bool parseArray(Value& out) {
    skipWs(); if (i >= s.size() || s[i] != '[') return fail("expected ["); ++i;
    Array arr; skipWs();
    if (i < s.size() && s[i] == ']') { ++i; out = std::move(arr); return true; }
    while (i < s.size()) {
      Value v; if (!parseValue(v)) return false; arr.push_back(std::move(v));
      skipWs(); if (i < s.size() && s[i] == ']') { ++i; out = std::move(arr); return true; }
      if (i >= s.size() || s[i] != ',') return fail("expected , or ]"); ++i;
    }
    return fail("unterminated array");
  }

  bool parseObject(Value& out) {
    skipWs(); if (i >= s.size() || s[i] != '{') return fail("expected {"); ++i;
    Object obj; skipWs();
    if (i < s.size() && s[i] == '}') { ++i; out = std::move(obj); return true; }
    while (i < s.size()) {
      std::string key; if (!parseString(key)) return false;
      skipWs(); if (i >= s.size() || s[i] != ':') return fail("expected :"); ++i;
      Value v; if (!parseValue(v)) return false; obj[std::move(key)] = std::move(v);
      skipWs(); if (i < s.size() && s[i] == '}') { ++i; out = std::move(obj); return true; }
      if (i >= s.size() || s[i] != ',') return fail("expected , or }"); ++i;
    }
    return fail("unterminated object");
  }
};

inline bool parse(const std::string& text, Value& out, std::string* err = nullptr) {
  Parser p(text);
  if (!p.parseValue(out)) { if (err) *err = p.error; return false; }
  p.skipWs();
  if (p.i != text.size()) { if (err) *err = "trailing content at " + std::to_string(p.i); return false; }
  return true;
}

} // namespace mpc3000::json
