#include "grade_noise_lens.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

#include <opencv2/imgproc.hpp>

#include "npy.h"

namespace fpk::edit {

namespace {

constexpr int kFringeEdge = 900;
constexpr double kFringeReach = 0.003;
constexpr int kFringeSteps = 13;
constexpr double kFringeGain = 0.03;

// NumPy 2 casts a Python float to the array dtype. The literal is a double first.
float f32(double value) { return static_cast<float>(value); }

// Python `%` for a positive divisor: sign follows the divisor, and -0 becomes +0.
float pyModF(float a, float b) {
    float r = std::fmod(a, b);
    if (r < 0.f) r += b;
    if (r == 0.f) r = 0.f;
    return r;
}

float clipF(float value, float lo, float hi) {
    if (std::isnan(value)) return value;
    if (value < lo) return lo;
    if (value > hi) return hi;
    return value;
}

double clipD(double value, double lo, double hi) {
    if (std::isnan(value)) return value;
    if (value < lo) return lo;
    if (value > hi) return hi;
    return value;
}

// np.maximum.reduce of three float32 values. NaN propagates, as ndarray.max does.
float npMax3(float a, float b, float c) {
    auto mx = [](float u, float v) {
        if (std::isnan(u) || std::isnan(v)) return std::numeric_limits<float>::quiet_NaN();
        return std::max(u, v);
    };
    return mx(mx(a, b), c);
}

// np.maximum(value, floor) with floor a Python float. NaN stays NaN.
float atLeast(float value, double floor) {
    const float cut = f32(floor);
    return value < cut ? cut : value;
}

bool falsy(const std::vector<int> *values) { return values == nullptr || values->empty(); }

const std::vector<int> &need(const std::vector<int> *values, int count, const char *what) {
    if (values == nullptr || static_cast<int>(values->size()) != count)
        throw std::runtime_error(std::string(what) + " wants " + std::to_string(count) + " ints");
    return *values;
}

cv::Mat continuous(const cv::Mat &src) { return src.isContinuous() ? src : src.clone(); }

// np.asarray(..., dtype=float32). Already-float32 is not recopied. Other 3-channel
// depths are cast, the same as astype, with no 1/255 scale.
cv::Mat asF32C3(const cv::Mat &src) {
    if (src.channels() != 3) throw std::runtime_error("NOT-PORTED: noise/lens image wants 3 channels");
    if (src.type() == CV_32FC3) return src;
    cv::Mat out;
    src.convertTo(out, CV_32FC3);
    return out;
}

cv::Mat blur(const cv::Mat &src, double sigma) {
    cv::Mat in = continuous(src);
    cv::Mat out;
    cv::GaussianBlur(in, out, cv::Size(0, 0), sigma, 0.0, cv::BORDER_DEFAULT);
    return out;
}

cv::Mat sub(const cv::Mat &a, const cv::Mat &b) {
    if (a.size() != b.size() || a.type() != b.type()) throw std::runtime_error("sub shape");
    cv::Mat out(a.size(), a.type());
    if (a.type() == CV_32F) {
        for (int y = 0; y < a.rows; ++y) {
            const float *pa = a.ptr<float>(y);
            const float *pb = b.ptr<float>(y);
            float *po = out.ptr<float>(y);
            for (int x = 0; x < a.cols; ++x) po[x] = pa[x] - pb[x];
        }
        return out;
    }
    if (a.type() == CV_32FC3) {
        for (int y = 0; y < a.rows; ++y) {
            const cv::Vec3f *pa = a.ptr<cv::Vec3f>(y);
            const cv::Vec3f *pb = b.ptr<cv::Vec3f>(y);
            cv::Vec3f *po = out.ptr<cv::Vec3f>(y);
            for (int x = 0; x < a.cols; ++x) po[x] = pa[x] - pb[x];
        }
        return out;
    }
    throw std::runtime_error("NOT-PORTED: sub wants float32");
}

// dst = dst + ((term * s0) * s1) * ... in float32, left to right, one cast per Python float.
void addProduct(cv::Mat &dst, const cv::Mat &term, const double *scales, int nScales) {
    if (dst.type() == CV_32F) {
        for (int y = 0; y < dst.rows; ++y) {
            float *d = dst.ptr<float>(y);
            const float *t = term.ptr<float>(y);
            for (int x = 0; x < dst.cols; ++x) {
                float acc = t[x];
                for (int i = 0; i < nScales; ++i) acc = acc * f32(scales[i]);
                d[x] = d[x] + acc;
            }
        }
        return;
    }
    for (int y = 0; y < dst.rows; ++y) {
        cv::Vec3f *d = dst.ptr<cv::Vec3f>(y);
        const cv::Vec3f *t = term.ptr<cv::Vec3f>(y);
        for (int x = 0; x < dst.cols; ++x) {
            cv::Vec3f acc = t[x];
            for (int i = 0; i < nScales; ++i)
                for (int c = 0; c < 3; ++c) acc[c] = acc[c] * f32(scales[i]);
            d[x][0] = d[x][0] + acc[0];
            d[x][1] = d[x][1] + acc[1];
            d[x][2] = d[x][2] + acc[2];
        }
    }
}

// grade.py _luma. ((r*kr) + (g*kg)) + (b*kb), each product in float32.
cv::Mat luma(const cv::Mat &rgb) {
    const float kr = f32(0.2126), kg = f32(0.7152), kb = f32(0.0722);
    cv::Mat out(rgb.rows, rgb.cols, CV_32F);
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3f *in = rgb.ptr<cv::Vec3f>(y);
        float *o = out.ptr<float>(y);
        for (int x = 0; x < rgb.cols; ++x) {
            float s = in[x][0] * kr;
            s = s + in[x][1] * kg;
            s = s + in[x][2] * kb;
            o[x] = s;
        }
    }
    return out;
}

// grade.py _to_linear. Float32 in, float32 out. The trailing astype is a no-op.
float toLinear1(float encoded) {
    if (encoded <= f32(0.04045)) return encoded / f32(12.92);
    const float base = (encoded + f32(0.055)) / f32(1.055);
    return powf(base, f32(2.4));
}

// grade.py _to_srgb on a float64 value: the multiply that feeds it promoted.
// One rounding to float32 at the end (the .astype).
float toSrgb64(double linear) {
    const double x = clipD(linear, 0.0, 1.0);
    const double y = x <= 0.0031308 ? x * 12.92 : (1.055 * std::pow(x, 1.0 / 2.4)) - 0.055;
    return static_cast<float>(y);
}

cv::Mat toLinear(const cv::Mat &rgb) {
    cv::Mat out(rgb.size(), CV_32FC3);
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3f *in = rgb.ptr<cv::Vec3f>(y);
        cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < rgb.cols; ++x)
            for (int c = 0; c < 3; ++c) o[x][c] = toLinear1(in[x][c]);
    }
    return out;
}

