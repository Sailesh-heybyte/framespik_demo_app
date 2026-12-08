// A small JSON writer whose numbers read like Python's json.dumps (float repr, ints as ints).
#pragma once

#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <optional>
#include <string>
#include <vector>

namespace fpk::cull {

// repr(float): the shortest digits that read back to the same double, in Python's layout.
inline std::string pyFloat(double x) {
    if (std::isnan(x)) return "NaN";
    if (std::isinf(x)) return x > 0 ? "Infinity" : "-Infinity";
    if (x == 0.0) return std::signbit(x) ? "-0.0" : "0.0";
    char buf[64];
    int p = 1;
    for (; p <= 17; ++p) {
        std::snprintf(buf, sizeof buf, "%.*e", p - 1, x);
        if (std::strtod(buf, nullptr) == x) break;
    }
    // buf: [-]d.ddde[+-]XX
    std::string s = buf;
    const bool neg = s[0] == '-';
    if (neg) s = s.substr(1);
    const size_t e = s.find('e');
    std::string mant = s.substr(0, e);
    const int exp = std::atoi(s.c_str() + e + 1);
    std::string digits;
    for (char c : mant)
        if (c != '.') digits += c;
    while (digits.size() > 1 && digits.back() == '0') digits.pop_back();
    std::string out;
    if (exp < -4 || exp >= 16) {
        out = digits.substr(0, 1);
        if (digits.size() > 1) out += "." + digits.substr(1);
        char eb[16];
        std::snprintf(eb, sizeof eb, "e%c%02d", exp < 0 ? '-' : '+', std::abs(exp));
        out += eb;
    } else if (exp < 0) {
        out = "0." + std::string(static_cast<size_t>(-exp - 1), '0') + digits;
    } else {
        const size_t intLen = static_cast<size_t>(exp) + 1;
        if (digits.size() <= intLen) {
            out = digits + std::string(intLen - digits.size(), '0') + ".0";
        } else {
            out = digits.substr(0, intLen) + "." + digits.substr(intLen);
        }
    }
    return neg ? "-" + out : out;
}

class Json {
public:
    Json &beginObject() { sep(); out_ += '{'; first_.push_back(true); return *this; }
    Json &endObject() { out_ += '}'; first_.pop_back(); return *this; }
    Json &beginArray() { sep(); out_ += '['; first_.push_back(true); return *this; }
    Json &endArray() { out_ += ']'; first_.pop_back(); return *this; }
    Json &key(const std::string &k) {
        sep();
        str(k);
        out_ += ':';
        pendingValue_ = true;
        return *this;
    }
    Json &value(const std::string &v) { sep(); str(v); return *this; }
    Json &value(const char *v) { return value(std::string(v)); }
    Json &value(bool v) { sep(); out_ += v ? "true" : "false"; return *this; }
    Json &value(int v) { sep(); out_ += std::to_string(v); return *this; }
    Json &value(long v) { sep(); out_ += std::to_string(v); return *this; }
    Json &value(long long v) { sep(); out_ += std::to_string(v); return *this; }
    Json &value(size_t v) { sep(); out_ += std::to_string(v); return *this; }
    Json &value(double v) { sep(); out_ += pyFloat(v); return *this; }
    Json &null() { sep(); out_ += "null"; return *this; }
    template <typename T>
    Json &value(const std::optional<T> &v) { return v ? value(*v) : null(); }
    Json &strings(const std::vector<std::string> &items) {
        beginArray();
        for (const auto &s : items) value(s);
        return endArray();
    }
    template <typename T>
    Json &field(const std::string &k, const T &v) { key(k); return value(v); }
    const std::string &str() const { return out_; }

private:
    void sep() {
        if (pendingValue_) {
            pendingValue_ = false;
            return;
        }
        if (!first_.empty()) {
            if (!first_.back()) out_ += ',';
            first_.back() = false;
        }
    }
    void str(const std::string &s) {
        out_ += '"';
        for (unsigned char c : s) {
            switch (c) {
                case '"': out_ += "\\\""; break;
                case '\\': out_ += "\\\\"; break;
                case '\n': out_ += "\\n"; break;
                case '\r': out_ += "\\r"; break;
                case '\t': out_ += "\\t"; break;
                default:
                    if (c < 0x20) {
                        char b[8];
                        std::snprintf(b, sizeof b, "\\u%04x", c);
                        out_ += b;
                    } else {
                        out_ += static_cast<char>(c);
                    }
            }
        }
        out_ += '"';
    }
    std::string out_;
    std::vector<bool> first_;
    bool pendingValue_ = false;
};

}  // namespace fpk::cull
