// The RAW half of cullGrade/imaging/open_image.py: a RAW's embedded preview through
// LibRaw (as rawpy's extract_thumb gives it), or by scanning the file for a JPEG.
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "pil_image.h"

namespace fpk::img {

bool isRawPath(const std::string &path);
bool isJpegPath(const std::string &path);
bool isImagePath(const std::string &path);
std::string lowerSuffix(const std::string &path);

struct LibrawPreview {
    std::optional<std::vector<uint8_t>> jpeg;  // ThumbFormat.JPEG
    std::optional<PilImage> bitmap;             // ThumbFormat.BITMAP
};

// _libraw_preview
LibrawPreview librawPreview(const std::string &path);
// extract_embedded_jpeg
std::optional<std::vector<uint8_t>> extractEmbeddedJpeg(const std::string &path);
// embedded_preview: LibRaw first, then the scan.
std::optional<std::vector<uint8_t>> embeddedPreview(const std::string &path);
// _sensor_edge
int sensorEdge(const std::string &path);

}  // namespace fpk::img
