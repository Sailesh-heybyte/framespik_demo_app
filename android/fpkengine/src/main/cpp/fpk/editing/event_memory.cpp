#if __has_include("pyjson.h")
#include "pyjson.h"
#endif
#include "event_memory.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <mutex>
#include <system_error>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include "json_dump.h"
#include "raw_file.h"

namespace fpk::edit {

namespace {

constexpr double kPeerSeconds = 300.0;
constexpr double kPeerCast = 0.2;
constexpr double kSceneSeconds = 120.0;
constexpr double kSceneCast = 0.4;
const char *kCaution[] = {"stage", "mixed", "night", "warm", "daylight"};
const char *kFinish[] = {"exposure", "contrast", "blacks", "whites", "vibrance"};

bool isObject(const fpk::editjson::Json &row) { return row.type == fpk::editjson::Json::Type::Object; }

std::string stemOf(const std::string &name) {
    const auto slash = name.find_last_of("/\\");
    std::string file = slash == std::string::npos ? name : name.substr(slash + 1);
    const auto dot = file.find_last_of('.');
    if (dot != std::string::npos) file.resize(dot);
    for (char &c : file) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return file;
}

bool sameFrame(const std::string &name, const std::string &other) { return stemOf(name) == stemOf(other); }

bool currentRow(const std::string &name, const fpk::editjson::Json &row) {
    if (!isObject(row)) return false;
    if (!fpk::img::isRawPath(name)) return true;
    return row.str("start") == "camera";
}

const fpk::editjson::Json *field(const fpk::editjson::Json &row, const char *key) { return row.find(key); }

bool hasNumber(const fpk::editjson::Json &row, const char *key) {
    const auto *node = field(row, key);
    return node && node->type == fpk::editjson::Json::Type::Number && std::isfinite(node->n);
}

double medianOf(std::vector<double> values) {
    std::sort(values.begin(), values.end());
    const size_t n = values.size();
    if (n % 2 == 1) return values[n / 2];
    return (values[n / 2 - 1] + values[n / 2]) / 2.0;
}

fpk::editjson::Json num(double value) {
    fpk::editjson::Json node;
    node.type = fpk::editjson::Json::Type::Number;
    node.n = value;
    return node;
}

}  // namespace

fpk::editjson::Json eventLoad(const fpk::editjson::Json &store) {
    fpk::editjson::Json kept;
    kept.type = fpk::editjson::Json::Type::Object;
    if (!isObject(store)) return kept;
    for (const auto &item : store.o) {
        if (item.first.rfind('_', 0) == 0 || currentRow(item.first, item.second)) kept.o.push_back(item);
    }
    return kept;
}

fpk::editjson::Json eventPeers(const fpk::editjson::Json &store, const std::string &name, const std::string &light,
                               const fpk::editjson::Json *stamp, const fpk::editjson::Json *cast) {
    fpk::editjson::Json found;
    found.type = fpk::editjson::Json::Type::Array;
    if (!isObject(store)) return found;
    const bool stampNone = !stamp || stamp->type != fpk::editjson::Json::Type::Number;
    const bool castNone = !cast || cast->type != fpk::editjson::Json::Type::Array || cast->a.size() < 2;
    for (const auto &item : store.o) {
        if (sameFrame(item.first, name) || !isObject(item.second)) continue;
        const std::string rowLight = item.second.str("sceneLight").empty() ? item.second.str("light") : item.second.str("sceneLight");
        if (rowLight != light) continue;
        const auto *otherStamp = field(item.second, "t");
        const bool otherNone = !otherStamp || otherStamp->type != fpk::editjson::Json::Type::Number;
        if (stampNone != otherNone) continue;
        if (!stampNone && !otherNone) {
            if (std::fabs(otherStamp->n - stamp->n) > kPeerSeconds) continue;
        } else if (castNone || !field(item.second, "cast") || field(item.second, "cast")->type != fpk::editjson::Json::Type::Array) {
            continue;
        }
        fpk::editjson::Json row = item.second;
        const auto *rowCast = field(item.second, "cast");
        if (!castNone && rowCast && rowCast->type == fpk::editjson::Json::Type::Array && rowCast->a.size() >= 2 &&
            rowCast->a[0].type == fpk::editjson::Json::Type::Number && rowCast->a[1].type == fpk::editjson::Json::Type::Number &&
            cast->a[0].type == fpk::editjson::Json::Type::Number && cast->a[1].type == fpk::editjson::Json::Type::Number) {
            fpk::editjson::Json flag;
            flag.type = fpk::editjson::Json::Type::Bool;
            flag.b = std::fabs(rowCast->a[0].n - cast->a[0].n) <= kPeerCast && std::fabs(rowCast->a[1].n - cast->a[1].n) <= kPeerCast;
            bool replaced = false;
            for (auto &pair : row.o) {
                if (pair.first == "sameCast") {
                    pair.second = flag;
                    replaced = true;
                    break;
                }
            }
            if (!replaced) row.o.emplace_back("sameCast", flag);
        }
        found.a.push_back(std::move(row));
    }
    return found;
}

std::string eventSceneLight(const fpk::editjson::Json &store, const std::string &name, const std::string &light,
                            const fpk::editjson::Json *stamp, const fpk::editjson::Json *cast) {
    if (!stamp || stamp->type != fpk::editjson::Json::Type::Number || !cast || cast->type != fpk::editjson::Json::Type::Array ||
        cast->a.size() < 2)
        return light;
    std::vector<std::string> seen = {light};
    if (isObject(store)) {
        for (const auto &item : store.o) {
            if (sameFrame(item.first, name) || !isObject(item.second) || !hasNumber(item.second, "t")) continue;
            const auto *rowCast = field(item.second, "cast");
            if (!rowCast || rowCast->type != fpk::editjson::Json::Type::Array || rowCast->a.size() < 2) continue;
            if (std::fabs(field(item.second, "t")->n - stamp->n) > kSceneSeconds) continue;
            if (std::fabs(rowCast->a[0].n - cast->a[0].n) > kSceneCast || std::fabs(rowCast->a[1].n - cast->a[1].n) > kSceneCast) continue;
            std::string kind = item.second.str("sceneLight");
            if (kind.empty()) kind = item.second.str("light");
            if (kind.empty()) kind = light;
            seen.push_back(kind);
        }
    }
    for (const char *kind : kCaution) {
        if (std::find(seen.begin(), seen.end(), kind) != seen.end()) return kind;
    }
    return light;
}

fpk::editjson::Json eventBalanceAnchor(const fpk::editjson::Json &rows) {
    fpk::editjson::Json out;
    out.type = fpk::editjson::Json::Type::Null;
    if (rows.type != fpk::editjson::Json::Type::Array) return out;
    std::vector<double> warmth;
    std::vector<double> tint;
    for (const auto &row : rows.a) {
        const auto *same = field(row, "sameCast");
        if (!same || same->type != fpk::editjson::Json::Type::Bool || !same->b || !hasNumber(row, "warmth")) continue;
        warmth.push_back(field(row, "warmth")->n);
        tint.push_back(hasNumber(row, "tint") ? field(row, "tint")->n : 0.0);
    }
    if (warmth.size() < 2) return out;
    out.type = fpk::editjson::Json::Type::Array;
    out.a = {num(medianOf(warmth)), num(medianOf(tint))};
    return out;
}

fpk::editjson::Json eventSkinAnchor(const fpk::editjson::Json &rows) {
    fpk::editjson::Json out;
    out.type = fpk::editjson::Json::Type::Null;
    if (rows.type != fpk::editjson::Json::Type::Array) return out;
    std::vector<double> chroma;
    std::vector<double> hue;
    for (const auto &row : rows.a) {
        const auto *skin = field(row, "skin");
        if (!skin || skin->type != fpk::editjson::Json::Type::Array || skin->a.size() != 3) continue;
        if (skin->a[1].type != fpk::editjson::Json::Type::Number || skin->a[2].type != fpk::editjson::Json::Type::Number) continue;
        chroma.push_back(skin->a[1].n);
        hue.push_back(skin->a[2].n);
    }
    if (hue.size() < 2) return out;
    out.type = fpk::editjson::Json::Type::Array;
    out.a = {num(medianOf(hue)), num(medianOf(chroma))};
    return out;
}

fpk::editjson::Json eventFinishAnchor(const fpk::editjson::Json &rows) {
    fpk::editjson::Json out;
    out.type = fpk::editjson::Json::Type::Null;
    if (rows.type != fpk::editjson::Json::Type::Array) return out;
    std::vector<const fpk::editjson::Json *> finishes;
    for (const auto &row : rows.a) {
        const auto *finish = field(row, "finish");
        if (finish && finish->type == fpk::editjson::Json::Type::Object) finishes.push_back(finish);
    }
    if (finishes.size() < 2) return out;
    out.type = fpk::editjson::Json::Type::Object;
    for (const char *key : kFinish) {
        std::vector<double> values;
        for (const auto *finish : finishes) values.push_back(finish->number(key, 0));
        out.o.emplace_back(key, num(medianOf(values)));
    }
    return out;
}

void eventMemoryLoad(const std::string &eventDir) {
    std::ifstream in(eventDir + "/auto-event.json", std::ios::binary);
    if (!in) return;
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    try {
        eventLoad(fpk::editjson::parseJson(text));
    } catch (const std::exception &) {
    }
}

namespace {

// event_memory.py:27, 33, 35. record() only. The peer constants stay above.
constexpr const char *kFileName = "auto-event.json";
constexpr const char *kStart = "camera";
constexpr std::size_t kMaxRows = 6000;

struct JsonError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// Strict UTF-8, the same rejects as Python's utf-8 decoder (overlongs, surrogates).
bool utf8Ok(const std::string &text) {
    const auto *p = reinterpret_cast<const unsigned char *>(text.data());
    const auto *end = p + text.size();
    while (p < end) {
        const unsigned char c = *p++;
        if (c < 0x80) continue;
        int need = 0;
        std::uint32_t cp = 0;
        if ((c & 0xE0) == 0xC0) {
            if (c < 0xC2) return false;
            need = 1;
            cp = c & 0x1Fu;
        } else if ((c & 0xF0) == 0xE0) {
            need = 2;
            cp = c & 0x0Fu;
        } else if ((c & 0xF8) == 0xF0 && c <= 0xF4) {
            need = 3;
            cp = c & 0x07u;
        } else {
            return false;
        }
        if (end - p < need) return false;
        for (int k = 0; k < need; ++k) {
            if ((p[k] & 0xC0u) != 0x80u) return false;
            cp = (cp << 6) | (p[k] & 0x3Fu);
        }
        p += need;
        if (need == 1 && cp < 0x80) return false;
        if (need == 2 && (cp < 0x800 || (cp >= 0xD800 && cp <= 0xDFFF))) return false;
        if (need == 3 && (cp < 0x10000 || cp > 0x10FFFF)) return false;
    }
    return true;
}

void appendCode(std::string &out, std::uint32_t cp) {
    if (cp < 0x80) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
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

int hexValue(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// json.loads into PyJson. Integers stay decimal text. Floats are IEEE doubles,
// with the sign of zero kept. Object key order is the first occurrence.
class LoadsParser {
public:
    explicit LoadsParser(const std::string &text) : text_(text) {}

    PyJson parse() {
        PyJson value = parseValue(0);
        skip();
        if (i_ != text_.size()) fail("trailing data");
        return value;
    }

private:
    const std::string &text_;
    std::size_t i_ = 0;

    [[noreturn]] void fail(const char *why) const { throw JsonError(std::string("json: ") + why); }

    void skip() {
        while (i_ < text_.size()) {
            const char c = text_[i_];
            if (c != ' ' && c != '\t' && c != '\n' && c != '\r') break;
            ++i_;
        }
    }

    bool match(const char *lit) {
        const std::size_t n = std::strlen(lit);
        if (i_ + n > text_.size() || text_.compare(i_, n, lit) != 0) return false;
        i_ += n;
        return true;
    }

    std::uint32_t readHex4() {
        std::uint32_t cp = 0;
        for (int k = 0; k < 4; ++k) {
            if (i_ >= text_.size()) fail("unicode");
            const int h = hexValue(text_[i_++]);
            if (h < 0) fail("unicode");
            cp = (cp << 4) | static_cast<std::uint32_t>(h);
        }
        return cp;
    }

    PyJson parseValue(int depth) {
        if (depth > 1000) fail("too deep");
        skip();
        if (i_ >= text_.size()) fail("truncated");
        const char c = text_[i_];
        if (c == '{') return parseObject(depth);
        if (c == '[') return parseArray(depth);
        if (c == '"') return parseString();
        if (match("true")) return PyJson::jsonBool(true);
        if (match("false")) return PyJson::jsonBool(false);
        if (match("null")) return PyJson::jsonNull();
        if (match("NaN")) return PyJson::jsonFloat(std::numeric_limits<double>::quiet_NaN());
        if (match("Infinity")) return PyJson::jsonFloat(std::numeric_limits<double>::infinity());
        if (match("-Infinity")) return PyJson::jsonFloat(-std::numeric_limits<double>::infinity());
        if (c == '-' || (c >= '0' && c <= '9')) return parseNumber();
        fail("value");
    }

    PyJson parseNumber() {
        const std::size_t start = i_;
        if (i_ < text_.size() && text_[i_] == '-') ++i_;
        if (i_ >= text_.size() || text_[i_] < '0' || text_[i_] > '9') fail("number");
        if (text_[i_] == '0') {
            ++i_;
        } else {
            while (i_ < text_.size() && text_[i_] >= '0' && text_[i_] <= '9') ++i_;
        }
        if (i_ < text_.size() && text_[i_] >= '0' && text_[i_] <= '9') fail("number");
        bool isFloat = false;
        if (i_ < text_.size() && text_[i_] == '.') {
            isFloat = true;
            ++i_;
            if (i_ >= text_.size() || text_[i_] < '0' || text_[i_] > '9') fail("number");
            while (i_ < text_.size() && text_[i_] >= '0' && text_[i_] <= '9') ++i_;
        }
        if (i_ < text_.size() && (text_[i_] == 'e' || text_[i_] == 'E')) {
            isFloat = true;
            ++i_;
            if (i_ < text_.size() && (text_[i_] == '+' || text_[i_] == '-')) ++i_;
            if (i_ >= text_.size() || text_[i_] < '0' || text_[i_] > '9') fail("number");
            while (i_ < text_.size() && text_[i_] >= '0' && text_[i_] <= '9') ++i_;
        }
        std::string token = text_.substr(start, i_ - start);
        if (!isFloat) {
            if (token == "-0") token = "0";
            return PyJson::jsonInt(std::move(token));
        }
        return PyJson::jsonFloat(parseFloat(token));
    }

    static double parseFloat(const std::string &token) {
        double value = 0;
        const char *begin = token.data();
        const char *end = begin + token.size();
        const auto parsed = std::from_chars(begin, end, value);
        if (parsed.ec == std::errc::result_out_of_range) {
            const bool neg = !token.empty() && token[0] == '-';
            const auto exp = token.find_first_of("eE");
            const bool underflow = exp != std::string::npos && exp + 1 < token.size() && token[exp + 1] == '-';
            value = std::copysign(underflow ? 0.0 : std::numeric_limits<double>::infinity(), neg ? -1.0 : 1.0);
        } else if (parsed.ec != std::errc() || parsed.ptr != end) {
            throw JsonError("json: number");
        } else if (!token.empty() && token[0] == '-' && value == 0.0) {
            value = std::copysign(0.0, -1.0);
        }
        return value;
    }

    PyJson parseString() {
        if (i_ >= text_.size() || text_[i_] != '"') fail("string");
        ++i_;
        std::string out;
        while (i_ < text_.size()) {
            const unsigned char c = static_cast<unsigned char>(text_[i_++]);
            if (c == '"') return PyJson::jsonString(std::move(out));
            if (c == '\\') {
                if (i_ >= text_.size()) fail("escape");
                const char e = text_[i_++];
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
                        std::uint32_t cp = readHex4();
                        if (cp >= 0xD800 && cp <= 0xDBFF && i_ + 1 < text_.size() && text_[i_] == '\\' &&
                            text_[i_ + 1] == 'u') {
                            const std::size_t save = i_;
                            i_ += 2;
                            std::uint32_t low = 0;
                            for (int k = 0; k < 4; ++k) {
                                if (i_ >= text_.size()) fail("unicode");
                                const int h = hexValue(text_[i_++]);
                                if (h < 0) fail("unicode");
                                low = (low << 4) | static_cast<std::uint32_t>(h);
                            }
                            if (low >= 0xDC00 && low <= 0xDFFF)
                                cp = 0x10000u + ((cp - 0xD800u) << 10) + (low - 0xDC00u);
                            else
                                i_ = save;
                        }
                        appendCode(out, cp);
                        break;
                    }
                    default:
                        fail("escape");
                }
                continue;
            }
            if (c < 0x20) fail("control");
            out.push_back(static_cast<char>(c));
        }
        fail("string");
    }

    static void put(PyJson &obj, const std::string &key, PyJson value) {
        for (auto &item : obj.o) {
            if (item.first == key) {
                item.second = std::move(value);
                return;
            }
        }
        obj.o.emplace_back(key, std::move(value));
    }

    PyJson parseObject(int depth) {
        ++i_;
        PyJson obj = PyJson::jsonObject();
        skip();
        if (i_ < text_.size() && text_[i_] == '}') {
            ++i_;
            return obj;
        }
        while (true) {
            skip();
            PyJson key = parseString();
            skip();
            if (i_ >= text_.size() || text_[i_] != ':') fail("colon");
            ++i_;
            put(obj, key.s, parseValue(depth + 1));
            skip();
            if (i_ >= text_.size()) fail("object");
            if (text_[i_] == ',') {
                ++i_;
                continue;
            }
            if (text_[i_] == '}') {
                ++i_;
                return obj;
            }
            fail("object");
        }
    }

    PyJson parseArray(int depth) {
        ++i_;
        PyJson arr = PyJson::jsonArray();
        skip();
        if (i_ < text_.size() && text_[i_] == ']') {
            ++i_;
            return arr;
        }
        while (true) {
            arr.a.push_back(parseValue(depth + 1));
            skip();
            if (i_ >= text_.size()) fail("array");
            if (text_[i_] == ',') {
                ++i_;
                continue;
            }
            if (text_[i_] == ']') {
                ++i_;
                return arr;
            }
            fail("array");
        }
    }
};

// event_memory.py:43. A raw row stays only when it was measured on the camera start.
bool isCurrent(const std::string &name, const PyJson &row) {
    if (row.kind != PyJson::Kind::Object) return false;
    if (!fpk::img::isRawPath(name)) return true;
    for (const auto &item : row.o) {
        if (item.first == "start") return item.second.kind == PyJson::Kind::String && item.second.s == kStart;
    }
    return false;
}

bool underscoreKey(const std::string &name) { return !name.empty() && static_cast<unsigned char>(name[0]) == '_'; }

// event_memory.py load: name.startswith('_') or _current(name, row).
// json.loads keys are str, so a string key is that text (dumps would add quotes).
// A float key is pyFloatText; any other key is json.dumps of the value.
std::string loadName(const PyJson &key) {
    if (key.kind == PyJson::Kind::String) return key.s;
    if (key.kind == PyJson::Kind::Float) return pyFloatText(key.f);
    return dumps(key);
}

PyJson keepRows(PyJson store) {
    PyJson kept = PyJson::jsonObject();
    for (auto &item : store.o) {
        const std::string name = loadName(item.first);
        if (underscoreKey(name) || isCurrent(name, item.second)) kept.o.push_back(std::move(item));
    }
    return kept;
}

std::mutex &memoryLock() {
    static std::mutex lock;
    return lock;
}

// json.dumps(store). Agent 44 supplies the bytes; a local writer would drift from repr(float).
std::string dumpStore(const PyJson &store) {
#if defined(FPK_HAS_PY_DUMPS)
    return dumps(store);
#else
    (void)store;
    throw std::runtime_error(
        "NOT-PORTED: json.dumps (default separators, key order, ints vs floats, repr(float)) "
        "is fpk/editing/pyjson.h (agent 44). Set FPK_HAS_PY_DUMPS and define dumps(const PyJson &).");
#endif
}

void writeBytes(const std::filesystem::path &path, const std::string &text) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) throw std::filesystem::filesystem_error("write", path, std::make_error_code(std::errc::io_error));
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    out.close();
    if (!out) throw std::filesystem::filesystem_error("write", path, std::make_error_code(std::errc::io_error));
}

