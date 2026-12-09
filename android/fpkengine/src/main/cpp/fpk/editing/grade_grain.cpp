#include "grade_grain.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <vector>

#include <opencv2/imgproc.hpp>

#include "pending/np_random_api.h"

namespace fpk::edit {

namespace {

// grade.py:67 GRAIN_EDGE, grade.py:68 GRAIN_SEED.
constexpr int kGrainEdge = 900;
constexpr std::uint64_t kGrainSeed = 7;

// grade.py:530 `_luma`. grade.h does not export it. Float32 stays float32:
// each Python float is cast once, then the adds run left to right.
float luma32(float r, float g, float b) {
    float light = r * static_cast<float>(0.2126);
    light = light + g * static_cast<float>(0.7152);
    light = light + b * static_cast<float>(0.0722);
    return light;
}

double luma64(double r, double g, double b) {
    double light = r * 0.2126;
    light = light + g * 0.7152;
    light = light + b * 0.0722;
    return light;
}

// `rng.standard_normal(shape).astype(np.float32)`: float64 draws, one cast each, C order.
cv::Mat normalPlane(Generator &rng, int rows, int cols) {
    const std::size_t count = static_cast<std::size_t>(rows) * static_cast<std::size_t>(cols);
    std::vector<double> raw(count);
    rng.standardNormal(raw.data(), count);
    cv::Mat plane(rows, cols, CV_32F);
    for (int y = 0; y < rows; ++y) {
        float *dst = plane.ptr<float>(y);
        const std::size_t base = static_cast<std::size_t>(y) * static_cast<std::size_t>(cols);
        for (int x = 0; x < cols; ++x) dst[x] = static_cast<float>(raw[base + static_cast<std::size_t>(x)]);
    }
    return plane;
}

void apply32(const cv::Mat &rgb, const cv::Mat &noise, double amount, cv::Mat &out) {
    // NumPy 2: a Python float times a float32 array stays float32, and the float
    // is cast at each multiply. One product `amount * 0.09` does not match.
    const float amountF = static_cast<float>(amount);
    const float scale = static_cast<float>(0.09);
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3f *in = rgb.ptr<cv::Vec3f>(y);
        const float *n = noise.ptr<float>(y);
        cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < rgb.cols; ++x) {
            const float light = luma32(in[x][0], in[x][1], in[x][2]);
            const float weight = 1.f - std::fabs(light * 2.f - 1.f);
            float add = n[x] * weight;
            add = add * amountF;
            add = add * scale;
            for (int c = 0; c < 3; ++c) {
                float v = in[x][c] + add;
                if (v < 0.f) v = 0.f;
                else if (v > 1.f) v = 1.f;
                o[x][c] = v;
            }
        }
    }
}

void apply64(const cv::Mat &rgb, const cv::Mat &noise, double amount, cv::Mat &out) {
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3d *in = rgb.ptr<cv::Vec3d>(y);
        const float *n = noise.ptr<float>(y);
        cv::Vec3d *o = out.ptr<cv::Vec3d>(y);
        for (int x = 0; x < rgb.cols; ++x) {
            const double light = luma64(in[x][0], in[x][1], in[x][2]);
            const double weight = 1.0 - std::fabs(light * 2.0 - 1.0);
            double add = static_cast<double>(n[x]) * weight;
            add = add * amount;
            add = add * 0.09;
            for (int c = 0; c < 3; ++c) {
                double v = in[x][c] + add;
                if (v < 0.0) v = 0.0;
                else if (v > 1.0) v = 1.0;
                o[x][c] = v;
            }
        }
    }
}

}  // namespace

cv::Mat grain(const cv::Mat &rgb, double amount, std::optional<int> size, std::optional<int> rough) {
    if (amount <= 0.0) return rgb;
    if (rgb.dims != 2 || rgb.channels() != 3 || (rgb.depth() != CV_32F && rgb.depth() != CV_64F))
        throw std::runtime_error("NOT-PORTED: _grain expects HxWx3 float32 or float64");

    const int h = rgb.rows;
    const int w = rgb.cols;
    double edge = kGrainEdge;
    if (size.has_value() && *size != 25)
        edge = std::max(80.0, static_cast<double>(kGrainEdge) * (1.35 - static_cast<double>(*size) / 100.0));
    const int shortSide = std::min(h, w);
    const double step = std::max(1.0, static_cast<double>(shortSide) / edge);
    const int sh = std::max(2, static_cast<int>(static_cast<double>(h) / step));
    const int sw = std::max(2, static_cast<int>(static_cast<double>(w) / step));

    std::unique_ptr<Generator> rng = std::make_unique<Generator>(defaultRng(kGrainSeed));
    cv::Mat noise = normalPlane(*rng, sh, sw);
    if (sh != h || sw != w) {
        cv::Mat resized;
        cv::resize(noise, resized, cv::Size(w, h), 0.0, 0.0, cv::INTER_LINEAR);
        noise = resized;
    }
    if (rough.has_value() && *rough != 50) {
        if (*rough < 50) {
            const double sigma = (static_cast<double>(50 - *rough) / 50.0) * 1.4;
            cv::Mat blurred;
            cv::GaussianBlur(noise, blurred, cv::Size(0, 0), sigma, 0.0, cv::BORDER_DEFAULT);
            noise = blurred;
        } else {
            // `(fine * mix) * 0.65` in float32, then add `noise * (1 - mix)`.
            // `mix * 0.65` as one float64 product does not match.
            const double mix = static_cast<double>(*rough - 50) / 50.0;
            const float keep = static_cast<float>(1.0 - mix);
            const float mixF = static_cast<float>(mix);
            const float fineScale = static_cast<float>(0.65);
            cv::Mat fine = normalPlane(*rng, h, w);
            cv::Mat mixed(h, w, CV_32F);
            for (int y = 0; y < h; ++y) {
                const float *n = noise.ptr<float>(y);
                const float *f = fine.ptr<float>(y);
                float *o = mixed.ptr<float>(y);
                for (int x = 0; x < w; ++x) {
                    float speck = f[x] * mixF;
                    speck = speck * fineScale;
                    const float kept = n[x] * keep;
                    o[x] = kept + speck;
                }
            }
            noise = mixed;
        }
    }
    if (noise.rows != h || noise.cols != w || noise.type() != CV_32F)
        throw std::runtime_error("NOT-PORTED: grain noise is not HxW float32");

    cv::Mat out(rgb.size(), rgb.type());
    if (rgb.depth() == CV_32F) apply32(rgb, noise, amount, out);
    else apply64(rgb, noise, amount, out);
    return out;
}

}  // namespace fpk::edit
