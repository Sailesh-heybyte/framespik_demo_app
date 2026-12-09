// camera_raw/dcp.py. Operation order and dtypes follow that file.
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#endif
#include "dcp.h"

#include <algorithm>
#include <cfenv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <limits>
#include <map>
#include <mutex>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace fpk::edit {
namespace {

struct CpLower {
    char32_t from;
    char32_t to;
};

#include "dcp_lower.inc"

char32_t lowerOne(char32_t cp) {
    int lo = 0;
    int hi = kLowerCount;
    while (lo < hi) {
        const int mid = (lo + hi) / 2;
        if (kLower[mid].from < cp) lo = mid + 1;
        else hi = mid;
    }
    if (lo < kLowerCount && kLower[lo].from == cp) return kLower[lo].to;
    return cp;
}

void appendLower(std::u32string &out, char32_t cp) {
    // str.lower() of U+0130 is 'i' plus a combining dot. The dot is not [a-z0-9].
    if (cp == 0x130) {
        out.push_back(U'i');
        out.push_back(0x307);
        return;
    }
    out.push_back(lowerOne(cp));
}

void appendUtf8(std::string &out, char32_t cp) {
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

std::u32string decodeUtf8(const std::string &text) {
    std::u32string out;
    const auto *bytes = reinterpret_cast<const unsigned char *>(text.data());
    const std::size_t n = text.size();
    std::size_t i = 0;
    while (i < n) {
        const unsigned char c = bytes[i];
        char32_t cp = 0;
        std::size_t need = 1;
        if (c < 0x80) {
            cp = c;
            need = 1;
        } else if ((c & 0xE0) == 0xC0) {
            cp = c & 0x1F;
            need = 2;
        } else if ((c & 0xF0) == 0xE0) {
            cp = c & 0x0F;
            need = 3;
        } else if ((c & 0xF8) == 0xF0) {
            cp = c & 0x07;
            need = 4;
        } else {
            throw std::runtime_error("NOT-PORTED: text is not UTF-8");
        }
        if (i + need > n) throw std::runtime_error("NOT-PORTED: text is not UTF-8");
        for (std::size_t j = 1; j < need; ++j) {
            if ((bytes[i + j] & 0xC0) != 0x80) throw std::runtime_error("NOT-PORTED: text is not UTF-8");
            cp = (cp << 6) | (bytes[i + j] & 0x3F);
        }
        if ((need == 2 && cp < 0x80) || (need == 3 && cp < 0x800) || (need == 4 && cp < 0x10000) || cp > 0x10FFFF ||
            (cp >= 0xD800 && cp <= 0xDFFF)) {
            throw std::runtime_error("NOT-PORTED: text is not UTF-8");
        }
        out.push_back(cp);
        i += need;
    }
    return out;
}

std::string encodeUtf8(const std::u32string &text) {
    std::string out;
    for (char32_t cp : text) appendUtf8(out, cp);
    return out;
}

std::u32string lowerAll(const std::u32string &text) {
    std::u32string out;
    out.reserve(text.size());
    for (char32_t cp : text) appendLower(out, cp);
    return out;
}

bool pyIsSpace(char32_t cp) {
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

// _key: str.lower(), then keep only [a-z0-9].
std::string keyOf(const std::string &text) {
    const std::u32string lower = lowerAll(decodeUtf8(text));
    std::string out;
    for (char32_t cp : lower) {
        if ((cp >= U'a' && cp <= U'z') || (cp >= U'0' && cp <= U'9')) out.push_back(static_cast<char>(cp));
    }
    return out;
}

std::vector<std::string> splitWords(const std::string &text) {
    const std::u32string cps = decodeUtf8(text);
    std::vector<std::string> words;
    std::u32string cur;
    auto flush = [&]() {
        if (cur.empty()) return;
        words.push_back(encodeUtf8(cur));
        cur.clear();
    };
    for (char32_t cp : cps) {
        if (pyIsSpace(cp)) flush();
        else cur.push_back(cp);
    }
    flush();
    return words;
}

std::string joinWords(const std::vector<std::string> &words, int from, int to) {
    std::string out;
    for (int i = from; i < to; ++i) {
        if (!out.empty()) out.push_back(' ');
        out += words[static_cast<std::size_t>(i)];
    }
    return out;
}

const std::map<std::string, std::string> &brands() {
    static const std::map<std::string, std::string> table = {
        {"nikoncorporation", "Nikon"},
        {"olympusimagingcorp", "Olympus"},
        {"omdigitalsolutions", "OM"},
        {"ricohimaging", "Ricoh"},
    };
    return table;
}

#ifdef _WIN32
std::wstring utf8ToWide(const std::string &text) {
    if (text.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()),
                                      nullptr, 0);
    if (n <= 0) throw std::runtime_error("NOT-PORTED: path is not UTF-8");
    std::wstring wide(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), wide.data(), n);
    return wide;
}

std::string wideToUtf8(const std::wstring &wide) {
    if (wide.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide.data(), static_cast<int>(wide.size()),
                                      nullptr, 0, nullptr, nullptr);
    if (n <= 0) throw std::runtime_error("NOT-PORTED: path has an unpaired surrogate");
    std::string text(static_cast<std::size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide.data(), static_cast<int>(wide.size()), text.data(), n,
                        nullptr, nullptr);
    return text;
}

std::optional<std::string> envUtf8(const wchar_t *name) {
    const DWORD need = GetEnvironmentVariableW(name, nullptr, 0);
    if (need == 0) return std::nullopt;
    std::wstring wide(need, L'\0');
    const DWORD got = GetEnvironmentVariableW(name, wide.data(), need);
    if (got == 0 || got >= need) return std::nullopt;
    wide.resize(got);
    return wideToUtf8(wide);
}
#else
std::optional<std::string> envUtf8(const char *name) {
    const char *value = std::getenv(name);
    if (value == nullptr) return std::nullopt;
    return std::string(value);
}
#endif

std::filesystem::path pathFromUtf8(const std::string &text) {
#ifdef _WIN32
    return std::filesystem::path(utf8ToWide(text));
#else
    return std::filesystem::path(text);
#endif
}

std::string nativeUtf8(const std::filesystem::path &path) {
#ifdef _WIN32
    return wideToUtf8(path.wstring());
#else
    return path.string();
#endif
}

std::string formatPath(std::string text) {
#ifdef _WIN32
    for (char &ch : text) {
        if (ch == '/') ch = '\\';
    }
    std::string drive;
    std::string root;
    std::string rel = text;
    if (!text.empty() && text[0] == '\\') {
        if (text.size() > 1 && text[1] == '\\') {
            const std::string unc = "\\\\?\\UNC\\";
            std::string head = text.substr(0, std::min(unc.size(), text.size()));
            for (char &ch : head) {
                if (ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 'a' + 'A');
            }
            const std::size_t used = head == unc ? unc.size() : 2;
            const std::size_t index = text.find('\\', used);
            if (index == std::string::npos) {
                drive = text;
                rel.clear();
            } else {
                const std::size_t index2 = text.find('\\', index + 1);
                if (index2 == std::string::npos) {
                    drive = text;
                    rel.clear();
                } else {
                    drive = text.substr(0, index2);
                    root = text.substr(index2, 1);
                    rel = text.substr(index2 + 1);
                }
            }
        } else {
            root = text.substr(0, 1);
            rel = text.substr(1);
        }
    } else if (text.size() > 1 && text[1] == ':') {
        if (text.size() > 2 && text[2] == '\\') {
            drive = text.substr(0, 2);
            root = text.substr(2, 1);
            rel = text.substr(3);
        } else {
            drive = text.substr(0, 2);
            rel = text.substr(2);
        }
    }
    std::string tail;
    std::size_t at = 0;
    while (at <= rel.size()) {
        const std::size_t cut = rel.find('\\', at);
        const std::string part = rel.substr(at, cut == std::string::npos ? std::string::npos : cut - at);
        if (!part.empty() && part != ".") {
            if (!tail.empty()) tail.push_back('\\');
            tail += part;
        }
        if (cut == std::string::npos) break;
        at = cut + 1;
    }
    std::string out = drive + root + tail;
    if (out.empty()) out = ".";
    return out;
#else
    std::string root;
    std::string rel = text;
    if (!text.empty() && text[0] == '/') {
        if (text.size() > 1 && text[1] == '/' && (text.size() == 2 || text[2] != '/')) {
            root = "//";
            rel = text.substr(2);
        } else {
            root = "/";
            rel = text.substr(1);
        }
    }
    std::string tail;
    std::size_t at = 0;
    while (at <= rel.size()) {
        const std::size_t cut = rel.find('/', at);
        const std::string part = rel.substr(at, cut == std::string::npos ? std::string::npos : cut - at);
        if (!part.empty() && part != ".") {
            if (!tail.empty()) tail.push_back('/');
            tail += part;
        }
        if (cut == std::string::npos) break;
        at = cut + 1;
    }
    std::string out = root + tail;
    if (out.empty()) out = ".";
    return out;
#endif
}

std::u32string pathIdentity(const std::filesystem::path &path) {
    const std::u32string formatted = decodeUtf8(formatPath(nativeUtf8(path)));
#ifdef _WIN32
    return lowerAll(formatted);
#else
    return formatted;
#endif
}

std::vector<std::u32string> pathSortKey(const std::filesystem::path &path) {
    const std::u32string identity = pathIdentity(path);
#ifdef _WIN32
    const char32_t sep = U'\\';
#else
    const char32_t sep = U'/';
#endif
    std::vector<std::u32string> parts;
    std::u32string cur;
    for (char32_t cp : identity) {
        if (cp == sep) {
            parts.push_back(cur);
            cur.clear();
        } else {
            cur.push_back(cp);
        }
    }
    parts.push_back(cur);
    return parts;
}

bool pathLess(const std::filesystem::path &left, const std::filesystem::path &right) {
    return pathSortKey(left) < pathSortKey(right);
}

bool existsPath(const std::filesystem::path &path) {
    std::error_code error;
    return std::filesystem::exists(path, error) && !error;
}

bool isDir(const std::filesystem::path &path) {
    std::error_code error;
    return std::filesystem::is_directory(path, error) && !error;
}

std::uint16_t readU16(const std::uint8_t *data, char end) {
    if (end == '<') return static_cast<std::uint16_t>(data[0] | (data[1] << 8));
    return static_cast<std::uint16_t>(data[1] | (data[0] << 8));
}

std::uint32_t readU32(const std::uint8_t *data, char end) {
    if (end == '<') {
        return static_cast<std::uint32_t>(data[0]) | (static_cast<std::uint32_t>(data[1]) << 8) |
               (static_cast<std::uint32_t>(data[2]) << 16) | (static_cast<std::uint32_t>(data[3]) << 24);
    }
    return static_cast<std::uint32_t>(data[3]) | (static_cast<std::uint32_t>(data[2]) << 8) |
           (static_cast<std::uint32_t>(data[1]) << 16) | (static_cast<std::uint32_t>(data[0]) << 24);
}

std::uint64_t readU64(const std::uint8_t *data, char end) {
    std::uint64_t out = 0;
    if (end == '<') {
        for (int i = 0; i < 8; ++i) out |= static_cast<std::uint64_t>(data[i]) << (8 * i);
    } else {
        for (int i = 0; i < 8; ++i) out |= static_cast<std::uint64_t>(data[i]) << (8 * (7 - i));
    }
    return out;
}

float readF32(const std::uint8_t *data, char end) {
    const std::uint32_t bits = readU32(data, end);
    float value = 0;
    std::memcpy(&value, &bits, sizeof value);
    return value;
}

double readF64(const std::uint8_t *data, char end) {
    const std::uint64_t bits = readU64(data, end);
    double value = 0;
    std::memcpy(&value, &bits, sizeof value);
    return value;
}

std::uint64_t typeSize(int kind) {
    switch (kind) {
    case 3:
    case 8:
        return 2;
    case 4:
    case 9:
    case 11:
        return 4;
    case 5:
    case 10:
    case 12:
        return 8;
    default:
        return 1;
    }
}

char endianOf(const std::string &end) {
    if (end == "<") return '<';
    if (end == ">") return '>';
    throw std::runtime_error("struct.error: bad endian");
}

// int(numpy float). Non-finite matches Python's exception. A finite value outside int is not a DCP field.
bool fitsInt(double value, int &out) {
    if (!std::isfinite(value)) {
        throw std::runtime_error(std::isnan(value) ? "ValueError: cannot convert float NaN to integer"
                                                   : "OverflowError: cannot convert float infinity to integer");
    }
    if (value <= -2147483649.0 || value >= 2147483648.0) return false;
    out = static_cast<int>(std::trunc(value));
    return true;
}

int requireInt(double value, const char *what) {
    int out = 0;
    if (!fitsInt(value, out)) throw std::runtime_error(std::string("NOT-PORTED: int() of ") + what + " does not fit in int");
    return out;
}

std::string textOf(const IfdEntry *entry) {
    if (entry == nullptr) return {};
    std::size_t end = entry->payload.size();
    for (std::size_t i = 0; i < entry->payload.size(); ++i) {
        if (entry->payload[i] == 0) {
            end = i;
            break;
        }
    }
    std::size_t begin = 0;
    while (begin < end && pyIsSpace(entry->payload[begin])) ++begin;
    while (end > begin && pyIsSpace(entry->payload[end - 1])) --end;
    std::string out;
    for (std::size_t i = begin; i < end; ++i) appendUtf8(out, entry->payload[i]);
    return out;
}

std::optional<Matrix9> matrixOf(const std::string &end, const IfdEntry *entry) {
    const std::optional<std::vector<double>> values = tagNumbers(end, entry);
    if (!values || values->size() != 9) return std::nullopt;
    Matrix9 matrix{};
    for (int i = 0; i < 9; ++i) matrix[static_cast<std::size_t>(i)] = (*values)[static_cast<std::size_t>(i)];
    return matrix;
}

bool product(std::uint64_t left, std::uint64_t right, std::uint64_t &out) {
    if (left != 0 && right > std::numeric_limits<std::uint64_t>::max() / left) return false;
    out = left * right;
    return true;
}

std::optional<LookTable> hsvMap(const std::string &end, const IfdEntry *dimsEntry, const IfdEntry *dataEntry,
                                const IfdEntry *encodingEntry) {
    const std::optional<std::vector<double>> dims = tagNumbers(end, dimsEntry);
    const std::optional<std::vector<double>> values = tagNumbers(end, dataEntry);
    if (!dims || !values || dims->size() < 2) return std::nullopt;
    int hue = 0;
    int sat = 0;
    if (!fitsInt((*dims)[0], hue) || !fitsInt((*dims)[1], sat)) return std::nullopt;
    int val = 1;
    if (dims->size() > 2 && (*dims)[2] >= 1.0) {
        if (!fitsInt((*dims)[2], val)) return std::nullopt;
    }
    if (hue < 1 || sat < 2) return std::nullopt;
    std::uint64_t need = 0;
    if (!product(static_cast<std::uint64_t>(hue), static_cast<std::uint64_t>(sat), need) ||
        !product(need, static_cast<std::uint64_t>(val), need) || !product(need, 3, need) || need != values->size()) {
        return std::nullopt;
    }
    const std::optional<std::vector<double>> encoding = tagNumbers(end, encodingEntry);
    bool srgb = false;
    if (encoding) {
        if (encoding->empty()) throw std::runtime_error("IndexError: index 0 is out of bounds");
        srgb = (*encoding)[0] == 1.0;
    }
    LookTable table;
    table.hueDivisions = hue;
    table.satDivisions = sat;
    table.valDivisions = val;
    table.deltas.resize(values->size());
    const int previousRound = std::fegetround();
    std::fesetround(FE_TONEAREST);
    for (std::size_t i = 0; i < values->size(); ++i) table.deltas[i] = static_cast<float>((*values)[i]);
    std::fesetround(previousRound);
    table.srgbEncoded = srgb;
    table.minAmount = 0.0;
    table.maxAmount = 1.0;
    return table;
}

std::string stemUtf8(const std::filesystem::path &path) { return nativeUtf8(path.stem()); }

bool matchDcp(const std::filesystem::path &name) {
    const std::u32string cps = decodeUtf8(nativeUtf8(name));
    if (cps.size() < 4) return false;
    char32_t suffix[4] = {cps[cps.size() - 4], cps[cps.size() - 3], cps[cps.size() - 2], cps[cps.size() - 1]};
#ifdef _WIN32
    for (char32_t &cp : suffix) cp = lowerOne(cp);
    return suffix[0] == U'.' && suffix[1] == U'd' && suffix[2] == U'c' && suffix[3] == U'p';
#else
    return suffix[0] == U'.' && suffix[1] == U'd' && suffix[2] == U'c' && suffix[3] == U'p';
#endif
}

std::vector<std::filesystem::path> listDcp(const std::filesystem::path &folder) {
    std::vector<std::filesystem::path> out;
    std::error_code error;
    std::filesystem::directory_iterator it(folder, error);
    if (error) return out;
    const std::filesystem::directory_iterator end;
    while (it != end) {
        const std::filesystem::path name = it->path().filename();
        if (matchDcp(name)) out.push_back(folder / name);
        it.increment(error);
        if (error) break;
    }
    return out;
}

std::vector<std::uint8_t> readFile(const std::filesystem::path &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw IoError("could not read camera profile");
    in.seekg(0, std::ios::end);
    const std::streamoff length = in.tellg();
    if (length < 0) throw IoError("could not read camera profile");
    in.seekg(0, std::ios::beg);
    std::vector<std::uint8_t> data(static_cast<std::size_t>(length));
    if (length > 0 && !in.read(reinterpret_cast<char *>(data.data()), length)) throw IoError("could not read camera profile");
    return data;
}

struct Store {
    std::mutex mu;
    struct ProfileHit {
        std::u32string key;
        CameraProfile profile;
    };
    std::vector<ProfileHit> profiles;
    struct FoundHit {
        std::string camera;
        std::string profileName;
        bool hasMatrix = false;
        std::vector<double> matrix;
        bool hasPath = false;
        std::filesystem::path path;
    };
    std::vector<FoundHit> found;
};

Store &store() {
    static Store value;
    return value;
}

bool sameMatrixKey(const std::vector<double> &left, const std::vector<double> &right) {
    if (left.size() != right.size()) return false;
    for (std::size_t i = 0; i < left.size(); ++i) {
        if (left[i] != right[i]) return false;
    }
    return true;
}

double npRound4(double value) {
    const double scale = 1e4;
    const double scaled = value * scale;
    const double rounded = std::nearbyint(scaled);
    return rounded / scale;
}

std::vector<double> roundMatrix(const Matrix9 &matrix) {
    const int previous = std::fegetround();
    std::fesetround(FE_TONEAREST);
    std::vector<double> out(9);
    for (int i = 0; i < 9; ++i) out[static_cast<std::size_t>(i)] = npRound4(matrix[static_cast<std::size_t>(i)]);
    std::fesetround(previous);
    return out;
}

std::optional<std::filesystem::path> named(const std::filesystem::path &root, const std::string &camera,
                                           const std::string &profileName) {
    const std::string wanted = keyOf(camera + " " + profileName);
    std::vector<std::filesystem::path> folders;
    if (profileName == STANDARD_NAME) {
        folders.push_back(root / "Adobe Standard");
    } else {
        folders.push_back(root / "Camera" / pathFromUtf8(camera));
        folders.push_back(root / "Camera");
    }
    for (const std::filesystem::path &folder : folders) {
        if (!isDir(folder)) continue;
        for (const std::filesystem::path &path : listDcp(folder)) {
            if (keyOf(stemUtf8(path)) == wanted) return path;
        }
    }
    return std::nullopt;
}

bool matrixClose(const Matrix9 &candidate, const Matrix9 &color) {
    constexpr double rtol = 1e-05;
    for (int i = 0; i < 9; ++i) {
        const double diff = std::fabs(candidate[static_cast<std::size_t>(i)] - color[static_cast<std::size_t>(i)]);
        const double scaled = rtol * std::fabs(color[static_cast<std::size_t>(i)]);
        const double limit = MATRIX_MATCH_TOLERANCE + scaled;
        if (!(diff <= limit)) return false;
    }
    return true;
}

std::optional<std::filesystem::path> byMatrix(const std::vector<std::filesystem::path> &roots, const std::string &camera,
                                              const Matrix9 &color) {
    std::string brand;
    if (!camera.empty()) {
        const std::vector<std::string> names = cameraNames(camera);
        const std::string last = names.empty() ? std::string() : names.back();
        const std::size_t space = last.find(' ');
        const std::string word = space == std::string::npos ? last : last.substr(0, space);
        brand = keyOf(word);
    }
    for (const std::filesystem::path &root : roots) {
        const std::filesystem::path folder = root / "Adobe Standard";
        if (!isDir(folder)) continue;
        std::vector<std::filesystem::path> files = listDcp(folder);
        std::sort(files.begin(), files.end(), pathLess);
        for (const std::filesystem::path &path : files) {
            const std::string stemKey = keyOf(stemUtf8(path));
            if (!brand.empty() && stemKey.compare(0, brand.size(), brand) != 0) continue;
            CameraProfile candidate;
            try {
                candidate = loadProfile(path);
            } catch (const IoError &) {
                continue;
            } catch (const ProfileError &) {
                continue;
            }
            const Matrix9 *matrix = nullptr;
            if (candidate.colorMatrix2) matrix = &(*candidate.colorMatrix2);
            else if (candidate.colorMatrix1) matrix = &(*candidate.colorMatrix1);
            if (matrix != nullptr && matrixClose(*matrix, color)) return path;
        }
    }
    return std::nullopt;
}

void warnUnreadable(const std::filesystem::path &path) {
    const std::string shown = formatPath(nativeUtf8(path));
    std::fprintf(stderr, "Camera profile %s could not be read\n", shown.c_str());
}

std::vector<std::filesystem::path> drives() {
    std::vector<std::filesystem::path> out;
#ifdef _WIN32
    for (wchar_t letter = L'A'; letter <= L'Z'; ++letter) {
        const std::filesystem::path root(std::wstring(1, letter) + L":\\");
        if (existsPath(root)) out.push_back(root);
    }
#endif
    return out;
}

}  // namespace

