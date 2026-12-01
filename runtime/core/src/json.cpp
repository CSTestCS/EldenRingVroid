#include "ervroid/json.hpp"

#include <cstdlib>
#include <fstream>
#include <sstream>

namespace ervroid {

class JsonParser {
public:
    explicit JsonParser(const std::string& s) : s_(s) {}

    Json parseDocument() {
        Json v = value();
        ws();
        if (p_ != s_.size()) fail("trailing characters");
        return v;
    }

private:
    const std::string& s_;
    size_t p_ = 0;
    int depth_ = 0;

    [[noreturn]] void fail(const char* what) {
        throw JsonError(std::string("JSON error at offset ") + std::to_string(p_) + ": " + what);
    }
    void ws() {
        while (p_ < s_.size() && (s_[p_] == ' ' || s_[p_] == '\t' || s_[p_] == '\n' || s_[p_] == '\r')) ++p_;
    }
    char peek() { ws(); return p_ < s_.size() ? s_[p_] : '\0'; }
    void expect(char c) {
        if (peek() != c) fail((std::string("expected '") + c + "'").c_str());
        ++p_;
    }

    Json value() {
        if (++depth_ > 256) fail("nesting too deep");
        Json v;
        char c = peek();
        if (c == '{') v = object();
        else if (c == '[') v = array();
        else if (c == '"') { v.type_ = Json::Type::String; v.s_ = string(); }
        else if (c == 't' || c == 'f' || c == 'n') v = literal();
        else v = number();
        --depth_;
        return v;
    }
    Json literal() {
        Json v;
        auto match = [&](const char* w) {
            size_t n = std::char_traits<char>::length(w);
            if (s_.compare(p_, n, w) == 0) { p_ += n; return true; }
            return false;
        };
        if (match("true")) { v.type_ = Json::Type::Bool; v.b_ = true; }
        else if (match("false")) { v.type_ = Json::Type::Bool; v.b_ = false; }
        else if (match("null")) { v.type_ = Json::Type::Null; }
        else fail("invalid literal");
        return v;
    }
    Json number() {
        size_t start = p_;
        if (p_ < s_.size() && (s_[p_] == '-' || s_[p_] == '+')) ++p_;
        while (p_ < s_.size() && (isdigit(static_cast<unsigned char>(s_[p_])) || s_[p_] == '.' || s_[p_] == 'e' || s_[p_] == 'E' || s_[p_] == '-' || s_[p_] == '+')) ++p_;
        if (start == p_) fail("unexpected character");
        Json v;
        v.type_ = Json::Type::Number;
        std::string tok = s_.substr(start, p_ - start);
        char* end = nullptr;
        v.n_ = std::strtod(tok.c_str(), &end);
        if (!end || *end != '\0') fail("bad number");
        return v;
    }
    static void utf8(std::string& out, unsigned cp) {
        if (cp < 0x80) out += static_cast<char>(cp);
        else if (cp < 0x800) { out += static_cast<char>(0xC0 | (cp >> 6)); out += static_cast<char>(0x80 | (cp & 0x3F)); }
        else if (cp < 0x10000) { out += static_cast<char>(0xE0 | (cp >> 12)); out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F)); out += static_cast<char>(0x80 | (cp & 0x3F)); }
        else { out += static_cast<char>(0xF0 | (cp >> 18)); out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F)); out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F)); out += static_cast<char>(0x80 | (cp & 0x3F)); }
    }
    unsigned hex4() {
        if (p_ + 4 > s_.size()) fail("bad \\u escape");
        unsigned v = 0;
        for (int k = 0; k < 4; ++k) {
            char c = s_[p_++];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= c - '0';
            else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10;
            else fail("bad hex digit");
        }
        return v;
    }
    std::string string() {
        expect('"');
        std::string out;
        while (true) {
            if (p_ >= s_.size()) fail("unterminated string");
            char c = s_[p_++];
            if (c == '"') break;
            if (c != '\\') { out += c; continue; }
            if (p_ >= s_.size()) fail("bad escape");
            char e = s_[p_++];
            switch (e) {
                case '"': out += '"'; break;
                case '\\': out += '\\'; break;
                case '/': out += '/'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                case 'u': {
                    unsigned cp = hex4();
                    if (cp >= 0xD800 && cp < 0xDC00 && p_ + 1 < s_.size() && s_[p_] == '\\' && s_[p_ + 1] == 'u') {
                        p_ += 2;
                        unsigned lo = hex4();
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    }
                    utf8(out, cp);
                    break;
                }
                default: fail("bad escape");
            }
        }
        return out;
    }
    Json array() {
        Json v;
        v.type_ = Json::Type::Array;
        expect('[');
        if (peek() == ']') { ++p_; return v; }
        while (true) {
            v.arr_.push_back(value());
            char c = peek();
            ++p_;
            if (c == ']') break;
            if (c != ',') fail("expected ',' or ']'");
        }
        return v;
    }
    Json object() {
        Json v;
        v.type_ = Json::Type::Object;
        expect('{');
        if (peek() == '}') { ++p_; return v; }
        while (true) {
            if (peek() != '"') fail("expected key");
            std::string k = string();
            expect(':');
            v.obj_.emplace_back(std::move(k), value());
            char c = peek();
            ++p_;
            if (c == '}') break;
            if (c != ',') fail("expected ',' or '}'");
        }
        return v;
    }
};

Json Json::parse(const std::string& text) { return JsonParser(text).parseDocument(); }

Json Json::parseFile(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) throw JsonError("cannot open " + path);
    std::stringstream ss;
    ss << f.rdbuf();
    std::string text = ss.str();
    if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF) text.erase(0, 3);  // BOM
    return parse(text);
}

static const Json kNull;
static const std::string kEmpty;
static const std::vector<Json> kNoItems;
static const std::vector<std::pair<std::string, Json>> kNoMembers;

const std::string& Json::str() const { return type_ == Type::String ? s_ : kEmpty; }
size_t Json::size() const { return type_ == Type::Array ? arr_.size() : type_ == Type::Object ? obj_.size() : 0; }
const Json& Json::operator[](size_t idx) const { return type_ == Type::Array && idx < arr_.size() ? arr_[idx] : kNull; }
const Json& Json::operator[](const std::string& key) const {
    if (type_ == Type::Object)
        for (auto& kv : obj_)
            if (kv.first == key) return kv.second;
    return kNull;
}
bool Json::has(const std::string& key) const { return !(*this)[key].isNull(); }
const std::vector<Json>& Json::items() const { return type_ == Type::Array ? arr_ : kNoItems; }
const std::vector<std::pair<std::string, Json>>& Json::members() const { return type_ == Type::Object ? obj_ : kNoMembers; }

}  // namespace ervroid
