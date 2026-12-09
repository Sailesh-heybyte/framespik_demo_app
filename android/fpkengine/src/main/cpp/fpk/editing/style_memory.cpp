#include "style_memory.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <system_error>
#include <unordered_map>
#include <utility>
#include <vector>

#include "npy.h"
#include "pending/pyjson_api.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <sys/stat.h>
#endif

namespace fpk::edit {

namespace {

struct Limit {
    const char *name;
    double limit;
};

const Limit kLimits[] = {
    {"exposure", 15}, {"warmth", 15}, {"tint", 10}, {"contrast", 20}, {"highlights", 30}, {"shadows", 30},
    {"whites", 20},   {"blacks", 20}, {"vibrance", 20}, {"saturation", 15}, {"clarity", 15}, {"texture", 15},
    {"dehaze", 10},
};
const char *kColour[] = {"warmth", "tint", "vibrance", "saturation"};
const std::pair<const char *, double> kFeatures[] = {
    {"key", 1}, {"warm", 0.4}, {"chroma", 8}, {"spread", 0.2}, {"people", 1}, {"skinLight", 15},
};

bool colourKey(const std::string &name) {
    for (const char *key : kColour)
        if (name == key) return true;
    return false;
}

double featureOf(const fpk::editjson::Json &row, const char *name) {
    const auto *node = row.find(name);
    if (!node || node->type != fpk::editjson::Json::Type::Number || !std::isfinite(node->n)) return 0;
    return node->n;
}

double distanceOf(const fpk::editjson::Json &a, const fpk::editjson::Json &b) {
    double total = 0;
    for (const auto &feature : kFeatures) {
        const double gap = (featureOf(a, feature.first) - featureOf(b, feature.first)) / feature.second;
        total += gap * gap;
    }
    return std::sqrt(total);
}

fpk::editjson::Json num(double value) {
    fpk::editjson::Json node;
    node.type = fpk::editjson::Json::Type::Number;
    node.n = value;
    return node;
}

}  // namespace

fpk::editjson::Json styleResidual(const fpk::editjson::Json &edit, const fpk::editjson::Json &base, bool skipBalance) {
    fpk::editjson::Json out;
    out.type = fpk::editjson::Json::Type::Object;
    for (const Limit &item : kLimits) {
        if (skipBalance && (std::string(item.name) == "warmth" || std::string(item.name) == "tint")) continue;
        const double gap = featureOf(edit, item.name) - featureOf(base, item.name);
        const double held = std::max(-item.limit * 2, std::min(item.limit * 2, gap));
        out.o.emplace_back(item.name, num(fpk::npy::pyRound(held, 2)));
    }
    return out;
}

fpk::editjson::Json styleSuggest(const fpk::editjson::Json &store, const fpk::editjson::Json &features, const std::string &light,
                                 const std::string &skipId) {
    fpk::editjson::Json result;
    result.type = fpk::editjson::Json::Type::Object;
    fpk::editjson::Json moves;
    moves.type = fpk::editjson::Json::Type::Object;
    const fpk::editjson::Json *rows = store.find("rows");
    if (!rows || rows->type != fpk::editjson::Json::Type::Object || rows->o.empty()) {
        result.o = {{"moves", moves}, {"evidence", num(0)}};
        return result;
    }
    struct Weighted {
        double weight;
        const fpk::editjson::Json *gaps;
    };
    std::vector<Weighted> weights;
    for (const auto &item : rows->o) {
        if (item.first == skipId || item.second.type != fpk::editjson::Json::Type::Object) continue;
        const std::string source = item.second.str("src");
        if (source == "xmp-empty" || source == "xmp-failed") continue;
        const auto *feat = item.second.find("f");
        static const fpk::editjson::Json kEmpty = [] {
            fpk::editjson::Json empty;
            empty.type = fpk::editjson::Json::Type::Object;
            return empty;
        }();
        const double dist = distanceOf(features, feat && feat->type == fpk::editjson::Json::Type::Object ? *feat : kEmpty);
        double weight = std::exp(-0.5 * dist * dist);
        if (item.second.str("light") != light) weight *= 0.15;
        if (weight > 0.01) {
            const auto *gaps = item.second.find("r");
            weights.push_back({weight, gaps && gaps->type == fpk::editjson::Json::Type::Object ? gaps : &kEmpty});
        }
    }
    double evidence = 0;
    for (const auto &row : weights) evidence += row.weight;
    if (evidence < 1.5) {
        result.o = {{"moves", moves}, {"evidence", num(evidence)}};
        return result;
    }
    const double trust = evidence / (evidence + 4.0);
    for (const Limit &item : kLimits) {
        if (light == "stage" && colourKey(item.name)) continue;
        double weighted = 0;
        double sum = 0;
        for (const auto &row : weights) {
            const auto *gap = row.gaps->find(item.name);
            if (!gap || gap->type != fpk::editjson::Json::Type::Number) continue;
            weighted += row.weight * gap->n;
            sum += row.weight;
        }
        if (!sum) continue;
        const double move = std::max(-item.limit, std::min(item.limit, (weighted / sum) * trust));
        if (std::fabs(move) >= 1.0) moves.o.emplace_back(item.name, num(static_cast<double>(fpk::npy::pyRoundInt(move))));
    }
    result.o = {{"moves", moves}, {"evidence", num(evidence)}};
    return result;
}

namespace {

constexpr int kMaxRows = 4000;
const char *kFileName = "edit-style.json";
const char *kMarkers[] = {"xmp-empty", "xmp-failed"};

struct IoError : std::runtime_error {
    IoError() : std::runtime_error("edit style io") {}
};

struct Stamp {
    bool ok = false;
    double mtime = 0;
};

struct CacheEntry {
    double mtime = 0;
    fpk::editjson::Json store;
};

std::mutex &styleMutex() {
    static std::mutex mu;
    return mu;
}

std::unordered_map<std::string, CacheEntry> &styleCache() {
    static std::unordered_map<std::string, CacheEntry> cache;
    return cache;
}

fpk::editjson::Json emptyObject() {
    fpk::editjson::Json out;
    out.type = fpk::editjson::Json::Type::Object;
    return out;
}

fpk::editjson::Json intJson(long long value) {
    fpk::editjson::Json out;
    out.type = fpk::editjson::Json::Type::Number;
    out.n = static_cast<double>(value);
    out.s = std::to_string(value);
    return out;
}

bool isFalsy(const fpk::editjson::Json &value) {
    using Type = fpk::editjson::Json::Type;
    switch (value.type) {
    case Type::Null:
        return true;
    case Type::Bool:
        return !value.b;
    case Type::Number:
        return value.n == 0.0;
    case Type::String:
        return value.s.empty();
    case Type::Array:
        return value.a.empty();
    case Type::Object:
        return value.o.empty();
    }
    return true;
}

bool markerSource(const fpk::editjson::Json &row) {
    const auto *src = row.find("src");
    if (!src || src->type != fpk::editjson::Json::Type::String) return false;
    for (const char *marker : kMarkers)
        if (src->s == marker) return true;
    return false;
}

// Python str(path): drop '.' segments, keep '..', native separator. The cache key is this
// string. Opening the file still uses the path the caller passed; the OS resolves '.'.
std::string pythonStrPath(const std::filesystem::path &path) {
    const std::string generic = path.generic_string();
    std::string prefix;
    std::string rest = generic;
#ifdef _WIN32
    const unsigned char drive = rest.empty() ? 0 : static_cast<unsigned char>(rest[0]);
    if (rest.size() >= 2 && ((drive >= 'A' && drive <= 'Z') || (drive >= 'a' && drive <= 'z')) && rest[1] == ':') {
        prefix = rest.substr(0, 2);
        rest = rest.substr(2);
    }
    const char sep = '\\';
#else
    const char sep = '/';
#endif
    const bool absolute = !rest.empty() && rest[0] == '/';
    std::vector<std::string> parts;
    std::string cur;
    for (size_t i = 0; i <= rest.size(); ++i) {
        if (i == rest.size() || rest[i] == '/') {
            if (!cur.empty() && cur != ".") parts.push_back(cur);
            cur.clear();
        } else {
            cur.push_back(rest[i]);
        }
    }
    std::string out = prefix;
    if (absolute) out.push_back(sep);
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) out.push_back(sep);
        out += parts[i];
    }
    return out;
}

