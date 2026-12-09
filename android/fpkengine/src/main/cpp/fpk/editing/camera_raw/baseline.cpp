#include "baseline.h"

#include "dcp.h"
#include "exif_read.h"
#include "json_util.h"

#if __has_include("pyjson.h")
#include "pyjson.h"
#else
#include "pending/pyjson_api.h"
// json.dumps is baseline.py:87. pyjson.h (agent 44) defines these. Until that
// header is present the names below are the contract:
//   jsonInt(n)    dumps as a JSON integer (1, not 1.0)
//   jsonFloat(x)  dumps as repr(float), so 1.0 stays 1.0
//   jsonDumps(v, indent)  indent < 0 is indent=None (separators ', ' and ': ');
//                         indent >= 0 is indent=n (separators ',', ': ')
namespace fpk::edit {
fpk::editjson::Json jsonInt(long long value);
fpk::editjson::Json jsonFloat(double value);
std::string jsonDumps(const fpk::editjson::Json &value, int indent);
}  // namespace fpk::edit
#endif

#include <atomic>
#include <cctype>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <limits>
#include <mutex>
#include <optional>
#include <string>
#include <system_error>
#include <thread>
#include <unordered_set>
#include <utility>
#include <vector>

#include <filesystem>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <process.h>
#else
#include <cerrno>
#include <chrono>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char **environ;
#endif

