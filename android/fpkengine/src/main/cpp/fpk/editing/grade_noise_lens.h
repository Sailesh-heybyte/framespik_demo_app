// Noise reduction and lens corrections from grade.py, the steps apply_grade runs
// after the measured or engine develop: _detail (non-measured path), _noise_refine,
// _lens, _lens_manual, and the helpers those call.
//
// A null or empty int list is Python None or []. grade.py `_detail` takes
// (rgb, values, scale). local_ops.detail is a different function: it also takes ratio.
#pragma once

#include <utility>
#include <vector>

#include <opencv2/core.hpp>

namespace fpk::edit {

cv::Mat detail(const cv::Mat &rgb, const std::vector<int> *values, double scale);
cv::Mat lens(const cv::Mat &rgb, const std::vector<int> *flags);
std::pair<double, double> fringeScales(const cv::Mat &rgb);
cv::Mat remapScale(const cv::Mat &rgb, const cv::Mat &xx, const cv::Mat &yy, double cx, double cy, const cv::Mat &dx,
                   const cv::Mat &dy, double redScale, double greenScale, double blueScale);
cv::Mat sample(const cv::Mat &channel, const cv::Mat &mappedX, const cv::Mat &mappedY);
cv::Mat noiseRefine(const cv::Mat &rgb, const cv::Mat &before, const std::vector<int> *shape,
                    const std::vector<int> *detail, double scale);
cv::Mat hueBand(const cv::Mat &hue, double centre, double half);
cv::Mat lensManual(const cv::Mat &rgb, const std::vector<int> *values);

}  // namespace fpk::edit
