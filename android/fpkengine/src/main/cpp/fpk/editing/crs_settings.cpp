#include "crs_settings.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <regex>
#include <stdexcept>

// Python round(). pyjson.h defines these in fpk::edit. roundInt is
// int(round(value)): half to even, the same ties as Python 3 round.
//   double pyRound(double value, int ndigits);  // round(value, ndigits) -> float
//   std::int64_t roundInt(double value);        // int(round(value))
//   long long pyRoundInt(double value);         // same integer as roundInt
#if defined(__has_include) && __has_include("pyjson.h")
#include "pyjson.h"
#else
namespace fpk::edit {
double pyRound(double value, int ndigits);
long long pyRoundInt(double value);
}  // namespace fpk::edit
#endif

namespace fpk::edit {

namespace {

struct Cp {
    char32_t cp;
    std::size_t next;
};

bool nextCp(const std::string &text, std::size_t i, Cp &out) {
    if (i >= text.size()) return false;
    const unsigned char c = static_cast<unsigned char>(text[i]);
    auto bad = [&] {
        out.cp = c;
        out.next = i + 1;
    };
    if (c < 0x80) {
        out.cp = c;
        out.next = i + 1;
        return true;
    }
    std::size_t need = 0;
    char32_t cp = 0;
    if ((c & 0xE0) == 0xC0) {
        need = 2;
        cp = c & 0x1F;
    } else if ((c & 0xF0) == 0xE0) {
        need = 3;
        cp = c & 0x0F;
    } else if ((c & 0xF8) == 0xF0) {
        need = 4;
        cp = c & 0x07;
    } else {
        bad();
        return true;
    }
    if (i + need > text.size()) {
        bad();
        return true;
    }
    for (std::size_t k = 1; k < need; ++k) {
        const unsigned char cc = static_cast<unsigned char>(text[i + k]);
        if ((cc & 0xC0) != 0x80) {
            bad();
            return true;
        }
        cp = (cp << 6) | (cc & 0x3F);
    }
    out.cp = cp;
    out.next = i + need;
    return true;
}

bool pyIsSpace(char32_t cp) {
    if (cp == 0x09 || cp == 0x0A || cp == 0x0B || cp == 0x0C || cp == 0x0D) return true;
    if (cp >= 0x1C && cp <= 0x20) return true;
    if (cp == 0x85 || cp == 0xA0 || cp == 0x1680) return true;
    if (cp >= 0x2000 && cp <= 0x200A) return true;
    return cp == 0x2028 || cp == 0x2029 || cp == 0x202F || cp == 0x205F || cp == 0x3000;
}

void appendUtf8(std::string &out, char32_t cp) {
    if (cp <= 0x7F) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

struct HtmlEnt {
    const char *name;
    const char *value;
};

#include "crs_settings_html.inc"

int cmpKey(const char *key, std::size_t n, const char *ent) {
    const std::size_t m = std::strlen(ent);
    const std::size_t k = n < m ? n : m;
    const int cmp = std::memcmp(key, ent, k);
    if (cmp != 0) return cmp;
    if (n < m) return -1;
    if (n > m) return 1;
    return 0;
}

const HtmlEnt *findHtml(const char *key, std::size_t n) {
    const int count = static_cast<int>(sizeof kHtml5 / sizeof kHtml5[0]);
    int lo = 0;
    int hi = count;
    while (lo < hi) {
        const int mid = lo + (hi - lo) / 2;
        const int cmp = cmpKey(key, n, kHtml5[mid].name);
        if (cmp == 0) return &kHtml5[mid];
        if (cmp < 0) hi = mid;
        else lo = mid + 1;
    }
    return nullptr;
}

std::string replaceNamed(const std::string &body) {
    if (const HtmlEnt *exact = findHtml(body.data(), body.size())) return exact->value;
    if (body.size() >= 2) {
        for (std::size_t n = body.size() - 1; n >= 2; --n) {
            if (const HtmlEnt *hit = findHtml(body.data(), n)) return std::string(hit->value) + body.substr(n);
            if (n == 2) break;
        }
    }
    return "&" + body;
}

bool htmlCharref(std::uint32_t n, char32_t &out) {
    switch (n) {
        case 0x00: out = 0xFFFD; return true;
        case 0x0D: out = 0x0D; return true;
        case 0x80: out = 0x20AC; return true;
        case 0x81: out = 0x81; return true;
        case 0x82: out = 0x201A; return true;
        case 0x83: out = 0x0192; return true;
        case 0x84: out = 0x201E; return true;
        case 0x85: out = 0x2026; return true;
        case 0x86: out = 0x2020; return true;
        case 0x87: out = 0x2021; return true;
        case 0x88: out = 0x02C6; return true;
        case 0x89: out = 0x2030; return true;
        case 0x8A: out = 0x0160; return true;
        case 0x8B: out = 0x2039; return true;
        case 0x8C: out = 0x0152; return true;
        case 0x8D: out = 0x8D; return true;
        case 0x8E: out = 0x017D; return true;
        case 0x8F: out = 0x8F; return true;
        case 0x90: out = 0x90; return true;
        case 0x91: out = 0x2018; return true;
        case 0x92: out = 0x2019; return true;
        case 0x93: out = 0x201C; return true;
        case 0x94: out = 0x201D; return true;
        case 0x95: out = 0x2022; return true;
        case 0x96: out = 0x2013; return true;
        case 0x97: out = 0x2014; return true;
        case 0x98: out = 0x02DC; return true;
        case 0x99: out = 0x2122; return true;
        case 0x9A: out = 0x0161; return true;
        case 0x9B: out = 0x203A; return true;
        case 0x9C: out = 0x0153; return true;
        case 0x9D: out = 0x9D; return true;
        case 0x9E: out = 0x017E; return true;
        case 0x9F: out = 0x0178; return true;
        default: return false;
    }
}

bool invalidCodepoint(std::uint32_t n) {
    if (n >= 0x1 && n <= 0x8) return true;
    if (n == 0xB) return true;
    if (n >= 0xE && n <= 0x1F) return true;
    if (n >= 0x7F && n <= 0x9F) return true;
    if (n >= 0xFDD0 && n <= 0xFDEF) return true;
    return (n & 0xFFFE) == 0xFFFE;
}

std::string replaceNumeric(const std::string &body) {
    const bool hex = body.size() > 1 && (body[1] == 'x' || body[1] == 'X');
    const std::size_t first = hex ? 2 : 1;
    std::uint64_t num = 0;
    bool overflow = false;
    for (std::size_t i = first; i < body.size(); ++i) {
        if (body[i] == ';') break;
        int digit = 0;
        if (hex) {
            const unsigned char c = static_cast<unsigned char>(body[i]);
            if (c >= '0' && c <= '9') digit = c - '0';
            else if (c >= 'a' && c <= 'f') digit = c - 'a' + 10;
            else digit = c - 'A' + 10;
        } else {
            digit = body[i] - '0';
        }
        const unsigned base = hex ? 16u : 10u;
        if (num > (std::numeric_limits<std::uint64_t>::max() - static_cast<unsigned>(digit)) / base) overflow = true;
        else num = num * base + static_cast<unsigned>(digit);
    }
    std::string out;
    char32_t mapped = 0;
    if (!overflow && htmlCharref(static_cast<std::uint32_t>(num), mapped)) {
        appendUtf8(out, mapped);
        return out;
    }
    if (overflow || num > 0x10FFFF || (num >= 0xD800 && num <= 0xDFFF)) {
        appendUtf8(out, 0xFFFD);
        return out;
    }
    if (invalidCodepoint(static_cast<std::uint32_t>(num))) return out;
    appendUtf8(out, static_cast<char32_t>(num));
    return out;
}

bool namedChar(unsigned char c) {
    return c != '\t' && c != '\n' && c != '\f' && c != ' ' && c != '<' && c != '&' && c != '#' && c != ';';
}

bool isAsciiWord(unsigned char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
}

bool startsWithFold(const std::string &text, std::size_t i, const char *lowerLit, std::size_t n) {
    if (i + n > text.size()) return false;
    for (std::size_t k = 0; k < n; ++k) {
        unsigned char a = static_cast<unsigned char>(text[i + k]);
        if (a >= 'A' && a <= 'Z') a = static_cast<unsigned char>(a - 'A' + 'a');
        if (a != static_cast<unsigned char>(lowerLit[k])) return false;
    }
    return true;
}

std::size_t findLookOpen(const std::string &text, std::size_t from) {
    for (std::size_t i = from; i < text.size(); ++i) {
        if (!startsWithFold(text, i, "<crs:look", 9)) continue;
        if (i + 9 < text.size() && isAsciiWord(static_cast<unsigned char>(text[i + 9]))) continue;
        return i;
    }
    return std::string::npos;
}

std::size_t findLookClose(const std::string &text, std::size_t from) {
    for (std::size_t i = from; i < text.size(); ++i)
        if (startsWithFold(text, i, "</crs:look>", 11)) return i + 11;
    return std::string::npos;
}

std::string withoutLook(const std::string &body) {
    std::string out;
    std::size_t copied = 0;
    std::size_t search = 0;
    while (search < body.size()) {
        const std::size_t start = findLookOpen(body, search);
        if (start == std::string::npos) break;
        const std::size_t close = findLookClose(body, start + 9);
        if (close == std::string::npos) {
            search = start + 1;
            continue;
        }
        out.append(body, copied, start - copied);
        copied = close;
        search = close;
    }
    out.append(body, copied, std::string::npos);
    return out;
}

bool firstLook(const std::string &text, std::size_t &start, std::size_t &end) {
    std::size_t search = 0;
    while (search < text.size()) {
        const std::size_t open = findLookOpen(text, search);
        if (open == std::string::npos) return false;
        const std::size_t close = findLookClose(text, open + 9);
        if (close == std::string::npos) {
            search = open + 1;
            continue;
        }
        start = open;
        end = close;
        return true;
    }
    return false;
}

fpk::editjson::Json numJson(double value) {
    fpk::editjson::Json n;
    n.type = fpk::editjson::Json::Type::Number;
    n.n = value;
    return n;
}

const std::string *fieldOr(const std::map<std::string, std::string> &found, const char *primary, const char *legacy) {
    auto it = found.find(primary);
    if (it != found.end()) return &it->second;
    if (legacy) {
        it = found.find(legacy);
        if (it != found.end()) return &it->second;
    }
    return nullptr;
}

}  // namespace

std::string pythonText(const std::string &raw) {
    std::string out;
    out.reserve(raw.size());
    for (std::size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] == '\r') {
            out.push_back('\n');
            if (i + 1 < raw.size() && raw[i + 1] == '\n') ++i;
        } else {
            out.push_back(raw[i]);
        }
    }
    return out;
}

