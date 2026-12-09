// fpk_probe edit-render <photo> <preset> <strength> <out.png> [edit-data.bin]
//
// <photo> is a .px of uint8 or float32 RGB (the compare writes this so Pillow
// and the probe share bytes) or an image cv::imread can open. A non-.px file
// is BGR from imread, then COLOR_BGR2RGB.
// <preset> is an .xmp, .lrtemplate, or DNG preset. presetFromFile, then
// strength is written onto values, then panelToEngine, then applyGrade.
// sourceEdge is 0 (Python None). The last argument, when present, is loadEditBlob.

#include "edit_blob.h"
#include "edit_presets.h"
#include "grade.h"
#include "panel.h"

#include <cctype>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>

#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

#include "io.h"
#include "registry.h"

namespace {

bool endsWith(const std::string &path, const char *suffix) {
    const std::size_t n = std::strlen(suffix);
    if (path.size() < n) return false;
    for (std::size_t i = 0; i < n; ++i) {
        const unsigned char a = static_cast<unsigned char>(path[path.size() - n + i]);
        const unsigned char b = static_cast<unsigned char>(suffix[i]);
        if (std::tolower(a) != std::tolower(b)) return false;
    }
    return true;
}

cv::Mat readPx(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("could not read " + path);
    std::string header;
    std::getline(in, header);
    if (!header.empty() && header.back() == '\r') header.pop_back();
    std::istringstream line(header);
    int height = 0;
    int width = 0;
    int channels = 0;
    std::string dtype;
    line >> height >> width >> channels >> dtype;
    if (!line || height < 1 || width < 1 || channels != 3) throw std::runtime_error("px header wants h w 3 dtype");
    int depth = -1;
    if (dtype == "u8") depth = CV_8U;
    else if (dtype == "f32") depth = CV_32F;
    else throw std::runtime_error("edit-render px dtype is u8 or f32, got " + dtype);
    const int type = CV_MAKETYPE(depth, 3);
    cv::Mat image(height, width, type);
    in.read(reinterpret_cast<char *>(image.data), static_cast<std::streamsize>(image.total() * image.elemSize()));
    if (!in) throw std::runtime_error("px body is short");
    return image;
}

cv::Mat readPhoto(const std::string &path) {
    if (endsWith(path, ".px")) return readPx(path);
    const cv::Mat bgr = cv::imread(path, cv::IMREAD_COLOR);
    if (bgr.empty()) throw std::runtime_error("could not read " + path);
    cv::Mat rgb;
    cv::cvtColor(bgr, rgb, cv::COLOR_BGR2RGB);
    return rgb;
}

void setStrength(fpk::editjson::Json &values, double strength) {
    if (values.type != fpk::editjson::Json::Type::Object) throw std::runtime_error("preset values are not an object");
    for (auto &item : values.o) {
        if (item.first != "strength") continue;
        item.second.type = fpk::editjson::Json::Type::Number;
        item.second.n = strength;
        return;
    }
    fpk::editjson::Json number;
    number.type = fpk::editjson::Json::Type::Number;
    number.n = strength;
    values.o.emplace_back("strength", std::move(number));
}

int editRender(int argc, char **argv) {
    if (argc < 6 || argc > 7) {
        std::fprintf(stderr, "edit-render <photo> <preset> <strength> <out.png> [edit-data.bin]\n");
        return 2;
    }
    try {
        if (argc == 7) fpk::edit::loadEditBlob(argv[6]);
        char *end = nullptr;
        const double strength = std::strtod(argv[4], &end);
        if (end == argv[4] || (end && *end != '\0')) throw std::runtime_error("strength is not a number");
        const cv::Mat photo = readPhoto(argv[2]);
        fpk::editjson::Json preset = fpk::edit::presetFromFile(argv[3]);
        fpk::editjson::Json *values = nullptr;
        for (auto &item : preset.o)
            if (item.first == "values") values = &item.second;
        if (!values) throw std::runtime_error("preset has no values");
        setStrength(*values, strength);
        const fpk::edit::EngineInputs inputs = fpk::edit::panelToEngine(*values);
        const cv::Mat finished = fpk::edit::applyGrade(photo, inputs.grade, inputs.curve, inputs.develop, 0);
        fpk::probe::writePng(argv[5], finished);
    } catch (const std::exception &ex) {
        std::fprintf(stderr, "%s\n", ex.what());
        return 1;
    }
    return 0;
}

}  // namespace

FPK_PROBE("edit-render", editRender);
