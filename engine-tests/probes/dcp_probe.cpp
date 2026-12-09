// edit-dcp: parse and find the same camera profiles the desktop dcp.py reads.
#include "registry.h"
#include "io.h"

#include "dcp.h"

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace {

int hexValue(char ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

std::string fromHex(const std::string &text) {
    if (text.size() % 2 != 0) throw std::runtime_error("odd hex");
    std::string out(text.size() / 2, '\0');
    for (std::size_t i = 0; i < out.size(); ++i) {
        const int hi = hexValue(text[i * 2]);
        const int lo = hexValue(text[i * 2 + 1]);
        if (hi < 0 || lo < 0) throw std::runtime_error("bad hex");
        out[i] = static_cast<char>((hi << 4) | lo);
    }
    return out;
}

std::string toHex(const std::string &text) {
    static const char *digits = "0123456789abcdef";
    std::string out(text.size() * 2, '\0');
    for (std::size_t i = 0; i < text.size(); ++i) {
        const unsigned char byte = static_cast<unsigned char>(text[i]);
        out[i * 2] = digits[byte >> 4];
        out[i * 2 + 1] = digits[byte & 0x0f];
    }
    return out;
}

std::string textToken(const std::string &text) { return text.empty() ? "." : toHex(text); }

std::string bytesToken(const std::vector<std::uint8_t> &bytes) {
    if (bytes.empty()) return ".";
    static const char *digits = "0123456789abcdef";
    std::string out(bytes.size() * 2, '\0');
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        out[i * 2] = digits[bytes[i] >> 4];
        out[i * 2 + 1] = digits[bytes[i] & 0x0f];
    }
    return out;
}

std::string f64Token(const std::vector<double> &values) {
    if (values.empty()) return ".";
    std::string out;
    fpk::probe::appendFloat64Hex(out, values.data(), values.size());
    return out;
}

std::string f64Token(const double *values, std::size_t count) {
    std::string out;
    fpk::probe::appendFloat64Hex(out, values, count);
    return out;
}

#ifdef _WIN32
std::filesystem::path pathArg(const std::string &utf8) {
    // filesystem::path(std::string) is the ANSI code page. The argument is UTF-8.
    const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), static_cast<int>(utf8.size()),
                                      nullptr, 0);
    if (n <= 0) throw std::runtime_error("NOT-PORTED: path is not UTF-8");
    std::wstring wide(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), static_cast<int>(utf8.size()), wide.data(), n);
    return std::filesystem::path(wide);
}
#else
std::filesystem::path pathArg(const std::string &utf8) { return std::filesystem::path(utf8); }
#endif

std::filesystem::path pathHex(const char *hex) { return pathArg(fromHex(hex)); }

std::optional<fpk::edit::Matrix9> matrixArg(const std::string &text) {
    if (text == "-") return std::nullopt;
    const std::string raw = fromHex(text);
    if (raw.size() != sizeof(double) * 9) throw std::runtime_error("matrix hex is not 9 float64 values");
    fpk::edit::Matrix9 matrix{};
    for (int i = 0; i < 9; ++i) {
        const auto *bytes = reinterpret_cast<const unsigned char *>(raw.data() + static_cast<std::size_t>(i) * 8);
        std::uint64_t bits = 0;
        for (int b = 0; b < 8; ++b) bits |= static_cast<std::uint64_t>(bytes[b]) << (8 * b);
        double value = 0;
        std::memcpy(&value, &bits, sizeof value);
        matrix[static_cast<std::size_t>(i)] = value;
    }
    return matrix;
}

