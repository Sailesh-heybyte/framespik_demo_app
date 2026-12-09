// auto_settings.py: note_scene 2177, warm_scene_maps 2156, and the helpers they call.
// _start_image 890, _shot 969, _faces 171, _faces_for 160, _read_map 1045.
// event_memory.load 54 and record 66 are inlined here. event_memory.cpp's load/record
// are compiled against a PyJson shape (PyJson::Kind, jsonObject) that pyjson.h does
// not have, and their writer throws unless FPK_HAS_PY_DUMPS. This file calls
// pyjson.h dumps(), which is json.dumps.
#pragma STDC FP_CONTRACT OFF

#include "auto_scene_notes.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <system_error>
#include <utility>

#include <opencv2/core.hpp>

#include "auto_exposure.h"
#include "edit_source.h"
#include "exif_read.h"
#include "open_image.h"
#include "panel.h"
#include "pending/scene_map_api.h"
#include "portrait_faces.h"
#include "pyjson.h"
#include "raw_file.h"

#if defined(_WIN32)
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

constexpr int kRawStartEdge = 1600;  // auto_settings.py:887
constexpr int kDetectEdge = 960;     // auto_settings.py:48
constexpr int kNoteEdge = 240;       // auto_settings.py:2193
constexpr int kMapEdge = 512;        // auto_settings.py:1052
constexpr float kLogFloor = static_cast<float>(1e-4);
constexpr const char *kFileName = "auto-event.json";
constexpr const char *kStart = "camera";
constexpr std::size_t kMaxRows = 6000;

struct JsonError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

bool notPorted(const std::exception &ex) {
    const char *text = ex.what();
    return text != nullptr && std::strncmp(text, "NOT-PORTED:", 11) == 0;
}