std::string pyStrip(const std::string &text) {
    std::size_t begin = 0;
    while (begin < text.size()) {
        Cp step;
        nextCp(text, begin, step);
        if (!pyIsSpace(step.cp)) break;
        begin = step.next;
    }
    std::size_t end = text.size();
    while (end > begin) {
        std::size_t i = end - 1;
        while (i > begin && (static_cast<unsigned char>(text[i]) & 0xC0) == 0x80) --i;
        Cp step;
        nextCp(text, i, step);
        if (step.next != end || !pyIsSpace(step.cp)) break;
        end = i;
    }
    return text.substr(begin, end - begin);
}

std::string pyFold(const std::string &text) {
    std::string out = pyStrip(text);
    for (char &c : out)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return out;
}

std::string pyCollapseSpace(const std::string &text) {
    std::string out;
    bool pending = false;
    bool started = false;
    for (std::size_t i = 0; i < text.size();) {
        Cp step;
        nextCp(text, i, step);
        if (pyIsSpace(step.cp)) {
            if (started) pending = true;
        } else {
            if (pending) out.push_back(' ');
            out.append(text, i, step.next - i);
            pending = false;
            started = true;
        }
        i = step.next;
    }
    return out;
}

std::string pyFirstChars(const std::string &text, std::size_t count) {
    std::size_t i = 0;
    std::size_t seen = 0;
    while (i < text.size() && seen < count) {
        Cp step;
        nextCp(text, i, step);
        i = step.next;
        ++seen;
    }
    return text.substr(0, i);
}

