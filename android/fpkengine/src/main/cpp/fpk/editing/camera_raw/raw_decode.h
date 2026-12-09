// Sensor data out of a raw file with LibRaw, and nothing more.
//
// Desktop v5.0.3 raw_decode.py. LibRaw subtracts the black level, scales to the
// white level and demosaics. No white balance, no colour matrix, no gamma.
#pragma once

#include <array>
#include <optional>
#include <string>

#include <opencv2/core.hpp>

namespace fpk::edit {

// RawCapture (raw_decode.py:23). cameraRgb is (H, W, C) linear camera RGB,
// float32, 0 = black, 1 = sensor white, already oriented. C is 3 for Bayer RGB.
struct RawCapture {
    cv::Mat cameraRgb;
    std::array<double, 3> asShotNeutral{};
    // 3x3 float64, or nullopt when LibRaw's matrix is all zeros. None in Python.
    std::optional<cv::Mat> colorMatrix;
};

// RawWhite (raw_decode.py:33).
struct RawWhite {
    std::array<double, 3> asShotNeutral{};
    std::optional<cv::Mat> colorMatrix;
};

// read_white (raw_decode.py:52). As-shot neutral and colour matrix, no demosaic.
RawWhite readWhite(const std::string &path);

// decode (raw_decode.py:76). maxEdge nullopt is Python None.
// A zero edge is the same as None: bool(0) is false on the desktop.
RawCapture decode(const std::string &path, std::optional<int> maxEdge = std::nullopt);

}  // namespace fpk::edit
