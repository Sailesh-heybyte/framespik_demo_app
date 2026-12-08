// A small JSON reader and writer for the cull reports. The face-scan files and the
// session the judge reads are objects, arrays, strings and numbers — nothing else.
#pragma once

#include <cmath>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

namespace fpk::editjson {

struct Json {
    enum class Type { Null, Bool, Number, String, Array, Object };
    Type type = Type::Null;
    bool b = false;
    double n = 0;
    std::string s;
    std::vector<Json> a;
    std::vector<std::pair<std::string, Json>> o;

    const Json *find(const std::string &key) const;
    double number(const std::string &key, double fallback) const;
    bool boolean(const std::string &key, bool fallback) const;
    std::string str(const std::string &key) const;
    // A missing or null number does not count as present.
    bool hasNumber(const std::string &key) const;
    std::vector<std::string> strings(const std::string &key) const;
};

Json parseJson(const std::string &text);

std::string quote(const std::string &text);

inline std::string num(double value) {
    if (!std::isfinite(value)) return "null";
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.8g", value);
    return buf;
}

inline std::string u64(unsigned long long value) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%llu", value);
    return buf;
}

inline std::string i64(long long value) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%lld", value);
    return buf;
}

}  // namespace fpk::editjson