void hsvOf(float red, float green, float blue, float &hue, float &sat, float &val) {
    const float maxc = std::max(red, std::max(green, blue));
    const float minc = std::min(red, std::min(green, blue));
    const float delta = maxc - minc;
    const float safe = atLeast(delta, 1e-6);
    float h = 0.f;
    if (maxc == red) h = pyModF((green - blue) / safe, f32(6.0));
    else if (maxc == green) h = (blue - red) / safe + f32(2.0);
    else if (maxc == blue) h = (red - green) / safe + f32(4.0);
    if (delta <= f32(1e-6)) h = 0.f;
    else h = h * f32(60.0);
    hue = pyModF(h, f32(360.0));
    if (maxc <= f32(1e-6)) sat = 0.f;
    else sat = delta / atLeast(maxc, 1e-6);
    val = maxc;
}

cv::Vec3f fromHsv(float hue, float sat, float val) {
    const float sectorPos = pyModF(hue, f32(360.0)) / f32(60.0);
    const float chroma = val * clipF(sat, 0.f, 1.f);
    const float cross = chroma * (f32(1.0) - std::fabs(pyModF(sectorPos, f32(2.0)) - f32(1.0)));
    const float floor = val - chroma;
    int sector = static_cast<int>(std::floor(sectorPos)) % 6;
    if (sector < 0) sector += 6;
    float red = 0.f, green = 0.f, blue = 0.f;
    switch (sector) {
    case 0: red = chroma; green = cross; blue = 0.f; break;
    case 1: red = cross; green = chroma; blue = 0.f; break;
    case 2: red = 0.f; green = chroma; blue = cross; break;
    case 3: red = 0.f; green = cross; blue = chroma; break;
    case 4: red = cross; green = 0.f; blue = chroma; break;
    default: red = chroma; green = 0.f; blue = cross; break;
    }
    return cv::Vec3f(red + floor, green + floor, blue + floor);
}

// np.percentile(float32, q) in NumPy 2.4, method 'linear', q a Python float.
// The lerp stays in float32; the index fraction is a Python float.
float percentileF32(std::vector<float> values, double q) {
    const size_t n = values.size();
    if (n == 0) return std::nanf("");
    std::sort(values.begin(), values.end(), [](float a, float b) {
        const bool na = std::isnan(a), nb = std::isnan(b);
        if (na || nb) return !na && nb;
        return a < b;
    });
    const double virt = (static_cast<double>(n) - 1.0) * (q / 100.0);
    if (virt >= static_cast<double>(n - 1)) return values[n - 1];
    if (virt < 0.0) return values[0];
    const int lo = static_cast<int>(std::floor(virt));
    const int hi = std::min(lo + 1, static_cast<int>(n - 1));
    const double gamma = virt - static_cast<double>(lo);
    const float a = values[static_cast<size_t>(lo)];
    const float b = values[static_cast<size_t>(hi)];
    const float diff = b - a;
    if (gamma >= 0.5) return b - diff * f32(1.0 - gamma);
    return a + diff * f32(gamma);
}

