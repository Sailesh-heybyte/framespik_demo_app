// edit-grade_measured <rgb.px> <case.json> <out.px>
//
// rgb.px is float32 RGB, 0..1, the array apply_grade passes to _measured_develop.
// case.json is written by compare_grade_measured.py. Floats are little-endian hex
// (struct.pack('<d'> / '<f')), so the probe sees the same bits as the desktop call.
// out.px is the float32 RGB _measured_develop returns.

#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include <opencv2/core.hpp>

#include "grade_measured.h"
#include "json_util.h"

#include "io.h"
#include "registry.h"

namespace {

std::string readFile(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("could not read " + path);
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

int hexNibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    throw std::runtime_error("hex digit");
}

double hexF64(const std::string &hex) {
    if (hex.size() != 16) throw std::runtime_error("float64 hex");
    std::uint64_t bits = 0;
    for (int i = 0; i < 8; ++i) {
        const unsigned byte = (hexNibble(hex[i * 2]) << 4) | hexNibble(hex[i * 2 + 1]);
        bits |= static_cast<std::uint64_t>(byte) << (8 * i);
    }
    double value = 0;
    std::memcpy(&value, &bits, sizeof value);
    return value;
}

std::vector<float> hexF32s(const std::string &hex) {
    if (hex.size() % 8 != 0) throw std::runtime_error("float32 hex");
    std::vector<float> out(hex.size() / 8);
    for (size_t i = 0; i < out.size(); ++i) {
        std::uint32_t bits = 0;
        for (int b = 0; b < 4; ++b) {
            const unsigned byte = (hexNibble(hex[i * 8 + b * 2]) << 4) | hexNibble(hex[i * 8 + b * 2 + 1]);
            bits |= static_cast<std::uint32_t>(byte) << (8 * b);
        }
        std::memcpy(&out[i], &bits, sizeof out[i]);
    }
    return out;
}

cv::Mat readPx(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("could not read " + path);
    std::string header;
    std::getline(in, header);
    if (!header.empty() && header.back() == '\r') header.pop_back();
    std::istringstream line(header);
    int height = 0, width = 0, channels = 0;
    std::string dtype;
    if (!(line >> height >> width >> channels >> dtype)) throw std::runtime_error("px header " + path);
    if (dtype != "f32" || channels != 3 || height < 0 || width < 0) throw std::runtime_error("px wants f32 RGB " + path);
    const std::size_t bytes = static_cast<std::size_t>(height) * static_cast<std::size_t>(width) * 3u * 4u;
    cv::Mat image(height, width, CV_32FC3);
    if (bytes) {
        in.read(reinterpret_cast<char *>(image.data), static_cast<std::streamsize>(bytes));
        if (static_cast<std::size_t>(in.gcount()) != bytes) throw std::runtime_error("px short " + path);
    }
    return image;
}

const fpk::editjson::Json *field(const fpk::editjson::Json &object, const char *key) {
    if (object.type != fpk::editjson::Json::Type::Object) throw std::runtime_error(std::string(key) + " parent");
    return object.find(key);
}

const fpk::editjson::Json &need(const fpk::editjson::Json &object, const char *key) {
    const fpk::editjson::Json *found = field(object, key);
    if (!found) throw std::runtime_error(std::string("missing ") + key);
    return *found;
}

double needF64(const fpk::editjson::Json &value, const char *what) {
    if (value.type != fpk::editjson::Json::Type::String) throw std::runtime_error(std::string(what) + " hex");
    return hexF64(value.s);
}

std::optional<double> maybeF64(const fpk::editjson::Json &value, const char *what) {
    if (value.type == fpk::editjson::Json::Type::Null) return std::nullopt;
    return needF64(value, what);
}

std::vector<int> intList(const fpk::editjson::Json &value, const char *what) {
    if (value.type != fpk::editjson::Json::Type::Array) throw std::runtime_error(std::string(what) + " list");
    std::vector<int> out;
    for (const fpk::editjson::Json &item : value.a) {
        if (item.type != fpk::editjson::Json::Type::Number) throw std::runtime_error(std::string(what) + " int");
        const double n = item.n;
        if (!std::isfinite(n) || n != std::trunc(n)) throw std::runtime_error(std::string(what) + " int");
        out.push_back(static_cast<int>(n));
    }
    return out;
}

std::optional<std::vector<int>> maybeInts(const fpk::editjson::Json &object, const char *key) {
    const fpk::editjson::Json &value = need(object, key);
    if (value.type == fpk::editjson::Json::Type::Null) return std::nullopt;
    return intList(value, key);
}

std::optional<fpk::edit::BakedLut> loadLut(const fpk::editjson::Json &value, const std::filesystem::path &dir, const char *what) {
    if (value.type == fpk::editjson::Json::Type::Null) return std::nullopt;
    if (value.type != fpk::editjson::Json::Type::String) throw std::runtime_error(std::string(what) + " path");
    const cv::Mat tiles = readPx((dir / value.s).string());
    if (tiles.rows < 2 || tiles.cols != tiles.rows * tiles.rows) throw std::runtime_error(std::string(what) + " tiles");
    fpk::edit::BakedLut lut;
    lut.size = tiles.rows;
    lut.tiles = tiles;
    return lut;
}

fpk::edit::MeasuredWheels loadWheels(const fpk::editjson::Json &value) {
    fpk::edit::MeasuredWheels wheels;
    if (value.type == fpk::editjson::Json::Type::Null) return wheels;
    if (value.type != fpk::editjson::Json::Type::Object) throw std::runtime_error("wheels");
    wheels.present = true;
    wheels.blend = needF64(need(value, "blend"), "blend");
    wheels.balance = needF64(need(value, "balance"), "balance");
    const fpk::editjson::Json &regions = need(value, "regions");
    if (regions.type != fpk::editjson::Json::Type::Array) throw std::runtime_error("wheels regions");
    for (const fpk::editjson::Json &row : regions.a) {
        if (row.type != fpk::editjson::Json::Type::Array || row.a.size() != 4 || row.a[0].type != fpk::editjson::Json::Type::String)
            throw std::runtime_error("wheel region");
        std::array<double, 3> hsl = {needF64(row.a[1], "hue"), needF64(row.a[2], "sat"), needF64(row.a[3], "lum")};
        wheels.regions.emplace_back(row.a[0].s, hsl);
    }
    return wheels;
}

}  // namespace