std::string fileName(std::string path) {
    while (!path.empty() && (path.back() == '/' || path.back() == '\\')) path.pop_back();
    const auto slash = path.find_last_of("/\\");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

int pyTrunc(double value) {
    if (!std::isfinite(value) || value >= 2147483648.0 || value <= -2147483649.0)
        throw std::overflow_error("OverflowError: int() out of range");
    return static_cast<int>(value);
}

// Python datetime.timestamp() for a naive EXIF datetime: mktime (tm_isdst = -1) plus microseconds.
std::optional<double> pythonTimestamp(const fpk::img::ShotTime &captured) {
    std::tm when{};
    when.tm_year = captured.year - 1900;
    when.tm_mon = captured.month - 1;
    when.tm_mday = captured.day;
    when.tm_hour = captured.hour;
    when.tm_min = captured.minute;
    when.tm_sec = captured.second;
    when.tm_isdst = -1;
    errno = 0;
    const std::time_t seconds = std::mktime(&when);
    if (seconds == static_cast<std::time_t>(-1) && errno != 0) return std::nullopt;
    const double micro = static_cast<double>(captured.micro) / 1000000.0;
    return static_cast<double>(seconds) + micro;
}

// _shot. auto_settings.py:969. note_scene keeps only the timestamp.
std::pair<std::optional<double>, std::optional<double>> shot(const std::string &path) {
    fpk::img::ExifFields exif;
    try {
        exif = fpk::img::readExif(path);
    } catch (const std::exception &) {
        return {std::nullopt, std::nullopt};
    }
    std::optional<double> iso;
    if (exif.iso && *exif.iso != 0.0) iso = *exif.iso;
    std::optional<double> stamp;
    if (exif.capturedAt) stamp = pythonTimestamp(*exif.capturedAt);
    return {iso, stamp};
}

std::int64_t mtimeNs(const std::string &path) {
#if defined(_WIN32)
    auto toWide = [](const std::string &text, unsigned codePage) {
        if (text.empty()) return std::wstring();
        const int n = MultiByteToWideChar(codePage, codePage == CP_UTF8 ? MB_ERR_INVALID_CHARS : 0, text.data(),
                                           static_cast<int>(text.size()), nullptr, 0);
        if (n <= 0) return std::wstring();
        std::wstring wide(static_cast<std::size_t>(n), L'\0');
        MultiByteToWideChar(codePage, codePage == CP_UTF8 ? MB_ERR_INVALID_CHARS : 0, text.data(),
                            static_cast<int>(text.size()), wide.data(), n);
        return wide;
    };
    WIN32_FILE_ATTRIBUTE_DATA info{};
    std::wstring wide = toWide(path, CP_UTF8);
    if (wide.empty() || GetFileAttributesExW(wide.c_str(), GetFileExInfoStandard, &info) == 0) {
        wide = toWide(path, CP_ACP);
        if (wide.empty() || GetFileAttributesExW(wide.c_str(), GetFileExInfoStandard, &info) == 0) {
            throw std::filesystem::filesystem_error("stat", std::filesystem::path(path),
                                                    std::error_code(static_cast<int>(GetLastError()), std::system_category()));
        }
    }
    const std::uint64_t ticks = (static_cast<std::uint64_t>(info.ftLastWriteTime.dwHighDateTime) << 32) |
                                static_cast<std::uint64_t>(info.ftLastWriteTime.dwLowDateTime);
    return static_cast<std::int64_t>((ticks - 116444736000000000ULL) * 100ULL);
#else
    struct stat st{};
    if (stat(path.c_str(), &st) != 0) {
        throw std::filesystem::filesystem_error("stat", std::filesystem::path(path),
                                                std::error_code(errno, std::generic_category()));
    }
    return static_cast<std::int64_t>(st.st_mtim.tv_sec) * 1000000000LL + static_cast<std::int64_t>(st.st_mtim.tv_nsec);
#endif
}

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

void appendUtf8(std::string &out, std::uint32_t cp) {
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

PyJson blankObject() { return pyObj(std::vector<std::pair<std::string, PyJson>>{}); }

void appendWtf8(std::string &out, std::uint32_t cp) {
    if (cp >= 0xD800 && cp <= 0xDFFF) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        return;
    }
    appendUtf8(out, cp);
}

// json.loads into pyjson.h's PyJson. Integers stay decimal text. Floats are IEEE doubles.
class Loads {
public:
    explicit Loads(const std::string &text) : text_(text) {}

    PyJson parse() {
        skip();
        PyJson value = parseValue(0);
        skip();
        if (i_ != text_.size()) fail("Extra data");
        return value;
    }

private:
    const std::string &text_;
    std::size_t i_ = 0;

    [[noreturn]] void fail(const char *message) const { throw JsonError(message); }

    void skip() {
        while (i_ < text_.size()) {
            const unsigned char c = static_cast<unsigned char>(text_[i_]);
            if (c != ' ' && c != '\t' && c != '\n' && c != '\r') break;
            ++i_;
        }
    }

    char peek() const { return i_ < text_.size() ? text_[i_] : '\0'; }

    char get() {
        if (i_ >= text_.size()) fail("Expecting value");
        return text_[i_++];
    }

    void expect(char want) {
        if (get() != want) fail("Expecting delimiter");
    }

    PyJson parseValue(int depth) {
        if (depth > 1000) throw std::runtime_error("RecursionError: maximum recursion depth exceeded");
        skip();
        const char c = peek();
        if (c == 'n') return literal("null", pyNull());
        if (c == 't') return literal("true", pyBool(true));
        if (c == 'f') return literal("false", pyBool(false));
        if (c == '"') return pyStr(parseString());
        if (c == '{') return parseObject(depth);
        if (c == '[') return parseArray(depth);
        if (c == '-' || (c >= '0' && c <= '9')) return parseNumber();
        fail("Expecting value");
    }

    PyJson literal(const char *word, PyJson value) {
        for (const char *p = word; *p; ++p) {
            if (get() != *p) fail("Expecting value");
        }
        return value;
    }

    int hex4() {
        int value = 0;
        for (int k = 0; k < 4; ++k) {
            const char c = get();
            int digit = -1;
            if (c >= '0' && c <= '9') digit = c - '0';
            else if (c >= 'a' && c <= 'f') digit = c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') digit = c - 'A' + 10;
            if (digit < 0) fail("Invalid \\uXXXX escape");
            value = (value << 4) | digit;
        }
        return value;
    }

    std::string parseString() {
        expect('"');
        std::string out;
        while (i_ < text_.size()) {
            const unsigned char c = static_cast<unsigned char>(text_[i_++]);
            if (c == '"') return out;
            if (c < 0x20) fail("Invalid control character");
            if (c != '\\') {
                out.push_back(static_cast<char>(c));
                continue;
            }
            if (i_ >= text_.size()) fail("Unterminated string");
            const char esc = text_[i_++];
            switch (esc) {
            case '"':
            case '\\':
            case '/':
                out.push_back(esc);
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
                const int unit = hex4();
                if (unit >= 0xD800 && unit <= 0xDBFF && i_ + 6 <= text_.size() && text_[i_] == '\\' && text_[i_ + 1] == 'u') {
                    const std::size_t saved = i_;
                    i_ += 2;
                    const int low = hex4();
                    if (low >= 0xDC00 && low <= 0xDFFF) {
                        const std::uint32_t cp = 0x10000u + ((static_cast<std::uint32_t>(unit) - 0xD800u) << 10) +
                                                 (static_cast<std::uint32_t>(low) - 0xDC00u);
                        appendUtf8(out, cp);
                        break;
                    }
                    i_ = saved;
                }
                appendWtf8(out, static_cast<std::uint32_t>(unit));
                break;
            }
            default:
                fail("Invalid escape");
            }
        }
        fail("Unterminated string");
    }

    PyJson parseNumber() {
        const std::size_t begin = i_;
        if (peek() == '-') get();
        if (peek() == '0') {
            get();
        } else if (peek() >= '1' && peek() <= '9') {
            while (peek() >= '0' && peek() <= '9') get();
        } else {
            fail("Invalid number");
        }
        bool real = false;
        if (peek() == '.') {
            real = true;
            get();
            if (peek() < '0' || peek() > '9') fail("Invalid number");
            while (peek() >= '0' && peek() <= '9') get();
        }
        if (peek() == 'e' || peek() == 'E') {
            real = true;
            get();
            if (peek() == '+' || peek() == '-') get();
            if (peek() < '0' || peek() > '9') fail("Invalid number");
            while (peek() >= '0' && peek() <= '9') get();
        }
        const std::string token = text_.substr(begin, i_ - begin);
        if (!real) return pyInt(token);
        double value = 0;
        const char *first = token.data();
        const char *last = first + token.size();
        const auto parsed = std::from_chars(first, last, value);
        if (parsed.ec == std::errc::result_out_of_range) {
            value = token[0] == '-' ? -std::numeric_limits<double>::infinity() : std::numeric_limits<double>::infinity();
        } else if (parsed.ec != std::errc{} || parsed.ptr != last) {
            fail("Invalid number");
        }
        if (token[0] == '-' && value == 0.0) value = -0.0;
        return pyFloat(value);
    }

    void put(PyJson &obj, PyJson key, PyJson value) {
        for (auto &item : obj.o) {
            if (item.first.kind == Kind::String && key.kind == Kind::String && item.first.s == key.s) {
                item.second = std::move(value);
                return;
            }
        }
        obj.o.emplace_back(std::move(key), std::move(value));
    }

    PyJson parseObject(int depth) {
        expect('{');
        PyJson obj = blankObject();
        skip();
        if (peek() == '}') {
            get();
            return obj;
        }
        while (true) {
            skip();
            if (peek() != '"') fail("Expecting property name");
            PyJson key = pyStr(parseString());
            skip();
            expect(':');
            put(obj, std::move(key), parseValue(depth + 1));
            skip();
            if (peek() == ',') {
                get();
                continue;
            }
            if (peek() == '}') {
                get();
                return obj;
            }
            fail("Expecting ',' delimiter");
        }
    }

    PyJson parseArray(int depth) {
        expect('[');
        PyJson arr = pyArr({});
        skip();
        if (peek() == ']') {
            get();
            return arr;
        }
        while (true) {
            arr.a.push_back(parseValue(depth + 1));
            skip();
            if (peek() == ',') {
                get();
                continue;
            }
            if (peek() == ']') {
                get();
                return arr;
            }
            fail("Expecting ',' delimiter");
        }
    }
};

