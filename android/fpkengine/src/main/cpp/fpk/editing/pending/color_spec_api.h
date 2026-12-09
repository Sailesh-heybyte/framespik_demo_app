// color_spec.temperature_for_neutral and color_transform.
// The definitions are in camera_raw/color_spec.cpp, which includes color_spec.h and
// therefore pending/dcp_api.h (Mat3d). These declarations take dcp.h's CameraProfile
// (Matrix9) so measure.cpp can name the functions. dcp_api.h asserts the two
// optional-matrix layouts match. Do not include this header and color_spec.h
// in one translation unit: both define Vec3d and ColorTransform.
#pragma once

#include <optional>
#include <utility>

#include "../adobe_tables.h"
#include "../camera_raw/dcp.h"

namespace fpk::edit {

struct Vec3d {
    double v[3]{};
};

struct ColorTransform {
    Mat3 cameraToProphoto{};
    std::optional<LookTable> hueSatMap;
    double weight = 0;
    Vec3d neutral{};
    double temperature = 0;
    double tint = 0;
};

std::pair<double, double> temperatureForNeutral(const CameraProfile &profile, const Vec3d &neutral);
ColorTransform colorTransform(const CameraProfile &profile, double temperature, double tint);

}  // namespace fpk::edit
