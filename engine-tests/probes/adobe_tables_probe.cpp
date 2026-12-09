// fpk_probe edit-adobe matrices
// fpk_probe edit-adobe gamma <name> <in.px> <out-enc.px> <out-dec.px>
// fpk_probe edit-adobe hsv <in.px> <out-hsv.px> <out-rgb.px>
// fpk_probe edit-adobe convert <space> <from|to> <in.px> <out.px>
// fpk_probe edit-adobe blob-decode <text> <key-or-dash> <out.bin>
// fpk_probe edit-adobe blob-encode <in.bin> <out.txt>
// fpk_probe edit-adobe key <in.bin>
// fpk_probe edit-adobe parse <in.bin>
// fpk_probe edit-adobe look <table.bin> <amount> <in.px> <out.px>
// fpk_probe edit-adobe look-prophoto <table.bin> <amount> <in.px> <out.px>
// fpk_probe edit-adobe rgb <table.bin> <amount> <in.px> <out.px>
// fpk_probe edit-adobe bake <identity|look|rgb> <table-or-dash> <amount> <size> <in.px> <tiles.px> <out.px>
// fpk_probe edit-adobe baked <tiles.px> <size> <in.px> <out.px>
//
// Amounts are strtod text (a Python repr). A key of "-" is the empty key.
// Floats on stdout are little-endian hex. Images are .px. Errors go to stderr.

#include "adobe_tables.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "io.h"
#include "registry.h"