const PyJson *findKey(const PyJson &obj, const std::string &key) {
    if (obj.kind != Kind::Object) return nullptr;
    for (const auto &item : obj.o) {
        if (item.first.kind == Kind::String && item.first.s == key) return &item.second;
    }
    return nullptr;
}

void putKey(PyJson &obj, const std::string &key, PyJson value) {
    for (auto &item : obj.o) {
        if (item.first.kind == Kind::String && item.first.s == key) {
            item.second = std::move(value);
            return;
        }
    }
    obj.o.emplace_back(pyStr(key), std::move(value));
}

bool isCurrent(const std::string &name, const PyJson &row) {
    if (row.kind != Kind::Object) return false;
    if (!fpk::img::isRawPath(name)) return true;
    const PyJson *start = findKey(row, "start");
    return start && start->kind == Kind::String && start->s == kStart;
}

bool underscoreKey(const std::string &name) { return !name.empty() && name[0] == '_'; }

PyJson keepRows(PyJson store) {
    if (store.kind != Kind::Object) return blankObject();
    PyJson kept = blankObject();
    for (auto &item : store.o) {
        if (item.first.kind != Kind::String) continue;
        if (underscoreKey(item.first.s) || isCurrent(item.first.s, item.second))
            kept.o.emplace_back(std::move(item.first), std::move(item.second));
    }
    return kept;
}

