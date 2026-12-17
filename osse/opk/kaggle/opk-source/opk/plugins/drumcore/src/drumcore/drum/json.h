// drum/json.h - minimal, dependency-free JSON for patches, rules and reports.
//
// Objects keep insertion order so dumped files read the way they were built.
// Numbers are written with shortest round-trip formatting via std::to_chars.
#pragma once

#include <cstddef>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace drum {

class Json {
 public:
  enum class Type { Null, Bool, Number, String, Array, Object };
  using Array = std::vector<Json>;
  using Object = std::vector<std::pair<std::string, Json>>;

  Json() = default;
  Json(std::nullptr_t) {}
  Json(bool v) : type_(Type::Bool), bool_(v) {}
  Json(double v) : type_(Type::Number), num_(v) {}
  Json(int v) : type_(Type::Number), num_(static_cast<double>(v)) {}
  Json(std::size_t v) : type_(Type::Number), num_(static_cast<double>(v)) {}
  Json(const char* v) : type_(Type::String), str_(v) {}
  Json(std::string v) : type_(Type::String), str_(std::move(v)) {}

  Type type() const { return type_; }
  bool isNull() const { return type_ == Type::Null; }
  bool isBool() const { return type_ == Type::Bool; }
  bool isNumber() const { return type_ == Type::Number; }
  bool isString() const { return type_ == Type::String; }
  bool isArray() const { return type_ == Type::Array; }
  bool isObject() const { return type_ == Type::Object; }

  bool asBool(bool fallback = false) const { return type_ == Type::Bool ? bool_ : fallback; }
  double asNum(double fallback = 0.0) const { return type_ == Type::Number ? num_ : fallback; }
  const std::string& asStr() const { return str_; }
  std::string asStr(const std::string& fallback) const {
    return type_ == Type::String ? str_ : fallback;
  }

  Array& arr();
  Object& obj();
  const Array& arr() const;
  const Object& obj() const;
  std::size_t size() const;

  const Json* find(const std::string& key) const;
  Json& operator[](const std::string& key);
  Json& operator[](std::size_t index);
  const Json& at(const std::string& key) const;
  Json& push(Json value);

  std::string dump(int indent = 2) const;
  static Json parse(const std::string& text);

 private:
  void dumpTo(std::string& out, int indent, int depth) const;

  Type type_ = Type::Null;
  bool bool_ = false;
  double num_ = 0.0;
  std::string str_;
  Array arr_;
  Object obj_;
};

}  // namespace drum
