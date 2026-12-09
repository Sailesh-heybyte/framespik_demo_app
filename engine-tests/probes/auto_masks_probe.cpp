// fpk_probe edit-auto_masks <height> <width> <scene> <light> <face_hex|none> <x,y,w,h;...|->
//
// face_hex is 16 little-endian hex digits, struct.pack('<d', face_light).hex().
// "none" is Python None. "-" is an empty box list.
// Floats on stdout are little-endian float64 hex. rendered and person_box are null.
#include "registry.h"
#include "io.h"

#include "auto_masks.h"

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

int parseInt(const char *text, const char *what) {
    if (text == nullptr || *text == '\0') throw std::runtime_error(std::string("missing ") + what);
    char *end = nullptr;
    const long value = std::strtol(text, &end, 10);
    if (end == text || *end != '\0') throw std::runtime_error(std::string("bad ") + what);
    if (value < static_cast<long>(std::numeric_limits<int>::min()) ||
        value > static_cast<long>(std::numeric_limits<int>::max()))
        throw std::runtime_error(std::string("bad ") + what);
    return static_cast<int>(value);
}

std::optional<double> parseFace(const std::string &text) {
    if (text == "none") return std::nullopt;
    if (text.size() != 16) throw std::runtime_error("face hex");
    std::uint64_t bits = 0;
    for (int i = 0; i < 8; ++i) {
        unsigned byte = 0;
        for (int n = 0; n < 2; ++n) {
            const char c = text[static_cast<std::size_t>(i * 2 + n)];
            unsigned digit = 0;
            if (c >= '0' && c <= '9') digit = static_cast<unsigned>(c - '0');
            else if (c >= 'a' && c <= 'f') digit = static_cast<unsigned>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') digit = static_cast<unsigned>(c - 'A' + 10);
            else throw std::runtime_error("face hex");
            byte = (byte << 4) | digit;
        }
        bits |= static_cast<std::uint64_t>(byte) << (8 * i);
    }
    double value = 0;
    std::memcpy(&value, &bits, sizeof value);
    return value;
}

std::vector<fpk::edit::SubjectBox> parseBoxes(const std::string &text) {
    std::vector<fpk::edit::SubjectBox> boxes;
    if (text == "-") return boxes;
    std::size_t start = 0;
    while (start <= text.size()) {
        std::size_t stop = text.find(';', start);
        if (stop == std::string::npos) stop = text.size();
        const std::string part = text.substr(start, stop - start);
        if (part.empty()) throw std::runtime_error("bad box");
        int fields[4];
        const char *cursor = part.c_str();
        for (int k = 0; k < 4; ++k) {
            char *end = nullptr;
            const long value = std::strtol(cursor, &end, 10);
            if (end == cursor) throw std::runtime_error("bad box");
            if (value < static_cast<long>(std::numeric_limits<int>::min()) ||
                value > static_cast<long>(std::numeric_limits<int>::max()))
                throw std::runtime_error("bad box");
            fields[k] = static_cast<int>(value);
            if (k < 3) {
                if (*end != ',') throw std::runtime_error("bad box");
                cursor = end + 1;
            } else if (*end != '\0') {
                throw std::runtime_error("bad box");
            }
        }
        boxes.push_back(fpk::edit::SubjectBox{fields[0], fields[1], fields[2], fields[3]});
        if (stop == text.size()) break;
        start = stop + 1;
        if (start == text.size()) throw std::runtime_error("bad box");
    }
    return boxes;
}

void printMask(const fpk::edit::SubjectMask &mask) {
    std::cout << "name " << mask.name << '\n';
    std::cout << "kind " << mask.kind << '\n';
    std::cout << "left " << fpk::probe::hexFloat64(mask.left) << '\n';
    std::cout << "top " << fpk::probe::hexFloat64(mask.top) << '\n';
    std::cout << "right " << fpk::probe::hexFloat64(mask.right) << '\n';
    std::cout << "bottom " << fpk::probe::hexFloat64(mask.bottom) << '\n';
    std::cout << "feather " << mask.feather << '\n';
    std::cout << "inverted " << (mask.inverted ? 1 : 0) << '\n';
    std::cout << "exposure " << fpk::probe::hexFloat64(mask.exposure) << '\n';
    std::cout << "saturation " << mask.saturation << '\n';
    std::cout << "warmth " << mask.warmth << '\n';
}

}  // namespace

int autoMasksProbe(int argc, char **argv) {
    if (argc < 8) {
        std::cerr << "usage: fpk_probe edit-auto_masks <height> <width> <scene> <light> <face_hex|none> "
                     "<x,y,w,h;...|->\n";
        return 2;
    }
    try {
        const int height = parseInt(argv[2], "height");
        const int width = parseInt(argv[3], "width");
        fpk::edit::SceneReading reading;
        reading.scene = argv[4] == nullptr ? "" : argv[4];
        reading.light = argv[5] == nullptr ? "" : argv[5];
        const std::optional<double> face = parseFace(argv[6] == nullptr ? "" : argv[6]);
        const std::vector<fpk::edit::SubjectBox> boxes = parseBoxes(argv[7] == nullptr ? "" : argv[7]);
        const std::vector<fpk::edit::SubjectMask> masks =
            fpk::edit::subjectMasks(boxes, std::pair<int, int>{height, width}, reading, face, nullptr, nullptr);
        std::cout << "count " << masks.size() << '\n';
        for (const fpk::edit::SubjectMask &mask : masks) printMask(mask);
        return 0;
    } catch (const std::exception &err) {
        std::cerr << err.what() << '\n';
        return 1;
    }
}

FPK_PROBE("edit-auto_masks", autoMasksProbe);