std::vector<float> flatF32(const cv::Mat &image) {
    std::vector<float> values(static_cast<size_t>(image.rows) * static_cast<size_t>(image.cols));
    if (image.isContinuous()) {
        std::memcpy(values.data(), image.ptr<float>(), values.size() * sizeof(float));
        return values;
    }
    size_t i = 0;
    for (int y = 0; y < image.rows; ++y) {
        const float *row = image.ptr<float>(y);
        std::copy(row, row + image.cols, values.begin() + static_cast<std::ptrdiff_t>(i));
        i += static_cast<size_t>(image.cols);
    }
    return values;
}

cv::Mat channelOf(const cv::Mat &rgb, int index) {
    cv::Mat out(rgb.rows, rgb.cols, CV_32F);
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3f *in = rgb.ptr<cv::Vec3f>(y);
        float *o = out.ptr<float>(y);
        for (int x = 0; x < rgb.cols; ++x) o[x] = in[x][index];
    }
    return out;
}

cv::Mat merge3(const cv::Mat &red, const cv::Mat &green, const cv::Mat &blue) {
    cv::Mat out(red.rows, red.cols, CV_32FC3);
    for (int y = 0; y < red.rows; ++y) {
        const float *r = red.ptr<float>(y);
        const float *g = green.ptr<float>(y);
        const float *b = blue.ptr<float>(y);
        cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < red.cols; ++x) o[x] = cv::Vec3f(r[x], g[x], b[x]);
    }
    return out;
}

cv::Mat clip01(const cv::Mat &src) {
    cv::Mat out(src.size(), src.type());
    if (src.type() == CV_32F) {
        for (int y = 0; y < src.rows; ++y) {
            const float *in = src.ptr<float>(y);
            float *o = out.ptr<float>(y);
            for (int x = 0; x < src.cols; ++x) o[x] = clipF(in[x], 0.f, 1.f);
        }
        return out;
    }
    for (int y = 0; y < src.rows; ++y) {
        const cv::Vec3f *in = src.ptr<cv::Vec3f>(y);
        cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < src.cols; ++x)
            for (int c = 0; c < 3; ++c) o[x][c] = clipF(in[x][c], 0.f, 1.f);
    }
    return out;
}

}  // namespace

cv::Mat sample(const cv::Mat &channel, const cv::Mat &mappedX, const cv::Mat &mappedY) {
    if (mappedX.type() != CV_32F || mappedY.type() != CV_32F)
        throw std::runtime_error("NOT-PORTED: sample maps are not float32");
    cv::Mat src = continuous(channel);
    cv::Mat out;
    cv::remap(src, out, mappedX, mappedY, cv::INTER_LINEAR, cv::BORDER_REFLECT);
    return out;
}

cv::Mat remapScale(const cv::Mat &rgb, const cv::Mat &xx, const cv::Mat &yy, double cx, double cy, const cv::Mat &dx,
                   const cv::Mat &dy, double redScale, double greenScale, double blueScale) {
    (void)dx;
    (void)dy;
    if (rgb.type() != CV_32FC3) throw std::runtime_error("NOT-PORTED: remapScale wants CV_32FC3");
    if (xx.type() != CV_32F || yy.type() != CV_32F || xx.size() != rgb.size() || yy.size() != rgb.size())
        throw std::runtime_error("remapScale grids");
    const double scales[3] = {redScale, greenScale, blueScale};
    cv::Mat channels[3];
    const float cxF = f32(cx), cyF = f32(cy);
    const int h = rgb.rows, w = rgb.cols;
    for (int index = 0; index < 3; ++index) {
        cv::Mat mapX(h, w, CV_32F), mapY(h, w, CV_32F);
        const float scaleF = f32(scales[index]);
        for (int y = 0; y < h; ++y) {
            const float *xs = xx.ptr<float>(y);
            const float *ys = yy.ptr<float>(y);
            float *mx = mapX.ptr<float>(y);
            float *my = mapY.ptr<float>(y);
            for (int x = 0; x < w; ++x) {
                mx[x] = cxF + (xs[x] - cxF) * scaleF;
                my[x] = cyF + (ys[x] - cyF) * scaleF;
            }
        }
        channels[index] = sample(channelOf(rgb, index), mapX, mapY);
    }
    return merge3(channels[0], channels[1], channels[2]);
}

