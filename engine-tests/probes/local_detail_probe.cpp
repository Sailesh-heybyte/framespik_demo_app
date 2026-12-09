// edit-local_detail — local_ops.detail and local_ops.grain_soften.
//
//   edit-local_detail detail <in.px> <out.px> <scale-f64hex> <ratio-f64hex> <values> [edit-data.bin]
//   values is none, empty, or comma-separated ints (amount, radius*10, detail, masking, luma NR, colour NR).
//   stdout is "skip" or four little-endian float64 lines: luma, color, radius, sharp.
//
//   edit-local_detail grain-soften <in.px> <out.px> <amount-f64hex> <size-f64hex> <ratio-f64hex>
//       [points-f64hex sigma-f64hex | - -] [edit-data.bin]
//   "-" for both knot lists uses tuning()["grain"]. stdout is "skip" or "sigma <f64hex>".
#include "registry.h"
#include "io.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include <opencv2/core.hpp>

#include "edit_blob.h"
#include "local_detail.h"

namespace {

int hexNibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool isHexList(const std::string &text) {
    if (text.empty() || text.size() % 16 != 0) return false;
    for (char c : text)
        if (hexNibble(c) < 0) return false;
    return true;
}

double parseF64(const std::string &hex) {
    if (hex.size() != 16) throw std::invalid_argument("float64 hex wants 16 digits");
    std::uint64_t bits = 0;
    for (int i = 0; i < 8; ++i) {
        const int hi = hexNibble(hex[static_cast<std::size_t>(i) * 2]);
        const int lo = hexNibble(hex[static_cast<std::size_t>(i) * 2 + 1]);
        if (hi < 0 || lo < 0) throw std::invalid_argument("float64 hex");
        bits |= static_cast<std::uint64_t>((hi << 4) | lo) << (8 * i);
    }
    double value = 0;
    std::memcpy(&value, &bits, sizeof value);
    return value;
}

std::vector<double> parseF64List(const std::string &hex) {
    if (!isHexList(hex)) throw std::invalid_argument("float64 list hex");
    std::vector<double> out;
    out.reserve(hex.size() / 16);
    for (std::size_t i = 0; i < hex.size(); i += 16) out.push_back(parseF64(hex.substr(i, 16)));
    return out;
}

cv::Mat readProbePx(const std::string &path) {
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
    if (!(line >> height >> width >> channels >> dtype)) throw std::runtime_error("px header");
    int depth = -1;
    if (dtype == "u8") depth = CV_8U;
    else if (dtype == "f32") depth = CV_32F;
    else if (dtype == "f64") depth = CV_64F;
    else throw std::runtime_error("px dtype " + dtype);
    if (height < 0 || width < 0 || channels < 1) throw std::runtime_error("px size");
    cv::Mat image(height, width, CV_MAKETYPE(depth, channels));
    const auto bytes = static_cast<std::streamsize>(image.total() * image.elemSize());
    if (bytes > 0) {
        in.read(reinterpret_cast<char *>(image.data), bytes);
        if (in.gcount() != bytes) throw std::runtime_error("px short read");
    }
    return image;
}

std::vector<int> parseValues(const std::string &text) {
    std::vector<int> values;
    std::stringstream ss(text);
    std::string part;
    while (std::getline(ss, part, ',')) {
        if (part.empty()) throw std::invalid_argument("detail values");
        std::size_t used = 0;
        const int value = std::stoi(part, &used);
        if (used != part.size()) throw std::invalid_argument("detail values");
        values.push_back(value);
    }
    return values;
}

}  // namespace

int editLocalDetail(int argc, char **argv) {
    if (argc < 3) throw std::runtime_error("edit-local_detail detail|grain-soften ...");
    const std::string op(argv[2]);
    if (op == "detail") {
        if (argc < 8 || argc > 9) {
            throw std::runtime_error(
                "edit-local_detail detail <in.px> <out.px> <scale-f64hex> <ratio-f64hex> <values> [edit-data.bin]");
        }
        if (argc == 9) fpk::edit::loadEditBlob(argv[8]);
        const cv::Mat image = readProbePx(argv[3]);
        const double scale = parseF64(argv[5]);
        const double ratio = parseF64(argv[6]);
        const std::string valuesText(argv[7]);
        const std::vector<int> *values = nullptr;
        std::vector<int> parsed;
        if (valuesText != "none") {
            parsed = valuesText == "empty" ? std::vector<int>{} : parseValues(valuesText);
            values = &parsed;
        }
        const cv::Mat out = fpk::edit::detail(image, values, scale, ratio);
        fpk::probe::writePx(argv[4], out);
        if (values == nullptr || values->empty() || scale == 0.0) {
            std::cout << "skip\n";
            return 0;
        }
        const int amount = (*values)[0];
        const int radius10 = (*values)[1];
        const double lumaAmount = static_cast<double>((*values)[4]) * scale;
        const double colorAmount = static_cast<double>((*values)[5]) * scale;
        const double radius = std::max(0.5, std::min(3.0, static_cast<double>(radius10) / 10.0));
        const double sharpAmount = static_cast<double>(amount) * scale;
        std::cout << "luma " << fpk::probe::hexFloat64(lumaAmount) << '\n';
        std::cout << "color " << fpk::probe::hexFloat64(colorAmount) << '\n';
        std::cout << "radius " << fpk::probe::hexFloat64(radius) << '\n';
        std::cout << "sharp " << fpk::probe::hexFloat64(sharpAmount) << '\n';
        return 0;
    }
    if (op == "grain-soften") {
        if (argc < 8) {
            throw std::runtime_error(
                "edit-local_detail grain-soften <in.px> <out.px> <amount-f64hex> <size-f64hex> <ratio-f64hex> "
                "[points-f64hex sigma-f64hex] [edit-data.bin]");
        }
        std::vector<std::string> extra;
        for (int i = 8; i < argc; ++i) extra.emplace_back(argv[i]);
        if (!extra.empty() && extra.back() != "-" && !isHexList(extra.back())) {
            fpk::edit::loadEditBlob(extra.back());
            extra.pop_back();
        }
        const fpk::edit::Tune *params = nullptr;
        fpk::edit::Tune tune;
        if (extra.empty() || (extra.size() == 2 && extra[0] == "-" && extra[1] == "-")) {
            params = nullptr;
        } else if (extra.size() == 2) {
            fpk::edit::TuneValue points;
            points.isList = true;
            points.list = parseF64List(extra[0]);
            fpk::edit::TuneValue sigmas;
            sigmas.isList = true;
            sigmas.list = parseF64List(extra[1]);
            tune.emplace("soften_points", std::move(points));
            tune.emplace("soften_sigma", std::move(sigmas));
            params = &tune;
        } else {
            throw std::runtime_error("grain-soften knot lists are two hex strings or - -");
        }
        const cv::Mat image = readProbePx(argv[3]);
        const double amount = parseF64(argv[5]);
        const double size = parseF64(argv[6]);
        const double ratio = parseF64(argv[7]);
        const cv::Mat out = fpk::edit::grainSoften(image, amount, size, ratio, params);
        fpk::probe::writePx(argv[4], out);
        if (amount <= 0.0) {
            std::cout << "skip\n";
            return 0;
        }
        std::cout << "sigma " << fpk::probe::hexFloat64(fpk::edit::grainSoftenSigma(size, ratio, params)) << '\n';
        return 0;
    }
    throw std::runtime_error("edit-local_detail detail|grain-soften");
}

FPK_PROBE("edit-local_detail", editLocalDetail);