namespace fpk::edit {

namespace {

constexpr int kTagBaselineExposure = 50730;
constexpr std::size_t kDngHeadBytes = 4u * 1024u * 1024u;
constexpr int kConvertTimeoutSec = 90;
constexpr int kStoreVersion = 1;

const char *kRawExts[] = {
    ".cr2", ".cr3", ".crw", ".nef", ".nrw", ".arw", ".srf", ".sr2", ".dng", ".raf", ".rw2", ".rwl", ".orf",
    ".pef", ".raw", ".srw", ".3fr", ".fff", ".iiq", ".erf", ".mos", ".mrw", ".x3f", ".kdc",
};

std::mutex gLock;
bool gKnownLoaded = false;
std::vector<std::pair<std::string, double>> gKnown;

std::mutex gWarmMu;
std::condition_variable gWarmCv;
std::atomic<int> gWarmLeft{0};

int processId() {
#ifdef _WIN32
    return _getpid();
#else
    return static_cast<int>(::getpid());
#endif
}

std::string envOrEmpty(const char *name) {
    const char *value = std::getenv(name);
    return value ? std::string(value) : std::string();
}

bool isPySpace(std::uint32_t cp) {
    // str.strip on Python 3.12.10, code points U+0000..U+FFFF.
    if (cp == 0x09 || cp == 0x0A || cp == 0x0B || cp == 0x0C || cp == 0x0D) return true;
    if (cp >= 0x1C && cp <= 0x1F) return true;
    if (cp == 0x20 || cp == 0x85 || cp == 0xA0 || cp == 0x1680) return true;
    if (cp >= 0x2000 && cp <= 0x200A) return true;
    return cp == 0x2028 || cp == 0x2029 || cp == 0x202F || cp == 0x205F || cp == 0x3000;
}

struct Atom {
    std::uint32_t cp = 0;
    bool space = false;
    std::string bytes;
};

std::vector<Atom> utf8Atoms(const std::string &text) {
    std::vector<Atom> out;
    for (std::size_t i = 0; i < text.size();) {
        const auto lead = static_cast<unsigned char>(text[i]);
        std::size_t need = 1;
        std::uint32_t cp = lead;
        if (lead < 0x80) {
            need = 1;
        } else if ((lead & 0xE0) == 0xC0 && i + 1 < text.size()) {
            need = 2;
            cp = lead & 0x1F;
        } else if ((lead & 0xF0) == 0xE0 && i + 2 < text.size()) {
            need = 3;
            cp = lead & 0x0F;
        } else if ((lead & 0xF8) == 0xF0 && i + 3 < text.size()) {
            need = 4;
            cp = lead & 0x07;
        } else {
            Atom raw;
            raw.bytes.assign(1, static_cast<char>(lead));
            out.push_back(std::move(raw));
            ++i;
            continue;
        }
        bool ok = true;
        for (std::size_t k = 1; k < need; ++k) {
            const auto cont = static_cast<unsigned char>(text[i + k]);
            if ((cont & 0xC0) != 0x80) {
                ok = false;
                break;
            }
            cp = (cp << 6) | (cont & 0x3F);
        }
        if (!ok) {
            Atom raw;
            raw.bytes.assign(1, static_cast<char>(lead));
            out.push_back(std::move(raw));
            ++i;
            continue;
        }
        Atom atom;
        atom.cp = cp;
        atom.space = isPySpace(cp);
        atom.bytes = text.substr(i, need);
        out.push_back(std::move(atom));
        i += need;
    }
    return out;
}

// str.strip. Keeps the original bytes of whatever is left.
std::string pyStrip(const std::string &text) {
    const std::vector<Atom> atoms = utf8Atoms(text);
    std::size_t begin = 0;
    std::size_t end = atoms.size();
    while (begin < end && atoms[begin].space) ++begin;
    while (end > begin && atoms[end - 1].space) --end;
    std::string out;
    for (std::size_t i = begin; i < end; ++i) out += atoms[i].bytes;
    return out;
}

// Path.suffix.lower(). A trailing dot and a leading-dot name have an empty suffix.
std::string suffixLower(const std::string &path) {
    const auto slash = path.find_last_of("/\\");
    const std::string name = slash == std::string::npos ? path : path.substr(slash + 1);
    const auto dot = name.rfind('.');
    if (dot == std::string::npos || dot == 0 || dot + 1 == name.size()) return "";
    std::string suffix = name.substr(dot);
    for (char &c : suffix) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return suffix;
}

bool isRawExt(const std::string &path) {
    const std::string suffix = suffixLower(path);
    for (const char *ext : kRawExts) {
        if (suffix == ext) return true;
    }
    return false;
}

bool isFile(const std::filesystem::path &path) {
    std::error_code ec;
    return std::filesystem::is_regular_file(path, ec) && !ec;
}

std::filesystem::path homeDir() {
#ifdef _WIN32
    const std::string profile = envOrEmpty("USERPROFILE");
    if (!profile.empty()) return std::filesystem::path(profile);
    const std::string drive = envOrEmpty("HOMEDRIVE");
    const std::string path = envOrEmpty("HOMEPATH");
    if (!drive.empty() || !path.empty()) return std::filesystem::path(drive + path);
#else
    const std::string home = envOrEmpty("HOME");
    if (!home.empty()) return std::filesystem::path(home);
#endif
    throw std::runtime_error("Path.home() is not set");
}

// utility.paths.app_data.framespik_os_user_data_dir
std::filesystem::path framespikOsUserDataDir() {
#ifdef _WIN32
    const std::string roaming = pyStrip(envOrEmpty("APPDATA"));
    const std::filesystem::path root =
        roaming.empty() ? homeDir() / "AppData" / "Roaming" / "framespik" : std::filesystem::path(roaming) / "framespik";
#elif defined(__APPLE__)
    const std::filesystem::path root = homeDir() / "Library" / "Application Support" / "framespik";
#else
    const std::string xdg = pyStrip(envOrEmpty("XDG_CONFIG_HOME"));
    const std::filesystem::path root =
        xdg.empty() ? homeDir() / ".config" / "framespik" : std::filesystem::path(xdg) / "framespik";
#endif
    return root / "django";
}

// utility.paths.app_data.framespik_durable_data_dir
std::filesystem::path framespikDurableDataDir() {
    const std::string raw = pyStrip(envOrEmpty("FRAMESPIK_WORKSPACE_DATA_DIR"));
    if (!raw.empty()) return std::filesystem::path(raw);
    const std::string db = pyStrip(envOrEmpty("DJANGO_DB_PATH"));
    if (!db.empty()) {
        throw std::runtime_error(
            "NOT-PORTED: framespik_durable_data_dir DJANGO_DB_PATH branch needs django.conf.settings.BASE_DIR");
    }
    return framespikOsUserDataDir();
}

std::filesystem::path storePath() { return framespikDurableDataDir() / "camera-raw" / "baseline-exposure.json"; }

std::optional<std::vector<std::uint8_t>> readFile(const std::string &path, std::optional<std::uintmax_t> limit) {
    std::error_code ec;
    const std::filesystem::path file(path);
    if (!std::filesystem::is_regular_file(file, ec) || ec) return std::nullopt;
    std::ifstream in(file, std::ios::binary);
    if (!in) return std::nullopt;
    in.seekg(0, std::ios::end);
    const auto end = in.tellg();
    if (end < 0) return std::nullopt;
    std::uintmax_t n = static_cast<std::uintmax_t>(end);
    if (limit && *limit < n) n = *limit;
    in.seekg(0);
    std::vector<std::uint8_t> buf(static_cast<std::size_t>(n));
    if (n == 0) return buf;
    in.read(reinterpret_cast<char *>(buf.data()), static_cast<std::streamsize>(n));
    const auto got = in.gcount();
    if (got < 0) return std::nullopt;
    buf.resize(static_cast<std::size_t>(got));
    if (static_cast<std::uintmax_t>(got) != n && !in) return std::nullopt;
    return buf;
}

std::optional<std::string> readUtf8(const std::filesystem::path &path) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec) || ec) return std::nullopt;
    std::ifstream in(path, std::ios::binary);
    if (!in) return std::nullopt;
    std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (!in && !in.eof()) return std::nullopt;
    // Python utf-8 rejects an invalid sequence (UnicodeDecodeError, a ValueError).
    for (std::size_t i = 0; i < bytes.size();) {
        const auto lead = static_cast<unsigned char>(bytes[i]);
        std::size_t need = 1;
        if (lead < 0x80) need = 1;
        else if ((lead & 0xE0) == 0xC0) need = 2;
        else if ((lead & 0xF0) == 0xE0) need = 3;
        else if ((lead & 0xF8) == 0xF0) need = 4;
        else return std::nullopt;
        if (i + need > bytes.size()) return std::nullopt;
        for (std::size_t k = 1; k < need; ++k) {
            if ((static_cast<unsigned char>(bytes[i + k]) & 0xC0) != 0x80) return std::nullopt;
        }
        i += need;
    }
    return bytes;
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