std::string pythonPathString(const std::filesystem::path &path) { return formatPath(nativeUtf8(path)); }

Ifd0 readIfd0(const std::uint8_t *data, std::size_t size) {
    if (data == nullptr || size < 8 || !((data[0] == 'I' && data[1] == 'I') || (data[0] == 'M' && data[1] == 'M'))) {
        throw ProfileError("not a camera profile");
    }
    Ifd0 ifd;
    ifd.endian = data[0] == 'I' ? "<" : ">";
    const char end = ifd.endian[0];
    const std::uint32_t offset = readU32(data + 4, end);
    if (static_cast<std::uint64_t>(offset) + 2 > size) throw ProfileError("camera profile truncated");
    const std::uint16_t count = readU16(data + offset, end);
    for (std::uint16_t index = 0; index < count; ++index) {
        const std::uint64_t at = static_cast<std::uint64_t>(offset) + 2 + static_cast<std::uint64_t>(index) * 12;
        if (at + 12 > size) throw ProfileError("camera profile truncated");
        const std::uint16_t tag = readU16(data + at, end);
        const std::uint16_t kind = readU16(data + at + 2, end);
        const std::uint32_t items = readU32(data + at + 4, end);
        const std::uint32_t value = readU32(data + at + 8, end);
        const std::uint64_t bytes = typeSize(kind) * static_cast<std::uint64_t>(items);
        IfdEntry entry;
        entry.kind = kind;
        entry.items = items;
        if (bytes <= 4) {
            entry.payload.assign(data + at + 8, data + at + 8 + static_cast<std::size_t>(bytes));
        } else {
            if (bytes > size || static_cast<std::uint64_t>(value) > size - bytes) throw ProfileError("camera profile truncated");
            entry.payload.assign(data + value, data + value + static_cast<std::size_t>(bytes));
        }
        ifd.entries[tag] = std::move(entry);
    }
    return ifd;
}

