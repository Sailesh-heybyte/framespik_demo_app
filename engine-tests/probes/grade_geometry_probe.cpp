// fpk_probe edit-grade_geometry <op> ...
//
// crop-box <width> <height> <left> <top> <right> <bottom> <angle>
//     stdout: "none" or "left top right bottom"
// orient <in.px> <out.px> none
// orient <in.px> <out.px> <rotate> <flip>
// apply-crop <in.px> <out.px> none
// apply-crop <in.px> <out.px> <left> <top> <right> <bottom> <angle>
// geometry-image <in.px> <out.px> <spec>
// geometry <in.px> <out.px> <spec>
//     stdout: the vignette frame, "none" or "left top right bottom"
// perspective <in.px> <out.px> <v> <h> <rotate> <aspect> <scale> <sx> <sy>
// vignette <in.px> <out.px> <amount> <mid> <roundness> <feather> <highlights> none
// vignette <in.px> <out.px> <amount> <mid> <roundness> <feather> <highlights> <l> <t> <r> <b>
// vignette-shape none
// vignette-shape <fx0> <fx1> <fx2> <fx3> <fx4> <fx5>
//     stdout: four little-endian float64 hex words, midpoint roundness feather highlights
// vignette-frame <in.px> none
// vignette-frame <in.px> <left> <top> <right> <bottom> <angle>
//     stdout: "none" or "left top right bottom"
//
// spec is "none" or key=value parts separated by ';':
//   orient=rotate,flip  uncut=1  crop=l,t,r,b,angle  persp=7 ints  fx=6 ints
#include "registry.h"
#include "io.h"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include <opencv2/core.hpp>

#include "grade_geometry.h"

namespace {

int parseInt(const char *text) {
    if (!text || !*text) throw std::runtime_error("missing int");
    char *end = nullptr;
    const long value = std::strtol(text, &end, 10);
    if (!end || *end) throw std::runtime_error(std::string("bad int ") + text);
    return static_cast<int>(value);
}

double parseDouble(const char *text) {
    if (!text || !*text) throw std::runtime_error("missing float");
    char *end = nullptr;
    const double value = std::strtod(text, &end);
    if (!end || *end) throw std::runtime_error(std::string("bad float ") + text);
    return value;
}

std::vector<int> parseInts(const std::string &text) {
    std::vector<int> out;
    std::stringstream stream(text);
    std::string piece;
    while (std::getline(stream, piece, ',')) {
        if (piece.empty()) throw std::runtime_error("empty int in " + text);
        out.push_back(parseInt(piece.c_str()));
    }
    return out;
}

cv::Mat readPx(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("could not read " + path);
    std::string header;
    std::getline(in, header);
    if (!header.empty() && header.back() == '\r') header.pop_back();
    std::stringstream stream(header);
    int height = 0, width = 0, channels = 0;
    std::string dtype;
    if (!(stream >> height >> width >> channels >> dtype)) throw std::runtime_error("bad px header in " + path);
    int depth = -1;
    int item = 0;
    if (dtype == "u8") {
        depth = CV_8U;
        item = 1;
    } else if (dtype == "f32") {
        depth = CV_32F;
        item = 4;
    } else if (dtype == "f64") {
        depth = CV_64F;
        item = 8;
    } else {
        throw std::runtime_error("px dtype " + dtype);
    }
    if (channels != 1 && channels != 3) throw std::runtime_error("px channels");
    const int type = CV_MAKETYPE(depth, channels);
    const std::size_t bytes = static_cast<std::size_t>(height) * static_cast<std::size_t>(width) *
                              static_cast<std::size_t>(channels) * static_cast<std::size_t>(item);
    std::vector<char> buffer(bytes);
    in.read(buffer.data(), static_cast<std::streamsize>(bytes));
    if (static_cast<std::size_t>(in.gcount()) != bytes) throw std::runtime_error("short px " + path);
    cv::Mat image(height, width, type);
    if (bytes) std::memcpy(image.data, buffer.data(), bytes);
    return image;
}

fpk::edit::GeometrySpec parseSpec(const std::string &text) {
    fpk::edit::GeometrySpec spec;
    if (text.empty() || text == "none") return spec;
    std::stringstream stream(text);
    std::string part;
    while (std::getline(stream, part, ';')) {
        const auto eq = part.find('=');
        if (eq == std::string::npos) throw std::runtime_error("spec part " + part);
        const std::string key = part.substr(0, eq);
        const std::vector<int> nums = parseInts(part.substr(eq + 1));
        if (key == "orient") {
            if (nums.size() != 2) throw std::runtime_error("orient wants 2 ints");
            spec.orient = std::array<int, 2>{nums[0], nums[1]};
        } else if (key == "uncut") {
            spec.uncut = !nums.empty() && nums[0] != 0;
        } else if (key == "crop") {
            if (nums.size() != 5) throw std::runtime_error("crop wants 5 ints");
            spec.crop = std::array<int, 5>{nums[0], nums[1], nums[2], nums[3], nums[4]};
        } else if (key == "persp") {
            if (nums.size() != 7) throw std::runtime_error("persp wants 7 ints");
            spec.persp = std::array<int, 7>{nums[0], nums[1], nums[2], nums[3], nums[4], nums[5], nums[6]};
        } else if (key == "fx") {
            if (nums.size() != 6) throw std::runtime_error("fx wants 6 ints");
            spec.fx = std::array<int, 6>{nums[0], nums[1], nums[2], nums[3], nums[4], nums[5]};
        } else {
            throw std::runtime_error("unknown spec key " + key);
        }
    }
    return spec;
}

void printBox(const std::optional<fpk::edit::CropBox> &box) {
    if (!box) std::cout << "none\n";
    else std::cout << box->left << ' ' << box->top << ' ' << box->right << ' ' << box->bottom << '\n';
}

std::optional<std::array<int, 5>> cropArg(int argc, char **argv, int at) {
    if (std::strcmp(argv[at], "none") == 0) return std::nullopt;
    if (argc < at + 5) throw std::runtime_error("crop wants none or 5 ints");
    return std::array<int, 5>{parseInt(argv[at]), parseInt(argv[at + 1]), parseInt(argv[at + 2]), parseInt(argv[at + 3]),
                              parseInt(argv[at + 4])};
}

}  // namespace

