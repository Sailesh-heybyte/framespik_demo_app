#include "panel.h"

#include "edit_profiles.h"

#if defined(__has_include)
#  if __has_include("pyjson.h")
#    include "pyjson.h"
#  else
#    include "pending/pyjson_api.h"
#  endif
#else
#  include "pending/pyjson_api.h"
#endif

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace fpk::edit {

namespace {

const char *kHslNames[] = {"red", "orange", "yellow", "green", "aqua", "blue", "purple", "magenta"};
const char *kRegions[] = {"shadows", "midtones", "highlights", "global"};
const char *kCurveChannels[] = {"luma", "red", "green", "blue"};
const char *kMaskAdjust[] = {"saturation", "warmth",     "tint",      "contrast", "shadows", "highlights", "whites",
                             "blacks",     "texture",    "clarity",   "dehaze",   "sharpness", "noise"};
const char *kParametric[] = {"shadows", "darks", "lights", "highlights", "shadowSplit", "midtoneSplit", "highlightSplit"};
const int kParametricDefault[] = {0, 0, 0, 0, 25, 50, 75};

bool baseProfile(const std::string &profile) {
    return profile == "color" || profile == "adobe-color" || profile == "standard" || profile == "adobe-standard" ||
           profile == "embedded" || profile == "neutral" || profile == "portrait" || profile == "vivid" ||
           profile == "landscape";
}

// Python min / max for two numbers, including NaN (the first argument wins when the comparison is not true).
double pyMin(double a, double b) { return (b < a) ? b : a; }
double pyMax(double a, double b) { return (a < b) ? b : a; }

long long pyMod(long long value, long long divisor) {
    long long remainder = value % divisor;
    if ((remainder < 0 && divisor > 0) || (remainder > 0 && divisor < 0)) remainder += divisor;
    return remainder;
}

bool isAsciiSpace(unsigned char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f' || c == 0x1c || c == 0x1d ||
           c == 0x1e || c == 0x1f;
}

std::string stripAscii(const std::string &text) {
    size_t begin = 0;
    size_t end = text.size();
    while (begin < end && isAsciiSpace(static_cast<unsigned char>(text[begin]))) ++begin;
    while (end > begin && isAsciiSpace(static_cast<unsigned char>(text[end - 1]))) --end;
    return text.substr(begin, end - begin);
}

std::string takeChars(const std::string &text, size_t count) {
    size_t index = 0;
    size_t chars = 0;
    while (index < text.size() && chars < count) {
        const auto lead = static_cast<unsigned char>(text[index]);
        size_t length = 1;
        if ((lead & 0x80u) == 0) length = 1;
        else if ((lead & 0xE0u) == 0xC0u) length = 2;
        else if ((lead & 0xF0u) == 0xE0u) length = 3;
        else if ((lead & 0xF8u) == 0xF0u) length = 4;
        if (index + length > text.size()) break;
        index += length;
        ++chars;
    }
    return text.substr(0, index);
}

const fpk::editjson::Json *findLast(const fpk::editjson::Json &object, const std::string &key) {
    if (object.type != fpk::editjson::Json::Type::Object) return nullptr;
    const fpk::editjson::Json *found = nullptr;
    for (const auto &item : object.o)
        if (item.first == key) found = &item.second;
    return found;
}

bool isNotNone(const fpk::editjson::Json *node) {
    return node && node->type != fpk::editjson::Json::Type::Null;
}

bool truthy(const fpk::editjson::Json *node) {
    if (!node || node->type == fpk::editjson::Json::Type::Null) return false;
    if (node->type == fpk::editjson::Json::Type::Bool) return node->b;
    if (node->type == fpk::editjson::Json::Type::Number) return node->n != 0.0;
    if (node->type == fpk::editjson::Json::Type::String) return !node->s.empty();
    if (node->type == fpk::editjson::Json::Type::Array) return !node->a.empty();
    if (node->type == fpk::editjson::Json::Type::Object) return !node->o.empty();
    return false;
}

bool isExactlyTrue(const fpk::editjson::Json *node) {
    return node && node->type == fpk::editjson::Json::Type::Bool && node->b;
}

// edit.get(flag) is not False. Missing and null stay on.
bool onFlag(const fpk::editjson::Json &edit, const char *flag) {
    const fpk::editjson::Json *node = findLast(edit, flag);
    if (!node) return true;
    if (node->type == fpk::editjson::Json::Type::Bool) return node->b;
    return true;
}

bool parsePythonFloat(const std::string &text, double &out) {
    const std::string body = stripAscii(text);
    if (body.empty()) return false;
    std::string lower = body;
    for (char &c : lower) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    std::string magnitude = lower;
    int sign = 1;
    if (!magnitude.empty() && (magnitude[0] == '+' || magnitude[0] == '-')) {
        sign = magnitude[0] == '-' ? -1 : 1;
        magnitude.erase(magnitude.begin());
    }
    if (magnitude == "inf" || magnitude == "infinity") {
        out = std::copysign(std::numeric_limits<double>::infinity(), sign < 0 ? -1.0 : 1.0);
        return true;
    }
    if (magnitude == "nan") {
        out = std::copysign(std::numeric_limits<double>::quiet_NaN(), sign < 0 ? -1.0 : 1.0);
        return true;
    }
    try {
        size_t used = 0;
        const double value = std::stod(body, &used);
        if (used != body.size()) return false;
        out = value;
        return true;
    } catch (const std::exception &) {
        return false;
    }
}

// Python float(value). ok is false on TypeError / ValueError.
double asFloat(const fpk::editjson::Json *node, bool &ok) {
    ok = true;
    if (!node || node->type == fpk::editjson::Json::Type::Null) {
        ok = false;
        return 0;
    }
    if (node->type == fpk::editjson::Json::Type::Bool) return node->b ? 1.0 : 0.0;
    if (node->type == fpk::editjson::Json::Type::Number) return node->n;
    if (node->type == fpk::editjson::Json::Type::String) {
        double value = 0;
        if (!parsePythonFloat(node->s, value)) {
            ok = false;
            return 0;
        }
        return value;
    }
    ok = false;
    return 0;
}

double numberOf(const fpk::editjson::Json *node, double fallback = 0) {
    bool ok = false;
    const double value = asFloat(node, ok);
    return ok ? value : fallback;
}

int clampNumber(double value, int low, int high) {
    if (std::isnan(value)) return 0;
    if (!std::isfinite(value)) {
        pyRoundInt(value);
        return 0;
    }
    // Outside the ties at the bounds, Python's int is the bound. This keeps 1e20 inside int64.
    if (value >= static_cast<double>(high) + 0.5) return high;
    if (value <= static_cast<double>(low) - 0.5) return low;
    const long long rounded = pyRoundInt(value);
    if (rounded > high) return high;
    if (rounded < low) return low;
    return static_cast<int>(rounded);
}

int clampNode(const fpk::editjson::Json *node, int low = -100, int high = 100) {
    bool ok = false;
    const double value = asFloat(node, ok);
    if (!ok) return 0;
    return clampNumber(value, low, high);
}

std::string pythonStr(const fpk::editjson::Json *node) {
    if (!node || node->type == fpk::editjson::Json::Type::Null) return "None";
    if (node->type == fpk::editjson::Json::Type::String) return node->s;
    if (node->type == fpk::editjson::Json::Type::Bool) return node->b ? "True" : "False";
    if (node->type == fpk::editjson::Json::Type::Number)
        throw std::runtime_error("NOT-PORTED: str() of a JSON number (the reader stores every number as double, so str(1) and str(1.0) cannot be told apart)");
    if (node->type == fpk::editjson::Json::Type::Array)
        throw std::runtime_error("NOT-PORTED: str() of a list");
    throw std::runtime_error("NOT-PORTED: str() of a dict");
}

// str(value or fallback) without strip.
std::string strOr(const fpk::editjson::Json *node, const char *fallback) {
    if (!truthy(node)) return fallback;
    return pythonStr(node);
}

bool creativeProfile(const std::string &profile) {
    if (profile.size() != 32) return false;
    for (unsigned char c : profile) {
        if (c >= '0' && c <= '9') continue;
        if (c >= 'A' && c <= 'F') continue;
        return false;
    }
    return true;
}

int regionId(const std::string &region) {
    if (region == "sky") return 1;
    if (region == "foliage") return 2;
    if (region == "clothes") return 3;
    if (region == "whites") return 4;
    if (region == "other") return 5;
    return 0;
}

std::string joinText(const std::vector<std::string> &parts, char separator) {
    std::string out;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i) out.push_back(separator);
        out += parts[i];
    }
    return out;
}

