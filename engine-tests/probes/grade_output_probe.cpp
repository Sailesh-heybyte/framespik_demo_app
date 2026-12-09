// fpk_probe edit-grade-output <in.px> <out.px|out.png>
//
// in.px is the float image apply_grade holds at grade.py:184 (f32 or f64, RGB).
// The output is the uint8 RGB Image.fromarray returns, as .px, or as PNG when
// the path ends in .png.

#include "grade_output.h"

#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "io.h"
#include "registry.h"

namespace {

bool endsWithIgnoreCase(const std::string &path, const char *suffix) {
    const std::size_t n = std::strlen(suffix);
    if (path.size() < n) return false;
    for (std::size_t i = 0; i < n; ++i) {
        char a = path[path.size() - n + i];
        char b = suffix[i];
        if (a >= 'A' && a <= 'Z') a = static_cast<char>(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = static_cast<char>(b - 'A' + 'a');
        if (a != b) return false;
    }
    return true;
}

cv::Mat readPx(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("could not read " + path);
    std::string header;
    std::getline(in, header);
    if (!header.empty() && header.back() == '\r') header.pop_back();
    std::istringstream head(header);
    int height = 0;
    int width = 0;
    int channels = 0;
    std::string dtype;
    head >> height >> width >> channels >> dtype;
    if (!head || height < 0 || width < 0 || channels < 1)
        throw std::runtime_error("px header wants h w c dtype, got " + header);

    int item = 0;
    int cvType = 0;
    if (dtype == "f32") {
        item = 4;
        cvType = CV_MAKETYPE(CV_32F, channels);
    } else if (dtype == "f64") {
        item = 8;
        cvType = CV_MAKETYPE(CV_64F, channels);
    } else {
        throw std::runtime_error("NOT-PORTED: grade output input dtype is float, got " + dtype);
    }

    const std::size_t bytes = static_cast<std::size_t>(height) * static_cast<std::size_t>(width) *
                              static_cast<std::size_t>(channels) * static_cast<std::size_t>(item);
    std::vector<char> body(bytes);
    if (bytes > 0) in.read(body.data(), static_cast<std::streamsize>(bytes));
    if (static_cast<std::size_t>(in.gcount()) != bytes) throw std::runtime_error("truncated px " + path);

    cv::Mat image(height, width, cvType);
    if (bytes > 0) std::memcpy(image.data, body.data(), bytes);
    return image;
}

int editGradeOutput(int argc, char **argv) {
    if (argc < 4 || argv[2] == nullptr || argv[3] == nullptr) {
        std::cerr << "usage: fpk_probe edit-grade-output <in.px> <out.px|out.png>\n";
        return 2;
    }
    try {
        const cv::Mat rgb = readPx(argv[2]);
        const cv::Mat out = fpk::edit::gradeOutput(rgb);
        const std::string path = argv[3];
        if (endsWithIgnoreCase(path, ".png")) fpk::probe::writePng(path, out);
        else fpk::probe::writePx(path, out);
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}

FPK_PROBE("edit-grade-output", editGradeOutput);

}  // namespace
