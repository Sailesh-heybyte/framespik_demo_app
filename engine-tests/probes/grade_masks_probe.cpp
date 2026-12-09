// fpk_probe edit-grade-masks
//
//   radial <h> <w> <left> <top> <right> <bottom> <feather> <inverted> <out.px>
//   linear <h> <w> <zeroX> <zeroY> <fullX> <fullY> <inverted> <out.px>
//   people <in.px> <out.px> none | <row> [row...]
//   local <in.px> <out.px> <scale> none | <amount> [row...] [--source <px>]
//
// A row is comma-separated ints, the same list parse_develop stores.
// people prints "none" or "copy". Images are .px files from probes/io.h.

#include "grade_masks.h"
#include "io.h"
#include "registry.h"

#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

cv::Mat readPx(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("could not read " + path);
    std::string header;
    std::getline(in, header);
    if (!header.empty() && header.back() == '\r') header.pop_back();
    std::istringstream head(header);
    int height = 0, width = 0, channels = 0;
    std::string dtype;
    if (!(head >> height >> width >> channels >> dtype)) throw std::runtime_error("px header " + path);
    int depth = -1;
    if (dtype == "u8") depth = CV_8U;
    else if (dtype == "f32") depth = CV_32F;
    else if (dtype == "f64") depth = CV_64F;
    else throw std::runtime_error("px dtype " + dtype);
    if (channels != 1 && channels != 3) throw std::runtime_error("px channels");
    cv::Mat image(height, width, CV_MAKETYPE(depth, channels));
    const auto bytes = static_cast<std::streamsize>(image.total() * image.elemSize());
    if (bytes > 0) in.read(reinterpret_cast<char *>(image.data), bytes);
    if (in.gcount() != bytes) throw std::runtime_error("px short " + path);
    return image;
}

std::vector<int> parseRow(const std::string &text) {
    std::vector<int> row;
    std::stringstream stream(text);
    std::string piece;
    while (std::getline(stream, piece, ',')) row.push_back(std::stoi(piece));
    return row;
}

int radialCommand(int argc, char **argv) {
    if (argc != 12) throw std::runtime_error("radial <h> <w> <left> <top> <right> <bottom> <feather> <inverted> <out.px>");
    const int height = std::stoi(argv[3]);
    const int width = std::stoi(argv[4]);
    const cv::Mat weight = fpk::edit::radialWeight({height, width}, std::stod(argv[5]), std::stod(argv[6]), std::stod(argv[7]),
                                                   std::stod(argv[8]), std::stod(argv[9]), std::stoi(argv[10]) != 0);
    fpk::probe::writePx(argv[11], weight);
    return 0;
}

int linearCommand(int argc, char **argv) {
    if (argc != 11) throw std::runtime_error("linear <h> <w> <zeroX> <zeroY> <fullX> <fullY> <inverted> <out.px>");
    const int height = std::stoi(argv[3]);
    const int width = std::stoi(argv[4]);
    const cv::Mat weight = fpk::edit::linearWeight({height, width}, std::stod(argv[5]), std::stod(argv[6]), std::stod(argv[7]),
                                                   std::stod(argv[8]), std::stoi(argv[9]) != 0);
    fpk::probe::writePx(argv[10], weight);
    return 0;
}

fpk::edit::Masks rowsFrom(int argc, char **argv, int first) {
    fpk::edit::Masks masks;
    masks.amount = 100;
    for (int i = first; i < argc; ++i) masks.rows.push_back(parseRow(argv[i]));
    return masks;
}

int peopleCommand(int argc, char **argv) {
    if (argc < 6) throw std::runtime_error("people <in.px> <out.px> none | <row> [row...]");
    const cv::Mat image = readPx(argv[3]);
    const fpk::edit::Masks *masks = nullptr;
    fpk::edit::Masks held;
    if (std::string(argv[5]) != "none") {
        held = rowsFrom(argc, argv, 5);
        masks = &held;
    }
    const std::optional<cv::Mat> copy = fpk::edit::peopleSource(image, masks);
    if (!copy) {
        std::cout << "none\n";
        return 0;
    }
    fpk::probe::writePx(argv[4], *copy);
    std::cout << "copy\n";
    return 0;
}

int localCommand(int argc, char **argv) {
    if (argc < 7) throw std::runtime_error("local <in.px> <out.px> <scale> none | <amount> [row...] [--source <px>]");
    const cv::Mat image = readPx(argv[3]);
    const double scale = std::stod(argv[5]);
    const fpk::edit::Masks *masks = nullptr;
    fpk::edit::Masks held;
    cv::Mat sourceImage;
    const cv::Mat *source = nullptr;
    if (std::string(argv[6]) != "none") {
        held.amount = std::stoi(argv[6]);
        for (int i = 7; i < argc; ++i) {
            if (std::string(argv[i]) == "--source") {
                if (i + 1 >= argc) throw std::runtime_error("local --source <px>");
                sourceImage = readPx(argv[++i]);
                source = &sourceImage;
                continue;
            }
            held.rows.push_back(parseRow(argv[i]));
        }
        masks = &held;
    } else {
        for (int i = 7; i < argc; ++i) {
            if (std::string(argv[i]) == "--source" && i + 1 < argc) {
                sourceImage = readPx(argv[++i]);
                source = &sourceImage;
            }
        }
    }
    const cv::Mat out = fpk::edit::localMasks(image, masks, scale, source);
    fpk::probe::writePx(argv[4], out);
    return 0;
}

}  // namespace

int editGradeMasks(int argc, char **argv) {
    try {
        if (argc < 3) throw std::runtime_error("edit-grade-masks radial|linear|people|local ...");
        const std::string mode(argv[2]);
        if (mode == "radial") return radialCommand(argc, argv);
        if (mode == "linear") return linearCommand(argc, argv);
        if (mode == "people") return peopleCommand(argc, argv);
        if (mode == "local") return localCommand(argc, argv);
        throw std::runtime_error("edit-grade-masks radial|linear|people|local ...");
    } catch (const std::exception &err) {
        std::cerr << err.what() << '\n';
        return 1;
    }
}

FPK_PROBE("edit-grade-masks", editGradeMasks);
