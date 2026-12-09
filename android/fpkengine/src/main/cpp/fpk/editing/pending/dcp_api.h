// CameraProfile and Mat3d for color_spec.h.
//
// color_spec.h includes this header. Baseline removed the first copy because
// dcp.h also defines CameraProfile. color_spec.cpp still reads matrices as
// Mat3d::m, so this declaration has to exist for that file to compile.
//
// Field order and types match dcp.h CameraProfile, with Mat3d in place of
// Matrix9 (std::array<double, 9>). Both element types are 9 contiguous
// doubles, trivial, alignof(double). std::optional of two such types has one
// layout, so a profile built by dcp.cpp can be passed to color_spec.cpp.
// Do not include dcp.h here: that defines CameraProfile again.
#pragma once

#include <array>
#include <filesystem>
#include <optional>
#include <string>
#include <type_traits>
#include <vector>

#include "../adobe_tables.h"

namespace fpk::edit {

// No default member initializer: that would make this non-trivial, and
// std::optional would then use a different layout than optional<Matrix9>.
struct Mat3d {
    double m[9];
};

static_assert(std::is_trivial_v<Mat3d>);
static_assert(std::is_standard_layout_v<Mat3d>);
static_assert(sizeof(Mat3d) == 9 * sizeof(double));
static_assert(alignof(Mat3d) == alignof(double));
static_assert(sizeof(std::optional<Mat3d>) == sizeof(std::optional<std::array<double, 9>>));
static_assert(alignof(std::optional<Mat3d>) == alignof(std::optional<std::array<double, 9>>));

// Same members, same order, as dcp.h CameraProfile. Matrices are Mat3d.
struct CameraProfile {
    std::optional<std::filesystem::path> path;
    std::string cameraModel;
    std::string name;
    int illuminant1 = 0;
    int illuminant2 = 0;
    std::optional<Mat3d> colorMatrix1;
    std::optional<Mat3d> colorMatrix2;
    std::optional<Mat3d> forwardMatrix1;
    std::optional<Mat3d> forwardMatrix2;
    std::optional<LookTable> hueSatMap1;
    std::optional<LookTable> hueSatMap2;
    std::optional<LookTable> lookTable;
    std::optional<std::vector<double>> toneCurve;
    double baselineExposureOffset = 0;
    int defaultBlackRender = 0;

    bool dualIlluminant() const { return colorMatrix2.has_value() && illuminant2 > 0; }
};

}  // namespace fpk::edit