void dumpProfile(const fpk::edit::CameraProfile &profile, const fpk::edit::Ifd0 *ifd) {
    std::cout << "PROFILE\n";
    if (ifd != nullptr) {
        std::cout << "E " << ifd->endian << "\n";
        for (const auto &item : ifd->entries) {
            const fpk::edit::IfdEntry &entry = item.second;
            const std::optional<std::vector<double>> numbers = fpk::edit::tagNumbers(ifd->endian, &entry);
            std::cout << "T " << item.first << ' ' << entry.kind << ' ' << entry.items << ' ' << bytesToken(entry.payload)
                      << ' ' << (numbers ? f64Token(*numbers) : "-") << "\n";
        }
    }
    std::cout << "path " << (profile.path ? textToken(fpk::edit::pythonPathString(*profile.path)) : "-") << "\n";
    std::cout << "camera " << textToken(profile.cameraModel) << "\n";
    std::cout << "name " << textToken(profile.name) << "\n";
    std::cout << "i1 " << profile.illuminant1 << "\n";
    std::cout << "i2 " << profile.illuminant2 << "\n";
    std::cout << "dual " << (profile.dualIlluminant() ? 1 : 0) << "\n";
    std::cout << "c1 " << (profile.colorMatrix1 ? f64Token(profile.colorMatrix1->data(), 9) : "-") << "\n";
    std::cout << "c2 " << (profile.colorMatrix2 ? f64Token(profile.colorMatrix2->data(), 9) : "-") << "\n";
    std::cout << "f1 " << (profile.forwardMatrix1 ? f64Token(profile.forwardMatrix1->data(), 9) : "-") << "\n";
    std::cout << "f2 " << (profile.forwardMatrix2 ? f64Token(profile.forwardMatrix2->data(), 9) : "-") << "\n";
    std::cout << "offset " << f64Token(&profile.baselineExposureOffset, 1) << "\n";
    std::cout << "black " << profile.defaultBlackRender << "\n";
    std::cout << "curve " << (profile.toneCurve ? f64Token(*profile.toneCurve) : "-") << "\n";
    auto table = [](const char *label, const std::optional<fpk::edit::LookTable> &look) {
        if (!look) {
            std::cout << label << " -\n";
            return;
        }
        std::string deltas;
        fpk::probe::appendFloat32Hex(deltas, look->deltas.data(), look->deltas.size());
        std::cout << label << ' ' << look->hueDivisions << ' ' << look->satDivisions << ' ' << look->valDivisions << ' '
                  << (look->srgbEncoded ? 1 : 0) << ' ' << fpk::probe::hexFloat64(look->minAmount) << ' '
                  << fpk::probe::hexFloat64(look->maxAmount) << ' ' << (deltas.empty() ? "." : deltas) << "\n";
    };
    table("hue1", profile.hueSatMap1);
    table("hue2", profile.hueSatMap2);
    table("look", profile.lookTable);
    std::cout << "END\n";
}

void dumpFound(const std::optional<fpk::edit::CameraProfile> &profile) {
    std::cout << "RESULT\n";
    if (!profile) std::cout << "NONE\n";
    else dumpProfile(*profile, nullptr);
}

std::vector<std::uint8_t> readAll(const std::filesystem::path &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("could not read camera profile");
    in.seekg(0, std::ios::end);
    const std::streamoff length = in.tellg();
    if (length < 0) throw std::runtime_error("could not read camera profile");
    in.seekg(0);
    std::vector<std::uint8_t> data(static_cast<std::size_t>(length));
    if (length > 0 && !in.read(reinterpret_cast<char *>(data.data()), length)) {
        throw std::runtime_error("could not read camera profile");
    }
    return data;
}

int namesCommand(const char *hex) {
    const std::vector<std::string> names = fpk::edit::cameraNames(fromHex(hex));
    std::cout << "NAMES\n" << names.size() << "\n";
    for (const std::string &name : names) std::cout << textToken(name) << "\n";
    return 0;
}

int parseCommand(const char *hexPath) {
    const std::filesystem::path path = pathHex(hexPath);
    const std::vector<std::uint8_t> data = readAll(path);
    const fpk::edit::Ifd0 ifd = fpk::edit::readIfd0(data);
    const fpk::edit::CameraProfile profile = fpk::edit::parseDcp(data, path);
    dumpProfile(profile, &ifd);
    return 0;
}