std::filesystem::path styleFile(const std::filesystem::path &root) { return root / kFileName; }

Stamp pyMtime(const std::filesystem::path &path) {
    Stamp st;
#ifdef _WIN32
    WIN32_FILE_ATTRIBUTE_DATA data;
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) return st;
    const unsigned long long ticks = (static_cast<unsigned long long>(data.ftLastWriteTime.dwHighDateTime) << 32) |
                                     data.ftLastWriteTime.dwLowDateTime;
    constexpr unsigned long long kEpoch = 116444736000000000ULL;
    if (ticks < kEpoch) return st;
    const unsigned long long unix100 = ticks - kEpoch;
    const auto sec = static_cast<long long>(unix100 / 10000000ULL);
    const auto nsec = static_cast<long long>((unix100 % 10000000ULL) * 100ULL);
    st.mtime = static_cast<double>(sec) + static_cast<double>(nsec) * 1e-9;
    st.ok = true;
#else
    struct stat buf;
    if (::stat(path.c_str(), &buf) != 0) return st;
#if defined(__APPLE__)
    const auto sec = buf.st_mtimespec.tv_sec;
    const auto nsec = buf.st_mtimespec.tv_nsec;
#else
    const auto sec = buf.st_mtim.tv_sec;
    const auto nsec = buf.st_mtim.tv_nsec;
