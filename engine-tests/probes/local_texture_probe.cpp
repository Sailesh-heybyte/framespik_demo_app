// edit-local_texture — local_ops.clarity, texture, local_contrast, and the four tuning dicts.
//
//   fpk_probe edit-local_texture run <clarity|texture|local_contrast> <in.px> <out.px>
//       <amount-f64-hex> <space> <tuning.json|-> [radius eps gain width saturation centre fine fine_radius]
//   fpk_probe edit-local_texture tune <tuning.json|-> <clarity_up|clarity_down|texture_up|texture_down>
//
// Floats on the command line and on stdout are little-endian hex (struct.pack('<d').hex()).
// Eight hex values mean Python params is that dict. Omitting them means params is None.
// tuning.json is the desktop file (photoCulling/data/local_tuning.json). "-" is the missing file:
// built-in defaults, and the edit blob is not read.
// local_contrast always takes the eight values (the Python argument has no default).

#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>

#include <opencv2/core.hpp>

#include "local_texture.h"
#include "io.h"
#include "registry.h"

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
    const std::streamsize bytes = static_cast<std::streamsize>(image.total() * image.elemSize());
    in.read(reinterpret_cast<char *>(image.data), bytes);
    if (in.gcount() != bytes) throw std::runtime_error("px truncated " + path);
    return image;
}

fpk::edit::LocalContrastParams paramsFrom(char **argv) {
    fpk::edit::LocalContrastParams p;
    p.radius = parseF64(argv[0]);
    p.eps = parseF64(argv[1]);
    p.gain = parseF64(argv[2]);
    p.width = parseF64(argv[3]);
    p.saturation = parseF64(argv[4]);
    p.centre = parseF64(argv[5]);
    p.fine = parseF64(argv[6]);
    p.fineRadius = parseF64(argv[7]);
    return p;
}

void loadTuning(const char *path) {
    if (std::strcmp(path, "-") == 0) fpk::edit::setLocalTextureTuningJson({});
    else fpk::edit::setLocalTextureTuningJson(readFile(path));
}

int runOp(int argc, char **argv) {
    // argv here is the process argv. run is argv[2].
    if (argc != 9 && argc != 17) throw std::runtime_error("run wants 7 arguments, or 7 plus 8 param hex values");
    const std::string op = argv[3];
    const cv::Mat image = readPx(argv[4]);
    const double amount = parseF64(argv[6]);
    const std::string space = argv[7];
    const bool explicitParams = argc == 17;
    fpk::edit::LocalContrastParams stored;
    const fpk::edit::LocalContrastParams *params = nullptr;
    if (explicitParams) {
        stored = paramsFrom(argv + 9);
        params = &stored;
    } else if (op != "local_contrast") {
        loadTuning(argv[8]);
    } else {
        throw std::runtime_error("local_contrast requires the 8 param hex values");
    }
    cv::Mat out;
    if (op == "clarity") out = fpk::edit::clarity(image, amount, params, space);
    else if (op == "texture") out = fpk::edit::texture(image, amount, params, space);
    else if (op == "local_contrast") out = fpk::edit::localContrast(image, amount, *params, space);
    else throw std::runtime_error("operator " + op);
    fpk::probe::writePx(argv[5], out);
    return 0;
}

int runTune(int argc, char **argv) {
    if (argc != 5) throw std::runtime_error("tune wants <tuning.json|-> <name>");
    loadTuning(argv[3]);
    const fpk::edit::LocalContrastParams p = fpk::edit::tunedLocalContrast(argv[4]);
    std::cout << fpk::probe::hexFloat64(p.radius) << ' ' << fpk::probe::hexFloat64(p.eps) << ' '
              << fpk::probe::hexFloat64(p.gain) << ' ' << fpk::probe::hexFloat64(p.width) << ' '
              << fpk::probe::hexFloat64(p.saturation) << ' ' << fpk::probe::hexFloat64(p.centre) << ' '
              << fpk::probe::hexFloat64(p.fine) << ' ' << fpk::probe::hexFloat64(p.fineRadius) << '\n';
    return 0;
}

}  // namespace

int editLocalTexture(int argc, char **argv) {
    try {
        if (argc < 3) throw std::runtime_error("missing subcommand");
        const std::string sub = argv[2];
        if (sub == "run") return runOp(argc, argv);
        if (sub == "tune") return runTune(argc, argv);
        throw std::runtime_error("subcommand " + sub);
    } catch (const std::exception &ex) {
        std::cerr << ex.what() << '\n';
        return 1;
    }
}

FPK_PROBE("edit-local_texture", editLocalTexture);