std::string htmlUnescape(const std::string &text) {
    if (text.find('&') == std::string::npos) return text;
    std::string out;
    for (std::size_t i = 0; i < text.size();) {
        if (text[i] != '&') {
            out.push_back(text[i]);
            ++i;
            continue;
        }
        const std::size_t start = i + 1;
        std::size_t end = std::string::npos;
        if (start < text.size() && text[start] == '#') {
            std::size_t k = start + 1;
            if (k < text.size() && (text[k] == 'x' || text[k] == 'X')) {
                const std::size_t digits = k + 1;
                std::size_t hex = 0;
                k = digits;
                while (k < text.size()) {
                    const unsigned char c = static_cast<unsigned char>(text[k]);
                    const bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
                    if (!ok) break;
                    ++hex;
                    ++k;
                }
                if (hex) {
                    if (k < text.size() && text[k] == ';') ++k;
                    end = k;
                }
            } else {
                std::size_t digits = 0;
                while (k < text.size() && text[k] >= '0' && text[k] <= '9') {
                    ++digits;
                    ++k;
                }
                if (digits) {
                    if (k < text.size() && text[k] == ';') ++k;
                    end = k;
                }
            }
        }
        if (end == std::string::npos) {
            std::size_t j = start;
            const std::size_t limit = std::min(text.size(), start + 32);
            while (j < limit && namedChar(static_cast<unsigned char>(text[j]))) ++j;
            if (j > start) {
                if (j < text.size() && text[j] == ';') ++j;
                end = j;
            }
        }
        if (end == std::string::npos) {
            out.push_back('&');
            ++i;
            continue;
        }
        const std::string body = text.substr(start, end - start);
        if (!body.empty() && body[0] == '#') out += replaceNumeric(body);
        else out += replaceNamed(body);
        i = end;
    }
    return out;
}

