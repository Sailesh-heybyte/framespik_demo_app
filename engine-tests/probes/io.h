// Writers for editing probes.
//
// Floats are little-endian hex, the same bytes as struct.pack('<f', v).hex()
// and struct.pack('<d', v).hex(), concatenated with no separator.
//
// A .px file is one text line then packed pixels, row by row, no row padding:
//   <height> <width> <channels> <dtype>\n
//   raw bytes
// dtype is u8, f32, or f64. This is not the culling probe's "<width> <height>
// <channels>" file. Colour channels are RGB, in that order, as the engine stores them.
//
// PNG is 8-bit only. A 3-channel image is RGB in memory and is stored so a
// reader that expects RGB (Pillow) sees those same channels. Float images go
// in a .px file.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <string>

#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

namespace fpk::probe {

inline std::string hexFloat32(float value) {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof bits);
    char buf[9];
    std::snprintf(buf, sizeof buf, "%02x%02x%02x%02x", static_cast<unsigned>(bits & 0xffu),
                  static_cast<unsigned>((bits >> 8) & 0xffu), static_cast<unsigned>((bits >> 16) & 0xffu),
                  static_cast<unsigned>((bits >> 24) & 0xffu));
    return buf;
}

inline std::string hexFloat64(double value) {
    std::uint64_t bits = 0;
    std::memcpy(&bits, &value, sizeof bits);
    char buf[17];
    std::snprintf(buf, sizeof buf, "%02x%02x%02x%02x%02x%02x%02x%02x", static_cast<unsigned>(bits & 0xffu),
                  static_cast<unsigned>((bits >> 8) & 0xffu), static_cast<unsigned>((bits >> 16) & 0xffu),
                  static_cast<unsigned>((bits >> 24) & 0xffu), static_cast<unsigned>((bits >> 32) & 0xffu),
                  static_cast<unsigned>((bits >> 40) & 0xffu), static_cast<unsigned>((bits >> 48) & 0xffu),
                  static_cast<unsigned>((bits >> 56) & 0xffu));
    return buf;
}

inline void appendFloat32Hex(std::string &out, const float *values, std::size_t count) {
    out.reserve(out.size() + count * 8);
    for (std::size_t i = 0; i < count; ++i) out += hexFloat32(values[i]);
}

inline void appendFloat64Hex(std::string &out, const double *values, std::size_t count) {
    out.reserve(out.size() + count * 16);
    for (std::size_t i = 0; i < count; ++i) out += hexFloat64(values[i]);
}

inline void writeFloat32Hex(std::ostream &out, const float *values, std::size_t count) {
    for (std::size_t i = 0; i < count; ++i) out << hexFloat32(values[i]);
}

inline void writeFloat64Hex(std::ostream &out, const double *values, std::size_t count) {
    for (std::size_t i = 0; i < count; ++i) out << hexFloat64(values[i]);
}

inline int pxItemBytes(const char *dtype) {
    if (std::strcmp(dtype, "u8") == 0) return 1;
    if (std::strcmp(dtype, "f32") == 0) return 4;
    if (std::strcmp(dtype, "f64") == 0) return 8;
    throw std::runtime_error(std::string("px dtype ") + dtype);
}

inline const char *pxDtype(int cvType) {
    switch (CV_MAT_DEPTH(cvType)) {
    case CV_8U:
        return "u8";
    case CV_32F:
        return "f32";
    case CV_64F:
        return "f64";
    default:
        throw std::runtime_error("px dtype is not u8, f32, or f64");
    }
}

// stepBytes is the row stride in bytes. 0, or a stride equal to the packed row, writes one block.
inline void writePx(const std::string &path, const void *data, int height, int width, int channels, const char *dtype,
                    int stepBytes = 0) {
    if (height < 0 || width < 0 || channels < 1) throw std::runtime_error("px size");
    std::ofstream out(path, std::ios::binary);
    if (!out) throw std::runtime_error("could not write " + path);
    out << height << ' ' << width << ' ' << channels << ' ' << dtype << '\n';
    const int rowBytes = width * channels * pxItemBytes(dtype);
    const auto *bytes = static_cast<const char *>(data);
    if (stepBytes == 0 || stepBytes == rowBytes) {
        out.write(bytes, static_cast<std::streamsize>(rowBytes) * height);
        return;
    }
    for (int y = 0; y < height; ++y)
        out.write(bytes + static_cast<std::ptrdiff_t>(y) * stepBytes, rowBytes);
}

inline void writePx(const std::string &path, const cv::Mat &image) {
    if (image.dims != 2) throw std::runtime_error("px image is not 2D");
    writePx(path, image.data, image.rows, image.cols, image.channels(), pxDtype(image.type()),
            static_cast<int>(image.step));
}

// 8-bit PNG. 1 channel stays gray. 3 channels are RGB in `image` and RGB in the file a Pillow
// reader returns. 4 channels are RGBA the same way.
inline void writePng(const std::string &path, const cv::Mat &image) {
    if (image.depth() != CV_8U) throw std::runtime_error("PNG writer is 8-bit; write a .px for other dtypes");
    if (image.channels() != 1 && image.channels() != 3 && image.channels() != 4)
        throw std::runtime_error("PNG writer channels must be 1, 3, or 4");
    cv::Mat stored;
    if (image.channels() == 3) cv::cvtColor(image, stored, cv::COLOR_RGB2BGR);
    else if (image.channels() == 4) cv::cvtColor(image, stored, cv::COLOR_RGBA2BGRA);
    else stored = image;
    if (!cv::imwrite(path, stored)) throw std::runtime_error("could not write " + path);
}

inline void writePng(const std::string &path, const std::uint8_t *data, int height, int width, int channels) {
    const int type = channels == 1 ? CV_8UC1 : channels == 3 ? CV_8UC3 : CV_8UC4;
    if (channels != 1 && channels != 3 && channels != 4) throw std::runtime_error("PNG writer channels must be 1, 3, or 4");
    const cv::Mat image(height, width, type, const_cast<std::uint8_t *>(data));
    writePng(path, image);
}

}  // namespace fpk::probe
