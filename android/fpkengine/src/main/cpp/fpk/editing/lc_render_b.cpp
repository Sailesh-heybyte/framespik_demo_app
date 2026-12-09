// lc_render.py lines 203–490. Operation order and dtypes follow that file under NumPy 2
// (a Python float combined with float32 stays float32; .astype rounds once).
#include "lc_render_b.h"

#include "lc_render_a.h"
#include "pending/pyjson_api.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <tuple>
#include <type_traits>
#include <utility>

namespace fpk::edit {

namespace {

constexpr int kLutN = 4096;
constexpr double kGrey = 0.18;
constexpr double kLutMinEv = -14.0;
constexpr double kLutMaxEv = 10.0;
constexpr double kBaseEps = 0.35;
constexpr double kClarityEps = 0.8;

// LUMA_2020 / LUMA_SRGB, the float32 casts of the literals on lc_render.py:30-31.
constexpr float kLuma2020[3] = {static_cast<float>(0.2627), static_cast<float>(0.6780), static_cast<float>(0.0593)};
constexpr float kLumaSrgb[3] = {static_cast<float>(0.2126), static_cast<float>(0.7152), static_cast<float>(0.0722)};

const char *kMixer[8] = {"red", "orange", "yellow", "green", "aqua", "blue", "purple", "magenta"};

float f32(double value) { return static_cast<float>(value); }

float nanMax(float a, float b) {
    if (std::isnan(a) || std::isnan(b)) return std::numeric_limits<float>::quiet_NaN();
    return a < b ? b : a;
}

float nanMin(float a, float b) {
    if (std::isnan(a) || std::isnan(b)) return std::numeric_limits<float>::quiet_NaN();
    return a > b ? b : a;
}

float clipF(float value, float lo, float hi) {
    if (std::isnan(value)) return value;
    if (value < lo) return lo;
    if (value > hi) return hi;
    return value;
}

float clipMinF(float value, float lo) {
    if (std::isnan(value)) return value;
    return value < lo ? lo : value;
}

double nanMaxD(double a, double b) {
    if (std::isnan(a) || std::isnan(b)) return std::numeric_limits<double>::quiet_NaN();
    return a < b ? b : a;
}

[[noreturn]] void fail(const char *message) { throw std::runtime_error(message); }

void requireRgb(const cv::Mat &rgb) {
    if (rgb.dims != 2 || rgb.type() != CV_32FC3) fail("lc_render_b: expected CV_32FC3 HxWx3");
}

void requirePlane(const cv::Mat &plane, int type, const char *what) {
    if (plane.dims != 2 || plane.type() != type || plane.rows < 0 || plane.cols < 0) fail(what);
}

float luma3(const cv::Vec3f &rgb, const float *coeff) {
    float sum = rgb[0] * coeff[0];
    sum = sum + rgb[1] * coeff[1];
    sum = sum + rgb[2] * coeff[2];
    return sum;
}

float minChannel(const cv::Vec3f &rgb) {
    return nanMin(nanMin(rgb[0], rgb[1]), rgb[2]);
}

bool anyNonZero(const cv::Mat &plane) {
    for (int y = 0; y < plane.rows; ++y) {
        const float *row = plane.ptr<float>(y);
        for (int x = 0; x < plane.cols; ++x) {
            if (row[x] != 0.f || std::isnan(row[x])) return true;
        }
    }
    return false;
}

// np.quantile(samples, 0.995), linear method, q a Python float (weak promotion → float32).
float quantile995(const std::vector<float> &samples) {
    if (samples.empty()) fail("lc_render_b: quantile of an empty sample");
    std::vector<float> sorted = samples;
    std::sort(sorted.begin(), sorted.end(), [](float a, float b) {
        const bool nanA = std::isnan(a);
        const bool nanB = std::isnan(b);
        if (nanA || nanB) return !nanA && nanB;
        return a < b;
    });
    const std::size_t n = sorted.size();
    if (n == 1) return sorted[0];
    const double virt = static_cast<double>(n - 1) * 0.995;
    const double prev = std::floor(virt);
    const double gamma = virt - prev;
    std::size_t lo = static_cast<std::size_t>(prev);
    if (lo >= n) lo = n - 1;
    std::size_t hi = lo + 1;
    if (hi >= n) hi = n - 1;
    const float a = sorted[lo];
    const float b = sorted[hi];
    const float diff = b - a;
    if (gamma >= 0.5) return b - diff * static_cast<float>(1.0 - gamma);
    return a + diff * static_cast<float>(gamma);
}

std::vector<float> everySeventh(const cv::Mat &plane) {
    std::vector<float> samples;
    samples.reserve(static_cast<std::size_t>((static_cast<long long>(plane.rows) * plane.cols + 6) / 7));
    int index = 0;
    for (int y = 0; y < plane.rows; ++y) {
        const float *row = plane.ptr<float>(y);
        for (int x = 0; x < plane.cols; ++x, ++index) {
            if (index % 7 == 0) samples.push_back(row[x]);
        }
    }
    return samples;
}

void maxZero(cv::Mat &rgb) {
    for (int y = 0; y < rgb.rows; ++y) {
        cv::Vec3f *row = rgb.ptr<cv::Vec3f>(y);
        for (int x = 0; x < rgb.cols; ++x) {
            for (int c = 0; c < 3; ++c) row[x][c] = clipMinF(row[x][c], 0.f);
        }
    }
}

cv::Mat planeLike(const cv::Mat &like, float fill) {
    cv::Mat out(like.rows, like.cols, CV_32FC1);
    out.setTo(fill);
    return out;
}

// Partial-pivot Gaussian elimination, LAPACK dgetf2 order, float64, no fused multiply-add.
// Column scale of the result then .astype(float32) matched NumPy's solve on the
// calibration matrices tried in the edit venv (see the log).
std::array<double, 3> solveOnes(double m[3][3]) {
    double a[3][4];
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) a[r][c] = m[r][c];
        a[r][3] = 1.0;
    }
    for (int k = 0; k < 3; ++k) {
        int pivot = k;
        double best = std::fabs(a[k][k]);
        for (int i = k + 1; i < 3; ++i) {
            const double value = std::fabs(a[i][k]);
            if (value > best) {
                best = value;
                pivot = i;
            }
        }
        if (!(best > 0.0)) fail("lc_render_b: calibration matrix is singular");
        if (pivot != k) {
            for (int c = k; c < 4; ++c) std::swap(a[k][c], a[pivot][c]);
        }
        const double diag = a[k][k];
        for (int i = k + 1; i < 3; ++i) {
            const double factor = a[i][k] / diag;
            a[i][k] = factor;
            for (int j = k + 1; j < 4; ++j) {
                const double prod = factor * a[k][j];
                a[i][j] = a[i][j] - prod;
            }
        }
    }
    std::array<double, 3> x{{0.0, 0.0, 0.0}};
    for (int i = 2; i >= 0; --i) {
        double sum = a[i][3];
        for (int j = i + 1; j < 3; ++j) {
            const double prod = a[i][j] * x[static_cast<std::size_t>(j)];
            sum = sum - prod;
        }
        x[static_cast<std::size_t>(i)] = sum / a[i][i];
    }
    return x;
}