double crsAmount(const std::string &text) {
    std::string body;
    body.reserve(text.size());
    for (char c : text)
        if (c != '+') body.push_back(c);
    body = pyStrip(body);
    if (body.empty()) return 0.0;
    if (body.find('_') != std::string::npos)
        throw std::runtime_error("NOT-PORTED: amount() underscore in a float");
    std::string folded = body;
    for (char &c : folded)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    if (folded == "inf" || folded == "infinity") return std::numeric_limits<double>::infinity();
    if (folded == "-inf" || folded == "-infinity") return -std::numeric_limits<double>::infinity();
    if (folded == "nan" || folded == "-nan") return 0.0;
    for (char c : body)
        if (c == 'x' || c == 'X') return 0.0;
    try {
        std::size_t used = 0;
        const double number = std::stod(body, &used);
        if (used != body.size()) return 0.0;
        if (number != number) return 0.0;
        return number;
    } catch (...) {
        return 0.0;
    }
}

std::map<std::string, std::string> crsAttributes(const std::string &tag) {
    std::map<std::string, std::string> found;
    static const std::regex re("crs:([A-Za-z][A-Za-z0-9_]*)\\s*=\\s*\"([^\"]*)\"");
    for (auto it = std::sregex_iterator(tag.begin(), tag.end(), re); it != std::sregex_iterator(); ++it)
        found[(*it)[1].str()] = htmlUnescape((*it)[2].str());
    return found;
}

std::string crsDescriptionTag(const std::string &content) {
    static const std::regex re("<rdf:Description\\b[^>]*>", std::regex::icase);
    std::smatch match;
    if (!std::regex_search(content, match, re)) return {};
    return match.str();
}

