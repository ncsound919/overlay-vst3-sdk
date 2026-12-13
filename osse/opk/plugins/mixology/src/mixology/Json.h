#pragma once

// Minimal JSON document builder used where the JUCE source used `juce::var`.
// Message thread only; the audio path never allocates.

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

namespace mixology::json
{
    class Value
    {
    public:
        enum class Type { Null, Bool, Number, String, Array, Object };

        Value() = default;

        static Value boolean (bool b)
        {
            Value v;
            v.type_ = Type::Bool;
            v.bool_ = b;
            return v;
        }

        static Value number (double n)
        {
            Value v;
            v.type_ = Type::Number;
            v.number_ = n;
            return v;
        }

        static Value text (std::string s)
        {
            Value v;
            v.type_ = Type::String;
            v.string_ = std::move (s);
            return v;
        }

        static Value array()
        {
            Value v;
            v.type_ = Type::Array;
            return v;
        }

        static Value object()
        {
            Value v;
            v.type_ = Type::Object;
            return v;
        }

        Type type() const noexcept { return type_; }

        Value& add (Value value)
        {
            items_.push_back (std::move (value));
            return *this;
        }

        Value& set (std::string key, Value value)
        {
            fields_.emplace_back (std::move (key), std::move (value));
            return *this;
        }

        const Value* find (const std::string& key) const noexcept
        {
            for (const auto& field : fields_)
                if (field.first == key)
                    return &field.second;
            return nullptr;
        }

        const std::vector<Value>& items() const noexcept { return items_; }
        const std::vector<std::pair<std::string, Value>>& fields() const noexcept { return fields_; }

        std::string dump() const
        {
            std::string out;
            write (out);
            return out;
        }

    private:
        static void escape (std::string& out, const std::string& text)
        {
            out += '"';
            for (const char c : text)
            {
                switch (c)
                {
                    case '"':  out += "\\\""; break;
                    case '\\': out += "\\\\"; break;
                    case '\b': out += "\\b"; break;
                    case '\f': out += "\\f"; break;
                    case '\n': out += "\\n"; break;
                    case '\r': out += "\\r"; break;
                    case '\t': out += "\\t"; break;
                    default:
                        if (static_cast<unsigned char> (c) < 0x20)
                        {
                            char buffer[8];
                            std::snprintf (buffer, sizeof (buffer), "\\u%04x",
                                           static_cast<unsigned> (static_cast<unsigned char> (c)));
                            out += buffer;
                        }
                        else
                        {
                            out += c;
                        }
                        break;
                }
            }
            out += '"';
        }

        static void writeNumber (std::string& out, double number)
        {
            if (! std::isfinite (number))
            {
                out += '0';
                return;
            }
            if (number == std::floor (number) && std::abs (number) < 1.0e15)
            {
                out += std::to_string (static_cast<long long> (number));
                return;
            }
            char buffer[32];
            std::snprintf (buffer, sizeof (buffer), "%.12g", number);
            out += buffer;
        }

        void write (std::string& out) const
        {
            switch (type_)
            {
                case Type::Null:   out += "null"; break;
                case Type::Bool:   out += bool_ ? "true" : "false"; break;
                case Type::Number: writeNumber (out, number_); break;
                case Type::String: escape (out, string_); break;
                case Type::Array:
                    out += '[';
                    for (std::size_t i = 0; i < items_.size(); ++i)
                    {
                        if (i != 0)
                            out += ',';
                        items_[i].write (out);
                    }
                    out += ']';
                    break;
                case Type::Object:
                    out += '{';
                    for (std::size_t i = 0; i < fields_.size(); ++i)
                    {
                        if (i != 0)
                            out += ',';
                        escape (out, fields_[i].first);
                        out += ':';
                        fields_[i].second.write (out);
                    }
                    out += '}';
                    break;
            }
        }

        Type type_ { Type::Null };
        bool bool_ { false };
        double number_ { 0.0 };
        std::string string_;
        std::vector<Value> items_;
        std::vector<std::pair<std::string, Value>> fields_;
    };
} // namespace mixology::json