std::int32_t wrapAdd1(std::int32_t value) {
    return static_cast<std::int32_t>(static_cast<std::uint32_t>(value) + 1u);
}

std::int32_t floorToI32(float value) {
    const float floored = std::floor(value);
    if (!(floored >= static_cast<float>(std::numeric_limits<std::int32_t>::min()) && floored < 2147483648.f))
        return std::numeric_limits<std::int32_t>::min();
    return static_cast<std::int32_t>(floored);
}

float hashed(std::int32_t i, std::int32_t j, std::uint32_t seed) {
    std::uint32_t value = static_cast<std::uint32_t>(i) * 0x8DA6B343u;
    value ^= static_cast<std::uint32_t>(j) * 0xD8163841u;
    value ^= seed * 0xCB1AB31Fu;
    value ^= value >> 13u;
    value *= 0x5BD1E995u;
    value ^= value >> 15u;
    const float low = static_cast<float>(value & 0xFFFFu);
    return low / static_cast<float>(32768.0) - static_cast<float>(1.0);
}

float valueNoise(float x, float y, std::uint32_t seed) {
    const std::int32_t x0 = floorToI32(x);
    const std::int32_t y0 = floorToI32(y);
    const float fx = static_cast<float>(static_cast<double>(x) - static_cast<double>(x0));
    const float fy = static_cast<float>(static_cast<double>(y) - static_cast<double>(y0));
    const float u = fx * fx * (3.f - 2.f * fx);
    const float v = fy * fy * (3.f - 2.f * fy);
    const std::int32_t x1 = wrapAdd1(x0);
    const std::int32_t y1 = wrapAdd1(y0);
    const float n00 = hashed(x0, y0, seed);
    const float n10 = hashed(x1, y0, seed);
    const float n01 = hashed(x0, y1, seed);
    const float n11 = hashed(x1, y1, seed);
    const float a = n00 + (n10 - n00) * u;
    const float b = n01 + (n11 - n01) * u;
    return a + (b - a) * v;
}

double strengthOf(const std::map<std::string, double> &values) {
    const auto it = values.find("strength");
    if (it == values.end()) return 100.0;
    if (it->second == 0.0) return 0.0;
    return it->second;
}

bool falsyList(const std::optional<std::vector<double>> &values) { return !values || values->empty(); }

double fxAt(const std::vector<double> &fx, std::size_t index) {
    if (index >= fx.size()) fail("lc_render_b: fx is shorter than render_display reads");
    return fx[index];
}

cv::Mat channel0(const cv::Mat &lab) {
    cv::Mat ell(lab.rows, lab.cols, lab.depth() == CV_64F ? CV_64FC1 : CV_32FC1);
    if (lab.type() == CV_32FC3) {
        for (int y = 0; y < lab.rows; ++y) {
            const cv::Vec3f *src = lab.ptr<cv::Vec3f>(y);
            float *dst = ell.ptr<float>(y);
            for (int x = 0; x < lab.cols; ++x) dst[x] = src[x][0];
        }
    } else {
        for (int y = 0; y < lab.rows; ++y) {
            const cv::Vec3d *src = lab.ptr<cv::Vec3d>(y);
            double *dst = ell.ptr<double>(y);
            for (int x = 0; x < lab.cols; ++x) dst[x] = src[x][0];
        }
    }
    return ell;
}

}  // namespace

cv::Mat applyLut(const cv::Mat &lut, const cv::Mat &luminance) {
    requirePlane(luminance, CV_32FC1, "lc_render_b: luminance must be CV_32FC1");
    if (lut.type() != CV_32FC1 || lut.total() < static_cast<std::size_t>(kLutN))
        fail("lc_render_b: lut must be float32 and at least 4096 long");
    std::vector<float> table(static_cast<std::size_t>(kLutN));
    std::size_t filled = 0;
    for (int y = 0; y < lut.rows && filled < table.size(); ++y) {
        const float *row = lut.ptr<float>(y);
        const int count = lut.cols * lut.channels();
        for (int x = 0; x < count && filled < table.size(); ++x) table[filled++] = row[x];
    }
    const float floorV = static_cast<float>(kGrey * std::ldexp(1.0, -14));
    const float minEv = f32(kLutMinEv);
    const float span = f32(kLutMaxEv - kLutMinEv);
    const float last = f32(kLutN - 1);
    cv::Mat out(luminance.rows, luminance.cols, CV_32FC1);
    for (int y = 0; y < luminance.rows; ++y) {
        const float *src = luminance.ptr<float>(y);
        float *dst = out.ptr<float>(y);
        for (int x = 0; x < luminance.cols; ++x) {
            const float ev = std::log2(nanMax(src[x], f32(1e-12)) / f32(kGrey));
            const bool below = ev < minEv;
            float position = (ev - minEv) / span;
            position = clipF(position, 0.f, 1.f);
            position = position * last;
            if (std::isnan(position)) fail("lc_render_b: apply_lut position is NaN");
            int index = static_cast<int>(position);
            if (index > kLutN - 2) index = kLutN - 2;
            if (index < 0) index = 0;
            const float frac = static_cast<float>(static_cast<double>(position) - static_cast<double>(index));
            const float v0 = table[static_cast<std::size_t>(index)];
            const float v1 = table[static_cast<std::size_t>(index + 1)];
            float value = v0 + (v1 - v0) * frac;
            if (below) value = value * (src[x] / floorV);
            dst[x] = value;
        }
    }
    return out;
}

