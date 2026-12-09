#include "grade_parse.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#if __has_include("pyjson.h")
#include "pyjson.h"
#else
#include "pending/pyjson_api.h"
#endif

namespace fpk::edit {

namespace {

struct NotAFloat {};

struct Cp {
    size_t begin = 0;
    size_t end = 0;
    std::uint32_t cp = 0;
};

// One UTF-8 code point. An invalid byte is returned as itself so it is not treated as space.
bool utf8Next(const std::string &text, size_t &index, Cp &out) {
    if (index >= text.size()) return false;
    const auto lead = static_cast<unsigned char>(text[index]);
    out.begin = index;
    if (lead < 0x80) {
        out.cp = lead;
        out.end = ++index;
        return true;
    }
    const size_t need = lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : lead < 0xF8 ? 4 : 0;
    if (need == 0 || index + need > text.size()) {
        out.cp = lead;
        out.end = ++index;
        return true;
    }
    for (size_t k = 1; k < need; ++k) {
        if ((static_cast<unsigned char>(text[index + k]) & 0xC0) != 0x80) {
            out.cp = lead;
            out.end = ++index;
            return true;
        }
    }
    if (need == 2) {
        out.cp = (static_cast<std::uint32_t>(lead & 0x1F) << 6) |
                 static_cast<unsigned char>(text[index + 1] & 0x3F);
    } else if (need == 3) {
        out.cp = (static_cast<std::uint32_t>(lead & 0x0F) << 12) |
                 (static_cast<std::uint32_t>(static_cast<unsigned char>(text[index + 1] & 0x3F)) << 6) |
                 static_cast<unsigned char>(text[index + 2] & 0x3F);
    } else {
        out.cp = (static_cast<std::uint32_t>(lead & 0x07) << 18) |
                 (static_cast<std::uint32_t>(static_cast<unsigned char>(text[index + 1] & 0x3F)) << 12) |
                 (static_cast<std::uint32_t>(static_cast<unsigned char>(text[index + 2] & 0x3F)) << 6) |
                 static_cast<unsigned char>(text[index + 3] & 0x3F);
    }
    index += need;
    out.end = index;
    return true;
}

std::vector<Cp> codePoints(const std::string &text) {
    std::vector<Cp> out;
    size_t index = 0;
    Cp cp;
    while (utf8Next(text, index, cp)) out.push_back(cp);
    return out;
}

// str.strip() on Python 3.12. Includes U+001C..U+001F, which float() does not skip.
bool stripSpace(std::uint32_t cp) {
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

// Characters float() skips at either end on Python 3.12. U+001C..U+001F stay and fail the parse.
bool floatSpace(std::uint32_t cp) { return cp != 0x001C && cp != 0x001D && cp != 0x001E && cp != 0x001F && stripSpace(cp); }

std::string trimWith(const std::string &text, bool (*space)(std::uint32_t)) {
    const std::vector<Cp> points = codePoints(text);
    size_t first = 0;
    size_t last = points.size();
    while (first < last && space(points[first].cp)) ++first;
    while (last > first && space(points[last - 1].cp)) --last;
    if (first >= last) return {};
    return text.substr(points[first].begin, points[last - 1].end - points[first].begin);
}

std::string pyStrip(const std::string &text) { return trimWith(text, stripSpace); }

bool asciiOnly(const std::string &text) {
    for (unsigned char c : text)
        if (c >= 0x80) return false;
    return true;
}

bool isDigit(char c) { return c >= '0' && c <= '9'; }

std::string lowerCopy(std::string text) {
    for (char &c : text)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return text;
}

// Python 3.12 float(): underscores between digits, inf/nan, no trailing junk.
// Overflow becomes +/- inf, the same as float('1e309').
double pythonFloat(const std::string &piece) {
    const std::string text = trimWith(piece, floatSpace);
    if (!asciiOnly(text) || text.empty()) throw NotAFloat{};
    size_t index = 0;
    bool neg = false;
    if (text[index] == '+' || text[index] == '-') {
        neg = text[index] == '-';
        ++index;
        if (index >= text.size()) throw NotAFloat{};
    }
    const std::string word = lowerCopy(text.substr(index));
    if (word == "inf" || word == "infinity") return neg ? -std::numeric_limits<double>::infinity() : std::numeric_limits<double>::infinity();
    if (word == "nan") return std::numeric_limits<double>::quiet_NaN();

    std::string cleaned;
    auto digitPart = [&]() -> bool {
        if (index >= text.size() || !isDigit(text[index])) return false;
        cleaned.push_back(text[index++]);
        while (index < text.size() && text[index] == '_') {
            if (index + 1 >= text.size() || !isDigit(text[index + 1])) break;
            ++index;
            cleaned.push_back(text[index++]);
        }
        return true;
    };

    const bool whole = digitPart();
    if (index < text.size() && text[index] == '.') {
        cleaned.push_back('.');
        ++index;
        const bool frac = digitPart();
        if (!whole && !frac) throw NotAFloat{};
    } else if (!whole) {
        throw NotAFloat{};
    }
    if (index < text.size() && (text[index] == 'e' || text[index] == 'E')) {
        cleaned.push_back('e');
        ++index;
        if (index < text.size() && (text[index] == '+' || text[index] == '-')) cleaned.push_back(text[index++]);
        if (!digitPart()) throw NotAFloat{};
    }
    if (index != text.size()) throw NotAFloat{};

    // '1.' and '.5' and '1.e2' become forms from_chars accepts, without changing the value.
    if (!cleaned.empty() && cleaned[0] == '.') cleaned.insert(cleaned.begin(), '0');
    const auto dot = cleaned.find('.');
    if (dot != std::string::npos && (dot + 1 == cleaned.size() || cleaned[dot + 1] == 'e')) cleaned.insert(dot + 1, 1, '0');
    for (size_t plus = cleaned.find("e+"); plus != std::string::npos; plus = cleaned.find("e+", plus)) cleaned.erase(plus + 1, 1);
    if (neg) cleaned.insert(cleaned.begin(), '-');

    double value = 0;
    const char *begin = cleaned.data();
    const char *end = begin + cleaned.size();
    const std::from_chars_result parsed = std::from_chars(begin, end, value, std::chars_format::general);
    if (parsed.ec == std::errc::result_out_of_range && parsed.ptr == end)
        return neg ? -std::numeric_limits<double>::infinity() : std::numeric_limits<double>::infinity();
    if (parsed.ec != std::errc{} || parsed.ptr != end)
        throw std::runtime_error("NOT-PORTED: float from_chars failed for " + cleaned);
    return value;
}

void setU64(std::vector<std::uint32_t> &limbs, std::uint64_t value) {
    limbs.clear();
    if (value == 0) {
        limbs.push_back(0);
        return;
    }
    while (value) {
        limbs.push_back(static_cast<std::uint32_t>(value % 1000000000ull));
        value /= 1000000000ull;
    }
}

void mul2(std::vector<std::uint32_t> &limbs) {
    std::uint32_t carry = 0;
    for (std::uint32_t &limb : limbs) {
        const std::uint64_t wide = static_cast<std::uint64_t>(limb) * 2ull + carry;
        limb = static_cast<std::uint32_t>(wide % 1000000000ull);
        carry = static_cast<std::uint32_t>(wide / 1000000000ull);
    }
    if (carry) limbs.push_back(carry);
}

// Exact decimal of an integer-valued finite double. Used when the integer does not fit in int64.
std::string integerDecimal(double value) {
    std::uint64_t bits = 0;
    std::memcpy(&bits, &value, sizeof bits);
    const bool neg = (bits >> 63) != 0;
    const int exp = static_cast<int>((bits >> 52) & 0x7ff);
    std::uint64_t mant = bits & 0xfffffffffffffULL;
    if (exp == 0 || exp == 0x7ff) throw std::runtime_error("NOT-PORTED: integerDecimal on a non-normal double");
    mant |= 0x10000000000000ULL;
    const int shift = exp - 1023 - 52;
    if (shift < 0) throw std::runtime_error("NOT-PORTED: integerDecimal on a fractional double");
    std::vector<std::uint32_t> limbs;
    setU64(limbs, mant);
    for (int step = 0; step < shift; ++step) mul2(limbs);
    int top = static_cast<int>(limbs.size()) - 1;
    while (top > 0 && limbs[static_cast<size_t>(top)] == 0) --top;
    std::string out = neg ? "-" : "";
    out += std::to_string(limbs[static_cast<size_t>(top)]);
    char pad[16];
    for (int i = top - 1; i >= 0; --i) {
        std::snprintf(pad, sizeof pad, "%09u", static_cast<unsigned>(limbs[static_cast<size_t>(i)]));
        out += pad;
    }
    return out;
}

// int(round(value)). |value| >= 2^52 is already an integer, so round leaves it.
// Below that, pyjson.h pyRound does Python's half-even round.
PyInt roundToPyInt(double value) {
    if (std::isnan(value)) throw NotAFloat{};
    if (std::isinf(value)) throw std::overflow_error("cannot convert float infinity to integer");
    double rounded = value;
    if (std::fabs(value) < 0x1p52) {
        rounded = static_cast<double>(pyRound(value));
        if (!std::isfinite(rounded)) throw std::runtime_error("NOT-PORTED: pyRound returned a non-finite value");
    }
    PyInt out;
    if (rounded >= -0x1p63 && rounded < 0x1p63) {
        out.big = false;
        out.small = static_cast<long long>(rounded);
        return out;
    }
    out.big = true;
    out.asFloat = rounded;
    return out;
}

std::vector<std::string> splitKeep(const std::string &text, char sep) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : text) {
        if (c == sep) {
            out.push_back(cur);
            cur.clear();
        } else {
            cur.push_back(c);
        }
    }
    out.push_back(cur);
    return out;
}

void partition(const std::string &text, char sep, std::string &left, std::string &right) {
    const auto pos = text.find(sep);
    if (pos == std::string::npos) {
        left = text;
        right.clear();
        return;
    }
    left = text.substr(0, pos);
    right = text.substr(pos + 1);
}

PyInt pyZero() { return PyInt{}; }

bool pyTruthy(const PyInt &value) { return value.big || value.small != 0; }

bool pyEqSmall(const PyInt &value, long long literal) { return !value.big && value.small == literal; }

bool pyEq(const PyInt &a, const PyInt &b) {
    if (!a.big && !b.big) return a.small == b.small;
    if (a.big && b.big) return a.asFloat == b.asFloat;
    return false;
}

bool pyGt(const PyInt &a, const PyInt &b) {
    if (!a.big && !b.big) return a.small > b.small;
    if (a.big && b.big) return a.asFloat > b.asFloat;
    if (a.big) return a.asFloat > 0;
    return !(b.asFloat > 0);
}

bool anyRange(const std::vector<PyInt> &values, size_t begin, size_t end) {
    const size_t stop = std::min(end, values.size());
    for (size_t i = begin; i < stop; ++i)
        if (pyTruthy(values[i])) return true;
    return false;
}

bool anyOf(const std::vector<PyInt> &values) { return anyRange(values, 0, values.size()); }

long long clampSmall(const PyInt &value, long long lo, long long hi) {
    if (value.big) return value.asFloat > 0 ? hi : lo;
    return std::max(lo, std::min(hi, value.small));
}

double pyAsFloat(const PyInt &value) { return value.big ? value.asFloat : static_cast<double>(value.small); }

// Python a % b for a positive b, including a negative a.
long long pythonMod(long long value, long long divisor) {
    long long remainder = value % divisor;
    if (remainder < 0) remainder += divisor;
    return remainder;
}

std::string jsonNumber(const PyInt &value) {
    if (!value.big) return std::to_string(value.small);
    return integerDecimal(value.asFloat);
}

void appendHex4(std::string &out, unsigned value) {
    static const char *digits = "0123456789abcdef";
    out.push_back(digits[(value >> 12) & 0xF]);
    out.push_back(digits[(value >> 8) & 0xF]);
    out.push_back(digits[(value >> 4) & 0xF]);
    out.push_back(digits[value & 0xF]);
}

// json.dumps of a string with ensure_ascii True.
std::string jsonQuote(const std::string &text) {
    std::string out = "\"";
    const std::vector<Cp> points = codePoints(text);
    for (const Cp &point : points) {
        const std::uint32_t cp = point.cp;
        if (cp == '"') out += "\\\"";
        else if (cp == '\\') out += "\\\\";
        else if (cp == '\b') out += "\\b";
        else if (cp == '\f') out += "\\f";
        else if (cp == '\n') out += "\\n";
        else if (cp == '\r') out += "\\r";
        else if (cp == '\t') out += "\\t";
        else if (cp < 0x20 || cp > 0x7E) {
            if (cp > 0xFFFF) {
                const std::uint32_t shifted = cp - 0x10000;
                out += "\\u";
                appendHex4(out, 0xD800 + ((shifted >> 10) & 0x3FF));
                out += "\\u";
                appendHex4(out, 0xDC00 + (shifted & 0x3FF));
            } else {
                out += "\\u";
                appendHex4(out, cp);
            }
        } else {
            out.push_back(static_cast<char>(cp));
        }
    }
    out.push_back('"');
    return out;
}

DevelopValue fromInt(const PyInt &value) {
    DevelopValue out;
    out.kind = DevelopValue::Kind::Int;
    out.integer = value;
    return out;
}

DevelopValue fromSmall(long long value) {
    PyInt integer;
    integer.small = value;
    return fromInt(integer);
}

DevelopValue fromBool(bool value) {
    DevelopValue out;
    out.kind = DevelopValue::Kind::Bool;
    out.boolean = value;
    return out;
}

DevelopValue fromText(const std::string &value) {
    DevelopValue out;
    out.kind = DevelopValue::Kind::String;
    out.text = value;
    return out;
}

DevelopValue fromInts(const std::vector<PyInt> &values) {
    DevelopValue out;
    out.kind = DevelopValue::Kind::List;
    out.list.reserve(values.size());
    for (const PyInt &value : values) out.list.push_back(fromInt(value));
    return out;
}

DevelopValue fromSmalls(const std::vector<long long> &values) {
    DevelopValue out;
    out.kind = DevelopValue::Kind::List;
    out.list.reserve(values.size());
    for (long long value : values) out.list.push_back(fromSmall(value));
    return out;
}

DevelopValue emptyObject() {
    DevelopValue out;
    out.kind = DevelopValue::Kind::Object;
    return out;
}

void put(DevelopValue &object, const std::string &key, DevelopValue value) {
    for (auto &item : object.object) {
        if (item.first == key) {
            item.second = std::move(value);
            return;
        }
    }
    object.object.emplace_back(key, std::move(value));
}

void eraseKey(DevelopValue &object, const std::string &key) {
    for (auto it = object.object.begin(); it != object.object.end(); ++it) {
        if (it->first == key) {
            object.object.erase(it);
            return;
        }
    }
}

std::string dumpsValue(const DevelopValue &value) {
    switch (value.kind) {
    case DevelopValue::Kind::Int:
        return jsonNumber(value.integer);
    case DevelopValue::Kind::Bool:
        return value.boolean ? "true" : "false";
    case DevelopValue::Kind::String:
        return jsonQuote(value.text);
    case DevelopValue::Kind::List: {
        std::string out = "[";
        for (size_t i = 0; i < value.list.size(); ++i) {
            if (i) out += ", ";
            out += dumpsValue(value.list[i]);
        }
        out += "]";
        return out;
    }
    case DevelopValue::Kind::Object: {
        std::string out = "{";
        for (size_t i = 0; i < value.object.size(); ++i) {
            if (i) out += ", ";
            out += jsonQuote(value.object[i].first);
            out += ": ";
            out += dumpsValue(value.object[i].second);
        }
        out += "}";
        return out;
    }
    }
    throw std::runtime_error("NOT-PORTED: develop value kind");
}

bool colorKnown(const std::string &color) {
    double center = 0;
    return hslCenter(color, center);
}

}  // namespace

