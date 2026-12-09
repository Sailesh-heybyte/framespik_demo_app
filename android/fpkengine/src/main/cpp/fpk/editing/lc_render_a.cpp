#include "lc_render_a.h"

#if defined(_MSC_VER)
#pragma fp_contract(off)
#elif defined(__clang__) || defined(__GNUC__)
#pragma STDC FP_CONTRACT OFF
#endif

#include <cmath>
#include <stdexcept>
#include <string>

#include <opencv2/imgproc.hpp>

namespace fpk::edit {

namespace {

[[noreturn]] void notPorted(const std::string &why) { throw std::runtime_error("NOT-PORTED: " + why); }

// A Python float used with a float32 array is cast to float32 once (NumPy 2, NEP 50).
constexpr float pyF32(double value) { return static_cast<float>(value); }

constexpr float kF04045 = pyF32(0.04045);
constexpr float kF1292 = pyF32(12.92);
constexpr float kF0055 = pyF32(0.055);
constexpr float kF1055 = pyF32(1.055);
constexpr float kF24 = pyF32(2.4);
constexpr float kF0031308 = pyF32(0.0031308);
constexpr float kEncodeExp = pyF32(1.0 / 2.4);
constexpr float kFPi = pyF32(PI);
constexpr float kFTau = pyF32(TAU);

constexpr double kXyzToLms[9] = {
    0.8189330101, 0.3618667424, -0.1288597137, 0.0329845436, 0.9293118715, 0.0361456387,
    0.0482003018, 0.2643662691, 0.6338517070,
};
constexpr double kLmsToLab[9] = {
    0.2104542553, 0.7936177850, -0.0040720468, 1.9779984951, -2.4285922050, 0.4505937099,
    0.0259040371, 0.7827717662, -0.8086757660,
};

// NumPy remainder: sign follows the divisor. fmod's sign follows the dividend.
template <typename T>
T npyMod(T a, T b) {
    T mod = std::fmod(a, b);
    if (mod != T(0) && ((b < T(0)) != (mod < T(0)))) mod += b;
    return mod;
}

double subMul(double a, double b, double c, double d) {
    double left = a * b;
    double right = c * d;
    return left - right;
}

void invert3(const double *a, double *o) {
    const double c00 = subMul(a[1 * 3 + 1], a[2 * 3 + 2], a[1 * 3 + 2], a[2 * 3 + 1]);
    const double c01 = subMul(a[1 * 3 + 2], a[2 * 3 + 0], a[1 * 3 + 0], a[2 * 3 + 2]);
    const double c02 = subMul(a[1 * 3 + 0], a[2 * 3 + 1], a[1 * 3 + 1], a[2 * 3 + 0]);
    double det = a[0] * c00;
    det = det + a[1] * c01;
    det = det + a[2] * c02;
    if (det == 0.0) throw std::runtime_error("lc_render matrix is singular");
    o[0 * 3 + 0] = c00 / det;
    o[1 * 3 + 0] = c01 / det;
    o[2 * 3 + 0] = c02 / det;
    o[0 * 3 + 1] = subMul(a[0 * 3 + 2], a[2 * 3 + 1], a[0 * 3 + 1], a[2 * 3 + 2]) / det;
    o[1 * 3 + 1] = subMul(a[0 * 3 + 0], a[2 * 3 + 2], a[0 * 3 + 2], a[2 * 3 + 0]) / det;
    o[2 * 3 + 1] = subMul(a[0 * 3 + 1], a[2 * 3 + 0], a[0 * 3 + 0], a[2 * 3 + 1]) / det;
    o[0 * 3 + 2] = subMul(a[0 * 3 + 1], a[1 * 3 + 2], a[0 * 3 + 2], a[1 * 3 + 1]) / det;
    o[1 * 3 + 2] = subMul(a[0 * 3 + 2], a[1 * 3 + 0], a[0 * 3 + 0], a[1 * 3 + 2]) / det;
    o[2 * 3 + 2] = subMul(a[0 * 3 + 0], a[1 * 3 + 1], a[0 * 3 + 1], a[1 * 3 + 0]) / det;
}

void mul3(const double *a, const double *b, double *o) {
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) {
            double s = a[r * 3 + 0] * b[0 * 3 + c];
            s = s + a[r * 3 + 1] * b[1 * 3 + c];
            s = s + a[r * 3 + 2] * b[2 * 3 + c];
            o[r * 3 + c] = s;
        }
    }
}

void castF32(const double *in, float *out) {
    for (int i = 0; i < 9; ++i) out[i] = static_cast<float>(in[i]);
}

void widen(const float *in, double *out) {
    for (int i = 0; i < 9; ++i) out[i] = static_cast<double>(in[i]);
}

