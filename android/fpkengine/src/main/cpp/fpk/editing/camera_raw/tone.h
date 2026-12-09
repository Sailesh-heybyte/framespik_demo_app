// Exposure and the base tone curve. Desktop spec: camera_raw/tone.py (v5.0.3).
#pragma once

#include <filesystem>
#include <string>

#include <opencv2/core.hpp>

namespace fpk::edit {

// tone.py TABLE_SIZE. curves.h already owns the name TABLE_SIZE (2048).
inline constexpr int toneTableSize = 4096;
inline constexpr int curveStoreVersion = 1;

// exposure_gain. stops 0 and -0 return the same array (any dtype).
cv::Mat exposureGain(const cv::Mat &rgb, double stops);

// APPROXIMATE_BASE_CURVE. Cached float32 (4096, 2), one channel, two columns.
cv::Mat approximateBaseCurve();

std::filesystem::path curveStorePath();

// json.dumps of the object save_base_curve writes (tone.py:61), indent=None.
std::string saveBaseCurveJson(const cv::Mat &points, const std::string &note = "");

std::filesystem::path saveBaseCurve(const cv::Mat &points, const std::string &note = "");
void forgetBaseCurve();

// The measured curve (float64, N x 2) or the approximation (float32, 4096 x 2).
cv::Mat baseCurve();

// curve_table. Float32 column of toneTableSize samples.
cv::Mat curveTable(const cv::Mat &points);

// apply_rgb_tone. Last axis is 3. Result is always float32, same shape.
cv::Mat applyRgbTone(const cv::Mat &rgb, const cv::Mat &table);

// base_tone. profileCurve nullptr is None.
cv::Mat baseTone(const cv::Mat &rgb, const cv::Mat *profileCurve);

// point_curve. table is the sampled curve, not the (N, 2) knots.
cv::Mat pointCurve(const cv::Mat &rgb, const cv::Mat &table);

}  // namespace fpk::edit