int hexValue(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool hex4(const std::string &text, std::size_t at, int &value) {
    if (at + 4 > text.size()) return false;
    value = 0;
    for (int i = 0; i < 4; ++i) {
        const int digit = hexValue(text[at + static_cast<std::size_t>(i)]);
        if (digit < 0) return false;
        value = (value << 4) | digit;
    }
    return true;
}

// editjson::parseJson turns \u00e9 into '?'. Expand those escapes to UTF-8 first
// so the key matches json.loads. Lone surrogates use the same 3-byte pattern.
std::string expandUnicodeEscapes(const std::string &text) {
    std::string out;
    out.reserve(text.size());
    bool inString = false;
    for (std::size_t i = 0; i < text.size();) {
        const char c = text[i];
        if (!inString) {
            if (c == '"') inString = true;
            out.push_back(c);
            ++i;
            continue;
        }
        if (c == '"') {
            inString = false;
            out.push_back(c);
            ++i;
            continue;
        }
        if (c != '\\') {
            out.push_back(c);
            ++i;
            continue;
        }
        int unit = 0;
        if (i + 1 < text.size() && text[i + 1] == 'u' && hex4(text, i + 2, unit)) {
            i += 6;
            std::uint32_t cp = static_cast<std::uint32_t>(unit);
            int low = 0;
            if (cp >= 0xD800 && cp <= 0xDBFF && i + 6 <= text.size() && text[i] == '\\' && text[i + 1] == 'u' &&
                hex4(text, i + 2, low) && low >= 0xDC00 && low <= 0xDFFF) {
                cp = 0x10000u + ((cp - 0xD800u) << 10) + static_cast<std::uint32_t>(low - 0xDC00);
                i += 6;
            }
            appendUtf8(out, cp);
            continue;
        }
        out.push_back('\\');
        ++i;
        if (i < text.size()) {
            out.push_back(text[i]);
            ++i;
        }
    }
    return out;
}

double pythonFloatString(const std::string &text) {
    std::size_t begin = 0;
    std::size_t end = text.size();
    while (begin < end && std::isspace(static_cast<unsigned char>(text[begin]))) ++begin;
    while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1]))) --end;
    std::string body = text.substr(begin, end - begin);
    std::string lower = body;
    for (char &c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (lower == "nan") return std::numeric_limits<double>::quiet_NaN();
    if (lower == "inf" || lower == "infinity" || lower == "+inf" || lower == "+infinity")
        return std::numeric_limits<double>::infinity();
    if (lower == "-inf" || lower == "-infinity") return -std::numeric_limits<double>::infinity();
    std::string plain;
    plain.reserve(body.size());
    for (std::size_t i = 0; i < body.size(); ++i) {
        if (body[i] != '_') {
            plain.push_back(body[i]);
            continue;
        }
        if (i == 0 || i + 1 == body.size() || !std::isdigit(static_cast<unsigned char>(body[i - 1])) ||
            !std::isdigit(static_cast<unsigned char>(body[i + 1]))) {
            throw std::invalid_argument("float");
        }
    }
    std::size_t used = 0;
    try {
        const double value = std::stod(plain, &used);
        if (used != plain.size()) throw std::invalid_argument("float");
        return value;
    } catch (const std::out_of_range &) {
        return (!plain.empty() && plain[0] == '-') ? -std::numeric_limits<double>::infinity()
                                                    : std::numeric_limits<double>::infinity();
    }
}

