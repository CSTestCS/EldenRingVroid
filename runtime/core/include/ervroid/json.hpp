#pragma once
// Small JSON DOM, enough for the mod's config files. Throws JsonError on malformed input.
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace ervroid {

struct JsonError : std::runtime_error { using std::runtime_error::runtime_error; };

class Json {
public:
    enum class Type { Null, Bool, Number, String, Array, Object };

    Json() = default;
    static Json parse(const std::string& text);
    static Json parseFile(const std::string& path);

    Type type() const { return type_; }
    bool isNull() const { return type_ == Type::Null; }
    bool isObject() const { return type_ == Type::Object; }
    bool isArray() const { return type_ == Type::Array; }
    bool isNumber() const { return type_ == Type::Number; }
    bool isString() const { return type_ == Type::String; }
    bool isBool() const { return type_ == Type::Bool; }

    double num(double def = 0) const { return type_ == Type::Number ? n_ : def; }
    float f(float def = 0) const { return static_cast<float>(num(def)); }
    int i(int def = 0) const { return type_ == Type::Number ? static_cast<int>(n_) : def; }
    bool b(bool def = false) const { return type_ == Type::Bool ? b_ : def; }
    const std::string& str() const;
    std::string str(const std::string& def) const { return type_ == Type::String ? s_ : def; }

    size_t size() const;
    const Json& operator[](size_t idx) const;
    const Json& operator[](const std::string& key) const;  // returns a Null value when missing
    bool has(const std::string& key) const;
    const std::vector<Json>& items() const;
    const std::vector<std::pair<std::string, Json>>& members() const;

private:
    friend class JsonParser;
    Type type_ = Type::Null;
    bool b_ = false;
    double n_ = 0;
    std::string s_;
    std::vector<Json> arr_;
    std::vector<std::pair<std::string, Json>> obj_;
};

}  // namespace ervroid