std::pair<double, double> fringeScales(const cv::Mat &rgb) {
    if (rgb.channels() != 3) throw std::runtime_error("NOT-PORTED: fringeScales wants 3 channels");
    const int height = rgb.rows, width = rgb.cols;
    // ratio divides by max(height, width). A 0×0 frame is a ZeroDivisionError on the desktop.
    if (std::max(height, width) <= 0) throw std::runtime_error("fringeScales: zero-size image");
    const double ratio = std::min(1.0, static_cast<double>(kFringeEdge) / static_cast<double>(std::max(height, width)));
    cv::Mat small = rgb;
    if (ratio < 1.0) {
        const int newW = std::max(8, static_cast<int>(static_cast<double>(width) * ratio));
        const int newH = std::max(8, static_cast<int>(static_cast<double>(height) * ratio));
        cv::Mat resized;
        cv::resize(rgb, resized, cv::Size(newW, newH), 0, 0, cv::INTER_AREA);
        small = resized;
    }
    if (small.type() != CV_32FC3) {
        cv::Mat casted;
        small.convertTo(casted, CV_32FC3);
        small = casted;
    }
    small = continuous(small);
    const int h = small.rows, w = small.cols;
    if (std::min(h, w) < 64) return {1.0, 1.0};

    const double cx = (static_cast<double>(w) - 1.0) / 2.0;
    const double cy = (static_cast<double>(h) - 1.0) / 2.0;
    const float cxF = f32(cx), cyF = f32(cy);
    const float xDenom = f32(std::max(cx, 1.0));
    const float yDenom = f32(std::max(cy, 1.0));
    cv::Mat xx(h, w, CV_32F), yy(h, w, CV_32F), radius(h, w, CV_32F);
    cv::Mat peak(h, w, CV_32F);
    for (int y = 0; y < h; ++y) {
        float *xs = xx.ptr<float>(y);
        float *ys = yy.ptr<float>(y);
        float *rad = radius.ptr<float>(y);
        const cv::Vec3f *pix = small.ptr<cv::Vec3f>(y);
        float *pk = peak.ptr<float>(y);
        const float yf = static_cast<float>(y);
        const float relY = (yf - cyF) / yDenom;
        for (int x = 0; x < w; ++x) {
            const float xf = static_cast<float>(x);
            const float relX = (xf - cxF) / xDenom;
            xs[x] = xf;
            ys[x] = yf;
            float r2 = relX * relX;
            r2 = r2 + relY * relY;
            rad[x] = std::sqrt(r2);
            pk[x] = npMax3(pix[x][0], pix[x][1], pix[x][2]);
        }
    }

    auto edgesOf = [](const cv::Mat &channel) { return sub(channel, blur(channel, 2.0)); };
    const cv::Mat green = edgesOf(channelOf(small, 1));
    cv::Mat strength(h, w, CV_32F);
    std::vector<uint8_t> zone(static_cast<size_t>(h) * static_cast<size_t>(w), 0);
    size_t zoneCount = 0;
    for (int y = 0; y < h; ++y) {
        const float *g = green.ptr<float>(y);
        const float *rad = radius.ptr<float>(y);
        const float *pk = peak.ptr<float>(y);
        float *st = strength.ptr<float>(y);
        for (int x = 0; x < w; ++x) {
            st[x] = std::fabs(g[x]);
            const bool on = rad[x] > f32(0.45) && pk[x] < f32(0.98);
            if (on) {
                zone[static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)] = 1;
                ++zoneCount;
            }
        }
    }
    if (zoneCount < 500) return {1.0, 1.0};

    std::vector<float> zoned;
    zoned.reserve(zoneCount);
    for (int y = 0; y < h; ++y) {
        const float *st = strength.ptr<float>(y);
        for (int x = 0; x < w; ++x)
            if (zone[static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)]) zoned.push_back(st[x]);
    }
    const float cutoff = percentileF32(zoned, 85.0);
    const float thr = f32(std::max(static_cast<double>(cutoff), 0.01));
    std::vector<int> maskY, maskX;
    maskY.reserve(zoneCount);
    maskX.reserve(zoneCount);
    for (int y = 0; y < h; ++y) {
        const float *st = strength.ptr<float>(y);
        for (int x = 0; x < w; ++x) {
            const size_t i = static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x);
            if (zone[i] && st[x] >= thr) {
                maskY.push_back(y);
                maskX.push_back(x);
            }
        }
    }
    if (maskY.size() < 300) return {1.0, 1.0};

    std::vector<float> target(maskY.size());
    std::vector<float> targetSq(maskY.size());
    for (size_t i = 0; i < maskY.size(); ++i) {
        target[i] = green.at<float>(maskY[i], maskX[i]);
        targetSq[i] = target[i] * target[i];
    }
    const float targetSum = fpk::npy::pairwiseF32(targetSq.data(), targetSq.size());
    double targetNorm = static_cast<double>(std::sqrt(targetSum));
    if (targetNorm == 0.0) targetNorm = 1.0;

    double scales[kFringeSteps];
    const double start = 1.0 - kFringeReach;
    const double stop = 1.0 + kFringeReach;
    const double step = (stop - start) / static_cast<double>(kFringeSteps - 1);
    for (int i = 0; i < kFringeSteps; ++i) scales[i] = start + static_cast<double>(i) * step;
    scales[kFringeSteps - 1] = stop;

    auto best = [&](int index) {
        const cv::Mat channel = channelOf(small, index);
        std::vector<double> scores;
        scores.reserve(kFringeSteps);
        for (int s = 0; s < kFringeSteps; ++s) {
            cv::Mat moved;
            if (scales[s] == 1.0) {
                moved = channel;
            } else {
                cv::Mat mapX(h, w, CV_32F), mapY(h, w, CV_32F);
                const float scaleF = f32(scales[s]);
                for (int y = 0; y < h; ++y) {
                    const float *xs = xx.ptr<float>(y);
                    const float *ys = yy.ptr<float>(y);
                    float *mx = mapX.ptr<float>(y);
                    float *my = mapY.ptr<float>(y);
                    for (int x = 0; x < w; ++x) {
                        mx[x] = cxF + (xs[x] - cxF) * scaleF;
                        my[x] = cyF + (ys[x] - cyF) * scaleF;
                    }
                }
                moved = sample(channel, mapX, mapY);
            }
            const cv::Mat edged = edgesOf(moved);
            std::vector<float> prod(maskY.size()), sq(maskY.size());
            for (size_t i = 0; i < maskY.size(); ++i) {
                const float d = edged.at<float>(maskY[i], maskX[i]);
                prod[i] = d * target[i];
                sq[i] = d * d;
            }
            const float dot = fpk::npy::pairwiseF32(prod.data(), prod.size());
            double norm = static_cast<double>(std::sqrt(fpk::npy::pairwiseF32(sq.data(), sq.size())));
            if (norm == 0.0) norm = 1.0;
            scores.push_back(static_cast<double>(dot) / (norm * targetNorm));
        }
        const double still = scores[kFringeSteps / 2];
        int top = 0;
        for (int i = 1; i < kFringeSteps; ++i)
            if (scores[i] > scores[top]) top = i;
        if (top == kFringeSteps / 2 || scores[top] - still < kFringeGain * std::max(1.0 - still, 0.05)) return 1.0;
        if (top > 0 && top < kFringeSteps - 1) {
            const double left = scores[top - 1], mid = scores[top], right = scores[top + 1];
            const double bend = (left - 2.0 * mid) + right;
            const double offset = bend < 0.0 ? 0.5 * (left - right) / bend : 0.0;
            return scales[top] + offset * (scales[1] - scales[0]);
        }
        return scales[top];
    };
    return {best(0), best(2)};
}