std::array<double, 3> xyTriple(double x, double y) {
    if (y == 0.0) throw std::runtime_error("xyXyz: y is 0");
    const double first = x / y;
    const double third = (1.0 - x - y) / y;
    return {first, 1.0, third};
}

void rgbToXyzInto(const std::array<std::pair<double, double>, 3> &primaries, std::pair<double, double> white,
                  double *out) {
    double cols[9];
    for (int c = 0; c < 3; ++c) {
        const std::array<double, 3> column = xyTriple(primaries[static_cast<std::size_t>(c)].first,
                                                      primaries[static_cast<std::size_t>(c)].second);
        cols[0 * 3 + c] = column[0];
        cols[1 * 3 + c] = column[1];
        cols[2 * 3 + c] = column[2];
    }
    const std::array<double, 3> b = xyTriple(white.first, white.second);
    double inv[9];
    invert3(cols, inv);
    double scale[3];
    for (int r = 0; r < 3; ++r) {
        double s = inv[r * 3 + 0] * b[0];
        s = s + inv[r * 3 + 1] * b[1];
        s = s + inv[r * 3 + 2] * b[2];
        scale[r] = s;
    }
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) out[r * 3 + c] = cols[r * 3 + c] * scale[c];
}

cv::Mat mat3d(const double *data) {
    cv::Mat raw(3, 3, CV_64F);
    for (int i = 0; i < 9; ++i) raw.at<double>(i / 3, i % 3) = data[i];
    return raw;
}

// CPython `**` on floats calls libm pow, including `** 2`. A visible pow(x, 2)
// is often rewritten as a multiply, and that product is not the same bits.
#if defined(_MSC_VER)
__declspec(noinline)
#else
__attribute__((noinline))
#endif
double pyPow(double base, double exp) { return std::pow(base, exp); }

struct Store {
    double srgbXyz[9]{};
    double recXyz[9]{};
    double xyzToLms[9]{};
    double lmsToLab[9]{};
    float srgbToRec[9]{};
    float recToSrgb[9]{};
    float toLms[9]{};
    float fromLms[9]{};
    float toLab[9]{};
    float fromLab[9]{};
    std::array<float, 3> luma2020{};
    std::array<float, 3> lumaSrgb{};
    std::array<float, 8> bandHues{};
    double skin = 0.0;
};

void mulPixelF(const float *m, float r, float g, float b, float *o) {
    // float32 @ with 3 columns: s = r*m0; s = s+g*m1; s = s+b*m2. m0, m1, m2 are columns.
    for (int row = 0; row < 3; ++row) {
        float s = r * m[row * 3 + 0];
        s = s + g * m[row * 3 + 1];
        s = s + b * m[row * 3 + 2];
        o[row] = s;
    }
}

void mulPixelD(const double *m, double r, double g, double b, float *o) {
    for (int row = 0; row < 3; ++row) {
        double s = r * m[row * 3 + 0];
        s = s + g * m[row * 3 + 1];
        s = s + b * m[row * 3 + 2];
        o[row] = static_cast<float>(s);
    }
}

float srgbToLinear1(float encoded) {
    float x = encoded;
    if (x < 0.f) x = 0.f;
    else if (x > 1.f) x = 1.f;
    const float straight = x / kF1292;
    const float ratio = (x + kF0055) / kF1055;
    const float curved = std::pow(ratio, kF24);
    return x <= kF04045 ? straight : curved;
}

float srgbToLinear1d(double encoded) {
    double x = encoded;
    if (x < 0.0) x = 0.0;
    else if (x > 1.0) x = 1.0;
    const double straight = x / 12.92;
    const double ratio = (x + 0.055) / 1.055;
    const double curved = pyPow(ratio, 2.4);
    const double picked = x <= 0.04045 ? straight : curved;
    return static_cast<float>(picked);
}

float linearToSrgb1(float linear) {
    const float x = linear < 0.f ? 0.f : linear;
    const float straight = x * kF1292;
    const float scaled = kF1055 * std::pow(x, kEncodeExp);
    const float curved = scaled - kF0055;
    return x <= kF0031308 ? straight : curved;
}

float linearToSrgb1d(double linear) {
    const double x = linear < 0.0 ? 0.0 : linear;
    const double straight = x * 12.92;
    const double scaled = 1.055 * pyPow(x, 1.0 / 2.4);
    const double curved = scaled - 0.055;
    const double picked = x <= 0.0031308 ? straight : curved;
    return static_cast<float>(picked);
}

