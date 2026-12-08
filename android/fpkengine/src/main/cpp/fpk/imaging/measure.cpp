#include "measure.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <cstdio>
#include <fstream>

#include <opencv2/core.hpp>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

namespace fpk::img {

namespace {

constexpr size_t PW_BLOCKSIZE = 128;
// np.getbufsize(): a cast reduction (uint8 → float64) sums buffer by buffer.
constexpr size_t NUMPY_BUFSIZE = 8192;

// @TYPE@_pairwise_sum in numpy/_core/src/umath/loops_utils.h.src
template <typename T>
double pairwise(const T *a, size_t n) {
    if (n < 8) {
        double res = -0.0;
        for (size_t i = 0; i < n; ++i) res += static_cast<double>(a[i]);
        return res;
    }
    if (n <= PW_BLOCKSIZE) {
        double r[8];
        for (int j = 0; j < 8; ++j) r[j] = static_cast<double>(a[j]);
        size_t i = 8;
        for (; i < n - (n % 8); i += 8) {
            for (int j = 0; j < 8; ++j) r[j] += static_cast<double>(a[i + j]);
        }
        double res = ((r[0] + r[1]) + (r[2] + r[3])) + ((r[4] + r[5]) + (r[6] + r[7]));
        for (; i < n; ++i) res += static_cast<double>(a[i]);
        return res;
    }
    size_t n2 = n / 2;
    n2 -= n2 % 8;
    return pairwise(a, n2) + pairwise(a + n2, n - n2);
}

GrayU8 fromMat(const cv::Mat &mat) {
    GrayU8 out;
    out.width = mat.cols;
    out.height = mat.rows;
    out.pixels.resize(static_cast<size_t>(mat.cols) * mat.rows);
    for (int y = 0; y < mat.rows; ++y) {
        std::memcpy(out.pixels.data() + static_cast<size_t>(y) * mat.cols, mat.ptr<uint8_t>(y), static_cast<size_t>(mat.cols));
    }
    return out;
}

cv::Mat rgbMat(const PilImage &rgb) {
    std::vector<uint8_t> packed = rgb.packed();
    cv::Mat mat(rgb.height(), rgb.width(), CV_8UC3);
    std::memcpy(mat.data, packed.data(), packed.size());
    return mat;
}

uint64_t packBits(const cv::Mat &bits) {
    uint64_t value = 0;
    for (int y = 0; y < bits.rows; ++y) {
        for (int x = 0; x < bits.cols; ++x) {
            value = (value << 1) | (bits.at<uint8_t>(y, x) ? 1u : 0u);
        }
    }
    return value;
}

cv::Mat resizeGray(const GrayU8 &gray, int width, int height) {
    cv::Mat src(gray.height, gray.width, CV_8UC1, const_cast<uint8_t *>(gray.pixels.data()));
    cv::Mat out;
    cv::resize(src, out, cv::Size(width, height), 0, 0, cv::INTER_AREA);
    return out;
}

// ---- SHA-256 (FIPS 180-4) ----
struct Sha256 {
    uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    uint8_t block[64];
    size_t blockLen = 0;
    uint64_t total = 0;

    static uint32_t rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

