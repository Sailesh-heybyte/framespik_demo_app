// edit-auto_exposure_scene: read_scene, read_light, camera_exposure.
//
//   fpk_probe edit-auto_exposure_scene scene <rgb.px> <iso|none> [x y w h ...]
//   fpk_probe edit-auto_exposure_scene light <rgb.px> [mask.px]
//   fpk_probe edit-auto_exposure_scene exposure <photo> <profile.json|none> [edit-data.bin]
//
// Floats on stdout are little-endian hex of the Python float (float64).
#include "registry.h"
#include "io.h"

#include <array>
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

#include "auto_exposure.h"
#include "edit_blob.h"
#include "json_util.h"

namespace {

std::string readFile(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("could not read " + path);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

cv::Mat readPx(const std::string &path) {
    const std::string bytes = readFile(path);
    const auto nl = bytes.find('\n');
    if (nl == std::string::npos) throw std::runtime_error("px header " + path);
    std::istringstream header(bytes.substr(0, nl));
    int height = 0;
    int width = 0;
    int channels = 0;
    std::string dtype;
    header >> height >> width >> channels >> dtype;
    if (!header || height < 1 || width < 1 || channels < 1) throw std::runtime_error("px header " + path);
    int depth = -1;
    if (dtype == "u8") depth = CV_8U;
    else if (dtype == "f32") depth = CV_32F;
    else if (dtype == "f64") depth = CV_64F;
    else throw std::runtime_error("px dtype " + dtype);
    const int type = CV_MAKETYPE(depth, channels);
    const std::size_t need = static_cast<std::size_t>(height) * static_cast<std::size_t>(width) *
                             static_cast<std::size_t>(channels) * static_cast<std::size_t>(CV_ELEM_SIZE1(type));
    if (bytes.size() < nl + 1 + need) throw std::runtime_error("px body " + path);
    cv::Mat image(height, width, type);
    std::memcpy(image.data, bytes.data() + nl + 1, need);
    return image;
}

std::optional<double> parseIso(const std::string &text) {
    if (text == "none") return std::nullopt;
    char *end = nullptr;
    const double value = std::strtod(text.c_str(), &end);
    if (end == text.c_str() || *end != '\0') throw std::runtime_error("iso " + text);
    return value;
}

void printReading(const fpk::edit::SceneReading &reading) {
    std::cout << "scene=" << reading.scene << '\n';
    std::cout << "tags=";
    for (std::size_t i = 0; i < reading.tags.size(); ++i) {
        if (i) std::cout << ',';
        std::cout << reading.tags[i];
    }
    std::cout << "\nfaces=" << reading.faces << '\n';
    std::cout << "face_light=";
    if (!reading.faceLight) std::cout << "none\n";
    else std::cout << fpk::probe::hexFloat64(*reading.faceLight) << '\n';
    std::cout << "key=" << fpk::probe::hexFloat64(reading.key) << '\n';
    std::cout << "iso=";
    if (!reading.iso) std::cout << "none\n";
    else std::cout << fpk::probe::hexFloat64(*reading.iso) << '\n';
    std::cout << "light=" << reading.light << '\n';
    std::cout << "dominant=" << reading.dominant << '\n';
}

int sceneCommand(int argc, char **argv) {
    if (argc < 5) {
        std::cerr << "usage: edit-auto_exposure_scene scene <rgb.px> <iso|none> [x y w h ...]\n";
        return 2;
    }
    const cv::Mat rgb = readPx(argv[3]);
    const std::optional<double> iso = parseIso(argv[4]);
    if ((argc - 5) % 4 != 0) {
        std::cerr << "face boxes are x y w h\n";
        return 2;
    }
    std::vector<std::array<int, 4>> faces;
    for (int i = 5; i + 3 < argc; i += 4) {
        faces.push_back({std::atoi(argv[i]), std::atoi(argv[i + 1]), std::atoi(argv[i + 2]), std::atoi(argv[i + 3])});
    }
    printReading(fpk::edit::readScene(rgb, faces, iso));
    return 0;
}

int lightCommand(int argc, char **argv) {
    if (argc < 4 || argc > 5) {
        std::cerr << "usage: edit-auto_exposure_scene light <rgb.px> [mask.px]\n";
        return 2;
    }
    const cv::Mat rgb = readPx(argv[3]);
    cv::Mat mask;
    const cv::Mat *grey = nullptr;
    if (argc == 5) {
        mask = readPx(argv[4]);
        grey = &mask;
    }
    const auto kind = fpk::edit::readLight(rgb, grey);
    std::cout << "light=" << kind.first << '\n';
    std::cout << "dominant=" << kind.second << '\n';
    return 0;
}

int exposureCommand(int argc, char **argv) {
    if (argc < 5 || argc > 6) {
        std::cerr << "usage: edit-auto_exposure_scene exposure <photo> <profile.json|none> [edit-data.bin]\n";
        return 2;
    }
    if (argc == 6) fpk::edit::loadEditBlob(argv[5]);
    const fpk::editjson::Json *profile = nullptr;
    fpk::editjson::Json parsed;
    if (std::string(argv[4]) != "none") {
        parsed = fpk::editjson::parseJson(readFile(argv[4]));
        profile = &parsed;
    }
    const double exposure = fpk::edit::cameraExposure(argv[3], profile);
    std::cout << "exposure=" << fpk::probe::hexFloat64(exposure) << '\n';
    return 0;
}

}  // namespace

int editAutoExposureScene(int argc, char **argv) {
    try {
        if (argc < 3) {
            std::cerr << "usage: edit-auto_exposure_scene scene|light|exposure ...\n";
            return 2;
        }
        const std::string mode = argv[2];
        if (mode == "scene") return sceneCommand(argc, argv);
        if (mode == "light") return lightCommand(argc, argv);
        if (mode == "exposure") return exposureCommand(argc, argv);
        std::cerr << "unknown mode " << mode << '\n';
        return 2;
    } catch (const std::exception &err) {
        std::cerr << err.what() << '\n';
        return 1;
    }
}

FPK_PROBE("edit-auto_exposure_scene", editAutoExposureScene);
