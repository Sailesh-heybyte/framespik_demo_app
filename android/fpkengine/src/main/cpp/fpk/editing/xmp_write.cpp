#include "xmp_write.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>

#include "crs_settings.h"
#include "edit_profiles.h"
#include "exif_read.h"
#include "jpeg_xmp.h"
#include "orientation.h"
#include "panel.h"
#include "raw_file.h"
#include "pending/exif_read_api.h"
#include "pending/jpeg_xmp_api.h"

#if defined(__has_include) && __has_include("pyjson.h")
#include "pyjson.h"
#else
namespace fpk::edit {
double pyRound(double value, int ndigits);
long long pyRoundInt(double value);
std::string pyRepr(double value);
}  // namespace fpk::edit
#endif

namespace fpk::edit {

namespace {

constexpr double kMiredPerStep = 2.5;
constexpr double kMinKelvin = 2000.0;
constexpr double kMaxKelvin = 50000.0;
constexpr double kTintStep = 1.15;
constexpr int kRejected = -1;
constexpr const char *kLinearCurve = "0, 0|255, 255";
constexpr const char *kLookField = "Look";
constexpr const char *kMasksField = "MaskGroupBasedCorrections";
constexpr const char *kCrsNs = "xmlns:crs=\"http://ns.adobe.com/camera-raw-settings/1.0/\"";
constexpr const char *kTiffNs = "xmlns:tiff=\"http://ns.adobe.com/tiff/1.0/\"";
constexpr const char *kFramespikNs = "xmlns:framespik=\"https://framespik.com/ns/1.0/\"";
const std::string &lookPlaceholder() {
    static const std::string value("\x00framespik-look\x00", 16);
    return value;
}
constexpr const char *kLabels[] = {"Red", "Yellow", "Green", "Blue", "Purple"};
constexpr const char *kRawExts[] = {
    ".cr2", ".cr3", ".crw", ".nef", ".nrw", ".arw", ".srf", ".sr2", ".dng", ".raf", ".rw2", ".rwl", ".orf", ".pef",
    ".raw", ".srw", ".3fr", ".fff", ".iiq", ".erf", ".mos", ".mrw", ".x3f", ".kdc",
};
constexpr const char *kMaskZero[] = {
    "LocalExposure", "LocalHue", "LocalContrast", "LocalBrightness", "LocalToningHue", "LocalToningSaturation",
    "LocalMoire", "LocalDefringe", "LocalGrain",
};
constexpr const char *kMaskLocalKey[] = {
    "saturation", "warmth", "tint", "contrast", "shadows", "highlights", "whites", "blacks", "texture", "clarity",
    "dehaze", "sharpness", "noise",
};
constexpr const char *kMaskLocalCrs[] = {
    "LocalSaturation", "LocalTemperature", "LocalTint", "LocalContrast2012", "LocalShadows2012", "LocalHighlights2012",
    "LocalWhites2012", "LocalBlacks2012", "LocalTexture", "LocalClarity2012", "LocalDehaze", "LocalSharpness",
    "LocalLuminanceNoise",
};
constexpr const char *kGradeKey[] = {"shadows", "midtones", "highlights", "global"};
constexpr const char *kGradeHue[] = {"SplitToningShadowHue", "ColorGradeMidtoneHue", "SplitToningHighlightHue", "ColorGradeGlobalHue"};
constexpr const char *kGradeSat[] = {"SplitToningShadowSaturation", "ColorGradeMidtoneSat", "SplitToningHighlightSaturation", "ColorGradeGlobalSat"};
constexpr const char *kGradeLum[] = {"ColorGradeShadowLum", "ColorGradeMidtoneLum", "ColorGradeHighlightLum", "ColorGradeGlobalLum"};
constexpr const char *kParaKey[] = {"shadows", "darks", "lights", "highlights", "shadowSplit", "midtoneSplit", "highlightSplit"};
constexpr const char *kParaCrs[] = {"ParametricShadows", "ParametricDarks", "ParametricLights", "ParametricHighlights",
                                    "ParametricShadowSplit", "ParametricMidtoneSplit", "ParametricHighlightSplit"};
constexpr int kParaDefault[] = {0, 0, 0, 0, 25, 50, 75};
constexpr const char *kCarriedKey[] = {"fade", "highlightTone", "shadowTone"};
constexpr const char *kCarriedCrs[] = {"EditFade", "EditHighlightTone", "EditShadowTone"};
constexpr const char *kWbKey[] = {"asShot", "auto", "daylight", "cloudy", "shade", "tungsten", "fluorescent", "flash", "custom"};
constexpr const char *kWbXmp[] = {"As Shot", "Auto", "Daylight", "Cloudy", "Shade", "Tungsten", "Fluorescent", "Flash", "Custom"};
constexpr const char *kProfileFromXmpKey[] = {"adobe color", "adobe neutral", "adobe portrait", "adobe vivid", "adobe landscape", "adobe monochrome"};
constexpr const char *kProfileFromXmp[] = {"adobe-color", "neutral", "portrait", "vivid", "landscape", "monochrome"};
constexpr const char *kPlainKey[] = {"adobe standard", "embedded"};
constexpr const char *kPlain[] = {"adobe-standard", "embedded"};
constexpr const char *kStatus[] = {"highlight", "selected", "maybe", "duplicate", "blurry", "closedEyes"};

struct Span {
    size_t begin = 0;
    size_t end = 0;
    bool ok = false;
};

bool isWord(unsigned char c) { return std::isalnum(c) || c == '_'; }

bool isPySpace(unsigned char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v'; }

std::string lowerCopy(std::string text) {
    for (char &c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

std::string upperCopy(std::string text) {
    for (char &c : text) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return text;
}

std::string trimCopy(std::string text) {
    size_t begin = 0;
    while (begin < text.size() && isPySpace(static_cast<unsigned char>(text[begin]))) ++begin;
    size_t end = text.size();
    while (end > begin && isPySpace(static_cast<unsigned char>(text[end - 1]))) --end;
    return text.substr(begin, end - begin);
}

std::string pyTitle(std::string text) {
    bool prev = false;
    for (char &ch : text) {
        const unsigned char c = static_cast<unsigned char>(ch);
        if (std::isalpha(c)) {
            ch = static_cast<char>(prev ? std::tolower(c) : std::toupper(c));
            prev = true;
        } else prev = false;
    }
    return text;
}

size_t findCi(const std::string &hay, const std::string &needle, size_t from = 0) {
    if (needle.empty() || from > hay.size() || needle.size() > hay.size() - from) return std::string::npos;
    for (size_t i = from; i + needle.size() <= hay.size(); ++i) {
        bool ok = true;
        for (size_t k = 0; k < needle.size(); ++k) {
            if (std::tolower(static_cast<unsigned char>(hay[i + k])) != std::tolower(static_cast<unsigned char>(needle[k]))) {
                ok = false;
                break;
            }
        }
        if (ok) return i;
    }
    return std::string::npos;
}

bool containsCi(const std::string &hay, const std::string &needle) { return findCi(hay, needle) != std::string::npos; }

Span firstDescription(const std::string &text) {
    size_t from = 0;
    const std::string needle = "<rdf:Description";
    while (from < text.size()) {
        const size_t at = findCi(text, needle, from);
        if (at == std::string::npos) return {};
        const size_t after = at + needle.size();
        if (after < text.size() && isWord(static_cast<unsigned char>(text[after]))) {
            from = at + 1;
            continue;
        }
        const size_t gt = text.find('>', after);
        if (gt == std::string::npos) return {};
        return {at, gt + 1, true};
    }
    return {};
}

std::string ensureNamespace(std::string content, const std::string &declaration) {
    const auto eq = declaration.find('=');
    const std::string prefix = lowerCopy(declaration.substr(0, eq));
    if (lowerCopy(content).find(prefix + "=") != std::string::npos) return content;
    const Span tag = firstDescription(content);
    if (!tag.ok) return content;
    content.insert(tag.begin + std::strlen("<rdf:Description"), "\n    " + declaration);
    return content;
}

bool asciiAlnum(unsigned char c) {
    return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

bool crsNameOk(const std::string &bare) {
    if (bare.empty() || !((bare[0] >= 'A' && bare[0] <= 'Z') || (bare[0] >= 'a' && bare[0] <= 'z'))) return false;
    for (unsigned char c : bare)
        if (!asciiAlnum(c) && c != '_') return false;
    return true;
}

bool fullMatch(const std::string &text, bool colon) {
    if (text.empty()) return false;
    for (unsigned char c : text) {
        if (asciiAlnum(c) || c == '_' || c == '-') continue;
        if (colon && c == ':') continue;
        return false;
    }
    return true;
}

bool isCurveBare(const std::string &bare) {
    for (const char *name : kCurveCrs)
        if (bare == name) return true;
    return false;
}

const std::string *fieldValue(const CrsFields &fields, const std::string &key) {
    for (const auto &row : fields)
        if (row.first == key) return &row.second;
    return nullptr;
}

void putField(CrsFields &fields, const std::string &key, const std::string &value) {
    for (auto &row : fields) {
        if (row.first == key) {
            row.second = value;
            return;
        }
    }
    fields.emplace_back(key, value);
}

bool pyTruthy(const fpk::editjson::Json *node) {
    if (!node || node->type == fpk::editjson::Json::Type::Null) return false;
    if (node->type == fpk::editjson::Json::Type::Bool) return node->b;
    if (node->type == fpk::editjson::Json::Type::Number) return node->n != 0.0;
    if (node->type == fpk::editjson::Json::Type::String) return !node->s.empty();
    if (node->type == fpk::editjson::Json::Type::Array) return !node->a.empty();
    if (node->type == fpk::editjson::Json::Type::Object) return !node->o.empty();
    return false;
}

double numberOf(const fpk::editjson::Json *node, double fallback = 0.0) {
    if (!node || node->type == fpk::editjson::Json::Type::Null) return fallback;
    if (node->type == fpk::editjson::Json::Type::Number) return node->n == node->n ? node->n : fallback;
    if (node->type == fpk::editjson::Json::Type::Bool) return node->b ? 1.0 : 0.0;
    if (node->type == fpk::editjson::Json::Type::String) {
        const std::string text = trimCopy(node->s);
        if (text.empty()) return fallback;
        char *end = nullptr;
        const double value = std::strtod(text.c_str(), &end);
        if (end == text.c_str() || *end != '\0') return fallback;
        return value == value ? value : fallback;
    }
    return fallback;
}

bool groupOn(const fpk::editjson::Json &edit, const char *flag) {
    const auto *node = edit.find(flag);
    if (!node || node->type != fpk::editjson::Json::Type::Bool) return true;
    return node->b;
}

std::string signedText(double value, int digits = 0) {
    const double number = pyRound(value, digits);
    std::string body;
    if (digits) {
        char buf[64];
        std::snprintf(buf, sizeof buf, "%.*f", digits, std::fabs(number));
        body = buf;
    } else {
        const long long rounded = pyRoundInt(number);
        body = std::to_string(rounded < 0 ? -rounded : rounded);
    }
    if (number > 0) return "+" + body;
    if (number < 0) return "-" + body;
    return digits ? body : "0";
}

std::string fixed(double value, int digits) {
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.*f", digits, value);
    return buf;
}

std::string curveText(const fpk::editjson::Json *points) {
    if (!points || points->type != fpk::editjson::Json::Type::Array) return kLinearCurve;
    struct Row {
        double x;
        std::string text;
        size_t order;
    };
    std::vector<Row> rows;
    for (size_t i = 0; i < points->a.size(); ++i) {
        const auto &point = points->a[i];
        if (point.type != fpk::editjson::Json::Type::Array || point.a.size() < 2) continue;
        const double x = std::max(0.0, std::min(1.0, numberOf(&point.a[0])));
        const double y = std::max(0.0, std::min(1.0, numberOf(&point.a[1])));
        const long long xi = pyRoundInt(x * 255.0);
        const long long yi = pyRoundInt(y * 255.0);
        rows.push_back({numberOf(&point.a[0]), std::to_string(xi) + ", " + std::to_string(yi), i});
    }
    std::stable_sort(rows.begin(), rows.end(), [](const Row &a, const Row &b) {
        if (a.x < b.x) return true;
        if (b.x < a.x) return false;
        return a.order < b.order;
    });
    if (rows.size() < 2) return kLinearCurve;
    std::string out;
    for (size_t i = 0; i < rows.size(); ++i) {
        if (i) out += '|';
        out += rows[i].text;
    }
    return out;
}

double shapeDefault(const std::string &key) {
    if (key == "vignetteMid" || key == "vignetteFeather" || key == "grainRough" || key == "noiseLumaDetail" ||
        key == "noiseColorDetail" || key == "noiseColorSmooth" || key == "lensVignetteMid")
        return 50;
    if (key == "grainSize" || key == "sharpenDetail") return 25;
    if (key == "perspScale") return 100;
    return 0;
}

std::optional<bool> groupGate(const std::string &key, bool light, bool presence, bool wb, bool effects, bool detail,
                              bool calibration, bool lens, bool transform) {
    if (key == "contrast" || key == "highlights" || key == "shadows" || key == "whites" || key == "blacks") return light;
    if (key == "texture" || key == "clarity" || key == "dehaze" || key == "vibrance" || key == "saturation") return presence;
    if (key == "warmth" || key == "tint") return wb;
    if (key == "vignette" || key == "vignetteRound" || key == "vignetteHighlights" || key == "grain") return effects;
    if (key == "sharpen" || key == "sharpenMask" || key == "noiseLuma" || key == "noiseColor" || key == "noiseLumaDetail" ||
        key == "noiseLumaContrast" || key == "noiseColorDetail" || key == "noiseColorSmooth")
        return detail;
    if (key == "lensVignette" || key == "lensVignetteMid" || key == "defringePurple" || key == "defringeGreen") return lens;
    if (key == "perspVertical" || key == "perspHorizontal" || key == "perspAspect" || key == "perspScale" || key == "perspX" ||
        key == "perspY")
        return transform;
    if (key == "calShadowTint" || key == "calRedHue" || key == "calRedSat" || key == "calGreenHue" || key == "calGreenSat" ||
        key == "calBlueHue" || key == "calBlueSat")
        return calibration;
    return std::nullopt;
}

bool isRaw(const std::string *source) { return source && fpk::img::isRawPath(*source); }

std::string curveElement(const std::string &name, const std::string &text) {
    std::string items;
    size_t from = 0;
    while (from <= text.size()) {
        const size_t bar = text.find('|', from);
        const std::string pair = text.substr(from, bar == std::string::npos ? std::string::npos : bar - from);
        items += "\n     <rdf:li>" + pair + "</rdf:li>";
        if (bar == std::string::npos) break;
        from = bar + 1;
    }
    return "\n   <crs:" + name + ">\n    <rdf:Seq>" + items + "\n    </rdf:Seq>\n   </crs:" + name + ">";
}

std::string stripQuoted(std::string tag, size_t at) {
    if (at + 2 > tag.size() || tag.compare(at, 2, "=\"") != 0) return tag;
    const size_t end = tag.find('"', at + 2);
    if (end == std::string::npos) return tag;
    size_t begin = at;
    while (begin > 0 && isPySpace(static_cast<unsigned char>(tag[begin - 1]))) --begin;
    tag.erase(begin, end + 1 - begin);
    return tag;
}

std::string stripNamedAttr(std::string tag, const std::string &name) {
    const std::string key = name + "=\"";
    size_t from = 0;
    while (from < tag.size()) {
        const size_t at = tag.find(key, from);
        if (at == std::string::npos) break;
        const size_t end = tag.find('"', at + key.size());
        if (end == std::string::npos) break;
        size_t begin = at;
        while (begin > 0 && isPySpace(static_cast<unsigned char>(tag[begin - 1]))) --begin;
        tag.erase(begin, end + 1 - begin);
        from = begin;
    }
    return tag;
}

std::string stripTableAttrs(std::string tag) {
    size_t from = 0;
    while (from < tag.size()) {
        const size_t at = tag.find("crs:Table_", from);
        if (at == std::string::npos) break;
        size_t hex = at + std::strlen("crs:Table_");
        size_t count = 0;
        while (hex < tag.size() && count < 32 && std::isxdigit(static_cast<unsigned char>(tag[hex]))) {
            ++hex;
            ++count;
        }
        if (count == 32 && tag.compare(hex, 2, "=\"") == 0) {
            tag = stripQuoted(std::move(tag), hex);
            from = at > 0 ? at - 1 : 0;
            continue;
        }
        from = at + 1;
    }
    return tag;
}

std::string upsertAttr(std::string tag, const std::string &prefix, const std::string &bare, const std::string &attr) {
    const std::string key = prefix + ":" + bare + "=\"";
    const size_t at = tag.find(key);
    if (at == std::string::npos) {
        if (!tag.empty() && tag.back() == '>') tag.insert(tag.size() - 1, "\n   " + attr);
        return tag;
    }
    const size_t end = tag.find('"', at + key.size());
    if (end == std::string::npos) return tag;
    tag.replace(at, end + 1 - at, attr);
    return tag;
}

Span findBlock(const std::string &text, const std::string &open, const std::string &close, bool icase, bool word) {
    size_t from = 0;
    while (from < text.size()) {
        const size_t at = icase ? findCi(text, open, from) : text.find(open, from);
        if (at == std::string::npos) return {};
        const size_t after = at + open.size();
        if (word && after < text.size() && isWord(static_cast<unsigned char>(text[after]))) {
            from = at + 1;
            continue;
        }
        const size_t end = icase ? findCi(text, close, after) : text.find(close, after);
        if (end == std::string::npos) return {};
        size_t begin = at;
        while (begin > 0 && isPySpace(static_cast<unsigned char>(text[begin - 1]))) --begin;
        return {begin, end + close.size(), true};
    }
    return {};
}

std::string stripCurveElement(std::string rest, const std::string &bare) {
    const std::string open = "<crs:" + bare + ">";
    const std::string close = "</crs:" + bare + ">";
    const size_t at = rest.find(open);
    if (at == std::string::npos) return rest;
    size_t seq = at + open.size();
    while (seq < rest.size() && isPySpace(static_cast<unsigned char>(rest[seq]))) ++seq;
    if (rest.compare(seq, 9, "<rdf:Seq>") != 0) return rest;
    const size_t seqEnd = rest.find("</rdf:Seq>", seq);
    if (seqEnd == std::string::npos) return rest;
    size_t tail = seqEnd + std::strlen("</rdf:Seq>");
    while (tail < rest.size() && isPySpace(static_cast<unsigned char>(rest[tail]))) ++tail;
    if (rest.compare(tail, close.size(), close) != 0) return rest;
    size_t begin = at;
    while (begin > 0 && isPySpace(static_cast<unsigned char>(rest[begin - 1]))) --begin;
    rest.erase(begin, tail + close.size() - begin);
    return rest;
}

uint32_t md5Rot(uint32_t value, uint32_t bits) { return (value << bits) | (value >> (32 - bits)); }

void md5Block(uint32_t state[4], const uint8_t block[64]) {
    static const uint32_t k[64] = {
        0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501, 0x698098d8,
        0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821, 0xf61e2562, 0xc040b340,
        0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8, 0x21e1cde6, 0xc33707d6, 0xf4d50d87,
        0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a, 0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c,
        0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70, 0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039,
        0xe6db99e5, 0x1fa27cf8, 0xc4ac5665, 0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92,
        0xffeff47d, 0x85845dd1, 0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb,
        0xeb86d391};
    static const uint32_t s[64] = {7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 5, 9,  14, 20, 5, 9,
                                  14, 20, 5, 9,  14, 20, 5, 9,  14, 20, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
                                  4, 11, 16, 23, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};
    uint32_t m[16];
    for (int i = 0; i < 16; ++i)
        m[i] = static_cast<uint32_t>(block[i * 4]) | (static_cast<uint32_t>(block[i * 4 + 1]) << 8) |
               (static_cast<uint32_t>(block[i * 4 + 2]) << 16) | (static_cast<uint32_t>(block[i * 4 + 3]) << 24);
    uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
    for (int i = 0; i < 64; ++i) {
        uint32_t f, g;
        if (i < 16) {
            f = (b & c) | (~b & d);
            g = static_cast<uint32_t>(i);
        } else if (i < 32) {
            f = (d & b) | (~d & c);
            g = static_cast<uint32_t>((5 * i + 1) % 16);
        } else if (i < 48) {
            f = b ^ c ^ d;
            g = static_cast<uint32_t>((3 * i + 5) % 16);
        } else {
            f = c ^ (b | ~d);
            g = static_cast<uint32_t>((7 * i) % 16);
        }
        const uint32_t next = d;
        d = c;
        c = b;
        b = b + md5Rot(a + f + k[i] + m[g], s[i]);
        a = next;
    }
    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
}

std::string md5Upper(const std::string &text) {
    uint32_t state[4] = {0x67452301u, 0xefcdab89u, 0x98badcfeu, 0x10325476u};
    uint8_t block[64];
    size_t filled = 0;
    uint64_t bits = 0;
    auto feed = [&](const uint8_t *data, size_t n) {
        bits += static_cast<uint64_t>(n) * 8;
        while (n) {
            const size_t take = std::min(n, 64 - filled);
            std::memcpy(block + filled, data, take);
            filled += take;
            data += take;
            n -= take;
            if (filled == 64) {
                md5Block(state, block);
                filled = 0;
            }
        }
    };
    feed(reinterpret_cast<const uint8_t *>(text.data()), text.size());
    uint8_t pad[64] = {0x80};
    const size_t padLen = filled < 56 ? 56 - filled : 120 - filled;
    feed(pad, padLen);
    uint8_t length[8];
    const uint64_t messageBits = static_cast<uint64_t>(text.size()) * 8;
    for (int i = 0; i < 8; ++i) length[i] = static_cast<uint8_t>((messageBits >> (8 * i)) & 0xff);
    // feed() counted the padding bits. The length field is the original message, so write it raw.
    std::memcpy(block + 56, length, 8);
    md5Block(state, block);
    static const char *kHex = "0123456789ABCDEF";
    std::string hex(32, '0');
    for (int i = 0; i < 4; ++i) {
        for (int b = 0; b < 4; ++b) {
            const unsigned byte = (state[i] >> (8 * b)) & 0xffu;
            const size_t at = static_cast<size_t>(i * 8 + b * 2);
            hex[at] = kHex[byte >> 4];
            hex[at + 1] = kHex[byte & 0x0fu];
        }
    }
    return hex;
}

std::string syncId(const std::string &text) { return md5Upper(text); }

double maskNumber(const fpk::editjson::Json &mask, const char *key) {
    const auto *node = mask.find(key);
    return numberOf(node);
}

std::string maskString(const fpk::editjson::Json &mask, const char *key) {
    const auto *node = mask.find(key);
    if (!node || node->type != fpk::editjson::Json::Type::String) return {};
    return node->s;
}

bool maskFlag(const fpk::editjson::Json &mask, const char *key) {
    const auto *node = mask.find(key);
    return node && node->type == fpk::editjson::Json::Type::Bool && node->b;
}

bool framespikOnlyMask(const fpk::editjson::Json &mask) {
    const std::string kind = maskString(mask, "kind");
    return kind.rfind("region:", 0) == 0 && kind != "region:sky";
}

std::string masksElement(const fpk::editjson::Json &edit, bool peopleAsSubject) {
    if (!groupOn(edit, "masksOn")) return {};
    const double share = static_cast<double>(maskAmount(edit)) / 100.0;
    const fpk::editjson::Json rows = cleanMasks(edit);
    if (rows.a.empty() || share == 0.0) return {};
    std::string items;
    int index = 1;
    for (const auto &mask : rows.a) {
        const int id = index++;
        if (framespikOnlyMask(mask)) continue;
        std::string name;
        for (unsigned char c : maskString(mask, "name")) {
            if (asciiAlnum(c) || c == ' ' || c == '_' || c == '-') name.push_back(static_cast<char>(c));
        }
        if (name.empty()) name = "Mask " + std::to_string(id);
        const std::string kind = maskString(mask, "kind");
        const std::string region = kind.rfind("region:", 0) == 0 ? kind.substr(std::strlen("region:")) : std::string();
        const bool inverted = maskFlag(mask, "inverted") || region == "other";
        const std::string inv = inverted ? "true" : "false";
        const std::string regionNote = region.empty() ? std::string() : "\n       framespik:Region=\"" + region + "\"";
        std::string zero;
        for (const char *key : kMaskZero) zero += std::string("\n       crs:") + key + "=\"0\"";
        std::string local;
        for (size_t i = 0; i < sizeof kMaskLocalKey / sizeof kMaskLocalKey[0]; ++i)
            local += "\n       crs:" + std::string(kMaskLocalCrs[i]) + "=\"" + fixed(maskNumber(mask, kMaskLocalKey[i]) * share / 100.0, 6) + "\"";
        std::string shape;
        std::string ident;
        if (peopleAsSubject && kind == "subject") {
            ident = "S" + pyRepr(maskNumber(mask, "left")) + "," + pyRepr(maskNumber(mask, "top")) + "," +
                    pyRepr(maskNumber(mask, "right")) + "," + pyRepr(maskNumber(mask, "bottom")) + "," + std::to_string(id);
            shape = "\n          crs:What=\"Mask/Image\"\n          crs:MaskActive=\"true\"\n          crs:MaskName=\"Subject " +
                    std::to_string(id) + "\"\n          crs:MaskBlendMode=\"0\"\n          crs:MaskInverted=\"" + inv +
                    "\"\n          crs:MaskSyncID=\"" + syncId("m" + ident) +
                    "\"\n          crs:MaskValue=\"1\"\n          crs:MaskVersion=\"1\"\n          crs:MaskSubType=\"1\"\n"
                    "          crs:ReferencePoint=\"0.500000 0.500000\"\n          framespik:Left=\"" +
                    fixed(maskNumber(mask, "left"), 6) + "\"\n          framespik:Top=\"" + fixed(maskNumber(mask, "top"), 6) +
                    "\"\n          framespik:Right=\"" + fixed(maskNumber(mask, "right"), 6) + "\"\n          framespik:Bottom=\"" +
                    fixed(maskNumber(mask, "bottom"), 6) + "\"\n          framespik:Feather=\"" +
                    std::to_string(pyRoundInt(maskNumber(mask, "feather"))) + "\"/>";
        } else if (region == "sky" || kind == "linear") {
            ident = "L" + pyRepr(maskNumber(mask, "zeroX")) + "," + pyRepr(maskNumber(mask, "zeroY")) + "," +
                    pyRepr(maskNumber(mask, "fullX")) + "," + pyRepr(maskNumber(mask, "fullY")) + "," + std::to_string(id);
            shape = "\n          crs:What=\"Mask/Gradient\"\n          crs:MaskActive=\"true\"\n          crs:MaskName=\"Linear Gradient " +
                    std::to_string(id) + "\"\n          crs:MaskBlendMode=\"0\"\n          crs:MaskInverted=\"" + inv +
                    "\"\n          crs:MaskSyncID=\"" + syncId("m" + ident) + "\"\n          crs:MaskValue=\"1\"\n          crs:ZeroX=\"" +
                    fixed(maskNumber(mask, "zeroX"), 6) + "\"\n          crs:ZeroY=\"" + fixed(maskNumber(mask, "zeroY"), 6) +
                    "\"\n          crs:FullX=\"" + fixed(maskNumber(mask, "fullX"), 6) + "\"\n          crs:FullY=\"" +
                    fixed(maskNumber(mask, "fullY"), 6) + "\"/>";
        } else {
            ident = pyRepr(maskNumber(mask, "left")) + "," + pyRepr(maskNumber(mask, "top")) + "," +
                    pyRepr(maskNumber(mask, "right")) + "," + pyRepr(maskNumber(mask, "bottom")) + "," + std::to_string(id);
            shape = "\n          crs:What=\"Mask/CircularGradient\"\n          crs:MaskActive=\"true\"\n          crs:MaskName=\"Radial Gradient " +
                    std::to_string(id) + "\"\n          crs:MaskBlendMode=\"0\"\n          crs:MaskInverted=\"" + inv +
                    "\"\n          crs:MaskSyncID=\"" + syncId("m" + ident) + "\"\n          crs:MaskValue=\"1\"\n          crs:Top=\"" +
                    fixed(maskNumber(mask, "top"), 6) + "\"\n          crs:Left=\"" + fixed(maskNumber(mask, "left"), 6) +
                    "\"\n          crs:Bottom=\"" + fixed(maskNumber(mask, "bottom"), 6) + "\"\n          crs:Right=\"" +
                    fixed(maskNumber(mask, "right"), 6) + "\"\n          crs:Angle=\"0\"\n          crs:Midpoint=\"50\"\n          crs:Roundness=\"0\"\n"
                    "          crs:Feather=\"" +
                    std::to_string(pyRoundInt(maskNumber(mask, "feather"))) + "\"\n          crs:Flipped=\"true\"\n          crs:Version=\"2\"/>";
        }
        items += "\n     <rdf:li>\n      <rdf:Description\n       crs:What=\"Correction\"\n       crs:CorrectionAmount=\"1\"\n"
                 "       crs:CorrectionActive=\"true\"\n       crs:CorrectionName=\"" +
                 name + "\"\n       crs:CorrectionSyncID=\"" + syncId("c" + ident) + "\"" + regionNote + zero +
                 "\n       crs:LocalExposure2012=\"" + fixed(maskNumber(mask, "exposure") * share / 4.0, 6) + "\"" + local +
                 "\n       crs:LocalCurveRefineSaturation=\"100\">\n       <crs:CorrectionMasks>\n        <rdf:Seq>\n         <rdf:li" +
                 shape + "\n        </rdf:Seq>\n       </crs:CorrectionMasks>\n      </rdf:Description>\n     </rdf:li>";
    }
    if (items.empty()) return {};
    return "\n   <crs:" + std::string(kMasksField) + ">\n    <rdf:Seq>" + items + "\n    </rdf:Seq>\n   </crs:" + kMasksField + ">";
}

void profileFields(CrsFields &fields, const fpk::editjson::Json &edit, const std::string *source) {
    if (!edit.find("profile") && !edit.find("monochrome")) return;
    const bool on = groupOn(edit, "profileOn");
    std::string profile = "color";
    if (on) {
        const auto *node = edit.find("profile");
        if (node && node->type == fpk::editjson::Json::Type::String && !node->s.empty()) profile = trimCopy(node->s);
        else if (node && node->type == fpk::editjson::Json::Type::Bool && node->b) profile = "True";
        else if (node && node->type == fpk::editjson::Json::Type::Number && node->n != 0.0) profile = pyRepr(node->n);
    }
    const double strength = on ? std::max(0.0, std::min(200.0, numberOf(edit.find("profileAmount"), 100.0))) : 100.0;
    const bool raw = source == nullptr || isRaw(source);
    const auto entry = profileEntry(profile);
    std::string look;
    std::vector<std::pair<std::string, std::string>> tables;
    if (raw) {
        putField(fields, "CameraProfile", "Adobe Standard");
        if (!rawLook(profile).first.empty() || (entry && entry->sceneReferred)) {
            auto block = lookXmp(profile, strength, true);
            look = std::move(block.first);
            tables = std::move(block.second);
        }
    } else {
        putField(fields, "CameraProfile", "Embedded");
        if (entry && entry->outputReferred) {
            auto block = lookXmp(profile, strength, false);
            look = std::move(block.first);
            tables = std::move(block.second);
        } else if (profile != "color" && profile != "monochrome" && profile != "adobe-color" && profile != "embedded") {
            putField(fields, "framespik:EditProfile", profile);
        }
    }
    const auto *mono = edit.find("monochrome");
    const bool grayscale = on && (profile == "monochrome" || (entry && entry->monochrome) ||
                                  (mono && mono->type == fpk::editjson::Json::Type::Bool && mono->b));
    putField(fields, "ConvertToGrayscale", grayscale ? "True" : "False");
    if (grayscale) {
        const auto *mixer = edit.find("grayMixer");
        const bool mix = mixer && mixer->type == fpk::editjson::Json::Type::Object;
        for (int i = 0; i < 8; ++i) {
            const double value = mix ? numberOf(mixer->find(kHslKeys[i])) : 0.0;
            putField(fields, std::string("GrayMixer") + kHslCrs[i], signedText(std::max(-100.0, std::min(100.0, value))));
        }
    }
    putField(fields, kLookField, look);
    for (const auto &table : tables) putField(fields, table.first, table.second);
}

std::string withSuffix(std::string path, const std::string &suffix) {
    const auto slash = path.find_last_of("/\\");
    const size_t name = slash == std::string::npos ? 0 : slash + 1;
    const auto dot = path.find_last_of('.');
    if (dot == std::string::npos || dot < name || dot == name) return path + suffix;
    path.resize(dot);
    return path + suffix;
}

bool isFile(const std::string &path) {
    std::error_code error;
    return std::filesystem::is_regular_file(std::filesystem::path(path), error);
}

std::string universalNewlines(std::string text) {
    std::string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\r') {
            out.push_back('\n');
            if (i + 1 < text.size() && text[i + 1] == '\n') ++i;
        } else out.push_back(text[i]);
    }
    return out;
}

std::string utf8Ignore(const std::string &bytes) {
    std::string out;
    for (size_t i = 0; i < bytes.size();) {
        const auto c = static_cast<unsigned char>(bytes[i]);
        size_t need = 1;
        if (c < 0x80) need = 1;
        else if ((c & 0xe0) == 0xc0) need = 2;
        else if ((c & 0xf0) == 0xe0) need = 3;
        else if ((c & 0xf8) == 0xf0) need = 4;
        else {
            ++i;
            continue;
        }
        if (i + need > bytes.size()) break;
        bool ok = need == 1 || ((static_cast<unsigned char>(bytes[i + 1]) & 0xc0) == 0x80);
        for (size_t k = 2; ok && k < need; ++k)
            ok = (static_cast<unsigned char>(bytes[i + k]) & 0xc0) == 0x80;
        if (!ok || (need == 2 && c < 0xc2) || (need == 3 && c == 0xe0 && static_cast<unsigned char>(bytes[i + 1]) < 0xa0) ||
            (need == 4 && c == 0xf0 && static_cast<unsigned char>(bytes[i + 1]) < 0x90) || (need == 4 && c > 0xf4)) {
            ++i;
            continue;
        }
        out.append(bytes, i, need);
        i += need;
    }
    return out;
}

std::string readText(const std::string &path) {
    try {
        std::ifstream in(path, std::ios::binary);
        if (!in) return {};
        const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        return universalNewlines(utf8Ignore(bytes));
    } catch (...) {
        return {};
    }
}

void writeText(const std::string &path, const std::string &text) {
    std::string out;
    out.reserve(text.size());
    for (char c : text) {
#ifdef _WIN32
        if (c == '\n') out += "\r\n";
        else out.push_back(c);
#else
        out.push_back(c);
#endif
    }
    std::ofstream file(path, std::ios::binary);
    if (!file) throw std::runtime_error("could not write " + path);
    file.write(out.data(), static_cast<std::streamsize>(out.size()));
    if (!file) throw std::runtime_error("could not write " + path);
}

std::string stripOverride(std::string content) {
    const std::string key = "framespik:StatusOverride=\"";
    size_t from = 0;
    while (from < content.size()) {
        const size_t at = content.find(key, from);
        if (at == std::string::npos) break;
        const size_t q = content.find('"', at + key.size());
        if (q == std::string::npos) break;
        bool letters = q > at + key.size();
        for (size_t i = at + key.size(); letters && i < q; ++i)
            letters = (content[i] >= 'A' && content[i] <= 'Z') || (content[i] >= 'a' && content[i] <= 'z');
        if (!letters) {
            from = at + 1;
            continue;
        }
        content.erase(at, q + 1 - at);
        from = at;
    }
    return content;
}

std::string applyStatusOverride(std::string content, const std::optional<std::string> &statusOverride) {
    if (!statusOverride) return content;
    std::string clean;
    for (const char *name : kStatus)
        if (*statusOverride == name) clean = name;
    content = stripOverride(std::move(content));
    if (clean.empty()) return content;
    if (content.find(kFramespikNs) == std::string::npos) {
        const Span tag = firstDescription(content);
        if (tag.ok) content.insert(tag.begin + std::strlen("<rdf:Description"), std::string("\n    ") + kFramespikNs);
    }
    const Span tag = firstDescription(content);
    if (!tag.ok) return content;
    content.insert(tag.end - 1, "\n   framespik:StatusOverride=\"" + clean + "\"");
    return content;
}

Span findQuotedAttrCi(const std::string &content, const std::string &name, size_t from = 0) {
    const size_t at = findCi(content, name + "=\"", from);
    if (at == std::string::npos) return {};
    const size_t q = content.find('"', at + name.size() + 2);
    if (q == std::string::npos) return {};
    return {at, q + 1, true};
}

Span findElementCi(const std::string &content, const std::string &name, size_t from = 0) {
    const size_t at = findCi(content, "<" + name + ">", from);
    if (at == std::string::npos) return {};
    const size_t close = findCi(content, "</" + name + ">", at);
    if (close == std::string::npos) return {};
    return {at, close + name.size() + 3, true};
}

std::string eraseSpans(std::string content, const std::string &name, bool element) {
    size_t from = 0;
    while (from < content.size()) {
        Span span = element ? findElementCi(content, name, from) : findQuotedAttrCi(content, name, from);
        if (!span.ok) break;
        size_t begin = span.begin;
        if (!element) {
            while (begin > 0 && isPySpace(static_cast<unsigned char>(content[begin - 1]))) --begin;
        } else {
            while (begin > 0 && isPySpace(static_cast<unsigned char>(content[begin - 1]))) --begin;
        }
        content.erase(begin, span.end - begin);
        from = begin;
    }
    return content;
}

std::string updateExistingXmp(std::string content, const std::optional<int> &rating, const std::string &cleanLabel,
                              const std::optional<std::string> &statusOverride) {
    if (rating) {
        const std::string attr = "xmp:Rating=\"" + std::to_string(*rating) + "\"";
        const std::string element = "<xmp:Rating>" + std::to_string(*rating) + "</xmp:Rating>";
        if (findQuotedAttrCi(content, "xmp:Rating").ok) {
            const Span span = findQuotedAttrCi(content, "xmp:Rating");
            content.replace(span.begin, span.end - span.begin, attr);
        } else if (findElementCi(content, "xmp:Rating").ok) {
            const Span span = findElementCi(content, "xmp:Rating");
            content.replace(span.begin, span.end - span.begin, element);
        } else {
            const Span tag = firstDescription(content);
            if (tag.ok) content.insert(tag.end - 1, "\n   " + attr);
        }
    } else {
        content = eraseSpans(std::move(content), "xmp:Rating", false);
        content = eraseSpans(std::move(content), "xmp:Rating", true);
    }
    if (!cleanLabel.empty()) {
        const std::string attr = "xmp:Label=\"" + cleanLabel + "\"";
        const std::string element = "<xmp:Label>" + cleanLabel + "</xmp:Label>";
        if (findQuotedAttrCi(content, "xmp:Label").ok) {
            const Span span = findQuotedAttrCi(content, "xmp:Label");
            content.replace(span.begin, span.end - span.begin, attr);
        } else if (findElementCi(content, "xmp:Label").ok) {
            const Span span = findElementCi(content, "xmp:Label");
            content.replace(span.begin, span.end - span.begin, element);
        } else {
            const Span tag = firstDescription(content);
            if (tag.ok) content.insert(tag.end - 1, "\n   " + attr);
        }
    } else {
        content = eraseSpans(std::move(content), "xmp:Label", false);
        content = eraseSpans(std::move(content), "xmp:Label", true);
    }
    if (content.find("xmlns:xmp=") == std::string::npos) {
        const Span tag = firstDescription(content);
        if (tag.ok) content.insert(tag.end - 1, "\n    xmlns:xmp=\"http://ns.adobe.com/xap/1.0/\"");
    }
    return applyStatusOverride(std::move(content), statusOverride);
}

bool hasRatingFields(const std::optional<fpk::editjson::Json> &existing) {
    if (!existing || existing->o.empty()) return false;
    const auto *rating = existing->find("rating");
    const auto *label = existing->find("label");
    return (rating && rating->type == fpk::editjson::Json::Type::Number) ||
           (label && label->type == fpk::editjson::Json::Type::String && !label->s.empty());
}

std::string mergedPacket(const std::string &oldIn, std::optional<int> rating, const std::optional<std::string> &label,
                         const std::optional<std::string> &statusOverride, const CrsFields *develop) {
    const std::string oldContent = jpegWithoutPadding(oldIn);
    std::vector<std::string> fields;
    std::optional<int> value;
    if (rating) {
        value = *rating;
        if (*value != kRejected && (*value < 1 || *value > 5))
            throw std::invalid_argument("rating must be 1-5, or -1 for a reject");
        fields.push_back("xmp:Rating=\"" + std::to_string(*value) + "\"");
    }
    const std::string clean = normalizeLabel(label ? *label : std::string());
    if (!clean.empty()) fields.push_back("xmp:Label=\"" + clean + "\"");
    const bool developOn = develop && !develop->empty();
    if (oldContent.find("<rdf:Description") != std::string::npos) {
        std::string content = oldContent;
        if (value || !clean.empty() || statusOverride) content = updateExistingXmp(content, value, clean, statusOverride);
        return developOn ? applyDevelopFields(content, *develop) : content;
    }
    if (fields.empty() && !statusOverride && !developOn) throw std::invalid_argument("nothing to write: pass a rating or a label");
    std::string body = packet(fields);
    if (statusOverride) body = applyStatusOverride(std::move(body), statusOverride);
    if (developOn) body = applyDevelopFields(body, *develop);
    return body;
}

std::string sidecarTextOf(const std::string &imagePath) {
    const std::string dest = sidecarPath(imagePath);
    if (!isFile(dest)) return {};
    return readText(dest);
}

std::optional<int> firstInt(const std::string &text, size_t begin, size_t end) {
    if (begin >= end || begin >= text.size()) return std::nullopt;
    const std::string piece = text.substr(begin, end - begin);
    size_t i = 0;
    if (piece[i] == '-') ++i;
    if (i >= piece.size()) return std::nullopt;
    for (; i < piece.size(); ++i)
        if (piece[i] < '0' || piece[i] > '9') return std::nullopt;
    try {
        size_t used = 0;
        const int value = std::stoi(piece, &used);
        if (used != piece.size()) return std::nullopt;
        return value;
    } catch (...) {
        return std::nullopt;
    }
}

struct ReadFields {
    std::optional<int> rating;
    std::string label;
    std::string bucket;
    std::string statusOverride;
};

std::optional<ReadFields> fieldsFrom(const std::string &content) {
    if (content.empty()) return std::nullopt;
    ReadFields out;
    Span rating = findQuotedAttrCi(content, "xmp:Rating");
    if (rating.ok) {
        const size_t digits = rating.begin + std::strlen("xmp:Rating=\"");
        out.rating = firstInt(content, digits, rating.end - 1);
    }
    if (!out.rating) {
        const Span element = findElementCi(content, "xmp:Rating");
        if (element.ok) {
            size_t begin = element.begin + std::strlen("<xmp:Rating>");
            size_t end = element.end - std::strlen("</xmp:Rating>");
            while (begin < end && isPySpace(static_cast<unsigned char>(content[begin]))) ++begin;
            while (end > begin && isPySpace(static_cast<unsigned char>(content[end - 1]))) --end;
            bool ok = begin < end;
            for (size_t i = begin; ok && i < end; ++i) {
                const unsigned char c = static_cast<unsigned char>(content[i]);
                ok = !isPySpace(c) && c != '<';
            }
            if (ok) out.rating = firstInt(content, begin, end);
        }
    }
    Span label = findQuotedAttrCi(content, "xmp:Label");
    if (label.ok) out.label = normalizeLabel(content.substr(label.begin + std::strlen("xmp:Label=\""), label.end - 1 - (label.begin + std::strlen("xmp:Label=\""))));
    if (out.label.empty()) {
        const Span element = findElementCi(content, "xmp:Label");
        if (element.ok) {
            size_t begin = element.begin + std::strlen("<xmp:Label>");
            size_t end = element.end - std::strlen("</xmp:Label>");
            while (begin < end && isPySpace(static_cast<unsigned char>(content[begin]))) ++begin;
            while (end > begin && isPySpace(static_cast<unsigned char>(content[end - 1]))) --end;
            if (begin < end) out.label = normalizeLabel(content.substr(begin, end - begin));
        }
    }
    const std::string key = "framespik:StatusOverride=\"";
    const size_t at = content.find(key);
    if (at != std::string::npos) {
        const size_t q = content.find('"', at + key.size());
        if (q != std::string::npos) {
            const std::string word = content.substr(at + key.size(), q - (at + key.size()));
            for (const char *name : kStatus)
                if (word == name) out.statusOverride = word;
        }
    }
    if (!out.rating && out.label.empty() && out.statusOverride.empty()) return std::nullopt;
    const std::string folded = lowerCopy(out.label);
    if (folded == "blue") out.bucket = "highlight";
    else if (folded == "green") out.bucket = "selected";
    else if (folded == "red") out.bucket = "blurry";
    else if (folded == "purple") out.bucket = "closedEyes";
    return out;
}

fpk::editjson::Json fieldsJson(const ReadFields &fields) {
    fpk::editjson::Json out;
    out.type = fpk::editjson::Json::Type::Object;
    fpk::editjson::Json rating;
    if (fields.rating) {
        rating.type = fpk::editjson::Json::Type::Number;
        rating.n = *fields.rating;
    }
    auto str = [](const std::string &text) {
        fpk::editjson::Json node;
        node.type = fpk::editjson::Json::Type::String;
        node.s = text;
        return node;
    };
    out.o.emplace_back("rating", std::move(rating));
    out.o.emplace_back("label", str(fields.label));
    out.o.emplace_back("bucket", str(fields.bucket));
    out.o.emplace_back("statusOverride", str(fields.statusOverride));
    return out;
}

std::vector<std::string> packetsOf(const std::string &imagePath) {
    std::vector<std::string> found;
    if (jpegEmbedsXmp(imagePath)) {
        const std::string inside = jpegReadPacket(imagePath);
        if (inside.find("<rdf:Description") != std::string::npos) found.push_back(inside);
    }
    const std::string side = sidecarTextOf(imagePath);
    if (!side.empty()) found.push_back(side);
    return found;
}

double attrAmount(const std::string &source, const std::string &key, double fallback, const char *prefix) {
    const std::string pat = std::string(prefix) + ":" + key + "=\"";
    const size_t at = source.find(pat);
    if (at == std::string::npos) return fallback;
    const size_t end = source.find('"', at + pat.size());
    if (end == std::string::npos) return fallback;
    return crsAmount(source.substr(at + pat.size(), end - (at + pat.size())));
}

bool maskWhat(const std::string &shape) {
    const size_t at = shape.find("crs:What=\"Mask/");
    if (at == std::string::npos) return false;
    size_t i = at + std::strlen("crs:What=\"Mask/");
    if (i >= shape.size() || !std::isalpha(static_cast<unsigned char>(shape[i]))) return false;
    while (i < shape.size() && std::isalpha(static_cast<unsigned char>(shape[i]))) ++i;
    return i < shape.size() && shape[i] == '"';
}

fpk::editjson::Json numJson(double value) {
    fpk::editjson::Json node;
    node.type = fpk::editjson::Json::Type::Number;
    node.n = value;
    return node;
}

fpk::editjson::Json strJson(std::string text) {
    fpk::editjson::Json node;
    node.type = fpk::editjson::Json::Type::String;
    node.s = std::move(text);
    return node;
}

fpk::editjson::Json boolJson(bool value) {
    fpk::editjson::Json node;
    node.type = fpk::editjson::Json::Type::Bool;
    node.b = value;
    return node;
}

std::optional<std::string> quotedGroup(const std::string &source, const std::string &key) {
    const std::string pat = key + "=\"";
    const size_t at = source.find(pat);
    if (at == std::string::npos) return std::nullopt;
    const size_t end = source.find('"', at + pat.size());
    if (end == std::string::npos) return std::nullopt;
    return source.substr(at + pat.size(), end - (at + pat.size()));
}

std::pair<std::string, std::optional<int>> profileFrom(const std::map<std::string, std::string> &found, const fpk::editjson::Json &look,
                                                      const std::string &tag, bool raw) {
    const auto cameraIt = found.find("CameraProfile");
    const std::string camera = lowerCopy(trimCopy(cameraIt == found.end() ? std::string() : cameraIt->second));
    for (size_t i = 0; i < sizeof kProfileFromXmpKey / sizeof kProfileFromXmpKey[0]; ++i)
        if (camera == kProfileFromXmpKey[i]) return {kProfileFromXmp[i], std::nullopt};
    if (!look.o.empty()) {
        const std::string key = profileIdForLook(look);
        if (!key.empty()) {
            const auto entry = profileEntry(key);
            std::optional<int> strength;
            if (entry && entry->supportsAmount && look.find("amount"))
                strength = static_cast<int>(pyRoundInt(look.number("amount", 0) * 100.0));
            return {key, strength};
        }
    }
    const size_t carried = tag.find("framespik:EditProfile=\"");
    if (carried != std::string::npos) {
        const size_t q = tag.find('"', carried + std::strlen("framespik:EditProfile=\""));
        if (q != std::string::npos) {
            const std::string id = tag.substr(carried + std::strlen("framespik:EditProfile=\""), q - (carried + std::strlen("framespik:EditProfile=\"")));
            if (!id.empty() && id.size() <= 40) {
                bool ok = true;
                for (unsigned char c : id)
                    if (!asciiAlnum(c) && c != '-') ok = false;
                if (ok) return {id, std::nullopt};
            }
        }
    }
    const auto gray = found.find("ConvertToGrayscale");
    if (gray != found.end() && lowerCopy(trimCopy(gray->second)) == "true") return {"monochrome", std::nullopt};
    if (camera == "embedded" && !raw) return {"color", std::nullopt};
    for (size_t i = 0; i < sizeof kPlainKey / sizeof kPlainKey[0]; ++i)
        if (camera == kPlainKey[i]) return {kPlain[i], std::nullopt};
    return {{}, std::nullopt};
}

}  // namespace

std::string packet(const std::vector<std::string> &fields) {
    std::string body;
    for (const std::string &field : fields) body += "\n   " + field;
    return std::string("<?xpacket begin=\"\" id=\"W5M0MpCehiHzreSzNTczkc9d\"?>\n") +
           "<x:xmpmeta xmlns:x=\"adobe:ns:meta/\" x:xmptk=\"Framespik\">\n"
           " <rdf:RDF xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\">\n"
           "  <rdf:Description rdf:about=\"\"\n"
           "    xmlns:xmp=\"http://ns.adobe.com/xap/1.0/\"\n"
           "    xmlns:photoshop=\"http://ns.adobe.com/photoshop/1.0/\"" +
           body + ">\n  </rdf:Description>\n </rdf:RDF>\n</x:xmpmeta>\n" + std::string(2048, ' ') + "\n<?xpacket end=\"w\"?>\n";
}

bool onlyRadial(const std::string &block);

std::string applyDevelopFields(const std::string &contentIn, const CrsFields &fields) {
    if (fields.empty()) return contentIn;
    std::string content = ensureNamespace(contentIn, kCrsNs);
    bool framespik = false;
    bool tiff = false;
    for (const auto &field : fields) {
        if (field.first.rfind("framespik:", 0) == 0 || field.second.find("framespik:") != std::string::npos) framespik = true;
        if (field.first.rfind("tiff:", 0) == 0) tiff = true;
    }
    if (framespik) content = ensureNamespace(content, kFramespikNs);
    if (tiff) content = ensureNamespace(content, kTiffNs);
    const Span tagSpan = firstDescription(content);
    if (!tagSpan.ok) return content;
    std::string tag = content.substr(tagSpan.begin, tagSpan.end - tagSpan.begin);
    std::string rest = content.substr(tagSpan.end);
    if (tag.size() >= 2 && tag[tag.size() - 2] == '/' && tag.back() == '>') {
        tag.erase(tag.size() - 2);
        while (!tag.empty() && isPySpace(static_cast<unsigned char>(tag.back()))) tag.pop_back();
        tag.push_back('>');
        rest = "\n  </rdf:Description>" + rest;
    }
    if (fieldValue(fields, kLookField)) tag = stripTableAttrs(std::move(tag));
    std::string elements;
    for (const auto &field : fields) {
        std::string prefix = "crs";
        std::string bare = field.first;
        const auto colon = field.first.rfind(':');
        if (colon != std::string::npos) {
            prefix = field.first.substr(0, colon);
            bare = field.first.substr(colon + 1);
        }
        if (!crsNameOk(bare) || bare == kLookField || bare == kMasksField) continue;
        if (isCurveBare(bare)) {
            elements += curveElement(bare, field.second);
            tag = stripNamedAttr(std::move(tag), prefix + ":" + bare);
            continue;
        }
        std::string safe;
        safe.reserve(field.second.size());
        for (char c : field.second)
            if (c != '"' && c != '<' && c != '&') safe.push_back(c);
        tag = upsertAttr(std::move(tag), prefix, bare, prefix + ":" + bare + "=\"" + safe + "\"");
    }
    std::string oldLook;
    const Span lookSpan = findBlock(rest, "<crs:Look", "</crs:Look>", true, true);
    if (lookSpan.ok) {
        oldLook = rest.substr(lookSpan.begin, lookSpan.end - lookSpan.begin);
        rest.replace(lookSpan.begin, lookSpan.end - lookSpan.begin, lookPlaceholder());
    }
    if (!elements.empty()) {
        for (const char *bare : kCurveCrs) rest = stripCurveElement(std::move(rest), bare);
    }
    if (fieldValue(fields, kLookField)) {
        oldLook.clear();
        const std::string *look = fieldValue(fields, kLookField);
        if (look && !look->empty()) elements += *look;
    }
    if (const std::string *masks = fieldValue(fields, kMasksField)) {
        const Span oldMasks = findBlock(rest, "<crs:" + std::string(kMasksField) + ">", "</crs:" + std::string(kMasksField) + ">", false, false);
        if (!oldMasks.ok || onlyRadial(rest.substr(oldMasks.begin, oldMasks.end - oldMasks.begin))) {
            if (oldMasks.ok) rest.erase(oldMasks.begin, oldMasks.end - oldMasks.begin);
            if (!masks->empty()) elements += *masks;
        }
    }
    const size_t placeholder = rest.find(lookPlaceholder());
    if (placeholder != std::string::npos) rest.replace(placeholder, lookPlaceholder().size(), oldLook);
    return content.substr(0, tagSpan.begin) + tag + elements + rest;
}

std::optional<std::string> rawTwin(const std::string &imagePath) {
    if (fpk::img::isRawPath(imagePath)) return std::nullopt;
    for (const char *suffix : kRawExts) {
        for (const std::string &candidate : {withSuffix(imagePath, suffix), withSuffix(imagePath, upperCopy(suffix))}) {
            if (isFile(candidate)) return candidate;
        }
    }
    return std::nullopt;
}

std::string sidecarOwner(const std::string &imagePath) {
    if (const auto twin = rawTwin(imagePath)) return *twin;
    return imagePath;
}

std::string sidecarPath(const std::string &imagePath) { return withSuffix(sidecarOwner(imagePath), ".xmp"); }

std::string normalizeLabel(const std::string &value) {
    if (value.empty()) return {};
    const std::string text = pyTitle(trimCopy(value));
    for (const char *label : kLabels)
        if (text == label) return text;
    return {};
}

std::string writeSidecar(const std::string &imagePath, std::optional<int> rating, std::optional<std::string> label, bool overwrite,
                         std::optional<std::string> statusOverride, const CrsFields *develop) {
    const std::string dest = sidecarPath(imagePath);
    std::string oldContent;
    if (isFile(dest)) {
        if (!overwrite && hasRatingFields(readSidecar(imagePath))) return dest;
        oldContent = readText(dest);
    }
    writeText(dest, mergedPacket(oldContent, rating, label, statusOverride, develop));
    return dest;
}

std::string writeXmp(const std::string &imagePath, std::optional<int> rating, std::optional<std::string> label, bool overwrite,
                     std::optional<std::string> statusOverride, const CrsFields *develop) {
    if (!jpegEmbedsXmp(imagePath)) return writeSidecar(imagePath, rating, label, overwrite, statusOverride, develop);
    const std::string oldContent = jpegReadPacket(imagePath);
    if (!overwrite) {
        const auto existing = fieldsFrom(oldContent);
        if (existing && (existing->rating || !existing->label.empty())) return imagePath;
    }
    const std::string body = mergedPacket(oldContent, rating, label, statusOverride, develop);
    std::optional<int> turned;
    const size_t at = body.find("tiff:Orientation=\"");
    if (at != std::string::npos && at + std::strlen("tiff:Orientation=\"") < body.size()) {
        const char digit = body[at + std::strlen("tiff:Orientation=\"")];
        if (digit >= '0' && digit <= '9' && body[at + std::strlen("tiff:Orientation=\"") + 1] == '"') turned = digit - '0';
    }
    return writePacket(imagePath, body, turned);
}

std::string writeRating(const std::string &imagePath, int starRating, bool overwrite) {
    if (starRating < 1 || starRating > 5) throw std::invalid_argument("starRating must be 1\u20135 for scored files");
    return writeXmp(imagePath, starRating, std::nullopt, overwrite, std::nullopt, nullptr);
}

bool hasXmp(const std::string &imagePath) {
    if (isFile(sidecarPath(imagePath))) return true;
    return jpegEmbedsXmp(imagePath) && jpegReadPacket(imagePath).find("crs:") != std::string::npos;
}

std::string readStatusOverride(const std::string &imagePath) {
    for (const std::string &content : packetsOf(imagePath)) {
        const auto fields = fieldsFrom(content);
        if (fields && !fields->statusOverride.empty()) return fields->statusOverride;
    }
    return {};
}

double shiftedKelvin(double warmth, double base) {
    const double mired = 1.0e6 / base - warmth * kMiredPerStep;
    const double clamped = std::max(1.0e6 / kMaxKelvin, std::min(1.0e6 / kMinKelvin, mired));
    return 1.0e6 / clamped;
}

int kelvinFor(double warmth, int base) { return static_cast<int>(pyRoundInt(shiftedKelvin(warmth, base))); }

int warmthFor(double kelvin, int base) {
    if (kelvin <= 0 || base <= 0) return 0;
    const int steps = static_cast<int>(pyRoundInt((1.0e6 / base - 1.0e6 / kelvin) / kMiredPerStep));
    return std::max(-100, std::min(100, steps));
}

int lightroomTint(double tint, int base) {
    return static_cast<int>(pyRoundInt(std::max(-150.0, std::min(150.0, base + tint * kTintStep))));
}

int tintFor(double lightroom, int base) {
    const int steps = static_cast<int>(pyRoundInt((lightroom - base) / kTintStep));
    return std::max(-100, std::min(100, steps));
}

CrsFields developCrs(const fpk::editjson::Json &edit, const std::string *source) {
    CrsFields fields;
    if (edit.type != fpk::editjson::Json::Type::Object) return fields;
    putField(fields, "Version", "15.4");
    putField(fields, "ProcessVersion", "15.4");
    putField(fields, "HasSettings", "True");
    if (source && !isRaw(source)) putField(fields, "AlreadyApplied", "False");
    const bool light = groupOn(edit, "lightOn");
    const bool presence = groupOn(edit, "presenceOn");
    const bool wb = groupOn(edit, "wbOn");
    const bool effects = groupOn(edit, "effectsOn");
    const bool detail = groupOn(edit, "detailOn");
    const bool calibration = groupOn(edit, "calibrationOn");
    const bool lens = groupOn(edit, "lensOn");
    const bool transform = groupOn(edit, "transformOn");
    const double exposure = light ? numberOf(edit.find("exposure")) : 0.0;
    putField(fields, "Exposure2012", signedText(exposure / 20.0, 2));
    for (const FieldName &field : kSliderFields) {
        const double fallback = shapeDefault(field.panel);
        const auto *node = edit.find(field.panel);
        double amount = node && node->type != fpk::editjson::Json::Type::Null ? numberOf(node, fallback) : fallback;
        const auto gate = groupGate(field.panel, light, presence, wb, effects, detail, calibration, lens, transform);
        if (gate && !*gate) amount = fallback;
        putField(fields, field.crs, signedText(amount));
    }
    const double turn = transform ? numberOf(edit.find("perspRotate")) : 0.0;
    putField(fields, "PerspectiveRotate", signedText(std::max(-10.0, std::min(10.0, turn)), 1));
    putField(fields, "PerspectiveUpright", "0");
    putField(fields, "DefringePurpleHueLo", "30");
    putField(fields, "DefringePurpleHueHi", "70");
    putField(fields, "DefringeGreenHueLo", "40");
    putField(fields, "DefringeGreenHueHi", "60");
    const auto *radiusNode = edit.find("sharpenRadius");
    const double radius = radiusNode && radiusNode->type != fpk::editjson::Json::Type::Null ? numberOf(radiusNode, 1.0) : 1.0;
    putField(fields, "SharpenRadius", signedText(std::max(0.5, std::min(3.0, radius)), 1));
    std::string balance = "asShot";
    if (wb) {
        const auto *white = edit.find("whiteBalance");
        if (white && white->type == fpk::editjson::Json::Type::String && !white->s.empty()) balance = white->s;
        else balance = "custom";
    }
    std::string whiteBalance = "Custom";
    for (size_t i = 0; i < sizeof kWbKey / sizeof kWbKey[0]; ++i)
        if (balance == kWbKey[i]) whiteBalance = kWbXmp[i];
    putField(fields, "WhiteBalance", whiteBalance);
    if (isRaw(source)) {
        const double warmth = wb ? numberOf(edit.find("warmth")) : 0.0;
        const double tint = wb ? numberOf(edit.find("tint")) : 0.0;
        if (warmth != 0.0 || tint != 0.0 || balance != "asShot") {
            const auto shot = fpk::img::asShotWhite(*source);
            putField(fields, "Temperature", std::to_string(kelvinFor(warmth, shot.first)));
            putField(fields, "Tint", signedText(static_cast<double>(lightroomTint(tint, shot.second))));
            if (balance == "asShot") putField(fields, "WhiteBalance", "Custom");
        }
    }
    profileFields(fields, edit, source);
    const auto *hslNode = edit.find("hsl");
    const auto *hsl = groupOn(edit, "hslOn") && hslNode && hslNode->type == fpk::editjson::Json::Type::Object ? hslNode : nullptr;
    for (int i = 0; i < 8; ++i) {
        const auto *row = hsl ? hsl->find(kHslKeys[i]) : nullptr;
        const bool rowOn = row && row->type == fpk::editjson::Json::Type::Object;
        putField(fields, std::string("HueAdjustment") + kHslCrs[i], signedText(rowOn ? numberOf(row->find("hue")) : 0));
        const fpk::editjson::Json *sat = nullptr;
        const fpk::editjson::Json *lum = nullptr;
        if (rowOn) {
            sat = row->find("saturation");
            if (!sat) sat = row->find("sat");
            lum = row->find("luminance");
            if (!lum) lum = row->find("lum");
        }
        putField(fields, std::string("SaturationAdjustment") + kHslCrs[i], signedText(numberOf(sat)));
        putField(fields, std::string("LuminanceAdjustment") + kHslCrs[i], signedText(numberOf(lum)));
    }
    const auto *gradeNode = edit.find("grading");
    const auto *grading = groupOn(edit, "gradingOn") && gradeNode && gradeNode->type == fpk::editjson::Json::Type::Object ? gradeNode : nullptr;
    for (int i = 0; i < 4; ++i) {
        const auto *cell = grading ? grading->find(kGradeKey[i]) : nullptr;
        const auto *on = cell ? cell->find("on") : nullptr;
        const bool use = cell && cell->type == fpk::editjson::Json::Type::Object && !(on && on->type == fpk::editjson::Json::Type::Bool && !on->b);
        putField(fields, kGradeHue[i], signedText(use ? std::max(0.0, std::min(360.0, numberOf(cell->find("hue")))) : 0));
        putField(fields, kGradeSat[i], signedText(use ? std::max(0.0, std::min(100.0, numberOf(cell->find("sat")))) : 0));
        putField(fields, kGradeLum[i], signedText(use ? numberOf(cell->find("lum")) : 0));
    }
    double blending = 50;
    if (grading) {
        const auto *node = grading->find("blending");
        if (node && node->type != fpk::editjson::Json::Type::Null) blending = numberOf(node, 50);
    }
    putField(fields, "ColorGradeBlending", signedText(blending));
    putField(fields, "SplitToningBalance", signedText(grading ? numberOf(grading->find("balance")) : 0));
    putField(fields, "PostCropVignetteStyle", "1");
    putField(fields, "AutoLateralCA", lens && pyTruthy(edit.find("lensCa")) ? "1" : "0");
    putField(fields, "LensProfileEnable", lens && pyTruthy(edit.find("lensProfile")) ? "1" : "0");
    const bool curvesOn = groupOn(edit, "curvesOn");
    const auto *curveNode = edit.find("curves");
    const auto *curves = curvesOn && curveNode && curveNode->type == fpk::editjson::Json::Type::Object ? curveNode : nullptr;
    bool custom = false;
    for (int i = 0; i < 4; ++i) {
        const std::string text = curveText(curves ? curves->find(kCurveKeys[i]) : nullptr);
        putField(fields, kCurveCrs[i], text);
        custom = custom || text != kLinearCurve;
    }
    putField(fields, "ToneCurveName2012", custom ? "Custom" : "Linear");
    const auto *paraNode = edit.find("parametric");
    const auto *parametric = curvesOn && paraNode && paraNode->type == fpk::editjson::Json::Type::Object ? paraNode : nullptr;
    for (int i = 0; i < 7; ++i) {
        const auto *node = parametric ? parametric->find(kParaKey[i]) : nullptr;
        const double value = node && node->type != fpk::editjson::Json::Type::Null ? numberOf(node, kParaDefault[i]) : kParaDefault[i];
        putField(fields, kParaCrs[i], signedText(value));
    }
    const auto *orient = edit.find("orientation");
    if (orient && orient->type == fpk::editjson::Json::Type::Object && source) {
        const double rotate = pyTruthy(orient->find("rotate")) ? numberOf(orient->find("rotate")) : 0.0;
        const bool flip = pyTruthy(orient->find("flip"));
        const auto turn = fpk::img::cleanTurn(rotate, flip);
        putField(fields, "tiff:Orientation", std::to_string(fpk::img::composeOrientation(fpk::img::sourceOrientation(*source), turn.first, turn.second)));
    }
    const auto *cropNode = edit.find("crop");
    const auto *crop = groupOn(edit, "cropOn") && cropNode && cropNode->type == fpk::editjson::Json::Type::Object ? cropNode : nullptr;
    double left = std::max(0.0, std::min(1.0, numberOf(crop ? crop->find("left") : nullptr, 0.0)));
    double top = std::max(0.0, std::min(1.0, numberOf(crop ? crop->find("top") : nullptr, 0.0)));
    double right = std::max(0.0, std::min(1.0, numberOf(crop ? crop->find("right") : nullptr, 1.0)));
    double bottom = std::max(0.0, std::min(1.0, numberOf(crop ? crop->find("bottom") : nullptr, 1.0)));
    double angle = std::max(-45.0, std::min(45.0, numberOf(crop ? crop->find("angle") : nullptr, 0.0)));
    if (right - left < 0.02 || bottom - top < 0.02) {
        left = 0;
        top = 0;
        right = 1;
        bottom = 1;
    }
    const bool hasCrop = angle != 0.0 || !(left == 0.0 && top == 0.0 && right == 1.0 && bottom == 1.0);
    putField(fields, "HasCrop", hasCrop ? "True" : "False");
    putField(fields, "CropLeft", fixed(left, 6));
    putField(fields, "CropTop", fixed(top, 6));
    putField(fields, "CropRight", fixed(right, 6));
    putField(fields, "CropBottom", fixed(bottom, 6));
    putField(fields, "CropAngle", angle != 0.0 ? fixed(-angle, 2) : "0");
    putField(fields, "CropConstrainToWarp", "0");
    if (crop) {
        const auto *aspectNode = crop->find("aspect");
        std::string aspect;
        if (aspectNode && aspectNode->type == fpk::editjson::Json::Type::String) aspect = trimCopy(aspectNode->s);
        else if (aspectNode && pyTruthy(aspectNode) && aspectNode->type == fpk::editjson::Json::Type::Number) aspect = pyRepr(aspectNode->n);
        if (!aspect.empty() && fullMatch(aspect, true)) putField(fields, "framespik:EditCropAspect", aspect);
    }
    for (size_t i = 0; i < 3; ++i) {
        const int amount = static_cast<int>(pyRoundInt(numberOf(edit.find(kCarriedKey[i]))));
        if (amount) putField(fields, std::string("framespik:") + kCarriedCrs[i], signedText(amount));
    }
    const auto *masks = edit.find("masks");
    if (masks && masks->type == fpk::editjson::Json::Type::Array)
        putField(fields, kMasksField, masksElement(edit, isRaw(source)));
    const auto *presetNode = edit.find("preset");
    std::string preset;
    if (presetNode && presetNode->type == fpk::editjson::Json::Type::String) preset = trimCopy(presetNode->s);
    else if (presetNode && pyTruthy(presetNode) && presetNode->type == fpk::editjson::Json::Type::Number) preset = pyRepr(presetNode->n);
    if (!preset.empty() && fullMatch(preset, false)) putField(fields, "framespik:EditPreset", preset);
    return fields;
}

std::vector<std::string> framespikOnlyMasks(const fpk::editjson::Json &edit) {
    if (edit.type != fpk::editjson::Json::Type::Object || !groupOn(edit, "masksOn")) return {};
    std::vector<std::string> names;
    for (const auto &mask : cleanMasks(edit).a)
        if (framespikOnlyMask(mask)) names.push_back(maskString(mask, "name"));
    return names;
}

bool onlyRadial(const std::string &block) {
    size_t corrections = 0;
    size_t from = 0;
    const std::string needle = "crs:What=\"Correction\"";
    while ((from = block.find(needle, from)) != std::string::npos) {
        ++corrections;
        from += needle.size();
    }
    return corrections == masksFromPacket(block).size();
}

std::vector<fpk::editjson::Json> masksFromPacket(const std::string &content) {
    const Span block = findBlock(content, "<crs:" + std::string(kMasksField) + ">", "</crs:" + std::string(kMasksField) + ">", false, false);
    if (!block.ok) return {};
    const std::string body = content.substr(block.begin, block.end - block.begin);
    std::vector<fpk::editjson::Json> out;
    size_t from = 0;
    while (from < body.size()) {
        const size_t at = body.find("<rdf:Description", from);
        if (at == std::string::npos) break;
        const size_t after = at + std::strlen("<rdf:Description");
        if (after < body.size() && isWord(static_cast<unsigned char>(body[after]))) {
            from = at + 1;
            continue;
        }
        const size_t close = body.find("</rdf:Description>", after);
        if (close == std::string::npos) break;
        const std::string correction = body.substr(after, close - after);
        const auto split = correction.find("<crs:CorrectionMasks>");
        const std::string head = correction.substr(0, split);
        std::vector<std::string> shapes;
        size_t li = 0;
        while ((li = correction.find("<rdf:li", li)) != std::string::npos) {
            const size_t liAfter = li + std::strlen("<rdf:li");
            if (liAfter < correction.size() && isWord(static_cast<unsigned char>(correction[liAfter]))) {
                li += 1;
                continue;
            }
            const size_t gt = correction.find('>', liAfter);
            if (gt == std::string::npos) break;
            std::string inside = correction.substr(liAfter, gt - liAfter);
            if (!inside.empty() && inside.back() == '/') inside.pop_back();
            if (maskWhat(inside)) shapes.push_back(inside);
            li = gt + 1;
        }
        from = close + std::strlen("</rdf:Description>");
        if (shapes.size() != 1) continue;
        const std::string &shape = shapes[0];
        const bool radial = shape.find("crs:What=\"Mask/CircularGradient\"") != std::string::npos;
        const bool subject = shape.find("crs:What=\"Mask/Image\"") != std::string::npos && shape.find("framespik:Left=") != std::string::npos;
        if (!radial && !subject && shape.find("crs:What=\"Mask/Gradient\"") == std::string::npos) continue;
        const auto name = quotedGroup(head, "crs:CorrectionName");
        const auto named = quotedGroup(correction, "framespik:Region");
        bool regionOk = false;
        if (named) {
            regionOk = !named->empty();
            for (char c : *named)
                if (c < 'a' || c > 'z') regionOk = false;
        }
        fpk::editjson::Json mask;
        mask.type = fpk::editjson::Json::Type::Object;
        mask.o.emplace_back("name", strJson(name ? *name : "Mask"));
        std::string kind = "linear";
        if (named && regionOk) kind = "region:" + *named;
        else if (subject) kind = "subject";
        else if (radial) kind = "radial";
        mask.o.emplace_back("kind", strJson(kind));
        if (subject) {
            mask.o.emplace_back("left", numJson(pyRound(attrAmount(shape, "Left", 0, "framespik"), 4)));
            mask.o.emplace_back("top", numJson(pyRound(attrAmount(shape, "Top", 0, "framespik"), 4)));
            mask.o.emplace_back("right", numJson(pyRound(attrAmount(shape, "Right", 1, "framespik"), 4)));
            mask.o.emplace_back("bottom", numJson(pyRound(attrAmount(shape, "Bottom", 1, "framespik"), 4)));
            mask.o.emplace_back("feather", numJson(static_cast<double>(pyRoundInt(attrAmount(shape, "Feather", 70, "framespik")))));
        } else if (radial) {
            mask.o.emplace_back("left", numJson(pyRound(attrAmount(shape, "Left", 0, "crs"), 4)));
            mask.o.emplace_back("top", numJson(pyRound(attrAmount(shape, "Top", 0, "crs"), 4)));
            mask.o.emplace_back("right", numJson(pyRound(attrAmount(shape, "Right", 1, "crs"), 4)));
            mask.o.emplace_back("bottom", numJson(pyRound(attrAmount(shape, "Bottom", 1, "crs"), 4)));
            mask.o.emplace_back("feather", numJson(static_cast<double>(pyRoundInt(attrAmount(shape, "Feather", 50, "crs")))));
        } else {
            mask.o.emplace_back("zeroX", numJson(pyRound(attrAmount(shape, "ZeroX", 0.5, "crs"), 4)));
            mask.o.emplace_back("zeroY", numJson(pyRound(attrAmount(shape, "ZeroY", 0, "crs"), 4)));
            mask.o.emplace_back("fullX", numJson(pyRound(attrAmount(shape, "FullX", 0.5, "crs"), 4)));
            mask.o.emplace_back("fullY", numJson(pyRound(attrAmount(shape, "FullY", 1, "crs"), 4)));
            mask.o.emplace_back("feather", numJson(60));
        }
        mask.o.emplace_back("inverted", boolJson(shape.find("crs:MaskInverted=\"true\"") != std::string::npos));
        mask.o.emplace_back("exposure", numJson(pyRound(attrAmount(head, "LocalExposure2012", 0, "crs") * 4.0, 2)));
        for (size_t i = 0; i < sizeof kMaskLocalKey / sizeof kMaskLocalKey[0]; ++i)
            mask.o.emplace_back(kMaskLocalKey[i], numJson(static_cast<double>(pyRoundInt(attrAmount(head, kMaskLocalCrs[i], 0, "crs") * 100.0))));
        out.push_back(std::move(mask));
    }
    return out;
}

fpk::editjson::Json developFromPacket(const std::string &content, const std::string *imagePath) {
    const Span tagSpan = firstDescription(content);
    if (!tagSpan.ok) return {};
    const PacketParts parts = readPacket(content);
    if (!parts.fields.count("Exposure2012") && !parts.fields.count("Contrast2012")) return {};
    const auto applied = parts.fields.find("AlreadyApplied");
    if (applied != parts.fields.end() && lowerCopy(applied->second) == "true") return {};
    const std::string tag = content.substr(tagSpan.begin, tagSpan.end - tagSpan.begin);
    fpk::editjson::Json edit = panelFromFields(parts.fields, parts.curves);
    if (imagePath && isRaw(imagePath) && !parts.fields.count("IncrementalTemperature") && parts.fields.count("Temperature")) {
        const auto shot = fpk::img::asShotWhite(*imagePath);
        edit.o.emplace_back("warmth", numJson(warmthFor(crsAmount(parts.fields.at("Temperature")), shot.first)));
        const auto tint = parts.fields.find("Tint");
        edit.o.emplace_back("tint", numJson(tintFor(crsAmount(tint == parts.fields.end() ? "0" : tint->second), shot.second)));
    }
    const bool raw = imagePath == nullptr || isRaw(imagePath);
    const auto profile = profileFrom(parts.fields, parts.look, tag, raw);
    if (!profile.first.empty()) {
        edit.o.emplace_back("profile", strJson(profile.first));
        const auto entry = profileEntry(profile.first);
        if (profile.first == "monochrome" || (entry && entry->monochrome)) {
            edit.o.erase(std::remove_if(edit.o.begin(), edit.o.end(), [](const auto &item) { return item.first == "monochrome"; }), edit.o.end());
        }
    }
    if (profile.second) edit.o.emplace_back("profileAmount", numJson(*profile.second));
    for (size_t i = 0; i < 3; ++i) {
        const auto carried = quotedGroup(tag, std::string("framespik:") + kCarriedCrs[i]);
        if (carried) edit.o.emplace_back(kCarriedKey[i], numJson(static_cast<double>(pyRoundInt(crsAmount(*carried)))));
    }
    const size_t presetAt = tag.find("framespik:EditPreset=\"");
    if (presetAt != std::string::npos) {
        const size_t q = tag.find('"', presetAt + std::strlen("framespik:EditPreset=\""));
        if (q != std::string::npos) {
            const std::string preset = tag.substr(presetAt + std::strlen("framespik:EditPreset=\""), q - (presetAt + std::strlen("framespik:EditPreset=\"")));
            if (fullMatch(preset, false)) edit.o.emplace_back("preset", strJson(preset));
        }
    }
    const auto masks = masksFromPacket(content);
    if (!masks.empty()) {
        fpk::editjson::Json list;
        list.type = fpk::editjson::Json::Type::Array;
        list.a = masks;
        edit.o.emplace_back("masks", std::move(list));
    }
    const auto cropped = parts.fields.find("HasCrop");
    if (cropped != parts.fields.end() && lowerCopy(trimCopy(cropped->second)) == "true") {
        fpk::editjson::Json crop;
        crop.type = fpk::editjson::Json::Type::Object;
        auto cropNum = [&](const char *key, const char *fallback) {
            const auto it = parts.fields.find(key);
            return pyRound(std::max(0.0, std::min(1.0, crsAmount(it == parts.fields.end() ? fallback : it->second))), 4);
        };
        crop.o.emplace_back("left", numJson(cropNum("CropLeft", "0")));
        crop.o.emplace_back("top", numJson(cropNum("CropTop", "0")));
        crop.o.emplace_back("right", numJson(cropNum("CropRight", "1")));
        crop.o.emplace_back("bottom", numJson(cropNum("CropBottom", "1")));
        const auto angle = parts.fields.find("CropAngle");
        crop.o.emplace_back("angle", numJson(pyRound(-crsAmount(angle == parts.fields.end() ? "0" : angle->second), 2)));
        const auto aspect = quotedGroup(tag, "framespik:EditCropAspect");
        if (aspect && fullMatch(*aspect, true)) crop.o.emplace_back("aspect", strJson(*aspect));
        edit.o.emplace_back("crop", std::move(crop));
    }
    if (imagePath) {
        std::optional<int> turned;
        const auto orient = quotedGroup(tag, "tiff:Orientation");
        if (orient && orient->size() == 1 && std::isdigit(static_cast<unsigned char>((*orient)[0]))) turned = (*orient)[0] - '0';
        if (!turned) {
            const size_t at = content.find("<tiff:Orientation>");
            if (at != std::string::npos) {
                size_t i = at + std::strlen("<tiff:Orientation>");
                while (i < content.size() && isPySpace(static_cast<unsigned char>(content[i]))) ++i;
                if (i < content.size() && std::isdigit(static_cast<unsigned char>(content[i]))) {
                    const int digit = content[i] - '0';
                    size_t j = i + 1;
                    while (j < content.size() && isPySpace(static_cast<unsigned char>(content[j]))) ++j;
                    if (j < content.size() && content[j] == '<') turned = digit;
                }
            }
        }
        if (turned) {
            const auto split = fpk::img::splitOrientation(*turned, fpk::img::sourceOrientation(*imagePath));
            if (split.first || split.second) {
                fpk::editjson::Json orientation;
                orientation.type = fpk::editjson::Json::Type::Object;
                orientation.o.emplace_back("rotate", numJson(split.first));
                orientation.o.emplace_back("flip", boolJson(split.second));
                edit.o.emplace_back("orientation", std::move(orientation));
            }
        }
    }
    return edit;
}

fpk::editjson::Json readDevelop(const std::string &imagePath) {
    if (jpegEmbedsXmp(imagePath)) {
        fpk::editjson::Json inside = developFromPacket(jpegReadPacket(imagePath), &imagePath);
        if (!inside.o.empty()) return inside;
    }
    const std::string content = sidecarTextOf(imagePath);
    if (content.empty()) return {};
    const std::string owner = sidecarOwner(imagePath);
    return developFromPacket(content, &owner);
}

std::optional<fpk::editjson::Json> readSidecar(const std::string &imagePath) {
    for (const std::string &content : packetsOf(imagePath)) {
        const auto fields = fieldsFrom(content);
        if (fields) return fieldsJson(*fields);
    }
    return std::nullopt;
}

std::string xmpPacket(const std::string &photoPath, const fpk::editjson::Json &edit) {
    const std::string *source = photoPath.empty() ? nullptr : &photoPath;
    return applyDevelopFields(packet({}), developCrs(edit, source));
}

}  // namespace fpk::edit
