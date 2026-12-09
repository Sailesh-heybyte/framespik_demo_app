// fpk_probe edit-grade_noise_lens <op> ...
//
// detail <rgb.px> <values|-> <scale> <out.px>
// noise-refine <rgb.px> <before.px> <shape|-> <detail|-> <scale> <out.px>
// lens <rgb.px> <flags|-> <out.px>
// lens-manual <rgb.px> <values|-> <out.px>
// fringe <rgb.px>
//     stdout: two little-endian float64 hex words, red then blue
// hue-band <hue.px> <centre> <half> <out.px>
// sample <channel.px> <mapx.px> <mapy.px> <out.px>
// remap-scale <rgb.px> <xx.px> <yy.px> <cx> <cy> <dx.px> <dy.px> <red> <green> <blue> <out.px>
//
// A list is comma-separated ints, or "-" for Python None. scale and the other
// decimals are C-locale strtod text. Image results are .px files.

#include "grade_noise_lens.h"
#include "io.h"
#include "registry.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <opencv2/core.hpp>

namespace {

cv::Mat readPx(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("could not read " + path);
    std::string header;
    if (!std::getline(in, header)) throw std::runtime_error("px header " + path);
    if (!header.empty() && header.back() == '\r') header.pop_back();
    std::istringstream line(header);
    int height = 0;
    int width = 0;
    int channels = 0;
    std::string dtype;
    line >> height >> width >> channels >> dtype;
    if (!line || height < 0 || width < 0 || channels < 1) throw std::runtime_error("px header " + path);
    int depth = -1;
    if (dtype == "u8") depth = CV_8U;
    else if (dtype == "f32") depth = CV_32F;
    else if (dtype == "f64") depth = CV_64F;
    else throw std::runtime_error("px dtype " + dtype);
    cv::Mat image(height, width, CV_MAKETYPE(depth, channels));
    if (height == 0 || width == 0) return image;
    const int rowBytes = width * channels * static_cast<int>(image.elemSize1());
    for (int y = 0; y < height; ++y) {
        in.read(reinterpret_cast<char *>(image.ptr(y)), rowBytes);
        if (in.gcount() != rowBytes) throw std::runtime_error("px short " + path);
    }
    return image;
}

int parseInt(const char *text) {
    if (!text || !*text) throw std::runtime_error("missing int");
    char *end = nullptr;
    const long value = std::strtol(text, &end, 10);
    if (end == text || *end != '\0') throw std::runtime_error(std::string("bad int ") + text);
    return static_cast<int>(value);
}

double parseDouble(const char *text) {
    if (!text || !*text) throw std::runtime_error("missing float");
    char *end = nullptr;
    const double value = std::strtod(text, &end);
    if (end == text || *end != '\0') throw std::runtime_error(std::string("bad float ") + text);
    return value;
}

// "-" is Python None. Anything else is a comma-separated int list (possibly empty only if "-").
std::optional<std::vector<int>> parseList(const char *text) {
    if (std::strcmp(text, "-") == 0) return std::nullopt;
    std::optional<std::vector<int>> out = std::vector<int>{};
    std::stringstream stream(text);
    std::string piece;
    while (std::getline(stream, piece, ',')) {
        if (piece.empty()) throw std::runtime_error(std::string("empty int in ") + text);
        out->push_back(parseInt(piece.c_str()));
    }
    if (out->empty()) throw std::runtime_error(std::string("empty list ") + text);
    return out;
}

const std::vector<int> *listPtr(const std::optional<std::vector<int>> &values) {
    return values ? &(*values) : nullptr;
}

void writeImage(const char *path, const cv::Mat &image) { fpk::probe::writePx(path, image); }

}  // namespace

int editGradeNoiseLens(int argc, char **argv) {
    if (argc < 3) {
        std::fprintf(stderr, "edit-grade_noise_lens <op> ...\n");
        return 2;
    }
    const char *op = argv[2];
    try {
        if (std::strcmp(op, "detail") == 0) {
            if (argc < 7) throw std::runtime_error("detail <rgb.px> <values|-> <scale> <out.px>");
            const cv::Mat rgb = readPx(argv[3]);
            const auto values = parseList(argv[4]);
            writeImage(argv[6], fpk::edit::detail(rgb, listPtr(values), parseDouble(argv[5])));
            return 0;
        }
        if (std::strcmp(op, "noise-refine") == 0) {
            if (argc < 9) throw std::runtime_error("noise-refine <rgb.px> <before.px> <shape|-> <detail|-> <scale> <out.px>");
            const cv::Mat rgb = readPx(argv[3]);
            const cv::Mat before = readPx(argv[4]);
            const auto shape = parseList(argv[5]);
            const auto detail = parseList(argv[6]);
            writeImage(argv[8], fpk::edit::noiseRefine(rgb, before, listPtr(shape), listPtr(detail), parseDouble(argv[7])));
            return 0;
        }
        if (std::strcmp(op, "lens") == 0) {
            if (argc < 6) throw std::runtime_error("lens <rgb.px> <flags|-> <out.px>");
            const cv::Mat rgb = readPx(argv[3]);
            const auto flags = parseList(argv[4]);
            writeImage(argv[5], fpk::edit::lens(rgb, listPtr(flags)));
            return 0;
        }
        if (std::strcmp(op, "lens-manual") == 0) {
            if (argc < 6) throw std::runtime_error("lens-manual <rgb.px> <values|-> <out.px>");
            const cv::Mat rgb = readPx(argv[3]);
            const auto values = parseList(argv[4]);
            writeImage(argv[5], fpk::edit::lensManual(rgb, listPtr(values)));
            return 0;
        }
        if (std::strcmp(op, "fringe") == 0) {
            if (argc < 4) throw std::runtime_error("fringe <rgb.px>");
            const std::pair<double, double> scales = fpk::edit::fringeScales(readPx(argv[3]));
            std::cout << fpk::probe::hexFloat64(scales.first) << ' ' << fpk::probe::hexFloat64(scales.second) << '\n';
            return 0;
        }
        if (std::strcmp(op, "hue-band") == 0) {
            if (argc < 7) throw std::runtime_error("hue-band <hue.px> <centre> <half> <out.px>");
            writeImage(argv[6], fpk::edit::hueBand(readPx(argv[3]), parseDouble(argv[4]), parseDouble(argv[5])));
            return 0;
        }
        if (std::strcmp(op, "sample") == 0) {
            if (argc < 7) throw std::runtime_error("sample <channel.px> <mapx.px> <mapy.px> <out.px>");
            writeImage(argv[6], fpk::edit::sample(readPx(argv[3]), readPx(argv[4]), readPx(argv[5])));
            return 0;
        }
        if (std::strcmp(op, "remap-scale") == 0) {
            if (argc < 14)
                throw std::runtime_error(
                    "remap-scale <rgb.px> <xx.px> <yy.px> <cx> <cy> <dx.px> <dy.px> <red> <green> <blue> <out.px>");
            writeImage(argv[13], fpk::edit::remapScale(readPx(argv[3]), readPx(argv[4]), readPx(argv[5]), parseDouble(argv[6]),
                                                       parseDouble(argv[7]), readPx(argv[8]), readPx(argv[9]), parseDouble(argv[10]),
                                                       parseDouble(argv[11]), parseDouble(argv[12])));
            return 0;
        }
        std::fprintf(stderr, "unknown op %s\n", op);
        return 2;
    } catch (const std::exception &ex) {
        std::fprintf(stderr, "%s\n", ex.what());
        return 1;
    }
}

FPK_PROBE("edit-grade_noise_lens", editGradeNoiseLens);