    void compress(const uint8_t *p) {
        static const uint32_t k[64] = {
            0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
            0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
            0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
            0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
            0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
            0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
            0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
            0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
        };
        uint32_t w[64];
        for (int i = 0; i < 16; ++i) {
            w[i] = (uint32_t(p[i * 4]) << 24) | (uint32_t(p[i * 4 + 1]) << 16) | (uint32_t(p[i * 4 + 2]) << 8) | p[i * 4 + 3];
        }
        for (int i = 16; i < 64; ++i) {
            const uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 64; ++i) {
            const uint32_t s1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            const uint32_t ch = (e & f) ^ (~e & g);
            const uint32_t t1 = hh + s1 + ch + k[i] + w[i];
            const uint32_t s0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            const uint32_t t2 = s0 + maj;
            hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }

    void update(const uint8_t *data, size_t size) {
        total += size;
        while (size > 0) {
            const size_t take = std::min(size, sizeof(block) - blockLen);
            std::memcpy(block + blockLen, data, take);
            blockLen += take;
            data += take;
            size -= take;
            if (blockLen == 64) {
                compress(block);
                blockLen = 0;
            }
        }
    }

    std::string hexdigest() {
        const uint64_t bits = total * 8;
        const uint8_t one = 0x80;
        const uint8_t zero = 0;
        update(&one, 1);
        while (blockLen != 56) update(&zero, 1);
        uint8_t length[8];
        for (int i = 0; i < 8; ++i) length[i] = static_cast<uint8_t>(bits >> (56 - 8 * i));
        update(length, 8);
        char out[65];
        for (int i = 0; i < 8; ++i) std::snprintf(out + i * 8, 9, "%08x", h[i]);
        return std::string(out, 64);
    }
};

}  // namespace

double numpySum(const double *values, size_t count) {
    // A contiguous float64 reduction needs no buffer: one pairwise sum over everything.
    return 0.0 + pairwise(values, count);
}

double numpySumU8(const uint8_t *values, size_t count) {
    double acc = 0.0;
    for (size_t start = 0; start < count; start += NUMPY_BUFSIZE) {
        acc += pairwise(values + start, std::min(NUMPY_BUFSIZE, count - start));
    }
    return acc;
}

double numpyMeanU8(const uint8_t *values, size_t count) { return numpySumU8(values, count) / static_cast<double>(count); }

double numpyStdU8(const uint8_t *values, size_t count) {
    const double mean = numpyMeanU8(values, count);
    std::vector<double> sq(count);
    for (size_t i = 0; i < count; ++i) {
        const double d = static_cast<double>(values[i]) - mean;
        sq[i] = d * d;
    }
    return std::sqrt(numpySum(sq.data(), count) / static_cast<double>(count));
}

double numpyMean(const double *values, size_t count) { return numpySum(values, count) / static_cast<double>(count); }

double numpyVar(const double *values, size_t count) {
    const double mean = numpyMean(values, count);
    std::vector<double> sq(count);
    for (size_t i = 0; i < count; ++i) {
        const double d = values[i] - mean;
        sq[i] = d * d;
    }
    return numpySum(sq.data(), count) / static_cast<double>(count);
}

GrayU8 grayU8(const PilImage &rgb) {
    cv::Mat gray;
    cv::cvtColor(rgbMat(rgb), gray, cv::COLOR_RGB2GRAY);
    return fromMat(gray);
}

double laplacianVar(const GrayU8 &gray) {
    cv::Mat src(gray.height, gray.width, CV_8UC1, const_cast<uint8_t *>(gray.pixels.data()));
    cv::Mat lap;
    cv::Laplacian(src, lap, CV_64F);
    if (!lap.isContinuous()) lap = lap.clone();
    return numpyVar(lap.ptr<double>(), lap.total());
}

std::pair<double, double> lumaStats(const GrayU8 &gray) {
    return {numpyMeanU8(gray.pixels.data(), gray.pixels.size()), numpyStdU8(gray.pixels.data(), gray.pixels.size())};
}

std::string sha256Hex(const std::vector<uint8_t> &data) {
    Sha256 sha;
    sha.update(data.data(), data.size());
    return sha.hexdigest();
}

std::string contentKey(const std::string &path) {
    constexpr size_t HEAD = 1u << 20;
    constexpr size_t TAIL = 1u << 16;
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) return "";
    const size_t size = static_cast<size_t>(file.tellg());
    file.seekg(0);
    std::vector<uint8_t> head(std::min(HEAD, size));
    file.read(reinterpret_cast<char *>(head.data()), static_cast<std::streamsize>(head.size()));
    Sha256 sha;
    sha.update(head.data(), head.size());
    if (size > HEAD) {
        const size_t at = std::max(HEAD, size - TAIL);
        std::vector<uint8_t> tail(size - at);
        file.seekg(static_cast<std::streamoff>(at));
        file.read(reinterpret_cast<char *>(tail.data()), static_cast<std::streamsize>(tail.size()));
        sha.update(tail.data(), tail.size());
    }
    if (!file) return "";
    return std::to_string(size) + ":" + sha.hexdigest().substr(0, 32);
}

uint64_t ahash64(const GrayU8 &gray) {
    cv::Mat small = resizeGray(gray, 8, 8);
    const double mean = numpyMeanU8(small.ptr<uint8_t>(), small.total());
    cv::Mat bits(8, 8, CV_8UC1);
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 8; ++x) bits.at<uint8_t>(y, x) = static_cast<double>(small.at<uint8_t>(y, x)) >= mean;
    return packBits(bits);
}