std::optional<cv::Matx33f> calibrationMatrix(const std::vector<int> *values) {
    if (values == nullptr || values->size() < 7) return std::nullopt;
    const int pairs[3][2] = {{(*values)[1], (*values)[2]}, {(*values)[3], (*values)[4]}, {(*values)[5], (*values)[6]}};
    if (pairs[0][0] == 0 && pairs[0][1] == 0 && pairs[1][0] == 0 && pairs[1][1] == 0 && pairs[2][0] == 0 && pairs[2][1] == 0)
        return std::nullopt;
    cv::Vec3f columns[3];
    for (int index = 0; index < 3; ++index) {
        cv::Mat primary(1, 1, CV_32FC3, cv::Scalar(0, 0, 0));
        primary.at<cv::Vec3f>(0, 0)[index] = 1.f;
        cv::Mat lightSrc;
        cv::Mat chromaSrc;
        cv::Mat hueSrc;
        std::tie(lightSrc, chromaSrc, hueSrc) = labToLch(oklabFrom2020(primary));
        requirePlane(lightSrc, CV_32FC1, "lc_render_b: labToLch light");
        requirePlane(chromaSrc, CV_32FC1, "lc_render_b: labToLch chroma");
        requirePlane(hueSrc, CV_32FC1, "lc_render_b: labToLch hue");
        const int hue = std::max(-100, std::min(100, pairs[index][0]));
        const int sat = std::max(-100, std::min(100, pairs[index][1]));
        const float angle = hueSrc.at<float>(0, 0) + f32((static_cast<double>(hue) / 100.0) * 0.5);
        const float chroma = chromaSrc.at<float>(0, 0) * f32(1.0 + (static_cast<double>(sat) / 100.0) * 0.6);
        cv::Mat light(1, 1, CV_32FC1, cv::Scalar(lightSrc.at<float>(0, 0)));
        cv::Mat chromaPlane(1, 1, CV_32FC1, cv::Scalar(chroma));
        cv::Mat huePlane(1, 1, CV_32FC1, cv::Scalar(angle));
        const cv::Mat back = oklabTo2020(lchToLab(light, chromaPlane, huePlane));
        if (back.type() != CV_32FC3) fail("lc_render_b: oklabTo2020 of a primary must be CV_32FC3");
        columns[index] = back.at<cv::Vec3f>(0, 0);
    }
    double matrix[3][3];
    for (int c = 0; c < 3; ++c)
        for (int r = 0; r < 3; ++r) matrix[r][c] = static_cast<double>(columns[c][r]);
    const std::array<double, 3> scale = solveOnes(matrix);
    cv::Matx33f out;
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) out(r, c) = static_cast<float>(matrix[r][c] * scale[static_cast<std::size_t>(c)]);
    }
    return out;
}

cv::Mat luma2020(const cv::Mat &rgb) {
    requireRgb(rgb);
    cv::Mat out(rgb.rows, rgb.cols, CV_32FC1);
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3f *src = rgb.ptr<cv::Vec3f>(y);
        float *dst = out.ptr<float>(y);
        for (int x = 0; x < rgb.cols; ++x) dst[x] = luma3(src[x], kLuma2020);
    }
    return out;
}

cv::Mat gamut(const cv::Mat &rgb, const cv::Vec3f &luma) {
    requireRgb(rgb);
    const float coeff[3] = {luma[0], luma[1], luma[2]};
    const float eps = f32(1e-9);
    cv::Mat out(rgb.rows, rgb.cols, CV_32FC3);
    for (int y = 0; y < rgb.rows; ++y) {
        const cv::Vec3f *src = rgb.ptr<cv::Vec3f>(y);
        cv::Vec3f *dst = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < rgb.cols; ++x) {
            float yy = src[x][0] * coeff[0];
            yy = yy + src[x][1] * coeff[1];
            yy = yy + src[x][2] * coeff[2];
            yy = clipF(yy, 0.f, 1.f);
            float scale = 1.f;
            for (int c = 0; c < 3; ++c) {
                const float value = src[x][c];
                if (value < 0.f) scale = nanMin(scale, yy / nanMax(yy - value, eps));
                if (value > 1.f) scale = nanMin(scale, (1.f - yy) / nanMax(value - yy, eps));
            }
            for (int c = 0; c < 3; ++c) dst[x][c] = yy + (src[x][c] - yy) * scale;
        }
    }
    return out;
}

double slider(const std::map<std::string, double> &values, const std::string &name, double scale) {
    const auto it = values.find(name);
    double raw = 0.0;
    if (it != values.end() && it->second != 0.0) raw = it->second;
    return raw * scale;
}

