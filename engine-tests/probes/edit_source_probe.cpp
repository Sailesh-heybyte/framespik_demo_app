// edit_source.py against the desktop. probe.cpp already handles "edit-open" before this
// registry, so this command is edit-edit_source.
//
//   fpk_probe edit-edit_source open <photo> <out.px> <max_edge|none> <grade.json|none> <develop.json|none>
//   fpk_probe edit-edit_source white <grade.json|none> <as_shot_temperature> <as_shot_tint>
//   fpk_probe edit-edit_source bias <grade.json|none> <base>
//   fpk_probe edit-edit_source edge <photo> <fallback_width> <fallback_height>
//
// open writes the picture as .px (probes/io.h) and prints:
//   developed 0|1
//   source_edge <int>
//   grade <json>
// white prints two little-endian float64 hex tokens. bias prints the grade JSON. edge prints the int.

#include <cstdint>
#include <fstream>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "probes/io.h"
#include "probes/registry.h"

#include "edit_source.h"
#include "json_dump.h"
#include "json_util.h"
#include "pil_image.h"

namespace {

std::string readText(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("could not read " + path);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

// "none" and JSON null are Python None. A JSON object is the dict.
std::optional<fpk::editjson::Json> loadDict(const std::string &arg) {
    if (arg == "none") return std::nullopt;
    fpk::editjson::Json value = fpk::editjson::parseJson(readText(arg));
    if (value.type == fpk::editjson::Json::Type::Null) return std::nullopt;
    return value;
}

std::optional<int> loadEdge(const std::string &text) {
    if (text == "none") return std::nullopt;
    std::size_t used = 0;
    const int value = std::stoi(text, &used, 10);
    if (used != text.size()) throw std::runtime_error("max_edge " + text);
    return value;
}

double loadDouble(const std::string &text) {
    std::size_t used = 0;
    const double value = std::stod(text, &used);
    if (used != text.size()) throw std::runtime_error("float " + text);
    return value;
}

void printOpen(const fpk::edit::EditSource &opened, const std::string &outPath) {
    if (opened.image.empty()) throw std::runtime_error("open_for_edit picture is empty");
    if (opened.image.mode() != fpk::img::Mode::RGB) throw std::runtime_error("open_for_edit picture is not RGB");
    const std::vector<uint8_t> packed = opened.image.packed();
    const int channels = 3;
    fpk::probe::writePx(outPath, packed.data(), opened.image.height(), opened.image.width(), channels, "u8");
    std::cout << "developed " << (opened.developed ? 1 : 0) << '\n';
    std::cout << "source_edge " << opened.sourceEdge << '\n';
    std::cout << "grade " << fpk::edit::dumpJson(opened.grade) << '\n';
    std::cout.flush();
}

}  // namespace

int editSourceProbe(int argc, char **argv) {
    if (argc < 3) {
        throw std::runtime_error(
            "edit-edit_source open <photo> <out.px> <max_edge|none> <grade.json|none> <develop.json|none>"
            " | white <grade.json|none> <temperature> <tint>"
            " | bias <grade.json|none> <base>"
            " | edge <photo> <fallback_width> <fallback_height>");
    }
    const std::string op = argv[2];
    if (op == "open") {
        if (argc != 8) throw std::runtime_error("edit-edit_source open <photo> <out.px> <max_edge|none> <grade.json|none> <develop.json|none>");
        const fpk::edit::EditSource opened =
            fpk::edit::openForEdit(argv[3], loadEdge(argv[5]), loadDict(argv[6]), loadDict(argv[7]));
        printOpen(opened, argv[4]);
        return 0;
    }
    if (op == "white") {
        if (argc != 6) throw std::runtime_error("edit-edit_source white <grade.json|none> <temperature> <tint>");
        const std::pair<double, double> white =
            fpk::edit::rawWhite(loadDict(argv[3]), {loadDouble(argv[4]), loadDouble(argv[5])});
        std::cout << fpk::probe::hexFloat64(white.first) << ' ' << fpk::probe::hexFloat64(white.second) << '\n';
        std::cout.flush();
        return 0;
    }
    if (op == "bias") {
        if (argc != 5) throw std::runtime_error("edit-edit_source bias <grade.json|none> <base>");
        std::cout << fpk::edit::dumpJson(fpk::edit::withBias(loadDict(argv[3]), argv[4])) << '\n';
        std::cout.flush();
        return 0;
    }
    if (op == "edge") {
        if (argc != 6) throw std::runtime_error("edit-edit_source edge <photo> <fallback_width> <fallback_height>");
        const int width = std::stoi(argv[4]);
        const int height = std::stoi(argv[5]);
        const fpk::img::PilImage fallback(fpk::img::Mode::RGB, width, height);
        std::cout << fpk::edit::rawEdge(argv[3], fallback) << '\n';
        std::cout.flush();
        return 0;
    }
    throw std::runtime_error("edit-edit_source open|white|bias|edge");
}

FPK_PROBE("edit-edit_source", editSourceProbe);