cv::Mat lens(const cv::Mat &rgb, const std::vector<int> *flags) {
    if (falsy(flags)) return rgb;
    const std::vector<int> &pair = need(flags, 2, "_lens");
    const int ca = pair[0], profile = pair[1];
    if (!ca && !profile) return rgb;
    if (rgb.type() != CV_32FC3) throw std::runtime_error("NOT-PORTED: lens wants CV_32FC3");
    const int h = rgb.rows, w = rgb.cols;
    const double cx = (static_cast<double>(w) - 1.0) / 2.0;
    const double cy = (static_cast<double>(h) - 1.0) / 2.0;
    const float cxF = f32(cx), cyF = f32(cy);
    const float xDenom = f32(std::max(cx, 1.0));
    const float yDenom = f32(std::max(cy, 1.0));
    cv::Mat xx(h, w, CV_32F), yy(h, w, CV_32F), dx(h, w, CV_32F), dy(h, w, CV_32F);
    for (int y = 0; y < h; ++y) {
        float *xs = xx.ptr<float>(y);
        float *ys = yy.ptr<float>(y);
        float *xd = dx.ptr<float>(y);
        float *yd = dy.ptr<float>(y);
        const float yf = static_cast<float>(y);
        const float relY = yf - cyF;
        for (int x = 0; x < w; ++x) {
            const float xf = static_cast<float>(x);
            const float relX = xf - cxF;
            xs[x] = xf;
            ys[x] = yf;
            xd[x] = relX / xDenom;
            yd[x] = relY / yDenom;
        }
    }
    cv::Mat out = rgb;
    if (ca) {
        const std::pair<double, double> scales = fringeScales(rgb);
        if (scales.first != 1.0 || scales.second != 1.0)
            out = remapScale(out, xx, yy, cx, cy, dx, dy, scales.first, 1.0, scales.second);
    }
    if (profile) {
        cv::Mat mapX(h, w, CV_32F), mapY(h, w, CV_32F);
        for (int y = 0; y < h; ++y) {
            const float *xs = xx.ptr<float>(y);
            const float *ys = yy.ptr<float>(y);
            const float *xd = dx.ptr<float>(y);
            const float *yd = dy.ptr<float>(y);
            float *mx = mapX.ptr<float>(y);
            float *my = mapY.ptr<float>(y);
            for (int x = 0; x < w; ++x) {
                float radius = xd[x] * xd[x];
                radius = radius + yd[x] * yd[x];
                const float factor = f32(1.0) - f32(0.06) * radius;
                mx[x] = cxF + (xs[x] - cxF) * factor;
                my[x] = cyF + (ys[x] - cyF) * factor;
            }
        }
        out = sample(out, mapX, mapY);
    }
    return out;
}