#endif
    st.mtime = static_cast<double>(sec) + static_cast<double>(nsec) * 1e-9;
    st.ok = true;
#endif
    return st;
}

bool utf8Ok(const std::string &text) {
    const auto *s = reinterpret_cast<const unsigned char *>(text.data());
    const size_t n = text.size();
    size_t i = 0;
    while (i < n) {
        const unsigned char c = s[i];
        if (c <= 0x7F) {
            ++i;
            continue;
        }
        int need = 0;
        unsigned int cp = 0;
        if ((c & 0xE0) == 0xC0) {
            if (c < 0xC2) return false;
            need = 2;
            cp = c & 0x1F;
        } else if ((c & 0xF0) == 0xE0) {
            need = 3;
            cp = c & 0x0F;
        } else if ((c & 0xF8) == 0xF0) {
            if (c > 0xF4) return false;
            need = 4;
            cp = c & 0x07;
        } else {
            return false;
        }
        if (i + static_cast<size_t>(need) > n) return false;
        for (int k = 1; k < need; ++k) {
            if ((s[i + static_cast<size_t>(k)] & 0xC0) != 0x80) return false;
            cp = (cp << 6) | (s[i + static_cast<size_t>(k)] & 0x3F);
        }
        if (need == 3) {
            if (c == 0xE0 && s[i + 1] < 0xA0) return false;
            if (cp >= 0xD800 && cp <= 0xDFFF) return false;
        }
        if (need == 4 && c == 0xF0 && s[i + 1] < 0x90) return false;
        if (cp > 0x10FFFF) return false;
        i += static_cast<size_t>(need);
    }
    return true;
}

std::string universalNewlines(std::string text) {
    std::string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\r') {
            out.push_back('\n');
            if (i + 1 < text.size() && text[i + 1] == '\n') ++i;
        } else {
            out.push_back(text[i]);
        }
    }
    return out;
}

bool readPythonText(const std::filesystem::path &path, std::string &text) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (!in && !in.eof()) return false;
    if (!utf8Ok(bytes)) return false;
    text = universalNewlines(std::move(bytes));
    return true;
}

std::string windowsWriteText(std::string text) {
#ifdef _WIN32
    std::string out;
    out.reserve(text.size());
    for (char c : text) {
        if (c == '\n') out += "\r\n";
        else out.push_back(c);
    }
    return out;
#else
    return text;
#endif
}

