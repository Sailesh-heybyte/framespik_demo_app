// fpk_probe edit-raw <cr3> <out.png> [look] [maxEdge|none] [temperature|none] [tint|none]
//
// Defaults match develop(): look color, max_edge None, temperature None, tint None.
// A number may be decimal or hex: plus 16 little-endian float64 digits.
//
// stdout is "none" when develop returns None. Otherwise the PNG is the RGB
// picture and stdout is:
//   profile <utf-8 hex of the profile name>
//   as_shot <temperature hex> <tint hex>
//   used <temperature hex> <tint hex>

#include "io.h"
#include "pipeline.h"
#include "registry.h"

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

namespace {

int fromHex(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

double parseF64(const std::string &text) {
    std::string hex = text;
    if (hex.size() > 4 && hex.compare(0, 4, "hex:") == 0) hex = hex.substr(4);
    if (hex.size() == 16) {
        std::uint64_t bits = 0;
        bool digits = true;
        for (int i = 0; i < 8; ++i) {
            const int hi = fromHex(hex[static_cast<std::size_t>(i) * 2]);
            const int lo = fromHex(hex[static_cast<std::size_t>(i) * 2 + 1]);
            if (hi < 0 || lo < 0) {
                digits = false;
                break;
            }
            bits |= static_cast<std::uint64_t>((hi << 4) | lo) << (8 * i);
        }
        if (digits) {
            double value = 0;
            std::memcpy(&value, &bits, sizeof value);
            return value;
        }
    }
    char *end = nullptr;
    const double value = std::strtod(text.c_str(), &end);
    if (end == text.c_str() || (end && *end != '\0')) throw std::runtime_error("temperature is not a float");
    return value;
}

std::optional<double> parseOptionalFloat(const char *text) {
    if (std::strcmp(text, "none") == 0) return std::nullopt;
    return parseF64(text);
}

std::optional<int> parseMaxEdge(const char *text) {
    if (std::strcmp(text, "none") == 0) return std::nullopt;
    char *end = nullptr;
    const long value = std::strtol(text, &end, 10);
    if (end == text || (end && *end != '\0')) throw std::runtime_error("max_edge is not an int");
    return static_cast<int>(value);
}

void writeHexBytes(std::ostream &out, const std::string &text) {
    static const char kDigits[] = "0123456789abcdef";
    for (unsigned char c : text) {
        out << kDigits[c >> 4] << kDigits[c & 0x0f];
    }
}

void usage() {
    std::cerr << "edit-raw <cr3> <out.png> [look] [maxEdge|none] [temperature|none] [tint|none]\n";
}

}  // namespace

int editRaw(int argc, char **argv) {
    try {
        if (argc != 4 && argc != 5 && argc != 6 && argc != 8) {
            usage();
            return 2;
        }
        const char *look = "color";
        std::optional<int> maxEdge;
        std::optional<double> temperature;
        std::optional<double> tint;
        if (argc >= 5) look = argv[4];
        if (argc >= 6) maxEdge = parseMaxEdge(argv[5]);
        if (argc == 8) {
            temperature = parseOptionalFloat(argv[6]);
            tint = parseOptionalFloat(argv[7]);
        }
        const std::optional<fpk::edit::camera_raw::Development> developed =
            fpk::edit::camera_raw::develop(argv[2], look, maxEdge, temperature, tint);
        if (!developed) {
            std::cout << "none\n";
            return 0;
        }
        const std::vector<std::uint8_t> packed = developed->image.packed();
        const int width = developed->image.width();
        const int height = developed->image.height();
        if (packed.size() != static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 3u)
            throw std::runtime_error("developed image is not packed RGB");
        cv::Mat rgb(height, width, CV_8UC3);
        if (!packed.empty()) std::memcpy(rgb.data, packed.data(), packed.size());
        fpk::probe::writePng(argv[3], rgb);
        std::cout << "profile ";
        writeHexBytes(std::cout, developed->cameraProfile);
        std::cout << "\nas_shot " << fpk::probe::hexFloat64(developed->asShotTemperature) << ' '
                  << fpk::probe::hexFloat64(developed->asShotTint) << "\nused "
                  << fpk::probe::hexFloat64(developed->temperature) << ' ' << fpk::probe::hexFloat64(developed->tint)
                  << '\n';
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}

FPK_PROBE("edit-raw", editRaw);
