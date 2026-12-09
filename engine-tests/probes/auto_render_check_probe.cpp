#include "registry.h"

#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "auto_render.h"
#include "io.h"
#include "json_util.h"

namespace {

using Json = fpk::editjson::Json;

std::string readFile(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("could not read " + path);
    std::ostringstream body;
    body << in.rdbuf();
    return body.str();
}

void writeFile(const std::string &path, const std::string &body) {
    std::ofstream out(path, std::ios::binary);
    if (!out) throw std::runtime_error("could not write " + path);
    out << body;
}

cv::Mat readPx(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("could not read " + path);
    std::string header;
    std::getline(in, header);
    if (!header.empty() && header.back() == '\r') header.pop_back();
    std::istringstream head(header);
    int height = 0, width = 0, channels = 0;
    std::string dtype;
    head >> height >> width >> channels >> dtype;
    if (!head || height < 1 || width < 1 || (channels != 1 && channels != 3))
        throw std::runtime_error("bad px header " + path);
    int depth = 0;
    if (dtype == "u8") depth = CV_8U;
    else if (dtype == "f32") depth = CV_32F;
    else if (dtype == "f64") depth = CV_64F;
    else throw std::runtime_error("bad px dtype " + dtype);
    const int type = CV_MAKETYPE(depth, channels);
    cv::Mat image(height, width, type);
    const auto bytes = static_cast<std::streamsize>(image.total() * image.elemSize());
    in.read(reinterpret_cast<char *>(image.data), bytes);
    if (in.gcount() != bytes) throw std::runtime_error("short px " + path);
    return image;
}

Json readJson(const std::string &path) { return fpk::editjson::parseJson(readFile(path)); }

std::optional<Json> optionalObject(const Json &value, const char *what) {
    if (value.type == Json::Type::Null) return std::nullopt;
    if (value.type != Json::Type::Object) throw std::runtime_error(std::string(what) + " must be an object or null");
    return value;
}

Json objectOrEmpty(const Json &value, const char *what) {
    if (value.type == Json::Type::Null) {
        Json obj;
        obj.type = Json::Type::Object;
        return obj;
    }
    if (value.type != Json::Type::Object) throw std::runtime_error(std::string(what) + " must be an object");
    return value;
}

fpk::edit::WorkCopy loadWork(const std::string &imagePath, const std::string &biasPath, const std::string &developPath) {
    fpk::edit::WorkCopy work;
    work.image = readPx(imagePath);
    if (work.image.type() != CV_8UC3) throw std::runtime_error("work image must be u8 RGB");
    work.bias = objectOrEmpty(readJson(biasPath), "bias");
    work.develop = readFile(developPath);
    return work;
}

void writeNumbers(std::ostream &out, const char *label, const std::optional<Json> &value) {
    if (!value) {
        out << label << " none\n";
        return;
    }
    out << label << ' ' << value->o.size() << '\n';
    for (const auto &item : value->o) {
        if (item.second.type != Json::Type::Number) throw std::runtime_error(std::string(label) + " value is not a number");
        out << item.first << ' ' << fpk::probe::hexFloat64(item.second.n) << '\n';
    }
}

int meanLCommand(int argc, char **argv) {
    if (argc != 4) throw std::runtime_error("mean-l <in.px>");
    const cv::Mat rgb = readPx(argv[3]);
    std::cout << fpk::probe::hexFloat64(static_cast<double>(fpk::edit::meanL(rgb))) << '\n';
    return 0;
}

int detailCommand(int argc, char **argv) {
    if (argc != 5) throw std::runtime_error("detail-lost <before.px> <after.px>");
    const auto lost = fpk::edit::detailLost(readPx(argv[3]), readPx(argv[4]));
    std::cout << fpk::probe::hexFloat64(lost.first) << ' ' << fpk::probe::hexFloat64(lost.second) << '\n';
    return 0;
}

int evenCommand(int argc, char **argv) {
    if (argc != 4) throw std::runtime_error("even <in.json>");
    const std::optional<Json> out = fpk::edit::evenParametric(optionalObject(readJson(argv[3]), "parametric"));
    writeNumbers(std::cout, "parametric", out);
    return 0;
}

int renderCommand(int argc, char **argv) {
    if (argc != 10) throw std::runtime_error("render <image.px> <values.json> <hsl.json> <parametric.json> <bias.json> <develop> <out.px>");
    fpk::edit::WorkCopy work = loadWork(argv[3], argv[7], argv[8]);
    const Json values = objectOrEmpty(readJson(argv[4]), "values");
    const Json hsl = objectOrEmpty(readJson(argv[5]), "hsl");
    const std::optional<Json> parametric = optionalObject(readJson(argv[6]), "parametric");
    const cv::Mat shown = fpk::edit::renderNatural(work, values, hsl, parametric);
    fpk::probe::writePx(argv[9], shown);
    std::cout << "ok\n";
    return 0;
}

int panelCommand(int argc, char **argv) {
    if (argc != 8) throw std::runtime_error("panel <image.px> <panel.json> <bias.json> <develop> <out.px>");
    fpk::edit::WorkCopy work = loadWork(argv[3], argv[5], argv[6]);
    const Json panel = objectOrEmpty(readJson(argv[4]), "panel");
    const cv::Mat shown = fpk::edit::panelRgb(work, panel);
    fpk::probe::writePx(argv[7], shown);
    std::cout << "ok\n";
    return 0;
}

int checkCommand(int argc, char **argv) {
    if (argc != 11)
        throw std::runtime_error(
            "check <image.px> <values.json> <hsl.json> <parametric.json> <intent> <bias.json> <develop> <out-prefix>");
    fpk::edit::WorkCopy work = loadWork(argv[3], argv[8], argv[9]);
    Json values = objectOrEmpty(readJson(argv[4]), "values");
    const Json hsl = objectOrEmpty(readJson(argv[5]), "hsl");
    std::optional<Json> parametric = optionalObject(readJson(argv[6]), "parametric");
    const std::string intent = argv[7];
    const cv::Mat shown = fpk::edit::naturalRenderCheck(work, values, hsl, parametric, intent);
    const std::string prefix = argv[10];
    fpk::probe::writePx(prefix + ".px", shown);
    writeFile(prefix + ".develop", work.develop);
    std::ofstream text(prefix + ".txt", std::ios::binary);
    if (!text) throw std::runtime_error("could not write " + prefix + ".txt");
    writeNumbers(text, "values", std::optional<Json>(values));
    writeNumbers(text, "parametric", parametric);
    std::cout << "ok\n";
    return 0;
}

}  // namespace

int editAutoRenderCheck(int argc, char **argv) {
    try {
        if (argc < 3) throw std::runtime_error("edit-auto_render_check <mean-l|detail-lost|even|render|panel|check> ...");
        const std::string op = argv[2];
        if (op == "mean-l") return meanLCommand(argc, argv);
        if (op == "detail-lost") return detailCommand(argc, argv);
        if (op == "even") return evenCommand(argc, argv);
        if (op == "render") return renderCommand(argc, argv);
        if (op == "panel") return panelCommand(argc, argv);
        if (op == "check") return checkCommand(argc, argv);
        throw std::runtime_error("unknown edit-auto_render_check op " + op);
    } catch (const std::exception &ex) {
        std::fprintf(stderr, "%s\n", ex.what());
        return 1;
    }
}

FPK_PROBE("edit-auto_render_check", editAutoRenderCheck);
