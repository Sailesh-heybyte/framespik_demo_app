// fpk_probe edit-color-spec <op> ...
// Floats on the command line and in the profile file are little-endian hex
// (struct.pack('<d') / '<f'), concatenated, with no separator.
//
//   constants
//   illuminant <code>
//   xy-to-xyz <x> <y>
//   xyz-to-xy <x> <y> <z>
//   bradford <sx> <sy> <tx> <ty>
//   blend <weight> <matrix|- > <matrix|->
//   blend-weight <profile.txt> <x> <y>
//   blend-map <profile.txt> <weight>
//   color-matrix <profile.txt> <x> <y>
//   neutral <profile.txt> <x> <y>
//   xy-neutral <profile.txt> <n0> <n1> <n2>
//   temperature-neutral <profile.txt> <n0> <n1> <n2>
//   transform <profile.txt> <temperature> <tint>
//
// profile.txt lines (optional keys default to None / 0):
//   illuminant1 <int>
//   illuminant2 <int>
//   color1 <144 hex chars or ->
//   color2 <144 hex chars or ->
//   forward1 <144 hex chars or ->
//   forward2 <144 hex chars or ->
//   map1 <hue> <sat> <val> <0|1> <min hex> <max hex> <f32 hex>
//   map1 -
//   map2 ...
#include "registry.h"
#include "io.h"

#include "color_spec.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

int fromHex(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

double parseF64(const std::string &hex) {
    if (hex.size() != 16) throw std::runtime_error("f64 hex length");
    std::uint64_t bits = 0;
    for (int i = 0; i < 8; ++i) {
        const int hi = fromHex(hex[static_cast<size_t>(i) * 2]);
        const int lo = fromHex(hex[static_cast<size_t>(i) * 2 + 1]);
        if (hi < 0 || lo < 0) throw std::runtime_error("f64 hex");
        bits |= static_cast<std::uint64_t>((hi << 4) | lo) << (8 * i);
    }
    double value = 0;
    std::memcpy(&value, &bits, sizeof value);
    return value;
}

std::vector<double> parseF64s(const std::string &hex) {
    if (hex.size() % 16 != 0) throw std::runtime_error("f64 hex length");
    std::vector<double> out(hex.size() / 16);
    for (size_t i = 0; i < out.size(); ++i) out[i] = parseF64(hex.substr(i * 16, 16));
    return out;
}

std::vector<float> parseF32s(const std::string &hex) {
    if (hex.size() % 8 != 0) throw std::runtime_error("f32 hex length");
    std::vector<float> out(hex.size() / 8);
    for (size_t i = 0; i < out.size(); ++i) {
        const std::string byte = hex.substr(i * 8, 8);
        std::uint32_t bits = 0;
        for (int b = 0; b < 4; ++b) {
            const int hi = fromHex(byte[static_cast<size_t>(b) * 2]);
            const int lo = fromHex(byte[static_cast<size_t>(b) * 2 + 1]);
            if (hi < 0 || lo < 0) throw std::runtime_error("f32 hex");
            bits |= static_cast<std::uint32_t>((hi << 4) | lo) << (8 * b);
        }
        std::memcpy(&out[i], &bits, sizeof(float));
    }
    return out;
}

std::string hexF64(const double *values, size_t count) {
    std::string out;
    fpk::probe::appendFloat64Hex(out, values, count);
    return out;
}

std::string hexF32(const float *values, size_t count) {
    std::string out;
    fpk::probe::appendFloat32Hex(out, values, count);
    return out;
}

std::string nextToken(std::istringstream &line) {
    std::string token;
    if (!(line >> token)) throw std::runtime_error("profile line is short");
    return token;
}

std::optional<fpk::edit::Mat3d> matrixToken(const std::string &token) {
    if (token == "-") return std::nullopt;
    const std::vector<double> values = parseF64s(token);
    if (values.size() != 9) throw std::runtime_error("matrix hex");
    fpk::edit::Mat3d matrix;
    for (int i = 0; i < 9; ++i) matrix.m[i] = values[static_cast<size_t>(i)];
    return matrix;
}

std::optional<fpk::edit::LookTable> lookToken(std::istringstream &line, const std::string &first) {
    if (first == "-") return std::nullopt;
    fpk::edit::LookTable table;
    table.hueDivisions = std::stoi(first);
    table.satDivisions = std::stoi(nextToken(line));
    table.valDivisions = std::stoi(nextToken(line));
    const int encoded = std::stoi(nextToken(line));
    table.srgbEncoded = encoded != 0;
    table.minAmount = parseF64(nextToken(line));
    table.maxAmount = parseF64(nextToken(line));
    const std::vector<float> deltas = parseF32s(nextToken(line));
    const size_t expect = static_cast<size_t>(table.hueDivisions) * static_cast<size_t>(table.satDivisions) *
                          static_cast<size_t>(table.valDivisions) * 3u;
    if (deltas.size() != expect) throw std::runtime_error("look table size");
    table.deltas = deltas;
    return table;
}

fpk::edit::CameraProfile loadProfile(const std::string &path) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error("could not read " + path);
    fpk::edit::CameraProfile profile;
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        std::istringstream row(line);
        const std::string key = nextToken(row);
        if (key == "illuminant1") profile.illuminant1 = std::stoi(nextToken(row));
        else if (key == "illuminant2") profile.illuminant2 = std::stoi(nextToken(row));
        else if (key == "color1") profile.colorMatrix1 = matrixToken(nextToken(row));
        else if (key == "color2") profile.colorMatrix2 = matrixToken(nextToken(row));
        else if (key == "forward1") profile.forwardMatrix1 = matrixToken(nextToken(row));
        else if (key == "forward2") profile.forwardMatrix2 = matrixToken(nextToken(row));
        else if (key == "map1") profile.hueSatMap1 = lookToken(row, nextToken(row));
        else if (key == "map2") profile.hueSatMap2 = lookToken(row, nextToken(row));
        else throw std::runtime_error("bad profile key " + key);
    }
    return profile;
}