int editGradeMeasured(int argc, char **argv) {
    if (argc < 5) {
        std::cerr << "usage: fpk_probe edit-grade_measured <rgb.px> <case.json> <out.px>\n";
        return 2;
    }
    try {
        const cv::Mat rgb = readPx(argv[2]);
        const std::filesystem::path jsonPath(argv[3]);
        const fpk::editjson::Json specJson = fpk::editjson::parseJson(readFile(argv[3]));
        const std::filesystem::path dir = jsonPath.parent_path();

        std::map<std::string, double> amount;
        const fpk::editjson::Json &amountJson = need(specJson, "amount");
        if (amountJson.type != fpk::editjson::Json::Type::Object) throw std::runtime_error("amount");
        for (const auto &item : amountJson.o) amount[item.first] = needF64(item.second, item.first.c_str());

        fpk::edit::MeasuredGroups measured;
        measured.light = loadLut(need(specJson, "light"), dir, "light");
        measured.tone = loadLut(need(specJson, "tone"), dir, "tone");
        measured.colour = loadLut(need(specJson, "colour"), dir, "colour");
        measured.finish = loadLut(need(specJson, "finish"), dir, "finish");
        const fpk::editjson::Json &parametric = need(specJson, "parametric");
        if (parametric.type != fpk::editjson::Json::Type::Bool) throw std::runtime_error("parametric");
        measured.parametric = parametric.b;
        measured.key = maybeF64(need(specJson, "key"), "key");

        fpk::edit::MeasuredLayer layer;
        layer.lookLut = loadLut(need(specJson, "look"), dir, "look");
        layer.rgbLut = loadLut(need(specJson, "rgb"), dir, "rgb");

        const fpk::editjson::Json &extraJson = need(specJson, "extra");
        fpk::edit::MeasuredExtra extra;
        const fpk::editjson::Json &tables = need(extraJson, "tables");
        if (tables.type != fpk::editjson::Json::Type::Object) throw std::runtime_error("tables");
        for (const auto &item : tables.o) {
            if (item.second.type != fpk::editjson::Json::Type::String) throw std::runtime_error("table " + item.first);
            extra.tables[item.first] = hexF32s(item.second.s);
        }
        const fpk::editjson::Json &mixer = need(extraJson, "mixer");
        if (mixer.type != fpk::editjson::Json::Type::Object) throw std::runtime_error("mixer");
        for (const auto &item : mixer.o) extra.mixer[item.first] = needF64(item.second, item.first.c_str());
        extra.wheels = loadWheels(need(extraJson, "wheels"));

        const fpk::editjson::Json &develop = need(specJson, "spec");
        fpk::edit::MeasuredSpec spec;
        spec.fx = maybeInts(develop, "fx");
        spec.crop = maybeInts(develop, "crop");
        spec.para = maybeInts(develop, "para");
        spec.mono = maybeInts(develop, "mono");

        std::map<std::string, fpk::edit::CurvePoints> curves;
        const fpk::editjson::Json &curveJson = need(specJson, "curves");
        if (curveJson.type != fpk::editjson::Json::Type::Object) throw std::runtime_error("curves");
        for (const auto &channel : curveJson.o) {
            if (channel.second.type != fpk::editjson::Json::Type::Array) throw std::runtime_error("curve " + channel.first);
            fpk::edit::CurvePoints points;
            for (const fpk::editjson::Json &point : channel.second.a) {
                if (point.type != fpk::editjson::Json::Type::Array || point.a.size() != 2) throw std::runtime_error("curve point");
                points.emplace_back(needF64(point.a[0], "x"), needF64(point.a[1], "y"));
            }
            curves[channel.first] = std::move(points);
        }

        const fpk::editjson::Json &mono = need(specJson, "mono");
        if (mono.type != fpk::editjson::Json::Type::Bool) throw std::runtime_error("mono");
        const double scale = needF64(need(specJson, "scale"), "scale");

        const cv::Mat out = fpk::edit::measuredDevelop(rgb, amount, measured, layer, extra, spec, curves, mono.b, scale);
        fpk::probe::writePx(argv[4], out);
        return 0;
    } catch (const fpk::edit::RenderStopped &) {
        std::cerr << "RenderStopped\n";
        return 3;
    } catch (const std::exception &err) {
        std::cerr << err.what() << '\n';
        return 1;
    }
}

FPK_PROBE("edit-grade_measured", editGradeMeasured);