double asFloat(const fpk::editjson::Json &value) {
    using fpk::editjson::Json;
    if (value.type == Json::Type::Number) return value.n;
    if (value.type == Json::Type::Bool) return value.b ? 1.0 : 0.0;
    if (value.type == Json::Type::String) return pythonFloatString(value.s);
    throw std::invalid_argument("float");
}

bool versionIsStore(const fpk::editjson::Json &payload) {
    const fpk::editjson::Json *version = payload.find("version");
    if (!version) return false;
    // True == 1 in Python. False == 1 is false. 1.0 == 1 is true. "1" == 1 is false.
    if (version->type == fpk::editjson::Json::Type::Bool) return version->b;
    if (version->type == fpk::editjson::Json::Type::Number) return version->n == static_cast<double>(kStoreVersion);
    return false;
}

void load() {
    if (gKnownLoaded) return;
    // storePath can throw NOT-PORTED. Do not cache that as an empty store.
    const std::filesystem::path path = storePath();
    gKnownLoaded = true;
    gKnown.clear();
    const std::optional<std::string> text = readUtf8(path);
    if (!text) return;
    fpk::editjson::Json payload;
    try {
        payload = fpk::editjson::parseJson(expandUnicodeEscapes(*text));
    } catch (const std::runtime_error &) {
        // JSONDecodeError is a ValueError. The whole store is then empty.
        return;
    }
    if (payload.type != fpk::editjson::Json::Type::Object || !versionIsStore(payload)) return;
    const fpk::editjson::Json *rows = payload.find("cameras");
    if (!rows) return;
    if (rows->type != fpk::editjson::Json::Type::Object) return;
    if (rows->o.empty()) return;
    std::vector<std::pair<std::string, double>> parsed;
    try {
        for (const auto &item : rows->o) parsed.emplace_back(item.first, asFloat(item.second));
    } catch (const std::invalid_argument &) {
        return;
    } catch (const std::out_of_range &) {
        return;
    }
    gKnown = std::move(parsed);
}

std::string nativeNewlines(const std::string &text) {
#ifdef _WIN32
    std::string out;
    out.reserve(text.size() + 8);
    for (char c : text) {
        if (c == '\n') out += "\r\n";
        else out.push_back(c);
    }
    return out;
#else
    return text;
#endif
}

