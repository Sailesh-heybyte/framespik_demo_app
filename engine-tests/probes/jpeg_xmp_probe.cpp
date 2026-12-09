// edit-jpegxmp write <jpeg> <packet> <out> [orientation]
//
// <packet> is a file of UTF-8 bytes, the same bytes as the Python str's encode('utf-8').
// The JPEG at <jpeg> is not modified. <out> receives the bytes write_packet would leave
// in the file. [orientation] is omitted for None; otherwise it is a base-10 integer.
//
// read, pad, and fit match the command engine-tests/probe.cpp already dispatches, so
// that file can drop its edit-jpegxmp branch and this registration still serves them.
#include "registry.h"

#include "jpeg_xmp.h"

#include <fstream>
#include <optional>
#include <stdexcept>
#include <string>

namespace {

std::string readFile(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("could not read " + path);
    std::string bytes{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    if (in.bad()) throw std::runtime_error("could not read " + path);
    return bytes;
}

void copyFile(const std::string &from, const std::string &to) {
    std::ifstream in(from, std::ios::binary);
    if (!in) throw std::runtime_error("could not read " + from);
    std::ofstream out(to, std::ios::binary | std::ios::trunc);
    if (!out) throw std::runtime_error("could not write " + to);
    out << in.rdbuf();
    if (in.bad() || out.fail()) throw std::runtime_error("could not copy " + from);
}

// ASCII form of Python int() for the orientation argument: surrounding ASCII
// whitespace, an optional sign, then digits. A value outside int is not in 1..8,
// so it is reported as 0, which write_packet also does not apply.
int parsePyInt(const char *text) {
    const std::string raw = text ? text : "";
    std::size_t begin = 0;
    std::size_t end = raw.size();
    auto space = [](unsigned char c) {
        return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
    };
    while (begin < end && space(static_cast<unsigned char>(raw[begin]))) ++begin;
    while (end > begin && space(static_cast<unsigned char>(raw[end - 1]))) --end;
    auto bad = [&]() {
        throw std::runtime_error("ValueError: invalid literal for int() with base 10: '" + raw + "'");
    };
    if (begin >= end) bad();
    int sign = 1;
    if (raw[begin] == '+' || raw[begin] == '-') {
        if (raw[begin] == '-') sign = -1;
        ++begin;
    }
    if (begin >= end) bad();
    long long value = 0;
    for (std::size_t i = begin; i < end; ++i) {
        const unsigned char c = static_cast<unsigned char>(raw[i]);
        if (c < '0' || c > '9') bad();
        const int digit = c - '0';
        if (value > (9223372036854775807LL - digit) / 10) return 0;
        value = value * 10 + digit;
    }
    value *= sign;
    if (value > 2147483647LL || value < -2147483647LL) return value < 0 ? -1 : 0;
    return static_cast<int>(value);
}

void writeOut(const char *jpeg, const char *packetPath, const char *out, const char *orientationText) {
    const std::string packet = readFile(packetPath);
    std::optional<int> orientation;
    if (orientationText) orientation = parsePyInt(orientationText);
    if (std::string(jpeg) != out) copyFile(jpeg, out);
    fpk::edit::writePacket(out, packet, orientation);
}

}  // namespace

int editJpegXmp(int argc, char **argv) {
    if (argc < 3) throw std::runtime_error("edit-jpegxmp write <jpeg> <packet> <out> [orientation]");
    const std::string which = argv[2];
    if (which == "write") {
        if (argc < 6 || argc > 7) throw std::runtime_error("edit-jpegxmp write <jpeg> <packet> <out> [orientation]");
        writeOut(argv[3], argv[4], argv[5], argc == 7 ? argv[6] : nullptr);
        return 0;
    }
    if (argc < 4) throw std::runtime_error("edit-jpegxmp read|pad|fit <file>");
    if (which == "read") {
        std::printf("%s", fpk::edit::readJpegPacket(argv[3]).c_str());
        return 0;
    }
    if (which == "embeds") {
        std::printf("%d\n", fpk::edit::embedsXmp(argv[3]) ? 1 : 0);
        return 0;
    }
    const std::string packet = readFile(argv[3]);
    if (which == "pad") {
        std::printf("%s", fpk::edit::withoutPadding(packet).c_str());
        return 0;
    }
    if (which == "fit") {
        const auto fitted = fpk::edit::jpegFitPacket(packet);
        for (unsigned char byte : fitted) std::printf("%02x", byte);
        std::printf("\n");
        return 0;
    }
    throw std::runtime_error("edit-jpegxmp write <jpeg> <packet> <out> [orientation]");
}

FPK_PROBE("edit-jpegxmp", editJpegXmp);
