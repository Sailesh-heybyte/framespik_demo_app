#include "edit_styles.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "json_dump.h"

namespace fpk::edit {

namespace {

struct Limit {
    const char *name;
    double low;
    double high;
};

// _LIMITS. A name that is not here uses (-100, 100), as dict.get does.
const Limit kLimits[] = {{"vignette", -50.0, 0.0}, {"grain", 0.0, 50.0}};

const std::pair<const char *, int> kMoves[] = {
    {"contrast", 12}, {"clarity", 8}, {"grain", 14}, {"vignette", -12},
};

const std::pair<const char *, int> kBwMixer[] = {
    {"red", 10}, {"orange", 18}, {"yellow", 8}, {"green", -10},
    {"aqua", -12}, {"blue", -22}, {"purple", -6}, {"magenta", 4},
};

// Python str.isspace(), including the Cc separators Python still treats as space.
bool pythonSpace(char32_t cp) {
    switch (cp) {
    case 0x0009:
    case 0x000A:
    case 0x000B:
    case 0x000C:
    case 0x000D:
    case 0x001C:
    case 0x001D:
    case 0x001E:
    case 0x001F:
    case 0x0020:
    case 0x0085:
    case 0x00A0:
    case 0x1680:
    case 0x2028:
    case 0x2029:
    case 0x202F:
    case 0x205F:
    case 0x3000:
        return true;
    default:
        return cp >= 0x2000 && cp <= 0x200A;
    }
}

// ASCII lower, plus U+212A KELVIN SIGN → 'k'. A scan of str.lower() over
// chr(128)..U+10FFFF in the desktop venv found that as the only non-ASCII
// character whose lower() is ASCII. Every other non-ASCII character stays
// non-ASCII, so it cannot spell an alias.
char32_t pythonLower(char32_t cp) {
    if (cp >= U'A' && cp <= U'Z') return cp - U'A' + U'a';
    if (cp == 0x212A) return U'k';
    return cp;
}

bool decodeUtf8(const std::string &text, std::vector<char32_t> &out) {
    const auto *bytes = reinterpret_cast<const unsigned char *>(text.data());
    const std::size_t n = text.size();
    std::size_t i = 0;
    while (i < n) {
        const unsigned char lead = bytes[i];
        char32_t cp = 0;
        std::size_t need = 0;
        if (lead < 0x80) {
            cp = lead;
            need = 1;
        } else if ((lead & 0xE0) == 0xC0) {
            cp = lead & 0x1F;
            need = 2;
        } else if ((lead & 0xF0) == 0xE0) {
            cp = lead & 0x0F;
            need = 3;
        } else if ((lead & 0xF8) == 0xF0) {
            cp = lead & 0x07;
            need = 4;
        } else {
            return false;
        }
        if (i + need > n) return false;
        for (std::size_t k = 1; k < need; ++k) {
            const unsigned char cont = bytes[i + k];
            if ((cont & 0xC0) != 0x80) return false;
            cp = (cp << 6) | (cont & 0x3F);
        }
        if (need == 2 && cp < 0x80) return false;
        if (need == 3 && cp < 0x800) return false;
        if (need == 4 && cp < 0x10000) return false;
        if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return false;
        out.push_back(cp);
        i += need;
    }
    return true;
}

void appendCp(std::string &out, char32_t cp) {
    if (cp < 0x80) {
        out.push_back(static_cast<char>(cp));
        return;
    }
    if (cp < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        return;
    }
    if (cp < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        return;
    }
    out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
}

// Python 3 round(value) for a finite double: half to even, not C round().
// _clamp only calls this after max/min into [-100, 100], where every integer is exact.
long pythonRound(double value) {
    if (!std::isfinite(value)) throw std::runtime_error("applyStyle: round of a non-finite number");
    double whole = 0.0;
    const double frac = std::modf(value, &whole);
    if (frac == 0.0) return static_cast<long>(whole);
    const double mag = std::fabs(frac);
    if (mag < 0.5) return static_cast<long>(whole);
    if (mag > 0.5) {
        const double step = value > 0.0 ? 1.0 : -1.0;
        return static_cast<long>(whole + step);
    }
    const long base = static_cast<long>(whole);
    if (base % 2 == 0) return base;
    return value > 0.0 ? base + 1 : base - 1;
}

// _clamp: int(round(max(low, min(high, value)))).
int clampStyle(const std::string &name, double value) {
    double low = -100.0;
    double high = 100.0;
    for (const Limit &limit : kLimits) {
        if (name == limit.name) {
            low = limit.low;
            high = limit.high;
            break;
        }
    }
    const double clamped = std::max(low, std::min(high, value));
    return static_cast<int>(pythonRound(clamped));
}

void setKey(fpk::editjson::Json &obj, const std::string &key, fpk::editjson::Json value) {
    for (auto &item : obj.o) {
        if (item.first == key) {
            item.second = std::move(value);
            return;
        }
    }
    obj.o.emplace_back(key, std::move(value));
}

void popKey(fpk::editjson::Json &obj, const std::string &key) {
    obj.o.erase(std::remove_if(obj.o.begin(), obj.o.end(),
                               [&](const auto &item) { return item.first == key; }),
                obj.o.end());
}

// out.get(name, 0) + move. A bool is an int in Python (True is 1). Anything else raises.
double slider(const fpk::editjson::Json &obj, const std::string &name) {
    const fpk::editjson::Json *node = obj.find(name);
    if (!node) return 0.0;
    if (node->type == fpk::editjson::Json::Type::Number) return node->n;
    if (node->type == fpk::editjson::Json::Type::Bool) return node->b ? 1.0 : 0.0;
    throw std::runtime_error("applyStyle: '" + name + "' is not a number");
}

// dict(mask, warmth=0, saturation=0). Objects only. A string or array can be a
// Python pair iterable (dict('ab'), dict([['a', 1]])); that constructor is not ported.
fpk::editjson::Json styledMask(const fpk::editjson::Json &mask) {
    using fpk::editjson::Json;
    if (mask.type == Json::Type::Array || mask.type == Json::Type::String) {
        throw std::runtime_error(
            "NOT-PORTED: applyStyle mask uses Python dict() on a non-object iterable");
    }
    if (mask.type != Json::Type::Object) throw std::runtime_error("applyStyle: mask is not a mapping");
    Json copy = mask;
    setKey(copy, "warmth", jsonNum(0));
    setKey(copy, "saturation", jsonNum(0));
    return copy;
}

}  // namespace

std::string normalizeStyle(const std::string &value) {
    std::vector<char32_t> cps;
    if (!decodeUtf8(value, cps)) throw std::runtime_error("normalizeStyle: value is not UTF-8");
    std::size_t begin = 0;
    std::size_t end = cps.size();
    while (begin < end && pythonSpace(cps[begin])) ++begin;
    while (end > begin && pythonSpace(cps[end - 1])) --end;
    std::string text;
    text.reserve(end - begin);
    for (std::size_t i = begin; i < end; ++i) appendCp(text, pythonLower(cps[i]));
    if (text == "b&w" || text == "blackwhite" || text == "black-and-white" || text == "mono" ||
        text == "monochrome" || text == "bw")
        return "bw";
    return defaultStyle;
}

fpk::editjson::Json applyStyle(const fpk::editjson::Json &panel, const std::string &style,
                               const std::string &light) {
    using fpk::editjson::Json;
    // The desktop signature takes light and never reads it.
    (void)light;
    if (panel.type == Json::Type::Array || panel.type == Json::Type::String) {
        throw std::runtime_error(
            "NOT-PORTED: applyStyle panel is not an object (Python dict() on a pair iterable is not ported)");
    }
    if (panel.type != Json::Type::Object) throw std::runtime_error("applyStyle: panel is not an object");
    Json out = panel;
    if (normalizeStyle(style) != "bw") return out;
    for (const auto &move : kMoves) {
        const double current = slider(out, move.first);
        const int clamped = clampStyle(move.first, current + static_cast<double>(move.second));
        setKey(out, move.first, jsonNum(clamped));
    }
    setKey(out, "profile", jsonStr("monochrome"));
    setKey(out, "profileOn", jsonBool(true));
    Json mixer;
    mixer.type = Json::Type::Object;
    for (const auto &band : kBwMixer) mixer.o.emplace_back(band.first, jsonNum(band.second));
    setKey(out, "grayMixer", std::move(mixer));
    popKey(out, "hsl");
    setKey(out, "vibrance", jsonNum(0));
    setKey(out, "saturation", jsonNum(0));
    const Json *masks = out.find("masks");
    if (masks && masks->type == Json::Type::Array) {
        Json replaced;
        replaced.type = Json::Type::Array;
        replaced.a.reserve(masks->a.size());
        for (const Json &mask : masks->a) replaced.a.push_back(styledMask(mask));
        setKey(out, "masks", std::move(replaced));
    }
    return out;
}

}  // namespace fpk::edit