// event_memory.py:54. None, a missing file, bad UTF-8, or a non-dict is {}.
PyJson noteLoad(const std::string *folder) {
    if (!folder) return blankObject();
    try {
        const std::filesystem::path file = std::filesystem::path(*folder) / kFileName;
        std::ifstream in(file, std::ios::binary);
        if (!in) return blankObject();
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (!utf8Ok(text)) return blankObject();
        PyJson parsed = Loads(text).parse();
        return keepRows(std::move(parsed));
    } catch (const JsonError &) {
        return blankObject();
    } catch (const std::filesystem::filesystem_error &) {
        return blankObject();
    }
}

void writeBytes(const std::filesystem::path &path, const std::string &text) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) throw std::filesystem::filesystem_error("write", path, std::make_error_code(std::errc::io_error));
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    out.close();
    if (!out) throw std::filesystem::filesystem_error("write", path, std::make_error_code(std::errc::io_error));
}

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

std::mutex &memoryLock() {
    static std::mutex lock;
    return lock;
}

// event_memory.py:66. OSError while saving is swallowed. dumps is not an OSError.
void noteRecord(const std::string *folder, const std::string &name, PyJson row) {
    if (!folder || name.empty()) return;
    std::lock_guard<std::mutex> guard(memoryLock());
    PyJson store = noteLoad(folder);
    if (row.kind != Kind::Object) throw std::runtime_error("record: row is not a dict");
    putKey(row, "start", pyStr(kStart));
    putKey(store, name, std::move(row));
    if (store.o.size() > kMaxRows) {
        const std::size_t drop = store.o.size() - kMaxRows;
        store.o.erase(store.o.begin(), store.o.begin() + static_cast<std::ptrdiff_t>(drop));
    }
    try {
        const std::filesystem::path dir(*folder);
        std::filesystem::create_directories(dir);
        const std::filesystem::path dest = dir / kFileName;
        std::filesystem::path temp = dest;
        temp.replace_extension(".tmp");
        const std::string text = dumps(store);
        writeBytes(temp, text);
        osReplace(temp, dest);
    } catch (const std::filesystem::filesystem_error &) {
    }
}

bool alreadyNoted(const PyJson &store, const std::string &name) {
    const PyJson *known = findKey(store, name);
    if (!known || known->kind != Kind::Object) return false;
    const PyJson *cast = findKey(*known, "cast");
    return cast && cast->kind != Kind::Null && findKey(*known, "light") != nullptr;
}

cv::Mat rgbFloat(const fpk::img::PilImage &image) {
    const int height = image.height();
    const int width = image.width();
    if (height < 1 || width < 1) throw std::runtime_error("empty image");
    const std::vector<std::uint8_t> bytes = image.packed();
    const std::size_t need = static_cast<std::size_t>(height) * static_cast<std::size_t>(width) * 3u;
    if (bytes.size() < need) throw std::runtime_error("packed rgb is short");
    cv::Mat rgb(height, width, CV_32FC3);
    for (int y = 0; y < height; ++y) {
        cv::Vec3f *row = rgb.ptr<cv::Vec3f>(y);
        for (int x = 0; x < width; ++x) {
            const std::uint8_t *px =
                bytes.data() + (static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)) * 3u;
            row[x][0] = static_cast<float>(px[0]) / 255.0f;
            row[x][1] = static_cast<float>(px[1]) / 255.0f;
            row[x][2] = static_cast<float>(px[2]) / 255.0f;
        }
    }
    return rgb;
}

cv::Mat rgb8(const fpk::img::PilImage &image) {
    const int height = image.height();
    const int width = image.width();
    if (height < 1 || width < 1) throw std::runtime_error("empty image");
    const std::vector<std::uint8_t> bytes = image.packed();
    const std::size_t need = static_cast<std::size_t>(height) * static_cast<std::size_t>(width) * 3u;
    if (bytes.size() < need) throw std::runtime_error("packed rgb is short");
    cv::Mat rgb(height, width, CV_8UC3);
    std::memcpy(rgb.data, bytes.data(), need);
    return rgb;
}