cv::Mat detail(const cv::Mat &rgb, const std::vector<int> *values, double scale) {
    if (falsy(values) || scale == 0.0) return rgb;
    const std::vector<int> &row = need(values, 6, "_detail");
    const int amount = row[0], radius10 = row[1], detailSlider = row[2], mask = row[3];
    const int noiseLuma = row[4], noiseColor = row[5];
    cv::Mat out = asF32C3(rgb);
    if (noiseColor) {
        const double sigma = 0.4 + (noiseColor / 100.0) * 2.2 * scale;
        const cv::Mat soft = blur(out, sigma);
        const cv::Mat light = luma(out);
        const cv::Mat softLight = luma(soft);
        cv::Mat next(out.size(), CV_32FC3);
        for (int y = 0; y < out.rows; ++y) {
            const cv::Vec3f *s = soft.ptr<cv::Vec3f>(y);
            const float *L = light.ptr<float>(y);
            const float *S = softLight.ptr<float>(y);
            cv::Vec3f *o = next.ptr<cv::Vec3f>(y);
            for (int x = 0; x < out.cols; ++x) {
                const float ratio = L[x] / atLeast(S[x], 1e-3);
                for (int c = 0; c < 3; ++c) o[x][c] = clipF(s[x][c] * ratio, 0.f, 1.f);
            }
        }
        out = next;
    }
    if (noiseLuma) {
        const cv::Mat light = luma(out);
        const double sigma = 0.4 + (noiseLuma / 100.0) * 1.8 * scale;
        const cv::Mat soft = blur(light, sigma);
        cv::Mat next(out.size(), CV_32FC3);
        for (int y = 0; y < out.rows; ++y) {
            const cv::Vec3f *p = out.ptr<cv::Vec3f>(y);
            const float *L = light.ptr<float>(y);
            const float *s = soft.ptr<float>(y);
            cv::Vec3f *o = next.ptr<cv::Vec3f>(y);
            for (int x = 0; x < out.cols; ++x) {
                const float ratio = s[x] / atLeast(L[x], 1e-3);
                for (int c = 0; c < 3; ++c) o[x][c] = clipF(p[x][c] * ratio, 0.f, 1.f);
            }
        }
        out = next;
    }
    if (amount) {
        const double radius = std::max(0.5, std::min(3.0, radius10 / 10.0));
        const cv::Mat fine = blur(out, radius);
        const cv::Mat coarse = blur(out, radius * 2.4);
        const double mix = std::max(0.0, std::min(1.0, detailSlider / 100.0));
        const float c1 = f32(0.35 + 0.65 * mix);
        const float c2 = f32(1.0 - mix);
        const float c3 = f32(0.45);
        const cv::Mat light = luma(out);
        cv::Mat edge;
        cv::Laplacian(continuous(light), edge, CV_32F, 1, 1.0, 0.0, cv::BORDER_DEFAULT);
        cv::Mat absEdge(edge.size(), CV_32F);
        for (int y = 0; y < edge.rows; ++y) {
            const float *e = edge.ptr<float>(y);
            float *a = absEdge.ptr<float>(y);
            for (int x = 0; x < edge.cols; ++x) a[x] = std::fabs(e[x]);
        }
        cv::Mat gate;
        const bool useGate = mask != 0;
        if (useGate) {
            const double q = std::min(98.0, 40.0 + mask * 0.5);
            const float limit = percentileF32(flatF32(absEdge), q);
            const float denom = f32(std::max(static_cast<double>(limit), 1e-4));
            gate = cv::Mat(absEdge.size(), CV_32F);
            for (int y = 0; y < absEdge.rows; ++y) {
                const float *e = absEdge.ptr<float>(y);
                float *g = gate.ptr<float>(y);
                for (int x = 0; x < absEdge.cols; ++x) g[x] = clipF(e[x] / denom, 0.f, 1.f);
            }
        }
        cv::Mat next(out.size(), CV_32FC3);
        for (int y = 0; y < out.rows; ++y) {
            const cv::Vec3f *p = out.ptr<cv::Vec3f>(y);
            const cv::Vec3f *f = fine.ptr<cv::Vec3f>(y);
            const cv::Vec3f *c = coarse.ptr<cv::Vec3f>(y);
            const float *g = useGate ? gate.ptr<float>(y) : nullptr;
            cv::Vec3f *o = next.ptr<cv::Vec3f>(y);
            for (int x = 0; x < out.cols; ++x) {
                const float gateV = useGate ? g[x] : f32(1.0);
                for (int ch = 0; ch < 3; ++ch) {
                    const float left = (p[x][ch] - f[x][ch]) * c1;
                    const float right = ((p[x][ch] - c[x][ch]) * c2) * c3;
                    float acc = left + right;
                    acc = acc * f32(amount / 100.0);
                    acc = acc * f32(1.6);
                    acc = acc * f32(scale);
                    acc = acc * gateV;
                    o[x][ch] = clipF(p[x][ch] + acc, 0.f, 1.f);
                }
            }
        }
        out = next;
    }
    return out;
}