void pushPart(std::vector<std::string> &parts, const std::string &part) {
    if (!part.empty()) parts.push_back(part);
}

std::string formatFixed4(double value) {
    if (!(value >= 0.0 && value <= 1.0))
        throw std::runtime_error("NOT-PORTED: curve coordinate outside 0..1 before .4f");
    const double rounded = pyRound(value, 4);
    const long long ticks = pyRoundInt(rounded * 10000.0);
    if (ticks < 0 || ticks > 10000) throw std::runtime_error("NOT-PORTED: curve .4f tick out of range");
    char buf[32];
    std::snprintf(buf, sizeof buf, "%lld.%04lld", ticks / 10000, ticks % 10000);
    return buf;
}

long long roundScaled(double value, double scale, const char *what) {
    if (!std::isfinite(value) || !std::isfinite(scale)) {
        pyRoundInt(value);
        throw std::runtime_error(std::string("NOT-PORTED: non-finite ") + what);
    }
    const double scaled = value * scale;
    if (std::fabs(scaled) > 9007199254740992.0)
        throw std::runtime_error(std::string("NOT-PORTED: ") + what + " rounds outside the exact int64 range");
    return pyRoundInt(scaled);
}

std::string intText(long long value) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%lld", value);
    return buf;
}

void appendUtf8Json(std::string &out, const std::string &text) {
    for (size_t i = 0; i < text.size();) {
        const auto lead = static_cast<unsigned char>(text[i]);
        if (lead == '"') {
            out += "\\\"";
            ++i;
        } else if (lead == '\\') {
            out += "\\\\";
            ++i;
        } else if (lead == '\b') {
            out += "\\b";
            ++i;
        } else if (lead == '\f') {
            out += "\\f";
            ++i;
        } else if (lead == '\n') {
            out += "\\n";
            ++i;
        } else if (lead == '\r') {
            out += "\\r";
            ++i;
        } else if (lead == '\t') {
            out += "\\t";
            ++i;
        } else if (lead < 0x20) {
            char buf[8];
            std::snprintf(buf, sizeof buf, "\\u%04x", lead);
            out += buf;
            ++i;
        } else if (lead < 0x80) {
            out.push_back(static_cast<char>(lead));
            ++i;
        } else {
            size_t length = 1;
            unsigned code = lead;
            if ((lead & 0xE0u) == 0xC0u) {
                length = 2;
                code = lead & 0x1Fu;
            } else if ((lead & 0xF0u) == 0xE0u) {
                length = 3;
                code = lead & 0x0Fu;
            } else if ((lead & 0xF8u) == 0xF0u) {
                length = 4;
                code = lead & 0x07u;
            } else {
                char buf[8];
                std::snprintf(buf, sizeof buf, "\\u%04x", lead);
                out += buf;
                ++i;
                continue;
            }
            if (i + length > text.size()) {
                char buf[8];
                std::snprintf(buf, sizeof buf, "\\u%04x", lead);
                out += buf;
                ++i;
                continue;
            }
            bool ok = true;
            for (size_t k = 1; k < length; ++k) {
                const auto cont = static_cast<unsigned char>(text[i + k]);
                if ((cont & 0xC0u) != 0x80u) {
                    ok = false;
                    break;
                }
                code = (code << 6) | (cont & 0x3Fu);
            }
            if (!ok) {
                char buf[8];
                std::snprintf(buf, sizeof buf, "\\u%04x", lead);
                out += buf;
                ++i;
                continue;
            }
            i += length;
            if (code > 0xFFFF) {
                code -= 0x10000;
                char buf[16];
                std::snprintf(buf, sizeof buf, "\\u%04x\\u%04x", 0xD800 + ((code >> 10) & 0x3FF), 0xDC00 + (code & 0x3FF));
                out += buf;
            } else {
                char buf[8];
                std::snprintf(buf, sizeof buf, "\\u%04x", code);
                out += buf;
            }
        }
    }
}