void hsvToRgb1(double hueDeg, float *rgb) {
    if (!std::isfinite(hueDeg)) notPorted("hsvToRgb hue is not finite");
    const double sector = npyMod(hueDeg, 360.0) / 60.0;
    const double cross = 1.0 - std::fabs(npyMod(sector, 2.0) - 1.0);
    int index = static_cast<int>(std::trunc(sector)) % 6;
    if (index < 0) index += 6;
    const double table[6][3] = {
        {1.0, cross, 0.0}, {cross, 1.0, 0.0}, {0.0, 1.0, cross},
        {0.0, cross, 1.0}, {cross, 0.0, 1.0}, {1.0, 0.0, cross},
    };
    rgb[0] = static_cast<float>(table[index][0]);
    rgb[1] = static_cast<float>(table[index][1]);
    rgb[2] = static_cast<float>(table[index][2]);
}

float oklchHueFloat(const float *s2r, const float *toLmsM, const float *toLabM, double hueDeg) {
    float hsv[3];
    hsvToRgb1(hueDeg, hsv);
    float linear[3] = {srgbToLinear1(hsv[0]), srgbToLinear1(hsv[1]), srgbToLinear1(hsv[2])};
    float rec[3];
    mulPixelF(s2r, linear[0], linear[1], linear[2], rec);
    float clipped[3];
    for (int i = 0; i < 3; ++i) clipped[i] = rec[i] < 0.f ? 0.f : rec[i];
    float lms[3];
    mulPixelF(toLmsM, clipped[0], clipped[1], clipped[2], lms);
    for (int i = 0; i < 3; ++i) lms[i] = std::cbrt(lms[i]);
    float lab[3];
    mulPixelF(toLabM, lms[0], lms[1], lms[2], lab);
    return std::atan2(lab[2], lab[1]);
}

Store makeStore() {
    Store s;
    const std::array<std::pair<double, double>, 3> srgbP = {{{0.64, 0.33}, {0.30, 0.60}, {0.15, 0.06}}};
    const std::array<std::pair<double, double>, 3> recP = {{{0.708, 0.292}, {0.170, 0.797}, {0.131, 0.046}}};
    const std::pair<double, double> white{0.3127, 0.3290};
    rgbToXyzInto(srgbP, white, s.srgbXyz);
    rgbToXyzInto(recP, white, s.recXyz);
    for (int i = 0; i < 9; ++i) {
        s.xyzToLms[i] = kXyzToLms[i];
        s.lmsToLab[i] = kLmsToLab[i];
    }
    double invRec[9];
    invert3(s.recXyz, invRec);
    double s2r64[9];
    mul3(invRec, s.srgbXyz, s2r64);
    castF32(s2r64, s.srgbToRec);
    double s2rWide[9];
    widen(s.srgbToRec, s2rWide);
    double invS2r[9];
    invert3(s2rWide, invS2r);
    castF32(invS2r, s.recToSrgb);
    double toLms64[9];
    mul3(s.xyzToLms, s.recXyz, toLms64);
    castF32(toLms64, s.toLms);
    double toLmsWide[9];
    widen(s.toLms, toLmsWide);
    double invToLms[9];
    invert3(toLmsWide, invToLms);
    castF32(invToLms, s.fromLms);
    castF32(s.lmsToLab, s.toLab);
    double invLab[9];
    invert3(s.lmsToLab, invLab);
    castF32(invLab, s.fromLab);
    s.luma2020 = {pyF32(0.2627), pyF32(0.6780), pyF32(0.0593)};
    s.lumaSrgb = {pyF32(0.2126), pyF32(0.7152), pyF32(0.0722)};
    for (int i = 0; i < 8; ++i) {
        const float hue = oklchHueFloat(s.srgbToRec, s.toLms, s.toLab, MIXER_HUES_DEG[i]);
        s.bandHues[static_cast<std::size_t>(i)] = hue;
    }
    s.skin = static_cast<double>(oklchHueFloat(s.srgbToRec, s.toLms, s.toLab, 25.0));
    return s;
}

const Store &store() {
    static const Store s = makeStore();
    return s;
}

cv::Mat owned3(const float *data) {
    cv::Mat raw(3, 3, CV_32F);
    for (int i = 0; i < 9; ++i) raw.at<float>(i / 3, i % 3) = data[i];
    return raw;
}

cv::Mat owned3d(const double *data) {
    cv::Mat raw(3, 3, CV_64F);
    for (int i = 0; i < 9; ++i) raw.at<double>(i / 3, i % 3) = data[i];
    return raw;
}

int pixelRows(const cv::Mat &rgb) { return rgb.rows; }

int pixelCols(const cv::Mat &rgb) { return rgb.channels() == 3 ? rgb.cols : 1; }

bool rowsOf3(const cv::Mat &rgb) { return rgb.channels() == 1 && rgb.cols == 3; }

void requireColour(const cv::Mat &rgb) {
    if (rgb.channels() == 3) return;
    if (rowsOf3(rgb)) return;
    notPorted("colour array is not (..., 3)");
}

