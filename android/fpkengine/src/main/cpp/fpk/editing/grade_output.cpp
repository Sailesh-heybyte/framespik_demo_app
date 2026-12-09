#include "grade_output.h"

#include <cmath>
#include <cstdint>
#include <stdexcept>

namespace fpk::edit {

namespace {

float rintSame(float value) { return std::rintf(value); }

double rintSame(double value) { return std::rint(value); }

// np.nan_to_num(..., nan=0.0, posinf=1.0, neginf=0.0), then * 255 in the same
// dtype (NumPy 2 keeps a Python float at the array dtype), np.rint (half even),
// np.clip(..., 0, 255), .astype(uint8) which truncates toward zero.
// Finite values are not clipped to 0..1. nan_to_num only replaces non-finites.
template <typename T>
std::uint8_t quantizeOne(T value) {
    if (std::isnan(value)) value = T(0);
    else if (std::isinf(value)) value = value > T(0) ? T(1) : T(0);

    const T scaled = value * T(255);
    const T rounded = rintSame(scaled);

    T clipped = rounded;
    if (clipped < T(0)) clipped = T(0);
    else if (clipped > T(255)) clipped = T(255);

    // np.clip leaves a NaN alone. .astype(uint8) of a NaN is 0 (NumPy 2.4).
    // After nan_to_num the product is finite or overflows to inf, and inf is
    // clipped above, so this is the astype fallback, not a second conversion.
    if (std::isnan(clipped)) return 0;
    return static_cast<std::uint8_t>(clipped);
}

template <typename T>
void quantizeMat(const cv::Mat &rgb, cv::Mat &out) {
    for (int y = 0; y < rgb.rows; ++y) {
        const T *in = rgb.ptr<T>(y);
        std::uint8_t *dst = out.ptr<std::uint8_t>(y);
        const int count = rgb.cols * 3;
        for (int i = 0; i < count; ++i) dst[i] = quantizeOne(in[i]);
    }
}

}  // namespace

cv::Mat gradeOutput(const cv::Mat &rgb) {
    if (rgb.dims != 2)
        throw std::runtime_error("NOT-PORTED: grade output expects a 2D HxWx3 image");
    if (rgb.channels() != 3)
        throw std::runtime_error("NOT-PORTED: grade output expects 3 RGB channels, as Image.fromarray(..., 'RGB')");
    if (rgb.depth() != CV_32F && rgb.depth() != CV_64F) {
        throw std::runtime_error(
            "NOT-PORTED: grade output expects float32 or float64. The /255 convert at grade.py:123 "
            "and grade.py:1020 is the entry of apply_grade, not this tail");
    }

    cv::Mat out(rgb.rows, rgb.cols, CV_8UC3);
    if (rgb.depth() == CV_32F) quantizeMat<float>(rgb, out);
    else quantizeMat<double>(rgb, out);
    return out;
}

}  // namespace fpk::edit
