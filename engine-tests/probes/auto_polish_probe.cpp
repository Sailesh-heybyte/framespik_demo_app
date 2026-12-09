// fpk_probe edit-auto-polish <polish|skin|skin-stats|finish> <request.txt> [edit-data.bin]
//
// The request is line oriented. A float is 16 lowercase hex digits, little-endian
// float64 (struct.pack('<d', v).hex()). Masks are u8 .px (0 is false). The work
// image is RGB u8. skin-stats "shown" is RGB f32 in 0..1, the render _skin_stats
// was handed; "-" renders through apply_grade.
//
//   image <path.px>
//   skin <path.px|->
//   face <path.px|->
//   grey <path.px|->
//   develop <text>          (empty text is '')
//   clipped <hex>
//   white <0|1>
//   scene <name>
//   light <name>
//   dominant <name|->
//   faces <int>
//   intent <name>
//   bias <count>
//   <key> <i <int>|f <hex>>
//   values <count>
//   <key> <i <int>|f <hex>>
//   hsl <count>
//   <band> <hue> <sat> <lum>
//   anchor <-|count>
//   <key> f <hex>           (only when count)
//   target <-|hex hex>
//   shown <path.px|->
//
// polish prints the slider dict. skin prints the HSL dict. skin-stats prints
// "none" or three float64 hex words. finish prints the slider dict.
// A missing anchor line is None. intent is read for finish.

#include "registry.h"

#include <cstdint>
#include <cstring>
#include <fstream>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <opencv2/core.hpp>

#include "auto_polish.h"
#include "edit_blob.h"
#include "lr_response.h"

#include "io.h"