bool writeAll(const std::filesystem::path &path, const std::string &text) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    return static_cast<bool>(out);
}

bool replaceFile(const std::filesystem::path &from, const std::filesystem::path &to) {
#ifdef _WIN32
    return MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
#else
    std::error_code ec;
    std::filesystem::rename(from, to, ec);
    return !ec;
#endif
}

void warnSave() { std::fprintf(stderr, "Edit style could not be saved\n"); }

class Parser {
public:
    explicit Parser(const std::string &text) : text_(text) {}

    fpk::editjson::Json parse() {
        skip();
        fpk::editjson::Json value = parseValue(0);
        skip();
        if (i_ != text_.size()) fail("trailing data");
        return value;
    }

private:
    const std::string &text_;
    size_t i_ = 0;

    [[noreturn]] void fail(const char *why) const { throw std::runtime_error(std::string("style json: ") + why); }

    void skip() {
        while (i_ < text_.size()) {
            const char c = text_[i_];
            if (c != ' ' && c != '\t' && c != '\n' && c != '\r') break;
            ++i_;
        }
    }

    char peek() {
        skip();
        return i_ < text_.size() ? text_[i_] : '\0';
    }

    fpk::editjson::Json parseValue(int depth) {
        if (depth > 1024) fail("too deep");
        const char c = peek();
        if (c == '{') return parseObject(depth);
        if (c == '[') return parseArray(depth);
        if (c == '"') return parseString();
        if (c == 't' || c == 'f') return parseBool();
        if (c == 'n') return parseNull();
        if (c == '-' || (c >= '0' && c <= '9')) return parseNumber();
        fail("expected a value");
    }

    void putLast(fpk::editjson::Json &obj, std::string key, fpk::editjson::Json value) {
        for (auto &item : obj.o) {
            if (item.first == key) {
                item.second = std::move(value);
                return;
            }
        }
        obj.o.emplace_back(std::move(key), std::move(value));
    }

    fpk::editjson::Json parseObject(int depth) {
        ++i_;
        fpk::editjson::Json out = emptyObject();
        skip();
        if (i_ < text_.size() && text_[i_] == '}') {
            ++i_;
            return out;
        }
        while (true) {
            skip();
            if (i_ >= text_.size() || text_[i_] != '"') fail("expected a key");
            fpk::editjson::Json key = parseString();
            skip();
            if (i_ >= text_.size() || text_[i_] != ':') fail("expected ':'");
            ++i_;
            putLast(out, key.s, parseValue(depth + 1));
            skip();
            if (i_ >= text_.size()) fail("truncated");
            if (text_[i_] == ',') {
                ++i_;
                continue;
            }
            if (text_[i_] == '}') {
                ++i_;
                return out;
            }
            fail("expected ',' or '}'");
        }
    }

    fpk::editjson::Json parseArray(int depth) {
        ++i_;
        fpk::editjson::Json out;
        out.type = fpk::editjson::Json::Type::Array;
        skip();
        if (i_ < text_.size() && text_[i_] == ']') {
            ++i_;
            return out;
        }
        while (true) {
            out.a.push_back(parseValue(depth + 1));
            skip();
            if (i_ >= text_.size()) fail("truncated");
            if (text_[i_] == ',') {
                ++i_;
                continue;
            }
            if (text_[i_] == ']') {
                ++i_;
                return out;
            }
            fail("expected ',' or ']'");
        }
    }

