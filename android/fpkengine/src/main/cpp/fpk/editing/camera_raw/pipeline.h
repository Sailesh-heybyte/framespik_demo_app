// Raw development. Desktop spec: camera_raw/pipeline.py (v5.0.3).
//
// asShotWhite and develop are declared in pending/pipeline_api.h. edit_source
// calls those names in fpk::edit::camera_raw. The definitions in pipeline.cpp
// replace the weak stand-ins.
#pragma once

#include <optional>
#include <string>

#include <opencv2/core.hpp>

#include "dcp.h"
#include "looks.h"
#include "pending/pipeline_api.h"
#include "raw_decode.h"

namespace fpk::edit::camera_raw {

// pipeline.py:38. bake() is called with this size, not adobe_tables' 41.
inline constexpr int LUT_SIZE = 65;

// forget_cache (pipeline.py:57).
void forgetCache();

// color_stages (pipeline.py:113). hueSatMap nullopt is None.
// prophoto is float32 (..., 3). The result is float32, clipped to 0..1.
cv::Mat colorStages(const cv::Mat &prophoto, const fpk::edit::CameraProfile &profile, const fpk::edit::RawLook &look,
                    const std::optional<fpk::edit::LookTable> &hueSatMap, double baseline);

// render (pipeline.py:151). baseline defaults to 0.
// Returns float32 sRGB, 0..1, the same shape as capture.cameraRgb.
cv::Mat render(const fpk::edit::RawCapture &capture, const fpk::edit::CameraProfile &profile,
               const std::string &lookId, const fpk::edit::RawLook &look, double temperature, double tint,
               double baseline = 0.0);

}  // namespace fpk::edit::camera_raw