namespace {

std::string strip(const std::string &line) {
    size_t end = line.size();
    while (end > 0 && (line[end - 1] == '\r' || line[end - 1] == ' ' || line[end - 1] == '\t')) --end;
    return line.substr(0, end);
}

std::vector<std::string> readLines(const char *path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error(std::string("could not read ") + path);
    std::vector<std::string> lines;
    std::string line;
    while (std::getline(in, line)) lines.push_back(strip(line));
    return lines;
}

int hexNibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

double hexDouble(const std::string &text) {
    if (text.size() != 16) throw std::runtime_error("float wants 16 hex digits");
    unsigned char bytes[8];
    for (int i = 0; i < 8; ++i) {
        const int hi = hexNibble(text[static_cast<size_t>(i * 2)]);
        const int lo = hexNibble(text[static_cast<size_t>(i * 2 + 1)]);
        if (hi < 0 || lo < 0) throw std::runtime_error("bad float hex");
        bytes[i] = static_cast<unsigned char>((hi << 4) | lo);
    }
    double value = 0;
    std::memcpy(&value, bytes, sizeof value);
    return value;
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
    if (!head || height < 0 || width < 0 || (channels != 1 && channels != 3))
        throw std::runtime_error("bad px header " + header);
    int depth = -1;
    if (dtype == "u8") depth = CV_8U;
    else if (dtype == "f32") depth = CV_32F;
    else throw std::runtime_error("px dtype " + dtype);
    const int type = CV_MAKETYPE(depth, channels);
    cv::Mat image(height, width, type);
    const auto bytes = static_cast<std::streamsize>(image.total() * image.elemSize());
    in.read(reinterpret_cast<char *>(image.data), bytes);
    if (in.gcount() != bytes) throw std::runtime_error("short px " + path);
    return image;
}

struct Request {
    cv::Mat image;
    cv::Mat skin;
    cv::Mat face;
    cv::Mat grey;
    std::string develop;
    double clipped = 0;
    bool whiteNeutral = false;
    fpk::edit::SceneReading reading;
    std::string intent = "normal";
    fpk::edit::PanelValues bias;
    fpk::edit::PanelValues values;
    fpk::edit::Hsl hsl;
    bool hasAnchor = false;
    std::vector<std::pair<std::string, double>> anchor;
    bool hasTarget = false;
    double targetHue = 0;
    double targetChroma = 0;
    bool hasShown = false;
    cv::Mat shown;
};

std::string rest(const std::string &line, const char *key) {
    const std::string prefix = std::string(key) + " ";
    if (line == key) return {};
    if (line.compare(0, prefix.size(), prefix) != 0) throw std::runtime_error("expected " + std::string(key));
    return line.substr(prefix.size());
}

fpk::edit::PanelNumber parseNumber(std::istream &in) {
    std::string kind;
    in >> kind;
    if (kind == "i") {
        long long value = 0;
        in >> value;
        if (!in) throw std::runtime_error("bad int");
        return fpk::edit::PanelNumber{static_cast<double>(value), true};
    }
    if (kind == "f") {
        std::string hex;
        in >> hex;
        if (!in) throw std::runtime_error("bad float");
        return fpk::edit::PanelNumber{hexDouble(hex), false};
    }
    throw std::runtime_error("number kind " + kind);
}

void setNum(fpk::edit::PanelValues &dict, const std::string &key, fpk::edit::PanelNumber value) {
    for (auto &item : dict)
        if (item.first == key) {
            item.second = value;
            return;
        }
    dict.emplace_back(key, value);
}

void readDict(const std::vector<std::string> &lines, size_t &i, int count, fpk::edit::PanelValues &dict) {
    for (int n = 0; n < count; ++n) {
        if (i >= lines.size()) throw std::runtime_error("short dict");
        std::istringstream row(lines[i++]);
        std::string key;
        row >> key;
        setNum(dict, key, parseNumber(row));
    }
}

Request loadRequest(const std::vector<std::string> &lines) {
    size_t i = 0;
    auto take = [&](const char *key) {
        if (i >= lines.size()) throw std::runtime_error(std::string("missing ") + key);
        return rest(lines[i++], key);
    };
    Request req;
    const std::string image = take("image");
    req.image = readPx(image);
    const std::string skin = take("skin");
    if (skin != "-") req.skin = readPx(skin);
    const std::string face = take("face");
    if (face != "-") req.face = readPx(face);
    const std::string grey = take("grey");
    if (grey != "-") req.grey = readPx(grey);
    req.develop = take("develop");
    req.clipped = hexDouble(take("clipped"));
    req.whiteNeutral = take("white") == "1";
    req.reading.scene = take("scene");
    req.reading.light = take("light");
    const std::string dominant = take("dominant");
    req.reading.dominant = dominant == "-" ? "" : dominant;
    req.reading.faces = std::stoi(take("faces"));
    req.intent = take("intent");
    const int biasCount = std::stoi(take("bias"));
    readDict(lines, i, biasCount, req.bias);
    const int valueCount = std::stoi(rest(lines.at(i++), "values"));
    readDict(lines, i, valueCount, req.values);
    const int hslCount = std::stoi(rest(lines.at(i++), "hsl"));
    for (int n = 0; n < hslCount; ++n) {
        if (i >= lines.size()) throw std::runtime_error("short hsl");
        std::istringstream row(lines[i++]);
        std::string band;
        int hue = 0, sat = 0, lum = 0;
        row >> band >> hue >> sat >> lum;
        if (!row) throw std::runtime_error("bad hsl");
        bool found = false;
        for (auto &item : req.hsl)
            if (item.first == band) {
                item.second = fpk::edit::HslRow{hue, sat, lum};
                found = true;
                break;
            }
        if (!found) req.hsl.emplace_back(band, fpk::edit::HslRow{hue, sat, lum});
    }
    if (i >= lines.size()) throw std::runtime_error("missing anchor");
    const std::string anchor = rest(lines[i++], "anchor");
    if (anchor != "-") {
        req.hasAnchor = true;
        const int count = std::stoi(anchor);
        for (int n = 0; n < count; ++n) {
            if (i >= lines.size()) throw std::runtime_error("short anchor");
            std::istringstream row(lines[i++]);
            std::string key, kind, hex;
            row >> key >> kind >> hex;
            if (kind != "f") throw std::runtime_error("anchor values are floats");
            req.anchor.emplace_back(key, hexDouble(hex));
        }
    }
    if (i >= lines.size()) throw std::runtime_error("missing target");
    const std::string target = rest(lines[i++], "target");
    if (target != "-") {
        std::istringstream row(target);
        std::string hue, chroma;
        row >> hue >> chroma;
        req.hasTarget = true;
        req.targetHue = hexDouble(hue);
        req.targetChroma = hexDouble(chroma);
    }
    if (i >= lines.size()) throw std::runtime_error("missing shown");
    const std::string shown = rest(lines[i++], "shown");
    if (shown != "-") {
        req.hasShown = true;
        req.shown = readPx(shown);
    }
    return req;
}

fpk::edit::WorkCopy workOf(const Request &req) {
    fpk::edit::WorkCopy work;
    work.image = req.image;
    work.faceMask = req.face;
    work.bias = req.bias;
    work.develop = req.develop;
    work.skinMask = req.skin;
    work.greyMask = req.grey;
    work.clipped = req.clipped;
    work.whiteNeutral = req.whiteNeutral;
    return work;
}

void printNumber(const fpk::edit::PanelNumber &number) {
    if (number.isInt) std::printf("i %lld", static_cast<long long>(number.n));
    else std::printf("f %s", fpk::probe::hexFloat64(number.n).c_str());
}

void printValues(const fpk::edit::PanelValues &values) {
    std::printf("values %zu\n", values.size());
    for (const auto &item : values) {
        std::printf("%s ", item.first.c_str());
        printNumber(item.second);
        std::printf("\n");
    }
}

void printHsl(const fpk::edit::Hsl &hsl) {
    std::printf("hsl %zu\n", hsl.size());
    for (const auto &item : hsl)
        std::printf("%s %d %d %d\n", item.first.c_str(), item.second.hue, item.second.saturation, item.second.luminance);
}

}  // namespace