// np.mean(axis=0) of a contiguous (N, 3) float32 array: sequential row adds, then / float32(n).
std::array<float, 3> meanAxis0(const cv::Mat &linear) {
    float sum0 = 0.0f;
    float sum1 = 0.0f;
    float sum2 = 0.0f;
    int count = 0;
    for (int y = 0; y < linear.rows; ++y) {
        const cv::Vec3f *row = linear.ptr<cv::Vec3f>(y);
        for (int x = 0; x < linear.cols; ++x) {
            sum0 += row[x][0];
            sum1 += row[x][1];
            sum2 += row[x][2];
            ++count;
        }
    }
    const float n = static_cast<float>(count);
    return {sum0 / n, sum1 / n, sum2 / n};
}

// The cast expression in note_scene. logs stay float32; float() happens before round(, 3).
std::optional<std::pair<double, double>> castOf(const cv::Mat &rgb, const cv::Mat &grey) {
    if (grey.type() != CV_8UC1 || grey.rows != rgb.rows || grey.cols != rgb.cols)
        throw std::runtime_error("grey mask is not this frame");
    std::int64_t count = 0;
    for (int y = 0; y < grey.rows; ++y) {
        const std::uint8_t *row = grey.ptr<std::uint8_t>(y);
        for (int x = 0; x < grey.cols; ++x) count += row[x] ? 1 : 0;
    }
    if (count <= 0) return std::nullopt;
    if (count > static_cast<std::int64_t>(std::numeric_limits<int>::max()))
        throw std::runtime_error("grey mask is too large");
    cv::Mat chosen(static_cast<int>(count), 1, CV_32FC3);
    int at = 0;
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3f *row = rgb.ptr<cv::Vec3f>(y);
        const std::uint8_t *mask = grey.ptr<std::uint8_t>(y);
        for (int x = 0; x < rgb.cols; ++x) {
            if (!mask[x]) continue;
            chosen.at<cv::Vec3f>(at, 0) = row[x];
            ++at;
        }
    }
    const cv::Mat linear = autoExposureToLinear(chosen);
    const std::array<float, 3> means = meanAxis0(linear);
    float logs[3];
    for (int c = 0; c < 3; ++c) logs[c] = std::log2((std::max)(means[c], kLogFloor));
    const float mid = (logs[0] + logs[2]) / static_cast<float>(2.0);
    const double warm = fpk::edit::round(static_cast<double>(logs[0] - logs[2]), 3);
    const double tint = fpk::edit::round(static_cast<double>(logs[1] - mid), 3);
    return std::pair<double, double>{warm, tint};
}

using FaceKey = std::pair<std::string, std::int64_t>;

std::map<FaceKey, std::vector<std::array<int, 4>>> &warmedFaces() {
    static std::map<FaceKey, std::vector<std::array<int, 4>>> faces;
    return faces;
}

// _faces. auto_settings.py:171. A detector failure is an empty list. NOT-PORTED is rethrown.
std::vector<std::array<int, 4>> facesOf(const fpk::img::PilImage &image) {
    try {
        fpk::img::PilImage detect = image.copy();
        detect.thumbnail(kDetectEdge, kDetectEdge, fpk::img::Filter::Bilinear);
        if (detect.width() < 1) throw std::runtime_error("detect thumbnail is empty");
        const double scale = static_cast<double>(image.width()) / static_cast<double>(detect.width());
        const std::vector<Face> found = detectFaces(rgb8(detect));
        std::vector<std::array<int, 4>> boxes;
        boxes.reserve(found.size());
        for (const Face &face : found) {
            boxes.push_back(std::array<int, 4>{pyTrunc(static_cast<double>(face.box[0]) * scale),
                                                pyTrunc(static_cast<double>(face.box[1]) * scale),
                                                pyTrunc(static_cast<double>(face.box[2]) * scale),
                                                pyTrunc(static_cast<double>(face.box[3]) * scale)});
        }
        return boxes;
    } catch (const std::exception &ex) {
        if (notPorted(ex)) throw;
        return {};
    }
}

