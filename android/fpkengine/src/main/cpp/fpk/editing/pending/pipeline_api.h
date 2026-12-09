// camera_raw.pipeline.as_shot_white (pipeline.py:90) and develop (pipeline.py:170).
// No camera_raw header exports them yet. The weak definitions in pipeline_api.cpp throw
// NOT-PORTED. A strong definition in camera_raw/pipeline.cpp, same names and arguments, replaces them.
#pragma once

#include <optional>
#include <string>
#include <utility>

#include "pil_image.h"

namespace fpk::edit::camera_raw {

// pipeline.py:41 Development. edit_source reads `image` only.
struct Development {
    fpk::img::PilImage image;
    std::string cameraProfile;
    double asShotTemperature = 0;
    double asShotTint = 0;
    double temperature = 0;
    double tint = 0;
};

// None when the camera has no Adobe profile. Python returns None; do not throw for that.
std::optional<std::pair<double, double>> asShotWhite(const std::string &path);

// develop(path, look='color', max_edge=None, temperature=None, tint=None).
// Keyword order after path. None temperature or tint means As Shot, inside develop.
// None when the look or the profile is missing; the caller then uses the embedded preview.
std::optional<Development> develop(const std::string &path, const std::string &look = "color",
                                   std::optional<int> maxEdge = std::nullopt,
                                   std::optional<double> temperature = std::nullopt,
                                   std::optional<double> tint = std::nullopt);

}  // namespace fpk::edit::camera_raw
