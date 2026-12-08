// cullGrade/imaging/color_management.py: to_srgb, through Little CMS as Pillow's ImageCms calls it.
#pragma once

#include <optional>
#include <vector>

#include "pil_image.h"

namespace fpk::img {

struct SrgbResult {
    PilImage image;
    // Whether the picture still carries its file's EXIF afterwards. ImageCms builds a
    // new picture when it converts a profile, so the desktop's exif_transpose then finds
    // no Orientation and leaves such a photo unturned. The phone does the same.
    bool keepsExif = true;
};

SrgbResult toSrgb(PilImage image, const std::optional<std::vector<uint8_t>> &icc);

// Image.convert('RGB') from L, RGB or CMYK.
PilImage convertToRgb(const PilImage &image);

}  // namespace fpk::img