bool hslCenter(const std::string &color, double &center) {
    static constexpr std::pair<const char *, double> kCenter[] = {
        {"red", 0.0}, {"orange", 30.0}, {"yellow", 60.0}, {"green", 120.0},
        {"aqua", 180.0}, {"blue", 240.0}, {"purple", 275.0}, {"magenta", 315.0},
    };
    for (const auto &row : kCenter) {
        if (color == row.first) {
            center = row.second;
            return true;
        }
    }
    return false;
}

bool profileIdFullmatch(const std::string &key) {
    if (key.empty() || key.size() > 40) return false;
    for (unsigned char c : key) {
        const bool letter = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
        const bool digit = c >= '0' && c <= '9';
        if (!letter && !digit && c != '-') return false;
    }
    return true;
}

std::vector<PyInt> ints(const std::string &text, int count) {
    std::vector<PyInt> out;
    for (const std::string &piece : splitKeep(text, ',')) {
        try {
            out.push_back(roundToPyInt(pythonFloat(piece)));
        } catch (const NotAFloat &) {
            out.push_back(pyZero());
        }
        if (static_cast<int>(out.size()) == count) return out;
    }
    return {};
}

std::string parseDevelopJson(const DevelopValue &value) { return dumpsValue(value); }

DevelopValue parseDevelop(const std::string &text) {
    DevelopValue spec = emptyObject();
    if (text.empty()) return spec;
    for (const std::string &part : splitKeep(text, '|')) {
        std::string rawName;
        std::string body;
        partition(part, '=', rawName, body);
        const std::string name = pyStrip(rawName);
        if (name.empty() || body.empty()) continue;
        if (name == "hsl") {
            DevelopValue rows = emptyObject();
            for (const std::string &piece : splitKeep(body, ';')) {
                std::string color;
                std::string nums;
                partition(piece, ':', color, nums);
                if (!colorKnown(color)) continue;
                const std::vector<PyInt> vals = ints(nums, 3);
                if (!vals.empty() && anyOf(vals)) put(rows, color, fromInts(vals));
            }
            if (!rows.object.empty()) put(spec, "hsl", std::move(rows));
        } else if (name == "grade") {
            DevelopValue wheels = emptyObject();
            PyInt blend = pyZero();
            blend.small = 50;
            PyInt balance = pyZero();
            for (const std::string &piece : splitKeep(body, ';')) {
                std::string key;
                std::string nums;
                partition(piece, ':', key, nums);
                if (key == "shadows" || key == "midtones" || key == "highlights" || key == "global") {
                    const std::vector<PyInt> vals = ints(nums, 3);
                    if (!vals.empty() && anyOf(vals)) put(wheels, key, fromInts(vals));
                } else if (key == "blend") {
                    const std::vector<PyInt> parsed = ints(nums, 1);
                    if (!parsed.empty()) blend = parsed[0];
                } else if (key == "balance") {
                    const std::vector<PyInt> parsed = ints(nums, 1);
                    if (!parsed.empty()) balance = parsed[0];
                }
            }
            if (!wheels.object.empty()) {
                DevelopValue packed = emptyObject();
                put(packed, "regions", std::move(wheels));
                put(packed, "blend", fromInt(blend));
                put(packed, "balance", fromInt(balance));
                put(spec, "wheels", std::move(packed));
            }
        } else if (name == "detail") {
            const std::vector<PyInt> vals = ints(body, 6);
            if (!vals.empty() && anyOf(vals)) put(spec, "detail", fromInts(vals));
        } else if (name == "cal") {
            const std::vector<PyInt> vals = ints(body, 7);
            if (!vals.empty() && anyOf(vals)) put(spec, "cal", fromInts(vals));
        } else if (name == "fx") {
            const std::vector<PyInt> vals = ints(body, 6);
            if (vals.size() == 6) put(spec, "fx", fromInts(vals));
        } else if (name == "lens") {
            const std::vector<PyInt> vals = ints(body, 2);
            if (!vals.empty() && anyOf(vals)) put(spec, "lens", fromInts(vals));
        } else if (name == "crop") {
            const std::vector<PyInt> vals = ints(body, 5);
            if (vals.size() == 5) {
                long long left = clampSmall(vals[0], 0, 1000);
                long long right = clampSmall(vals[2], 0, 1000);
                long long top = clampSmall(vals[1], 0, 1000);
                long long bottom = clampSmall(vals[3], 0, 1000);
                if (left > right) std::swap(left, right);
                if (top > bottom) std::swap(top, bottom);
                const long long angle = clampSmall(vals[4], -4500, 4500);
                const bool full = left == 0 && top == 0 && right == 1000 && bottom == 1000;
                if ((!full && right > left && bottom > top) || angle != 0)
                    put(spec, "crop", fromSmalls({left, top, right, bottom, angle}));
            }
        } else if (name == "look") {
            std::string key;
            std::string strength;
            partition(body, ':', key, strength);
            key = pyStrip(key);
            if (profileIdFullmatch(key)) {
                const std::vector<PyInt> parsed = ints(strength.empty() ? std::string("100") : strength, 1);
                const long long amount = parsed.empty() ? 100 : clampSmall(parsed[0], 0, 200);
                DevelopValue look;
                look.kind = DevelopValue::Kind::List;
                look.list.push_back(fromText(key));
                look.list.push_back(fromSmall(amount));
                put(spec, "look", std::move(look));
            }
        } else if (name == "mono") {
            const std::vector<PyInt> vals = ints(body, static_cast<int>(grayBands.size()));
            std::vector<long long> mixed;
            if (vals.empty()) {
                mixed.assign(grayBands.size(), 0);
            } else {
                mixed.reserve(vals.size());
                for (const PyInt &value : vals) mixed.push_back(clampSmall(value, -100, 100));
            }
            put(spec, "mono", fromSmalls(mixed));
        } else if (name == "para") {
            const std::vector<PyInt> vals = ints(body, 7);
            if (vals.size() == 7 && anyRange(vals, 0, 4)) put(spec, "para", fromInts(vals));
        } else if (name == "orient") {
            const std::vector<PyInt> vals = ints(body, 2);
            if (vals.size() == 2) {
                const PyInt quarters = roundToPyInt(pyAsFloat(vals[0]) / 90.0);
                // (round(v / 90) * 90) % 360. A value past int64 is a multiple of 4, so the product is 0 mod 360.
                const long long rotate = quarters.big ? 0 : pythonMod(quarters.small, 4) * 90;
                const long long flip = pyTruthy(vals[1]) ? 1 : 0;
                if (rotate != 0 || flip != 0) put(spec, "orient", fromSmalls({rotate, flip}));
            }
        } else if (name == "masks") {
            std::string head;
            std::string tail;
            partition(body, ';', head, tail);
            const std::vector<PyInt> share = ints(head, 1);
            std::vector<std::vector<PyInt>> rows;
            for (const std::string &piece : splitKeep(tail, ';')) {
                const bool region = piece.size() >= 2 && piece[0] == '3' && piece[1] == ',';
                std::vector<PyInt> vals = ints(piece, region ? 22 : 21);
                if (vals.empty()) vals = ints(piece, region ? 15 : 14);
                if (vals.empty()) {
                    const std::vector<PyInt> old = ints(piece, 9);
                    if (!old.empty()) {
                        vals.push_back(pyZero());
                        vals.insert(vals.end(), old.begin(), old.end());
                        for (int extra = 0; extra < 4; ++extra) vals.push_back(pyZero());
                    }
                }
                const int full = !vals.empty() && pyEqSmall(vals[0], 3) ? 22 : 21;
                if (!vals.empty() && vals.size() == static_cast<size_t>(full - 7)) {
                    for (int extra = 0; extra < 7; ++extra) vals.push_back(pyZero());
                }
                if (!vals.empty() && pyEqSmall(vals[0], 3) && vals.size() == 22 && anyRange(vals, 8, 22)) {
                    rows.push_back(std::move(vals));
                    continue;
                }
                if (vals.size() != 21 || !anyRange(vals, 7, 21)) continue;
                if ((pyEqSmall(vals[0], 0) || pyEqSmall(vals[0], 2)) && !(pyGt(vals[3], vals[1]) && pyGt(vals[4], vals[2])))
                    continue;
                if (pyEqSmall(vals[0], 1) && pyEq(vals[1], vals[3]) && pyEq(vals[2], vals[4])) continue;
                rows.push_back(std::move(vals));
            }
            if (!rows.empty() && !share.empty() && pyGt(share[0], pyZero())) {
                if (rows.size() > 8) rows.resize(8);
                DevelopValue masks = emptyObject();
                put(masks, "amount", fromSmall(clampSmall(share[0], 0, 200)));
                DevelopValue rowList;
                rowList.kind = DevelopValue::Kind::List;
                for (const std::vector<PyInt> &row : rows) rowList.list.push_back(fromInts(row));
                put(masks, "rows", std::move(rowList));
                put(spec, "masks", std::move(masks));
            }
        } else if (name == "nr") {
            const std::vector<PyInt> vals = ints(body, 4);
            const bool defaults = vals.size() == 4 && pyEqSmall(vals[0], 50) && pyEqSmall(vals[1], 0) && pyEqSmall(vals[2], 50) &&
                                  pyEqSmall(vals[3], 50);
            if (vals.size() == 4 && !defaults) {
                std::vector<long long> clamped;
                for (const PyInt &value : vals) clamped.push_back(clampSmall(value, 0, 100));
                put(spec, "nr", fromSmalls(clamped));
            }
        } else if (name == "lensfx") {
            const std::vector<PyInt> vals = ints(body, 4);
            if (vals.size() == 4 && (pyTruthy(vals[0]) || pyTruthy(vals[2]) || pyTruthy(vals[3]))) {
                put(spec, "lensfx", fromSmalls({clampSmall(vals[0], -100, 100), clampSmall(vals[1], 0, 100),
                                                clampSmall(vals[2], 0, 20), clampSmall(vals[3], 0, 20)}));
            }
        } else if (name == "persp") {
            const std::vector<PyInt> vals = ints(body, 7);
            if (vals.size() == 7 && (anyRange(vals, 0, 4) || !pyEqSmall(vals[4], 100) || pyTruthy(vals[5]) || pyTruthy(vals[6]))) {
                put(spec, "persp",
                    fromSmalls({clampSmall(vals[0], -100, 100), clampSmall(vals[1], -100, 100), clampSmall(vals[2], -100, 100),
                                clampSmall(vals[3], -100, 100), clampSmall(vals[4], 50, 150), clampSmall(vals[5], -100, 100),
                                clampSmall(vals[6], -100, 100)}));
            }
        } else if (name == "uncut") {
            put(spec, "uncut", fromBool(true));
        } else if (name == "base") {
            const std::string id = pyStrip(body);
            if (profileIdFullmatch(id)) put(spec, "base", fromText(id));
        }
    }
    if (!spec.contains("crop")) eraseKey(spec, "uncut");
    return spec;
}

}  // namespace fpk::edit