int editGradeGeometry(int argc, char **argv) {
    try {
        if (argc < 3) throw std::runtime_error("edit-grade_geometry needs an op");
        const std::string op = argv[2];
        if (op == "crop-box") {
            if (argc != 10) throw std::runtime_error("crop-box width height left top right bottom angle");
            const std::array<int, 5> crop{parseInt(argv[5]), parseInt(argv[6]), parseInt(argv[7]), parseInt(argv[8]),
                                          parseInt(argv[9])};
            printBox(fpk::edit::_cropBox(crop, parseInt(argv[3]), parseInt(argv[4])));
            return 0;
        }
        if (op == "orient") {
            if (argc != 6 && argc != 7) throw std::runtime_error("orient in out none | rotate flip");
            const cv::Mat image = readPx(argv[3]);
            std::optional<std::array<int, 2>> orient;
            if (std::strcmp(argv[5], "none") != 0) {
                if (argc != 7) throw std::runtime_error("orient rotate flip");
                orient = std::array<int, 2>{parseInt(argv[5]), parseInt(argv[6])};
            }
            fpk::probe::writePx(argv[4], fpk::edit::applyOrientation(image, orient));
            return 0;
        }
        if (op == "apply-crop") {
            if (argc != 6 && argc != 10) throw std::runtime_error("apply-crop in out none | l t r b angle");
            const cv::Mat image = readPx(argv[3]);
            fpk::probe::writePx(argv[4], fpk::edit::applyCrop(image, cropArg(argc, argv, 5)));
            return 0;
        }
        if (op == "geometry-image") {
            if (argc != 6) throw std::runtime_error("geometry-image in out spec");
            fpk::probe::writePx(argv[4], fpk::edit::_geometryImage(readPx(argv[3]), parseSpec(argv[5])));
            return 0;
        }
        if (op == "geometry") {
            if (argc != 6) throw std::runtime_error("geometry in out spec");
            const fpk::edit::GeometryOut result = fpk::edit::_geometry(readPx(argv[3]), parseSpec(argv[5]));
            fpk::probe::writePx(argv[4], result.image);
            printBox(result.frame);
            return 0;
        }
        if (op == "perspective") {
            if (argc != 12) throw std::runtime_error("perspective in out v h rotate aspect scale sx sy");
            std::array<int, 7> values{};
            for (int i = 0; i < 7; ++i) values[i] = parseInt(argv[5 + i]);
            fpk::probe::writePx(argv[4], fpk::edit::_perspective(readPx(argv[3]), values));
            return 0;
        }
        if (op == "vignette") {
            // argv: in out amount mid roundness feather highlights none
            //    or in out amount mid roundness feather highlights left top right bottom
            if (argc != 11 && argc != 14) throw std::runtime_error("vignette in out amount mid roundness feather highlights none|l t r b");
            const cv::Mat image = readPx(argv[3]);
            const double amount = parseDouble(argv[5]);
            const int mid = parseInt(argv[6]);
            const int roundness = parseInt(argv[7]);
            const int feather = parseInt(argv[8]);
            const int highlights = parseInt(argv[9]);
            std::optional<fpk::edit::CropBox> frame;
            if (argc == 14) {
                frame = fpk::edit::CropBox{parseInt(argv[10]), parseInt(argv[11]), parseInt(argv[12]), parseInt(argv[13])};
            } else if (std::strcmp(argv[10], "none") != 0) {
                throw std::runtime_error("vignette frame wants none or left top right bottom");
            }
            fpk::probe::writePx(argv[4], fpk::edit::_vignette(image, amount, mid, roundness, feather, highlights,
                                                              frame ? &*frame : nullptr));
            return 0;
        }
        if (op == "vignette-shape") {
            fpk::edit::GeometrySpec spec;
            if (argc == 9) {
                std::array<int, 6> fx{};
                for (int i = 0; i < 6; ++i) fx[i] = parseInt(argv[3 + i]);
                spec.fx = fx;
            } else if (argc != 4 || std::strcmp(argv[3], "none") != 0) {
                throw std::runtime_error("vignette-shape none | 6 ints");
            }
            const fpk::edit::VignetteShape shape = fpk::edit::_vignetteShape(spec);
            std::cout << fpk::probe::hexFloat64(shape.midpoint) << ' ' << fpk::probe::hexFloat64(shape.roundness) << ' '
                      << fpk::probe::hexFloat64(shape.feather) << ' ' << fpk::probe::hexFloat64(shape.highlights) << '\n';
            return 0;
        }
        if (op == "vignette-frame") {
            if (argc != 5 && argc != 9) throw std::runtime_error("vignette-frame in none | l t r b angle");
            fpk::edit::GeometrySpec spec;
            if (std::strcmp(argv[4], "none") != 0) spec.crop = cropArg(argc, argv, 4);
            printBox(fpk::edit::_vignetteFrame(spec, readPx(argv[3])));
            return 0;
        }
        throw std::runtime_error("unknown edit-grade_geometry op " + op);
    } catch (const std::exception &ex) {
        std::fprintf(stderr, "%s\n", ex.what());
        return 1;
    }
}

FPK_PROBE("edit-grade_geometry", editGradeGeometry);