cv::Mat noiseRefine(const cv::Mat &rgb, const cv::Mat &before, const std::vector<int> *shape, const std::vector<int> *detail,
                    double scale) {
    if (falsy(shape) || falsy(detail) || scale == 0.0 || before.rows != rgb.rows || before.cols != rgb.cols ||
        before.channels() != rgb.channels())
        return rgb;
    const std::vector<int> &nr = need(shape, 4, "_noise_refine shape");
    const std::vector<int> &det = need(detail, 6, "_noise_refine detail");
    const double lumaAmount = det[4] / 100.0, colourAmount = det[5] / 100.0;
    const int lumaDetail = nr[0], lumaContrast = nr[1], colourDetail = nr[2], colourSmooth = nr[3];
    cv::Mat out = asF32C3(rgb);
    cv::Mat source = asF32C3(before);
    const cv::Mat light = luma(out);
    const cv::Mat sourceLight = luma(source);
    cv::Mat newLight = light.clone();
    if (lumaAmount != 0.0) {
        const double lean = (lumaDetail - 50) / 50.0;
        if (lean > 0.0) {
            const cv::Mat fine = sub(sourceLight, blur(sourceLight, 1.0));
            const double scales[] = {lean, 0.7, lumaAmount};
            addProduct(newLight, fine, scales, 3);
        } else if (lean < 0.0) {
            const cv::Mat fine = sub(blur(newLight, 1.4), newLight);
            const double scales[] = {-lean, 0.6};
            addProduct(newLight, fine, scales, 2);
        }
        if (lumaContrast) {
            const cv::Mat broad = sub(blur(sourceLight, 2.0), blur(sourceLight, 8.0));
            const cv::Mat kept = sub(blur(light, 2.0), blur(light, 8.0));
            const cv::Mat gap = sub(broad, kept);
            const double scales[] = {lumaContrast / 100.0};
            addProduct(newLight, gap, scales, 1);
        }
    }
    cv::Mat colour(out.size(), CV_32FC3);
    for (int y = 0; y < out.rows; ++y) {
        const cv::Vec3f *p = out.ptr<cv::Vec3f>(y);
        const float *L = light.ptr<float>(y);
        cv::Vec3f *c = colour.ptr<cv::Vec3f>(y);
        for (int x = 0; x < out.cols; ++x)
            for (int ch = 0; ch < 3; ++ch) c[x][ch] = p[x][ch] - L[x];
    }
    if (colourAmount != 0.0) {
        const double lean = (colourDetail - 50) / 50.0;
        if (lean > 0.0) {
            cv::Mat sourceColour(source.size(), CV_32FC3);
            for (int y = 0; y < source.rows; ++y) {
                const cv::Vec3f *p = source.ptr<cv::Vec3f>(y);
                const float *L = sourceLight.ptr<float>(y);
                cv::Vec3f *c = sourceColour.ptr<cv::Vec3f>(y);
                for (int x = 0; x < source.cols; ++x)
                    for (int ch = 0; ch < 3; ++ch) c[x][ch] = p[x][ch] - L[x];
            }
            const cv::Mat fine = sub(sourceColour, blur(sourceColour, 1.5));
            const double scales[] = {lean, 0.7, colourAmount};
            addProduct(colour, fine, scales, 3);
        } else if (lean < 0.0) {
            const cv::Mat fine = sub(blur(colour, 2.0), colour);
            const double scales[] = {-lean, 0.6};
            addProduct(colour, fine, scales, 2);
        }
        const double spread = (colourSmooth - 50) / 50.0;
        if (spread > 0.0) {
            const cv::Mat fine = sub(blur(colour, 2.0 + spread * 6.0), colour);
            const double scales[] = {spread, colourAmount};
            addProduct(colour, fine, scales, 2);
        }
    }
    cv::Mat result(out.size(), CV_32FC3);
    for (int y = 0; y < out.rows; ++y) {
        const float *nl = newLight.ptr<float>(y);
        const cv::Vec3f *c = colour.ptr<cv::Vec3f>(y);
        cv::Vec3f *o = result.ptr<cv::Vec3f>(y);
        for (int x = 0; x < out.cols; ++x) {
            const float base = clipF(nl[x], 0.f, 1.f);
            for (int ch = 0; ch < 3; ++ch) o[x][ch] = clipF(base + c[x][ch], 0.f, 1.f);
        }
    }
    return result;
}

