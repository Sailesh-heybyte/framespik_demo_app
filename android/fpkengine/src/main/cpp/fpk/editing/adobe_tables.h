// Camera Raw colour tables. Desktop spec: adobe_tables.py (v5.0.3).
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <stdexcept>
#include <string>
#include <vector>

#include <opencv2/core.hpp>

namespace fpk::edit {

constexpr int kLookTable = 0;
constexpr int kRgbTable = 1;
constexpr std::size_t kMaxTableBytes = 8u * 1024u * 1024u;
constexpr int kChunk = 262144;
constexpr int kBakeSize = 41;

struct Mat3 {
    float m[9]{};  // row-major, FROM_SRGB / TO_SRGB order
};

// float32 copies of FROM_SRGB / TO_SRGB. Bits are adobe_matrices.inc, from the desktop module.
const Mat3 &fromSrgbMatrix(const std::string &space);
const Mat3 &toSrgbMatrix(const std::string &space);

struct LookTable {
    int hueDivisions = 0;
    int satDivisions = 0;
    int valDivisions = 0;
    // (val, hue, sat, 3) C-order float32. Hue shift in degrees, saturation scale, value scale.
    std::vector<float> deltas;
    bool srgbEncoded = false;
    double minAmount = 0;
    double maxAmount = 2;
};

struct RgbTable {
    int dimensions = 0;
    int divisions = 0;
    // 3D: (n, n, n, 3) indexed [red][green][blue]. 1D: (n, 3). Values 0..1, float32.
    std::vector<float> samples;
    std::string primaries = "prophoto";
    std::string gamma = "linear";
    bool gamutExtend = false;
    double minAmount = 0;
    double maxAmount = 1;
};

struct BakedLut {
    int size = 0;
    // tiles[g, b * size + r], CV_32FC3, height size, width size * size.
    cv::Mat tiles;
};

class TableError : public std::runtime_error {
public:
    explicit TableError(const std::string &what) : std::runtime_error(what) {}
};

// parse_table returns LookTable | RgbTable. C++ carries both, with `look` selecting which is set.
struct ParsedTable {
    bool look = false;
    LookTable lookTable;
    RgbTable rgbTable;
};

std::vector<uint8_t> decodeBlob(const std::string &text, const std::string &key = "");
std::string encodeBlob(const std::vector<uint8_t> &data);
std::string tableKey(const std::vector<uint8_t> &data);
ParsedTable parseTable(const std::vector<uint8_t> &data);

// _encode / _decode. Per element. Unknown gamma is the linear path (clip, keep float32).
cv::Mat encode(const cv::Mat &linear, const std::string &gamma);
cv::Mat decode(const cv::Mat &encoded, const std::string &gamma);
cv::Mat srgbEncode(const cv::Mat &linear);
cv::Mat srgbDecode(const cv::Mat &encoded);
void srgbEncodeInto(const float *linear, float *encoded, std::size_t n);
void srgbDecodeInto(const float *encoded, float *linear, std::size_t n);

// _convert. float32 s = r*m0; s = s+g*m1; s = s+b*m2, one output channel at a time.
cv::Mat convertRgb(const cv::Mat &rgb, const Mat3 &matrix);

// _rgb_to_hsv6 / _hsv6_to_rgb. rgb is n*3 interleaved. hue, sat, value are length n.
void rgbToHsv6(const float *rgb, float *hue, float *sat, float *value, std::size_t n);
void hsv6ToRgb(const float *hue, const float *sat, const float *value, float *rgb, std::size_t n);

// amount is a Python float (double). Look returns the input when amount <= 0, before clipping.
// RGB clips to [min_amount, max_amount] first, then returns the input when that result is <= 0.
cv::Mat applyLookTable(const cv::Mat &linearSrgb, const LookTable &table, double amount = 1.0);
cv::Mat applyLookTableProphoto(const cv::Mat &prophoto, const LookTable &table, double amount = 1.0);
cv::Mat applyRgbTable(const cv::Mat &linearSrgb, const RgbTable &table, double amount = 1.0);

BakedLut bake(const std::function<cv::Mat(const cv::Mat &)> &transform, int size = kBakeSize);
cv::Mat applyBaked(const cv::Mat &encoded, const BakedLut &lut);
// Pack a linear-sRGB cube already in r, g, b order (size^3 pixels) into BakedLut tiles.
BakedLut bakeLut(const cv::Mat &mappedCube, int size);

}  // namespace fpk::edit