std::optional<std::vector<double>> tagNumbers(const std::string &endText, const IfdEntry *entry) {
    if (entry == nullptr) return std::nullopt;
    const int previousRound = std::fegetround();
    std::fesetround(FE_TONEAREST);
    struct Restore {
        int mode;
        ~Restore() { std::fesetround(mode); }
    } restore{previousRound};
    const char end = endianOf(endText);
    const int kind = entry->kind;
    const std::uint32_t items = entry->items;
    const std::vector<std::uint8_t> &payload = entry->payload;
    const std::uint64_t expect = typeSize(kind) * static_cast<std::uint64_t>(items);
    if (payload.size() != expect) throw std::runtime_error("struct.error: unpack requires a buffer of the right size");
    if (kind == 5 || kind == 10) {
        const std::uint64_t pairCount = static_cast<std::uint64_t>(items) * 2;
        std::vector<double> pairs(static_cast<std::size_t>(pairCount));
        for (std::uint64_t i = 0; i < pairCount; ++i) {
            const std::uint32_t bits = readU32(payload.data() + static_cast<std::size_t>(i) * 4, end);
            if (kind == 5) pairs[static_cast<std::size_t>(i)] = static_cast<double>(bits);
            else pairs[static_cast<std::size_t>(i)] = static_cast<double>(static_cast<std::int32_t>(bits));
        }
        std::vector<double> out(items);
        for (std::uint32_t i = 0; i < items; ++i) {
            const double numerator = pairs[static_cast<std::size_t>(i) * 2];
            const double denominator = pairs[static_cast<std::size_t>(i) * 2 + 1];
            const double used = denominator != 0.0 ? denominator : 1.0;
            const double quotient = numerator / used;
            out[i] = denominator != 0.0 ? quotient : 0.0;
        }
        return out;
    }
    if (kind == 11) {
        std::vector<double> out(items);
        for (std::uint32_t i = 0; i < items; ++i) {
            out[i] = static_cast<double>(readF32(payload.data() + static_cast<std::size_t>(i) * 4, end));
        }
        return out;
    }
    if (kind == 12) {
        std::vector<double> out(items);
        for (std::uint32_t i = 0; i < items; ++i) out[i] = readF64(payload.data() + static_cast<std::size_t>(i) * 8, end);
        return out;
    }
    if (kind == 3) {
        std::vector<double> out(items);
        for (std::uint32_t i = 0; i < items; ++i) {
            out[i] = static_cast<double>(readU16(payload.data() + static_cast<std::size_t>(i) * 2, end));
        }
        return out;
    }
    if (kind == 4) {
        std::vector<double> out(items);
        for (std::uint32_t i = 0; i < items; ++i) {
            out[i] = static_cast<double>(readU32(payload.data() + static_cast<std::size_t>(i) * 4, end));
        }
        return out;
    }
    return std::nullopt;
}

