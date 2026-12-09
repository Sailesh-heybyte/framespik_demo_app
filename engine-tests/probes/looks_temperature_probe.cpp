// fpk_probe edit-looks-temperature constants
// fpk_probe edit-looks-temperature xy-to-temperature <x> <y>
// fpk_probe edit-looks-temperature temperature-to-xy <temperature> <tint>
// fpk_probe edit-looks-temperature raw-look <profile-id>
// fpk_probe edit-looks-temperature raw-looks-get <profile-id>
//
// A number argument is 16 lowercase hex digits, little-endian float64
// (struct.pack('<d', v).hex()), or a decimal accepted by strtod.
// Pairs print as two of those hex words. raw-look prints "none" or the fields
// below. raw-looks-get prints "none" or the RAW_LOOKS name and uuid.

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>

#include "looks.h"
#include "temperature.h"

#include "probes/io.h"
#include "probes/registry.h"

namespace {

int hexNibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool isHex64(const char *text) {
    if (text == nullptr || std::strlen(text) != 16) return false;
    for (int i = 0; i < 16; ++i)
        if (hexNibble(text[i]) < 0) return false;
    return true;
}

double parseDouble(const char *text) {
    if (text == nullptr || text[0] == '\0') throw std::runtime_error("missing number");
    if (isHex64(text)) {
        std::uint64_t bits = 0;
        for (int i = 0; i < 8; ++i) {
            const unsigned byte = static_cast<unsigned>((hexNibble(text[i * 2]) << 4) | hexNibble(text[i * 2 + 1]));
            bits |= static_cast<std::uint64_t>(byte) << (8 * i);
        }
        double value = 0.0;
        std::memcpy(&value, &bits, sizeof value);
        return value;
    }
    char *end = nullptr;
    const double value = std::strtod(text, &end);
    if (end == text || (end && *end != '\0')) throw std::runtime_error(std::string("bad number ") + text);
    return value;
}

void printPair(double a, double b) {
    std::printf("%s %s\n", fpk::probe::hexFloat64(a).c_str(), fpk::probe::hexFloat64(b).c_str());
}

void printLook(const std::optional<fpk::edit::RawLook> &look) {
    if (!look) {
        std::printf("none\n");
        return;
    }
    std::printf("profile %s\n", look->cameraProfile.c_str());
    if (!look->lookTable) {
        std::printf("look 0\n");
    } else {
        const fpk::edit::LookTable &table = *look->lookTable;
        std::printf("look 1\n");
        std::printf("%d %d %d %d\n", table.hueDivisions, table.satDivisions, table.valDivisions, table.srgbEncoded ? 1 : 0);
        std::printf("%s %s\n", fpk::probe::hexFloat64(table.minAmount).c_str(), fpk::probe::hexFloat64(table.maxAmount).c_str());
        std::string hex;
        fpk::probe::appendFloat32Hex(hex, table.deltas.data(), table.deltas.size());
        std::printf("%s\n", hex.c_str());
    }
    if (!look->curve) {
        std::printf("curve 0\n");
    } else {
        std::printf("curve 1\n");
        std::string hex;
        fpk::probe::appendFloat32Hex(hex, look->curve->data(), look->curve->size());
        std::printf("%s\n", hex.c_str());
    }
}

}  // namespace

static int editLooksTemperature(int argc, char **argv) {
    if (argc < 3) {
        std::fprintf(stderr, "edit-looks-temperature constants|xy-to-temperature|temperature-to-xy|raw-look|raw-looks-get\n");
        return 2;
    }
    const std::string op = argv[2];
    if (op == "constants") {
        printPair(fpk::edit::TINT_SCALE, fpk::edit::MIN_TEMPERATURE);
        std::printf("%s\n", fpk::probe::hexFloat64(fpk::edit::MAX_TEMPERATURE).c_str());
        return 0;
    }
    if (op == "xy-to-temperature") {
        if (argc < 5) throw std::runtime_error("xy-to-temperature <x> <y>");
        const std::pair<double, double> out = fpk::edit::xyToTemperature(parseDouble(argv[3]), parseDouble(argv[4]));
        printPair(out.first, out.second);
        return 0;
    }
    if (op == "temperature-to-xy") {
        if (argc < 5) throw std::runtime_error("temperature-to-xy <temperature> <tint>");
        const std::pair<double, double> out = fpk::edit::temperatureToXy(parseDouble(argv[3]), parseDouble(argv[4]));
        printPair(out.first, out.second);
        return 0;
    }
    if (op == "raw-look") {
        if (argc < 4) throw std::runtime_error("raw-look <profile-id>");
        printLook(fpk::edit::rawLook(argv[3]));
        return 0;
    }
    if (op == "raw-looks-get") {
        if (argc < 4) throw std::runtime_error("raw-looks-get <profile-id>");
        const std::pair<std::string, std::string> named = fpk::edit::rawLooksGet(argv[3]);
        if (named.first.empty()) std::printf("none\n");
        else std::printf("name %s\nuuid %s\n", named.first.c_str(), named.second.c_str());
        return 0;
    }
    std::fprintf(stderr, "edit-looks-temperature unknown op %s\n", op.c_str());
    return 2;
}

FPK_PROBE("edit-looks-temperature", editLooksTemperature);
