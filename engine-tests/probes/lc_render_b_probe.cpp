// Probe for lc_render.py from _apply_lut through render_display.
#include "registry.h"
#include "io.h"

#include "lc_render_b.h"

#include <cctype>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

void fail(const std::string &message) { throw std::runtime_error(message); }

std::string trim(std::string text) {
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) text.erase(text.begin());
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) text.pop_back();
    if (!text.empty() && text.back() == '\r') text.pop_back();
    return text;
}

cv::Mat readPx(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) fail("could not read " + path);
    std::string header;
    std::getline(in, header);
    header = trim(header);
    std::istringstream head(header);
    int height = 0;
    int width = 0;
    int channels = 0;
    std::string dtype;
    if (!(head >> height >> width >> channels >> dtype)) fail("px header " + path);
    const int depth = dtype == "f32" ? CV_32F : dtype == "f64" ? CV_64F : dtype == "u8" ? CV_8U : -1;
    if (depth < 0 || height < 0 || width < 0 || channels < 1) fail("px header " + path);
    const int item = depth == CV_8U ? 1 : depth == CV_32F ? 4 : 8;
    const std::streamsize bytes = static_cast<std::streamsize>(height) * width * channels * item;
    cv::Mat image(height, width, CV_MAKETYPE(depth, channels));
    in.read(reinterpret_cast<char *>(image.data), bytes);
    if (in.gcount() != bytes) fail("px short " + path);
    return image;
}

std::vector<double> splitDoubles(const std::string &body) {
    std::vector<double> values;
    std::stringstream stream(body);
    std::string piece;
    while (std::getline(stream, piece, ',')) {
        piece = trim(piece);
        if (piece.empty()) continue;
        char *end = nullptr;
        const double value = std::strtod(piece.c_str(), &end);
        if (end == piece.c_str()) fail("bad number " + piece);
        values.push_back(value);
    }
    return values;
}

std::vector<int> splitInts(const std::string &body) {
    std::vector<int> values;
    for (double value : splitDoubles(body)) values.push_back(static_cast<int>(value));
    return values;
}

double argNumber(const char *text) {
    if (text == nullptr) fail("missing number");
    char *end = nullptr;
    const double value = std::strtod(text, &end);
    if (end == text) fail(std::string("bad number ") + text);
    return value;
}

struct Request {
    std::map<std::string, double> values;
    std::map<std::string, fpk::edit::CurvePoints> curves;
    fpk::edit::LcSpec spec;
    const fpk::edit::CropBox *frame = nullptr;
    fpk::edit::CropBox box{};
};

Request readRequest(const std::string &path) {
    std::ifstream in(path);
    if (!in) fail("could not read " + path);
    Request request;
    fpk::edit::HslMap hsl;
    fpk::edit::Wheels wheels;
    bool hasHsl = false;
    bool hasWheels = false;
    std::string line;
    while (std::getline(in, line)) {
        line = trim(line);
        if (line.empty() || line[0] == '#') continue;
        const auto eq = line.find('=');
        if (eq == std::string::npos) fail("request line " + line);
        const std::string key = trim(line.substr(0, eq));
        const std::string body = trim(line.substr(eq + 1));
        const auto dot = key.find('.');
        if (dot == std::string::npos) {
            if (key == "detail") request.spec.detail = splitDoubles(body);
            else if (key == "cal") request.spec.cal = splitDoubles(body);
            else if (key == "fx") request.spec.fx = splitDoubles(body);
            else if (key == "para") request.spec.para = splitInts(body);
            else if (key == "hsl") hasHsl = true;
            else if (key == "wheels") hasWheels = true;
            else if (key == "frame") {
                if (body != "-") {
                    const std::vector<double> box = splitDoubles(body);
                    if (box.size() != 4) fail("frame wants four numbers");
                    request.box = {static_cast<int>(box[0]), static_cast<int>(box[1]), static_cast<int>(box[2]),
                                   static_cast<int>(box[3])};
                    request.frame = &request.box;
                }
            } else {
                if (body.empty()) fail("slider " + key);
                request.values[key] = argNumber(body.c_str());
            }
            continue;
        }
        const std::string head = key.substr(0, dot);
        const std::string name = key.substr(dot + 1);
        if (head == "hsl") {
            hasHsl = true;
            hsl[name] = splitDoubles(body);
        } else if (head == "wheels") {
            hasWheels = true;
            if (name == "blend") wheels.blend = argNumber(body.c_str());
            else if (name == "balance") wheels.balance = argNumber(body.c_str());
            else wheels.regions[name] = splitDoubles(body);
        } else if (head == "curve") {
            const std::vector<double> nums = splitDoubles(body);
            fpk::edit::CurvePoints points;
            for (std::size_t i = 0; i + 1 < nums.size(); i += 2) points.emplace_back(nums[i], nums[i + 1]);
            request.curves[name] = std::move(points);
        } else {
            fail("unknown request key " + key);
        }
    }
    if (hasHsl) request.spec.hsl = std::move(hsl);
    if (hasWheels) request.spec.wheels = std::move(wheels);
    return request;
}

void writeImage(const std::string &path, const cv::Mat &image) { fpk::probe::writePx(path, image); }

