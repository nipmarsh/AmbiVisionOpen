// Minimal JSON: strict parsing (RFC 8259), compact writing. Numbers as double; objects with sorted keys.
#pragma once
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace core {

class Json {
public:
    enum class Type { Null, Bool, Number, String, Array, Object };
    Json() = default;
    Json(std::nullptr_t) {}
    Json(bool b) : type_(Type::Bool), b_(b) {}
    Json(int n) : type_(Type::Number), n_(n) {}
    Json(long long n) : type_(Type::Number), n_(double(n)) {}
    Json(double n) : type_(Type::Number), n_(n) {}
    Json(const char *s) : type_(Type::String), s_(s) {}
    Json(std::string s) : type_(Type::String), s_(std::move(s)) {}
    static Json array() { Json j; j.type_ = Type::Array; return j; }
    static Json object() { Json j; j.type_ = Type::Object; return j; }

    // Parsing: false if invalid (depth ≤ 64, size ≤ that of the text)
    static bool parse(const std::string &text, Json &out, std::string *error = nullptr);
    std::string dump() const;

    Type type() const { return type_; }
    bool isNull() const { return type_ == Type::Null; }
    bool isBool() const { return type_ == Type::Bool; }
    bool isNumber() const { return type_ == Type::Number; }
    bool isString() const { return type_ == Type::String; }
    bool isArray() const { return type_ == Type::Array; }
    bool isObject() const { return type_ == Type::Object; }

    // Tolerant accessors (default value if the type differs or the key is missing)
    bool toBool(bool def = false) const { return type_ == Type::Bool ? b_ : def; }
    double toDouble(double def = 0) const { return type_ == Type::Number ? n_ : def; }
    long long toInt(long long def = 0) const;
    const std::string &toString() const; // "" if not a string
    const std::vector<Json> &items() const;
    const std::map<std::string, Json> &members() const;
    const Json &operator[](const std::string &key) const; // Null if missing
    const Json &operator[](size_t i) const;               // Null if out of range
    bool contains(const std::string &key) const { return isObject() && obj_.count(key); }
    size_t size() const { return isArray() ? arr_.size() : isObject() ? obj_.size() : 0; }

    Json &set(const std::string &key, Json v);  // becomes an object
    Json &push(Json v);                         // becomes an array

private:
    Type type_ = Type::Null;
    bool b_ = false;
    double n_ = 0;
    std::string s_;
    std::vector<Json> arr_;
    std::map<std::string, Json> obj_;
    friend struct JsonParser;
    void dumpTo(std::string &o) const;
};

} // namespace core