void requireDepth(const cv::Mat &m) {
    if (m.depth() != CV_32F && m.depth() != CV_64F) notPorted("array dtype is not float32 or float64");
}

void loadMatrix(const cv::Mat &matrix, float *f, double *d, bool &useFloat) {
    if (matrix.rows != 3 || matrix.cols != 3 || matrix.channels() != 1)
        notPorted("mul matrix is not 3x3");
    if (matrix.depth() == CV_32F) {
        for (int i = 0; i < 9; ++i) f[i] = matrix.at<float>(i / 3, i % 3);
        useFloat = true;
        return;
    }
    if (matrix.depth() == CV_64F) {
        for (int i = 0; i < 9; ++i) d[i] = matrix.at<double>(i / 3, i % 3);
        useFloat = false;
        return;
    }
    notPorted("mul matrix dtype is not float32 or float64");
}

template <typename T>
cv::Mat mapElems(const cv::Mat &src, int outDepth, T fn) {
    using In = typename T::in_type;
    using Out = typename T::out_type;
    cv::Mat dst(src.rows, src.cols, CV_MAKETYPE(outDepth, src.channels()));
    const int n = src.cols * src.channels();
    for (int y = 0; y < src.rows; ++y) {
        const In *in = src.ptr<In>(y);
        Out *out = dst.ptr<Out>(y);
        for (int i = 0; i < n; ++i) out[i] = fn(in[i]);
    }
    return dst;
}

struct LinF {
    using in_type = float;
    using out_type = float;
    float operator()(float v) const { return srgbToLinear1(v); }
};
struct LinD {
    using in_type = double;
    using out_type = float;
    float operator()(double v) const { return srgbToLinear1d(v); }
};
struct EncF {
    using in_type = float;
    using out_type = float;
    float operator()(float v) const { return linearToSrgb1(v); }
};
struct EncD {
    using in_type = double;
    using out_type = float;
    float operator()(double v) const { return linearToSrgb1d(v); }
};

float smoothF(double edge0, double edge1, float value) {
    const double span = edge1 - edge0;
    if (span == 0.0) return 0.f;
    float t = (value - pyF32(edge0)) / pyF32(span);
    if (t < 0.f) t = 0.f;
    else if (t > 1.f) t = 1.f;
    const float t2 = t * t;
    const float poly = 3.f - 2.f * t;
    return t2 * poly;
}

double smoothD(double edge0, double edge1, double value) {
    const double span = edge1 - edge0;
    if (span == 0.0) return 0.0;
    double t = (value - edge0) / span;
    if (t < 0.0) t = 0.0;
    else if (t > 1.0) t = 1.0;
    const double t2 = t * t;
    const double poly = 3.0 - 2.0 * t;
    return t2 * poly;
}

struct SmoothF {
    double e0, e1;
    using in_type = float;
    using out_type = float;
    float operator()(float v) const { return smoothF(e0, e1, v); }
};
struct SmoothD {
    double e0, e1;
    using in_type = double;
    using out_type = double;
    double operator()(double v) const { return smoothD(e0, e1, v); }
};

float wrapF(float angle) { return npyMod(angle + kFPi, kFTau) - kFPi; }

double wrapD(double angle) { return npyMod(angle + PI, TAU) - PI; }

struct WrapF {
    using in_type = float;
    using out_type = float;
    float operator()(float v) const { return wrapF(v); }
};
struct WrapD {
    using in_type = double;
    using out_type = double;
    double operator()(double v) const { return wrapD(v); }
};

template <typename T>
cv::Mat squareOf(const cv::Mat &src) {
    cv::Mat dst(src.rows, src.cols, src.type());
    const int n = src.cols * src.channels();
    for (int y = 0; y < src.rows; ++y) {
        const T *in = src.ptr<T>(y);
        T *out = dst.ptr<T>(y);
        for (int i = 0; i < n; ++i) out[i] = in[i] * in[i];
    }
    return dst;
}