std::map<std::string, double> sliderMap(const std::string &text) {
    std::map<std::string, double> values;
    std::stringstream stream(text);
    std::string piece;
    while (std::getline(stream, piece, ',')) {
        piece = trim(piece);
        if (piece.empty()) continue;
        const auto eq = piece.find('=');
        if (eq == std::string::npos) fail("slider " + piece);
        values[trim(piece.substr(0, eq))] = argNumber(trim(piece.substr(eq + 1)).c_str());
    }
    return values;
}

}  // namespace

int editLcRenderB(int argc, char **argv) {
    try {
        if (argc < 3) {
            std::cerr << "usage: edit-lc_render_b apply-lut|calibration|luma|gamut|slider|color|vignette|grain|render ...\n";
            return 2;
        }
        const std::string op = argv[2];
        if (op == "apply-lut") {
            if (argc != 6) fail("apply-lut <lut.px> <lum.px> <out.px>");
            writeImage(argv[5], fpk::edit::applyLut(readPx(argv[3]), readPx(argv[4])));
        } else if (op == "calibration") {
            if (argc != 4) fail("calibration <ints or ->");
            std::optional<cv::Matx33f> matrix;
            if (std::string(argv[3]) != "-") {
                const std::vector<int> values = splitInts(argv[3]);
                matrix = fpk::edit::calibrationMatrix(&values);
            } else {
                matrix = fpk::edit::calibrationMatrix(nullptr);
            }
            if (!matrix) {
                std::cout << "none\n";
            } else {
                float row[9];
                for (int r = 0; r < 3; ++r)
                    for (int c = 0; c < 3; ++c) row[r * 3 + c] = (*matrix)(r, c);
                fpk::probe::writeFloat32Hex(std::cout, row, 9);
                std::cout << '\n';
            }
        } else if (op == "luma") {
            if (argc != 5) fail("luma <rgb.px> <out.px>");
            writeImage(argv[4], fpk::edit::luma2020(readPx(argv[3])));
        } else if (op == "gamut") {
            if (argc != 6) fail("gamut <rgb.px> <luma.px> <out.px>");
            const cv::Mat luma = readPx(argv[4]);
            if (luma.type() != CV_32FC1 || luma.total() < 3) fail("luma px");
            const float *coeffs = luma.ptr<float>(0);
            writeImage(argv[5], fpk::edit::gamut(readPx(argv[3]), cv::Vec3f(coeffs[0], coeffs[1], coeffs[2])));
        } else if (op == "slider") {
            if (argc != 6) fail("slider <name> <scale> <k=v,k=v>");
            const double value = fpk::edit::slider(sliderMap(argv[5]), argv[3], argNumber(argv[4]));
            fpk::probe::writeFloat64Hex(std::cout, &value, 1);
            std::cout << '\n';
        } else if (op == "color") {
            if (argc != 8) fail("color <rgb.px> <vibrance> <saturation> <request or -> <out.px>");
            fpk::edit::HslMap hsl;
            fpk::edit::Wheels wheels;
            const fpk::edit::HslMap *hslPtr = nullptr;
            const fpk::edit::Wheels *wheelsPtr = nullptr;
            if (std::string(argv[6]) != "-") {
                Request request = readRequest(argv[6]);
                if (request.spec.hsl) {
                    hsl = *request.spec.hsl;
                    hslPtr = &hsl;
                }
                if (request.spec.wheels) {
                    wheels = *request.spec.wheels;
                    wheelsPtr = &wheels;
                }
            }
            writeImage(argv[7], fpk::edit::color(readPx(argv[3]), argNumber(argv[4]), argNumber(argv[5]), hslPtr, wheelsPtr));
        } else if (op == "vignette") {
            if (argc != 11) fail("vignette <rgb.px> <amount> <mid> <roundness> <feather> <highlights> <frame or -> <out.px>");
            fpk::edit::CropBox box{};
            const fpk::edit::CropBox *frame = nullptr;
            if (std::string(argv[9]) != "-") {
                const std::vector<double> parsed = splitDoubles(argv[9]);
                if (parsed.size() != 4) fail("frame");
                box = {static_cast<int>(parsed[0]), static_cast<int>(parsed[1]), static_cast<int>(parsed[2]),
                       static_cast<int>(parsed[3])};
                frame = &box;
            }
            writeImage(argv[10], fpk::edit::vignette(readPx(argv[3]), argNumber(argv[4]), argNumber(argv[5]), argNumber(argv[6]),
                                                     argNumber(argv[7]), argNumber(argv[8]), frame));
        } else if (op == "grain") {
            if (argc != 8) fail("grain <rgb.px> <amount> <size> <rough> <out.px>");
            writeImage(argv[7], fpk::edit::grain(readPx(argv[3]), argNumber(argv[4]), argNumber(argv[5]), argNumber(argv[6])));
        } else if (op == "render") {
            if (argc != 6) fail("render <rgb.px> <request.txt> <out.px>");
            Request request = readRequest(argv[4]);
            writeImage(argv[5], fpk::edit::renderDisplay(readPx(argv[3]), request.values, request.curves, request.spec, request.frame));
        } else {
            fail("unknown op " + op);
        }
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}

FPK_PROBE("edit-lc_render_b", editLcRenderB);