std::string jsonString(const std::string &text) {
    std::string out = "\"";
    appendUtf8Json(out, text);
    out.push_back('"');
    return out;
}

bool jsonNumberToken(const std::string &text) {
    if (text.empty()) return false;
    size_t i = 0;
    if (text[i] == '-') ++i;
    if (i >= text.size()) return false;
    if (text[i] == '0') {
        ++i;
    } else if (text[i] >= '1' && text[i] <= '9') {
        while (i < text.size() && text[i] >= '0' && text[i] <= '9') ++i;
    } else {
        return false;
    }
    if (i < text.size() && text[i] == '.') {
        ++i;
        if (i >= text.size() || text[i] < '0' || text[i] > '9') return false;
        while (i < text.size() && text[i] >= '0' && text[i] <= '9') ++i;
    }
    if (i < text.size() && (text[i] == 'e' || text[i] == 'E')) {
        ++i;
        if (i < text.size() && (text[i] == '+' || text[i] == '-')) ++i;
        if (i >= text.size() || text[i] < '0' || text[i] > '9') return false;
        while (i < text.size() && text[i] >= '0' && text[i] <= '9') ++i;
    }
    return i == text.size();
}

std::string gradeJson(const fpk::editjson::Json &grade) {
    std::string out = "{";
    for (size_t i = 0; i < grade.o.size(); ++i) {
        if (i) out += ", ";
        const auto &item = grade.o[i];
        out += jsonString(item.first);
        out += ": ";
        if (item.second.type != fpk::editjson::Json::Type::Number)
            throw std::runtime_error("NOT-PORTED: grade value is not a number");
        if (item.first == "exposure") {
            const std::string text = pyRepr(item.second.n);
            if (!jsonNumberToken(text))
                throw std::runtime_error("NOT-PORTED: pyRepr of exposure is not a JSON number (" + text + ")");
            out += text;
        } else {
            const long long asInt = pyRoundInt(item.second.n);
            if (static_cast<double>(asInt) != item.second.n)
                throw std::runtime_error("NOT-PORTED: grade slider " + item.first + " is not an integer");
            out += intText(asInt);
        }
    }
    out.push_back('}');
    return out;
}

std::string resultJson(const fpk::editjson::Json &grade, const std::string &curve, const std::string &develop) {
    return "[" + gradeJson(grade) + ", " + jsonString(curve) + ", " + jsonString(develop) + "]";
}

fpk::editjson::Json numberJson(double value) {
    fpk::editjson::Json node;
    node.type = fpk::editjson::Json::Type::Number;
    node.n = value;
    return node;
}

fpk::editjson::Json stringJson(const std::string &value) {
    fpk::editjson::Json node;
    node.type = fpk::editjson::Json::Type::String;
    node.s = value;
    return node;
}

fpk::editjson::Json boolJson(bool value) {
    fpk::editjson::Json node;
    node.type = fpk::editjson::Json::Type::Bool;
    node.b = value;
    return node;
}

void putField(fpk::editjson::Json &object, const std::string &key, fpk::editjson::Json value) {
    object.o.emplace_back(key, std::move(value));
}

struct GradeMap {
    std::vector<std::pair<std::string, double>> items;

    double get(const std::string &key) const {
        for (const auto &item : items)
            if (item.first == key) return item.second;
        return 0;
    }

    void set(const std::string &key, double value) {
        for (auto &item : items)
            if (item.first == key) {
                item.second = value;
                return;
            }
        items.emplace_back(key, value);
    }
};

void addSlider(GradeMap &out, const std::string &key, double value) {
    const double total = out.get(key) + value;
    if (key == "exposure") out.set(key, pyRound(pyMax(-100.0, pyMin(100.0, total)), 2));
    else out.set(key, clampNumber(total, -100, 100));
}

int orValue(const fpk::editjson::Json &edit, const char *key, int fallback, int low, int high) {
    const fpk::editjson::Json *node = findLast(edit, key);
    if (!isNotNone(node)) return fallback;
    return clampNode(node, low, high);
}

