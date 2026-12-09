#include "probes/registry.h"

#include "jpeg_save.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include <opencv2/core.hpp>

namespace {

std::vector<std::uint8_t> readAll(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("could not read " + path);
    return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

void writeAll(const std::string &path, const std::uint8_t *data, std::size_t size) {
    std::ofstream out(path, std::ios::binary);
    if (!out) throw std::runtime_error("could not write " + path);
    out.write(reinterpret_cast<const char *>(data), static_cast<std::streamsize>(size));
}

cv::Mat readPx(const std::string &path) {
    const std::vector<std::uint8_t> file = readAll(path);
    const auto nl = std::find(file.begin(), file.end(), static_cast<std::uint8_t>('\n'));
    if (nl == file.end()) throw std::runtime_error("px header");
    std::string header(file.begin(), nl);
    if (!header.empty() && header.back() == '\r') header.pop_back();
    std::istringstream line(header);
    int height = 0;
    int width = 0;
    int channels = 0;
    std::string dtype;
    line >> height >> width >> channels >> dtype;
    if (!line || dtype != "u8" || height < 1 || width < 1 || (channels != 1 && channels != 3)) {
        throw std::runtime_error("px header");
    }
    const std::size_t body = static_cast<std::size_t>(nl - file.begin()) + 1;
    const std::size_t need = static_cast<std::size_t>(height) * static_cast<unsigned>(width) * static_cast<unsigned>(channels);
    if (file.size() < body + need) throw std::runtime_error("px body");
    cv::Mat image(height, width, channels == 1 ? CV_8UC1 : CV_8UC3);
    std::memcpy(image.data, file.data() + body, need);
    return image;
}

std::vector<std::uint8_t> readMaybe(const char *path) {
    if (path == nullptr || std::string(path) == "-") return {};
    return readAll(path);
}

}  // namespace

int editPillowJpegSave(int argc, char **argv) {
    try {
        if (argc < 3) throw std::runtime_error("usage");
        const std::string op = argv[2];
        if (op == "icc") {
            if (argc != 4) throw std::runtime_error("usage");
            const auto &icc = fpk::edit::srgbIcc();
            writeAll(argv[3], icc.data(), icc.size());
            return 0;
        }
        if (op == "exif") {
            if (argc != 5) throw std::runtime_error("usage");
            const std::vector<std::uint8_t> bytes = fpk::edit::uprightExif(argv[3]);
            if (bytes.empty()) {
                const char none[] = "NONE";
                writeAll(argv[4], reinterpret_cast<const std::uint8_t *>(none), 4);
            } else {
                writeAll(argv[4], bytes.data(), bytes.size());
            }
            return 0;
        }
        if (op == "corrected") {
            if (argc != 6) throw std::runtime_error("usage");
            const cv::Mat image = readPx(argv[3]);
            const std::vector<std::uint8_t> exif = readMaybe(argv[5]);
            const auto options = exif.empty() ? fpk::edit::jpegSaveOptions(nullptr, 0)
                                              : fpk::edit::jpegSaveOptions(exif.data(), exif.size());
            const std::vector<std::uint8_t> jpeg = fpk::edit::save(image, 95, true, options);
            writeAll(argv[4], jpeg.data(), jpeg.size());
            return 0;
        }
        if (op == "save") {
            if (argc != 13) throw std::runtime_error("usage");
            const cv::Mat image = readPx(argv[3]);
            fpk::edit::JpegSaveParams params;
            params.quality = std::stoi(argv[5]);
            params.optimize = std::stoi(argv[6]) != 0;
            params.subsampling = std::stoi(argv[7]);
            params.xDpi = std::stod(argv[8]);
            params.yDpi = std::stod(argv[9]);
            if (std::stoi(argv[10]) != 0) params.iccProfile = fpk::edit::srgbIcc();
            params.exif = readMaybe(argv[11]);
            params.xmp = readMaybe(argv[12]);
            const std::vector<std::uint8_t> jpeg = fpk::edit::save(image, params);
            writeAll(argv[4], jpeg.data(), jpeg.size());
            return 0;
        }
        throw std::runtime_error("usage");
    } catch (const std::exception &err) {
        std::cerr << err.what() << '\n';
        return 1;
    }
}

FPK_PROBE("edit-pillow_jpeg_save", editPillowJpegSave);