bool replaceFile(const std::filesystem::path &from, const std::filesystem::path &to) {
#ifdef _WIN32
    const std::wstring source = from.wstring();
    const std::wstring dest = to.wstring();
    return MoveFileExW(source.c_str(), dest.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
    std::error_code ec;
    std::filesystem::rename(from, to, ec);
    return !ec;
#endif
}

void rememberUnlocked(const std::string &camera, double value) {
    load();
    bool replaced = false;
    for (auto &row : gKnown) {
        if (row.first == camera) {
            row.second = value;
            replaced = true;
            break;
        }
    }
    if (!replaced) gKnown.emplace_back(camera, value);
    const std::filesystem::path path = storePath();
    try {
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
        if (ec) return;
        std::filesystem::path temp = path;
        temp.replace_extension("." + std::to_string(processId()) + ".tmp");
        fpk::editjson::Json root;
        root.type = fpk::editjson::Json::Type::Object;
        root.o.emplace_back("version", jsonInt(kStoreVersion));
        fpk::editjson::Json cameras;
        cameras.type = fpk::editjson::Json::Type::Object;
        for (const auto &row : gKnown) cameras.o.emplace_back(row.first, jsonFloat(row.second));
        root.o.emplace_back("cameras", std::move(cameras));
        // json.dumps is inside the Python try, but only OSError is caught.
        // A dumps failure must surface; it is not a disk error.
        const std::string dumped = nativeNewlines(jsonDumps(root, 1));
        {
            std::ofstream out(temp, std::ios::binary | std::ios::trunc);
            if (!out) return;
            out.write(dumped.data(), static_cast<std::streamsize>(dumped.size()));
            if (!out) return;
        }
        if (!replaceFile(temp, path)) return;
    } catch (const std::filesystem::filesystem_error &) {
        // OSError: the desktop logs and keeps the memory copy.
    }
}

std::filesystem::path makeTempDir() {
    static std::atomic<int> seq{0};
    const std::filesystem::path root = std::filesystem::temp_directory_path();
    for (int attempt = 0; attempt < 100; ++attempt) {
        const auto dir = root / ("fs_dng_" + std::to_string(processId()) + "_" + std::to_string(seq.fetch_add(1)));
        std::error_code ec;
        if (std::filesystem::create_directory(dir, ec)) return dir;
    }
    throw std::runtime_error("mkdtemp");
}

bool dngName(const std::string &name) {
    const auto dot = name.rfind('.');
    if (dot == std::string::npos || dot == 0) return false;
    std::string ext = name.substr(dot);
#ifdef _WIN32
    for (char &c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
#endif
    return ext == ".dng";
}

std::optional<std::filesystem::path> firstDng(const std::filesystem::path &folder) {
    std::error_code ec;
    std::filesystem::directory_iterator it(folder, ec);
    if (ec) return std::nullopt;
    const std::filesystem::directory_iterator end;
    for (; it != end; it.increment(ec)) {
        if (ec) return std::nullopt;
        if (dngName(it->path().filename().string())) return it->path();
    }
    return std::nullopt;
}

#ifdef _WIN32
std::wstring list2cmdlineWide(const std::vector<std::wstring> &args) {
    std::wstring result;
    for (const std::wstring &arg : args) {
        if (!result.empty()) result.push_back(L' ');
        const bool needQuote = arg.empty() || arg.find(L' ') != std::wstring::npos || arg.find(L'\t') != std::wstring::npos;
        std::wstring slashes;
        if (needQuote) result.push_back(L'"');
        for (wchar_t c : arg) {
            if (c == L'\\') {
                slashes.push_back(c);
            } else if (c == L'"') {
                result.append(slashes.size() * 2, L'\\');
                slashes.clear();
                result += L"\\\"";
            } else {
                result += slashes;
                slashes.clear();
                result.push_back(c);
            }
        }
        result += slashes;
        if (needQuote) {
            result += slashes;
            result.push_back(L'"');
        }
    }
    return result;
}

bool runConverter(const std::string &converter, const std::filesystem::path &folder, const std::string &path) {
    const std::wstring command = list2cmdlineWide({std::filesystem::path(converter).wstring(), L"-c", L"-p0", L"-d",
                                                    folder.wstring(), std::filesystem::path(path).wstring()});
    std::vector<wchar_t> wide(command.begin(), command.end());
    wide.push_back(L'\0');
    SECURITY_ATTRIBUTES inherit;
    inherit.nLength = sizeof inherit;
    inherit.lpSecurityDescriptor = nullptr;
    inherit.bInheritHandle = TRUE;
    HANDLE nul = CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit,
                             OPEN_EXISTING, 0, nullptr);
    if (nul == INVALID_HANDLE_VALUE) return false;
    STARTUPINFOW startup;
    std::memset(&startup, 0, sizeof startup);
    startup.cb = sizeof startup;
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = nul;
    startup.hStdOutput = nul;
    startup.hStdError = nul;
    PROCESS_INFORMATION process;
    std::memset(&process, 0, sizeof process);
    const BOOL started =
        CreateProcessW(nullptr, wide.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process);
    CloseHandle(nul);
    if (!started) return false;
    const DWORD waited = WaitForSingleObject(process.hProcess, static_cast<DWORD>(kConvertTimeoutSec) * 1000u);
    if (waited == WAIT_TIMEOUT) {
        TerminateProcess(process.hProcess, 1);
        WaitForSingleObject(process.hProcess, INFINITE);
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
        return false;
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return waited == WAIT_OBJECT_0;
}
#else
bool runConverter(const std::string &converter, const std::filesystem::path &folder, const std::string &path) {
    std::string program = converter;
    std::string flagC = "-c";
    std::string flagP = "-p0";
    std::string flagD = "-d";
    std::string folderText = folder.string();
    std::string fileText = path;
    char *argv[] = {program.data(), flagC.data(), flagP.data(), flagD.data(), folderText.data(), fileText.data(), nullptr};
    posix_spawn_file_actions_t actions;
    if (posix_spawn_file_actions_init(&actions) != 0) return false;
    const int devnull = ::open("/dev/null", O_RDWR);
    if (devnull < 0) {
        posix_spawn_file_actions_destroy(&actions);
        return false;
    }
    posix_spawn_file_actions_adddup2(&actions, devnull, 0);
    posix_spawn_file_actions_adddup2(&actions, devnull, 1);
    posix_spawn_file_actions_adddup2(&actions, devnull, 2);
    posix_spawn_file_actions_addclose(&actions, devnull);
    pid_t pid = 0;
    const int spawned = posix_spawn(&pid, program.c_str(), &actions, nullptr, argv, environ);
    posix_spawn_file_actions_destroy(&actions);
    ::close(devnull);
    if (spawned != 0) return false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(kConvertTimeoutSec);
    for (;;) {
        int status = 0;
        const pid_t done = ::waitpid(pid, &status, WNOHANG);
        if (done == pid) return true;
        if (done < 0 && errno != EINTR) return false;
        if (std::chrono::steady_clock::now() >= deadline) {
            ::kill(pid, SIGKILL);
            ::waitpid(pid, &status, 0);
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
}
#endif

std::optional<double> convertedBaseline(const std::string &path, const std::string &converter) {
    std::filesystem::path folder;
    try {
        folder = makeTempDir();
    } catch (const std::exception &) {
        return std::nullopt;
    }
    struct Cleaner {
        std::filesystem::path folder;
        ~Cleaner() {
            std::error_code ec;
            std::filesystem::remove_all(folder, ec);
        }
    } cleaner{folder};
    try {
        if (!runConverter(converter, folder, path)) return std::nullopt;
        const std::optional<std::filesystem::path> produced = firstDng(folder);
        if (!produced) return std::nullopt;
        return dngBaseline(produced->string());
    } catch (const std::filesystem::filesystem_error &) {
        return std::nullopt;
    }
}

}  // namespace

std::optional<double> dngBaseline(const std::string &path) {
    Ifd0 ifd;
    try {
        const std::optional<std::vector<std::uint8_t>> head = readFile(path, kDngHeadBytes);
        if (!head) return std::nullopt;
        try {
            ifd = readIfd0(*head);
        } catch (const ProfileError &) {
            const std::optional<std::vector<std::uint8_t>> all = readFile(path, std::nullopt);
            if (!all) return std::nullopt;
            ifd = readIfd0(*all);
        }
    } catch (const ProfileError &) {
        return std::nullopt;
    }
    const IfdEntry *entry = nullptr;
    const auto found = ifd.entries.find(kTagBaselineExposure);
    if (found != ifd.entries.end()) entry = &found->second;
    const std::optional<std::vector<double>> values = tagNumbers(ifd.endian, entry);
    if (!values || values->empty()) return std::nullopt;
    return (*values)[0];
}

std::optional<std::string> converterPath() {
    std::vector<std::filesystem::path> candidates;
    const std::string overridePath = envOrEmpty("FRAMESPIK_DNG_CONVERTER");
    if (!overridePath.empty()) candidates.emplace_back(overridePath);
#ifdef _WIN32
    for (const char *name : {"PROGRAMFILES", "PROGRAMFILES(X86)"}) {
        const std::string base = envOrEmpty(name);
        if (!base.empty()) {
            candidates.push_back(std::filesystem::path(base) / "Adobe" / "Adobe DNG Converter" / "Adobe DNG Converter.exe");
        }
    }
#elif defined(__APPLE__)
    candidates.emplace_back("/Applications/Adobe DNG Converter.app/Contents/MacOS/Adobe DNG Converter");
#endif
    for (const std::filesystem::path &path : candidates) {
        if (isFile(path)) return path.string();
    }
    return std::nullopt;
}

void warm(const std::vector<std::string> &paths) {
    std::unordered_set<std::string> seen;
    for (const std::string &path : paths) {
        const std::string suffix = suffixLower(path);
        if (!isRawExt(path) || suffix == ".dng") continue;
        try {
            const fpk::img::ExifFields exif = fpk::img::readExif(path);
            std::string camera;
            if (exif.camera && !exif.camera->empty()) camera = *exif.camera;
            if (seen.count(camera)) continue;
            seen.insert(camera);
            baselineExposure(path, camera);
        } catch (const std::exception &) {
        }
    }
}

void warmInBackground(const std::vector<std::string> &paths) {
    std::vector<std::string> raws;
    for (const std::string &path : paths) {
        if (suffixLower(path) != ".dng") raws.push_back(path);
    }
    if (raws.empty()) return;
    {
        std::lock_guard<std::mutex> lock(gWarmMu);
        gWarmLeft.fetch_add(1);
    }
    std::thread([raws = std::move(raws)]() {
        warm(raws);
        std::lock_guard<std::mutex> lock(gWarmMu);
        if (gWarmLeft.fetch_sub(1) == 1) gWarmCv.notify_all();
    }).detach();
}

void joinWarmThreads() {
    std::unique_lock<std::mutex> lock(gWarmMu);
    gWarmCv.wait(lock, [] { return gWarmLeft.load() == 0; });
}

double baselineExposure(const std::string &path, const std::string &camera) {
    if (suffixLower(path) == ".dng") {
        const std::optional<double> value = dngBaseline(path);
        // `dng_baseline(path) or 0.0`: None and 0.0 (including -0.0) become 0.0.
        if (!value || *value == 0.0) return 0.0;
        return *value;
    }
    std::string key = pyStrip(camera);
    if (key.empty()) key = "unknown";
    {
        std::lock_guard<std::mutex> lock(gLock);
        load();
        for (const auto &row : gKnown) {
            if (row.first == key) return row.second;
        }
    }
    const std::optional<std::string> converter = converterPath();
    if (!converter) return 0.0;
    const std::optional<double> value = convertedBaseline(path, *converter);
    if (!value) return 0.0;
    {
        std::lock_guard<std::mutex> lock(gLock);
        rememberUnlocked(key, *value);
    }
    return *value;
}

void remember(const std::string &camera, double value) {
    std::lock_guard<std::mutex> lock(gLock);
    rememberUnlocked(camera, value);
}

}  // namespace fpk::edit
