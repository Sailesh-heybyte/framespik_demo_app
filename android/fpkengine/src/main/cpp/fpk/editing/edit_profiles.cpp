#include "edit_profiles.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <list>
#include <mutex>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <system_error>

#include "crs_settings.h"
#include "npy.h"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace fpk::edit {

namespace {

constexpr std::uintmax_t kMaxProfileBytes = 6u * 1024u * 1024u;
constexpr std::size_t kHeadBytes = 6144;
constexpr std::size_t kTableCache = 12;
constexpr std::size_t kBakedCache = 24;
const char *kImportedGroup = "Imported";

struct RawLook {
    const char *id;
    const char *name;
    const char *uuid;
};

const RawLook kLooks[] = {
    {"color", "Adobe Color", "B952C231111CD8E0ECCF14B86BAA7077"},
    {"adobe-color", "Adobe Color", "B952C231111CD8E0ECCF14B86BAA7077"},
    {"landscape", "Adobe Landscape", "6F9C877E84273F4E8271E6B91BEB36A1"},
    {"monochrome", "Adobe Monochrome", "0CFE8F8AB5F63B2A73CE0B0077D20817"},
    {"neutral", "Adobe Neutral", "1E8E067A11CD44394A3C36A327BB34D1"},
    {"portrait", "Adobe Portrait", "D6496412E06A83789C499DF9540AA616"},
    {"vivid", "Adobe Vivid", "EA1DE074F188405965EF399C72C221D9"},
};

struct BasicRow {
    const char *id;
    const char *name;
};

const BasicRow kRawList[] = {
    {"color", "Adobe Color"},       {"monochrome", "Adobe Monochrome"}, {"landscape", "Adobe Landscape"},
    {"neutral", "Adobe Neutral"},   {"portrait", "Adobe Portrait"},     {"standard", "Adobe Standard"},
    {"vivid", "Adobe Vivid"},
};
const BasicRow kRenderedList[] = {{"color", "Color"}, {"monochrome", "Monochrome"}};
const char *kGroupOrder[] = {"Basic", "Profiles", "Artistic", "B&W", "Modern", "Vintage"};

#include "edit_profiles_html5.inc"

bool asciiAlpha(unsigned char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }
bool asciiDigit(unsigned char c) { return c >= '0' && c <= '9'; }
bool asciiAlnum(unsigned char c) { return asciiAlpha(c) || asciiDigit(c); }
char asciiLower(unsigned char c) { return c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : char(c); }
char asciiUpper(unsigned char c) { return c >= 'a' && c <= 'z' ? char(c - 'a' + 'A') : char(c); }
bool xmlSpace(unsigned char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v'; }

std::string trimAscii(std::string text) {
    while (!text.empty() && xmlSpace(static_cast<unsigned char>(text.front()))) text.erase(text.begin());
    while (!text.empty() && xmlSpace(static_cast<unsigned char>(text.back()))) text.pop_back();
    return text;
}

std::string upperAscii(std::string text) {
    for (char &c : text) c = asciiUpper(static_cast<unsigned char>(c));
    return text;
}

std::string lowerAscii(std::string text) {
    for (char &c : text) c = asciiLower(static_cast<unsigned char>(c));
    return text;
}

bool uuidOk(const std::string &text) {
    if (text.size() != 32) return false;
    for (unsigned char c : text)
        if (!asciiDigit(c) && !(c >= 'A' && c <= 'F')) return false;
    return true;
}

bool metaField(const std::string &key) {
    static const char *sorted[] = {
        "CameraModelRestriction", "CameraProfile", "Cluster", "ContactInfo", "ConvertToGrayscale", "Copyright", "Group",
        "HasSettings", "LookTable", "Name", "PresetType", "ProcessVersion", "ProfileGainTableMap", "RGBTable",
        "RGBTableAmount", "RGBTables", "RequiresRGBTables", "ShortName", "ShowInPresets", "ShowInQuickActions",
        "SortName", "SupportsAmount", "SupportsAmount2", "SupportsColor", "SupportsHighDynamicRange",
        "SupportsMonochrome", "SupportsNormalDynamicRange", "SupportsOutputReferred", "SupportsSceneReferred", "UUID",
        "Version",
    };
    int lo = 0;
    int hi = int(sizeof sorted / sizeof sorted[0]);
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        int cmp = std::strcmp(sorted[mid], key.c_str());
        if (cmp == 0) return true;
        if (cmp < 0) lo = mid + 1;
        else hi = mid;
    }
    return false;
}

void appendUtf8(std::string &out, uint32_t cp) {
    if (cp <= 0x7F) out.push_back(char(cp));
    else if (cp <= 0x7FF) {
        out.push_back(char(0xC0 | (cp >> 6)));
        out.push_back(char(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back(char(0xE0 | (cp >> 12)));
        out.push_back(char(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(char(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(char(0xF0 | (cp >> 18)));
        out.push_back(char(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(char(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(char(0x80 | (cp & 0x3F)));
    }
}

std::string decodeUtf8Ignore(const std::string &in) {
    std::string out;
    const auto *b = reinterpret_cast<const unsigned char *>(in.data());
    std::size_t n = in.size();
    std::size_t i = 0;
    auto cont = [](unsigned char c) { return c >= 0x80 && c <= 0xBF; };
    while (i < n) {
        unsigned char c = b[i];
        if (c <= 0x7F) {
            out.push_back(char(c));
            ++i;
            continue;
        }
        if (c >= 0xC2 && c <= 0xDF && i + 1 < n && cont(b[i + 1])) {
            out.append(in, i, 2);
            i += 2;
            continue;
        }
        if (c == 0xE0 && i + 2 < n && b[i + 1] >= 0xA0 && b[i + 1] <= 0xBF && cont(b[i + 2])) {
            out.append(in, i, 3);
            i += 3;
            continue;
        }
        if (((c >= 0xE1 && c <= 0xEC) || c == 0xEE || c == 0xEF) && i + 2 < n && cont(b[i + 1]) && cont(b[i + 2])) {
            out.append(in, i, 3);
            i += 3;
            continue;
        }
        if (c == 0xED && i + 2 < n && b[i + 1] >= 0x80 && b[i + 1] <= 0x9F && cont(b[i + 2])) {
            out.append(in, i, 3);
            i += 3;
            continue;
        }
        if (c == 0xF0 && i + 3 < n && b[i + 1] >= 0x90 && b[i + 1] <= 0xBF && cont(b[i + 2]) && cont(b[i + 3])) {
            out.append(in, i, 4);
            i += 4;
            continue;
        }
        if (c >= 0xF1 && c <= 0xF3 && i + 3 < n && cont(b[i + 1]) && cont(b[i + 2]) && cont(b[i + 3])) {
            out.append(in, i, 4);
            i += 4;
            continue;
        }
        if (c == 0xF4 && i + 3 < n && b[i + 1] >= 0x80 && b[i + 1] <= 0x8F && cont(b[i + 2]) && cont(b[i + 3])) {
            out.append(in, i, 4);
            i += 4;
            continue;
        }
        ++i;
    }
    return out;
}

std::string normalizeNewlines(const std::string &text) {
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\r') {
            if (i + 1 < text.size() && text[i + 1] == '\n') ++i;
            out.push_back('\n');
        } else out.push_back(text[i]);
    }
    return out;
}

const char *html5Lookup(const std::string &key) {
    int lo = 0;
    int hi = kHtml5Count;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        int cmp = std::strcmp(kHtml5[mid].name, key.c_str());
        if (cmp == 0) return kHtml5[mid].utf8;
        if (cmp < 0) lo = mid + 1;
        else hi = mid;
    }
    return nullptr;
}

std::optional<uint32_t> invalidCharref(uint32_t n) {
    switch (n) {
    case 0x00: return 0xFFFD;
    case 0x0D: return 0x0D;
    case 0x80: return 0x20AC;
    case 0x81: return 0x81;
    case 0x82: return 0x201A;
    case 0x83: return 0x0192;
    case 0x84: return 0x201E;
    case 0x85: return 0x2026;
    case 0x86: return 0x2020;
    case 0x87: return 0x2021;
    case 0x88: return 0x02C6;
    case 0x89: return 0x2030;
    case 0x8A: return 0x0160;
    case 0x8B: return 0x2039;
    case 0x8C: return 0x0152;
    case 0x8D: return 0x8D;
    case 0x8E: return 0x017D;
    case 0x8F: return 0x8F;
    case 0x90: return 0x90;
    case 0x91: return 0x2018;
    case 0x92: return 0x2019;
    case 0x93: return 0x201C;
    case 0x94: return 0x201D;
    case 0x95: return 0x2022;
    case 0x96: return 0x2013;
    case 0x97: return 0x2014;
    case 0x98: return 0x02DC;
    case 0x99: return 0x2122;
    case 0x9A: return 0x0161;
    case 0x9B: return 0x203A;
    case 0x9C: return 0x0153;
    case 0x9D: return 0x9D;
    case 0x9E: return 0x017E;
    case 0x9F: return 0x0178;
    default: return std::nullopt;
    }
}

bool invalidCodepoint(uint32_t n) {
    if (n >= 0x1 && n <= 0x8) return true;
    if (n == 0xB) return true;
    if (n >= 0xE && n <= 0x1F) return true;
    if (n >= 0x7F && n <= 0x9F) return true;
    if (n >= 0xFDD0 && n <= 0xFDEF) return true;
    if (n <= 0x10FFFF && (n & 0xFFFE) == 0xFFFE) return true;
    return false;
}

std::string replaceCharref(const std::string &body) {
    if (!body.empty() && body[0] == '#') {
        bool hex = body.size() > 1 && (body[1] == 'x' || body[1] == 'X');
        std::string digits = body.substr(hex ? 2 : 1);
        if (!digits.empty() && digits.back() == ';') digits.pop_back();
        uint64_t num = 0;
        bool overflow = digits.empty();
        int base = hex ? 16 : 10;
        for (unsigned char c : digits) {
            int d;
            if (hex) {
                if (c >= '0' && c <= '9') d = c - '0';
                else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
                else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
                else {
                    overflow = true;
                    break;
                }
            } else if (asciiDigit(c)) d = c - '0';
            else {
                overflow = true;
                break;
            }
            if (num > (UINT64_MAX - uint64_t(d)) / uint64_t(base)) overflow = true;
            else num = num * uint64_t(base) + uint64_t(d);
        }
        std::string out;
        if (overflow || num > 0x10FFFF) {
            appendUtf8(out, 0xFFFD);
            return out;
        }
        uint32_t cp = uint32_t(num);
        if (auto special = invalidCharref(cp)) {
            appendUtf8(out, *special);
            return out;
        }
        if ((cp >= 0xD800 && cp <= 0xDFFF) || cp > 0x10FFFF) {
            appendUtf8(out, 0xFFFD);
            return out;
        }
        if (invalidCodepoint(cp)) return {};
        appendUtf8(out, cp);
        return out;
    }
    for (std::size_t len = body.size(); len >= 2; --len) {
        const char *value = html5Lookup(body.substr(0, len));
        if (value) return std::string(value) + body.substr(len);
    }
    return "&" + body;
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
        std::size_t start = i + 1;
        bool matched = false;
        std::size_t end = start;
        if (start < text.size() && text[start] == '#') {
            std::size_t j = start + 1;
            if (j < text.size() && (text[j] == 'x' || text[j] == 'X')) {
                std::size_t k = j + 1;
                std::size_t hexStart = k;
                while (k < text.size()) {
                    unsigned char hex = static_cast<unsigned char>(text[k]);
                    if (!((hex >= '0' && hex <= '9') || (hex >= 'a' && hex <= 'f') || (hex >= 'A' && hex <= 'F'))) break;
                    ++k;
                }
                if (k > hexStart) {
                    if (k < text.size() && text[k] == ';') ++k;
                    end = k;
                    matched = true;
                }
            } else {
                std::size_t k = j;
                while (k < text.size() && asciiDigit(static_cast<unsigned char>(text[k]))) ++k;
                if (k > j) {
                    if (k < text.size() && text[k] == ';') ++k;
                    end = k;
                    matched = true;
                }
            }
        } else {
            std::size_t k = start;
            int count = 0;
            while (k < text.size() && count < 32) {
                unsigned char c = static_cast<unsigned char>(text[k]);
                if (c == '\t' || c == '\n' || c == '\f' || c == ' ' || c == '<' || c == '&' || c == '#' || c == ';') break;
                ++k;
                ++count;
            }
            if (count >= 1) {
                if (k < text.size() && text[k] == ';') ++k;
                end = k;
                matched = true;
            }
        }
        if (!matched) {
            out.push_back('&');
            ++i;
            continue;
        }
        out += replaceCharref(text.substr(start, end - start));
        i = end;
    }
    return out;
}

std::string htmlEscape(const std::string &text, bool quote) {
    std::string out;
    for (unsigned char c : text) {
        if (c == '&') out += "&amp;";
        else if (c == '<') out += "&lt;";
        else if (c == '>') out += "&gt;";
        else if (quote && c == '"') out += "&quot;";
        else if (quote && c == '\'') out += "&#x27;";
        else out.push_back(char(c));
    }
    return out;
}

// Python format(x, 'g'): six significant digits, half-even, exact binary value.
struct Big {
    std::vector<uint32_t> w;
    static Big fromU64(uint64_t v) {
        Big b;
        if (v) b.w.push_back(uint32_t(v));
        if (v >> 32) b.w.push_back(uint32_t(v >> 32));
        return b;
    }
    void trim() {
        while (!w.empty() && w.back() == 0) w.pop_back();
    }
    void mul32(uint32_t m) {
        if (m == 0 || w.empty()) {
            w.clear();
            return;
        }
        uint64_t carry = 0;
        for (uint32_t &word : w) {
            uint64_t v = uint64_t(word) * m + carry;
            word = uint32_t(v);
            carry = v >> 32;
        }
        if (carry) w.push_back(uint32_t(carry));
    }
    void mulU64(uint64_t m) {
        if (m == 0 || w.empty()) {
            w.clear();
            return;
        }
        Big lo = *this;
        lo.mul32(uint32_t(m));
        uint32_t hi = uint32_t(m >> 32);
        if (!hi) {
            *this = std::move(lo);
            return;
        }
        Big hiB = *this;
        hiB.mul32(hi);
        hiB.shl(32);
        lo.add(hiB);
        *this = std::move(lo);
    }
    void add(const Big &o) {
        uint64_t carry = 0;
        std::size_t n = std::max(w.size(), o.w.size());
        w.resize(n, 0);
        for (std::size_t i = 0; i < n; ++i) {
            uint64_t v = carry + w[i] + (i < o.w.size() ? o.w[i] : 0);
            w[i] = uint32_t(v);
            carry = v >> 32;
        }
        if (carry) w.push_back(uint32_t(carry));
    }
    void addSmall(uint32_t v) {
        uint64_t carry = v;
        for (std::size_t i = 0; carry && i < w.size(); ++i) {
            uint64_t s = uint64_t(w[i]) + carry;
            w[i] = uint32_t(s);
            carry = s >> 32;
        }
        if (carry) w.push_back(uint32_t(carry));
    }
    void shl(uint32_t bits) {
        if (!bits || w.empty()) return;
        uint32_t words = bits / 32;
        uint32_t rem = bits % 32;
        if (words) w.insert(w.begin(), words, 0);
        if (rem) {
            uint32_t carry = 0;
            for (uint32_t &word : w) {
                uint64_t v = (uint64_t(word) << rem) | carry;
                word = uint32_t(v);
                carry = uint32_t(v >> 32);
            }
            if (carry) w.push_back(carry);
        }
    }
    void sub(const Big &o) {
        int64_t borrow = 0;
        for (std::size_t i = 0; i < w.size(); ++i) {
            int64_t ov = i < o.w.size() ? int64_t(o.w[i]) : 0;
            int64_t s = int64_t(w[i]) - ov - borrow;
            if (s < 0) {
                s += 0x100000000LL;
                borrow = 1;
            } else borrow = 0;
            w[i] = uint32_t(s);
        }
        trim();
    }
    int cmp(const Big &o) const {
        if (w.size() != o.w.size()) return w.size() < o.w.size() ? -1 : 1;
        for (std::size_t i = w.size(); i-- > 0;) {
            if (w[i] != o.w[i]) return w[i] < o.w[i] ? -1 : 1;
        }
        return 0;
    }
    bool bit(std::size_t i) const {
        std::size_t idx = i / 32;
        if (idx >= w.size()) return false;
        return ((w[idx] >> (i % 32)) & 1u) != 0;
    }
    int bitLength() const {
        if (w.empty()) return 0;
        uint32_t high = w.back();
        int top = 31;
        while (top > 0 && ((high >> top) & 1u) == 0) --top;
        return int((w.size() - 1) * 32) + top + 1;
    }
};

Big pow5(int n) {
    Big b = Big::fromU64(1);
    for (int i = 0; i < n; ++i) b.mul32(5);
    return b;
}

int cmpPow(uint64_t mant, int e, int exp10) {
    Big left;
    Big right;
    if (exp10 >= 0) {
        Big p5 = pow5(exp10);
        if (e >= exp10) {
            left = Big::fromU64(mant);
            left.shl(uint32_t(e - exp10));
            right = std::move(p5);
        } else {
            left = Big::fromU64(mant);
            right = std::move(p5);
            right.shl(uint32_t(exp10 - e));
        }
    } else {
        int k = -exp10;
        left = pow5(k);
        left.mulU64(mant);
        int shift = e + k;
        if (shift >= 0) {
            left.shl(uint32_t(shift));
            right = Big::fromU64(1);
        } else {
            right = Big::fromU64(1);
            right.shl(uint32_t(-shift));
        }
    }
    return left.cmp(right);
}

int floorLog10(uint64_t mant, int e) {
    double est = std::log10(double(mant)) + double(e) * std::log10(2.0);
    int n = int(std::floor(est)) + 2;
    int guard = 0;
    while (cmpPow(mant, e, n) >= 0) {
        ++n;
        if (++guard > 50) throw std::runtime_error("format g log10");
    }
    guard = 0;
    while (cmpPow(mant, e, n) < 0) {
        --n;
        if (++guard > 50) throw std::runtime_error("format g log10");
    }
    return n;
}

uint64_t divRoundEven(Big num, const Big &den) {
    if (den.w.empty()) throw std::runtime_error("format g divide by zero");
    int bits = num.bitLength();
    Big rem;
    uint64_t q = 0;
    for (int i = bits - 1; i >= 0; --i) {
        rem.shl(1);
        if (num.bit(std::size_t(i))) rem.addSmall(1);
        if (q > (UINT64_MAX >> 1)) throw std::runtime_error("format g quotient");
        q <<= 1;
        if (rem.cmp(den) >= 0) {
            rem.sub(den);
            ++q;
        }
    }
    Big twice = rem;
    twice.shl(1);
    int c = twice.cmp(den);
    if (c > 0 || (c == 0 && (q & 1ull))) ++q;
    return q;
}

std::string formatPyG(double value) {
    if (std::isnan(value)) return "nan";
    if (std::isinf(value)) return std::signbit(value) ? "-inf" : "inf";
    if (value == 0.0) return std::signbit(value) ? "-0" : "0";
    const bool neg = value < 0;
    const double ax = std::fabs(value);
    uint64_t bits = 0;
    std::memcpy(&bits, &ax, sizeof bits);
    const uint32_t expBits = uint32_t((bits >> 52) & 0x7FF);
    const uint64_t frac = bits & ((1ull << 52) - 1);
    uint64_t mant;
    int e;
    if (expBits == 0) {
        mant = frac;
        e = -1022 - 52;
    } else {
        mant = frac | (1ull << 52);
        e = int(expBits) - 1023 - 52;
    }
    const int prec = 6;
    int exp10 = floorLog10(mant, e);
    int scale = exp10 - prec + 1;
    Big num;
    Big den;
    if (scale >= 0) {
        Big p5 = pow5(scale);
        if (e >= scale) {
            num = Big::fromU64(mant);
            num.shl(uint32_t(e - scale));
            den = std::move(p5);
        } else {
            num = Big::fromU64(mant);
            den = std::move(p5);
            den.shl(uint32_t(scale - e));
        }
    } else {
        int k = -scale;
        num = pow5(k);
        num.mulU64(mant);
        int shift = e + k;
        if (shift >= 0) {
            num.shl(uint32_t(shift));
            den = Big::fromU64(1);
        } else {
            den = Big::fromU64(1);
            den.shl(uint32_t(-shift));
        }
    }
    uint64_t q = divRoundEven(std::move(num), den);
    const uint64_t limit = 1000000ull;
    if (q >= limit) {
        q /= 10;
        ++exp10;
    }
    std::string digits = std::to_string(q);
    if (int(digits.size()) != prec) throw std::runtime_error("format g digit count");
    std::string body;
    if (exp10 < -4 || exp10 >= prec) {
        std::string frac = digits.substr(1);
        while (!frac.empty() && frac.back() == '0') frac.pop_back();
        body = digits.substr(0, 1);
        if (!frac.empty()) body += "." + frac;
        char expBuf[16];
        std::snprintf(expBuf, sizeof expBuf, "e%c%02d", exp10 >= 0 ? '+' : '-', std::abs(exp10));
        body += expBuf;
    } else if (exp10 >= 0) {
        int intLen = exp10 + 1;
        if (intLen >= int(digits.size())) body = digits + std::string(std::size_t(intLen - int(digits.size())), '0');
        else {
            std::string frac = digits.substr(std::size_t(intLen));
            while (!frac.empty() && frac.back() == '0') frac.pop_back();
            body = digits.substr(0, std::size_t(intLen));
            if (!frac.empty()) body += "." + frac;
        }
    } else {
        std::string frac = digits;
        while (!frac.empty() && frac.back() == '0') frac.pop_back();
        body = "0." + std::string(std::size_t(-exp10 - 1), '0') + frac;
    }
    return neg ? "-" + body : body;
}

bool parseFloat(const std::string &text, double &out) {
    std::string body = trimAscii(text);
    if (body.empty()) return false;
    std::string folded = lowerAscii(body);
    if (folded == "nan" || folded == "+nan" || folded == "-nan") {
        out = std::numeric_limits<double>::quiet_NaN();
        return true;
    }
    if (folded == "inf" || folded == "+inf" || folded == "infinity" || folded == "+infinity") {
        out = std::numeric_limits<double>::infinity();
        return true;
    }
    if (folded == "-inf" || folded == "-infinity") {
        out = -std::numeric_limits<double>::infinity();
        return true;
    }
    try {
        std::size_t used = 0;
        double number = std::stod(body, &used);
        if (used != body.size()) return false;
        out = number;
        return true;
    } catch (...) {
        return false;
    }
}

double clampAmount(double value, double low, double high) {
    // Python max(low, min(high, value)). NaN compares unordered, so min(high, NaN) is high.
    return std::max(low, std::min(high, value));
}

bool flagOf(const std::string *value, bool fallback) {
    if (!value) return fallback;
    return lowerAscii(trimAscii(*value)) == "true";
}

const std::string *fieldOf(const std::vector<std::pair<std::string, std::string>> &fields, const char *name) {
    for (const auto &item : fields)
        if (item.first == name) return &item.second;
    return nullptr;
}

void putField(std::vector<std::pair<std::string, std::string>> &fields, const std::string &name, const std::string &value) {
    for (auto &item : fields)
        if (item.first == name) {
            item.second = value;
            return;
        }
    fields.emplace_back(name, value);
}

std::string fileStem(const std::string &path) {
    if (path.empty()) return {};
    std::size_t slash = path.find_last_of("/\\");
    std::string name = slash == std::string::npos ? path : path.substr(slash + 1);
    std::size_t dot = name.find_last_of('.');
    if (dot == std::string::npos || dot == 0) return name;
    return name.substr(0, dot);
}

std::size_t skipSpace(const std::string &text, std::size_t i) {
    while (i < text.size() && xmlSpace(static_cast<unsigned char>(text[i]))) ++i;
    return i;
}

bool startsWith(const std::string &text, std::size_t i, const char *literal) {
    std::size_t n = std::strlen(literal);
    return i + n <= text.size() && text.compare(i, n, literal) == 0;
}

std::string altText(const std::string &content, const std::string &name) {
    const std::string open = "<crs:" + name + ">";
    std::size_t pos = 0;
    while ((pos = content.find(open, pos)) != std::string::npos) {
        std::size_t i = skipSpace(content, pos + open.size());
        if (!startsWith(content, i, "<rdf:Alt>")) {
            ++pos;
            continue;
        }
        i = skipSpace(content, i + 9);
        if (!startsWith(content, i, "<rdf:li")) {
            ++pos;
            continue;
        }
        std::size_t gt = content.find('>', i);
        if (gt == std::string::npos) break;
        std::size_t value = gt + 1;
        std::size_t lt = content.find('<', value);
        if (lt == std::string::npos || content.compare(lt, 9, "</rdf:li>") != 0) {
            ++pos;
            continue;
        }
        return trimAscii(htmlUnescape(content.substr(value, lt - value)));
    }
    return {};
}

bool findDescription(const std::string &content, std::size_t &begin, std::size_t &end) {
    for (std::size_t i = 0; i < content.size(); ++i) {
        if (content[i] != '<') continue;
        const char *word = "rdf:Description";
        std::size_t n = std::strlen(word);
        if (i + 1 + n > content.size()) continue;
        bool match = true;
        for (std::size_t k = 0; k < n; ++k) {
            if (asciiLower(static_cast<unsigned char>(content[i + 1 + k])) != asciiLower(static_cast<unsigned char>(word[k]))) {
                match = false;
                break;
            }
        }
        if (!match) continue;
        std::size_t after = i + 1 + n;
        if (after < content.size()) {
            unsigned char next = static_cast<unsigned char>(content[after]);
            if (asciiAlnum(next) || next == '_') continue;
        }
        std::size_t gt = content.find('>', after);
        if (gt == std::string::npos) return false;
        begin = i;
        end = gt + 1;
        return true;
    }
    return false;
}

std::vector<std::pair<std::string, std::string>> attributesOf(const std::string &tag) {
    std::vector<std::pair<std::string, std::string>> fields;
    std::size_t i = 0;
    while (i < tag.size()) {
        std::size_t pos = tag.find("crs:", i);
        if (pos == std::string::npos) break;
        std::size_t n = pos + 4;
        if (n >= tag.size() || !asciiAlpha(static_cast<unsigned char>(tag[n]))) {
            i = pos + 4;
            continue;
        }
        std::size_t nameStart = n++;
        while (n < tag.size() && (asciiAlnum(static_cast<unsigned char>(tag[n])) || tag[n] == '_')) ++n;
        std::size_t eq = skipSpace(tag, n);
        if (eq >= tag.size() || tag[eq] != '=') {
            i = n;
            continue;
        }
        std::size_t quote = skipSpace(tag, eq + 1);
        if (quote >= tag.size() || tag[quote] != '"') {
            i = n;
            continue;
        }
        std::size_t close = tag.find('"', quote + 1);
        if (close == std::string::npos) break;
        putField(fields, tag.substr(nameStart, n - nameStart), htmlUnescape(tag.substr(quote + 1, close - quote - 1)));
        i = close + 1;
    }
    return fields;
}

bool hasCameraRestriction(const std::string &head) {
    const char *key = "CameraModelRestriction=\"";
    std::size_t pos = 0;
    const std::size_t n = std::strlen(key);
    while ((pos = head.find(key, pos)) != std::string::npos) {
        std::size_t value = pos + n;
        std::size_t quote = head.find('"', value);
        if (quote == std::string::npos) return false;
        if (quote > value) return true;
        pos = quote + 1;
    }
    return false;
}

std::string pathUtf8(const std::filesystem::path &path) {
    auto text = path.u8string();
    return std::string(text.begin(), text.end());
}

#if defined(_WIN32)
std::optional<std::wstring> envWide(const wchar_t *name) {
    DWORD n = GetEnvironmentVariableW(name, nullptr, 0);
    if (n == 0) return std::nullopt;
    std::wstring text(n, L'\0');
    DWORD got = GetEnvironmentVariableW(name, text.data(), n);
    if (got == 0 && GetLastError() == ERROR_ENVVAR_NOT_FOUND) return std::nullopt;
    text.resize(got);
    return text;
}

std::wstring trimWide(std::wstring text) {
    auto space = [](wchar_t c) { return c == L' ' || c == L'\t' || c == L'\n' || c == L'\r' || c == L'\f' || c == L'\v'; };
    while (!text.empty() && space(text.front())) text.erase(text.begin());
    while (!text.empty() && space(text.back())) text.pop_back();
    return text;
}
#endif

std::filesystem::path homeDir() {
#if defined(_WIN32)
    if (auto user = envWide(L"USERPROFILE"))
        if (!user->empty()) return std::filesystem::path(*user);
    auto drive = envWide(L"HOMEDRIVE");
    auto path = envWide(L"HOMEPATH");
    if (drive && path && !drive->empty()) return std::filesystem::path(*drive + *path);
    return std::filesystem::path(L".");
#else
    const char *home = std::getenv("HOME");
    if (home && home[0]) return std::filesystem::path(home);
    return std::filesystem::path(".");
#endif
}

std::string envUtf8(const char *name) {
    const char *value = std::getenv(name);
    return value ? std::string(value) : std::string();
}

std::filesystem::path durableDir() {
#if defined(_WIN32)
    if (auto raw = envWide(L"FRAMESPIK_WORKSPACE_DATA_DIR")) {
        std::wstring text = trimWide(*raw);
        if (!text.empty()) return std::filesystem::path(text);
    }
    if (auto db = envWide(L"DJANGO_DB_PATH")) {
        std::wstring text = trimWide(*db);
        if (!text.empty()) return std::filesystem::path(text).parent_path();
    }
    auto app = envWide(L"APPDATA");
    std::wstring roaming = app ? trimWide(*app) : L"";
    std::filesystem::path root = !roaming.empty() ? std::filesystem::path(roaming) / "framespik"
                                                  : homeDir() / "AppData" / "Roaming" / "framespik";
    return root / "django";
#elif defined(__APPLE__)
    std::string raw = trimAscii(envUtf8("FRAMESPIK_WORKSPACE_DATA_DIR"));
    if (!raw.empty()) return std::filesystem::path(raw);
    std::string db = trimAscii(envUtf8("DJANGO_DB_PATH"));
    if (!db.empty()) return std::filesystem::path(db).parent_path();
    return homeDir() / "Library" / "Application Support" / "framespik" / "django";
#else
    std::string raw = trimAscii(envUtf8("FRAMESPIK_WORKSPACE_DATA_DIR"));
    if (!raw.empty()) return std::filesystem::path(raw);
    std::string db = trimAscii(envUtf8("DJANGO_DB_PATH"));
    if (!db.empty()) return std::filesystem::path(db).parent_path();
    std::string xdg = trimAscii(envUtf8("XDG_CONFIG_HOME"));
    std::filesystem::path root = !xdg.empty() ? std::filesystem::path(xdg) / "framespik" : homeDir() / ".config" / "framespik";
    return root / "django";
#endif
}

std::filesystem::path fsFromUtf8(const std::string &text) {
#if defined(_WIN32)
    if (text.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0);
    std::wstring wide(n > 0 ? n : 0, L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), wide.data(), n);
    return std::filesystem::path(wide);
#else
    return std::filesystem::path(text);
#endif
}

std::vector<std::filesystem::path> rootPaths() {
    std::vector<std::filesystem::path> roots;
#if defined(_WIN32)
    auto program = envWide(L"PROGRAMDATA");
    std::filesystem::path programData = (program && !program->empty()) ? std::filesystem::path(*program) : std::filesystem::path(L"C:\\ProgramData");
    roots.push_back(programData / "Adobe" / "CameraRaw" / "Settings" / "Adobe" / "Profiles");
    if (auto app = envWide(L"APPDATA"))
        if (!app->empty()) roots.push_back(std::filesystem::path(*app) / "Adobe" / "CameraRaw" / "Settings");
    if (auto extra = envWide(L"FRAMESPIK_ADOBE_PROFILES"))
        if (!extra->empty()) roots.insert(roots.begin(), std::filesystem::path(*extra));
#elif defined(__APPLE__)
    roots.push_back(std::filesystem::path("/Library/Application Support/Adobe/CameraRaw/Settings/Adobe/Profiles"));
    roots.push_back(homeDir() / "Library" / "Application Support" / "Adobe" / "CameraRaw" / "Settings");
    std::string extra = envUtf8("FRAMESPIK_ADOBE_PROFILES");
    if (!extra.empty()) roots.insert(roots.begin(), std::filesystem::path(extra));
#else
    std::string extra = envUtf8("FRAMESPIK_ADOBE_PROFILES");
    if (!extra.empty()) roots.push_back(std::filesystem::path(extra));
#endif
    return roots;
}

bool nameIsXmp(const std::filesystem::path &file) {
    std::string name = pathUtf8(file.filename());
    if (name.size() < 4) return false;
    std::string tail = name.substr(name.size() - 4);
#if defined(_WIN32)
    tail = lowerAscii(tail);
#endif
    return tail == ".xmp";
}

void collectXmp(const std::filesystem::path &dir, std::vector<std::filesystem::path> &out) {
    std::error_code ec;
    std::filesystem::directory_iterator it(dir, std::filesystem::directory_options::skip_permission_denied, ec);
    if (ec) return;
    std::vector<std::filesystem::path> children;
    for (; it != std::filesystem::directory_iterator(); it.increment(ec)) {
        if (ec) {
            ec.clear();
            continue;
        }
        const std::filesystem::directory_entry &entry = *it;
        std::error_code kind;
        if (entry.is_symlink(kind)) {
            if (nameIsXmp(entry.path())) out.push_back(entry.path());
            continue;
        }
        if (entry.is_directory(kind)) {
            children.push_back(entry.path());
            continue;
        }
        if (nameIsXmp(entry.path())) out.push_back(entry.path());
    }
    for (const auto &child : children) collectXmp(child, out);
}

std::vector<std::string> relativeParts(const std::filesystem::path &root, const std::filesystem::path &file) {
    auto norm = [](std::string text) {
        for (char &c : text)
            if (c == '\\') c = '/';
        while (!text.empty() && text.back() == '/') text.pop_back();
        return text;
    };
    std::string base = norm(pathUtf8(root));
    std::string full = norm(pathUtf8(file));
    std::string rest = full;
    if (full.size() > base.size() && full.compare(0, base.size(), base) == 0 && full[base.size()] == '/') rest = full.substr(base.size() + 1);
    std::vector<std::string> parts;
    std::size_t i = 0;
    while (i < rest.size()) {
        std::size_t j = rest.find('/', i);
        if (j == std::string::npos) j = rest.size();
        if (j > i) parts.push_back(rest.substr(i, j - i));
        i = j + 1;
    }
    return parts;
}

std::string readSome(const std::filesystem::path &path, std::optional<std::size_t> limit) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::filesystem::filesystem_error("read", path, std::make_error_code(std::errc::io_error));
    if (limit) {
        std::string data(*limit, '\0');
        in.read(data.data(), std::streamsize(*limit));
        data.resize(static_cast<std::size_t>(in.gcount()));
        return data;
    }
    std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (in.bad()) throw std::filesystem::filesystem_error("read", path, std::make_error_code(std::errc::io_error));
    return data;
}

std::string jsonString(const std::string &text) {
    std::string out = "\"";
    const auto *b = reinterpret_cast<const unsigned char *>(text.data());
    std::size_t n = text.size();
    std::size_t i = 0;
    auto appendU = [&](uint32_t cp) {
        char buf[8];
        std::snprintf(buf, sizeof buf, "\\u%04x", cp);
        out += buf;
    };
    while (i < n) {
        unsigned char c = b[i];
        if (c == '"') {
            out += "\\\"";
            ++i;
            continue;
        }
        if (c == '\\') {
            out += "\\\\";
            ++i;
            continue;
        }
        if (c == '\b') {
            out += "\\b";
            ++i;
            continue;
        }
        if (c == '\f') {
            out += "\\f";
            ++i;
            continue;
        }
        if (c == '\n') {
            out += "\\n";
            ++i;
            continue;
        }
        if (c == '\r') {
            out += "\\r";
            ++i;
            continue;
        }
        if (c == '\t') {
            out += "\\t";
            ++i;
            continue;
        }
        if (c < 0x20) {
            appendU(c);
            ++i;
            continue;
        }
        if (c < 0x80) {
            out.push_back(char(c));
            ++i;
            continue;
        }
        uint32_t cp = 0;
        std::size_t need = 0;
        if ((c & 0xE0) == 0xC0 && i + 1 < n) {
            cp = ((c & 0x1F) << 6) | (b[i + 1] & 0x3F);
            need = 2;
        } else if ((c & 0xF0) == 0xE0 && i + 2 < n) {
            cp = ((c & 0x0F) << 12) | ((b[i + 1] & 0x3F) << 6) | (b[i + 2] & 0x3F);
            need = 3;
        } else if ((c & 0xF8) == 0xF0 && i + 3 < n) {
            cp = ((c & 0x07) << 18) | ((b[i + 1] & 0x3F) << 12) | ((b[i + 2] & 0x3F) << 6) | (b[i + 3] & 0x3F);
            need = 4;
        }
        if (!need) {
            appendU(c);
            ++i;
            continue;
        }
        if (cp > 0xFFFF) {
            uint32_t u = cp - 0x10000;
            appendU(0xD800 + (u >> 10));
            appendU(0xDC00 + (u & 0x3FF));
        } else appendU(cp);
        i += need;
    }
    out.push_back('"');
    return out;
}

bool jsonWhole(double value) {
    if (!std::isfinite(value)) return false;
    double rounded = std::nearbyint(value);
    return rounded == value && std::fabs(value) < 9007199254740992.0;
}

std::string tableBlob(const std::string &content, const std::string &key) {
    const std::string needle = "crs:Table_" + key + "=\"";
    std::size_t pos = content.find(needle);
    if (pos == std::string::npos) return {};
    std::size_t value = pos + needle.size();
    std::size_t quote = content.find('"', value);
    if (quote == std::string::npos) return {};
    return htmlUnescape(content.substr(value, quote - value));
}

struct TableSlot {
    std::string id;
    std::string key;
    ParsedTable table;
};

struct BakedSlot {
    std::string id;
    std::string stage;
    double amount = 0;
    BakedLut lut;
};

struct State {
    std::recursive_mutex mu;
    std::optional<std::vector<ProfileEntry>> catalog;
    std::list<TableSlot> tables;
    std::list<BakedSlot> baked;
};

State &state() {
    static State value;
    return value;
}

std::vector<ProfileEntry> scanRoot(const std::filesystem::path &root, const std::string &source) {
    std::vector<ProfileEntry> entries;
    std::error_code ec;
    if (!std::filesystem::is_directory(root, ec)) return entries;
    std::vector<std::filesystem::path> files;
    collectXmp(root, files);
    std::vector<std::pair<std::vector<std::string>, std::filesystem::path>> ordered;
    ordered.reserve(files.size());
    for (const auto &file : files) ordered.push_back({relativeParts(root, file), file});
    std::stable_sort(ordered.begin(), ordered.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
    for (const auto &item : ordered) {
        try {
            std::error_code sizeError;
            auto size = std::filesystem::file_size(item.second, sizeError);
            if (sizeError || size > kMaxProfileBytes) continue;
            std::string head = decodeUtf8Ignore(readSome(item.second, kHeadBytes));
            if (head.find("PresetType=\"Look\"") == std::string::npos || hasCameraRestriction(head)) continue;
            std::string content = normalizeNewlines(decodeUtf8Ignore(readSome(item.second, std::nullopt)));
            if (auto entry = parseProfile(content, source, pathUtf8(item.second))) entries.push_back(std::move(*entry));
        } catch (const std::filesystem::filesystem_error &) {
            continue;
        }
    }
    return entries;
}

std::string readProfileText(const ProfileEntry &entry) {
    if (entry.path.empty()) return {};
    return normalizeNewlines(decodeUtf8Ignore(readSome(fsFromUtf8(entry.path), std::nullopt)));
}

std::optional<ParsedTable> cachedTable(const ProfileEntry &entry, const std::string &key) {
    if (key.empty()) return std::nullopt;
    auto &st = state();
    {
        std::lock_guard<std::recursive_mutex> lock(st.mu);
        for (auto it = st.tables.begin(); it != st.tables.end(); ++it) {
            if (it->id == entry.id && it->key == key) {
                st.tables.splice(st.tables.end(), st.tables, it);
                return it->table;
            }
        }
    }
    std::string text = tableBlob(readProfileText(entry), key);
    if (text.empty()) return std::nullopt;
    ParsedTable table = parseTable(decodeBlob(text, key));
    std::lock_guard<std::recursive_mutex> lock(st.mu);
    st.tables.push_back(TableSlot{entry.id, key, table});
    while (st.tables.size() > kTableCache) st.tables.pop_front();
    return table;
}

std::optional<BakedLut> bakedTable(const ProfileEntry &entry, const std::string &stage, double amount) {
    const std::string &key = stage == "look" ? entry.lookKey : entry.rgbKey;
    if (key.empty() || amount <= 0.0) return std::nullopt;
    const double rounded = fpk::npy::pyRound(amount, 3);
    auto &st = state();
    {
        std::lock_guard<std::recursive_mutex> lock(st.mu);
        for (auto it = st.baked.begin(); it != st.baked.end(); ++it) {
            if (it->id == entry.id && it->stage == stage && it->amount == rounded) {
                st.baked.splice(st.baked.end(), st.baked, it);
                return it->lut;
            }
        }
    }
    auto found = cachedTable(entry, key);
    if (!found) return std::nullopt;
    BakedLut baked;
    if (found->look) {
        LookTable look = found->lookTable;
        baked = bake([look, amount](const cv::Mat &linear) { return applyLookTable(linear, look, static_cast<float>(amount)); });
    } else {
        RgbTable rgb = found->rgbTable;
        baked = bake([rgb, amount](const cv::Mat &linear) { return applyRgbTable(linear, rgb, static_cast<float>(amount)); });
    }
    std::lock_guard<std::recursive_mutex> lock(st.mu);
    st.baked.push_back(BakedSlot{entry.id, stage, rounded, baked});
    while (st.baked.size() > kBakedCache) st.baked.pop_front();
    return baked;
}

std::string attrText(const std::string &name, const std::string &value) {
    return "crs:" + name + "=\"" + htmlEscape(value, true) + "\"";
}

std::string altElement(const std::string &name, const std::string &value) {
    return "\n    <crs:" + name + ">\n     <rdf:Alt>\n      <rdf:li xml:lang=\"x-default\">" + htmlEscape(value, false) +
           "</rdf:li>\n     </rdf:Alt>\n    </crs:" + name + ">";
}

std::string lookBlock(const std::vector<std::string> &attrs, const std::string &group, const std::string &parameters) {
    std::string head;
    for (std::size_t i = 0; i < attrs.size(); ++i) {
        if (i) head += "\n     ";
        head += attrs[i];
    }
    return "\n   <crs:Look>\n    <rdf:Description\n     " + head + ">" + altElement("Group", group) + parameters +
           "\n    </rdf:Description>\n   </crs:Look>";
}

bool settingNameOk(const std::string &name) {
    if (name.empty() || !asciiAlpha(static_cast<unsigned char>(name[0]))) return false;
    for (unsigned char c : name)
        if (!asciiAlnum(c)) return false;
    return true;
}

int groupRank(const std::string &group) {
    for (int i = 0; i < 6; ++i)
        if (group == kGroupOrder[i]) return i;
    return 6;
}

fpk::editjson::Json jsonStringValue(const std::string &text) {
    fpk::editjson::Json value;
    value.type = fpk::editjson::Json::Type::String;
    value.s = text;
    return value;
}

fpk::editjson::Json jsonBoolValue(bool flag) {
    fpk::editjson::Json value;
    value.type = fpk::editjson::Json::Type::Bool;
    value.b = flag;
    return value;
}

fpk::editjson::Json publicJson(const std::string &id, const std::string &name, const std::string &group, const std::string &source,
                               bool supportsAmount, bool monochrome) {
    fpk::editjson::Json row;
    row.type = fpk::editjson::Json::Type::Object;
    row.o = {{"id", jsonStringValue(id)},
             {"name", jsonStringValue(name)},
             {"group", jsonStringValue(group)},
             {"source", jsonStringValue(source)},
             {"supportsAmount", jsonBoolValue(supportsAmount)},
             {"monochrome", jsonBoolValue(monochrome)}};
    return row;
}

void replaceFile(const std::filesystem::path &temp, const std::filesystem::path &target) {
#if defined(_WIN32)
    if (!MoveFileExW(temp.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING))
        throw std::filesystem::filesystem_error("replace", temp, target, std::make_error_code(std::errc::io_error));
#else
    std::filesystem::rename(temp, target);
#endif
}

}  // namespace

std::string pythonDumps(const fpk::editjson::Json &value) {
    using fpk::editjson::Json;
    switch (value.type) {
    case Json::Type::Null: return "null";
    case Json::Type::Bool: return value.b ? "true" : "false";
    case Json::Type::Number: {
        if (jsonWhole(value.n)) {
            char buf[64];
            std::snprintf(buf, sizeof buf, "%.0f", value.n);
            return buf;
        }
        char buf[64];
        std::snprintf(buf, sizeof buf, "%.17g", value.n);
        return buf;
    }
    case Json::Type::String: return jsonString(value.s);
    case Json::Type::Array: {
        std::string out = "[";
        for (std::size_t i = 0; i < value.a.size(); ++i) {
            if (i) out += ", ";
            out += pythonDumps(value.a[i]);
        }
        out += "]";
        return out;
    }
    case Json::Type::Object: {
        std::string out = "{";
        for (std::size_t i = 0; i < value.o.size(); ++i) {
            if (i) out += ", ";
            out += jsonString(value.o[i].first);
            out += ": ";
            out += pythonDumps(value.o[i].second);
        }
        out += "}";
        return out;
    }
    }
    return "null";
}

std::vector<std::string> adobeRoots() {
    std::vector<std::string> roots;
    for (const auto &path : rootPaths()) roots.push_back(pathUtf8(path));
    return roots;
}

std::string importedRoot() { return pathUtf8(durableDir() / "edit-profiles"); }

std::optional<ProfileEntry> parseProfile(const std::string &content, const std::string &source, const std::string &path) {
    std::size_t begin = 0;
    std::size_t end = 0;
    if (!findDescription(content, begin, end)) return std::nullopt;
    auto found = attributesOf(content.substr(begin, end - begin));
    const std::string *preset = fieldOf(found, "PresetType");
    if (!preset || lowerAscii(trimAscii(*preset)) != "look") return std::nullopt;
    const std::string *restriction = fieldOf(found, "CameraModelRestriction");
    if (restriction && !trimAscii(*restriction).empty()) return std::nullopt;
    const std::string *uuidField = fieldOf(found, "UUID");
    std::string uuid = uuidField ? upperAscii(trimAscii(*uuidField)) : std::string();
    if (!uuidOk(uuid)) return std::nullopt;
    std::string name = altText(content, "Name");
    if (name.empty()) {
        const std::string *attr = fieldOf(found, "Name");
        if (attr) name = trimAscii(*attr);
    }
    if (name.empty()) name = fileStem(path);
    if (name.empty()) return std::nullopt;
    std::string group = altText(content, "Group");
    if (group.empty()) {
        const std::string *attr = fieldOf(found, "Group");
        if (attr) group = trimAscii(*attr);
    }
    if (group.empty()) group = source == "adobe" ? "Profiles" : kImportedGroup;
    ProfileEntry entry;
    entry.id = uuid;
    entry.name = name;
    entry.group = group;
    entry.source = source;
    entry.uuid = uuid;
    entry.path = path;
    entry.supportsAmount = flagOf(fieldOf(found, "SupportsAmount"), false);
    entry.monochrome = flagOf(fieldOf(found, "ConvertToGrayscale"), false);
    entry.outputReferred = flagOf(fieldOf(found, "SupportsOutputReferred"), true);
    entry.sceneReferred = flagOf(fieldOf(found, "SupportsSceneReferred"), true);
    if (const std::string *copyright = fieldOf(found, "Copyright")) entry.copyright = *copyright;
    entry.sortName = altText(content, "SortName");
    if (entry.sortName.empty()) entry.sortName = name;
    if (const std::string *look = fieldOf(found, "LookTable")) entry.lookKey = upperAscii(trimAscii(*look));
    if (const std::string *rgb = fieldOf(found, "RGBTable")) entry.rgbKey = upperAscii(trimAscii(*rgb));
    entry.rgbAmount = 1.0;
    if (const std::string *amount = fieldOf(found, "RGBTableAmount")) {
        double number = 0;
        if (parseFloat(*amount, number)) entry.rgbAmount = clampAmount(number, 0.0, 4.0);
    }
    for (const auto &item : found) {
        if (metaField(item.first) || item.first.rfind("Table_", 0) == 0) continue;
        entry.settings.push_back(item);
    }
    auto curves = curvePairs(content.substr(end));
    for (int i = 0; i < 4; ++i) {
        const auto it = std::find_if(curves.begin(), curves.end(), [&](const auto &item) {
            return item.first == kCurveKeys[i];
        });
        if (it != curves.end()) entry.curves.push_back(*it);
    }
    return entry;
}

std::vector<ProfileEntry> catalog(bool refresh) {
    auto &st = state();
    std::lock_guard<std::recursive_mutex> lock(st.mu);
    if (st.catalog && !refresh) return *st.catalog;
    std::vector<ProfileEntry> found;
    auto take = [&](const std::filesystem::path &root, const std::string &source) {
        std::vector<ProfileEntry> rows;
        try {
            rows = scanRoot(root, source);
        } catch (const std::exception &) {
            rows.clear();
        }
        for (auto &entry : rows) {
            bool seen = false;
            for (const auto &have : found)
                if (have.id == entry.id) seen = true;
            if (!seen) found.push_back(std::move(entry));
        }
    };
    for (const auto &root : rootPaths()) {
        std::string name = pathUtf8(root.filename());
        std::string parent = pathUtf8(root.parent_path().filename());
        take(root, name == "Profiles" && parent == "Adobe" ? "adobe" : "installed");
    }
    try {
        auto rows = scanRoot(durableDir() / "edit-profiles", "imported");
        for (auto &entry : rows) {
            entry.group = kImportedGroup;
            bool seen = false;
            for (const auto &have : found)
                if (have.id == entry.id) seen = true;
            if (!seen) found.push_back(std::move(entry));
        }
    } catch (const std::exception &) {
    }
    st.catalog = found;
    return found;
}

void forgetCatalog() {
    auto &st = state();
    std::lock_guard<std::recursive_mutex> lock(st.mu);
    st.catalog.reset();
}

std::optional<ProfileEntry> profileEntry(const std::string &profileId) {
    std::string key = upperAscii(trimAscii(profileId));
    if (!uuidOk(key)) return std::nullopt;
    for (const auto &entry : catalog())
        if (entry.id == key) return entry;
    return std::nullopt;
}

fpk::editjson::Json listProfiles(bool raw) {
    using fpk::editjson::Json;
    std::vector<ProfileEntry> imported;
    std::vector<ProfileEntry> rows;
    for (const auto &entry : catalog()) {
        if (entry.group == "Profiles" || entry.group == "Adaptive") continue;
        if (raw && !entry.sceneReferred) continue;
        if (!raw && !entry.outputReferred) continue;
        if (entry.group == kImportedGroup) imported.push_back(entry);
        else rows.push_back(entry);
    }
    std::stable_sort(imported.begin(), imported.end(), [](const ProfileEntry &a, const ProfileEntry &b) {
        return lowerAscii(a.sortName) < lowerAscii(b.sortName);
    });
    std::stable_sort(rows.begin(), rows.end(), [](const ProfileEntry &a, const ProfileEntry &b) {
        int ra = groupRank(a.group);
        int rb = groupRank(b.group);
        if (ra != rb) return ra < rb;
        if (a.group != b.group) return a.group < b.group;
        return lowerAscii(a.sortName) < lowerAscii(b.sortName);
    });
    Json groupList;
    groupList.type = Json::Type::Array;
    auto pushGroup = [&](const std::string &name, Json items) {
        Json group;
        group.type = Json::Type::Object;
        group.o = {{"group", jsonStringValue(name)}, {"items", std::move(items)}};
        groupList.a.push_back(std::move(group));
    };
    if (!imported.empty()) {
        Json items;
        items.type = Json::Type::Array;
        for (const auto &entry : imported)
            items.a.push_back(publicJson(entry.id, entry.name, entry.group, entry.source, entry.supportsAmount, entry.monochrome));
        pushGroup("My imports", std::move(items));
    }
    Json basic;
    basic.type = Json::Type::Array;
    const BasicRow *list = raw ? kRawList : kRenderedList;
    int count = raw ? 7 : 2;
    for (int i = 0; i < count; ++i)
        basic.a.push_back(publicJson(list[i].id, list[i].name, "Basic", "basic", false, std::string(list[i].id) == "monochrome"));
    pushGroup("Basic", std::move(basic));
    for (const auto &entry : rows) {
        if (groupList.a.empty() || groupList.a.back().o.size() < 1 || groupList.a.back().o[0].second.s != entry.group) {
            Json items;
            items.type = Json::Type::Array;
            pushGroup(entry.group, std::move(items));
        }
        groupList.a.back().o[1].second.a.push_back(
            publicJson(entry.id, entry.name, entry.group, entry.source, entry.supportsAmount, entry.monochrome));
    }
    bool adobe = false;
    for (const auto &entry : imported)
        if (entry.source == "adobe") adobe = true;
    for (const auto &entry : rows)
        if (entry.source == "adobe") adobe = true;
    Json out;
    out.type = Json::Type::Object;
    out.o = {{"groups", std::move(groupList)}, {"adobeFound", jsonBoolValue(adobe)}};
    return out;
}

std::optional<ProfileLayer> profileLayer(const std::string &profileId, double amountPercent) {
    std::string key = trimAscii(profileId);
    if (key == "monochrome") {
        ProfileLayer layer;
        layer.monochrome = true;
        layer.scale = 1;
        layer.panel.type = fpk::editjson::Json::Type::Object;
        return layer;
    }
    auto entry = profileEntry(key);
    if (!entry) return std::nullopt;
    ProfileLayer layer;
    layer.scale = entry->supportsAmount ? clampAmount(amountPercent / 100.0, 0.0, 2.0) : 1.0;
    layer.monochrome = entry->monochrome;
    try {
        if (auto look = bakedTable(*entry, "look", layer.scale)) {
            layer.lookLut = *look;
            layer.hasLook = true;
        }
        if (auto rgb = bakedTable(*entry, "rgb", entry->rgbAmount * layer.scale)) {
            layer.rgbLut = *rgb;
            layer.hasRgb = true;
        }
    } catch (const TableError &) {
    } catch (const std::filesystem::filesystem_error &) {
    }
    std::map<std::string, std::string> settings;
    for (const auto &item : entry->settings) settings[item.first] = item.second;
    layer.panel = panelFromFields(settings, entry->curves);
    return layer;
}

ProfileEntry importProfile(const std::string &fileName, const std::string &content) {
    if (decodeUtf8Ignore(content).size() > kMaxProfileBytes) throw std::runtime_error("That profile is too large.");
    if (lowerAscii(fileName).size() >= 4 && lowerAscii(fileName).compare(lowerAscii(fileName).size() - 4, 4, ".dcp") == 0)
        throw std::runtime_error("That is a camera profile (.dcp). Import a creative profile saved as .xmp.");
    auto entry = parseProfile(content, "imported", "");
    if (!entry) throw std::runtime_error("That file is not a colour profile Lightroom can use.");
    for (const std::string &key : {entry->lookKey, entry->rgbKey}) {
        if (key.empty()) continue;
        std::string blob = tableBlob(content, key);
        if (blob.empty()) throw std::runtime_error("That profile is missing its colour table.");
        try {
            parseTable(decodeBlob(blob, key));
        } catch (const TableError &) {
            throw std::runtime_error("That profile has a colour table that could not be read.");
        }
    }
    std::filesystem::path root = durableDir() / "edit-profiles";
    std::filesystem::create_directories(root);
    std::filesystem::path target = root / (entry->uuid + ".xmp");
    std::filesystem::path temp = target;
    temp.replace_extension(".tmp");
    std::string encoded;
#if defined(_WIN32)
    const char *newline = "\r\n";
#else
    const char *newline = "\n";
#endif
    for (char c : content) {
        if (c == '\n') encoded += newline;
        else encoded.push_back(c);
    }
    {
        std::ofstream out(temp, std::ios::binary);
        if (!out) throw std::filesystem::filesystem_error("write", temp, std::make_error_code(std::errc::io_error));
        out.write(encoded.data(), std::streamsize(encoded.size()));
        if (!out) throw std::filesystem::filesystem_error("write", temp, std::make_error_code(std::errc::io_error));
    }
    replaceFile(temp, target);
    forgetCatalog();
    if (auto stored = profileEntry(entry->uuid)) return *stored;
    return *entry;
}

bool deleteImported(const std::string &profileId) {
    auto entry = profileEntry(profileId);
    if (!entry || entry->source != "imported" || entry->path.empty()) return false;
    std::error_code ec;
    std::filesystem::remove(fsFromUtf8(entry->path), ec);
    if (ec) return false;
    forgetCatalog();
    return true;
}

std::pair<std::string, std::vector<std::pair<std::string, std::string>>> lookXmp(const std::string &profileId, double amountPercent, bool raw) {
    std::string key = trimAscii(profileId);
    if (raw) {
        for (const RawLook &look : kLooks) {
            if (key != look.id) continue;
            std::vector<std::string> attrs = {
                attrText("Name", look.name),
                attrText("Amount", "1"),
                attrText("UUID", look.uuid),
                attrText("SupportsAmount", "false"),
                attrText("SupportsMonochrome", "false"),
                attrText("SupportsOutputReferred", "false"),
                attrText("Stubbed", "true"),
            };
            return {lookBlock(attrs, "Profiles", ""), {}};
        }
    }
    auto entry = profileEntry(key);
    if (!entry) return {};
    double scale = entry->supportsAmount ? clampAmount(amountPercent / 100.0, 0.0, 2.0) : 1.0;
    std::vector<std::string> attrs = {
        attrText("Name", entry->name),
        attrText("Amount", formatPyG(scale)),
        attrText("UUID", entry->uuid),
        attrText("SupportsAmount", entry->supportsAmount ? "true" : "false"),
        attrText("SupportsMonochrome", entry->monochrome ? "true" : "false"),
        attrText("SupportsOutputReferred", entry->outputReferred ? "true" : "false"),
    };
    if (!entry->copyright.empty()) attrs.push_back(attrText("Copyright", entry->copyright));
    if (entry->source != "imported") {
        attrs.push_back(attrText("Stubbed", "true"));
        return {lookBlock(attrs, entry->group, ""), {}};
    }
    std::vector<std::string> params = {
        attrText("Version", "15.4"),
        attrText("ProcessVersion", "15.4"),
        attrText("ConvertToGrayscale", entry->monochrome ? "True" : "False"),
    };
    std::vector<std::pair<std::string, std::string>> extra;
    std::string stored;
    try {
        stored = readProfileText(*entry);
    } catch (const std::filesystem::filesystem_error &) {
        stored.clear();
    }
    if (!entry->lookKey.empty()) {
        params.push_back(attrText("LookTable", entry->lookKey));
        std::string text = tableBlob(stored, entry->lookKey);
        if (!text.empty()) extra.emplace_back("Table_" + entry->lookKey, text);
    }
    if (!entry->rgbKey.empty()) {
        params.push_back(attrText("RGBTable", entry->rgbKey));
        params.push_back(attrText("RGBTableAmount", formatPyG(entry->rgbAmount)));
        std::string text = tableBlob(stored, entry->rgbKey);
        if (!text.empty()) extra.emplace_back("Table_" + entry->rgbKey, text);
    }
    for (const auto &item : entry->settings)
        if (settingNameOk(item.first)) params.push_back(attrText(item.first, item.second));
    std::string curves;
    for (const auto &curve : entry->curves) {
        const char *crs = nullptr;
        for (int i = 0; i < 4; ++i)
            if (curve.first == kCurveKeys[i]) crs = kCurveCrs[i];
        if (!crs) throw std::runtime_error("NOT-PORTED: curve channel is not one of the four ToneCurvePV2012 names");
        std::string items;
        for (const auto &point : curve.second)
            items += "\n        <rdf:li>" + std::to_string(point.first) + ", " + std::to_string(point.second) + "</rdf:li>";
        curves += std::string("\n      <crs:") + crs + ">\n       <rdf:Seq>" + items + "\n       </rdf:Seq>\n      </crs:" + crs + ">";
    }
    std::string body;
    for (std::size_t i = 0; i < params.size(); ++i) {
        if (i) body += "\n      ";
        body += params[i];
    }
    std::string parameters = "\n    <crs:Parameters>\n     <rdf:Description\n      " + body + ">" + curves +
                             "\n     </rdf:Description>\n    </crs:Parameters>";
    std::string group = entry->group == kImportedGroup ? "Profiles" : entry->group;
    return {lookBlock(attrs, group, parameters), extra};
}

std::string profileIdForLook(const fpk::editjson::Json &look, const std::string &) {
    std::string uuid = upperAscii(look.str("uuid"));
    std::string name = lowerAscii(trimAscii(look.str("name")));
    for (const RawLook &row : kLooks) {
        if (std::string(row.id) == "adobe-color") continue;
        if (!uuid.empty() && uuid == row.uuid) return row.id;
        std::string folded = lowerAscii(row.name);
        if (uuid.empty() && name == folded) return row.id;
    }
    if (!uuid.empty() && profileEntry(uuid)) return uuid;
    if (name == "monochrome") return "monochrome";
    if (name == "color") return "color";
    return {};
}

std::pair<std::string, std::string> rawLook(const std::string &id) {
    for (const RawLook &look : kLooks)
        if (id == look.id) return {look.name, look.uuid};
    return {};
}

const char *const *rawLookIds() {
    static const char *ids[] = {"color", "adobe-color", "landscape", "monochrome", "neutral", "portrait", "vivid", nullptr};
    return ids;
}

}  // namespace fpk::edit
