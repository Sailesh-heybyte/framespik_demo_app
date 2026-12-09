#include "local_detail.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string>

#include <opencv2/imgproc.hpp>

namespace fpk::edit {

namespace {

// numpy 2.4.4 arr_interp / binary_search_with_guess for one float64 sample.
// Slopes are not precomputed: that happens only when len(xp) <= len(x), and len(x) is 1.
int linearSearch(const double *arr, int len, double key) {
    int i = 1;
    for (; i < len && key >= arr[i]; ++i) {
    }
    return i - 1;
}

int binarySearchWithGuess(const double *arr, int len, double key, int guess) {
    int imin = 0;
    int imax = len;
    if (key > arr[len - 1]) return len;
    if (key < arr[0]) return -1;
    if (len <= 4) return linearSearch(arr, len, key);
    if (guess > len - 3) guess = len - 3;
    if (guess < 1) guess = 1;
    constexpr int likely = 8;
    if (key < arr[guess]) {
        if (key < arr[guess - 1]) {
            imax = guess - 1;
            if (guess > likely && key >= arr[guess - likely]) imin = guess - likely;
        } else {
            return guess - 1;
        }
    } else if (key < arr[guess + 1]) {
        return guess;
    } else if (key < arr[guess + 2]) {
        return guess + 1;
    } else {
        imin = guess + 2;
        if (guess < len - likely - 1 && key < arr[guess + likely]) imax = guess + likely;
    }
    while (imin < imax) {
        const int imid = imin + ((imax - imin) >> 1);
        if (key >= arr[imid]) imin = imid + 1;
        else imax = imid;
    }
    return imin - 1;
}

double numpyInterp(double x, const std::vector<double> &xp, const std::vector<double> &fp) {
    const int n = static_cast<int>(xp.size());
    if (n <= 0) throw std::invalid_argument("array of sample points is empty");
    if (static_cast<int>(fp.size()) != n) throw std::invalid_argument("fp and xp are not of the same length.");
    if (std::isnan(x)) return x;
    if (n == 1) {
        // left and right default to fp[0], so every non-NaN sample is fp[0].
        return fp[0];
    }
    const int j = binarySearchWithGuess(xp.data(), n, x, 0);
    if (j == -1) return fp[0];
    if (j == n) return fp[n - 1];
    if (j == n - 1) return fp[j];
    if (xp[j] == x) return fp[j];
    // slope*(x - xp[j]) + fp[j]. -ffp-contract=off on fpk_core, so this is not an fma.
    const double slope = (fp[j + 1] - fp[j]) / (xp[j + 1] - xp[j]);
    double result = slope * (x - xp[j]) + fp[j];
    if (std::isnan(result)) {
        result = slope * (x - xp[j + 1]) + fp[j + 1];
        if (std::isnan(result) && fp[j] == fp[j + 1]) result = fp[j];
    }
    return result;
}

const std::vector<double> &listOrThrow(const Tune &tune, const char *key) {
    const auto it = tune.find(key);
    if (it == tune.end() || !it->second.isList) throw std::out_of_range(key);
    return it->second.list;
}

// np.asarray(rgb, dtype=np.float32): same array when the depth is already float32.
cv::Mat asFloat32(const cv::Mat &rgb) {
    if (rgb.depth() == CV_32F) return rgb;
    cv::Mat out;
    rgb.convertTo(out, CV_32F);
    return out;
}

}  // namespace

cv::Mat detail(const cv::Mat &rgb, const std::vector<int> *values, double scale, double ratio) {
    // local_ops.py:539. 0.0 and -0.0 are the only falsy floats. NaN is truthy.
    if (values == nullptr || values->empty() || scale == 0.0) return rgb;
    if (values->size() != 6) {
        if (values->size() < 6) {
            throw std::invalid_argument("not enough values to unpack (expected 6, got " + std::to_string(values->size()) +
                                        ")");
        }
        throw std::invalid_argument("too many values to unpack (expected 6)");
    }
    const int amount = (*values)[0];
    const int radius10 = (*values)[1];
    const int detailAmount = (*values)[2];
    const int masking = (*values)[3];
    const int noiseLuma = (*values)[4];
    const int noiseColor = (*values)[5];
    // local_ops.py:541. int * Python float is float64, then denoise's parameter.
    const cv::Mat src = asFloat32(rgb);
    const double lumaAmount = static_cast<double>(noiseLuma) * scale;
    const double colorAmount = static_cast<double>(noiseColor) * scale;
    // denoise (local_ops.py:516) is declared float in local_ops.h. One cast at that boundary.
    cv::Mat out = denoise(src, static_cast<float>(lumaAmount), static_cast<float>(colorAmount), static_cast<float>(ratio));
    // local_ops.py:542. radius10 / 10.0, then max(0.5, min(3.0, ...)), all float64.
    const double radius = std::max(0.5, std::min(3.0, static_cast<double>(radius10) / 10.0));
    const double sharpAmount = static_cast<double>(amount) * scale;
    return sharpen(out, static_cast<float>(sharpAmount), static_cast<float>(radius), static_cast<float>(detailAmount),
                   static_cast<float>(masking), static_cast<float>(ratio));
}

double grainSoftenSigma(double size, double ratio, const Tune *params) {
    // local_ops.py:593. float(np.interp(...)) is a no-op on the float64 bits, then * ratio.
    const Tune &p = params != nullptr ? *params : tuning().at("grain");
    const std::vector<double> &points = listOrThrow(p, "soften_points");
    const std::vector<double> &sigmas = listOrThrow(p, "soften_sigma");
    return numpyInterp(size, points, sigmas) * ratio;
}

cv::Mat grainSoften(const cv::Mat &rgb, double amount, double size, double ratio, const Tune *params) {
    // local_ops.py:590-594.
    if (amount <= 0.0) return rgb;
    const double sigma = grainSoftenSigma(size, ratio, params);
    if (!(sigma > 0.05)) return rgb;
    cv::Mat out;
    cv::GaussianBlur(rgb, out, cv::Size(0, 0), sigma, 0.0, cv::BORDER_DEFAULT);
    return out;
}

}  // namespace fpk::edit