namespace {

void applyHsl(cv::Mat &light, cv::Mat &chroma, cv::Mat &hue, const HslMap &hsl) {
    const cv::Mat weights = bandWeights(hue);
    if (weights.type() != CV_32FC(8) || weights.rows != hue.rows || weights.cols != hue.cols)
        fail("lc_render_b: bandWeights must return CV_32FC(8) of the same HxW");
    cv::Mat hueShift = planeLike(hue, 0.f);
    cv::Mat satShift = planeLike(hue, 0.f);
    cv::Mat lumShift = planeLike(hue, 0.f);
    for (int index = 0; index < 8; ++index) {
        const auto row = hsl.find(kMixer[index]);
        if (row == hsl.end() || row->second.empty()) continue;
        if (row->second.size() < 3) fail("lc_render_b: hsl row needs 3 values");
        const float hueK = f32((row->second[0] / 100.0) * 0.5);
        const float satK = f32(row->second[1] / 100.0);
        const float lumK = f32((row->second[2] / 100.0) * 0.18);
        for (int y = 0; y < hue.rows; ++y) {
            const cv::Vec<float, 8> *w = weights.ptr<cv::Vec<float, 8>>(y);
            float *hs = hueShift.ptr<float>(y);
            float *ss = satShift.ptr<float>(y);
            float *ls = lumShift.ptr<float>(y);
            for (int x = 0; x < hue.cols; ++x) {
                const float weight = w[x][index];
                hs[x] = hs[x] + weight * hueK;
                ss[x] = ss[x] + weight * satK;
                ls[x] = ls[x] + weight * lumK;
            }
        }
    }
    for (int y = 0; y < hue.rows; ++y) {
        float *l = light.ptr<float>(y);
        float *c = chroma.ptr<float>(y);
        float *h = hue.ptr<float>(y);
        const float *hs = hueShift.ptr<float>(y);
        const float *ss = satShift.ptr<float>(y);
        const float *ls = lumShift.ptr<float>(y);
        for (int x = 0; x < hue.cols; ++x) {
            const float weight = nanMin(c[x] / f32(0.12), 1.f);
            h[x] = h[x] + hs[x] * weight;
            c[x] = c[x] * nanMax(1.f + ss[x], 0.f);
            float lift = ls[x] * weight;
            lift = lift * std::sqrt(nanMax(l[x], f32(0.05)));
            l[x] = l[x] + lift;
        }
    }
}

void applyVibrance(cv::Mat &chroma, const cv::Mat &hue, double vibrance) {
    cv::Mat skin;
    const bool skinPlane = vibrance > 0.0;
    if (skinPlane) {
        const float skinHue = f32(oklchHue(25.0));
        cv::Mat diff(hue.rows, hue.cols, CV_32FC1);
        for (int y = 0; y < hue.rows; ++y) {
            const float *h = hue.ptr<float>(y);
            float *d = diff.ptr<float>(y);
            for (int x = 0; x < hue.cols; ++x) d[x] = h[x] - skinHue;
        }
        skin = wrap(diff);
        requirePlane(skin, CV_32FC1, "lc_render_b: wrap must return CV_32FC1");
    }
    const float vib = f32(vibrance);
    for (int y = 0; y < chroma.rows; ++y) {
        float *c = chroma.ptr<float>(y);
        const float *s = skinPlane ? skin.ptr<float>(y) : nullptr;
        for (int x = 0; x < chroma.cols; ++x) {
            const float low = 1.f - clipF(c[x] / f32(0.22), 0.f, 1.f);
            float skinK = 1.f;
            if (skinPlane) {
                float d = s[x] / f32(0.35);
                d = d * d;
                skinK = 1.f - f32(0.6) * std::exp(-d);
            }
            float term = vib * low;
            term = term * low;
            term = term * skinK;
            term = term * f32(1.2);
            c[x] = c[x] * nanMax(1.f + term, 0.f);
        }
    }
}

void applySaturation(cv::Mat &chroma, double saturation) {
    const double factor = nanMaxD(1.0 + saturation, 0.0);
    cv::Mat wide;
    chroma.convertTo(wide, CV_64F);
    for (int y = 0; y < wide.rows; ++y) {
        double *row = wide.ptr<double>(y);
        for (int x = 0; x < wide.cols; ++x) row[x] = row[x] * factor;
    }
    chroma = wide;
}

void clampChroma(cv::Mat &chroma) {
    if (chroma.type() == CV_32FC1) {
        for (int y = 0; y < chroma.rows; ++y) {
            float *row = chroma.ptr<float>(y);
            for (int x = 0; x < chroma.cols; ++x) row[x] = nanMax(row[x], 0.f);
        }
        return;
    }
    for (int y = 0; y < chroma.rows; ++y) {
        double *row = chroma.ptr<double>(y);
        for (int x = 0; x < chroma.cols; ++x) row[x] = nanMaxD(row[x], 0.0);
    }
}

template <typename MaskT, typename LabT>
void addWheel(cv::Mat &lab, const cv::Mat &mask, double cosTerm, double sinTerm, double lumCoef) {
    for (int y = 0; y < lab.rows; ++y) {
        LabT *pixels = lab.ptr<LabT>(y);
        const MaskT *m = mask.ptr<MaskT>(y);
        for (int x = 0; x < lab.cols; ++x) {
            if constexpr (std::is_same<LabT, cv::Vec3f>::value) {
                const double widened = static_cast<double>(m[x]);
                pixels[x][1] = pixels[x][1] + static_cast<float>(cosTerm * widened);
                pixels[x][2] = pixels[x][2] + static_cast<float>(sinTerm * widened);
                pixels[x][0] = pixels[x][0] + static_cast<float>(lumCoef) * m[x];
            } else {
                pixels[x][1] = pixels[x][1] + cosTerm * m[x];
                pixels[x][2] = pixels[x][2] + sinTerm * m[x];
                pixels[x][0] = pixels[x][0] + lumCoef * m[x];
            }
        }
    }
}

template <typename T>
cv::Mat onesLike(const cv::Mat &like) {
    cv::Mat out(like.rows, like.cols, like.type());
    out.setTo(static_cast<T>(1));
    return out;
}

template <typename T>
void complementMasks(const cv::Mat &shadow, const cv::Mat &highlight, cv::Mat &mid) {
    mid.create(shadow.rows, shadow.cols, shadow.type());
    for (int y = 0; y < shadow.rows; ++y) {
        const T *s = shadow.ptr<T>(y);
        const T *h = highlight.ptr<T>(y);
        T *m = mid.ptr<T>(y);
        for (int x = 0; x < shadow.cols; ++x) {
            const T gap = static_cast<T>(1) - s[x] - h[x];
            if constexpr (std::is_same<T, float>::value) m[x] = nanMax(gap, 0.f);
            else m[x] = nanMaxD(gap, 0.0);
        }
    }
}

void applyWheels(cv::Mat &lab, const Wheels &wheels) {
    bool usable = false;
    for (const char *name : {"shadows", "midtones", "highlights", "global"}) {
        const auto row = wheels.regions.find(name);
        if (row != wheels.regions.end() && !row->second.empty()) usable = true;
    }
    if (!usable) return;
    const double blend = std::max(0.0, std::min(100.0, wheels.blend.value_or(50.0))) / 100.0;
    const double balance = std::max(-100.0, std::min(100.0, wheels.balance.value_or(0.0))) / 100.0;
    const double pivot = 0.5 - balance * 0.25;
    const double width = 0.15 + blend * 0.5;
    const cv::Mat ell = channel0(lab);
    cv::Mat shadow = smooth(pivot - width, pivot + width * 0.25, ell).clone();
    if (shadow.type() != ell.type() || shadow.rows != ell.rows || shadow.cols != ell.cols)
        fail("lc_render_b: smooth must keep the L plane's dtype and HxW");
    if (shadow.type() == CV_32FC1) {
        for (int y = 0; y < shadow.rows; ++y) {
            float *row = shadow.ptr<float>(y);
            for (int x = 0; x < shadow.cols; ++x) row[x] = 1.f - row[x];
        }
    } else if (shadow.type() == CV_64FC1) {
        for (int y = 0; y < shadow.rows; ++y) {
            double *row = shadow.ptr<double>(y);
            for (int x = 0; x < shadow.cols; ++x) row[x] = 1.0 - row[x];
        }
    } else {
        fail("lc_render_b: smooth dtype");
    }
    const cv::Mat highlight = smooth(pivot - width * 0.25, pivot + width, ell);
    if (highlight.type() != shadow.type()) fail("lc_render_b: smooth dtype");
    cv::Mat mid;
    cv::Mat global;
    if (shadow.type() == CV_32FC1) {
        complementMasks<float>(shadow, highlight, mid);
        global = onesLike<float>(shadow);
    } else {
        complementMasks<double>(shadow, highlight, mid);
        global = onesLike<double>(shadow);
    }
    const cv::Mat *masks[4] = {&shadow, &mid, &highlight, &global};
    const char *names[4] = {"shadows", "midtones", "highlights", "global"};
    for (int i = 0; i < 4; ++i) {
        const auto row = wheels.regions.find(names[i]);
        if (row == wheels.regions.end() || row->second.empty()) continue;
        if (row->second.size() < 3) fail("lc_render_b: wheel row needs 3 values");
        const double angle = oklchHue(row->second[0]);
        const double amount = (row->second[1] / 100.0) * 0.09;
        const double lumCoef = (row->second[2] / 100.0) * 0.12;
        const double cosTerm = amount * std::cos(angle);
        const double sinTerm = amount * std::sin(angle);
        if (lab.type() == CV_32FC3) addWheel<float, cv::Vec3f>(lab, *masks[i], cosTerm, sinTerm, lumCoef);
        else addWheel<double, cv::Vec3d>(lab, *masks[i], cosTerm, sinTerm, lumCoef);
    }
}

}  // namespace

