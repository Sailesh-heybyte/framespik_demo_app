// cullGrade/imaging/decode.py (gray, Laplacian, luma) and hashes.py (content key,
// aHash/dHash, colour signature), with numpy's summation order kept so means and
// variances come out the same.
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "pil_image.h"

namespace fpk::img {

// numpy's add.reduce over float64 values: pairwise sums inside each buffer of 8192
// (when the input is cast), added one buffer after another.
double numpySum(const double *values, size_t count);
double numpySumU8(const uint8_t *values, size_t count);

// arr.mean() and arr.std() for uint8 and float64 arrays.
double numpyMeanU8(const uint8_t *values, size_t count);
double numpyStdU8(const uint8_t *values, size_t count);
double numpyMean(const double *values, size_t count);
double numpyVar(const double *values, size_t count);

struct GrayU8 {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> pixels;
};

// gray_u8: cv2.cvtColor(rgb, COLOR_RGB2GRAY)
GrayU8 grayU8(const PilImage &rgb);
// laplacian_var: cv2.Laplacian(gray, CV_64F).var()
double laplacianVar(const GrayU8 &gray);
// luma_stats: (mean, std)
std::pair<double, double> lumaStats(const GrayU8 &gray);

// hashes.content_key: "<size>:<first 32 hex of sha256(head 1 MB + tail 64 kB)>", "" when unreadable.
std::string contentKey(const std::string &path);
uint64_t ahash64(const GrayU8 &gray);
uint64_t dhash64(const GrayU8 &gray);
int hamming64(uint64_t left, uint64_t right);
bool hashesMatch(uint64_t ahashA, uint64_t dhashA, uint64_t ahashB, uint64_t dhashB);
bool sceneSimilar(uint64_t ahashA, uint64_t dhashA, uint64_t ahashB, uint64_t dhashB, int maxA = 14, int maxD = 16);
// color_signature: 4x4x4 RGB histogram, L2-normalised (float32 values, as cv2 gives them).
std::array<double, 64> colorSignature(const PilImage &rgb);
// color_corr: Pearson correlation of two signatures. numpy's dot runs through BLAS,
// whose summing order is the CPU's, so this matches to about 1e-15, not bit for bit.
double colorCorr(const std::vector<double> &left, const std::vector<double> &right);

// encode_jpeg / preview_jpeg: cv2.imencode('.jpg') of an RGB picture.
std::vector<uint8_t> encodeJpeg(const PilImage &rgb, int quality = 82);
std::vector<uint8_t> previewJpeg(const PilImage &rgb, int maxEdge = 420, int quality = 80);

std::string sha256Hex(const std::vector<uint8_t> &data);

}  // namespace fpk::img
