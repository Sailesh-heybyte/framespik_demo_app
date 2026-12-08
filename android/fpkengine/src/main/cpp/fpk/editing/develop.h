// Stage 4.5. A viewable develop: LibRaw half-size, the camera's As Shot white balance,
// sRGB. This is the sensor path open_image uses when a RAW has no embedded preview.
// It is not the desktop's DCP / ColorMatrix pipeline (editing/camera_raw).
#pragma once

#include <optional>
#include <string>

#include "pil_image.h"

namespace fpk::edit {

// applyCameraFlip: LibRaw turns the image upright. open_image passes false and applies
// the TIFF orientation itself, so a preview-less RAW is not rotated twice.
fpk::img::PilImage halfDevelopRgb(const std::string &path, std::optional<int> maxEdge, bool applyCameraFlip);

// Writes a JPEG (long side 2048) and returns the edit settings as JSON.
// RAW: sensor develop with As Shot white balance, then a light exposure correction.
// JPEG: the same exposure correction; white balance stays the camera's.
std::string developPhoto(const std::string &path, const std::string &outPath);

}  // namespace fpk::edit
