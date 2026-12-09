// edit-auto-colour: the colour section on one rendered float32 RGB image.
//
//   fpk_probe edit-auto-colour <rendered.px> <reading.json> <values.json|-> <skin.px|-> <intent|->
//
// reading.json: scene, light, faces, dominant, tags (the SceneReading fields _colour reads).
// values.json: the dict passed into _colour. "-" is {}.
// skin.px: uint8 mask, nonzero = True. "-" is None.
// intent: passed to the sky lines (auto_settings.py:1988). "-" skips those lines.
//
// stdout:
//   mean <little-endian float64 hex>
//   vibrance <int>
//   saturation <int or ->
//   nvalues <count>
//   value <key> <i int | d hex64>
//   nhsl <count>
//   hsl <band> <hue> <saturation> <luminance>

#include "registry.h"
#include "io.h"

#include <cmath>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>

#include <opencv2/core.hpp>

#include "auto_colour.h"
#include "json_util.h"

namespace {

std::string readText(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("could not read " + path);
    std::ostringstream body;
    body << in.rdbuf();
    return body.str();
}

cv::Mat readPx(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("could not read " + path);
    std::string header;
    std::getline(in, header);
    if (!header.empty() && header.back() == '\r') header.pop_back();
    std::istringstream hs(header);
    int height = 0, width = 0, channels = 0;
    std::string dtype;
    hs >> height >> width >> channels >> dtype;
    if (!hs || height < 0 || width < 0 || channels < 1) throw std::runtime_error("px header " + path);
    int depth = -1;
    if (dtype == "u8") depth = CV_8U;
    else if (dtype == "f32") depth = CV_32F;
    else if (dtype == "f64") depth = CV_64F;
    else throw std::runtime_error("px dtype " + dtype);
    cv::Mat image(height, width, CV_MAKETYPE(depth, channels));
    const auto bytes = static_cast<std::streamsize>(image.total() * image.elemSize());
    if (bytes > 0 && !in.read(reinterpret_cast<char *>(image.data), bytes))
        throw std::runtime_error("short px " + path);
    return image;
}

fpk::edit::SceneReading readingFrom(const fpk::editjson::Json &json) {
    if (json.type != fpk::editjson::Json::Type::Object) throw std::runtime_error("reading json");
    fpk::edit::SceneReading reading;
    reading.scene = json.str("scene");
    reading.tags = json.strings("tags");
    reading.faces = static_cast<int>(json.number("faces", 0));
    const fpk::editjson::Json *light = json.find("light");
    if (light != nullptr && light->type == fpk::editjson::Json::Type::String) reading.light = light->s;
    reading.dominant = json.str("dominant");
    return reading;
}

fpk::edit::PanelValues valuesFrom(const fpk::editjson::Json &json) {
    if (json.type != fpk::editjson::Json::Type::Object) throw std::runtime_error("values json");
    fpk::edit::PanelValues values;
    for (const auto &item : json.o) {
        if (item.second.type != fpk::editjson::Json::Type::Number) continue;
        const double n = item.second.n;
        const bool isInt = std::isfinite(n) && n == std::trunc(n) && std::fabs(n) < 9007199254740992.0;
        values.emplace_back(item.first, fpk::edit::PanelNumber{n, isInt});
    }
    return values;
}

const fpk::edit::PanelNumber *findValue(const fpk::edit::PanelValues &values, const std::string &key) {
    for (const auto &item : values) {
        if (item.first == key) return &item.second;
    }
    return nullptr;
}

void printValue(const fpk::edit::PanelNumber &number) {
    if (number.isInt) {
        std::cout << "i " << static_cast<long long>(number.n);
        return;
    }
    std::cout << "d " << fpk::probe::hexFloat64(number.n);
}

}  // namespace

int editAutoColour(int argc, char **argv) {
    try {
        if (argc != 7) {
            std::cerr << "usage: edit-auto-colour <rendered.px> <reading.json> <values.json|-> <skin.px|-> <intent|->\n";
            return 2;
        }
        const cv::Mat rendered = readPx(argv[2]);
        const fpk::edit::SceneReading reading = readingFrom(fpk::editjson::parseJson(readText(argv[3])));
        fpk::edit::PanelValues values;
        if (std::string(argv[4]) != "-") values = valuesFrom(fpk::editjson::parseJson(readText(argv[4])));
        cv::Mat skin;
        if (std::string(argv[5]) != "-") skin = readPx(argv[5]);
        double mean = 0;
        auto result = fpk::edit::colourOnRender(rendered, values, reading, skin, &mean);
        if (std::string(argv[6]) != "-") fpk::edit::colourSky(result.second, argv[6], reading);

        std::cout << "mean " << fpk::probe::hexFloat64(mean) << '\n';
        const fpk::edit::PanelNumber *vibrance = findValue(result.first, "vibrance");
        const fpk::edit::PanelNumber *saturation = findValue(result.first, "saturation");
        if (vibrance == nullptr || !vibrance->isInt) throw std::runtime_error("vibrance missing");
        std::cout << "vibrance " << static_cast<long long>(vibrance->n) << '\n';
        if (saturation == nullptr) std::cout << "saturation -\n";
        else {
            if (!saturation->isInt) throw std::runtime_error("saturation is not an int");
            std::cout << "saturation " << static_cast<long long>(saturation->n) << '\n';
        }
        std::cout << "nvalues " << result.first.size() << '\n';
        for (const auto &item : result.first) {
            std::cout << "value " << item.first << ' ';
            printValue(item.second);
            std::cout << '\n';
        }
        std::cout << "nhsl " << result.second.size() << '\n';
        for (const auto &band : result.second) {
            std::cout << "hsl " << band.first << ' ' << band.second.hue << ' ' << band.second.saturation << ' '
                      << band.second.luminance << '\n';
        }
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}

FPK_PROBE("edit-auto-colour", editAutoColour);
