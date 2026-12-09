// edit-local-misc — local_ops.py functions owned by local_misc (agent 21).
//
// argv[1] is edit-local-misc. The subcommand is argv[2]. Floats are little-endian
// hex (struct.pack('<d').hex() or '<f'). Images are .px files.
//
//   tuning <tuning.json>
//   tuning-switch <first.json> <second.json>
//   pixels <fraction-f64hex> <height> <width>
//   photo-key <luma.px>
//   luma <in.px> <out.px> <space>
//   box <in.px> <out.px> <size>
//   gaussian <in.px> <out.px> <sigma-f64hex>
//   interp <in.px> <out.px> <knots-f64hex> <values-f64hex>
//   np-interp <in.px> <out.px> <knots-f64hex> <values-f64hex>
//   guided <guide.px> <source.px> <out.px> <radius> <eps-f64hex>
//   smooth-base <in.px> <out.px> <fraction-f64hex> <eps-f64hex>
//   smoothstep <in.px> <out.px> <edge0-f64hex> <edge1-f64hex>
//   sat-scalar <in.px> <out.px> <factor-f64hex> <space>
//   sat-map <in.px> <factor.px> <out.px> <space>
//   highlights <in.px> <out.px> <amount-f64hex> <space> <tuning.json> [params.json]
//   shadows <in.px> <out.px> <amount-f64hex> <space> <tuning.json> [params.json]
//   regions <in.px> <out.px> <highlight-f64hex> <shadow-f64hex> <space> <tuning.json>
//   region-tone <in.px> <out.px> <amount-f64hex> <space> <params.json>
//   vignette-mask <out.px> <h> <w> <mid-f64hex> <round-f64hex> <feather-f64hex> <tuning.json> <-|left top right bottom>
//   vignette-factor <mask.px> <bright.px> <out.px> <amount-f64hex> <highlights-f64hex> <tuning.json> [params.json]
//   vignette <in.px> <out.px> <amount> <mid> <round> <feather> <highlights> <tuning.json> <-|params.json> <-|left top right bottom>
//   sharpen <in.px> <out.px> <amount> <radius> <detail> <masking> <ratio> <tuning.json>
//   denoise <in.px> <out.px> <luma> <color> <ratio> <tuning.json>
//   mixed-noise <out.px> <h> <w> <lag-f64hex> <seed>
//   particle-noise <out.px> <h> <w> <sigma-f64hex> <ring-f64hex> <seed>
//   full-grain <out.px> <h> <w> <amount> <size> <rough> <tuning.json> <seed>
//   grain <in.px> <out.px> <amount> <size> <rough> <ratio> <0|1> <tuning.json>
//   save-tuning <stored.json> <dest.json>
#include "registry.h"
#include "io.h"

#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include <opencv2/core.hpp>

#include "local_misc.h"