    void appendCode(std::string &out, unsigned int cp) {
        if (cp > 0x10FFFF) fail("bad code point");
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

    unsigned int readHex4() {
        unsigned int code = 0;
        for (int k = 0; k < 4; ++k) {
            if (i_ >= text_.size()) fail("bad unicode escape");
            const unsigned char h = static_cast<unsigned char>(text_[i_++]);
            code <<= 4;
            if (h >= '0' && h <= '9') code += h - '0';
            else if (h >= 'a' && h <= 'f') code += h - 'a' + 10;
            else if (h >= 'A' && h <= 'F') code += h - 'A' + 10;
            else fail("bad unicode escape");
        }
        return code;
    }

    fpk::editjson::Json parseString() {
        if (i_ >= text_.size() || text_[i_] != '"') fail("expected a string");
        ++i_;
        std::string out;
        while (true) {
            if (i_ >= text_.size()) fail("unterminated string");
            const unsigned char c = static_cast<unsigned char>(text_[i_++]);
            if (c == '"') break;
            if (c < 0x20) fail("raw control");
            if (c != '\\') {
                out.push_back(static_cast<char>(c));
                continue;
            }
            if (i_ >= text_.size()) fail("bad escape");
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
                unsigned int cp = readHex4();
                if (cp >= 0xD800 && cp <= 0xDBFF && i_ + 1 < text_.size() && text_[i_] == '\\' && text_[i_ + 1] == 'u') {
                    const size_t save = i_;
                    i_ += 2;
                    const unsigned int low = readHex4();
                    if (low >= 0xDC00 && low <= 0xDFFF) {
                        cp = 0x10000u + ((cp - 0xD800u) << 10) + (low - 0xDC00u);
                    } else {
                        i_ = save;
                    }
                }
                appendCode(out, cp);
                break;
            }
            default:
                fail("bad escape");
            }
        }
        fpk::editjson::Json node;
        node.type = fpk::editjson::Json::Type::String;
        node.s = std::move(out);
        return node;
    }

    fpk::editjson::Json parseBool() {
        fpk::editjson::Json out;
        out.type = fpk::editjson::Json::Type::Bool;
        if (text_.compare(i_, 4, "true") == 0) {
            out.b = true;
            i_ += 4;
            return out;
        }
        if (text_.compare(i_, 5, "false") == 0) {
            out.b = false;
            i_ += 5;
            return out;
        }
        fail("expected true or false");
    }

    fpk::editjson::Json parseNull() {
        if (text_.compare(i_, 4, "null") != 0) fail("expected null");
        i_ += 4;
        return fpk::editjson::Json{};
    }

    static std::string canonicalInt(const std::string &token) {
        size_t i = 0;
        if (!token.empty() && token[0] == '-') ++i;
        size_t z = i;
        while (z < token.size() && token[z] == '0') ++z;
        if (z == token.size()) return "0";
        if (!token.empty() && token[0] == '-') return std::string("-") + token.substr(z);
        return token.substr(z);
    }

    static double parseDouble(const std::string &token) {
        try {
            size_t idx = 0;
            double n = std::stod(token, &idx);
            if (idx != token.size()) throw std::runtime_error("style json: bad number");
            if (n == 0.0 && !token.empty() && token[0] == '-') n = -0.0;
            return n;
        } catch (const std::out_of_range &) {
            return !token.empty() && token[0] == '-' ? -std::numeric_limits<double>::infinity()
                                                      : std::numeric_limits<double>::infinity();
        } catch (const std::invalid_argument &) {
            throw std::runtime_error("style json: bad number");
        }
    }

    fpk::editjson::Json parseNumber() {
        const size_t start = i_;
        if (i_ < text_.size() && text_[i_] == '-') ++i_;
        if (i_ >= text_.size() || text_[i_] < '0' || text_[i_] > '9') fail("bad number");
        if (text_[i_] == '0') {
            ++i_;
        } else {
            while (i_ < text_.size() && text_[i_] >= '0' && text_[i_] <= '9') ++i_;
        }
        bool isFloat = false;
        if (i_ < text_.size() && text_[i_] == '.') {
            isFloat = true;
            ++i_;
            if (i_ >= text_.size() || text_[i_] < '0' || text_[i_] > '9') fail("bad number");
            while (i_ < text_.size() && text_[i_] >= '0' && text_[i_] <= '9') ++i_;
        }
        if (i_ < text_.size() && (text_[i_] == 'e' || text_[i_] == 'E')) {
            isFloat = true;
            ++i_;
            if (i_ < text_.size() && (text_[i_] == '+' || text_[i_] == '-')) ++i_;
            if (i_ >= text_.size() || text_[i_] < '0' || text_[i_] > '9') fail("bad number");
            while (i_ < text_.size() && text_[i_] >= '0' && text_[i_] <= '9') ++i_;
        }
        const std::string token = text_.substr(start, i_ - start);
        fpk::editjson::Json out;
        out.type = fpk::editjson::Json::Type::Number;
        out.n = parseDouble(token);
        if (!isFloat) {
            out.s = canonicalInt(token);
            if (out.s == "0") out.n = 0.0;
        }
        return out;
    }
};