int namedClamp(const fpk::editjson::Json *row, const char *first, const char *second) {
    const fpk::editjson::Json *node = row ? findLast(*row, first) : nullptr;
    if (!node && row) node = findLast(*row, second);
    if (!node) return 0;
    return clampNode(node);
}

const fpk::editjson::Json &asObject(const fpk::editjson::Json &edit) {
    static const fpk::editjson::Json empty = [] {
        fpk::editjson::Json object;
        object.type = fpk::editjson::Json::Type::Object;
        return object;
    }();
    return edit.type == fpk::editjson::Json::Type::Object ? edit : empty;
}

}  // namespace

std::string profileId(const fpk::editjson::Json &edit) {
    const fpk::editjson::Json &source = asObject(edit);
    if (!onFlag(source, "profileOn")) return "color";
    return stripAscii(strOr(findLast(source, "profile"), "color"));
}

bool isMonochrome(const fpk::editjson::Json &edit) {
    const fpk::editjson::Json &source = asObject(edit);
    if (!onFlag(source, "profileOn")) return false;
    const std::string profile = profileId(source);
    if (profile == "monochrome" || isExactlyTrue(findLast(source, "monochrome"))) return true;
    if (creativeProfile(profile)) {
        const std::optional<ProfileEntry> entry = profileEntry(profile);
        return entry && entry->monochrome;
    }
    return false;
}

fpk::editjson::Json engineGrade(const fpk::editjson::Json &edit) {
    const fpk::editjson::Json &source = asObject(edit);
    GradeMap grade;
    const fpk::editjson::Json *strength = findLast(source, "strength");
    const int strengthValue = strength ? clampNode(strength, 0, 100) : clampNumber(100, 0, 100);
    grade.set("strength", std::max(0, strengthValue));
    if (onFlag(source, "profileOn")) {
        const std::string profile = strOr(findLast(source, "profile"), "color");
        if (profile == "monochrome") {
            addSlider(grade, "saturation", -100);
            addSlider(grade, "contrast", 16);
        }
    }
    const char *groups[][6] = {
        {"warmth", "tint"},
        {"exposure", "contrast", "highlights", "shadows", "whites", "blacks"},
        {"texture", "clarity", "dehaze", "vibrance", "saturation"},
    };
    const int groupCount[] = {2, 6, 5};
    const char *flags[] = {"wbOn", "lightOn", "presenceOn"};
    for (int group = 0; group < 3; ++group) {
        if (!onFlag(source, flags[group])) continue;
        for (int i = 0; i < groupCount[group]; ++i) {
            const fpk::editjson::Json *value = findLast(source, groups[group][i]);
            if (truthy(value)) addSlider(grade, groups[group][i], numberOf(value));
        }
    }
    for (const char *key : {"fade", "highlightTone", "shadowTone"}) {
        const fpk::editjson::Json *value = findLast(source, key);
        if (truthy(value)) addSlider(grade, key, numberOf(value));
    }
    if (onFlag(source, "effectsOn")) {
        const fpk::editjson::Json *vignette = findLast(source, "vignette");
        if (truthy(vignette)) addSlider(grade, "vignette", numberOf(vignette));
        const fpk::editjson::Json *grain = findLast(source, "grain");
        if (numberOf(grain) > 0) addSlider(grade, "grain", numberOf(grain));
    }
    fpk::editjson::Json out;
    out.type = fpk::editjson::Json::Type::Object;
    for (const auto &item : grade.items) putField(out, item.first, numberJson(item.second));
    return out;
}

