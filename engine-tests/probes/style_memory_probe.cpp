// fpk_probe edit-style_memory load|summary|learn|batch|cache
//
//   edit-style_memory load <root|->
//   edit-style_memory summary <root|->
//   edit-style_memory learn <root|-> <photoId> <features.json> <light> <gaps.json> <source>
//   edit-style_memory batch <root|-> <photoId> <features.json> <light> <gaps.json> <source>
//   edit-style_memory cache <root> <before.json> <after.json>
//
// "-" is Python None. batch prints dumps(load) and dumps(summary) after learn.
// cache copies before.json onto edit-style.json, loads, overwrites with after.json,
// puts the previous modified time back, and loads again. Each JSON result is one line.
#ifndef _WIN32
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#endif
#include "registry.h"

#include "pending/pyjson_api.h"
#include "style_memory.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <optional>
#include <stdexcept>
#include <string>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#endif

namespace {

std::string readBytes(const char *path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error(std::string("could not read ") + path);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

void writeBytes(const std::filesystem::path &path, const std::string &bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) throw std::runtime_error("could not write " + path.string());
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    if (!out) throw std::runtime_error("could not write " + path.string());
}

void printJson(const fpk::editjson::Json &value) {
    const std::string text = fpk::edit::jsonDumps(value, -1);
    std::fwrite(text.data(), 1, text.size(), stdout);
    std::fputc('\n', stdout);
}

std::optional<std::string> rootOf(const char *text) {
    if (std::string(text) == "-") return std::nullopt;
    return std::string(text);
}

#ifdef _WIN32
struct SavedTime {
    FILETIME ft;
};

SavedTime savedTime(const std::filesystem::path &path) {
    WIN32_FILE_ATTRIBUTE_DATA data;
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data))
        throw std::runtime_error("could not stat " + path.string());
    return SavedTime{data.ftLastWriteTime};
}

void restoreTime(const std::filesystem::path &path, const SavedTime &saved) {
    const HANDLE file = CreateFileW(path.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                    nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) throw std::runtime_error("could not open " + path.string());
    const BOOL ok = SetFileTime(file, nullptr, nullptr, &saved.ft);
    CloseHandle(file);
    if (!ok) throw std::runtime_error("could not restore mtime " + path.string());
}
#else
struct SavedTime {
    struct timespec spec;
};

SavedTime savedTime(const std::filesystem::path &path) {
    struct stat buf;
    if (::stat(path.c_str(), &buf) != 0) throw std::runtime_error("could not stat " + path.string());
    SavedTime saved;
#if defined(__APPLE__)
    saved.spec = buf.st_mtimespec;
#else
    saved.spec = buf.st_mtim;
#endif
    return saved;
}

void restoreTime(const std::filesystem::path &path, const SavedTime &saved) {
    struct timespec times[2];
    times[0] = saved.spec;
    times[1] = saved.spec;
    if (::utimensat(AT_FDCWD, path.c_str(), times, 0) != 0) throw std::runtime_error("could not restore mtime " + path.string());
}
#endif

}  // namespace

int styleMemoryProbe(int argc, char **argv) {
    if (argc < 3) throw std::runtime_error("edit-style_memory load|summary|learn|batch|cache ...");
    const std::string op(argv[2]);
    if (op == "load" || op == "summary") {
        if (argc < 4) throw std::runtime_error("edit-style_memory " + op + " <root|->");
        const auto root = rootOf(argv[3]);
        printJson(op == "load" ? fpk::edit::styleLoad(root) : fpk::edit::summary(root));
        return 0;
    }
    if (op == "learn" || op == "batch") {
        if (argc < 9)
            throw std::runtime_error("edit-style_memory " + op + " <root|-> <photoId> <features.json> <light> <gaps.json> <source>");
        const auto root = rootOf(argv[3]);
        const auto features = fpk::edit::styleLoads(readBytes(argv[5]));
        const auto gaps = fpk::edit::styleLoads(readBytes(argv[7]));
        fpk::edit::learn(root, argv[4], features, argv[6], gaps, argv[8]);
        if (op == "batch") {
            printJson(fpk::edit::styleLoad(root));
            printJson(fpk::edit::summary(root));
        }
        return 0;
    }
    if (op == "cache") {
        if (argc < 6) throw std::runtime_error("edit-style_memory cache <root> <before.json> <after.json>");
        const auto root = std::optional<std::string>(std::string(argv[3]));
        const std::filesystem::path dest = std::filesystem::path(*root) / "edit-style.json";
        writeBytes(dest, readBytes(argv[4]));
        const fpk::editjson::Json first = fpk::edit::styleLoad(root);
        const SavedTime when = savedTime(dest);
        writeBytes(dest, readBytes(argv[5]));
        restoreTime(dest, when);
        const fpk::editjson::Json second = fpk::edit::styleLoad(root);
        printJson(first);
        printJson(second);
        return 0;
    }
    throw std::runtime_error("edit-style_memory load|summary|learn|batch|cache");
}

FPK_PROBE("edit-style_memory", styleMemoryProbe);
