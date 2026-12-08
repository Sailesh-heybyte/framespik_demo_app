#include "embed.h"

#include <cmath>
#include <cstring>

#include <opencv2/imgproc.hpp>

namespace fpk::img {

namespace {

constexpr float IMAGENET_MEAN[3] = {0.485f, 0.456f, 0.406f};
constexpr float IMAGENET_STD[3] = {0.229f, 0.224f, 0.225f};

// numpy's float32 pairwise sum (accumulates in float32).
float pairwiseF32(const float *a, size_t n) {
    if (n < 8) {
        float res = -0.0f;
        for (size_t i = 0; i < n; ++i) res += a[i];
        return res;
    }
    if (n <= 128) {
        float r[8];
        for (int j = 0; j < 8; ++j) r[j] = a[j];
        size_t i = 8;
        for (; i < n - (n % 8); i += 8) {
            for (int j = 0; j < 8; ++j) r[j] += a[i + j];
        }
        float res = ((r[0] + r[1]) + (r[2] + r[3])) + ((r[4] + r[5]) + (r[6] + r[7]));
        for (; i < n; ++i) res += a[i];
        return res;
    }
    size_t n2 = n / 2;
    n2 -= n2 % 8;
    return pairwiseF32(a, n2) + pairwiseF32(a + n2, n - n2);
}

// _l2 on one row: matrix / maximum(norm(matrix, axis=1), 1e-8), all float32.
void l2Row(float *row, size_t n) {
    std::vector<float> squares(n);
    for (size_t i = 0; i < n; ++i) squares[i] = row[i] * row[i];
    const float norm = std::sqrt(0.0f + pairwiseF32(squares.data(), n));
    const float denom = std::max(norm, 1e-8f);
    for (size_t i = 0; i < n; ++i) row[i] = row[i] / denom;
}

}  // namespace

std::pair<int, int> embedTargetSize(int width, int height) {
    if (width >= height) return {EMBED_LONG_EDGE, EMBED_SHORT_EDGE};
    return {EMBED_SHORT_EDGE, EMBED_LONG_EDGE};
}

std::vector<float> embedPreprocess(const PilImage &rgb, int &outWidth, int &outHeight) {
    const auto [w, h] = embedTargetSize(rgb.width(), rgb.height());
    outWidth = w;
    outHeight = h;
    const std::vector<uint8_t> packed = rgb.packed();
    cv::Mat src(rgb.height(), rgb.width(), CV_8UC3, const_cast<uint8_t *>(packed.data()));
    cv::Mat resized;
    cv::resize(src, resized, cv::Size(w, h), 0, 0, cv::INTER_AREA);
    std::vector<float> chw(static_cast<size_t>(3) * w * h);
    for (int c = 0; c < 3; ++c) {
        float *plane = chw.data() + static_cast<size_t>(c) * w * h;
        for (int y = 0; y < h; ++y) {
            const uint8_t *row = resized.ptr<uint8_t>(y);
            for (int x = 0; x < w; ++x) {
                const float scaled = static_cast<float>(row[x * 3 + c]) / 255.0f;
                plane[static_cast<size_t>(y) * w + x] = (scaled - IMAGENET_MEAN[c]) / IMAGENET_STD[c];
            }
        }
    }
    return chw;
}

std::vector<float> embedFromHidden(const std::vector<float> &hidden, int batch, int tokens) {
    const int dim = EMBED_DIM;
    std::vector<float> out(static_cast<size_t>(batch) * embedDim());
    for (int b = 0; b < batch; ++b) {
        const float *base = hidden.data() + static_cast<size_t>(b) * tokens * dim;
        float *cls = out.data() + static_cast<size_t>(b) * embedDim();
        float *patches = cls + dim;
        std::memcpy(cls, base, sizeof(float) * dim);
        // hidden[:, 1:, :].mean(axis=1): float32 sums token by token, then a float64 divide
        // by the count (numpy's intp), stored back as float32.
        for (int d = 0; d < dim; ++d) patches[d] = base[dim + d];
        for (int t = 2; t < tokens; ++t) {
            const float *row = base + static_cast<size_t>(t) * dim;
            for (int d = 0; d < dim; ++d) patches[d] += row[d];
        }
        const double count = static_cast<double>(tokens - 1);
        for (int d = 0; d < dim; ++d) patches[d] = static_cast<float>(static_cast<double>(patches[d]) / count);
        l2Row(cls, dim);
        l2Row(patches, dim);
    }
    return out;
}

float embedCosine(const std::vector<float> &left, const std::vector<float> &right) {
    std::vector<float> a(left), b(right);
    l2Row(a.data(), a.size());
    l2Row(b.data(), b.size());
    float dot = 0.0f;
    for (size_t i = 0; i < a.size() && i < b.size(); ++i) dot += a[i] * b[i];
    return dot;
}

}  // namespace fpk::img
