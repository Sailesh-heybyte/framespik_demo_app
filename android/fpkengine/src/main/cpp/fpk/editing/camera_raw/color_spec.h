// DNG camera RGB to linear ProPhoto. color_spec.py is the specification.
#pragma once

#include <optional>
#include <utility>

#include "../pending/dcp_api.h"

namespace fpk::edit {

// Length-3 float64, the dtype of xy_to_xyz and neutral_for_xy.
struct Vec3d {
    double v[3]{};
};

// color_spec.D50_XY
inline constexpr std::pair<double, double> D50_XY{0.34567, 0.35850};

// Module constants. xyzToProphoto is the cofactor inverse of prophotoToXyz, cached once.
Mat3d prophotoToXyz();
Mat3d xyzToProphoto();
Mat3d bradfordMatrix();

// _illuminant(code). Unknown codes are 5000.
double illuminant(int code);

Vec3d xyToXyz(std::pair<double, double> xy);
std::pair<double, double> xyzToXy(const Vec3d &xyz);
Mat3d bradford(std::pair<double, double> sourceXy, std::pair<double, double> targetXy);

// _blend. nullopt is None. A missing side is returned unchanged.
std::optional<Mat3d> blend(const std::optional<Mat3d> &first, const std::optional<Mat3d> &second, double weight);

double blendWeight(const CameraProfile &profile, std::pair<double, double> xy);
std::optional<LookTable> blendMap(const CameraProfile &profile, double weight);
std::optional<Mat3d> colorMatrix(const CameraProfile &profile, std::pair<double, double> xy);
Vec3d neutralForXy(const CameraProfile &profile, std::pair<double, double> xy);
std::pair<double, double> xyForNeutral(const CameraProfile &profile, const Vec3d &neutral);
std::pair<double, double> temperatureForNeutral(const CameraProfile &profile, const Vec3d &neutral);

// camera_to_prophoto is float32, one cast of the float64 product. neutral is float64.
struct ColorTransform {
    Mat3 cameraToProphoto{};
    std::optional<LookTable> hueSatMap;
    double weight = 0;
    Vec3d neutral{};
    double temperature = 0;
    double tint = 0;
};

ColorTransform colorTransform(const CameraProfile &profile, double temperature, double tint);

}  // namespace fpk::edit
