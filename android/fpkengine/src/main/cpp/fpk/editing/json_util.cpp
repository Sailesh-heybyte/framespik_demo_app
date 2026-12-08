#include "json_util.h"

#include <cctype>
#include <stdexcept>

namespace fpk::editjson {

namespace {

class Parser {
public:
    explicit Parser(const std::string &text) : text_(text) {}

    Json parse() {
        skip();
        Json value = parseValue(0);
        skip();
        if (i_ != text_.size()) fail("trailing data");
        return value;
    }

private:
    const std::string &text_;
    size_t i_ = 0;

    [[noreturn]] void fail(const char *why) const { throw std::runtime_error(std::string("cull json: ") + why); }

    void skip() {
        while (i_ < text_.size() && std::isspace(static_cast<unsigned char>(text_[i_]))) ++i_;
    }

    char peek() {
        skip();
        return i_ < text_.size() ? text_[i_] : '\0';
    }

    char get() {
        if (i_ >= text_.size()) fail("truncated");
        return text_[i_++];
    }

    Json parseValue(int depth) {
        if (depth > 64) fail("too deep");
        const char c = peek();
        if (c == '{') return parseObject(depth);
        if (c == '[') return parseArray(depth);
        if (c == '"') {
            Json out;
            out.type = Json::Type::String;
            out.s = parseString();
            return out;
        }
        if (c == 't' || c == 'f') return parseBool();
        if (c == 'n') return parseNull();
        if (c == '-' || (c >= '0' && c <= '9')) return parseNumber();
        fail("expected a value");
    }

    Json parseObject(int depth) {
        get();  // {
        Json out;
        out.type = Json::Type::Object;
        if (peek() == '}') {
            get();
            return out;
        }
        while (true) {
            if (peek() != '"') fail("expected a key");
            const std::string key = parseString();
            if (get() != ':') fail("expected ':'");
            out.o.emplace_back(key, parseValue(depth + 1));
            const char next = peek();
            if (next == ',') {
                get();
                continue;
            }
            if (next == '}') {
                get();
                return out;
            }
            fail("expected ',' or '}'");
        }
    }

    Json parseArray(int depth) {
        get();  // [
        Json out;
        out.type = Json::Type::Array;
        if (peek() == ']') {
            get();
            return out;
        }
        while (true) {
            out.a.push_back(parseValue(depth + 1));
            const char next = peek();
            if (next == ',') {
                get();
                continue;
            }
            if (next == ']') {
                get();
                return out;
            }
            fail("expected ',' or ']'");
        }
    }

    std::string parseString() {
        if (get() != '"') fail("expected a string");
        std::string out;
        while (true) {
            if (i_ >= text_.size()) fail("unterminated string");
            const char c = get();
            if (c == '"') return out;
            if (c != '\\') {
                out.push_back(c);
                continue;
            }
            if (i_ >= text_.size()) fail("bad escape");
            const char e = get();
            switch (e) {
                case '"':
                case '\\':
                case '/':
                    out.push_back(e);
                    break;
                case 'b':
                    out.push_back('\b');
                    break;
                case 'f':
                    out.push_back('\f');
                    break;
                case 'n':
                    out.push_back('\n');
                    break;
                case 'r':
                    out.push_back('\r');
                    break;
                case 't':
                    out.push_back('\t');
                    break;
                case 'u': {
                    int code = 0;
                    for (int k = 0; k < 4; ++k) {
                        if (i_ >= text_.size()) fail("bad unicode escape");
                        const char h = get();
                        code <<= 4;
                        if (h >= '0' && h <= '9') code += h - '0';
                        else if (h >= 'a' && h <= 'f') code += h - 'a' + 10;
                        else if (h >= 'A' && h <= 'F') code += h - 'A' + 10;
                        else fail("bad unicode escape");
                    }
                    if (code < 0x80) out.push_back(static_cast<char>(code));
                    else out.push_back('?');
                    break;
                }
                default:
                    fail("bad escape");
            }
        }
    }

    Json parseBool() {
        Json out;
        out.type = Json::Type::Bool;
        if (text_.compare(i_, 4, "true") == 0) {
            out.b = true;
            i_ += 4;
            return out;
        }
        if (text_.compare(i_, 5, "false") == 0) {
            out.b = false;
            i_ += 5;
            return out;
        }
        fail("expected true or false");
    }

    Json parseNull() {
        if (text_.compare(i_, 4, "null") != 0) fail("expected null");
        i_ += 4;
        return Json{};
    }

    Json parseNumber() {
        const size_t start = i_;
        if (peek() == '-') get();
        if (i_ >= text_.size() || !std::isdigit(static_cast<unsigned char>(text_[i_]))) fail("bad number");
        while (i_ < text_.size() && std::isdigit(static_cast<unsigned char>(text_[i_]))) ++i_;
        if (i_ < text_.size() && text_[i_] == '.') {
            ++i_;
            while (i_ < text_.size() && std::isdigit(static_cast<unsigned char>(text_[i_]))) ++i_;
        }
        if (i_ < text_.size() && (text_[i_] == 'e' || text_[i_] == 'E')) {
            ++i_;
            if (i_ < text_.size() && (text_[i_] == '+' || text_[i_] == '-')) ++i_;
            while (i_ < text_.size() && std::isdigit(static_cast<unsigned char>(text_[i_]))) ++i_;
        }
        Json out;
        out.type = Json::Type::Number;
        try {
            out.n = std::stod(text_.substr(start, i_ - start));
        } catch (const std::exception &) {
            fail("bad number");
        }
        return out;
    }
};

}  // namespace

const Json *Json::find(const std::string &key) const {
    if (type != Type::Object) return nullptr;
    for (const auto &item : o) {
        if (item.first == key) return &item.second;
    }
    return nullptr;
}

double Json::number(const std::string &key, double fallback) const {
    const Json *value = find(key);
    if (!value || value->type != Type::Number) return fallback;
    return value->n;
}

bool Json::boolean(const std::string &key, bool fallback) const {
    const Json *value = find(key);
    if (!value || value->type != Type::Bool) return fallback;
    return value->b;
}

std::string Json::str(const std::string &key) const {
    const Json *value = find(key);
    if (!value || value->type != Type::String) return "";
    return value->s;
}

bool Json::hasNumber(const std::string &key) const {
    const Json *value = find(key);
    return value && value->type == Type::Number;
}

std::vector<std::string> Json::strings(const std::string &key) const {
    std::vector<std::string> out;
    const Json *value = find(key);
    if (!value || value->type != Type::Array) return out;
    for (const Json &item : value->a) {
        if (item.type == Type::String) out.push_back(item.s);
    }
    return out;
}

Json parseJson(const std::string &text) { return Parser(text).parse(); }

std::string quote(const std::string &text) {
    std::string out;
    out.push_back('"');
    for (unsigned char c : text) {
        switch (c) {
            case '"':
                out += "\\\"";
                break;
            case '\\':
                out += "\\\\";
                break;
            case '\n':
                out += "\\n";
                break;
            case '\r':
                out += "\\r";
                break;
            case '\t':
                out += "\\t";
                break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
        }
    }
    out.push_back('"');
    return out;
}

}  // namespace fpk::editjson
