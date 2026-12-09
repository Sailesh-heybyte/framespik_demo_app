#include "working_space.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

#include "adobe_tables.h"

namespace fpk::edit {

const char *SRGB = "srgb";
const char *PROPHOTO = "prophoto";

namespace {

cv::Vec3f lumaWeights(const std::string &space) {
    if (space == PROPHOTO) return cv::Vec3f(0.2880402f, 0.7118741f, 0.0000857f);
    return cv::Vec3f(0.2126729f, 0.7151522f, 0.0721750f);
}

// Python `1.0 / 2.4` and `1.0 / 1.8` are float64, then NumPy 2 casts the scalar to float32.
constexpr float kSrgbEncodeExp = static_cast<float>(1.0 / 2.4);
constexpr float kProphotoEncodeExp = static_cast<float>(1.0 / 1.8);

float srgbDecode1(float encoded) {
    const float x = std::min(1.f, std::max(0.f, encoded));
    const float linear = x / 12.92f;
    const float curved = powf((x + 0.055f) / 1.055f, 2.4f);
    return x <= 0.04045f ? linear : curved;
}

float srgbEncode1(float linear) {
    const float x = std::min(1.f, std::max(0.f, linear));
    const float straight = x * 12.92f;
    const float curved = 1.055f * powf(x, kSrgbEncodeExp) - 0.055f;
    return x <= 0.0031308f ? straight : curved;
}

// `rgb @ matrix.T` in float32. One output channel is s = r*m0; s = s+g*m1; s = s+b*m2.
cv::Mat multiplyByTranspose(const cv::Mat &rgb, const Mat3 &matrix) {
    if (rgb.type() != CV_32FC3) throw std::runtime_error("working_space matrix expects CV_32FC3");
    cv::Mat out(rgb.rows, rgb.cols, CV_32FC3);
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3f *in = rgb.ptr<cv::Vec3f>(y);
        cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < rgb.cols; ++x) {
            const float r = in[x][0];
            const float g = in[x][1];
            const float b = in[x][2];
            for (int channel = 0; channel < 3; ++channel) {
                const float m0 = matrix.m[channel * 3];
                const float m1 = matrix.m[channel * 3 + 1];
                const float m2 = matrix.m[channel * 3 + 2];
                float s = r * m0;
                s = s + g * m1;
                s = s + b * m2;
                o[x][channel] = s;
            }
        }
    }
    return out;
}

}  // namespace

cv::Mat decodeSpace(const cv::Mat &encoded, const std::string &space) {
    cv::Mat out(encoded.size(), encoded.type());
    const bool pro = space == PROPHOTO;
    const int h = encoded.rows, w = encoded.cols;
    if (encoded.channels() == 1) {
        for (int y = 0; y < h; ++y) {
            const float *in = encoded.ptr<float>(y);
            float *o = out.ptr<float>(y);
            for (int x = 0; x < w; ++x) {
                const float v = std::min(1.f, std::max(0.f, in[x]));
                o[x] = pro ? powf(v, PROPHOTO_GAMMA) : srgbDecode1(v);
            }
        }
        return out;
    }
    for (int y = 0; y < h; ++y) {
        const cv::Vec3f *in = encoded.ptr<cv::Vec3f>(y);
        cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < w; ++x)
            for (int c = 0; c < 3; ++c) {
                const float v = std::min(1.f, std::max(0.f, in[x][c]));
                o[x][c] = pro ? powf(v, PROPHOTO_GAMMA) : srgbDecode1(v);
            }
    }
    return out;
}

cv::Mat encodeSpace(const cv::Mat &linear, const std::string &space) {
    cv::Mat out(linear.size(), linear.type());
    const bool pro = space == PROPHOTO;
    const int h = linear.rows, w = linear.cols;
    if (linear.channels() == 1) {
        for (int y = 0; y < h; ++y) {
            const float *in = linear.ptr<float>(y);
            float *o = out.ptr<float>(y);
            for (int x = 0; x < w; ++x) {
                const float v = std::min(1.f, std::max(0.f, in[x]));
                o[x] = pro ? powf(v, kProphotoEncodeExp) : srgbEncode1(v);
            }
        }
        return out;
    }
    for (int y = 0; y < h; ++y) {
        const cv::Vec3f *in = linear.ptr<cv::Vec3f>(y);
        cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < w; ++x)
            for (int c = 0; c < 3; ++c) {
                const float v = std::min(1.f, std::max(0.f, in[x][c]));
                o[x][c] = pro ? powf(v, kProphotoEncodeExp) : srgbEncode1(v);
            }
    }
    return out;
}

cv::Mat lumaSpace(const cv::Mat &linear, const std::string &space) {
    const cv::Vec3f wts = lumaWeights(space);
    cv::Mat out(linear.rows, linear.cols, CV_32F);
    for (int y = 0; y < linear.rows; ++y) {
        const cv::Vec3f *in = linear.ptr<cv::Vec3f>(y);
        float *o = out.ptr<float>(y);
        for (int x = 0; x < linear.cols; ++x) {
            float s = in[x][0] * wts[0];
            s = s + in[x][1] * wts[1];
            s = s + in[x][2] * wts[2];
            o[x] = s;
        }
    }
    return out;
}

cv::Mat fromSrgb(const cv::Mat &rgb, const std::string &space) {
    if (space == SRGB) return rgb;
    const cv::Mat linear = decodeSpace(rgb, SRGB);
    return encodeSpace(multiplyByTranspose(linear, fromSrgbMatrix(PROPHOTO)), space);
}

cv::Mat toSrgb(const cv::Mat &work, const std::string &space) {
    if (space == SRGB) return work;
    const cv::Mat linear = decodeSpace(work, space);
    return encodeSpace(multiplyByTranspose(linear, toSrgbMatrix(PROPHOTO)), SRGB);
}

}  // namespace fpk::edit