cv::Mat color(const cv::Mat &rgb, double vibrance, double saturation, const HslMap *hsl, const Wheels *wheels) {
    requireRgb(rgb);
    const cv::Mat lab0 = oklabFrom2020(rgb);
    if (lab0.type() != CV_32FC3) fail("lc_render_b: oklabFrom2020 must return CV_32FC3");
    cv::Mat light;
    cv::Mat chroma;
    cv::Mat hue;
    std::tie(light, chroma, hue) = labToLch(lab0);
    requirePlane(light, CV_32FC1, "lc_render_b: labToLch light");
    requirePlane(chroma, CV_32FC1, "lc_render_b: labToLch chroma");
    requirePlane(hue, CV_32FC1, "lc_render_b: labToLch hue");
    light = light.clone();
    chroma = chroma.clone();
    hue = hue.clone();
    if (hsl && !hsl->empty()) applyHsl(light, chroma, hue, *hsl);
    if (vibrance != 0.0) applyVibrance(chroma, hue, vibrance);
    if (saturation != 0.0) applySaturation(chroma, saturation);
    clampChroma(chroma);
    cv::Mat lab = lchToLab(light, chroma, hue);
    if (lab.type() != CV_32FC3 && lab.type() != CV_64FC3) fail("lc_render_b: lchToLab dtype");
    if (wheels && !wheels->regions.empty()) applyWheels(lab, *wheels);
    const cv::Mat out = oklabTo2020(lab);
    if (out.type() != CV_32FC3) fail("lc_render_b: oklabTo2020 must return CV_32FC3");
    return out;
}

cv::Mat vignette(const cv::Mat &rgb, double amount, double mid, double roundness, double feather, double highlights,
                 const CropBox *frame) {
    requireRgb(rgb);
    if (amount == 0.0) return rgb;
    const int height = rgb.rows;
    const int width = rgb.cols;
    int left = 0;
    int top = 0;
    int right = width;
    int bottom = height;
    if (frame) {
        left = frame->left;
        top = frame->top;
        right = frame->right;
        bottom = frame->bottom;
    }
    const int spanX = std::max(right - left, 1);
    const int spanY = std::max(bottom - top, 1);
    const double centerX = (static_cast<double>(left) + static_cast<double>(right)) / 2.0;
    const double centerY = (static_cast<double>(top) + static_cast<double>(bottom)) / 2.0;
    const double halfX = static_cast<double>(spanX) / 2.0;
    const double halfY = static_cast<double>(spanY) / 2.0;
    const double aspect = static_cast<double>(spanX) / static_cast<double>(spanY);
    roundness = std::max(-1.0, std::min(1.0, roundness));
    const double aspectMix = (roundness + 1.0) / 2.0;
    const double power = roundness >= 0.0 ? 2.0 : 2.0 + (-roundness) * 6.0;
    const double sx = 1.0 + (aspect - 1.0) * aspectMix;
    const double sy = 1.0 + (1.0 / aspect - 1.0) * aspectMix;
    const double axScale = std::max(sx, 1.0) / std::max(sx, sy);
    const double ayScale = std::max(sy, 1.0) / std::max(sx, sy);
    const double start = 0.15 + mid * 0.95;
    const double widthFall = 0.05 + feather * 1.1;
    cv::Mat dist(height, width, CV_32FC1);
    for (int y = 0; y < height; ++y) {
        float *row = dist.ptr<float>(y);
        const double v = ((static_cast<double>(y) + 0.5) - centerY) / halfY;
        const double ay = std::fabs(v * ayScale);
        for (int x = 0; x < width; ++x) {
            const double u = ((static_cast<double>(x) + 0.5) - centerX) / halfX;
            const double ax = std::fabs(u * axScale);
            double radius;
            if (power == 2.0) {
                const double ax2 = std::fabs(ax) * std::fabs(ax);
                const double ay2 = std::fabs(ay) * std::fabs(ay);
                radius = std::sqrt(ax2 + ay2);
            } else {
                const double acc = std::pow(std::fabs(ax), power) + std::pow(std::fabs(ay), power);
                radius = std::pow(acc, 1.0 / power);
            }
            row[x] = static_cast<float>(radius);
        }
    }
    const cv::Mat weight = smooth(start, start + widthFall, dist);
    requirePlane(weight, CV_32FC1, "lc_render_b: smooth(dist) must be CV_32FC1");
    cv::Mat out(height, width, CV_32FC3);
    if (amount < 0.0) {
        const cv::Mat lum = luma2020(rgb);
        cv::Mat lumC(height, width, CV_32FC1);
        for (int y = 0; y < height; ++y) {
            const float *src = lum.ptr<float>(y);
            float *dst = lumC.ptr<float>(y);
            for (int x = 0; x < width; ++x) dst[x] = clipF(src[x], 0.f, 1.f);
        }
        const cv::Mat protect = smooth(0.4, 1.0, lumC);
        requirePlane(protect, CV_32FC1, "lc_render_b: smooth(lum) must be CV_32FC1");
        const float amountF = f32(amount);
        const float highF = f32(highlights);
        for (int y = 0; y < height; ++y) {
            const cv::Vec3f *src = rgb.ptr<cv::Vec3f>(y);
            cv::Vec3f *dst = out.ptr<cv::Vec3f>(y);
            const float *w = weight.ptr<float>(y);
            const float *p = protect.ptr<float>(y);
            for (int x = 0; x < width; ++x) {
                float factor = 1.f + amountF * w[x];
                float lift = (1.f - factor) * highF;
                lift = lift * p[x];
                factor = factor + lift;
                for (int c = 0; c < 3; ++c) dst[x][c] = src[x][c] * factor;
            }
        }
        return out;
    }
    const float amountF = f32(amount);
    for (int y = 0; y < height; ++y) {
        const cv::Vec3f *src = rgb.ptr<cv::Vec3f>(y);
        cv::Vec3f *dst = out.ptr<cv::Vec3f>(y);
        const float *w = weight.ptr<float>(y);
        for (int x = 0; x < width; ++x) {
            float gain = amountF * w[x];
            gain = gain * f32(0.85);
            for (int c = 0; c < 3; ++c) {
                const float toward = (1.f - src[x][c]) * gain;
                dst[x][c] = src[x][c] + toward;
            }
        }
    }
    return out;
}