template <typename T>
cv::Mat guidedT(const cv::Mat &plane, double sigma, double eps) {
    const cv::Mat mean = blur(plane, sigma);
    const cv::Mat sq = squareOf<T>(plane);
    const cv::Mat sqBlur = blur(sq, sigma);
    const cv::Mat meanSq = squareOf<T>(mean);
    cv::Mat var(plane.rows, plane.cols, plane.type());
    cv::Mat a(plane.rows, plane.cols, plane.type());
    cv::Mat b(plane.rows, plane.cols, plane.type());
    const int n = plane.cols * plane.channels();
    const T zero = T(0);
    const T epsT = static_cast<T>(eps);
    for (int y = 0; y < plane.rows; ++y) {
        const T *sb = sqBlur.ptr<T>(y);
        const T *ms = meanSq.ptr<T>(y);
        const T *mv = mean.ptr<T>(y);
        T *vv = var.ptr<T>(y);
        T *aa = a.ptr<T>(y);
        T *bb = b.ptr<T>(y);
        for (int i = 0; i < n; ++i) {
            T diff = sb[i] - ms[i];
            if (diff < zero) diff = zero;
            vv[i] = diff;
            const T denom = diff + epsT;
            const T ai = diff / denom;
            aa[i] = ai;
            const T am = ai * mv[i];
            bb[i] = mv[i] - am;
        }
    }
    const cv::Mat blurA = blur(a, sigma);
    const cv::Mat blurB = blur(b, sigma);
    cv::Mat out(plane.rows, plane.cols, plane.type());
    for (int y = 0; y < plane.rows; ++y) {
        const T *ba = blurA.ptr<T>(y);
        const T *bb = blurB.ptr<T>(y);
        const T *pv = plane.ptr<T>(y);
        T *o = out.ptr<T>(y);
        for (int i = 0; i < n; ++i) {
            const T prod = ba[i] * pv[i];
            o[i] = prod + bb[i];
        }
    }
    return out;
}

void accumulateBand(float *w, int index, bool selected, float blend) {
    const float cosine = std::cos(blend * kFPi);
    const float halfCos = 0.5f * cosine;
    const float smoothv = 0.5f - halfCos;
    const float add0 = selected ? (1.f - smoothv) : 0.f;
    const float add1 = selected ? smoothv : 0.f;
    w[index] = w[index] + add0;
    w[(index + 1) % 8] = w[(index + 1) % 8] + add1;
}

}  // namespace

const std::array<float, 3> &luma2020() { return store().luma2020; }
const std::array<float, 3> &lumaSrgb() { return store().lumaSrgb; }

const cv::Mat &srgbXyz() {
    static const cv::Mat m = owned3d(store().srgbXyz);
    return m;
}
const cv::Mat &recXyz() {
    static const cv::Mat m = owned3d(store().recXyz);
    return m;
}
const cv::Mat &xyzToLms() {
    static const cv::Mat m = owned3d(store().xyzToLms);
    return m;
}
const cv::Mat &lmsToLab() {
    static const cv::Mat m = owned3d(store().lmsToLab);
    return m;
}
const cv::Mat &srgbToRec() {
    static const cv::Mat m = owned3(store().srgbToRec);
    return m;
}
const cv::Mat &recToSrgb() {
    static const cv::Mat m = owned3(store().recToSrgb);
    return m;
}
const cv::Mat &toLms() {
    static const cv::Mat m = owned3(store().toLms);
    return m;
}
const cv::Mat &fromLms() {
    static const cv::Mat m = owned3(store().fromLms);
    return m;
}
const cv::Mat &toLab() {
    static const cv::Mat m = owned3(store().toLab);
    return m;
}
const cv::Mat &fromLab() {
    static const cv::Mat m = owned3(store().fromLab);
    return m;
}

const std::array<float, 8> &bandHues() { return store().bandHues; }
double skinHue() { return store().skin; }

cv::Mat xyXyz(double x, double y) {
    const std::array<double, 3> v = xyTriple(x, y);
    cv::Mat out(1, 3, CV_64F);
    for (int i = 0; i < 3; ++i) out.at<double>(0, i) = v[static_cast<std::size_t>(i)];
    return out;
}

cv::Mat rgbToXyz(const std::array<std::pair<double, double>, 3> &primaries, std::pair<double, double> white) {
    double data[9];
    rgbToXyzInto(primaries, white, data);
    return mat3d(data);
}

