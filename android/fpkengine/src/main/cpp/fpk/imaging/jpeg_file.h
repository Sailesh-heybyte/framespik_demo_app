// JPEG reading the way Pillow's JpegImagePlugin does it: the same markers kept,
// the same libjpeg-turbo settings, the same draft scale.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "pil_image.h"

namespace fpk::img {

struct JpegInfo {
    int width = 0;
    int height = 0;
    int components = 0;          // 1 → L, 3 → RGB, 4 → CMYK
    std::vector<uint8_t> exif;   // info["exif"]: APP1 "Exif\0\0" segments, joined as Pillow joins them
    std::vector<uint8_t> xmp;    // info["xmp"]
    std::optional<std::vector<uint8_t>> icc;  // info["icc_profile"]
};

// The markers before the scan. Throws when the bytes are not a JPEG Pillow would open.
JpegInfo readJpegInfo(const uint8_t *data, size_t size);

// JpegImageFile.draft(mode, (w, h)): 8, 4, 2 or 1.
int draftScale(const JpegInfo &info, int requestWidth, int requestHeight);

// Image.open(...).load(): mode L, RGB or CMYK, decoded at 1/scale.
PilImage decodeJpeg(const uint8_t *data, size_t size, const JpegInfo &info, int scale = 1);

// Image.save(buffer, 'JPEG', quality=q) for an RGB or L picture: libjpeg-turbo defaults,
// baseline quality tables, 4:2:0, a default JFIF header, no other markers.
std::vector<uint8_t> encodeJpegLikePillow(const PilImage &image, int quality);

// Quick validity probe used to pick a RAW's embedded preview (PIL's verify()).
bool jpegLooksValid(const uint8_t *data, size_t size);

std::vector<uint8_t> readFile(const std::string &path);

}  // namespace fpk::img
