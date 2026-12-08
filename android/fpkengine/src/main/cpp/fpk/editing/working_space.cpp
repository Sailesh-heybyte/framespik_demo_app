#include "working_space.h"

#include <algorithm>
#include <cmath>

#include "adobe_tables.h"

namespace fpk::edit {

const char *SRGB = "srgb";
const char *PROPHOTO = "prophoto";

namespace {

cv::Vec3f lumaWeights(const std::string &space) {
    if (space == PROPHOTO) return cv::Vec3f(0.2880402f, 0.7118741f, 0.0000857f);
    return cv::Vec3f(0.2126729f, 0.7151522f, 0.0721750f);
}

float srgbDecode1(float encoded) {
    const float x = std::min(1.f, std::max(0.f, encoded));
    return x <= 0.04045f ? x / 12.92f : std::pow((x + 0.055f) / 1.055f, 2.4f);
}

float srgbEncode1(float linear) {
    const float x = std::min(1.f, std::max(0.f, linear));
    return x <= 0.0031308f ? x * 12.92f : 1.055f * std::pow(x, 1.f / 2.4f) - 0.055f;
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
                o[x] = pro ? std::pow(v, PROPHOTO_GAMMA) : srgbDecode1(v);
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
                o[x][c] = pro ? std::pow(v, PROPHOTO_GAMMA) : srgbDecode1(v);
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
                o[x] = pro ? std::pow(v, 1.f / PROPHOTO_GAMMA) : srgbEncode1(v);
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
                o[x][c] = pro ? std::pow(v, 1.f / PROPHOTO_GAMMA) : srgbEncode1(v);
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
        for (int x = 0; x < linear.cols; ++x) o[x] = in[x][0] * wts[0] + in[x][1] * wts[1] + in[x][2] * wts[2];
    }
    return out;
}

cv::Mat fromSrgb(const cv::Mat &rgb, const std::string &space) {
    if (space == SRGB) return rgb;
    return encodeSpace(convertRgb(srgbDecode(rgb), fromSrgbMatrix(PROPHOTO)), space);
}

cv::Mat toSrgb(const cv::Mat &work, const std::string &space) {
    if (space == SRGB) return work;
    return srgbEncode(convertRgb(decodeSpace(work, space), toSrgbMatrix(PROPHOTO)));
}

}  // namespace fpk::edit
