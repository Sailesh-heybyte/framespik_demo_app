// edit-portrait-faces: portrait.py detect_faces and its box helpers.
//
//   fpk_probe edit-portrait-faces constants
//   fpk_probe edit-portrait-faces clip <x-f64hex> <y-f64hex> <w-f64hex> <h-f64hex> <height> <width>
//   fpk_probe edit-portrait-faces from-box <x> <y> <w> <h>
//   fpk_probe edit-portrait-faces haar <rgb.px> <back-f64hex> <height> <width> <cascade.xml>
//   fpk_probe edit-portrait-faces detect <rgb.px> <detect.fpkm|-> <cascade.xml|->
//
// Floats on the command line are 16 little-endian hex chars (struct.pack('<d', v).hex()).
// A .px file is the editing layout from probes/io.h: height width channels dtype, then bytes.
#include "registry.h"
#include "io.h"

#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>

#include <opencv2/core.hpp>

#include "portrait_faces.h"

namespace {

int hexNibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

double parseF64(const std::string &text) {
    if (text.size() == 16) {
        std::uint64_t bits = 0;
        bool ok = true;
        for (int i = 0; i < 8; ++i) {
            const int hi = hexNibble(text[static_cast<size_t>(i) * 2]);
            const int lo = hexNibble(text[static_cast<size_t>(i) * 2 + 1]);
            if (hi < 0 || lo < 0) {
                ok = false;
                break;
            }
            bits |= static_cast<std::uint64_t>(hi * 16 + lo) << (8 * i);
        }
        if (ok) {
            double value = 0;
            std::memcpy(&value, &bits, sizeof value);
            return value;
        }
    }
    char *end = nullptr;
    const double value = std::strtod(text.c_str(), &end);
    if (end == text.c_str()) throw std::runtime_error("bad float " + text);
    return value;
}

cv::Mat readEditPx(const std::string &path) {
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
    if (!(line >> height >> width >> channels >> dtype))
        throw std::runtime_error("px header wants h w c dtype");
    int depth = -1;
    if (dtype == "u8") depth = CV_8U;
    else if (dtype == "f32") depth = CV_32F;
    else if (dtype == "f64") depth = CV_64F;
    else throw std::runtime_error("px dtype " + dtype);
    if (height < 0 || width < 0 || channels < 1) throw std::runtime_error("px size");
    cv::Mat image(height, width, CV_MAKETYPE(depth, channels));
    const auto bytes = static_cast<std::streamsize>(image.total() * image.elemSize());
    if (bytes > 0) in.read(reinterpret_cast<char *>(image.data), bytes);
    if (in.gcount() != bytes) throw std::runtime_error("px truncated " + path);
    return image;
}

void printFaces(const std::vector<fpk::edit::Face> &faces) {
    std::cout << "count " << faces.size() << '\n';
    for (size_t i = 0; i < faces.size(); ++i) {
        const fpk::edit::Face &face = faces[i];
        std::cout << i << " box " << face.box[0] << ' ' << face.box[1] << ' ' << face.box[2] << ' ' << face.box[3]
                  << '\n';
        std::cout << i << " eye_a " << fpk::probe::hexFloat64(face.eyeA.first) << ' ' << fpk::probe::hexFloat64(face.eyeA.second)
                  << '\n';
        std::cout << i << " eye_b " << fpk::probe::hexFloat64(face.eyeB.first) << ' ' << fpk::probe::hexFloat64(face.eyeB.second)
                  << '\n';
        std::cout << i << " nose " << fpk::probe::hexFloat64(face.nose.first) << ' ' << fpk::probe::hexFloat64(face.nose.second)
                  << '\n';
        std::cout << i << " mouth_a " << fpk::probe::hexFloat64(face.mouthA.first) << ' '
                  << fpk::probe::hexFloat64(face.mouthA.second) << '\n';
        std::cout << i << " mouth_b " << fpk::probe::hexFloat64(face.mouthB.first) << ' '
                  << fpk::probe::hexFloat64(face.mouthB.second) << '\n';
    }
}

const char *pathOrEmpty(const char *text) { return std::strcmp(text, "-") == 0 ? "" : text; }

}  // namespace

int editPortraitFaces(int argc, char **argv) {
    if (argc < 3) throw std::runtime_error("edit-portrait-faces constants|clip|from-box|haar|detect ...");
    const std::string op = argv[2];
    if (op == "constants") {
        std::cout << fpk::edit::detectEdge << ' ' << fpk::edit::minFace << ' ' << fpk::probe::hexFloat64(fpk::edit::scoreKeep)
                  << '\n';
    } else if (op == "clip") {
        if (argc < 9) throw std::runtime_error("edit-portrait-faces clip <x> <y> <w> <h> <height> <width>");
        const auto box = fpk::edit::clipBox(parseF64(argv[3]), parseF64(argv[4]), parseF64(argv[5]), parseF64(argv[6]),
                                             std::stoi(argv[7]), std::stoi(argv[8]));
        if (!box) std::cout << "none\n";
        else std::cout << (*box)[0] << ' ' << (*box)[1] << ' ' << (*box)[2] << ' ' << (*box)[3] << '\n';
    } else if (op == "from-box") {
        if (argc < 7) throw std::runtime_error("edit-portrait-faces from-box <x> <y> <w> <h>");
        const std::array<int, 4> box{std::stoi(argv[3]), std::stoi(argv[4]), std::stoi(argv[5]), std::stoi(argv[6])};
        printFaces({fpk::edit::faceFromBox(box)});
    } else if (op == "haar") {
        if (argc < 8) throw std::runtime_error("edit-portrait-faces haar <rgb.px> <back> <height> <width> <cascade.xml>");
        fpk::edit::setHaarCascadePath(pathOrEmpty(argv[7]));
        const cv::Mat rgb = readEditPx(argv[3]);
        const std::pair<int, int> shape(std::stoi(argv[5]), std::stoi(argv[6]));
        printFaces(fpk::edit::haarFaces(rgb, parseF64(argv[4]), shape));
    } else if (op == "detect") {
        if (argc < 6) throw std::runtime_error("edit-portrait-faces detect <rgb.px> <detect.fpkm|-> <cascade.xml|->");
        fpk::edit::setFaceDetectPath(pathOrEmpty(argv[4]));
        fpk::edit::setHaarCascadePath(pathOrEmpty(argv[5]));
        const cv::Mat rgb = readEditPx(argv[3]);
        printFaces(fpk::edit::detectFaces(rgb));
    } else {
        throw std::runtime_error("edit-portrait-faces constants|clip|from-box|haar|detect");
    }
    std::cout.flush();
    return 0;
}

FPK_PROBE("edit-portrait-faces", editPortraitFaces);