CameraProfile parseDcp(const std::uint8_t *data, std::size_t size, const std::optional<std::filesystem::path> &path) {
    const Ifd0 ifd = readIfd0(data, size);
    const auto find = [&](int tag) -> const IfdEntry * {
        const auto it = ifd.entries.find(tag);
        return it == ifd.entries.end() ? nullptr : &it->second;
    };
    const std::optional<std::vector<double>> curve = tagNumbers(ifd.endian, find(TAG_PROFILE_TONE_CURVE));
    const std::optional<std::vector<double>> offset = tagNumbers(ifd.endian, find(TAG_BASELINE_EXPOSURE_OFFSET));
    const std::optional<std::vector<double>> black = tagNumbers(ifd.endian, find(TAG_DEFAULT_BLACK_RENDER));
    const std::optional<std::vector<double>> illuminant1 = tagNumbers(ifd.endian, find(TAG_CALIBRATION_ILLUMINANT_1));
    const std::optional<std::vector<double>> illuminant2 = tagNumbers(ifd.endian, find(TAG_CALIBRATION_ILLUMINANT_2));
    CameraProfile profile;
    profile.path = path;
    profile.cameraModel = textOf(find(TAG_UNIQUE_CAMERA_MODEL));
    profile.name = textOf(find(TAG_PROFILE_NAME));
    if (profile.name.empty()) profile.name = path ? stemUtf8(*path) : std::string();
    auto asInt = [](const std::optional<std::vector<double>> &values, const char *what) {
        if (!values) return 0;
        if (values->empty()) throw std::runtime_error("IndexError: index 0 is out of bounds");
        return requireInt((*values)[0], what);
    };
    profile.illuminant1 = asInt(illuminant1, "illuminant");
    profile.illuminant2 = asInt(illuminant2, "illuminant");
    profile.colorMatrix1 = matrixOf(ifd.endian, find(TAG_COLOR_MATRIX_1));
    profile.colorMatrix2 = matrixOf(ifd.endian, find(TAG_COLOR_MATRIX_2));
    profile.forwardMatrix1 = matrixOf(ifd.endian, find(TAG_FORWARD_MATRIX_1));
    profile.forwardMatrix2 = matrixOf(ifd.endian, find(TAG_FORWARD_MATRIX_2));
    profile.hueSatMap1 = hsvMap(ifd.endian, find(TAG_HUE_SAT_MAP_DIMS), find(TAG_HUE_SAT_MAP_DATA_1), find(TAG_HUE_SAT_MAP_ENCODING));
    profile.hueSatMap2 = hsvMap(ifd.endian, find(TAG_HUE_SAT_MAP_DIMS), find(TAG_HUE_SAT_MAP_DATA_2), find(TAG_HUE_SAT_MAP_ENCODING));
    profile.lookTable = hsvMap(ifd.endian, find(TAG_LOOK_TABLE_DIMS), find(TAG_LOOK_TABLE_DATA), find(TAG_LOOK_TABLE_ENCODING));
    if (curve && curve->size() >= 4 && curve->size() % 2 == 0) profile.toneCurve = *curve;
    if (offset && offset->empty()) throw std::runtime_error("IndexError: index 0 is out of bounds");
    profile.baselineExposureOffset = offset ? (*offset)[0] : 0.0;
    profile.defaultBlackRender = asInt(black, "black render");
    if (!profile.colorMatrix1) throw ProfileError("camera profile has no colour matrix");
    return profile;
}

