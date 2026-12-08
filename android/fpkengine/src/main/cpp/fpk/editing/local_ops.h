// Neighbourhood-dependent controls. CuPy is not on the phone: only the NumPy/OpenCV branch.
#pragma once

#include <map>
#include <string>
#include <vector>

#include <opencv2/core.hpp>

#include "json_util.h"

namespace fpk::edit {

struct TuneValue {
    double number = 0;
    std::vector<double> list;
    bool isList = false;
};

using Tune = std::map<std::string, TuneValue>;
using Tuning = std::map<std::string, Tune>;

const Tuning &tuning();
void forgetTuning();

cv::Mat guided(const cv::Mat &guide, const cv::Mat &source, int radius, float eps);
cv::Mat dehaze(const cv::Mat &rgb, float amount, const std::string &space);
cv::Mat regions(const cv::Mat &rgb, float highlightAmount, float shadowAmount, const std::string &space);
cv::Mat clarity(const cv::Mat &rgb, float amount, const std::string &space);
cv::Mat texture(const cv::Mat &rgb, float amount, const std::string &space);
cv::Mat vignette(const cv::Mat &rgb, float amount, float midpoint = 0.5f, float roundness = 0.f, float feather = 0.5f,
                 float highlights = 0.f, const cv::Rect *frame = nullptr);
cv::Mat sharpen(const cv::Mat &rgb, float amount, float radius, float detail, float masking, float ratio = 1.f);
cv::Mat denoise(const cv::Mat &rgb, float lumaAmount, float colorAmount, float ratio = 1.f);
cv::Mat detail(const cv::Mat &rgb, const std::vector<int> *values, float scale, float ratio = 1.f);
cv::Mat grainSoften(const cv::Mat &rgb, float amount, float size = 25.f, float ratio = 1.f);
cv::Mat grain(const cv::Mat &rgb, float amount, float size = 25.f, float roughness = 50.f, float ratio = 1.f,
              bool soften = true);

double tuneNumber(const Tune &tune, const std::string &key, double fallback);
const std::vector<double> &tuneList(const Tune &tune, const std::string &key);

}  // namespace fpk::edit
