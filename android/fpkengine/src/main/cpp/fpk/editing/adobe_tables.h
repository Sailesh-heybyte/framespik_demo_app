// Camera Raw colour tables and the sRGB / ProPhoto matrices from adobe_tables.py.
#pragma once

#include <cstdint>
#include <functional>
#include <stdexcept>
#include <string>
#include <vector>

#include <opencv2/core.hpp>

namespace fpk::edit {

struct Mat3 {
    float m[9]{};  // row-major
};

// float32 copies of adobe_tables.FROM_SRGB / TO_SRGB, computed in float64 from that file's literals.
const Mat3 &fromSrgbMatrix(const std::string &space);
const Mat3 &toSrgbMatrix(const std::string &space);

struct LookTable {
    int hueDivisions = 0;
    int satDivisions = 0;
    int valDivisions = 0;
    // (val, hue, sat, 3) C-order float32
    std::vector<float> deltas;
    bool srgbEncoded = false;
    double minAmount = 0;
    double maxAmount = 2;
};

struct RgbTable {
    int dimensions = 0;
    int divisions = 0;
    std::vector<float> samples;
    std::string primaries = "prophoto";
    std::string gamma = "linear";
    bool gamutExtend = false;
    double minAmount = 0;
    double maxAmount = 1;
};

struct BakedLut {
    int size = 0;
    // tiles[g, b * size + r] as a CV_32FC3 image of height size and width size*size.
    cv::Mat tiles;
};

class TableError : public std::runtime_error {
public:
    explicit TableError(const std::string &what) : std::runtime_error(what) {}
};

std::vector<uint8_t> decodeBlob(const std::string &text, const std::string &key = "");
std::string tableKey(const std::vector<uint8_t> &data);

struct ParsedTable {
    bool look = false;
    LookTable lookTable;
    RgbTable rgbTable;
};
ParsedTable parseTable(const std::vector<uint8_t> &data);

cv::Mat srgbEncode(const cv::Mat &linear);
cv::Mat srgbDecode(const cv::Mat &encoded);
void srgbEncodeInto(const float *linear, float *encoded, size_t n);
void srgbDecodeInto(const float *encoded, float *linear, size_t n);

cv::Mat convertRgb(const cv::Mat &rgb, const Mat3 &matrix);

cv::Mat applyLookTable(const cv::Mat &linearSrgb, const LookTable &table, float amount = 1.f);
cv::Mat applyRgbTable(const cv::Mat &linearSrgb, const RgbTable &table, float amount = 1.f);

BakedLut bakeLut(const cv::Mat &mappedCube, int size);
// transform is linear-sRGB in, linear-sRGB out, on an (N, 3) CV_32FC1 or a flat vector.
BakedLut bake(const std::function<cv::Mat(const cv::Mat &)> &transform, int size = 41);
cv::Mat applyBaked(const cv::Mat &encoded, const BakedLut &lut);

}  // namespace fpk::edit