CurveMap curvePairs(const std::string &body) {
    CurveMap found;
    for (int i = 0; i < 4; ++i) {
        const std::regex element("<crs:" + std::string(kCurveCrs[i]) + ">\\s*<rdf:Seq>([\\s\\S]*?)</rdf:Seq>");
        std::smatch match;
        if (!std::regex_search(body, match, element)) continue;
        const std::regex pair("<rdf:li>\\s*(-?\\d+(?:\\.\\d+)?)\\s*,\\s*(-?\\d+(?:\\.\\d+)?)\\s*</rdf:li>");
        CurvePairs points;
        const std::string chunk = match[1].str();
        for (auto it = std::sregex_iterator(chunk.begin(), chunk.end(), pair); it != std::sregex_iterator(); ++it)
            points.emplace_back(roundInt(std::stod((*it)[1].str())), roundInt(std::stod((*it)[2].str())));
        if (!points.empty()) found.emplace_back(kCurveKeys[i], std::move(points));
    }
    return found;
}

fpk::editjson::Json panelFromFields(const std::map<std::string, std::string> &found, const CurveMap &curves) {
    using fpk::editjson::Json;
    Json edit;
    edit.type = Json::Type::Object;
    auto putNum = [&](const std::string &key, double value) { edit.o.emplace_back(key, numJson(value)); };
    auto putBool = [&](const std::string &key, bool value) {
        Json n;
        n.type = Json::Type::Bool;
        n.b = value;
        edit.o.emplace_back(key, std::move(n));
    };
    auto putStr = [&](const std::string &key, const std::string &value) {
        Json n;
        n.type = Json::Type::String;
        n.s = value;
        edit.o.emplace_back(key, std::move(n));
    };
    if (found.count("Exposure2012")) {
        const double stops = pyRound(crsAmount(found.at("Exposure2012")), 2);
        putNum("exposure", pyRound(stops * 20.0, 2));
    }
    for (const FieldName &field : kSliderFields)
        if (found.count(field.crs)) putNum(field.panel, roundInt(crsAmount(found.at(field.crs))));
    if (found.count("PerspectiveRotate"))
        putNum("perspRotate", pyRound(std::max(-10.0, std::min(10.0, crsAmount(found.at("PerspectiveRotate")))), 1));
    if (found.count("SharpenRadius"))
        putNum("sharpenRadius", pyRound(std::max(0.5, std::min(3.0, crsAmount(found.at("SharpenRadius")))), 1));
    static const std::pair<const char *, const char *> kWb[] = {
        {"as shot", "asShot"}, {"auto", "auto"}, {"daylight", "daylight"}, {"cloudy", "cloudy"},
        {"shade", "shade"},    {"tungsten", "tungsten"}, {"fluorescent", "fluorescent"},
        {"flash", "flash"},    {"custom", "custom"}};
    if (found.count("WhiteBalance")) {
        const std::string balance = pyFold(found.at("WhiteBalance"));
        for (const auto &row : kWb)
            if (balance == row.first) putStr("whiteBalance", row.second);
    }
    Json hsl;
    hsl.type = Json::Type::Object;
    Json mixer;
    mixer.type = Json::Type::Object;
    for (int i = 0; i < 8; ++i) {
        const std::string hue = "HueAdjustment" + std::string(kHslCrs[i]);
        const std::string sat = "SaturationAdjustment" + std::string(kHslCrs[i]);
        const std::string lum = "LuminanceAdjustment" + std::string(kHslCrs[i]);
        if (found.count(hue) || found.count(sat) || found.count(lum)) {
            const int h = roundInt(crsAmount(found.count(hue) ? found.at(hue) : "0"));
            const int s = roundInt(crsAmount(found.count(sat) ? found.at(sat) : "0"));
            const int l = roundInt(crsAmount(found.count(lum) ? found.at(lum) : "0"));
            if (h || s || l) {
                Json row;
                row.type = Json::Type::Object;
                row.o = {{"hue", numJson(h)}, {"saturation", numJson(s)}, {"luminance", numJson(l)}};
                hsl.o.emplace_back(kHslKeys[i], std::move(row));
            }
        }
        const std::string gray = "GrayMixer" + std::string(kHslCrs[i]);
        if (found.count(gray)) {
            const int mixed = roundInt(crsAmount(found.at(gray)));
            if (mixed) mixer.o.emplace_back(kHslKeys[i], numJson(mixed));
        }
    }
    if (!hsl.o.empty()) edit.o.emplace_back("hsl", std::move(hsl));
    if (!mixer.o.empty()) edit.o.emplace_back("grayMixer", std::move(mixer));
    struct GradeName {
        const char *key;
        const char *hue;
        const char *sat;
        const char *lum;
        const char *legacyHue;
        const char *legacySat;
    };
    static const GradeName kGrade[] = {
        {"shadows", "SplitToningShadowHue", "SplitToningShadowSaturation", "ColorGradeShadowLum", "ColorGradeShadowHue",
         "ColorGradeShadowSat"},
        {"midtones", "ColorGradeMidtoneHue", "ColorGradeMidtoneSat", "ColorGradeMidtoneLum", nullptr, nullptr},
        {"highlights", "SplitToningHighlightHue", "SplitToningHighlightSaturation", "ColorGradeHighlightLum",
         "ColorGradeHighlightHue", "ColorGradeHighlightSat"},
        {"global", "ColorGradeGlobalHue", "ColorGradeGlobalSat", "ColorGradeGlobalLum", nullptr, nullptr},
    };
    Json grading;
    grading.type = Json::Type::Object;
    for (const GradeName &row : kGrade) {
        const std::string *hue = fieldOr(found, row.hue, row.legacyHue);
        const std::string *sat = fieldOr(found, row.sat, row.legacySat);
        const std::string *lum = fieldOr(found, row.lum, nullptr);
        if (!hue && !sat && !lum) continue;
        const int h = roundInt(crsAmount(hue ? *hue : "0"));
        const int s = roundInt(crsAmount(sat ? *sat : "0"));
        const int l = roundInt(crsAmount(lum ? *lum : "0"));
        if (!h && !s && !l) continue;
        Json cell;
        cell.type = Json::Type::Object;
        cell.o = {{"hue", numJson(h)}, {"sat", numJson(s)}, {"lum", numJson(l)}};
        grading.o.emplace_back(row.key, std::move(cell));
    }
    if (found.count("ColorGradeBlending"))
        grading.o.emplace_back("blending", numJson(roundInt(crsAmount(found.at("ColorGradeBlending")))));
    const std::string *gradeBalance = fieldOr(found, "SplitToningBalance", "ColorGradeBalance");
    if (gradeBalance) grading.o.emplace_back("balance", numJson(roundInt(crsAmount(*gradeBalance))));
    if (!grading.o.empty()) edit.o.emplace_back("grading", std::move(grading));
    struct ParaName {
        const char *key;
        const char *crs;
        int fallback;
    };
    static const ParaName kPara[] = {
        {"shadows", "ParametricShadows", 0},
        {"darks", "ParametricDarks", 0},
        {"lights", "ParametricLights", 0},
        {"highlights", "ParametricHighlights", 0},
        {"shadowSplit", "ParametricShadowSplit", 25},
        {"midtoneSplit", "ParametricMidtoneSplit", 50},
        {"highlightSplit", "ParametricHighlightSplit", 75},
    };
    std::vector<std::pair<std::string, int>> parametric;
    for (const ParaName &row : kPara)
        if (found.count(row.crs)) parametric.emplace_back(row.key, roundInt(crsAmount(found.at(row.crs))));
    auto toneOf = [&](const char *key) {
        for (const auto &item : parametric)
            if (item.first == key) return item.second;
        return 0;
    };
    if (toneOf("shadows") || toneOf("darks") || toneOf("lights") || toneOf("highlights")) {
        for (const ParaName &row : kPara) {
            bool present = false;
            for (const auto &item : parametric)
                if (item.first == row.key) present = true;
            if (!present) parametric.emplace_back(row.key, row.fallback);
        }
        Json para;
        para.type = Json::Type::Object;
        for (const auto &item : parametric) para.o.emplace_back(item.first, numJson(item.second));
        edit.o.emplace_back("parametric", std::move(para));
    }
    if (found.count("AutoLateralCA") && found.at("AutoLateralCA") == "1") putBool("lensCa", true);
    if (found.count("LensProfileEnable") && found.at("LensProfileEnable") == "1") putBool("lensProfile", true);
    if (found.count("ConvertToGrayscale") && pyFold(found.at("ConvertToGrayscale")) == "true") putBool("monochrome", true);
    Json parsedCurves;
    parsedCurves.type = Json::Type::Object;
    for (const auto &curve : curves) {
        std::vector<std::pair<double, double>> points;
        for (const auto &pair : curve.second) {
            const double x = pyRound(std::max(0.0, std::min(1.0, static_cast<double>(pair.first) / 255.0)), 4);
            const double y = pyRound(std::max(0.0, std::min(1.0, static_cast<double>(pair.second) / 255.0)), 4);
            points.emplace_back(x, y);
        }
        std::stable_sort(points.begin(), points.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
        if (points.size() < 2) continue;
        if (points.size() == 2) {
            bool diagonal = true;
            for (const auto &point : points)
                if (!(std::fabs(point.first - point.second) < 0.004)) diagonal = false;
            if (diagonal) continue;
        }
        Json list;
        list.type = Json::Type::Array;
        for (const auto &point : points) {
            Json pair;
            pair.type = Json::Type::Array;
            pair.a = {numJson(point.first), numJson(point.second)};
            list.a.push_back(std::move(pair));
        }
        parsedCurves.o.emplace_back(curve.first, std::move(list));
    }
    if (!parsedCurves.o.empty()) edit.o.emplace_back("curves", std::move(parsedCurves));
    return edit;
}

fpk::editjson::Json lookReference(const std::string &content) {
    using fpk::editjson::Json;
    Json look;
    look.type = Json::Type::Object;
    std::size_t start = 0;
    std::size_t end = 0;
    if (!firstLook(content, start, end)) return look;
    const std::string body = content.substr(start, end - start);
    static const std::regex headRe("<crs:Look\\b[^>]*>", std::regex::icase);
    std::smatch head;
    std::map<std::string, std::string> fields;
    std::size_t after = 0;
    if (std::regex_search(body, head, headRe)) {
        fields = crsAttributes(head.str());
        after = static_cast<std::size_t>(head.position() + head.length());
    }
    const std::string rest = body.substr(after);
    static const std::regex descRe("<rdf:Description\\b[^>]*>", std::regex::icase);
    std::smatch first;
    if (std::regex_search(rest, first, descRe)) {
        for (const auto &item : crsAttributes(first.str())) fields.emplace(item.first, item.second);
    }
    std::string name = pyStrip(fields.count("Name") ? fields["Name"] : std::string());
    if (name.empty()) {
        static const std::regex altRe("<crs:Name>\\s*<rdf:Alt>\\s*<rdf:li[^>]*>([^<]*)</rdf:li>");
        std::smatch alt;
        if (std::regex_search(body, alt, altRe)) name = pyStrip(htmlUnescape(alt[1].str()));
    }
    std::string uuid = pyStrip(fields.count("UUID") ? fields["UUID"] : std::string());
    for (char &c : uuid)
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    if (!std::regex_match(uuid, std::regex("[0-9A-F]{32}"))) uuid.clear();
    if (name.empty() && uuid.empty()) return look;
    auto putStr = [](const std::string &text) {
        Json n;
        n.type = Json::Type::String;
        n.s = text;
        return n;
    };
    look.o.emplace_back("name", putStr(name));
    look.o.emplace_back("uuid", putStr(uuid));
    if (fields.count("Amount"))
        look.o.emplace_back("amount", numJson(std::max(0.0, std::min(2.0, crsAmount(fields["Amount"])))));
    return look;
}

PacketParts readPacket(const std::string &content) {
    PacketParts parts;
    static const std::regex re("<rdf:Description\\b[^>]*>", std::regex::icase);
    std::smatch match;
    if (!std::regex_search(content, match, re)) return parts;
    parts.fields = crsAttributes(match.str());
    const std::string body = match.suffix().str();
    parts.curves = curvePairs(withoutLook(body));
    parts.look = lookReference(body);
    return parts;
}

}  // namespace fpk::edit
