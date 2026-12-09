// fpk_probe edit-people-parts manifest
// fpk_probe edit-people-parts find
// fpk_probe edit-people-parts infer <image.png|image.px> <out.px> [cpu]
//
// infer with no flag calls scene_map._infer(image) (providers None).
// infer ... cpu calls scene_map._infer(image, ['CPUExecutionProvider']).
// A missing model prints "none" and exits 0. That is Python None, not a probe failure.
// PNG/JPEG are cv::imread + COLOR_BGR2RGB. A .px file is the probe .px layout (RGB).

#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>

#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

#include "people_parts.h"

#include "io.h"
#include "registry.h"

namespace {

bool endsWith(const std::string &text, const char *suffix) {
    const std::size_t n = std::strlen(suffix);
    return text.size() >= n && text.compare(text.size() - n, n, suffix) == 0;
}

cv::Mat readPxFile(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("could not read " + path);
    std::string header;
    std::getline(in, header);
    if (!header.empty() && header.back() == '\r') header.pop_back();
    int height = 0;
    int width = 0;
    int channels = 0;
    std::string dtype;
    std::istringstream line(header);
    line >> height >> width >> channels >> dtype;
    if (!line || height < 1 || width < 1 || channels < 1) throw std::runtime_error("px header " + path);
    int depth = -1;
    if (dtype == "u8") depth = CV_8U;
    else if (dtype == "f32") depth = CV_32F;
    else if (dtype == "f64") depth = CV_64F;
    else throw std::runtime_error("px dtype " + dtype);
    cv::Mat image(height, width, CV_MAKETYPE(depth, channels));
    const auto bytes = static_cast<std::streamsize>(image.total() * image.elemSize());
    in.read(reinterpret_cast<char *>(image.data), bytes);
    if (in.gcount() != bytes) throw std::runtime_error("px short " + path);
    return image;
}

cv::Mat loadImage(const std::string &path) {
    if (endsWith(path, ".px")) return readPxFile(path);
    cv::Mat bgr = cv::imread(path, cv::IMREAD_COLOR);
    if (bgr.empty()) throw std::runtime_error("could not read " + path);
    cv::Mat rgb;
    cv::cvtColor(bgr, rgb, cv::COLOR_BGR2RGB);
    return rgb;
}

void printManifest() {
    const fpk::edit::PeoplePartsManifest row = fpk::edit::manifest();
    std::cout << "fileName " << row.fileName << "\n"
              << "sourceUrl " << row.sourceUrl << "\n"
              << "sourceSha256 " << row.sourceSha256 << "\n"
              << "sha256 " << row.sha256 << "\n"
              << "licence " << row.licence << "\n"
              << "inputSize " << row.inputSize << "\n"
              << "inputLayout " << row.inputLayout << "\n"
              << "inputScaling " << row.inputScaling << "\n"
              << "inputScalingSource " << row.inputScalingSource << "\n";
}

}  // namespace

int editPeopleParts(int argc, char **argv) {
    try {
        if (argc < 3) {
            std::cerr << "edit-people-parts manifest|find|infer <image> <out.px> [cpu]\n";
            return 2;
        }
        const std::string op = argv[2];
        if (op == "manifest") {
            printManifest();
            return 0;
        }
        if (op == "find") {
            const std::optional<std::string> found = fpk::edit::findModel();
            if (!found) std::cout << "none\n";
            else std::cout << "path " << *found << "\n";
            return 0;
        }
        if (op == "infer") {
            if (argc < 5) {
                std::cerr << "edit-people-parts infer <image> <out.px> [cpu]\n";
                return 2;
            }
            const cv::Mat image = loadImage(argv[3]);
            const bool cpu = argc >= 6 && std::strcmp(argv[5], "cpu") == 0;
            if (argc >= 6 && !cpu) throw std::runtime_error("edit-people-parts infer flag must be cpu");
            std::optional<cv::Mat> result;
            if (cpu) {
                const std::vector<std::string> providers = {"CPUExecutionProvider"};
                result = fpk::edit::infer(image, &providers);
            } else {
                result = fpk::edit::infer(image, nullptr);
            }
            if (!result) {
                std::cout << "none\n";
                return 0;
            }
            fpk::probe::writePx(argv[4], *result);
            std::cout << "f32 " << result->rows << " " << result->cols << " " << result->channels() << "\n";
            return 0;
        }
        std::cerr << "unknown edit-people-parts op\n";
        return 2;
    } catch (const std::exception &err) {
        std::cerr << err.what() << "\n";
        return 1;
    }
}

FPK_PROBE("edit-people-parts", editPeopleParts);