cv::Mat grain(const cv::Mat &encoded, double amount, double size, double rough) {
    requireRgb(encoded);
    if (amount <= 0.0) return encoded;
    const int height = encoded.rows;
    const int width = encoded.cols;
    const int longEdge = std::max(width, height);
    const double cell = std::max(0.6, (0.0006 + size * 0.0024) * static_cast<double>(longEdge));
    const double scale = static_cast<double>(longEdge) / cell;
    const float scaleF = f32(scale);
    const float octave = f32(2.3);
    const float mixA = f32(1.0 - rough * 0.5);
    const float roughF = f32(rough);
    const float mixB = f32(0.7);
    const float amp = f32(amount * 0.13);
    const float kR = f32(0.2126);
    const float kG = f32(0.7152);
    const float kB = f32(0.0722);
    const float edge = static_cast<float>(longEdge);
    cv::Mat out(height, width, CV_32FC3);
    for (int y = 0; y < height; ++y) {
        const cv::Vec3f *src = encoded.ptr<cv::Vec3f>(y);
        cv::Vec3f *dst = out.ptr<cv::Vec3f>(y);
        const float gy = (static_cast<float>(y) + 0.5f) / edge;
        const float gy1 = gy * scaleF;
        const float gy2 = gy1 * octave;
        for (int x = 0; x < width; ++x) {
            const float gx = (static_cast<float>(x) + 0.5f) / edge;
            const float gx1 = gx * scaleF;
            const float gx2 = gx1 * octave;
            float speckle = valueNoise(gx1, gy1, 1u);
            const float fine = valueNoise(gx2, gy2, 0x55u);
            speckle = speckle * mixA;
            float second = fine * roughF;
            second = second * mixB;
            speckle = speckle + second;
            float lum = src[x][0] * kR;
            lum = lum + src[x][1] * kG;
            lum = lum + src[x][2] * kB;
            // 0.35 + 2.6 * lum * (1 - lum), left to right.
            float bell = f32(2.6) * lum;
            bell = bell * (1.f - lum);
            bell = f32(0.35) + bell;
            float add = amp * speckle;
            add = add * bell;
            for (int c = 0; c < 3; ++c) dst[x][c] = src[x][c] + add;
        }
    }
    return out;
}

namespace {

cv::Mat logLuminance(const cv::Mat &linear) {
    const cv::Mat lum = luma2020(linear);
    cv::Mat out(linear.rows, linear.cols, CV_32FC1);
    for (int y = 0; y < linear.rows; ++y) {
        const float *src = lum.ptr<float>(y);
        float *dst = out.ptr<float>(y);
        for (int x = 0; x < linear.cols; ++x) dst[x] = std::log2(nanMax(src[x], f32(1e-7)) / f32(kGrey));
    }
    return out;
}

void addHighlightShadow(cv::Mat &delta, const cv::Mat &base, double shadows, double highlights) {
    const cv::Mat shadowW = smooth(-4.8, 0.3, base);
    const cv::Mat highW = smooth(-1.0, 2.8, base);
    requirePlane(shadowW, CV_32FC1, "lc_render_b: smooth(base) must be CV_32FC1");
    requirePlane(highW, CV_32FC1, "lc_render_b: smooth(base) must be CV_32FC1");
    if (shadowW.size() != delta.size() || highW.size() != delta.size() || base.size() != delta.size())
        fail("lc_render_b: highlight/shadow planes must match delta");
    const float shK = f32(shadows * 1.7);
    const float hiK = f32(highlights * 1.7);
    for (int y = 0; y < delta.rows; ++y) {
        float *d = delta.ptr<float>(y);
        const float *s = shadowW.ptr<float>(y);
        const float *h = highW.ptr<float>(y);
        for (int x = 0; x < delta.cols; ++x) {
            const float sw = 1.f - s[x];
            const float hw = h[x];
            float left = shK * sw;
            left = left * std::sqrt(nanMax(sw, 0.f));
            const float right = hiK * hw;
            d[x] = d[x] + (left + right);
        }
    }
}

void addClarity(cv::Mat &delta, const cv::Mat &logL, const cv::Mat &blurred, const cv::Mat &base, double clarity) {
    cv::Mat midL = planeLike(logL, 0.f);
    for (int y = 0; y < logL.rows; ++y) {
        const float *b = base.ptr<float>(y);
        float *m = midL.ptr<float>(y);
        for (int x = 0; x < logL.cols; ++x) {
            const float t = b[x] / f32(3.2);
            m[x] = std::exp(-(t * t));
        }
    }
    if (blurred.size() != delta.size() || base.size() != delta.size()) fail("lc_render_b: clarity planes must match delta");
    const float k = f32(clarity * 0.85);
    for (int y = 0; y < delta.rows; ++y) {
        float *d = delta.ptr<float>(y);
        const float *l = logL.ptr<float>(y);
        const float *b = blurred.ptr<float>(y);
        const float *m = midL.ptr<float>(y);
        for (int x = 0; x < delta.cols; ++x) {
            const float local = clipF(l[x] - b[x], f32(-2.5), f32(2.5));
            const float mix = f32(0.35) + f32(0.65) * m[x];
            float add = k * local;
            add = add * mix;
            d[x] = d[x] + add;
        }
    }
}

void addTexture(cv::Mat &delta, const cv::Mat &logL, const cv::Mat &fine, double texture, double sharpen) {
    cv::Mat absLocal = planeLike(logL, 0.f);
    for (int y = 0; y < logL.rows; ++y) {
        const float *l = logL.ptr<float>(y);
        const float *f = fine.ptr<float>(y);
        float *a = absLocal.ptr<float>(y);
        for (int x = 0; x < logL.cols; ++x) a[x] = std::fabs(l[x] - f[x]);
    }
    const cv::Mat smoothAbs = smooth(0.4, 1.6, absLocal);
    requirePlane(smoothAbs, CV_32FC1, "lc_render_b: smooth(|local|) must be CV_32FC1");
    if (fine.size() != delta.size() || smoothAbs.size() != delta.size()) fail("lc_render_b: texture planes must match delta");
    const float texK = f32(texture * 1.1);
    const float shK = f32(sharpen * 1.3);
    const bool doSharpen = sharpen != 0.0;
    for (int y = 0; y < delta.rows; ++y) {
        float *d = delta.ptr<float>(y);
        const float *l = logL.ptr<float>(y);
        const float *f = fine.ptr<float>(y);
        const float *s = smoothAbs.ptr<float>(y);
        for (int x = 0; x < delta.cols; ++x) {
            const float local = l[x] - f[x];
            const float tame = 1.f - f32(0.6) * s[x];
            float add = texK * clipF(local, f32(-1.0), f32(1.0));
            add = add * tame;
            d[x] = d[x] + add;
            if (doSharpen) d[x] = d[x] + shK * clipF(local, f32(-0.8), f32(0.8));
        }
    }
}

void scaleByExp2(cv::Mat &linear, const cv::Mat &delta) {
    for (int y = 0; y < linear.rows; ++y) {
        cv::Vec3f *row = linear.ptr<cv::Vec3f>(y);
        const float *d = delta.ptr<float>(y);
        for (int x = 0; x < linear.cols; ++x) {
            const float gain = std::exp2(d[x]);
            for (int c = 0; c < 3; ++c) row[x][c] = clipMinF(row[x][c] * gain, 0.f);
        }
    }
}

cv::Mat matrix33(const cv::Matx33f &matrix) {
    cv::Mat out(3, 3, CV_32F);
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) out.at<float>(r, c) = matrix(r, c);
    return out;
}