// dict assignment: replace the value in place, or append the key.
void putKey(PyJson &obj, const std::string &key, PyJson value) {
    for (auto &item : obj.o) {
        if (item.first == key) {
            item.second = std::move(value);
            return;
        }
    }
    obj.o.emplace_back(key, std::move(value));
}

// os.replace: overwrite the destination. POSIX rename does. Windows needs MoveFileEx.
void osReplace(const std::filesystem::path &from, const std::filesystem::path &to) {
#if defined(_WIN32)
    const std::wstring src = from.wstring();
    const std::wstring dst = to.wstring();
    if (MoveFileExW(src.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING) == 0) {
        throw std::filesystem::filesystem_error("os.replace", from, to,
                                                std::error_code(static_cast<int>(GetLastError()), std::system_category()));
    }
#else
    std::filesystem::rename(from, to);
#endif
}

}  // namespace

PyJson loads(const std::string &text) { return LoadsParser(text).parse(); }

PyJson load(const std::optional<std::string> &folder) {
    PyJson empty = PyJson::jsonObject();
    if (!folder) return empty;
    try {
        const std::filesystem::path file = std::filesystem::path(*folder) / kFileName;
        std::ifstream in(file, std::ios::binary);
        if (!in) return empty;
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (!utf8Ok(text)) return empty;
        PyJson parsed = loads(text);
        if (parsed.kind != PyJson::Kind::Object) return empty;
        return keepRows(std::move(parsed));
    } catch (const JsonError &) {
        return empty;
    } catch (const std::filesystem::filesystem_error &) {
        return empty;
    }
}