fpk::editjson::Json loadUnlocked(const std::filesystem::path &root) {
    const std::filesystem::path file = styleFile(root);
    const std::string key = pythonStrPath(file);
    const Stamp stamp = pyMtime(file);
    if (!stamp.ok) return emptyObject();
    auto &cache = styleCache();
    const auto found = cache.find(key);
    if (found != cache.end() && found->second.mtime == stamp.mtime) return found->second.store;
    std::string text;
    if (!readPythonText(file, text)) return emptyObject();
    fpk::editjson::Json store;
    try {
        store = Parser(text).parse();
    } catch (const std::runtime_error &) {
        return emptyObject();
    }
    if (store.type != fpk::editjson::Json::Type::Object) return emptyObject();
    cache[key] = CacheEntry{stamp.mtime, store};
    return store;
}

void assignKey(fpk::editjson::Json &obj, const std::string &key, fpk::editjson::Json value) {
    for (auto &item : obj.o) {
        if (item.first == key) {
            item.second = std::move(value);
            return;
        }
    }
    obj.o.emplace_back(key, std::move(value));
}

bool sortAt(const fpk::editjson::Json &row, double &at) {
    if (row.type != fpk::editjson::Json::Type::Object) return false;
    const auto *node = row.find("at");
    if (!node) {
        at = 0;
        return true;
    }
    if (node->type == fpk::editjson::Json::Type::Bool) {
        at = node->b ? 1.0 : 0.0;
        return true;
    }
    if (node->type != fpk::editjson::Json::Type::Number || !std::isfinite(node->n)) return false;
    at = node->n;
    return true;
}

void trimRows(fpk::editjson::Json &rows) {
    if (rows.o.size() <= static_cast<size_t>(kMaxRows)) return;
    struct Item {
        double at;
        size_t index;
    };
    std::vector<Item> order;
    order.reserve(rows.o.size());
    for (size_t i = 0; i < rows.o.size(); ++i) {
        double at = 0;
        if (!sortAt(rows.o[i].second, at))
            throw std::runtime_error("NOT-PORTED: learn cannot sort a row whose at is not a number");
        order.push_back(Item{at, i});
    }
    std::stable_sort(order.begin(), order.end(), [](const Item &a, const Item &b) { return a.at < b.at; });
    const size_t drop = rows.o.size() - static_cast<size_t>(kMaxRows);
    std::vector<char> dead(rows.o.size(), 0);
    for (size_t i = 0; i < drop; ++i) dead[order[i].index] = 1;
    std::vector<std::pair<std::string, fpk::editjson::Json>> kept;
    kept.reserve(rows.o.size() - drop);
    for (size_t i = 0; i < rows.o.size(); ++i)
        if (!dead[i]) kept.push_back(std::move(rows.o[i]));
    rows.o.swap(kept);
}

void saveUnlocked(const std::filesystem::path &root, const fpk::editjson::Json &store) {
    try {
        std::filesystem::create_directories(root);
        const std::filesystem::path dest = styleFile(root);
        const std::filesystem::path temp = root / "edit-style.tmp";
        const std::string text = windowsWriteText(jsonDumps(store, -1));
        if (!writeAll(temp, text) || !replaceFile(temp, dest)) throw IoError();
        const Stamp stamp = pyMtime(dest);
        if (!stamp.ok) throw IoError();
        styleCache()[pythonStrPath(dest)] = CacheEntry{stamp.mtime, store};
    } catch (const IoError &) {
        warnSave();
    } catch (const std::filesystem::filesystem_error &) {
        warnSave();
    } catch (const std::system_error &) {
        warnSave();
    }
}