void applyTone(cv::Mat &linear, double contrast, double whites, double blacks) {
    const cv::Mat lut = displayToneLut(contrast, whites, blacks);
    if (lut.type() != CV_32FC1 || lut.total() != static_cast<std::size_t>(kLutN))
        fail("lc_render_b: displayToneLut must return 4096 float32 values");
    const cv::Mat lum = luma2020(linear);
    cv::Mat lumClamped(linear.rows, linear.cols, CV_32FC1);
    for (int y = 0; y < linear.rows; ++y) {
        const float *src = lum.ptr<float>(y);
        float *dst = lumClamped.ptr<float>(y);
        for (int x = 0; x < linear.cols; ++x) dst[x] = nanMax(src[x], 0.f);
    }
    const cv::Mat mapped = applyLut(lut, lumClamped);
    const float eps = f32(1e-8);
    for (int y = 0; y < linear.rows; ++y) {
        cv::Vec3f *row = linear.ptr<cv::Vec3f>(y);
        const float *l = lumClamped.ptr<float>(y);
        const float *m = mapped.ptr<float>(y);
        for (int x = 0; x < linear.cols; ++x) {
            if (!(l[x] > eps)) {
                row[x] = cv::Vec3f(0.f, 0.f, 0.f);
                continue;
            }
            const float ratio = m[x] / nanMax(l[x], eps);
            for (int c = 0; c < 3; ++c) row[x][c] = row[x][c] * ratio;
        }
    }
}

cv::Mat clip01(const cv::Mat &encoded) {
    cv::Mat out(encoded.rows, encoded.cols, CV_32FC3);
    for (int y = 0; y < encoded.rows; ++y) {
        const cv::Vec3f *src = encoded.ptr<cv::Vec3f>(y);
        cv::Vec3f *dst = out.ptr<cv::Vec3f>(y);
        for (int x = 0; x < encoded.cols; ++x)
            for (int c = 0; c < 3; ++c) dst[x][c] = clipF(src[x][c], 0.f, 1.f);
    }
    return out;
}

}  // namespace

