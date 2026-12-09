// edit-portrait: desktop portrait.py apply / retouch / neck mask / normalize.
//
//   edit-portrait normalize <values.json>
//   edit-portrait neck <rows> <cols> <x> <y> <w> <h> <out.px>
//   edit-portrait retouch <in.px|png> <out.px|png> <values.json> <scale-f64-hex>
//                 <x> <y> <w> <h> <eyeA.x> <eyeA.y> <eyeB.x> <eyeB.y>
//                 <nose.x> <nose.y> <mouthA.x> <mouthA.y> <mouthB.x> <mouthB.y>
//   edit-portrait apply <in.px|png> <out.px|png> <values.json>
//
// Doubles on the retouch line are 16 little-endian hex chars (struct.pack('<d')).
#include "registry.h"
#include "io.h"

#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

#include "json_util.h"
#include "portrait.h"

namespace {

int fail(const std::string &message) {
    std::cerr << message << '\n';
    return 1;
}

std::string readFile(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("could not read " + path);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

int hexNibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

double parseF64(const std::string &hex) {
    if (hex.size() != 16) throw std::runtime_error("float64 hex wants 16 chars");
    std::uint64_t bits = 0;
    for (int i = 0; i < 8; ++i) {
        const int hi = hexNibble(hex[i * 2]);
        const int lo = hexNibble(hex[i * 2 + 1]);
        if (hi < 0 || lo < 0) throw std::runtime_error("float64 hex is not hex");
        bits |= static_cast<std::uint64_t>((hi << 4) | lo) << (8 * i);
    }
    double value = 0;
    std::memcpy(&value, &bits, sizeof value);
    return value;
}

fpk::edit::PortraitInput inputFromJson(const fpk::editjson::Json &json) {
    fpk::edit::PortraitInput input;
    if (json.type != fpk::editjson::Json::Type::Object) return input;
    input.isDict = true;
    for (const auto &item : json.o) {
        fpk::edit::PyScalar value;
        switch (item.second.type) {
        case fpk::editjson::Json::Type::Null:
            value.kind = fpk::edit::PyScalar::Kind::Null;
            break;
        case fpk::editjson::Json::Type::Number:
            value.kind = fpk::edit::PyScalar::Kind::Number;
            value.number = item.second.n;
            break;
        case fpk::editjson::Json::Type::Bool:
            value.kind = fpk::edit::PyScalar::Kind::Bool;
            value.flag = item.second.b;
            break;
        case fpk::editjson::Json::Type::String:
            value.kind = fpk::edit::PyScalar::Kind::String;
            value.text = item.second.s;
            break;
        default:
            value.kind = fpk::edit::PyScalar::Kind::Bad;
            break;
        }
        input.fields[item.first] = value;
    }
    return input;
}

fpk::edit::PortraitInput inputFromFile(const std::string &path) {
    return inputFromJson(fpk::editjson::parseJson(readFile(path)));
}

cv::Mat readImage(const std::string &path) {
    if (path.size() >= 3 && path.substr(path.size() - 3) == ".px") {
        std::ifstream in(path, std::ios::binary);
        if (!in) throw std::runtime_error("could not read " + path);
        std::string header;
        std::getline(in, header);
        if (!header.empty() && header.back() == '\r') header.pop_back();
        std::istringstream hs(header);
        int height = 0, width = 0, channels = 0;
        std::string dtype;
        if (!(hs >> height >> width >> channels >> dtype)) throw std::runtime_error("bad px header");
        int item = 0;
        int type = 0;
        if (dtype == "u8") {
            item = 1;
            type = CV_MAKETYPE(CV_8U, channels);
        } else if (dtype == "f32") {
            item = 4;
            type = CV_MAKETYPE(CV_32F, channels);
        } else if (dtype == "f64") {
            item = 8;
            type = CV_MAKETYPE(CV_64F, channels);
        } else {
            throw std::runtime_error("px dtype " + dtype);
        }
        if (height < 0 || width < 0 || channels < 1) throw std::runtime_error("px size");
        const std::size_t bytes =
            static_cast<std::size_t>(height) * static_cast<std::size_t>(width) * static_cast<std::size_t>(channels) *
            static_cast<std::size_t>(item);
        std::string body(bytes, '\0');
        in.read(&body[0], static_cast<std::streamsize>(bytes));
        if (static_cast<std::size_t>(in.gcount()) != bytes) throw std::runtime_error("truncated px");
        cv::Mat image(height, width, type);
        std::memcpy(image.data, body.data(), bytes);
        return image;
    }
    const cv::Mat bgr = cv::imread(path, cv::IMREAD_COLOR);
    if (bgr.empty()) throw std::runtime_error("could not read " + path);
    cv::Mat rgb;
    cv::cvtColor(bgr, rgb, cv::COLOR_BGR2RGB);
    return rgb;
}

void writeImage(const std::string &path, const cv::Mat &image) {
    if (path.size() >= 3 && path.substr(path.size() - 3) == ".px") {
        fpk::probe::writePx(path, image);
        return;
    }
    fpk::probe::writePng(path, image);
}

const char *kControls[] = {
    "blemishes", "faceBrighten", "faceSmoothen", "removeShine", "eyeBrighten",
    "eyeBags",   "teethBrighten", "teethWhiten",  "neckBrighten", "neckSmoothen",
};

int normalizeCommand(const std::string &path) {
    const auto on = fpk::edit::normalizePortrait(inputFromFile(path));
    for (const char *key : kControls) {
        const auto it = on.find(key);
        if (it != on.end()) std::cout << key << ' ' << it->second << '\n';
    }
    const auto strength = on.find("strength");
    if (strength != on.end()) std::cout << "strength " << strength->second << '\n';
    std::cout << "off " << (fpk::edit::portraitIsOff(on) ? 1 : 0) << '\n';
    return 0;
}

fpk::edit::Face faceFromArgs(char **argv) {
    fpk::edit::Face face;
    face.box = {std::stoi(argv[0]), std::stoi(argv[1]), std::stoi(argv[2]), std::stoi(argv[3])};
    face.eyeA = {parseF64(argv[4]), parseF64(argv[5])};
    face.eyeB = {parseF64(argv[6]), parseF64(argv[7])};
    face.nose = {parseF64(argv[8]), parseF64(argv[9])};
    face.mouthA = {parseF64(argv[10]), parseF64(argv[11])};
    face.mouthB = {parseF64(argv[12]), parseF64(argv[13])};
    return face;
}

}  // namespace

int editPortrait(int argc, char **argv) {
    try {
        if (argc < 3) return fail("usage: edit-portrait normalize|neck|retouch|apply ...");
        const std::string cmd = argv[2];
        if (cmd == "normalize") {
            if (argc != 4) return fail("usage: edit-portrait normalize <values.json>");
            return normalizeCommand(argv[3]);
        }
        if (cmd == "neck") {
            if (argc != 10) return fail("usage: edit-portrait neck <rows> <cols> <x> <y> <w> <h> <out.px>");
            const cv::Mat mask = fpk::edit::neckMask(std::stoi(argv[3]), std::stoi(argv[4]), std::stoi(argv[5]),
                                                     std::stoi(argv[6]), std::stoi(argv[7]), std::stoi(argv[8]));
            fpk::probe::writePx(argv[9], mask);
            return 0;
        }
        if (cmd == "retouch") {
            if (argc != 21) return fail("usage: edit-portrait retouch <in> <out> <values.json> <scale-hex> <box> <points>");
            cv::Mat rgb = readImage(argv[3]);
            const auto on = fpk::edit::normalizePortrait(inputFromFile(argv[5]));
            const double scale = parseF64(argv[6]);
            const fpk::edit::Face face = faceFromArgs(argv + 7);
            fpk::edit::retouchFace(rgb, face, on, scale);
            writeImage(argv[4], rgb);
            return 0;
        }
        if (cmd == "apply") {
            if (argc != 6) return fail("usage: edit-portrait apply <in> <out> <values.json>");
            const cv::Mat rgb = readImage(argv[3]);
            const cv::Mat out = fpk::edit::applyPortrait(rgb, inputFromFile(argv[5]));
            writeImage(argv[4], out);
            return 0;
        }
        return fail("unknown edit-portrait command");
    } catch (const std::exception &err) {
        return fail(err.what());
    }
}

FPK_PROBE("edit-portrait", editPortrait);
