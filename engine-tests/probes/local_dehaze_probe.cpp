// edit-local_dehaze — local_ops.dehaze and the dehaze_up / dehaze_down tuning dicts.
//
//   fpk_probe edit-local_dehaze run <in.px> <out.px> <amount-f64hex> <space> <tuning.json|-> [key=f64hex ...]
//   No key=hex pairs: params is None (tuning() picks dehaze_up or dehaze_down).
//   One or more key=hex pairs: that dict is params. A missing key is KeyError, as in Python.
//   tuning.json is photoCulling/data/local_tuning.json. "-" is the missing file (built-in defaults, no blob).
//
//   fpk_probe edit-local_dehaze tune <tuning.json|-> <dehaze_up|dehaze_down>
//   stdout is little-endian float64 hex, one per key, in this order:
//     dehaze_up:   omega window smooth t_min saturation gamma air_top air_tint air_gain
//     dehaze_down: haze saturation gamma air_top air_tint air_gain
//
// Floats on the command line are struct.pack('<d').hex(). The picture is a .px file.
#include "registry.h"
#include "io.h"

#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

#include <opencv2/core.hpp>

#include "local_dehaze.h"

namespace {

int hexNibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

double parseF64(const char *text) {
    if (text == nullptr || std::strlen(text) != 16) throw std::runtime_error("float64 hex wants 16 digits");
    std::uint64_t bits = 0;
    for (int i = 0; i < 8; ++i) {
        const int hi = hexNibble(text[i * 2]);
        const int lo = hexNibble(text[i * 2 + 1]);
        if (hi < 0 || lo < 0) throw std::runtime_error("float64 hex digit");
        bits |= static_cast<std::uint64_t>(hi * 16 + lo) << (8 * i);
    }
    double value = 0;
    std::memcpy(&value, &bits, sizeof value);
    return value;
}

std::string readFile(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("could not read " + path);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

cv::Mat readPx(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("could not read " + path);
    std::string header;
    std::getline(in, header);
    if (!header.empty() && header.back() == '\r') header.pop_back();
    int height = 0, width = 0, channels = 0;
    std::string dtype;
    {
        std::size_t pos = 0;
        const auto next = [&]() {
            while (pos < header.size() && header[pos] == ' ') ++pos;
            const std::size_t start = pos;
            while (pos < header.size() && header[pos] != ' ') ++pos;
            if (start == pos) throw std::runtime_error("px header");
            return header.substr(start, pos - start);
        };
        height = std::stoi(next());
        width = std::stoi(next());
        channels = std::stoi(next());
        dtype = next();
    }
    int type = -1;
    if (dtype == "f32") type = CV_MAKETYPE(CV_32F, channels);
    else if (dtype == "f64") type = CV_MAKETYPE(CV_64F, channels);
    else if (dtype == "u8") type = CV_MAKETYPE(CV_8U, channels);
    else throw std::runtime_error("px dtype " + dtype);
    cv::Mat image(height, width, type);
    const auto bytes = static_cast<std::streamsize>(image.total() * image.elemSize());
    in.read(reinterpret_cast<char *>(image.data), bytes);
    if (in.gcount() != bytes) throw std::runtime_error("px truncated " + path);
    return image;
}

void loadTuning(const char *path) {
    if (std::strcmp(path, "-") == 0) fpk::edit::setDehazeTuningJson({});
    else fpk::edit::setDehazeTuningJson(readFile(path));
}

const char *kUp[] = {"omega", "window", "smooth", "t_min", "saturation", "gamma", "air_top", "air_tint", "air_gain"};
const char *kDown[] = {"haze", "saturation", "gamma", "air_top", "air_tint", "air_gain"};

void printTune(const fpk::edit::DehazeParams &p, const char *const *keys, int count) {
    for (int i = 0; i < count; ++i) {
        if (i) std::cout << ' ';
        const auto it = p.find(keys[i]);
        if (it == p.end()) throw std::runtime_error(std::string("missing ") + keys[i]);
        std::cout << fpk::probe::hexFloat64(it->second);
    }
    std::cout << '\n';
}

int runTune(int argc, char **argv) {
    if (argc != 5) throw std::runtime_error("tune wants <tuning.json|-> <dehaze_up|dehaze_down>");
    loadTuning(argv[3]);
    const fpk::edit::DehazeParams p = fpk::edit::tunedDehaze(argv[4]);
    const std::string name = argv[4];
    if (name == "dehaze_up") printTune(p, kUp, 9);
    else if (name == "dehaze_down") printTune(p, kDown, 6);
    else throw std::runtime_error("tune name " + name);
    return 0;
}

int runDehaze(int argc, char **argv) {
    if (argc < 8) throw std::runtime_error("run wants <in.px> <out.px> <amount-f64hex> <space> <tuning.json|-> [key=hex ...]");
    const cv::Mat image = readPx(argv[3]);
    const double amount = parseF64(argv[5]);
    const std::string space = argv[6];
    loadTuning(argv[7]);
    fpk::edit::DehazeParams stored;
    const fpk::edit::DehazeParams *params = nullptr;
    if (argc > 8) {
        for (int i = 8; i < argc; ++i) {
            const std::string item = argv[i];
            const auto eq = item.find('=');
            if (eq == std::string::npos || eq == 0) throw std::runtime_error("param wants key=f64hex");
            stored[item.substr(0, eq)] = parseF64(item.c_str() + eq + 1);
        }
        params = &stored;
    }
    const cv::Mat out = fpk::edit::dehaze(image, amount, params, space);
    fpk::probe::writePx(argv[4], out);
    return 0;
}

}  // namespace

int editLocalDehaze(int argc, char **argv) {
    try {
        if (argc < 3) throw std::runtime_error("edit-local_dehaze wants run or tune");
        const std::string cmd = argv[2];
        if (cmd == "run") return runDehaze(argc, argv);
        if (cmd == "tune") return runTune(argc, argv);
        throw std::runtime_error("edit-local_dehaze command " + cmd);
    } catch (const std::exception &err) {
        std::cerr << err.what() << '\n';
        return 1;
    }
}

FPK_PROBE("edit-local_dehaze", editLocalDehaze);