cv::Mat renderDisplay(const cv::Mat &rgb, const std::map<std::string, double> &values,
                      const std::map<std::string, CurvePoints> &curves, const LcSpec &spec, const CropBox *frame) {
    requireRgb(rgb);
    const double scale = strengthOf(values) / 100.0;
    cv::Mat linear = mul(srgbToRec(), srgbToLinear(rgb));
    if (linear.type() != CV_32FC3) fail("lc_render_b: mul(srgbToRec) must return CV_32FC3");
    linear = linear.clone();
    const double warmth = slider(values, "warmth", scale) / 100.0;
    const double tint = slider(values, "tint", scale) / 100.0;
    if (warmth != 0.0 || tint != 0.0) {
        const float gains[3] = {f32(std::pow(2.0, warmth * 0.7)), f32(std::pow(2.0, -tint * 0.5)),
                                f32(std::pow(2.0, -warmth * 0.7))};
        const cv::Mat y0 = luma2020(linear);
        for (int y = 0; y < linear.rows; ++y) {
            cv::Vec3f *row = linear.ptr<cv::Vec3f>(y);
            for (int x = 0; x < linear.cols; ++x)
                for (int c = 0; c < 3; ++c) row[x][c] = clipMinF(row[x][c] * gains[c], 0.f);
        }
        const cv::Mat y1 = luma2020(linear);
        for (int y = 0; y < linear.rows; ++y) {
            cv::Vec3f *row = linear.ptr<cv::Vec3f>(y);
            const float *a = y0.ptr<float>(y);
            const float *b = y1.ptr<float>(y);
            for (int x = 0; x < linear.cols; ++x) {
                const float ratio = a[x] / nanMax(b[x], f32(1e-9));
                for (int c = 0; c < 3; ++c) row[x][c] = row[x][c] * ratio;
            }
        }
    }
    const double exposure = slider(values, "exposure", scale) / 20.0;
    if (exposure != 0.0) {
        const float gain = f32(std::pow(2.0, exposure));
        for (int y = 0; y < linear.rows; ++y) {
            cv::Vec3f *row = linear.ptr<cv::Vec3f>(y);
            for (int x = 0; x < linear.cols; ++x)
                for (int c = 0; c < 3; ++c) row[x][c] = clipMinF(row[x][c] * gain, 0.f);
        }
    }

    const int height = linear.rows;
    const int width = linear.cols;
    const int longEdge = std::max(std::max(width, height), 1);
    const double dehaze = slider(values, "dehaze", scale) / 100.0;
    if (dehaze != 0.0) {
        cv::Mat darkSrc(height, width, CV_32FC1);
        for (int y = 0; y < height; ++y) {
            const cv::Vec3f *row = linear.ptr<cv::Vec3f>(y);
            float *dst = darkSrc.ptr<float>(y);
            for (int x = 0; x < width; ++x) dst[x] = minChannel(row[x]);
        }
        const cv::Mat dark = blur(darkSrc, std::max(1.0, 0.02 * static_cast<double>(longEdge)));
        requirePlane(dark, CV_32FC1, "lc_render_b: blur(min) must be CV_32FC1");
        if (dark.rows != height || dark.cols != width) fail("lc_render_b: blur(min) changed the HxW");
        const float q = quantile995(everySeventh(dark));
        const double air = nanMaxD(static_cast<double>(q), 0.05);
        const float denom = f32(nanMaxD(air, 1e-6));
        const float airF = f32(air);
        if (dehaze > 0.0) {
            const float veilK = f32(0.95 * std::min(dehaze, 1.0));
            const float floorT = f32(0.12);
            for (int y = 0; y < height; ++y) {
                cv::Vec3f *row = linear.ptr<cv::Vec3f>(y);
                const float *d = dark.ptr<float>(y);
                const float *mn = darkSrc.ptr<float>(y);
                for (int x = 0; x < width; ++x) {
                    const float veil = clipF(nanMin(d[x] / denom, mn[x] / denom), 0.f, 1.f);
                    const float transmission = nanMax(1.f - veilK * veil, floorT);
                    const float sub = airF * (1.f - transmission);
                    for (int c = 0; c < 3; ++c) row[x][c] = clipMinF((row[x][c] - sub) / transmission, 0.f);
                }
            }
        } else {
            const float amountK = f32(std::min(-dehaze, 1.0) * 0.7);
            const float lift = f32(air * 0.9);
            for (int y = 0; y < height; ++y) {
                cv::Vec3f *row = linear.ptr<cv::Vec3f>(y);
                const float *d = dark.ptr<float>(y);
                const float *mn = darkSrc.ptr<float>(y);
                for (int x = 0; x < width; ++x) {
                    const float veil = clipF(nanMin(d[x] / denom, mn[x] / denom), 0.f, 1.f);
                    const float amount = amountK * (f32(0.35) + f32(0.65) * veil);
                    for (int c = 0; c < 3; ++c) {
                        const float toward = (lift - row[x][c]) * amount;
                        row[x][c] = row[x][c] + toward;
                    }
                }
            }
        }
    }

    const cv::Mat logL = logLuminance(linear);
    const double highlights = slider(values, "highlights", scale) / 100.0;
    const double shadows = slider(values, "shadows", scale) / 100.0;
    const double clarity = slider(values, "clarity", scale) / 100.0;
    const double texture = slider(values, "texture", scale) / 100.0;
    double detail0 = 0.0;
    if (!falsyList(spec.detail)) detail0 = (*spec.detail)[0];
    const double sharpen = detail0 / 150.0 * scale;
    cv::Mat delta = cv::Mat::zeros(height, width, CV_32FC1);
    cv::Mat base;
    bool haveBase = false;
    if (highlights != 0.0 || shadows != 0.0) {
        base = guided(logL, std::max(1.0, 0.015 * static_cast<double>(longEdge)), kBaseEps);
        requirePlane(base, CV_32FC1, "lc_render_b: guided(base) must be CV_32FC1");
        haveBase = true;
        addHighlightShadow(delta, base, shadows, highlights);
    }
    if (clarity != 0.0) {
        const cv::Mat blurred = guided(logL, std::max(1.0, 0.012 * static_cast<double>(longEdge)), kClarityEps);
        requirePlane(blurred, CV_32FC1, "lc_render_b: guided(clarity) must be CV_32FC1");
        if (!haveBase) {
            base = guided(logL, std::max(1.0, 0.015 * static_cast<double>(longEdge)), kBaseEps);
            requirePlane(base, CV_32FC1, "lc_render_b: guided(base) must be CV_32FC1");
            haveBase = true;
        }
        addClarity(delta, logL, blurred, base, clarity);
    }
    if (texture != 0.0 || sharpen != 0.0) {
        const cv::Mat fine = blur(logL, std::max(0.6, 0.0018 * static_cast<double>(longEdge)));
        requirePlane(fine, CV_32FC1, "lc_render_b: blur(log) must be CV_32FC1");
        addTexture(delta, logL, fine, texture, sharpen);
    }
    if (anyNonZero(delta)) scaleByExp2(linear, delta);

    if (spec.cal && !spec.cal->empty()) {
        std::vector<int> rounded;
        rounded.reserve(spec.cal->size());
        for (double value : *spec.cal) {
            // int(round(v * scale)): pyjson pyRound(x, 0) is round(x, 0) → float, then int() truncates.
            const double rounded64 = pyRound(value * scale, 0);
            if (!std::isfinite(rounded64)) fail("lc_render_b: round(calibration) is not finite");
            const double asInt = std::trunc(rounded64);
            if (asInt < static_cast<double>(std::numeric_limits<int>::min()) ||
                asInt > static_cast<double>(std::numeric_limits<int>::max()))
                fail("lc_render_b: rounded calibration value does not fit in int");
            rounded.push_back(static_cast<int>(asInt));
        }
        const std::optional<cv::Matx33f> matrix = calibrationMatrix(&rounded);
        if (matrix) {
            linear = mul(matrix33(*matrix), linear);
            if (linear.type() != CV_32FC3) fail("lc_render_b: mul(calibration) must return CV_32FC3");
            linear = linear.clone();
            maxZero(linear);
        }
    }

    const double contrast = slider(values, "contrast", scale);
    const double whites = slider(values, "whites", scale);
    const double blacks = slider(values, "blacks", scale);
    if (contrast != 0.0 || whites != 0.0 || blacks != 0.0) applyTone(linear, contrast, whites, blacks);

    const double vibrance = slider(values, "vibrance", scale) / 100.0;
    const double saturation = slider(values, "saturation", scale) / 100.0;
    std::optional<HslMap> hsl = spec.hsl;
    if (hsl && !hsl->empty() && scale != 1.0) {
        HslMap scaled;
        for (const auto &item : *hsl) {
            std::vector<double> row;
            row.reserve(item.second.size());
            for (double value : item.second) row.push_back(value * scale);
            scaled.emplace(item.first, std::move(row));
        }
        hsl = std::move(scaled);
    }
    std::optional<Wheels> wheels = spec.wheels;
    if (wheels && scale != 1.0) {
        Wheels scaled;
        scaled.blend = wheels->blend;
        scaled.balance = wheels->balance.value_or(0.0) * scale;
        for (const auto &item : wheels->regions) {
            if (item.second.size() < 3) fail("lc_render_b: wheels region row");
            scaled.regions.emplace(item.first, std::vector<double>{item.second[0], item.second[1] * scale, item.second[2] * scale});
        }
        wheels = std::move(scaled);
    }
    const bool wantColor = vibrance != 0.0 || saturation != 0.0 || (hsl && !hsl->empty()) || (wheels && !wheels->regions.empty());
    if (wantColor) {
        linear = color(linear, vibrance, saturation, (hsl && !hsl->empty()) ? &*hsl : nullptr,
                       (wheels && !wheels->regions.empty()) ? &*wheels : nullptr);
    }

    std::vector<double> fx{50.0, 0.0, 50.0, 0.0, 25.0, 50.0};
    if (spec.fx && !spec.fx->empty()) fx = *spec.fx;
    linear = vignette(linear, slider(values, "vignette", scale) / 100.0, fxAt(fx, 0) / 100.0, fxAt(fx, 1) / 100.0,
                      fxAt(fx, 2) / 100.0, fxAt(fx, 3) / 100.0, frame);

    cv::Mat nonneg = linear.clone();
    maxZero(nonneg);
    cv::Mat encoded = linearToSrgb(gamut(mul(recToSrgb(), nonneg), cv::Vec3f(kLumaSrgb[0], kLumaSrgb[1], kLumaSrgb[2])));
    if (encoded.type() != CV_32FC3) fail("lc_render_b: linearToSrgb must return CV_32FC3");
    const std::vector<int> *para = spec.para ? &(*spec.para) : nullptr;
    encoded = applyCurves(encoded, curveTables(curves, para));
    if (encoded.type() != CV_32FC3) fail("lc_render_b: applyCurves must return CV_32FC3");

    const double fade = slider(values, "fade", scale) / 100.0;
    if (fade > 0.0) {
        const double floorD = fade * 0.16;
        const float floorF = f32(floorD);
        const float keep = f32(1.0 - floorD);
        for (int y = 0; y < encoded.rows; ++y) {
            cv::Vec3f *row = encoded.ptr<cv::Vec3f>(y);
            for (int x = 0; x < encoded.cols; ++x)
                for (int c = 0; c < 3; ++c) row[x][c] = floorF + row[x][c] * keep;
        }
    }
    encoded = grain(encoded, std::max(slider(values, "grain", scale), 0.0) / 100.0, fxAt(fx, 4) / 100.0, fxAt(fx, 5) / 100.0);
    return clip01(encoded);
}

}  // namespace fpk::edit