// _read_map. auto_settings.py:1045. The SceneMap return is discarded. NOT-PORTED is rethrown.
void readMap(const fpk::img::PilImage &image, const std::vector<std::array<int, 4>> &faces, const std::string &path,
             const std::string &eventDir) {
    try {
        fpk::img::PilImage preview = image.copy();
        preview.thumbnail(kMapEdge, kMapEdge, fpk::img::Filter::Bilinear);
        if (image.width() < 1) throw std::runtime_error("image width is 0");
        const double scale = static_cast<double>(preview.width()) / static_cast<double>(image.width());
        std::vector<std::array<int, 4>> scaled;
        scaled.reserve(faces.size());
        for (const std::array<int, 4> &box : faces) {
            int width = pyTrunc(static_cast<double>(box[2]) * scale);
            int height = pyTrunc(static_cast<double>(box[3]) * scale);
            if (width < 1) width = 1;
            if (height < 1) height = 1;
            scaled.push_back(std::array<int, 4>{pyTrunc(static_cast<double>(box[0]) * scale),
                                                 pyTrunc(static_cast<double>(box[1]) * scale), width, height});
        }
        (void)fpk::edit::read(rgb8(preview), scaled, path, eventDir);
    } catch (const std::exception &ex) {
        if (notPorted(ex)) throw;
    }
}

std::string baseLook(const fpk::editjson::Json *profileEdit) {
    fpk::editjson::Json empty;
    empty.type = fpk::editjson::Json::Type::Object;
    if (profileEdit && profileEdit->type != fpk::editjson::Json::Type::Object)
        throw std::runtime_error("profile_edit is not a dict");
    const std::string part = basePart(profileEdit ? *profileEdit : empty);
    const auto eq = part.find('=');
    if (eq == std::string::npos || eq + 1 >= part.size()) return "color";
    return part.substr(eq + 1);
}

}  // namespace

fpk::img::PilImage startImage(const std::string &path, const fpk::editjson::Json *profileEdit) {
    if (fpk::img::isRawPath(path)) {
        try {
            fpk::editjson::Json develop;
            develop.type = fpk::editjson::Json::Type::Object;
            fpk::editjson::Json base;
            base.type = fpk::editjson::Json::Type::String;
            base.s = baseLook(profileEdit);
            develop.o.emplace_back("base", std::move(base));
            EditSource source = openForEdit(path, std::optional<int>(kRawStartEdge), std::nullopt,
                                             std::optional<fpk::editjson::Json>(std::move(develop)));
            return std::move(source.image);
        } catch (const std::exception &ex) {
            if (notPorted(ex)) throw;
        }
    }
    return fpk::img::openRgb(path);
}

std::vector<std::array<int, 4>> facesFor(const std::string &path, const fpk::img::PilImage &image) {
    try {
        const FaceKey key{path, mtimeNs(path)};
        auto &cache = warmedFaces();
        const auto found = cache.find(key);
        if (found != cache.end()) {
            std::vector<std::array<int, 4>> boxes = std::move(found->second);
            cache.erase(found);
            return boxes;
        }
    } catch (const std::filesystem::filesystem_error &) {
    }
    return facesOf(image);
}

bool noteScene(const std::string &path, const std::string *eventDir) {
    if (!eventDir) return false;
    const std::string name = fileName(path);
    if (alreadyNoted(noteLoad(eventDir), name)) return false;
    fpk::img::PilImage image = startImage(path);
    image.thumbnail(kNoteEdge, kNoteEdge, fpk::img::Filter::Bilinear);
    const cv::Mat rgb = rgbFloat(image);
    const std::optional<double> stamp = shot(path).second;
    const cv::Mat grey = greyPixels(rgb, nullptr);
    const std::string light = readLight(rgb, &grey).first;
    const std::optional<std::pair<double, double>> cast = castOf(rgb, grey);
    PyJson row = pyObj({
        {"t", stamp ? pyFloat(*stamp) : pyNull()},
        {"light", pyStr(light)},
        {"cast", cast ? pyArr({pyFloat(cast->first), pyFloat(cast->second)}) : pyNull()},
    });
    noteRecord(eventDir, name, std::move(row));
    return true;
}

void warmSceneMaps(const std::vector<std::string> &sources, const std::string *eventDir) {
    if (!eventDir) return;
    for (const std::string &source : sources) {
        try {
            const fpk::img::PilImage image = startImage(source);
            const std::vector<std::array<int, 4>> faces = facesOf(image);
            try {
                warmedFaces()[FaceKey{source, mtimeNs(source)}] = faces;
            } catch (const std::filesystem::filesystem_error &) {
            }
            readMap(image, faces, source, *eventDir);
        } catch (const std::exception &ex) {
            if (notPorted(ex)) throw;
        }
    }
}

}  // namespace fpk::edit