std::vector<std::filesystem::path> profileRoots() {
    std::vector<std::filesystem::path> roots;
#ifdef _WIN32
    constexpr wchar_t kExtra[] = L"FRAMESPIK_ADOBE_CAMERA_PROFILES";
    const char sep = ';';
    if (const std::optional<std::string> extra = envUtf8(kExtra)) {
#else
    const char sep = ':';
    if (const std::optional<std::string> extra = envUtf8("FRAMESPIK_ADOBE_CAMERA_PROFILES")) {
#endif
        if (!extra->empty()) {
            std::size_t at = 0;
            while (at <= extra->size()) {
                const std::size_t cut = extra->find(sep, at);
                const std::string part = extra->substr(at, cut == std::string::npos ? std::string::npos : cut - at);
                if (!part.empty()) roots.push_back(pathFromUtf8(part));
                if (cut == std::string::npos) break;
                at = cut + 1;
            }
        }
    }
#ifdef _WIN32
    if (const std::optional<std::string> app = envUtf8(L"APPDATA")) {
        if (!app->empty()) roots.push_back(pathFromUtf8(*app) / "Adobe" / "CameraRaw" / "CameraProfiles");
    }
    std::string program = "C:\\ProgramData";
    if (const std::optional<std::string> programData = envUtf8(L"PROGRAMDATA")) {
        if (!programData->empty()) program = *programData;
    }
    roots.push_back(pathFromUtf8(program) / "Adobe" / "CameraRaw" / "CameraProfiles");
    for (const std::filesystem::path &drive : drives()) {
        roots.push_back(drive / "Program Files" / "Adobe" / "Adobe Lightroom Classic" / "Resources" / "CameraProfiles");
        roots.push_back(drive / "Adobe" / "Adobe Lightroom Classic" / "Resources" / "CameraProfiles");
    }
#elif defined(__APPLE__)
    const char *home = std::getenv("HOME");
    if (home == nullptr || home[0] == '\0') throw std::runtime_error("NOT-PORTED: HOME is unset");
    roots.push_back(std::filesystem::path(home) / "Library" / "Application Support" / "Adobe" / "CameraRaw" / "CameraProfiles");
    roots.push_back("/Library/Application Support/Adobe/CameraRaw/CameraProfiles");
    roots.push_back("/Applications/Adobe Lightroom Classic/Adobe Lightroom Classic.app/Contents/Resources/CameraProfiles");
#endif
    std::vector<std::filesystem::path> existing;
    for (const std::filesystem::path &root : roots) {
        if (isDir(root)) existing.push_back(root);
    }
    return existing;
}

std::vector<std::string> cameraNames(const std::string &camera) {
    const std::vector<std::string> words = splitWords(camera);
    if (words.empty()) return {};
    std::vector<std::string> names;
    names.push_back(joinWords(words, 0, static_cast<int>(words.size())));
    const int limit = std::min(3, static_cast<int>(words.size()));
    for (int size = 1; size < limit; ++size) {
        const std::string make = joinWords(words, 0, size);
        std::vector<std::string> model(words.begin() + size, words.end());
        std::string brand = make;
        const auto found = brands().find(keyOf(make));
        if (found != brands().end()) brand = found->second;
        if (!model.empty() && keyOf(model[0]) == keyOf(brand)) model.erase(model.begin());
        if (!model.empty()) names.push_back(brand + " " + joinWords(model, 0, static_cast<int>(model.size())));
    }
    return names;
}

CameraProfile loadProfile(const std::filesystem::path &path) {
    Store &cache = store();
    const std::u32string key = pathIdentity(path);
    {
        std::lock_guard<std::mutex> lock(cache.mu);
        for (const Store::ProfileHit &hit : cache.profiles) {
            if (hit.key == key) return hit.profile;
        }
    }
    CameraProfile profile = parseDcp(readFile(path), path);
    {
        std::lock_guard<std::mutex> lock(cache.mu);
        cache.profiles.push_back(Store::ProfileHit{key, profile});
    }
    return profile;
}

std::optional<CameraProfile> findProfile(const std::string &camera, const std::string &profileName,
                                         const std::optional<Matrix9> &colorMatrix) {
    const bool hasMatrix = colorMatrix.has_value();
    const std::vector<double> rounded = hasMatrix ? roundMatrix(*colorMatrix) : std::vector<double>{};
    Store &cache = store();
    bool known = false;
    std::optional<std::filesystem::path> path;
    {
        std::lock_guard<std::mutex> lock(cache.mu);
        for (const Store::FoundHit &hit : cache.found) {
            if (hit.camera == camera && hit.profileName == profileName && hit.hasMatrix == hasMatrix &&
                (!hasMatrix || sameMatrixKey(hit.matrix, rounded))) {
                known = true;
                if (hit.hasPath) path = hit.path;
                break;
            }
        }
    }
    if (!known) {
        const std::vector<std::filesystem::path> roots = profileRoots();
        path.reset();
        for (const std::filesystem::path &root : roots) {
            for (const std::string &name : cameraNames(camera)) {
                path = named(root, name, profileName);
                if (path) break;
            }
            if (path) break;
        }
        if (!path && profileName == STANDARD_NAME && hasMatrix) path = byMatrix(roots, camera, *colorMatrix);
        std::lock_guard<std::mutex> lock(cache.mu);
        Store::FoundHit hit;
        hit.camera = camera;
        hit.profileName = profileName;
        hit.hasMatrix = hasMatrix;
        hit.matrix = rounded;
        hit.hasPath = path.has_value();
        if (path) hit.path = *path;
        cache.found.push_back(std::move(hit));
    }
    if (!path) return std::nullopt;
    try {
        return loadProfile(*path);
    } catch (const IoError &) {
        warnUnreadable(*path);
        return std::nullopt;
    } catch (const ProfileError &) {
        warnUnreadable(*path);
        return std::nullopt;
    }
}

}  // namespace fpk::edit