int editAutoPolish(int argc, char **argv) {
    if (argc < 4 || argv[2] == nullptr || argv[3] == nullptr)
        throw std::runtime_error("edit-auto-polish <polish|skin|skin-stats|finish> <request.txt> [edit-data.bin]");
    if (argc > 4 && argv[4] != nullptr && argv[4][0] != '\0') {
        fpk::edit::loadEditBlob(argv[4]);
        fpk::edit::forgetResponse();
    }
    const std::string mode(argv[2]);
    const Request req = loadRequest(readLines(argv[3]));
    fpk::edit::WorkCopy work = workOf(req);
    if (mode == "polish") {
        fpk::edit::PanelValues values = req.values;
        printValues(fpk::edit::polish(work, values, req.reading));
        return 0;
    }
    if (mode == "finish") {
        fpk::edit::PanelValues values = req.values;
        const std::optional<std::vector<std::pair<std::string, double>>> anchor =
            req.hasAnchor ? std::optional<std::vector<std::pair<std::string, double>>>(req.anchor) : std::nullopt;
        fpk::edit::applyFinishAnchor(values, anchor, req.intent);
        printValues(values);
        return 0;
    }
    if (mode == "skin") {
        std::optional<std::pair<double, double>> target;
        if (req.hasTarget) target = std::make_pair(req.targetHue, req.targetChroma);
        printHsl(fpk::edit::skin(work, req.values, req.hsl, req.reading, target));
        return 0;
    }
    if (mode == "skin-stats") {
        const cv::Mat *shown = req.hasShown ? &req.shown : nullptr;
        const auto stats = fpk::edit::skinStats(work, req.values, req.hsl, shown);
        if (!stats) {
            std::printf("none\n");
            return 0;
        }
        std::printf("stats %s %s %s\n", fpk::probe::hexFloat64((*stats)[0]).c_str(), fpk::probe::hexFloat64((*stats)[1]).c_str(),
                    fpk::probe::hexFloat64((*stats)[2]).c_str());
        return 0;
    }
    throw std::runtime_error("edit-auto-polish polish|skin|skin-stats|finish");
}

FPK_PROBE("edit-auto-polish", editAutoPolish);