namespace {

const char *need(int argc, char **argv, int index) {
    if (index >= argc || argv[index] == nullptr) throw std::runtime_error("missing argument");
    return argv[index];
}

std::vector<std::uint8_t> readFile(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("could not read " + path);
    return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

void writeFile(const std::string &path, const void *data, std::size_t n) {
    std::ofstream out(path, std::ios::binary);
    if (!out) throw std::runtime_error("could not write " + path);
    out.write(static_cast<const char *>(data), static_cast<std::streamsize>(n));
}

cv::Mat readPx(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("could not read " + path);
    std::string header;
    if (!std::getline(in, header)) throw std::runtime_error("px header");
    std::istringstream hs(header);
    int height = 0, width = 0, channels = 0;
    std::string dtype;
    if (!(hs >> height >> width >> channels >> dtype)) throw std::runtime_error("px header");
    int type = -1;
    if (dtype == "f32" && channels == 1) type = CV_32FC1;
    else if (dtype == "f32" && channels == 3) type = CV_32FC3;
    else throw std::runtime_error("px dtype");
    if (height < 0 || width < 0) throw std::runtime_error("px size");
    cv::Mat image(height, width, type);
    const auto bytes = static_cast<std::streamsize>(image.total() * image.elemSize());
    in.read(reinterpret_cast<char *>(image.data), bytes);
    if (in.gcount() != bytes) throw std::runtime_error("px short");
    return image;
}

double parseAmount(const char *text) {
    if (text == nullptr || text[0] == '\0') throw std::runtime_error("missing amount");
    char *end = nullptr;
    const double value = std::strtod(text, &end);
    if (end == text || (end != nullptr && *end != '\0')) throw std::runtime_error(std::string("bad amount ") + text);
    return value;
}

int parseSize(const char *text) {
    if (text == nullptr || text[0] == '\0') throw std::runtime_error("missing size");
    char *end = nullptr;
    const long value = std::strtol(text, &end, 10);
    if (end == text || (end != nullptr && *end != '\0') || value < 2 || value > 256)
        throw std::runtime_error(std::string("bad size ") + text);
    return static_cast<int>(value);
}

void writeMat(const std::string &path, const cv::Mat &image) { fpk::probe::writePx(path, image); }

int cmdMatrices() {
    const char *spaces[] = {"srgb", "adobe", "p3", "rec2020", "prophoto"};
    for (const char *space : spaces) {
        const fpk::edit::Mat3 &from = fpk::edit::fromSrgbMatrix(space);
        const fpk::edit::Mat3 &to = fpk::edit::toSrgbMatrix(space);
        std::cout << "from " << space << ' ';
        fpk::probe::writeFloat32Hex(std::cout, from.m, 9);
        std::cout << "\nto " << space << ' ';
        fpk::probe::writeFloat32Hex(std::cout, to.m, 9);
        std::cout << '\n';
    }
    return 0;
}

int cmdGamma(int argc, char **argv) {
    const std::string gamma = need(argc, argv, 3);
    const cv::Mat in = readPx(need(argc, argv, 4));
    writeMat(need(argc, argv, 5), fpk::edit::encode(in, gamma));
    writeMat(need(argc, argv, 6), fpk::edit::decode(in, gamma));
    return 0;
}

int cmdHsv(int argc, char **argv) {
    const cv::Mat in = readPx(need(argc, argv, 3));
    if (in.type() != CV_32FC3) throw std::runtime_error("hsv input is not CV_32FC3");
    const int pixels = in.rows * in.cols;
    std::vector<float> rgb(static_cast<std::size_t>(pixels) * 3u), hue(pixels), sat(pixels), value(pixels), back(rgb.size());
    std::size_t k = 0;
    for (int y = 0; y < in.rows; ++y) {
        const cv::Vec3f *row = in.ptr<cv::Vec3f>(y);
        for (int x = 0; x < in.cols; ++x) {
            rgb[k++] = row[x][0];
            rgb[k++] = row[x][1];
            rgb[k++] = row[x][2];
        }
    }
    fpk::edit::rgbToHsv6(rgb.data(), hue.data(), sat.data(), value.data(), static_cast<std::size_t>(pixels));
    cv::Mat hsv(in.rows, in.cols, CV_32FC3);
    k = 0;
    for (int y = 0; y < hsv.rows; ++y) {
        cv::Vec3f *row = hsv.ptr<cv::Vec3f>(y);
        for (int x = 0; x < hsv.cols; ++x) {
            row[x][0] = hue[k];
            row[x][1] = sat[k];
            row[x][2] = value[k];
            ++k;
        }
    }
    fpk::edit::hsv6ToRgb(hue.data(), sat.data(), value.data(), back.data(), static_cast<std::size_t>(pixels));
    cv::Mat out(in.rows, in.cols, CV_32FC3);
    k = 0;
    for (int y = 0; y < out.rows; ++y) {
        cv::Vec3f *row = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < out.cols; ++x) {
            row[x][0] = back[k++];
            row[x][1] = back[k++];
            row[x][2] = back[k++];
        }
    }
    writeMat(need(argc, argv, 4), hsv);
    writeMat(need(argc, argv, 5), out);
    return 0;
}

int cmdConvert(int argc, char **argv) {
    const std::string space = need(argc, argv, 3);
    const std::string which = need(argc, argv, 4);
    const cv::Mat in = readPx(need(argc, argv, 5));
    const fpk::edit::Mat3 &matrix = which == "from" ? fpk::edit::fromSrgbMatrix(space) : fpk::edit::toSrgbMatrix(space);
    if (which != "from" && which != "to") throw std::runtime_error("convert direction");
    writeMat(need(argc, argv, 6), fpk::edit::convertRgb(in, matrix));
    return 0;
}

int cmdBlobDecode(int argc, char **argv) {
    const std::vector<std::uint8_t> text = readFile(need(argc, argv, 3));
    const std::string keyArg = need(argc, argv, 4);
    const std::string key = keyArg == "-" ? std::string() : keyArg;
    const std::string blob(reinterpret_cast<const char *>(text.data()), text.size());
    const std::vector<std::uint8_t> data = fpk::edit::decodeBlob(blob, key);
    writeFile(need(argc, argv, 5), data.data(), data.size());
    std::cout << "key " << fpk::edit::tableKey(data) << '\n';
    return 0;
}

int cmdBlobEncode(int argc, char **argv) {
    const std::vector<std::uint8_t> data = readFile(need(argc, argv, 3));
    const std::string text = fpk::edit::encodeBlob(data);
    writeFile(need(argc, argv, 4), text.data(), text.size());
    return 0;
}

int cmdKey(int argc, char **argv) {
    const std::vector<std::uint8_t> data = readFile(need(argc, argv, 3));
    std::cout << fpk::edit::tableKey(data) << '\n';
    return 0;
}

void printHex32(const std::vector<float> &values) { fpk::probe::writeFloat32Hex(std::cout, values.data(), values.size()); }

int cmdParse(int argc, char **argv) {
    const fpk::edit::ParsedTable parsed = fpk::edit::parseTable(readFile(need(argc, argv, 3)));
    if (parsed.look) {
        const fpk::edit::LookTable &table = parsed.lookTable;
        std::cout << "kind look\n";
        std::cout << "hue " << table.hueDivisions << "\n";
        std::cout << "sat " << table.satDivisions << "\n";
        std::cout << "val " << table.valDivisions << "\n";
        std::cout << "srgb " << (table.srgbEncoded ? 1 : 0) << "\n";
        std::cout << "min " << fpk::probe::hexFloat64(table.minAmount) << "\n";
        std::cout << "max " << fpk::probe::hexFloat64(table.maxAmount) << "\n";
        std::cout << "deltas ";
        printHex32(table.deltas);
        std::cout << '\n';
        return 0;
    }
    const fpk::edit::RgbTable &table = parsed.rgbTable;
    std::cout << "kind rgb\n";
    std::cout << "dimensions " << table.dimensions << "\n";
    std::cout << "divisions " << table.divisions << "\n";
    std::cout << "primaries " << table.primaries << "\n";
    std::cout << "gamma " << table.gamma << "\n";
    std::cout << "gamut " << (table.gamutExtend ? 1 : 0) << "\n";
    std::cout << "min " << fpk::probe::hexFloat64(table.minAmount) << "\n";
    std::cout << "max " << fpk::probe::hexFloat64(table.maxAmount) << "\n";
    std::cout << "samples ";
    printHex32(table.samples);
    std::cout << '\n';
    return 0;
}

fpk::edit::ParsedTable loadTable(const char *path) { return fpk::edit::parseTable(readFile(path)); }

int cmdLook(int argc, char **argv, bool prophoto) {
    const fpk::edit::ParsedTable parsed = loadTable(need(argc, argv, 3));
    if (!parsed.look) throw std::runtime_error("not a look table");
    const double amount = parseAmount(need(argc, argv, 4));
    const cv::Mat in = readPx(need(argc, argv, 5));
    const cv::Mat out = prophoto ? fpk::edit::applyLookTableProphoto(in, parsed.lookTable, amount)
                                 : fpk::edit::applyLookTable(in, parsed.lookTable, amount);
    writeMat(need(argc, argv, 6), out);
    return 0;
}

int cmdRgb(int argc, char **argv) {
    const fpk::edit::ParsedTable parsed = loadTable(need(argc, argv, 3));
    if (parsed.look) throw std::runtime_error("not an rgb table");
    const double amount = parseAmount(need(argc, argv, 4));
    const cv::Mat in = readPx(need(argc, argv, 5));
    writeMat(need(argc, argv, 6), fpk::edit::applyRgbTable(in, parsed.rgbTable, amount));
    return 0;
}

int cmdBake(int argc, char **argv) {
    const std::string mode = need(argc, argv, 3);
    const char *tablePath = need(argc, argv, 4);
    const double amount = parseAmount(need(argc, argv, 5));
    const int size = parseSize(need(argc, argv, 6));
    const cv::Mat in = readPx(need(argc, argv, 7));
    fpk::edit::BakedLut lut;
    if (mode == "identity") {
        lut = fpk::edit::bake([](const cv::Mat &linear) { return linear; }, size);
    } else if (mode == "look") {
        const fpk::edit::ParsedTable parsed = loadTable(tablePath);
        if (!parsed.look) throw std::runtime_error("not a look table");
        const fpk::edit::LookTable table = parsed.lookTable;
        lut = fpk::edit::bake([table, amount](const cv::Mat &linear) { return fpk::edit::applyLookTable(linear, table, amount); },
                              size);
    } else if (mode == "rgb") {
        const fpk::edit::ParsedTable parsed = loadTable(tablePath);
        if (parsed.look) throw std::runtime_error("not an rgb table");
        const fpk::edit::RgbTable table = parsed.rgbTable;
        lut = fpk::edit::bake([table, amount](const cv::Mat &linear) { return fpk::edit::applyRgbTable(linear, table, amount); },
                              size);
    } else {
        throw std::runtime_error("bake mode");
    }
    writeMat(need(argc, argv, 8), lut.tiles);
    writeMat(need(argc, argv, 9), fpk::edit::applyBaked(in, lut));
    return 0;
}

int cmdBaked(int argc, char **argv) {
    const cv::Mat tiles = readPx(need(argc, argv, 3));
    const int size = parseSize(need(argc, argv, 4));
    if (tiles.type() != CV_32FC3 || tiles.rows != size || tiles.cols != size * size)
        throw std::runtime_error("baked tiles shape");
    fpk::edit::BakedLut lut;
    lut.size = size;
    lut.tiles = tiles;
    writeMat(need(argc, argv, 6), fpk::edit::applyBaked(readPx(need(argc, argv, 5)), lut));
    return 0;
}

int run(int argc, char **argv) {
    if (argc < 3) throw std::runtime_error("usage: edit-adobe <command>");
    const std::string command = need(argc, argv, 2);
    if (command == "matrices") return cmdMatrices();
    if (command == "gamma") return cmdGamma(argc, argv);
    if (command == "hsv") return cmdHsv(argc, argv);
    if (command == "convert") return cmdConvert(argc, argv);
    if (command == "blob-decode") return cmdBlobDecode(argc, argv);
    if (command == "blob-encode") return cmdBlobEncode(argc, argv);
    if (command == "key") return cmdKey(argc, argv);
    if (command == "parse") return cmdParse(argc, argv);
    if (command == "look") return cmdLook(argc, argv, false);
    if (command == "look-prophoto") return cmdLook(argc, argv, true);
    if (command == "rgb") return cmdRgb(argc, argv);
    if (command == "bake") return cmdBake(argc, argv);
    if (command == "baked") return cmdBaked(argc, argv);
    throw std::runtime_error("unknown edit-adobe command");
}

}  // namespace

int editAdobe(int argc, char **argv) {
    try {
        return run(argc, argv);
    } catch (const std::exception &exc) {
        std::fprintf(stderr, "%s\n", exc.what());
        return 1;
    }
}

FPK_PROBE("edit-adobe", editAdobe);