cv::Mat hueBand(const cv::Mat &hue, double centre, double half) {
    if (hue.type() != CV_32F) throw std::runtime_error("NOT-PORTED: hueBand wants float32");
    cv::Mat out(hue.size(), CV_32F);
    const float centreF = f32(centre), halfF = f32(half), turn = f32(360.0);
    for (int y = 0; y < hue.rows; ++y) {
        const float *in = hue.ptr<float>(y);
        float *o = out.ptr<float>(y);
        for (int x = 0; x < hue.cols; ++x) {
            float distance = std::fabs(in[x] - centreF);
            const float wrapped = turn - distance;
            if (wrapped < distance) distance = wrapped;
            o[x] = clipF(f32(1.0) - distance / halfF, 0.f, 1.f);
        }
    }
    return out;
}

cv::Mat lensManual(const cv::Mat &rgb, const std::vector<int> *values) {
    if (falsy(values)) return rgb;
    const std::vector<int> &row = need(values, 4, "_lens_manual");
    const int amount = row[0], midpoint = row[1], purple = row[2], green = row[3];
    cv::Mat out = asF32C3(rgb);
    if (amount) {
        const int height = out.rows, width = out.cols;
        const double cy = (static_cast<double>(height) - 1.0) / 2.0;
        const double cx = (static_cast<double>(width) - 1.0) / 2.0;
        const float yDenom = f32(std::max(cy, 1.0));
        const float xDenom = f32(std::max(cx, 1.0));
        const double start = (midpoint / 100.0) * 0.9;
        const double span = std::max(1.0 - start, 1e-3);
        const double gainScale = (amount / 100.0) * 1.2;
        // np.sqrt of the float32 sum, then divide by np.sqrt(2.0), which is float64.
        const double root2 = std::sqrt(2.0);
        const cv::Mat linear = toLinear(out);
        cv::Mat next(out.size(), CV_32FC3);
        for (int y = 0; y < height; ++y) {
            const float yf = (static_cast<float>(y) - f32(cy)) / yDenom;
            const float y2 = yf * yf;
            const cv::Vec3f *lin = linear.ptr<cv::Vec3f>(y);
            cv::Vec3f *o = next.ptr<cv::Vec3f>(y);
            for (int x = 0; x < width; ++x) {
                const float xf = (static_cast<float>(x) - f32(cx)) / xDenom;
                float sum = xf * xf;
                sum = sum + y2;
                const double rad = static_cast<double>(std::sqrt(sum)) / root2;
                const double fall = clipD((rad - start) / span, 0.0, 1.0);
                const double gain = std::pow(2.0, gainScale * (fall * fall));
                for (int c = 0; c < 3; ++c) o[x][c] = toSrgb64(static_cast<double>(lin[x][c]) * gain);
            }
        }
        out = next;
    }
    if (purple || green) {
        const int reach = std::max(7, static_cast<int>(static_cast<double>(std::max(out.rows, out.cols)) * 0.004) | 1);
        cv::Mat hue(out.size(), CV_32F), sat(out.size(), CV_32F), val(out.size(), CV_32F);
        for (int y = 0; y < out.rows; ++y) {
            const cv::Vec3f *p = out.ptr<cv::Vec3f>(y);
            float *h = hue.ptr<float>(y);
            float *s = sat.ptr<float>(y);
            float *v = val.ptr<float>(y);
            for (int x = 0; x < out.cols; ++x) hsvOf(p[x][0], p[x][1], p[x][2], h[x], s[x], v[x]);
        }
        const cv::Mat light = luma(out);
        cv::Mat src = continuous(light);
        cv::Mat kernel = cv::Mat::ones(reach, reach, CV_8U);
        cv::Mat dilated;
        cv::dilate(src, dilated, kernel, cv::Point(-1, -1), 1, cv::BORDER_CONSTANT, cv::morphologyDefaultBorderValue());
        const cv::Mat purpleBand = hueBand(hue, 285.0, 45.0);
        const cv::Mat greenBand = hueBand(hue, 125.0, 40.0);
        const float purpleK = f32(purple / 20.0), greenK = f32(green / 20.0);
        cv::Mat next(out.size(), CV_32FC3);
        for (int y = 0; y < out.rows; ++y) {
            const float *h = hue.ptr<float>(y);
            float *s = sat.ptr<float>(y);
            const float *v = val.ptr<float>(y);
            const float *L = light.ptr<float>(y);
            const float *d = dilated.ptr<float>(y);
            const float *pb = purpleBand.ptr<float>(y);
            const float *gb = greenBand.ptr<float>(y);
            cv::Vec3f *o = next.ptr<cv::Vec3f>(y);
            for (int x = 0; x < out.cols; ++x) {
                const float brighter = d[x] - L[x];
                const float edge = clipF((brighter - f32(0.12)) / f32(0.3), 0.f, 1.f);
                float take = pb[x] * purpleK;
                take = take + gb[x] * greenK;
                const float keep = f32(1.0) - clipF(take * edge, 0.f, 1.f);
                s[x] = s[x] * keep;
                o[x] = fromHsv(h[x], s[x], v[x]);
            }
        }
        out = next;
    }
    return clip01(out);
}

}  // namespace fpk::edit