uint64_t dhash64(const GrayU8 &gray) {
    cv::Mat small = resizeGray(gray, 9, 8);
    cv::Mat bits(8, 8, CV_8UC1);
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 8; ++x) bits.at<uint8_t>(y, x) = small.at<uint8_t>(y, x + 1) >= small.at<uint8_t>(y, x);
    return packBits(bits);
}

int hamming64(uint64_t left, uint64_t right) { return __builtin_popcountll(left ^ right); }

bool hashesMatch(uint64_t ahashA, uint64_t dhashA, uint64_t ahashB, uint64_t dhashB) {
    return hamming64(ahashA, ahashB) <= 5 && hamming64(dhashA, dhashB) <= 5;
}

bool sceneSimilar(uint64_t ahashA, uint64_t dhashA, uint64_t ahashB, uint64_t dhashB, int maxA, int maxD) {
    return hamming64(ahashA, ahashB) <= maxA && hamming64(dhashA, dhashB) <= maxD;
}

std::array<double, 64> colorSignature(const PilImage &rgb) {
    cv::Mat mat = rgbMat(rgb);
    const int channels[] = {0, 1, 2};
    const int bins[] = {4, 4, 4};
    const float range[] = {0, 256};
    const float *ranges[] = {range, range, range};
    cv::Mat hist;
    cv::calcHist(&mat, 1, channels, cv::Mat(), hist, 3, bins, ranges);
    cv::normalize(hist, hist);
    std::array<double, 64> out{};
    const float *values = hist.ptr<float>();
    for (int i = 0; i < 64; ++i) out[i] = static_cast<double>(values[i]);
    return out;
}

double colorCorr(const std::vector<double> &left, const std::vector<double> &right) {
    if (left.empty() || right.empty() || left.size() != right.size()) return 0.0;
    const size_t n = left.size();
    const double meanA = numpyMean(left.data(), n);
    const double meanB = numpyMean(right.data(), n);
    std::vector<double> a(n), b(n);
    for (size_t i = 0; i < n; ++i) {
        a[i] = left[i] - meanA;
        b[i] = right[i] - meanB;
    }
    double aa = 0.0, bb = 0.0, ab = 0.0;
    for (size_t i = 0; i < n; ++i) {
        aa += a[i] * a[i];
        bb += b[i] * b[i];
        ab += a[i] * b[i];
    }
    const double denom = std::sqrt(aa) * std::sqrt(bb);
    if (denom < 1e-9) return 0.0;
    return ab / denom;
}

std::vector<uint8_t> encodeJpeg(const PilImage &rgb, int quality) {
    cv::Mat bgr;
    cv::cvtColor(rgbMat(rgb), bgr, cv::COLOR_RGB2BGR);
    std::vector<uint8_t> buf;
    if (!cv::imencode(".jpg", bgr, buf, {cv::IMWRITE_JPEG_QUALITY, quality})) {
        throw std::runtime_error("jpeg encode failed");
    }
    return buf;
}

std::vector<uint8_t> previewJpeg(const PilImage &rgb, int maxEdge, int quality) {
    const int h = rgb.height();
    const int w = rgb.width();
    const int edge = std::max(h, w);
    if (edge <= maxEdge) return encodeJpeg(rgb, quality);
    const double scale = maxEdge / static_cast<double>(edge);
    cv::Mat small;
    cv::resize(rgbMat(rgb), small, cv::Size(std::max(1, static_cast<int>(w * scale)), std::max(1, static_cast<int>(h * scale))),
               0, 0, cv::INTER_AREA);
    cv::Mat bgr;
    cv::cvtColor(small, bgr, cv::COLOR_RGB2BGR);
    std::vector<uint8_t> buf;
    if (!cv::imencode(".jpg", bgr, buf, {cv::IMWRITE_JPEG_QUALITY, quality})) {
        throw std::runtime_error("jpeg encode failed");
    }
    return buf;
}

}  // namespace fpk::img