namespace {

int hexNibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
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
    if (hex.empty() || hex.size() % 16 != 0) throw std::invalid_argument("float64 list hex");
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

std::string readText(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("could not read " + path);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

int argInt(const char *text) {
    std::size_t used = 0;
    const int value = std::stoi(text, &used);
    if (text[used] != '\0') throw std::invalid_argument("integer");
    return value;
}

std::uint64_t argSeed(const char *text) {
    std::size_t used = 0;
    const unsigned long long value = std::stoull(text, &used);
    if (text[used] != '\0') throw std::invalid_argument("seed");
    return static_cast<std::uint64_t>(value);
}

void useTuning(const char *path) {
    fpk::edit::setTuningFile(path);
    fpk::edit::localMiscForget();
}

fpk::edit::OpParams paramsFrom(const char *path) { return fpk::edit::opParamsFromJson(readText(path)); }

bool cropArgs(int argc, char **argv, int index, fpk::edit::CropBox &box) {
    if (index >= argc) throw std::runtime_error("vignette frame is - or left top right bottom");
    if (std::strcmp(argv[index], "-") == 0) return false;
    if (index + 3 >= argc) throw std::runtime_error("vignette frame wants four integers");
    box.left = argInt(argv[index]);
    box.top = argInt(argv[index + 1]);
    box.right = argInt(argv[index + 2]);
    box.bottom = argInt(argv[index + 3]);
    return true;
}

void writeImage(const char *path, const cv::Mat &image) { fpk::probe::writePx(path, image); }

}  // namespace

int editLocalMisc(int argc, char **argv) {
    if (argc < 3) throw std::runtime_error("edit-local-misc <subcommand> ...");
    const std::string op(argv[2]);
    if (op == "tuning") {
        if (argc != 4) throw std::runtime_error("edit-local-misc tuning <tuning.json>");
        useTuning(argv[3]);
        std::cout << fpk::edit::tuningReport();
        return 0;
    }
    if (op == "tuning-switch") {
        if (argc != 5) throw std::runtime_error("edit-local-misc tuning-switch <first.json> <second.json>");
        useTuning(argv[3]);
        const std::string first = fpk::edit::tuningReport();
        useTuning(argv[4]);
        std::cout << first << "---\n" << fpk::edit::tuningReport();
        return 0;
    }
    if (op == "pixels") {
        if (argc != 6) throw std::runtime_error("edit-local-misc pixels <fraction-f64hex> <height> <width>");
        cv::Mat shape(argInt(argv[4]), argInt(argv[5]), CV_32FC3);
        std::cout << fpk::edit::pixels(parseF64(argv[3]), shape) << '\n';
        return 0;
    }
    if (op == "photo-key") {
        if (argc != 4) throw std::runtime_error("edit-local-misc photo-key <luma.px>");
        std::cout << fpk::probe::hexFloat64(fpk::edit::photoKey(readProbePx(argv[3]))) << '\n';
        return 0;
    }
    if (op == "luma") {
        if (argc != 6) throw std::runtime_error("edit-local-misc luma <in.px> <out.px> <space>");
        writeImage(argv[4], fpk::edit::luma(readProbePx(argv[3]), argv[5]));
        return 0;
    }
    if (op == "box") {
        if (argc != 6) throw std::runtime_error("edit-local-misc box <in.px> <out.px> <size>");
        writeImage(argv[4], fpk::edit::box(readProbePx(argv[3]), argInt(argv[5])));
        return 0;
    }
    if (op == "gaussian") {
        if (argc != 6) throw std::runtime_error("edit-local-misc gaussian <in.px> <out.px> <sigma-f64hex>");
        writeImage(argv[4], fpk::edit::gaussian(readProbePx(argv[3]), parseF64(argv[5])));
        return 0;
    }
    if (op == "interp" || op == "np-interp") {
        if (argc != 7) throw std::runtime_error("edit-local-misc interp <in.px> <out.px> <knots-f64hex> <values-f64hex>");
        const cv::Mat image = readProbePx(argv[3]);
        const std::vector<double> knots = parseF64List(argv[5]);
        const std::vector<double> values = parseF64List(argv[6]);
        const cv::Mat out = op == "interp" ? fpk::edit::interp(image, knots, values)
                                           : fpk::edit::npInterp(image, knots, values);
        writeImage(argv[4], out);
        return 0;
    }
    if (op == "guided") {
        if (argc != 8) throw std::runtime_error("edit-local-misc guided <guide.px> <source.px> <out.px> <radius> <eps-f64hex>");
        writeImage(argv[5], fpk::edit::guided(readProbePx(argv[3]), readProbePx(argv[4]), argInt(argv[6]), parseF64(argv[7])));
        return 0;
    }
    if (op == "smooth-base") {
        if (argc != 7) throw std::runtime_error("edit-local-misc smooth-base <in.px> <out.px> <fraction-f64hex> <eps-f64hex>");
        writeImage(argv[4], fpk::edit::smoothBase(readProbePx(argv[3]), parseF64(argv[5]), parseF64(argv[6])));
        return 0;
    }
    if (op == "smoothstep") {
        if (argc != 7) throw std::runtime_error("edit-local-misc smoothstep <in.px> <out.px> <edge0-f64hex> <edge1-f64hex>");
        writeImage(argv[4], fpk::edit::localMiscSmoothstep(parseF64(argv[5]), parseF64(argv[6]), readProbePx(argv[3])));
        return 0;
    }
    if (op == "sat-scalar") {
        if (argc != 7) throw std::runtime_error("edit-local-misc sat-scalar <in.px> <out.px> <factor-f64hex> <space>");
        writeImage(argv[4], fpk::edit::withSaturation(readProbePx(argv[3]), parseF64(argv[5]), argv[6]));
        return 0;
    }
    if (op == "sat-map") {
        if (argc != 7) throw std::runtime_error("edit-local-misc sat-map <in.px> <factor.px> <out.px> <space>");
        writeImage(argv[5], fpk::edit::withSaturation(readProbePx(argv[3]), readProbePx(argv[4]), argv[6]));
        return 0;
    }
    if (op == "highlights" || op == "shadows") {
        if (argc != 8 && argc != 9)
            throw std::runtime_error("edit-local-misc highlights <in.px> <out.px> <amount-f64hex> <space> <tuning.json> [params.json]");
        useTuning(argv[7]);
        fpk::edit::OpParams parsed;
        const fpk::edit::OpParams *extra = nullptr;
        if (argc == 9) {
            parsed = paramsFrom(argv[8]);
            extra = &parsed;
        }
        const cv::Mat image = readProbePx(argv[3]);
        const double amount = parseF64(argv[5]);
        const cv::Mat out = op == "highlights" ? fpk::edit::highlights(image, amount, extra, argv[6])
                                               : fpk::edit::shadows(image, amount, extra, argv[6]);
        writeImage(argv[4], out);
        return 0;
    }
    if (op == "regions") {
        if (argc != 9)
            throw std::runtime_error("edit-local-misc regions <in.px> <out.px> <highlight-f64hex> <shadow-f64hex> <space> <tuning.json>");
        useTuning(argv[8]);
        writeImage(argv[4], fpk::edit::regions(readProbePx(argv[3]), parseF64(argv[5]), parseF64(argv[6]), argv[7]));
        return 0;
    }
    if (op == "region-tone") {
        if (argc != 8)
            throw std::runtime_error("edit-local-misc region-tone <in.px> <out.px> <amount-f64hex> <space> <params.json>");
        const fpk::edit::OpParams parsed = paramsFrom(argv[7]);
        writeImage(argv[4], fpk::edit::regionTone(readProbePx(argv[3]), parseF64(argv[5]), parsed, argv[6]));
        return 0;
    }
    if (op == "vignette-mask") {
        if (argc != 11 && argc != 14)
            throw std::runtime_error("edit-local-misc vignette-mask <out.px> <h> <w> <mid> <round> <feather> <tuning.json> <-|left top right bottom>");
        useTuning(argv[9]);
        fpk::edit::CropBox box;
        const fpk::edit::CropBox *frame = cropArgs(argc, argv, 10, box) ? &box : nullptr;
        const cv::Mat mask = fpk::edit::vignetteMask(fpk::edit::Hw{argInt(argv[4]), argInt(argv[5])}, parseF64(argv[6]),
                                                     parseF64(argv[7]), parseF64(argv[8]), frame, nullptr);
        writeImage(argv[3], mask);
        return 0;
    }
    if (op == "vignette-factor") {
        if (argc != 9 && argc != 10)
            throw std::runtime_error(
                "edit-local-misc vignette-factor <mask.px> <bright.px> <out.px> <amount> <highlights> <tuning.json> [params.json]");
        useTuning(argv[8]);
        fpk::edit::OpParams parsed;
        const fpk::edit::OpParams *extra = nullptr;
        if (argc == 10) {
            parsed = paramsFrom(argv[9]);
            extra = &parsed;
        }
        writeImage(argv[5], fpk::edit::vignetteFactor(readProbePx(argv[3]), readProbePx(argv[4]), parseF64(argv[6]),
                                                      parseF64(argv[7]), extra));
        return 0;
    }
    if (op == "vignette") {
        if (argc != 13 && argc != 16)
            throw std::runtime_error(
                "edit-local-misc vignette <in.px> <out.px> <amount> <mid> <round> <feather> <highlights> <tuning.json> "
                "<-|params.json> <-|left top right bottom>");
        useTuning(argv[10]);
        fpk::edit::OpParams parsed;
        const fpk::edit::OpParams *extra = nullptr;
        if (std::strcmp(argv[11], "-") != 0) {
            parsed = paramsFrom(argv[11]);
            extra = &parsed;
        }
        fpk::edit::CropBox box;
        const fpk::edit::CropBox *frame = cropArgs(argc, argv, 12, box) ? &box : nullptr;
        writeImage(argv[4], fpk::edit::vignette(readProbePx(argv[3]), parseF64(argv[5]), parseF64(argv[6]), parseF64(argv[7]),
                                                parseF64(argv[8]), parseF64(argv[9]), frame, extra));
        return 0;
    }
    if (op == "sharpen") {
        if (argc != 11)
            throw std::runtime_error(
                "edit-local-misc sharpen <in.px> <out.px> <amount> <radius> <detail> <masking> <ratio> <tuning.json>");
        useTuning(argv[10]);
        writeImage(argv[4], fpk::edit::sharpen(readProbePx(argv[3]), parseF64(argv[5]), parseF64(argv[6]), parseF64(argv[7]),
                                               parseF64(argv[8]), parseF64(argv[9]), nullptr));
        return 0;
    }
    if (op == "denoise") {
        if (argc != 9) throw std::runtime_error("edit-local-misc denoise <in.px> <out.px> <luma> <color> <ratio> <tuning.json>");
        useTuning(argv[8]);
        writeImage(argv[4], fpk::edit::denoise(readProbePx(argv[3]), parseF64(argv[5]), parseF64(argv[6]), parseF64(argv[7]), nullptr));
        return 0;
    }
    if (op == "mixed-noise") {
        if (argc != 8) throw std::runtime_error("edit-local-misc mixed-noise <out.px> <h> <w> <lag-f64hex> <seed>");
        writeImage(argv[3], fpk::edit::mixedNoise(fpk::edit::Hw{argInt(argv[4]), argInt(argv[5])}, parseF64(argv[6]), argSeed(argv[7])));
        return 0;
    }
    if (op == "particle-noise") {
        if (argc != 9)
            throw std::runtime_error("edit-local-misc particle-noise <out.px> <h> <w> <sigma-f64hex> <ring-f64hex> <seed>");
        writeImage(argv[3], fpk::edit::particleNoise(fpk::edit::Hw{argInt(argv[4]), argInt(argv[5])}, parseF64(argv[6]),
                                                     parseF64(argv[7]), argSeed(argv[8])));
        return 0;
    }
    if (op == "full-grain") {
        if (argc != 11)
            throw std::runtime_error("edit-local-misc full-grain <out.px> <h> <w> <amount> <size> <rough> <tuning.json> <seed>");
        useTuning(argv[9]);
        const auto made = fpk::edit::fullGrain(fpk::edit::Hw{argInt(argv[4]), argInt(argv[5])}, parseF64(argv[6]), parseF64(argv[7]),
                                              parseF64(argv[8]), fpk::edit::tuning().at("grain"), argSeed(argv[10]));
        writeImage(argv[3], made.first);
        std::cout << fpk::probe::hexFloat64(made.second) << '\n';
        return 0;
    }
    if (op == "grain") {
        if (argc != 11)
            throw std::runtime_error(
                "edit-local-misc grain <in.px> <out.px> <amount> <size> <rough> <ratio> <0|1> <tuning.json>");
        useTuning(argv[10]);
        const bool soften = std::strcmp(argv[9], "1") == 0;
        if (!soften && std::strcmp(argv[9], "0") != 0) throw std::runtime_error("grain soften is 0 or 1");
        writeImage(argv[4], fpk::edit::grain(readProbePx(argv[3]), parseF64(argv[5]), parseF64(argv[6]), parseF64(argv[7]),
                                             parseF64(argv[8]), nullptr, soften));
        return 0;
    }
    if (op == "save-tuning") {
        if (argc != 5) throw std::runtime_error("edit-local-misc save-tuning <stored.json> <dest.json>");
        fpk::edit::setTuningFile(argv[4]);
        fpk::edit::saveTuning(fpk::edit::parseStoredJson(readText(argv[3])));
        std::cout << "ok\n";
        return 0;
    }
    throw std::runtime_error("edit-local-misc unknown subcommand " + op);
}

FPK_PROBE("edit-local-misc", editLocalMisc);