fpk::editjson::Json rowsObject(const fpk::editjson::Json &store) {
    if (store.type != fpk::editjson::Json::Type::Object) return emptyObject();
    const auto *rows = store.find("rows");
    if (!rows || isFalsy(*rows)) return emptyObject();
    if (rows->type != fpk::editjson::Json::Type::Object)
        throw std::runtime_error("NOT-PORTED: rows is not a dict");
    return *rows;
}

}  // namespace

fpk::editjson::Json styleLoads(const std::string &text) { return Parser(text).parse(); }

fpk::editjson::Json styleLoad(const std::optional<std::string> &root) {
    if (!root) return emptyObject();
    std::lock_guard<std::mutex> guard(styleMutex());
    return loadUnlocked(std::filesystem::path(*root));
}

void learn(const std::optional<std::string> &root, const std::string &photoId, const fpk::editjson::Json &features,
           const std::string &light, const fpk::editjson::Json &gaps, const std::string &source) {
    if (!root || photoId.empty() || isFalsy(gaps)) return;
    std::lock_guard<std::mutex> guard(styleMutex());
    const std::filesystem::path dir(*root);
    fpk::editjson::Json store = loadUnlocked(dir);
    if (store.type != fpk::editjson::Json::Type::Object) store = emptyObject();
    fpk::editjson::Json rows = rowsObject(store);
    fpk::editjson::Json row = emptyObject();
    row.o.emplace_back("f", features);
    fpk::editjson::Json lightNode;
    lightNode.type = fpk::editjson::Json::Type::String;
    lightNode.s = light;
    row.o.emplace_back("light", std::move(lightNode));
    row.o.emplace_back("r", gaps);
    fpk::editjson::Json sourceNode;
    sourceNode.type = fpk::editjson::Json::Type::String;
    sourceNode.s = source;
    row.o.emplace_back("src", std::move(sourceNode));
    const std::time_t now = std::time(nullptr);
    if (now == static_cast<std::time_t>(-1)) throw std::runtime_error("NOT-PORTED: time");
    row.o.emplace_back("at", intJson(static_cast<long long>(now)));
    assignKey(rows, photoId, std::move(row));
    trimRows(rows);
    if (store.type != fpk::editjson::Json::Type::Object) store = emptyObject();
    assignKey(store, "rows", std::move(rows));
    saveUnlocked(dir, store);
}

fpk::editjson::Json summary(const std::optional<std::string> &root) {
    fpk::editjson::Json rows = emptyObject();
    if (root) {
        const fpk::editjson::Json store = styleLoad(root);
        rows = rowsObject(store);
    }
    fpk::editjson::Json kept = emptyObject();
    for (const auto &item : rows.o) {
        if (item.second.type != fpk::editjson::Json::Type::Object)
            throw std::runtime_error("NOT-PORTED: summary row is not a dict");
        if (markerSource(item.second)) continue;
        kept.o.push_back(item);
    }
    fpk::editjson::Json byLight = emptyObject();
    for (const auto &item : kept.o) {
        const auto *light = item.second.find("light");
        if (light && light->type != fpk::editjson::Json::Type::String)
            throw std::runtime_error("NOT-PORTED: summary light is not a string");
        const std::string key = light ? light->s : std::string();
        bool found = false;
        for (auto &bucket : byLight.o) {
            if (bucket.first != key) continue;
            const long long count = static_cast<long long>(bucket.second.n) + 1;
            bucket.second = intJson(count);
            found = true;
            break;
        }
        if (!found) byLight.o.emplace_back(key, intJson(1));
    }
    fpk::editjson::Json out = emptyObject();
    out.o.emplace_back("examples", intJson(static_cast<long long>(kept.o.size())));
    out.o.emplace_back("byLight", std::move(byLight));
    return out;
}

}  // namespace fpk::edit
