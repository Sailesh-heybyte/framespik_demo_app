// cullGrade/imaging/face_crop.py: a face chip cut from the original photo.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "pil_image.h"

namespace fpk::img {

constexpr int CHIP_EDGE = 360;

struct FaceBox {
    double x = 0, y = 0, w = 0, h = 0;  // 0..1 of the photo, as the detector stored it
};

// The chip's pixels (crop with 22% padding, then a LANCZOS thumbnail).
PilImage faceCrop(const std::string &path, const FaceBox &box, int edge = CHIP_EDGE);
// face_crop_jpeg: the chip as a quality-90 JPEG.
std::vector<uint8_t> faceCropJpeg(const std::string &path, const FaceBox &box, int edge = CHIP_EDGE);

}  // namespace fpk::img
