#include "registry.h"
#include "io.h"

#include "auto_balance.h"
#include "json_util.h"

#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace fpk::edit {
// Defined in auto_exposure.cpp (auto_settings.py:326). Declared here so the probe
// can call it without including auto_exposure.h, which defines a second SceneReading.
cv::Mat greyPixels(const cv::Mat &rgb, const cv::Mat *exclude);
}  // namespace fpk::edit

namespace {

std::string readFile(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("could not read " + path);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

std::string directoryOf(const std::string &path) {
    const auto slash = path.find_last_of("/\\");
    if (slash == std::string::npos) return ".";
    return path.substr(0, slash);
}

std::string resolve(const std::string &dir, const std::string &path) {
    if (path.empty()) return {};
    if (path.size() >= 2 && path[1] == ':') return path;
    if (path[0] == '/' || path[0] == '\\') return path;
    if (dir.empty() || dir == ".") return path;
    const char sep = dir.find('/') != std::string::npos ? '/' : '\\';
    if (dir.back() == '/' || dir.back() == '\\') return dir + path;
    return dir + sep + path;
}

cv::Mat readPx(const std::string &path) {
    const std::string data = readFile(path);
    const auto nl = data.find('\n');
    if (nl == std::string::npos) throw std::runtime_error("px header " + path);
    int height = 0;
    int width = 0;
    int channels = 0;
    std::string dtype;
    {
        std::istringstream head(data.substr(0, nl));
        head >> height >> width >> channels >> dtype;
        if (!head || height < 1 || width < 1 || channels < 1) throw std::runtime_error("px header " + path);
    }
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
    const std::size_t bytes = static_cast<std::size_t>(height) * static_cast<std::size_t>(width) *
                              static_cast<std::size_t>(channels) * static_cast<std::size_t>(item);
    if (data.size() - nl - 1 != bytes) throw std::runtime_error("px size " + path);
    cv::Mat image(height, width, CV_MAKETYPE(depth, channels));
    std::memcpy(image.data, data.data() + nl + 1, bytes);
    return image;
}

cv::Mat optionalMask(const fpk::editjson::Json &obj, const char *key, const std::string &dir) {
    const fpk::editjson::Json *node = obj.find(key);
    if (node == nullptr || node->type != fpk::editjson::Json::Type::String || node->s.empty()) return {};
    cv::Mat mask = readPx(resolve(dir, node->s));
    if (mask.channels() != 1) throw std::runtime_error(std::string(key) + " mask channels");
    if (mask.depth() != CV_8U) throw std::runtime_error(std::string(key) + " mask dtype");
    return mask;
}

fpk::edit::PanelValues panelFrom(const fpk::editjson::Json &obj, const char *key) {
    fpk::edit::PanelValues values;
    const fpk::editjson::Json *node = obj.find(key);
    if (node == nullptr) return values;
    if (node->type != fpk::editjson::Json::Type::Object) throw std::runtime_error(std::string(key) + " object");
    for (const auto &item : node->o) {
        if (item.second.type != fpk::editjson::Json::Type::Number) throw std::runtime_error(item.first + " number");
        // JSON numbers are Python floats. A compare that wants a Python int must not use this loader.
        values.emplace_back(item.first, fpk::edit::PanelNumber{item.second.n, false});
    }
    return values;
}

std::string requiredString(const fpk::editjson::Json &obj, const char *key) {
    const fpk::editjson::Json *node = obj.find(key);
    if (node == nullptr || node->type != fpk::editjson::Json::Type::String) throw std::runtime_error(std::string(key) + " string");
    return node->s;
}

void printCast(const std::map<std::string, double> &cast) {
    const char *keys[] = {"warm", "green", "skin", "skinAlong", "skinHue", "skinChroma"};
    for (const char *key : keys) {
        const auto it = cast.find(key);
        if (it == cast.end()) continue;
        std::cout << key << ' ' << fpk::probe::hexFloat64(it->second) << '\n';
    }
}

void runCase(const std::string &casePath) {
    const fpk::editjson::Json spec = fpk::editjson::parseJson(readFile(casePath));
    const std::string dir = directoryOf(casePath);
    const std::string op = requiredString(spec, "op");
    fpk::edit::SceneReading reading;
    if (spec.find("scene")) reading.scene = requiredString(spec, "scene");
    if (spec.find("light")) reading.light = requiredString(spec, "light");

    if (op == "hue-gap") {
        const fpk::editjson::Json *hue = spec.find("hue");
        if (hue == nullptr || hue->type != fpk::editjson::Json::Type::Number) throw std::runtime_error("hue number");
        std::cout << fpk::probe::hexFloat64(fpk::edit::hueGap(hue->n)) << '\n';
        return;
    }

    if (op == "grey") {
        const cv::Mat rgb = readPx(resolve(dir, requiredString(spec, "rgb")));
        cv::Mat exclude = optionalMask(spec, "exclude", dir);
        const cv::Mat mask = fpk::edit::greyPixels(rgb, exclude.empty() ? nullptr : &exclude);
        const std::string out = resolve(dir, requiredString(spec, "out"));
        fpk::probe::writePx(out, mask);
        std::cout << "count " << cv::countNonZero(mask) << '\n';
        return;
    }

    if (op == "cast") {
        const cv::Mat rgb = readPx(resolve(dir, requiredString(spec, "rgb")));
        fpk::edit::WorkCopy work;
        work.greyMask = optionalMask(spec, "grey", dir);
        work.skinMask = optionalMask(spec, "skin", dir);
        printCast(fpk::edit::cast(rgb, work));
        return;
    }

    if (op == "neutral") {
        const cv::Mat rgb = readPx(resolve(dir, requiredString(spec, "rgb")));
        const std::pair<int, int> solved = fpk::edit::neutralBalance(rgb, reading);
        std::cout << "warmth " << solved.first << "\n";
        std::cout << "tint " << solved.second << "\n";
        return;
    }

    if (op == "balance") {
        fpk::edit::WorkCopy work;
        work.image = readPx(resolve(dir, requiredString(spec, "image")));
        work.greyMask = optionalMask(spec, "grey", dir);
        work.skinMask = optionalMask(spec, "skin", dir);
        work.bias = panelFrom(spec, "bias");
        if (const fpk::editjson::Json *develop = spec.find("develop")) {
            if (develop->type != fpk::editjson::Json::Type::String) throw std::runtime_error("develop string");
            work.develop = develop->s;
        }
        const fpk::edit::PanelValues values = panelFrom(spec, "values");
        std::optional<std::pair<double, double>> anchor;
        if (const fpk::editjson::Json *node = spec.find("anchor")) {
            if (node->type != fpk::editjson::Json::Type::Array || node->a.size() != 2) throw std::runtime_error("anchor");
            if (node->a[0].type != fpk::editjson::Json::Type::Number || node->a[1].type != fpk::editjson::Json::Type::Number)
                throw std::runtime_error("anchor");
            anchor = std::make_pair(node->a[0].n, node->a[1].n);
        }
        const fpk::edit::BalanceResult solved = fpk::edit::balance(work, reading, values, anchor);
        std::cout << "warmth " << solved.warmth << "\n";
        std::cout << "tint " << solved.tint << "\n";
        printCast(solved.cast);
        return;
    }

    throw std::runtime_error("unknown op " + op);
}

}  // namespace

int editAutoBalance(int argc, char **argv) {
    try {
        if (argc >= 4 && std::strcmp(argv[2], "hue-gap") == 0) {
            char *end = nullptr;
            const double hue = std::strtod(argv[3], &end);
            if (end == argv[3]) throw std::runtime_error("hue-gap number");
            std::cout << fpk::probe::hexFloat64(fpk::edit::hueGap(hue)) << '\n';
            return 0;
        }
        if (argc >= 4 && std::strcmp(argv[2], "case") == 0) {
            runCase(argv[3]);
            return 0;
        }
        std::cerr << "edit-auto-balance hue-gap <float>\n";
        std::cerr << "edit-auto-balance case <case.json>\n";
        return 1;
    } catch (const std::exception &ex) {
        std::cerr << ex.what() << '\n';
        return 1;
    }
}

FPK_PROBE("edit-auto-balance", editAutoBalance);