void writeMatrix(const std::optional<fpk::edit::Mat3d> &matrix) {
    if (!matrix) {
        std::cout << "matrix none\n";
        return;
    }
    std::cout << "matrix " << hexF64(matrix->m, 9) << '\n';
}

void writeLook(const std::optional<fpk::edit::LookTable> &table) {
    if (!table) {
        std::cout << "look none\n";
        return;
    }
    std::cout << "look " << table->hueDivisions << ' ' << table->satDivisions << ' ' << table->valDivisions << ' '
              << (table->srgbEncoded ? 1 : 0) << ' ' << fpk::probe::hexFloat64(table->minAmount) << ' '
              << fpk::probe::hexFloat64(table->maxAmount) << ' ' << hexF32(table->deltas.data(), table->deltas.size())
              << '\n';
}

void writeXy(std::pair<double, double> xy) {
    const double values[2] = {xy.first, xy.second};
    std::cout << "xy " << hexF64(values, 2) << '\n';
}

const char *arg(int argc, char **argv, int index) {
    if (index >= argc || argv[index] == nullptr) throw std::runtime_error("missing argument");
    return argv[index];
}

int run(int argc, char **argv) {
    const std::string op = arg(argc, argv, 2);
    if (op == "constants") {
        const fpk::edit::Mat3d prophoto = fpk::edit::prophotoToXyz();
        const fpk::edit::Mat3d xyz = fpk::edit::xyzToProphoto();
        const fpk::edit::Mat3d bradford = fpk::edit::bradfordMatrix();
        const double d50[2] = {fpk::edit::D50_XY.first, fpk::edit::D50_XY.second};
        std::cout << "d50 " << hexF64(d50, 2) << '\n';
        std::cout << "prophoto " << hexF64(prophoto.m, 9) << '\n';
        std::cout << "xyz " << hexF64(xyz.m, 9) << '\n';
        std::cout << "bradford " << hexF64(bradford.m, 9) << '\n';
        return 0;
    }
    if (op == "illuminant") {
        const double value = fpk::edit::illuminant(std::stoi(arg(argc, argv, 3)));
        std::cout << "value " << fpk::probe::hexFloat64(value) << '\n';
        return 0;
    }
    if (op == "xy-to-xyz") {
        const fpk::edit::Vec3d xyz =
            fpk::edit::xyToXyz({parseF64(arg(argc, argv, 3)), parseF64(arg(argc, argv, 4))});
        std::cout << "xyz " << hexF64(xyz.v, 3) << '\n';
        return 0;
    }
    if (op == "xyz-to-xy") {
        fpk::edit::Vec3d xyz;
        xyz.v[0] = parseF64(arg(argc, argv, 3));
        xyz.v[1] = parseF64(arg(argc, argv, 4));
        xyz.v[2] = parseF64(arg(argc, argv, 5));
        writeXy(fpk::edit::xyzToXy(xyz));
        return 0;
    }
    if (op == "bradford") {
        const fpk::edit::Mat3d matrix = fpk::edit::bradford(
            {parseF64(arg(argc, argv, 3)), parseF64(arg(argc, argv, 4))},
            {parseF64(arg(argc, argv, 5)), parseF64(arg(argc, argv, 6))});
        writeMatrix(matrix);
        return 0;
    }
    if (op == "blend") {
        writeMatrix(fpk::edit::blend(matrixToken(arg(argc, argv, 4)), matrixToken(arg(argc, argv, 5)),
                                     parseF64(arg(argc, argv, 3))));
        return 0;
    }
    if (op == "blend-weight") {
        const fpk::edit::CameraProfile profile = loadProfile(arg(argc, argv, 3));
        const double weight =
            fpk::edit::blendWeight(profile, {parseF64(arg(argc, argv, 4)), parseF64(arg(argc, argv, 5))});
        std::cout << "weight " << fpk::probe::hexFloat64(weight) << '\n';
        return 0;
    }
    if (op == "blend-map") {
        const fpk::edit::CameraProfile profile = loadProfile(arg(argc, argv, 3));
        writeLook(fpk::edit::blendMap(profile, parseF64(arg(argc, argv, 4))));
        return 0;
    }
    if (op == "color-matrix") {
        const fpk::edit::CameraProfile profile = loadProfile(arg(argc, argv, 3));
        writeMatrix(fpk::edit::colorMatrix(profile, {parseF64(arg(argc, argv, 4)), parseF64(arg(argc, argv, 5))}));
        return 0;
    }
    if (op == "neutral") {
        const fpk::edit::CameraProfile profile = loadProfile(arg(argc, argv, 3));
        const fpk::edit::Vec3d neutral =
            fpk::edit::neutralForXy(profile, {parseF64(arg(argc, argv, 4)), parseF64(arg(argc, argv, 5))});
        std::cout << "neutral " << hexF64(neutral.v, 3) << '\n';
        return 0;
    }
    if (op == "xy-neutral") {
        const fpk::edit::CameraProfile profile = loadProfile(arg(argc, argv, 3));
        fpk::edit::Vec3d neutral;
        neutral.v[0] = parseF64(arg(argc, argv, 4));
        neutral.v[1] = parseF64(arg(argc, argv, 5));
        neutral.v[2] = parseF64(arg(argc, argv, 6));
        writeXy(fpk::edit::xyForNeutral(profile, neutral));
        return 0;
    }
    if (op == "temperature-neutral") {
        const fpk::edit::CameraProfile profile = loadProfile(arg(argc, argv, 3));
        fpk::edit::Vec3d neutral;
        neutral.v[0] = parseF64(arg(argc, argv, 4));
        neutral.v[1] = parseF64(arg(argc, argv, 5));
        neutral.v[2] = parseF64(arg(argc, argv, 6));
        const std::pair<double, double> temperature = fpk::edit::temperatureForNeutral(profile, neutral);
        const double values[2] = {temperature.first, temperature.second};
        std::cout << "temperature " << hexF64(values, 2) << '\n';
        return 0;
    }
    if (op == "transform") {
        const fpk::edit::CameraProfile profile = loadProfile(arg(argc, argv, 3));
        const fpk::edit::ColorTransform transform =
            fpk::edit::colorTransform(profile, parseF64(arg(argc, argv, 4)), parseF64(arg(argc, argv, 5)));
        std::cout << "matrix " << hexF32(transform.cameraToProphoto.m, 9) << '\n';
        std::cout << "weight " << fpk::probe::hexFloat64(transform.weight) << '\n';
        std::cout << "neutral " << hexF64(transform.neutral.v, 3) << '\n';
        std::cout << "temperature " << fpk::probe::hexFloat64(transform.temperature) << '\n';
        std::cout << "tint " << fpk::probe::hexFloat64(transform.tint) << '\n';
        writeLook(transform.hueSatMap);
        return 0;
    }
    throw std::runtime_error("unknown edit-color-spec op " + op);
}

}  // namespace

int editColorSpec(int argc, char **argv) {
    try {
        if (argc < 3) throw std::runtime_error("usage: fpk_probe edit-color-spec <op> ...");
        const int status = run(argc, argv);
        std::cout.flush();
        return status;
    } catch (const std::exception &ex) {
        std::cerr << ex.what() << '\n';
        return 1;
    }
}

FPK_PROBE("edit-color-spec", editColorSpec);
