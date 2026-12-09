// fpk_probe edit-raw_decode white <photo>
// fpk_probe edit-raw_decode decode <photo> <maxEdge|none> <out.px>
//
// stdout:
//   neutral <3 float64, little-endian hex>
//   matrix <9 float64 row-major hex, or none>
// decode also writes camera_rgb as a float32 .px file.

#include <cstddef>
#include <cstring>
#include <iostream>
#include <optional>
#include <string>

#include "io.h"
#include "raw_decode.h"
#include "registry.h"

namespace {

void printNeutral(const std::array<double, 3> &neutral) {
    std::cout << "neutral ";
    fpk::probe::writeFloat64Hex(std::cout, neutral.data(), 3);
    std::cout << '\n';
}

void printMatrix(const std::optional<cv::Mat> &matrix) {
    std::cout << "matrix ";
    if (!matrix) {
        std::cout << "none\n";
        return;
    }
    const cv::Mat &values = *matrix;
    for (int row = 0; row < values.rows; ++row) {
        fpk::probe::writeFloat64Hex(std::cout, values.ptr<double>(row), static_cast<std::size_t>(values.cols));
    }
    std::cout << '\n';
}

void usage() {
    std::cerr << "edit-raw_decode white <photo>\n"
              << "edit-raw_decode decode <photo> <maxEdge|none> <out.px>\n";
}

}  // namespace

int editRawDecode(int argc, char **argv) {
    try {
        if (argc < 4) {
            usage();
            return 2;
        }
        const std::string mode = argv[2];
        if (mode == "white") {
            if (argc != 4) {
                usage();
                return 2;
            }
            const fpk::edit::RawWhite white = fpk::edit::readWhite(argv[3]);
            printNeutral(white.asShotNeutral);
            printMatrix(white.colorMatrix);
            return 0;
        }
        if (mode == "decode") {
            if (argc != 6) {
                usage();
                return 2;
            }
            std::optional<int> maxEdge;
            if (std::strcmp(argv[4], "none") != 0) maxEdge = std::stoi(argv[4]);
            const fpk::edit::RawCapture capture = fpk::edit::decode(argv[3], maxEdge);
            fpk::probe::writePx(argv[5], capture.cameraRgb);
            printNeutral(capture.asShotNeutral);
            printMatrix(capture.colorMatrix);
            return 0;
        }
        usage();
        return 2;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}

FPK_PROBE("edit-raw_decode", editRawDecode);
