// JSON text for panel values. Numbers that are integers print as integers, the way
// json.dumps writes the ints panel_from_fields stores. Floats use Python's shortest
// round-trip (a decimal point when the value is whole).
#pragma once

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <sstream>
#include <string>

#include "json_util.h"

namespace fpk::edit {

// Panel float text. pyFloat(double) in pyjson.h returns PyJson; this is the string.
inline std::string pyFloatText(double value) {
    if (!std::isfinite(value)) return "null";
    char buf[64];
    for (int prec = 1; prec <= 17; ++prec) {
        std::snprintf(buf, sizeof buf, "%.*g", prec, value);
        if (std::strtod(buf, nullptr) == value) break;
    }
    std::string text = buf;
    if (text.find('.') == std::string::npos && text.find('e') == std::string::npos && text.find('E') == std::string::npos)
        text += ".0";
    return text;
}

inline std::string dumpJson(const fpk::editjson::Json &value) {
    using fpk::editjson::Json;
    switch (value.type) {
        case Json::Type::Null: return "null";
        case Json::Type::Bool: return value.b ? "true" : "false";
        case Json::Type::Number: {
            if (std::isfinite(value.n)) {
                const double rounded = std::nearbyint(value.n);
                if (rounded == value.n && std::abs(value.n) < 9007199254740992.0) {
                    char buf[64];
                    std::snprintf(buf, sizeof buf, "%.0f", value.n);
                    return buf;
                }
            }
            return pyFloatText(value.n);
        }
        case Json::Type::String: return fpk::editjson::quote(value.s);
        case Json::Type::Array: {
            std::string out = "[";
            for (size_t i = 0; i < value.a.size(); ++i) {
                if (i) out += ",";
                out += dumpJson(value.a[i]);
            }
            out += "]";
            return out;
        }
        case Json::Type::Object: {
            std::string out = "{";
            for (size_t i = 0; i < value.o.size(); ++i) {
                if (i) out += ",";
                out += fpk::editjson::quote(value.o[i].first);
                out += ":";
                out += dumpJson(value.o[i].second);
            }
            out += "}";
            return out;
        }
    }
    return "null";
}

inline fpk::editjson::Json jsonNum(double n) {
    fpk::editjson::Json j;
    j.type = fpk::editjson::Json::Type::Number;
    j.n = n;
    return j;
}

inline fpk::editjson::Json jsonStr(const std::string &s) {
    fpk::editjson::Json j;
    j.type = fpk::editjson::Json::Type::String;
    j.s = s;
    return j;
}

inline fpk::editjson::Json jsonBool(bool b) {
    fpk::editjson::Json j;
    j.type = fpk::editjson::Json::Type::Bool;
    j.b = b;
    return j;
}

inline fpk::editjson::Json jsonObj() {
    fpk::editjson::Json j;
    j.type = fpk::editjson::Json::Type::Object;
    return j;
}

inline fpk::editjson::Json jsonArr() {
    fpk::editjson::Json j;
    j.type = fpk::editjson::Json::Type::Array;
    return j;
}

inline void jsonPut(fpk::editjson::Json &obj, const std::string &key, fpk::editjson::Json value) {
    obj.o.emplace_back(key, std::move(value));
}

inline const fpk::editjson::Json *jsonGet(const fpk::editjson::Json &obj, const std::string &key) {
    return obj.find(key);
}

}  // namespace fpk::edit
