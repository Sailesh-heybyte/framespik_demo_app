// Measure Camera Raw's default base curve. Desktop spec: camera_raw/measure.py (v5.0.3).
#pragma once

#include <string>
#include <utility>
#include <vector>

#include <opencv2/core.hpp>

namespace fpk::edit {

inline constexpr int measureEdge = 1600;
inline constexpr int measureBins = 160;
inline constexpr int measureMinSamples = 40;

// _pre_curve. Linear ProPhoto just before the base curve. CV_32FC3.
cv::Mat preCurve(const std::string &rawPath);

// _lightroom. size is (width, height), Pillow's resize argument.
cv::Mat lightroom(const std::string &exportPath, int width, int height);

// samples. Two CV_32F columns, row-major over the usable mask.
std::pair<cv::Mat, cv::Mat> samples(const std::string &rawPath, const std::string &exportPath);

// fit. Monotone (N, 2) float64.
cv::Mat fit(const cv::Mat &x, const cv::Mat &y);

// _residual. The Python float() of the float32 RMS, in levels of 255.
double residual(const cv::Mat &x, const cv::Mat &y, const cv::Mat &curve);

// main. argv is the argument list parse_args receives, without the program name.
// An odd pair list returns 2. --save stores the curve.
int main(const std::vector<std::string> &argv);

}  // namespace fpk::edit