cv::Mat mul(const cv::Mat &matrix, const cv::Mat &rgb) {
    requireColour(rgb);
    requireDepth(rgb);
    float mf[9];
    double md[9];
    bool matrixFloat = false;
    loadMatrix(matrix, mf, md, matrixFloat);
    const bool bothFloat = matrixFloat && rgb.depth() == CV_32F;
    double widenedM[9];
    if (!bothFloat && matrixFloat) widen(mf, widenedM);
    const double *dm = bothFloat ? nullptr : (matrixFloat ? widenedM : md);
    const int outType = rgb.channels() == 3 ? CV_32FC3 : CV_32FC1;
    cv::Mat dst(rgb.rows, rgb.cols, outType);
    if (rgb.channels() == 3 && rgb.depth() == CV_32F && bothFloat) {
        for (int y = 0; y < rgb.rows; ++y) {
            const cv::Vec3f *in = rgb.ptr<cv::Vec3f>(y);
            cv::Vec3f *o = dst.ptr<cv::Vec3f>(y);
            for (int x = 0; x < rgb.cols; ++x) {
                float s[3];
                mulPixelF(mf, in[x][0], in[x][1], in[x][2], s);
                o[x] = cv::Vec3f(s[0], s[1], s[2]);
            }
        }
        return dst;
    }
    if (rgb.channels() == 3 && rgb.depth() == CV_64F) {
        for (int y = 0; y < rgb.rows; ++y) {
            const cv::Vec3d *in = rgb.ptr<cv::Vec3d>(y);
            cv::Vec3f *o = dst.ptr<cv::Vec3f>(y);
            for (int x = 0; x < rgb.cols; ++x) {
                float s[3];
                mulPixelD(dm, in[x][0], in[x][1], in[x][2], s);
                o[x] = cv::Vec3f(s[0], s[1], s[2]);
            }
        }
        return dst;
    }
    if (rgb.channels() == 3 && rgb.depth() == CV_32F) {
        for (int y = 0; y < rgb.rows; ++y) {
            const cv::Vec3f *in = rgb.ptr<cv::Vec3f>(y);
            cv::Vec3f *o = dst.ptr<cv::Vec3f>(y);
            for (int x = 0; x < rgb.cols; ++x) {
                float s[3];
                mulPixelD(dm, static_cast<double>(in[x][0]), static_cast<double>(in[x][1]),
                          static_cast<double>(in[x][2]), s);
                o[x] = cv::Vec3f(s[0], s[1], s[2]);
            }
        }
        return dst;
    }
    if (rgb.depth() == CV_32F && bothFloat) {
        for (int y = 0; y < rgb.rows; ++y) {
            const float *in = rgb.ptr<float>(y);
            float *o = dst.ptr<float>(y);
            mulPixelF(mf, in[0], in[1], in[2], o);
        }
        return dst;
    }
    for (int y = 0; y < rgb.rows; ++y) {
        float *o = dst.ptr<float>(y);
        if (rgb.depth() == CV_32F) {
            const float *in = rgb.ptr<float>(y);
            mulPixelD(dm, static_cast<double>(in[0]), static_cast<double>(in[1]), static_cast<double>(in[2]), o);
        } else {
            const double *in = rgb.ptr<double>(y);
            mulPixelD(dm, in[0], in[1], in[2], o);
        }
    }
    return dst;
}

cv::Mat srgbToLinear(const cv::Mat &encoded) {
    requireDepth(encoded);
    if (encoded.depth() == CV_32F) return mapElems(encoded, CV_32F, LinF{});
    return mapElems(encoded, CV_32F, LinD{});
}

cv::Mat linearToSrgb(const cv::Mat &linear) {
    requireDepth(linear);
    if (linear.depth() == CV_32F) return mapElems(linear, CV_32F, EncF{});
    return mapElems(linear, CV_32F, EncD{});
}

cv::Mat smooth(double edge0, double edge1, const cv::Mat &value) {
    requireDepth(value);
    if (value.depth() == CV_32F) return mapElems(value, CV_32F, SmoothF{edge0, edge1});
    return mapElems(value, CV_64F, SmoothD{edge0, edge1});
}

cv::Mat blur(const cv::Mat &plane, double sigma) {
    if (sigma <= 0.4) return plane;
    cv::Mat dst;
    cv::GaussianBlur(plane, dst, cv::Size(0, 0), sigma, 0.0, cv::BORDER_REFLECT);
    return dst;
}

cv::Mat guided(const cv::Mat &plane, double sigma, double eps) {
    requireDepth(plane);
    if (plane.depth() == CV_32F) return guidedT<float>(plane, sigma, eps);
    return guidedT<double>(plane, sigma, eps);
}

namespace {

cv::Mat maximum0(const cv::Mat &rgb) {
    cv::Mat dst(rgb.rows, rgb.cols, rgb.type());
    if (rgb.depth() == CV_32F) {
        const int n = rgb.cols * rgb.channels();
        for (int y = 0; y < rgb.rows; ++y) {
            const float *in = rgb.ptr<float>(y);
            float *o = dst.ptr<float>(y);
            for (int i = 0; i < n; ++i) o[i] = in[i] < 0.f ? 0.f : in[i];
        }
        return dst;
    }
    const int n = rgb.cols * rgb.channels();
    for (int y = 0; y < rgb.rows; ++y) {
        const double *in = rgb.ptr<double>(y);
        double *o = dst.ptr<double>(y);
        for (int i = 0; i < n; ++i) o[i] = in[i] < 0.0 ? 0.0 : in[i];
    }
    return dst;
}

void cbrtFloat(cv::Mat &image) {
    const int n = image.cols * image.channels();
    for (int y = 0; y < image.rows; ++y) {
        float *p = image.ptr<float>(y);
        for (int i = 0; i < n; ++i) p[i] = std::cbrt(p[i]);
    }
}

void cubeFloat(cv::Mat &image) {
    const int n = image.cols * image.channels();
    for (int y = 0; y < image.rows; ++y) {
        float *p = image.ptr<float>(y);
        for (int i = 0; i < n; ++i) {
            float s = p[i] * p[i];
            s = s * p[i];
            p[i] = s;
        }
    }
}

}  // namespace

