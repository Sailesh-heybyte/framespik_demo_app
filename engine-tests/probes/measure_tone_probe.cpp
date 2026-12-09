// fpk_probe edit-measure-tone approx <out.px>
// fpk_probe edit-measure-tone exposure <stops> <in.px> <out.px>
// fpk_probe edit-measure-tone curve-table <points.px> <out.px>
// fpk_probe edit-measure-tone apply <rgb.px> <table.px> <out.px>
// fpk_probe edit-measure-tone point <rgb.px> <table.px> <out.px>
// fpk_probe edit-measure-tone base-tone <rgb.px> -|<curve.px> <out.px>
// fpk_probe edit-measure-tone fit <x.px> <y.px> <out.px>
// fpk_probe edit-measure-tone residual <x.px> <y.px> <curve.px>
// fpk_probe edit-measure-tone store-path
// fpk_probe edit-measure-tone dumps <points.px> <note>
// fpk_probe edit-measure-tone save-roundtrip <points.px> <note> <out.px>
// fpk_probe edit-measure-tone lightroom <jpg> <width> <height> <out.px>
// fpk_probe edit-measure-tone samples <raw> <export.jpg> <x.px> <y.px>
//
// stops is a decimal or hex: plus 16 little-endian float64 hex digits.
// residual prints one little-endian float64 hex line.
// dumps prints the JSON text with no added newline.
// base-tone's curve argument "-" is None.
// A .px file is the probe layout in probes/io.h.

#include <cstdint>
#include <cstring>
#include <exception>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include <opencv2/core.hpp>

#include "io.h"
#include "camera_raw/measure.h"
#include "registry.h"
#include "tone.h"

namespace {

int usage() {
    std::cerr << "edit-measure-tone approx <out.px>\n"
                 "edit-measure-tone exposure <stops> <in.px> <out.px>\n"
                 "edit-measure-tone curve-table <points.px> <out.px>\n"
                 "edit-measure-tone apply <rgb.px> <table.px> <out.px>\n"
                 "edit-measure-tone point <rgb.px> <table.px> <out.px>\n"
                 "edit-measure-tone base-tone <rgb.px> -|<curve.px> <out.px>\n"
                 "edit-measure-tone fit <x.px> <y.px> <out.px>\n"
                 "edit-measure-tone residual <x.px> <y.px> <curve.px>\n"
                 "edit-measure-tone store-path\n"
                 "edit-measure-tone dumps <points.px> <note>\n"
                 "edit-measure-tone save-roundtrip <points.px> <note> <out.px>\n"
                 "edit-measure-tone lightroom <jpg> <width> <height> <out.px>\n"
                 "edit-measure-tone samples <raw> <export.jpg> <x.px> <y.px>\n";
    return 2;
}

int hexNibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

double parseStops(const std::string &text) {
    if (text.rfind("hex:", 0) == 0) {
        const std::string hex = text.substr(4);
        if (hex.size() != 16) throw std::runtime_error("stops hex wants 16 digits");
        unsigned char bytes[8];
        for (int i = 0; i < 8; ++i) {
            const int hi = hexNibble(hex[static_cast<std::size_t>(i * 2)]);
            const int lo = hexNibble(hex[static_cast<std::size_t>(i * 2 + 1)]);
            if (hi < 0 || lo < 0) throw std::runtime_error("stops hex is not hex");
            bytes[i] = static_cast<unsigned char>((hi << 4) | lo);
        }
        double value = 0;
        std::memcpy(&value, bytes, sizeof value);
        return value;
    }
    std::size_t used = 0;
    const double value = std::stod(text, &used);
    if (used != text.size()) throw std::runtime_error("stops is not a float");
    return value;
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
    if (!(line >> height >> width >> channels >> dtype)) throw std::runtime_error("px header " + path);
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
    if (height < 0 || width < 0 || channels < 1) throw std::runtime_error("px size " + path);
    const std::size_t bytes = static_cast<std::size_t>(height) * static_cast<std::size_t>(width) *
                              static_cast<std::size_t>(channels) * static_cast<std::size_t>(item);
    std::vector<unsigned char> body(bytes);
    if (bytes) in.read(reinterpret_cast<char *>(body.data()), static_cast<std::streamsize>(bytes));
    if (static_cast<std::size_t>(in.gcount()) != bytes) throw std::runtime_error("px body is short " + path);
    cv::Mat image(height, width, CV_MAKETYPE(depth, channels));
    if (bytes) std::memcpy(image.data, body.data(), bytes);
    return image;
}

}  // namespace

int editMeasureTone(int argc, char **argv) {
    try {
        if (argc < 3) return usage();
        const std::string op = argv[2];
        if (op == "approx" && argc == 4) {
            fpk::probe::writePx(argv[3], fpk::edit::approximateBaseCurve());
            return 0;
        }
        if (op == "exposure" && argc == 6) {
            fpk::probe::writePx(argv[5], fpk::edit::exposureGain(readPx(argv[4]), parseStops(argv[3])));
            return 0;
        }
        if (op == "curve-table" && argc == 5) {
            fpk::probe::writePx(argv[4], fpk::edit::curveTable(readPx(argv[3])));
            return 0;
        }
        if (op == "apply" && argc == 6) {
            fpk::probe::writePx(argv[5], fpk::edit::applyRgbTone(readPx(argv[3]), readPx(argv[4])));
            return 0;
        }
        if (op == "point" && argc == 6) {
            fpk::probe::writePx(argv[5], fpk::edit::pointCurve(readPx(argv[3]), readPx(argv[4])));
            return 0;
        }
        if (op == "base-tone" && argc == 6) {
            const std::string curve = argv[4];
            if (curve == "-") {
                fpk::probe::writePx(argv[5], fpk::edit::baseTone(readPx(argv[3]), nullptr));
            } else {
                const cv::Mat knots = readPx(curve);
                fpk::probe::writePx(argv[5], fpk::edit::baseTone(readPx(argv[3]), &knots));
            }
            return 0;
        }
        if (op == "fit" && argc == 6) {
            fpk::probe::writePx(argv[5], fpk::edit::fit(readPx(argv[3]), readPx(argv[4])));
            return 0;
        }
        if (op == "residual" && argc == 6) {
            const double value = fpk::edit::residual(readPx(argv[3]), readPx(argv[4]), readPx(argv[5]));
            std::cout << fpk::probe::hexFloat64(value) << '\n';
            return 0;
        }
        if (op == "store-path" && argc == 3) {
            std::cout << fpk::edit::curveStorePath().string() << '\n';
            return 0;
        }
        if (op == "dumps" && argc == 5) {
            std::cout << fpk::edit::saveBaseCurveJson(readPx(argv[3]), argv[4]);
            return 0;
        }
        if (op == "save-roundtrip" && argc == 6) {
            fpk::edit::saveBaseCurve(readPx(argv[3]), argv[4]);
            fpk::probe::writePx(argv[5], fpk::edit::baseCurve());
            return 0;
        }
        if (op == "lightroom" && argc == 7) {
            fpk::probe::writePx(argv[6], fpk::edit::lightroom(argv[3], std::stoi(argv[4]), std::stoi(argv[5])));
            return 0;
        }
        if (op == "samples" && argc == 7) {
            const auto pair = fpk::edit::samples(argv[3], argv[4]);
            fpk::probe::writePx(argv[5], pair.first);
            fpk::probe::writePx(argv[6], pair.second);
            return 0;
        }
        return usage();
    } catch (const std::exception &ex) {
        std::cerr << ex.what() << '\n';
        return 1;
    }
}

FPK_PROBE("edit-measure-tone", editMeasureTone);
