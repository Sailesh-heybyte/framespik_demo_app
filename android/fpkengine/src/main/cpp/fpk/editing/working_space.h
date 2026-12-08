// The space the measured edit stages work in: sRGB, or ProPhoto RGB (gamma 1.8).
#pragma once

#include <string>

#include <opencv2/core.hpp>

namespace fpk::edit {

extern const char *SRGB;
extern const char *PROPHOTO;
constexpr float PROPHOTO_GAMMA = 1.8f;

cv::Mat decodeSpace(const cv::Mat &encoded, const std::string &space);
cv::Mat encodeSpace(const cv::Mat &linear, const std::string &space);
cv::Mat lumaSpace(const cv::Mat &linear, const std::string &space);
cv::Mat fromSrgb(const cv::Mat &rgb, const std::string &space);
cv::Mat toSrgb(const cv::Mat &work, const std::string &space);

}  // namespace fpk::edit