cv::Mat oklabFrom2020(const cv::Mat &rgb) {
    requireColour(rgb);
    requireDepth(rgb);
    const cv::Mat clipped = maximum0(rgb);
    cv::Mat lms = mul(toLms(), clipped);
    cbrtFloat(lms);
    return mul(toLab(), lms);
}

cv::Mat oklabTo2020(const cv::Mat &lab) {
    requireColour(lab);
    requireDepth(lab);
    cv::Mat lms = mul(fromLab(), lab);
    cubeFloat(lms);
    return mul(fromLms(), lms);
}

std::tuple<cv::Mat, cv::Mat, cv::Mat> labToLch(const cv::Mat &lab) {
    requireColour(lab);
    requireDepth(lab);
    const int depth = lab.depth();
    const int rows = pixelRows(lab);
    const int cols = pixelCols(lab);
    cv::Mat light(rows, cols, CV_MAKETYPE(depth, 1));
    cv::Mat chroma(rows, cols, CV_MAKETYPE(depth, 1));
    cv::Mat hue(rows, cols, CV_MAKETYPE(depth, 1));
    if (lab.channels() == 3 && depth == CV_32F) {
        for (int y = 0; y < lab.rows; ++y) {
            const cv::Vec3f *in = lab.ptr<cv::Vec3f>(y);
            float *L = light.ptr<float>(y);
            float *C = chroma.ptr<float>(y);
            float *H = hue.ptr<float>(y);
            for (int x = 0; x < lab.cols; ++x) {
                L[x] = in[x][0];
                C[x] = std::hypot(in[x][1], in[x][2]);
                H[x] = std::atan2(in[x][2], in[x][1]);
            }
        }
        return {light, chroma, hue};
    }
    if (lab.channels() == 3 && depth == CV_64F) {
        for (int y = 0; y < lab.rows; ++y) {
            const cv::Vec3d *in = lab.ptr<cv::Vec3d>(y);
            double *L = light.ptr<double>(y);
            double *C = chroma.ptr<double>(y);
            double *H = hue.ptr<double>(y);
            for (int x = 0; x < lab.cols; ++x) {
                L[x] = in[x][0];
                C[x] = std::hypot(in[x][1], in[x][2]);
                H[x] = std::atan2(in[x][2], in[x][1]);
            }
        }
        return {light, chroma, hue};
    }
    if (depth == CV_32F) {
        for (int y = 0; y < lab.rows; ++y) {
            const float *in = lab.ptr<float>(y);
            light.at<float>(y, 0) = in[0];
            chroma.at<float>(y, 0) = std::hypot(in[1], in[2]);
            hue.at<float>(y, 0) = std::atan2(in[2], in[1]);
        }
        return {light, chroma, hue};
    }
    for (int y = 0; y < lab.rows; ++y) {
        const double *in = lab.ptr<double>(y);
        light.at<double>(y, 0) = in[0];
        chroma.at<double>(y, 0) = std::hypot(in[1], in[2]);
        hue.at<double>(y, 0) = std::atan2(in[2], in[1]);
    }
    return {light, chroma, hue};
}

cv::Mat lchToLab(const cv::Mat &light, const cv::Mat &chroma, const cv::Mat &hue) {
    if (light.size() != chroma.size() || light.size() != hue.size() || light.type() != chroma.type() ||
        light.type() != hue.type() || light.channels() != 1)
        notPorted("lchToLab planes differ in shape or dtype");
    requireDepth(light);
    cv::Mat out(light.rows, light.cols, light.depth() == CV_32F ? CV_32FC3 : CV_64FC3);
    if (light.depth() == CV_32F) {
        for (int y = 0; y < light.rows; ++y) {
            const float *L = light.ptr<float>(y);
            const float *C = chroma.ptr<float>(y);
            const float *H = hue.ptr<float>(y);
            cv::Vec3f *o = out.ptr<cv::Vec3f>(y);
            for (int x = 0; x < light.cols; ++x) {
                const float co = std::cos(H[x]);
                const float si = std::sin(H[x]);
                o[x] = cv::Vec3f(L[x], C[x] * co, C[x] * si);
            }
        }
        return out;
    }
    for (int y = 0; y < light.rows; ++y) {
        const double *L = light.ptr<double>(y);
        const double *C = chroma.ptr<double>(y);
        const double *H = hue.ptr<double>(y);
        cv::Vec3d *o = out.ptr<cv::Vec3d>(y);
        for (int x = 0; x < light.cols; ++x) {
            const double co = std::cos(H[x]);
            const double si = std::sin(H[x]);
            o[x] = cv::Vec3d(L[x], C[x] * co, C[x] * si);
        }
    }
    return out;
}