int rootsCommand() {
    const std::vector<std::filesystem::path> roots = fpk::edit::profileRoots();
    std::cout << "ROOTS\n" << roots.size() << "\n";
    for (const std::filesystem::path &root : roots) std::cout << textToken(fpk::edit::pythonPathString(root)) << "\n";
    return 0;
}

int findCommand(const char *cameraHex, const char *profileHex, const char *matrixHex) {
    dumpFound(fpk::edit::findProfile(fromHex(cameraHex), fromHex(profileHex), matrixArg(matrixHex)));
    return 0;
}

int loadCacheCommand(const char *hexPath) {
    const std::filesystem::path path = pathHex(hexPath);
    const fpk::edit::CameraProfile first = fpk::edit::loadProfile(path);
    {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        if (!out) throw std::runtime_error("could not rewrite camera profile");
        out << "not a camera profile";
    }
    const fpk::edit::CameraProfile second = fpk::edit::loadProfile(path);
    std::cout << "RESULT\n";
    dumpProfile(first, nullptr);
    std::cout << "RESULT\n";
    dumpProfile(second, nullptr);
    return 0;
}

int cacheNegativeCommand(const char *rootHex, const char *cameraHex, const char *srcHex) {
    const std::filesystem::path root = pathHex(rootHex);
    const std::string camera = fromHex(cameraHex);
    const std::filesystem::path src = pathHex(srcHex);
    dumpFound(fpk::edit::findProfile(camera));
    const std::filesystem::path dest = root / "Adobe Standard" / pathArg(camera + " Adobe Standard.dcp");
    std::filesystem::copy_file(src, dest, std::filesystem::copy_options::overwrite_existing);
    dumpFound(fpk::edit::findProfile(camera));
    return 0;
}

int cacheMatrixCommand(const char *rootHex, const char *cameraHex, const char *m1, const char *m2, const char *srcHex,
                       const char *destHex) {
    const std::filesystem::path root = pathHex(rootHex);
    const std::string camera = fromHex(cameraHex);
    const std::optional<fpk::edit::Matrix9> first = matrixArg(m1);
    const std::optional<fpk::edit::Matrix9> second = matrixArg(m2);
    if (!first || !second) throw std::runtime_error("cache-matrix needs two matrices");
    dumpFound(fpk::edit::findProfile(camera, fpk::edit::STANDARD_NAME, first));
    const std::filesystem::path dest = root / "Adobe Standard" / pathArg(fromHex(destHex));
    std::filesystem::copy_file(pathHex(srcHex), dest, std::filesystem::copy_options::overwrite_existing);
    dumpFound(fpk::edit::findProfile(camera, fpk::edit::STANDARD_NAME, second));
    return 0;
}

}  // namespace

static int editDcp(int argc, char **argv) {
    try {
        if (argc < 3) {
            std::cerr << "usage: fpk_probe edit-dcp names|parse|roots|find|load-cache|cache-negative|cache-matrix ...\n";
            return 2;
        }
        const std::string command = argv[2];
        if (command == "names" && argc == 4) return namesCommand(argv[3]);
        if (command == "parse" && argc == 4) return parseCommand(argv[3]);
        if (command == "roots" && argc == 3) return rootsCommand();
        if (command == "find" && argc == 6) return findCommand(argv[3], argv[4], argv[5]);
        if (command == "load-cache" && argc == 4) return loadCacheCommand(argv[3]);
        if (command == "cache-negative" && argc == 6) return cacheNegativeCommand(argv[3], argv[4], argv[5]);
        if (command == "cache-matrix" && argc == 9)
            return cacheMatrixCommand(argv[3], argv[4], argv[5], argv[6], argv[7], argv[8]);
        std::cerr << "usage: fpk_probe edit-dcp names|parse|roots|find|load-cache|cache-negative|cache-matrix ...\n";
        return 2;
    } catch (const std::exception &ex) {
        std::cout << "ERROR\n" << ex.what() << "\n";
        return 0;
    }
}

FPK_PROBE("edit-dcp", editDcp);
