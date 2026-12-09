// imaging.exif_read.as_shot_white is not on exif_read.h yet. Declaration only.
#pragma once

#include <string>
#include <utility>

namespace fpk::img {

// (Temperature, Tint). A raw with an Adobe profile uses camera_raw.as_shot_white;
// otherwise the EXIF light source and tint 0.
std::pair<int, int> asShotWhite(const std::string &path);

}  // namespace fpk::img
