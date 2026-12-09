// fpk_probe edit-grade-grain <in.px> <out.px> <amount> <size|none> <rough|none>
//
// amount is a C-locale decimal (the Python float). size and rough are integers,
// or none for Python None. The output .px is the float image `_grain` returns.

#include "grade_grain.h"
#include "io.h"
#include "registry.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>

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

double parseAmount(const char *text) {
    char *end = nullptr;
    const double value = std::strtod(text, &end);
    if (end == text || *end != '\0') throw std::runtime_error(std::string("amount ") + text);
    return value;
}

std::optional<int> parseOptionalInt(const char *text) {
    if (std::strcmp(text, "none") == 0 || std::strcmp(text, "None") == 0) return std::nullopt;
    char *end = nullptr;
    const long value = std::strtol(text, &end, 10);
    if (end == text || *end != '\0') throw std::runtime_error(std::string("int ") + text);
    return static_cast<int>(value);
}

}  // namespace

int editGradeGrain(int argc, char **argv) {
    if (argc < 7) {
        std::fprintf(stderr, "edit-grade-grain <in.px> <out.px> <amount> <size|none> <rough|none>\n");
        return 2;
    }
    try {
        const cv::Mat image = readPx(argv[2]);
        const cv::Mat out = fpk::edit::grain(image, parseAmount(argv[4]), parseOptionalInt(argv[5]), parseOptionalInt(argv[6]));
        fpk::probe::writePx(argv[3], out);
        return 0;
    } catch (const std::exception &ex) {
        std::fprintf(stderr, "%s\n", ex.what());
        return 1;
    }
}

FPK_PROBE("edit-grade-grain", editGradeGrain);