std::string curvePayload(const fpk::editjson::Json &edit) {
    const fpk::editjson::Json &source = asObject(edit);
    if (!onFlag(source, "curvesOn")) return {};
    const fpk::editjson::Json *curves = findLast(source, "curves");
    std::vector<std::string> parts;
    for (const char *channel : kCurveChannels) {
        const fpk::editjson::Json *points = curves ? findLast(*curves, channel) : nullptr;
        if (!points || points->type != fpk::editjson::Json::Type::Array || points->a.size() < 2) continue;
        std::vector<std::pair<double, double>> clean;
        for (const auto &point : points->a) {
            if (point.type != fpk::editjson::Json::Type::Array || point.a.size() < 2) continue;
            const double x = pyMax(0.0, pyMin(1.0, numberOf(&point.a[0])));
            const double y = pyMax(0.0, pyMin(1.0, numberOf(&point.a[1])));
            clean.emplace_back(x, y);
        }
        if (clean.size() < 2) continue;
        bool straight = true;
        for (const auto &point : clean)
            if (std::fabs(point.second - point.first) > 0.004) straight = false;
        if (straight) continue;
        std::stable_sort(clean.begin(), clean.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
        std::string body;
        for (size_t i = 0; i < clean.size(); ++i) {
            if (i) body += ',';
            body += formatFixed4(clean[i].first);
            body += ',';
            body += formatFixed4(clean[i].second);
        }
        parts.push_back(std::string(channel) + ":" + body);
    }
    return joinText(parts, ';');
}

std::string lookPart(const fpk::editjson::Json &edit) {
    const fpk::editjson::Json &source = asObject(edit);
    const std::string profile = profileId(source);
    if (!creativeProfile(profile)) return {};
    const fpk::editjson::Json *amount = findLast(source, "profileAmount");
    const int strength = isNotNone(amount) ? clampNode(amount, 0, 200) : 100;
    return "look=" + profile + ":" + intText(strength);
}

std::string basePart(const fpk::editjson::Json &edit) {
    const fpk::editjson::Json &source = asObject(edit);
    const std::string profile = profileId(source);
    if (!onFlag(source, "profileOn") || !baseProfile(profile)) return "base=color";
    return "base=" + profile;
}

std::string monoPart(const fpk::editjson::Json &edit) {
    const fpk::editjson::Json &source = asObject(edit);
    if (!isMonochrome(source)) return {};
    const fpk::editjson::Json *mixerNode = findLast(source, "grayMixer");
    const fpk::editjson::Json *mixer =
        mixerNode && mixerNode->type == fpk::editjson::Json::Type::Object && onFlag(source, "hslOn") ? mixerNode : nullptr;
    std::string body = "mono=";
    for (int i = 0; i < 8; ++i) {
        if (i) body += ',';
        const fpk::editjson::Json *value = mixer ? findLast(*mixer, kHslNames[i]) : nullptr;
        body += intText(value ? clampNode(value) : 0);
    }
    return body;
}

std::string parametricPart(const fpk::editjson::Json &edit) {
    const fpk::editjson::Json &source = asObject(edit);
    if (!onFlag(source, "curvesOn")) return {};
    const fpk::editjson::Json *parametric = findLast(source, "parametric");
    if (!parametric || parametric->type != fpk::editjson::Json::Type::Object) return {};
    int values[7];
    for (int i = 0; i < 7; ++i) {
        const fpk::editjson::Json *node = findLast(*parametric, kParametric[i]);
        const int low = std::string(kParametric[i]).find("Split") != std::string::npos ? 0 : -100;
        values[i] = isNotNone(node) ? clampNode(node, low, 100) : kParametricDefault[i];
    }
    if (!values[0] && !values[1] && !values[2] && !values[3]) return {};
    std::string body = "para=";
    for (int i = 0; i < 7; ++i) {
        if (i) body += ',';
        body += intText(values[i]);
    }
    return body;
}

std::string orientPart(const fpk::editjson::Json &edit) {
    const fpk::editjson::Json &source = asObject(edit);
    const fpk::editjson::Json *orientation = findLast(source, "orientation");
    const bool object = orientation && orientation->type == fpk::editjson::Json::Type::Object;
    const double rotate = numberOf(object ? findLast(*orientation, "rotate") : nullptr);
    const double turns = rotate / 90.0;
    if (std::fabs(turns) > 9007199254740992.0)
        throw std::runtime_error("NOT-PORTED: orientation rotate rounds outside the exact int64 range");
    const long long quarters = pyRoundInt(turns);
    if (quarters > std::numeric_limits<long long>::max() / 90 || quarters < std::numeric_limits<long long>::min() / 90)
        throw std::runtime_error("NOT-PORTED: orientation rotate does not fit in int64");
    const long long degrees = pyMod(quarters * 90, 360);
    const int flip = object && truthy(findLast(*orientation, "flip")) ? 1 : 0;
    if (!degrees && !flip) return {};
    return "orient=" + intText(degrees) + "," + intText(flip);
}

fpk::editjson::Json cleanMasks(const fpk::editjson::Json &edit) {
    const fpk::editjson::Json &source = asObject(edit);
    fpk::editjson::Json out;
    out.type = fpk::editjson::Json::Type::Array;
    const fpk::editjson::Json *rows = findLast(source, "masks");
    if (!rows || rows->type != fpk::editjson::Json::Type::Array) return out;
    const size_t limit = std::min<size_t>(rows->a.size(), 8);
    for (size_t index = 0; index < limit; ++index) {
        const fpk::editjson::Json &row = rows->a[index];
        if (row.type != fpk::editjson::Json::Type::Object || (findLast(row, "on") && findLast(row, "on")->type == fpk::editjson::Json::Type::Bool &&
                                                             !findLast(row, "on")->b))
            continue;
        const std::string named = strOr(findLast(row, "kind"), "");
        const bool regionNamed = named.rfind("region:", 0) == 0;
        const std::string region = regionNamed ? named.substr(7) : "";
        const fpk::editjson::Json *kindNode = findLast(row, "kind");
        const bool kindLinear = kindNode && kindNode->type == fpk::editjson::Json::Type::String && kindNode->s == "linear";
        const bool kindSubject = kindNode && kindNode->type == fpk::editjson::Json::Type::String && kindNode->s == "subject";
        const bool linear = kindLinear || region == "sky";
        if (!region.empty() && !regionId(region)) continue;
        const std::string kind = !region.empty() ? named : linear ? std::string("linear") : kindSubject ? std::string("subject") : std::string("radial");
        if (linear) {
            const char *keys[] = {"zeroX", "zeroY", "fullX", "fullY"};
            const double fallback[] = {0.5, 0.0, 0.5, 1.0};
            double rounded[4];
            for (int i = 0; i < 4; ++i) {
                const double raw = pyMax(-0.5, pyMin(1.5, numberOf(findLast(row, keys[i]), fallback[i])));
                rounded[i] = pyRound(raw, 4);
            }
            if (rounded[0] == rounded[2] && rounded[1] == rounded[3]) continue;
            fpk::editjson::Json mask;
            mask.type = fpk::editjson::Json::Type::Object;
            putField(mask, "name", stringJson(takeChars(strOr(findLast(row, "name"), "Mask"), 40)));
            putField(mask, "kind", stringJson(kind));
            for (int i = 0; i < 4; ++i) putField(mask, keys[i], numberJson(rounded[i]));
            const fpk::editjson::Json *feather = findLast(row, "feather");
            putField(mask, "feather", numberJson(isNotNone(feather) ? clampNode(feather, 0, 100) : 60));
            putField(mask, "inverted", boolJson(truthy(findLast(row, "inverted"))));
            const double exposure = pyRound(pyMax(-4.0, pyMin(4.0, numberOf(findLast(row, "exposure")))), 2);
            putField(mask, "exposure", numberJson(exposure));
            bool any = exposure != 0.0;
            for (const char *key : kMaskAdjust) {
                const int slider = clampNode(findLast(row, key));
                if (slider) any = true;
                putField(mask, key, numberJson(slider));
            }
            if (any) out.a.push_back(std::move(mask));
        } else {
            const double left = pyMax(-0.5, pyMin(1.5, numberOf(findLast(row, "left"), 0.0)));
            const double top = pyMax(-0.5, pyMin(1.5, numberOf(findLast(row, "top"), 0.0)));
            const double right = pyMax(-0.5, pyMin(1.5, numberOf(findLast(row, "right"), 1.0)));
            const double bottom = pyMax(-0.5, pyMin(1.5, numberOf(findLast(row, "bottom"), 1.0)));
            if (right - left < 0.02 || bottom - top < 0.02) continue;
            fpk::editjson::Json mask;
            mask.type = fpk::editjson::Json::Type::Object;
            putField(mask, "name", stringJson(takeChars(strOr(findLast(row, "name"), "Mask"), 40)));
            putField(mask, "kind", stringJson(kind));
            putField(mask, "left", numberJson(pyRound(left, 4)));
            putField(mask, "top", numberJson(pyRound(top, 4)));
            putField(mask, "right", numberJson(pyRound(right, 4)));
            putField(mask, "bottom", numberJson(pyRound(bottom, 4)));
            const fpk::editjson::Json *feather = findLast(row, "feather");
            putField(mask, "feather", numberJson(isNotNone(feather) ? clampNode(feather, 0, 100) : 60));
            putField(mask, "inverted", boolJson(truthy(findLast(row, "inverted"))));
            const double exposure = pyRound(pyMax(-4.0, pyMin(4.0, numberOf(findLast(row, "exposure")))), 2);
            putField(mask, "exposure", numberJson(exposure));
            bool any = exposure != 0.0;
            for (const char *key : kMaskAdjust) {
                const int slider = clampNode(findLast(row, key));
                if (slider) any = true;
                putField(mask, key, numberJson(slider));
            }
            if (any) out.a.push_back(std::move(mask));
        }
    }
    return out;
}

int maskAmount(const fpk::editjson::Json &edit) {
    const fpk::editjson::Json &source = asObject(edit);
    const fpk::editjson::Json *amount = findLast(source, "maskAmount");
    if (!isNotNone(amount)) return 100;
    return clampNode(amount, 0, 200);
}

std::string masksPart(const fpk::editjson::Json &edit) {
    const fpk::editjson::Json &source = asObject(edit);
    if (!onFlag(source, "masksOn")) return {};
    const fpk::editjson::Json rows = cleanMasks(source);
    const int amount = maskAmount(source);
    if (rows.a.empty() || !amount) return {};
    std::vector<std::string> pieces;
    for (const auto &mask : rows.a) {
        const fpk::editjson::Json *kindNode = findLast(mask, "kind");
        const std::string kind = kindNode && kindNode->type == fpk::editjson::Json::Type::String ? kindNode->s : "";
        const bool regionNamed = kind.rfind("region:", 0) == 0;
        const std::string region = regionNamed ? kind.substr(7) : "";
        const bool linearBox = kind == "linear" || region == "sky";
        const char *boxLinear[] = {"zeroX", "zeroY", "fullX", "fullY"};
        const char *boxRect[] = {"left", "top", "right", "bottom"};
        const char *const *box = linearBox ? boxLinear : boxRect;
        const int code = !region.empty() ? 3 : kind == "linear" ? 1 : kind == "subject" ? 2 : 0;
        std::vector<long long> values;
        if (!region.empty()) {
            values.push_back(code);
            values.push_back(regionId(region));
        } else {
            values.push_back(code);
        }
        for (int i = 0; i < 4; ++i) {
            const fpk::editjson::Json *coord = findLast(mask, box[i]);
            values.push_back(roundScaled(coord ? coord->n : 0, 1000.0, "mask coordinate"));
        }
        const fpk::editjson::Json *feather = findLast(mask, "feather");
        values.push_back(feather && feather->type == fpk::editjson::Json::Type::Number ? static_cast<long long>(feather->n) : 0);
        values.push_back(truthy(findLast(mask, "inverted")) ? 1 : 0);
        const fpk::editjson::Json *exposure = findLast(mask, "exposure");
        values.push_back(roundScaled(exposure ? exposure->n : 0, 100.0, "mask exposure"));
        for (const char *key : kMaskAdjust) {
            const fpk::editjson::Json *slider = findLast(mask, key);
            values.push_back(slider && slider->type == fpk::editjson::Json::Type::Number ? static_cast<long long>(slider->n) : 0);
        }
        std::string piece;
        for (size_t i = 0; i < values.size(); ++i) {
            if (i) piece += ',';
            piece += intText(values[i]);
        }
        pieces.push_back(piece);
    }
    return "masks=" + intText(amount) + ";" + joinText(pieces, ';');
}

std::string noisePart(const fpk::editjson::Json &edit) {
    const fpk::editjson::Json &source = asObject(edit);
    if (!onFlag(source, "detailOn") || !(truthy(findLast(source, "noiseLuma")) || truthy(findLast(source, "noiseColor"))))
        return {};
    const int values[] = {orValue(source, "noiseLumaDetail", 50, 0, 100), orValue(source, "noiseLumaContrast", 0, 0, 100),
                          orValue(source, "noiseColorDetail", 50, 0, 100), orValue(source, "noiseColorSmooth", 50, 0, 100)};
    if (values[0] == 50 && values[1] == 0 && values[2] == 50 && values[3] == 50) return {};
    return "nr=" + intText(values[0]) + "," + intText(values[1]) + "," + intText(values[2]) + "," + intText(values[3]);
}

std::string lensManualPart(const fpk::editjson::Json &edit) {
    const fpk::editjson::Json &source = asObject(edit);
    if (!onFlag(source, "lensOn")) return {};
    const int values[] = {orValue(source, "lensVignette", 0, -100, 100), orValue(source, "lensVignetteMid", 50, 0, 100),
                          orValue(source, "defringePurple", 0, 0, 20), orValue(source, "defringeGreen", 0, 0, 20)};
    if (!(values[0] || values[2] || values[3])) return {};
    return "lensfx=" + intText(values[0]) + "," + intText(values[1]) + "," + intText(values[2]) + "," + intText(values[3]);
}

std::string transformPart(const fpk::editjson::Json &edit) {
    const fpk::editjson::Json &source = asObject(edit);
    if (!onFlag(source, "transformOn")) return {};
    const double rotate = pyMax(-10.0, pyMin(10.0, numberOf(findLast(source, "perspRotate"))));
    const long long rotateTenths = roundScaled(rotate, 10.0, "perspRotate");
    const long long values[] = {orValue(source, "perspVertical", 0, -100, 100), orValue(source, "perspHorizontal", 0, -100, 100),
                                rotateTenths, orValue(source, "perspAspect", 0, -100, 100), orValue(source, "perspScale", 100, 50, 150),
                                orValue(source, "perspX", 0, -100, 100), orValue(source, "perspY", 0, -100, 100)};
    if (values[0] == 0 && values[1] == 0 && values[2] == 0 && values[3] == 0 && values[4] == 100 && values[5] == 0 && values[6] == 0)
        return {};
    std::string body = "persp=";
    for (int i = 0; i < 7; ++i) {
        if (i) body += ',';
        body += intText(values[i]);
    }
    return body;
}

std::string cropPayload(const fpk::editjson::Json &edit) {
    const fpk::editjson::Json &source = asObject(edit);
    if (!onFlag(source, "cropOn")) return {};
    const fpk::editjson::Json *crop = findLast(source, "crop");
    if (!crop || crop->type != fpk::editjson::Json::Type::Object) return {};
    const double left = pyMax(0.0, pyMin(1.0, numberOf(findLast(*crop, "left"), 0.0)));
    const double top = pyMax(0.0, pyMin(1.0, numberOf(findLast(*crop, "top"), 0.0)));
    const double right = pyMax(0.0, pyMin(1.0, numberOf(findLast(*crop, "right"), 1.0)));
    const double bottom = pyMax(0.0, pyMin(1.0, numberOf(findLast(*crop, "bottom"), 1.0)));
    const double angle = pyMax(-45.0, pyMin(45.0, numberOf(findLast(*crop, "angle"), 0.0)));
    const long long thousandths[] = {roundScaled(left, 1000.0, "crop"), roundScaled(top, 1000.0, "crop"),
                                     roundScaled(right, 1000.0, "crop"), roundScaled(bottom, 1000.0, "crop")};
    const long long hundredths = roundScaled(angle, 100.0, "crop angle");
    if (thousandths[0] == 0 && thousandths[1] == 0 && thousandths[2] == 1000 && thousandths[3] == 1000 && !hundredths)
        return {};
    if (thousandths[2] - thousandths[0] < 20 || thousandths[3] - thousandths[1] < 20) return {};
    return "crop=" + intText(thousandths[0]) + "," + intText(thousandths[1]) + "," + intText(thousandths[2]) + "," +
           intText(thousandths[3]) + "," + intText(hundredths);
}

std::string developPayload(const fpk::editjson::Json &edit, bool withCrop) {
    const fpk::editjson::Json &source = asObject(edit);
    std::vector<std::string> parts;
    for (const std::string &part : {basePart(source), lookPart(source), monoPart(source), parametricPart(source), orientPart(source),
                                    masksPart(source), noisePart(source), lensManualPart(source), transformPart(source)})
        pushPart(parts, part);
    if (onFlag(source, "hslOn") && !isMonochrome(source)) {
        const fpk::editjson::Json *hsl = findLast(source, "hsl");
        const bool object = hsl && hsl->type == fpk::editjson::Json::Type::Object;
        std::vector<std::string> rows;
        for (const char *name : kHslNames) {
            const fpk::editjson::Json *row = object ? findLast(*hsl, name) : nullptr;
            if (!row || row->type != fpk::editjson::Json::Type::Object) row = nullptr;
            const int hue = clampNode(row ? findLast(*row, "hue") : nullptr);
            const int sat = namedClamp(row, "saturation", "sat");
            const int lum = namedClamp(row, "luminance", "lum");
            if (hue || sat || lum) rows.push_back(std::string(name) + ":" + intText(hue) + "," + intText(sat) + "," + intText(lum));
        }
        if (!rows.empty()) parts.push_back("hsl=" + joinText(rows, ';'));
    }
    if (onFlag(source, "gradingOn")) {
        const fpk::editjson::Json *grading = findLast(source, "grading");
        const bool object = grading && grading->type == fpk::editjson::Json::Type::Object;
        std::vector<std::string> rows;
        for (const char *name : kRegions) {
            const fpk::editjson::Json *row = object ? findLast(*grading, name) : nullptr;
            if (!row || row->type != fpk::editjson::Json::Type::Object) continue;
            const fpk::editjson::Json *flag = findLast(*row, "on");
            if (flag && flag->type == fpk::editjson::Json::Type::Bool && !flag->b) continue;
            const int hue = clampNode(findLast(*row, "hue"), 0, 360);
            const int sat = clampNode(findLast(*row, "sat"), 0, 100);
            const int lum = clampNode(findLast(*row, "lum"));
            if (hue || sat || lum) rows.push_back(std::string(name) + ":" + intText(hue) + "," + intText(sat) + "," + intText(lum));
        }
        if (!rows.empty()) {
            const fpk::editjson::Json *blend = object ? findLast(*grading, "blending") : nullptr;
            const int blendValue = isNotNone(blend) ? clampNode(blend, 0, 100) : 50;
            const fpk::editjson::Json *balance = object ? findLast(*grading, "balance") : nullptr;
            parts.push_back("grade=" + joinText(rows, ';') + ";blend:" + intText(blendValue) +
                            ";balance:" + intText(clampNode(balance)));
        }
    }
    if (onFlag(source, "detailOn") && (truthy(findLast(source, "sharpen")) || truthy(findLast(source, "noiseLuma")) ||
                                       truthy(findLast(source, "noiseColor")))) {
        const fpk::editjson::Json *radiusNode = findLast(source, "sharpenRadius");
        const long long radius = isNotNone(radiusNode) ? roundScaled(numberOf(radiusNode, 1.0), 10.0, "sharpenRadius") : 10;
        const fpk::editjson::Json *detailNode = findLast(source, "sharpenDetail");
        const int detail = isNotNone(detailNode) ? clampNode(detailNode, 0, 100) : 25;
        parts.push_back("detail=" + intText(clampNode(findLast(source, "sharpen"), 0, 150)) + "," + intText(radius) + "," +
                        intText(detail) + "," + intText(clampNode(findLast(source, "sharpenMask"), 0, 100)) + "," +
                        intText(clampNode(findLast(source, "noiseLuma"), 0, 100)) + "," +
                        intText(clampNode(findLast(source, "noiseColor"), 0, 100)));
    }
    if (onFlag(source, "calibrationOn")) {
        const char *keys[] = {"calShadowTint", "calRedHue", "calRedSat", "calGreenHue", "calGreenSat", "calBlueHue", "calBlueSat"};
        std::string body;
        bool any = false;
        for (const char *key : keys) {
            const int value = clampNode(findLast(source, key));
            if (value) any = true;
            if (!body.empty()) body += ',';
            body += intText(value);
        }
        if (any) parts.push_back("cal=" + body);
    }
    if (onFlag(source, "effectsOn") && (truthy(findLast(source, "vignette")) || numberOf(findLast(source, "grain")) > 0)) {
        const fpk::editjson::Json *mid = findLast(source, "vignetteMid");
        const fpk::editjson::Json *feather = findLast(source, "vignetteFeather");
        const fpk::editjson::Json *size = findLast(source, "grainSize");
        const fpk::editjson::Json *rough = findLast(source, "grainRough");
        parts.push_back("fx=" + intText(isNotNone(mid) ? clampNode(mid, 0, 100) : 50) + "," +
                        intText(clampNode(findLast(source, "vignetteRound"))) + "," +
                        intText(isNotNone(feather) ? clampNode(feather, 0, 100) : 50) + "," +
                        intText(clampNode(findLast(source, "vignetteHighlights"), 0, 100)) + "," +
                        intText(isNotNone(size) ? clampNode(size, 0, 100) : 25) + "," +
                        intText(isNotNone(rough) ? clampNode(rough, 0, 100) : 50));
    }
    if (onFlag(source, "lensOn") && (truthy(findLast(source, "lensCa")) || truthy(findLast(source, "lensProfile")))) {
        parts.push_back(std::string("lens=") + (truthy(findLast(source, "lensCa")) ? "1" : "0") + "," +
                        (truthy(findLast(source, "lensProfile")) ? "1" : "0"));
    }
    const std::string crop = cropPayload(source);
    if (!crop.empty() && withCrop) {
        parts.push_back(crop);
    } else if (!crop.empty() && onFlag(source, "effectsOn") &&
               (truthy(findLast(source, "vignette")) || numberOf(findLast(source, "grain")) > 0)) {
        parts.push_back(crop);
        parts.push_back("uncut=1");
    }
    return joinText(parts, '|');
}

EngineInputs panelToEngine(const fpk::editjson::Json &edit) {
    const fpk::editjson::Json &source = asObject(edit);
    EngineInputs out;
    out.grade = engineGrade(source);
    out.curve = curvePayload(source);
    out.develop = developPayload(source, true);
    return out;
}

bool panelHasEdits(const fpk::editjson::Json &edit) {
    if (edit.type != fpk::editjson::Json::Type::Object) return false;
    const EngineInputs inputs = panelToEngine(edit);
    for (const auto &item : inputs.grade.o) {
        if (item.first == "strength") continue;
        if (item.second.type == fpk::editjson::Json::Type::Number && item.second.n != 0.0) return true;
    }
    return !inputs.curve.empty() || !inputs.develop.empty();
}

std::string panelEngineJson(const fpk::editjson::Json &edit, bool withCrop) {
    if (withCrop) {
        const EngineInputs inputs = panelToEngine(edit);
        return resultJson(inputs.grade, inputs.curve, inputs.develop);
    }
    const fpk::editjson::Json &source = asObject(edit);
    return resultJson(engineGrade(source), curvePayload(source), developPayload(source, false));
}

}  // namespace fpk::edit