cv::Mat hsvToRgb(double hueDeg) {
    float rgb[3];
    hsvToRgb1(hueDeg, rgb);
    cv::Mat out(1, 3, CV_32F);
    for (int i = 0; i < 3; ++i) out.at<float>(0, i) = rgb[i];
    return out;
}

double oklchHue(double hueDeg) {
    const float hue = oklchHueFloat(store().srgbToRec, store().toLms, store().toLab, hueDeg);
    return static_cast<double>(hue);
}

cv::Mat wrap(const cv::Mat &angle) {
    requireDepth(angle);
    if (angle.channels() != 1) notPorted("wrap expects one channel");
    if (angle.depth() == CV_32F) return mapElems(angle, CV_32F, WrapF{});
    return mapElems(angle, CV_64F, WrapD{});
}

cv::Mat bandWeights(const cv::Mat &hue) {
    requireDepth(hue);
    if (hue.channels() != 1) notPorted("bandWeights expects one channel");
    cv::Mat weights = cv::Mat::zeros(hue.rows, hue.cols, CV_32FC(8));
    const std::array<float, 8> &bands = store().bandHues;
    for (int index = 0; index < 8; ++index) {
        const float diff = bands[static_cast<std::size_t>((index + 1) % 8)] - bands[static_cast<std::size_t>(index)];
        const float wrapped = wrapF(diff);
        const float modded = npyMod(wrapped, kFTau);
        const double span = static_cast<double>(modded);
        if (span <= 1e-8) continue;
        const float band = bands[static_cast<std::size_t>(index)];
        if (hue.depth() == CV_32F) {
            const float spanF = pyF32(span);
            for (int y = 0; y < hue.rows; ++y) {
                const float *h = hue.ptr<float>(y);
                float *w = weights.ptr<float>(y);
                for (int x = 0; x < hue.cols; ++x) {
                    const float distance = npyMod(wrapF(h[x] - band), kFTau);
                    const bool selected = distance <= spanF;
                    const float blend = selected ? distance / spanF : 0.f;
                    accumulateBand(w + x * 8, index, selected, blend);
                }
            }
        } else {
            for (int y = 0; y < hue.rows; ++y) {
                const double *h = hue.ptr<double>(y);
                float *w = weights.ptr<float>(y);
                for (int x = 0; x < hue.cols; ++x) {
                    const double shifted = h[x] - static_cast<double>(band);
                    const double distance = npyMod(wrapD(shifted), TAU);
                    const bool selected = distance <= span;
                    const float blend = selected ? static_cast<float>(distance / span) : 0.f;
                    accumulateBand(w + x * 8, index, selected, blend);
                }
            }
        }
    }
    return weights;
}

cv::Mat displayToneLut(double contrast, double whites, double blacks) {
    contrast /= 100.0;
    whites /= 100.0;
    blacks /= 100.0;
    const double anchor = pyPow(GREY, 1.0 / 2.2);
    const bool neutral = contrast == 0.0 && whites == 0.0 && blacks == 0.0;
    cv::Mat lut(1, LUT_N, CV_32F);
    float *out = lut.ptr<float>(0);
    for (int index = 0; index < LUT_N; ++index) {
        const double span = LUT_MAX_EV - LUT_MIN_EV;
        const double ev = LUT_MIN_EV + (span * static_cast<double>(index)) / static_cast<double>(LUT_N - 1);
        double perceptual = pyPow(GREY * pyPow(2.0, ev), 1.0 / 2.2);
        if (perceptual <= 1.0) {
            const double swung = 2.0 * perceptual - 1.0;
            const double term = ((contrast * 0.35) * (perceptual - anchor)) * (1.0 - pyPow(swung, 2.0));
            perceptual = perceptual + term;
            const double upper = smoothD(0.45, 1.0, perceptual);
            const double whiteTerm = ((whites * 0.12) * upper) * (1.0 - (perceptual * 0.5));
            perceptual = perceptual + whiteTerm;
            const double lower = 1.0 - smoothD(0.0, 0.45, perceptual);
            const double blackTerm = ((blacks * 0.07) * lower) * std::min(perceptual * 2.0, 1.0);
            perceptual = perceptual + blackTerm;
        } else {
            perceptual = perceptual + (whites * 0.12) * 0.5;
        }
        double output = pyPow(std::max(perceptual, 0.0), 2.2);
        if (output > 0.95 && !neutral) {
            const double distance = std::min(output - 0.95, 0.1);
            const double dent = (distance * distance) / 0.2;
            output = (0.95 + distance) - dent;
        }
        out[index] = static_cast<float>(std::min(std::max(output, 0.0), 1.0));
    }
    return lut;
}

}  // namespace fpk::edit
