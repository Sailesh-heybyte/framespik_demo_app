// lc_render.py lines 1–200. Display-referred helpers up through the tone LUT.
// Later lines of that module are other units. They call these names.
#pragma once

#include <array>
#include <tuple>
#include <utility>

#include <opencv2/core.hpp>

namespace fpk::edit {

// Python floats, except the arrays marked float32 / float64.
constexpr double GREY = 0.18;
constexpr double LUT_MIN_EV = -14.0;
constexpr double LUT_MAX_EV = 10.0;
constexpr int LUT_N = 4096;
// np.pi is a Python float in NumPy 2.4, not a float64 scalar. TAU is 2.0 * that float.
constexpr double PI = 0x1.921fb54442d18p+1;
constexpr double TAU = 2.0 * PI;
constexpr double CALIB_HUE = 0.5;
constexpr double CALIB_SAT = 0.6;
constexpr double BASE_EPS = 0.35;
constexpr double CLARITY_EPS = 0.8;

inline constexpr const char *MIXER[8] = {
    "red", "orange", "yellow", "green", "aqua", "blue", "purple", "magenta"};
inline constexpr double MIXER_HUES_DEG[8] = {0.0, 30.0, 60.0, 120.0, 180.0, 225.0, 270.0, 315.0};

// LUMA_* are float32. The 3x3 accessors are row-major, one channel.
// srgbXyz / recXyz / xyzToLms / lmsToLab are float64. The rest of the matrices are float32.
// bandHues is float32. skinHue is the Python float returned by oklchHue(25).
const std::array<float, 3> &luma2020();
const std::array<float, 3> &lumaSrgb();
const cv::Mat &srgbXyz();
const cv::Mat &recXyz();
const cv::Mat &xyzToLms();
const cv::Mat &lmsToLab();
const cv::Mat &srgbToRec();
const cv::Mat &recToSrgb();
const cv::Mat &toLms();
const cv::Mat &fromLms();
const cv::Mat &toLab();
const cv::Mat &fromLab();
const std::array<float, 8> &bandHues();
double skinHue();

// xyXyz: 1x3 CV_64F. rgbToXyz: 3x3 CV_64F. primaries are (x, y) in R, G, B order.
cv::Mat xyXyz(double x, double y);
cv::Mat rgbToXyz(const std::array<std::pair<double, double>, 3> &primaries, std::pair<double, double> white);

// mul always returns float32, same layout as rgb. matrix is 3x3, one channel, float32 or float64.
// rgb is HxWx3, or Nx3 with one channel (one pixel per row).
cv::Mat mul(const cv::Mat &matrix, const cv::Mat &rgb);

// Both sRGB helpers always return float32. Decode clips to [0, 1]. Encode clips the bottom at 0.
cv::Mat srgbToLinear(const cv::Mat &encoded);
cv::Mat linearToSrgb(const cv::Mat &linear);

// smooth keeps the input dtype. blur returns the same Mat header when sigma <= 0.4.
// guided keeps the plane dtype. sigma is a Python float; eps is a Python float.
cv::Mat smooth(double edge0, double edge1, const cv::Mat &value);
cv::Mat blur(const cv::Mat &plane, double sigma);
cv::Mat guided(const cv::Mat &plane, double sigma, double eps);

// oklab helpers accept HxWx3 or Nx3 and return float32 in that layout.
cv::Mat oklabFrom2020(const cv::Mat &rgb);
cv::Mat oklabTo2020(const cv::Mat &lab);
// Light, chroma, hue. Same dtype as lab. One channel, one value per pixel.
std::tuple<cv::Mat, cv::Mat, cv::Mat> labToLch(const cv::Mat &lab);
cv::Mat lchToLab(const cv::Mat &light, const cv::Mat &chroma, const cv::Mat &hue);

// hsvToRgb: 1x3 CV_32F. oklchHue: Python float (the float32 hue widened).
cv::Mat hsvToRgb(double hueDeg);
double oklchHue(double hueDeg);

// wrap keeps dtype. bandWeights is always float32, 8 channels, hue's rows and cols.
cv::Mat wrap(const cv::Mat &angle);
cv::Mat bandWeights(const cv::Mat &hue);

// 1 x LUT_N CV_32F. The loop itself is Python float math; the store is one float32 cast.
cv::Mat displayToneLut(double contrast, double whites, double blacks);

}  // namespace fpk::edit