void record(const std::optional<std::string> &folder, const std::string &name, const PyJson &row) {
    // event_memory.py:67-81. None or "" writes nothing, and does not take the lock.
    if (!folder || name.empty()) return;
    std::lock_guard<std::mutex> guard(memoryLock());
    PyJson store = load(folder);
    // dict(row, start=START) raises when row is not a mapping. That is not OSError.
    if (row.kind != PyJson::Kind::Object) throw std::runtime_error("record: row is not a dict");
    PyJson stamped = row;
    putKey(stamped, "start", PyJson::jsonString(kStart));
    putKey(store, name, std::move(stamped));
    if (store.o.size() > kMaxRows) {
        const std::size_t drop = store.o.size() - kMaxRows;
        store.o.erase(store.o.begin(), store.o.begin() + static_cast<std::ptrdiff_t>(drop));
    }
    // mkdir, then json.dumps, then the temp file, then os.replace. Only OSError is swallowed.
    // dumps is evaluated after mkdir and is not an OSError, so a throw from it propagates.
    try {
        const std::filesystem::path dir(*folder);
        std::filesystem::create_directories(dir);
        const std::filesystem::path dest = dir / kFileName;
        std::filesystem::path temp = dest;
        temp.replace_extension(".tmp");
        const std::string text = dumpStore(store);
        writeBytes(temp, text);
        osReplace(temp, dest);
    } catch (const std::filesystem::filesystem_error &) {
    }
}

}  // namespace fpk::edit
